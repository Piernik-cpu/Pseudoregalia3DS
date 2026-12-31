#include "renderer.h"
#include "vshader_world_shbin.h"
#include "vshader_skinned_shbin.h"
#include <algorithm>
#include <cmath>

bool Renderer::init() {
    worldDvlb_ = DVLB_ParseFile((u32*)vshader_world_shbin, vshader_world_shbin_size);
    if (!worldDvlb_) return false;
    shaderProgramInit(&worldProg_);
    shaderProgramSetVsh(&worldProg_, &worldDvlb_->DVLE[0]);
    uWorldProj_      = shaderInstanceGetUniformLocation(worldProg_.vertexShader, "projection");
    uWorldMV_        = shaderInstanceGetUniformLocation(worldProg_.vertexShader, "modelView");
    uWorldUvOffset_  = shaderInstanceGetUniformLocation(worldProg_.vertexShader, "uvOffset");
    uWorldColorTint_ = shaderInstanceGetUniformLocation(worldProg_.vertexShader, "colorTint");

    AttrInfo_Init(&worldAttr_);
    AttrInfo_AddLoader(&worldAttr_, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&worldAttr_, 1, GPU_BYTE, 4);
    AttrInfo_AddLoader(&worldAttr_, 2, GPU_UNSIGNED_BYTE, 4);
    AttrInfo_AddLoader(&worldAttr_, 3, GPU_FLOAT, 2);

    skelDvlb_ = DVLB_ParseFile((u32*)vshader_skinned_shbin, vshader_skinned_shbin_size);
    if (!skelDvlb_) return false;
    shaderProgramInit(&skelProg_);
    shaderProgramSetVsh(&skelProg_, &skelDvlb_->DVLE[0]);
    uSkelProj_  = shaderInstanceGetUniformLocation(skelProg_.vertexShader, "projection");
    uSkelView_  = shaderInstanceGetUniformLocation(skelProg_.vertexShader, "view");
    uSkelLight_ = shaderInstanceGetUniformLocation(skelProg_.vertexShader, "lightDir");
    uSkelAmb_   = shaderInstanceGetUniformLocation(skelProg_.vertexShader, "ambientColor");
    uSkelDiff_  = shaderInstanceGetUniformLocation(skelProg_.vertexShader, "diffuseColor");
    uSkelBones_ = shaderInstanceGetUniformLocation(skelProg_.vertexShader, "bones");

    AttrInfo_Init(&skelAttr_);
    AttrInfo_AddLoader(&skelAttr_, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&skelAttr_, 1, GPU_BYTE, 4);
    AttrInfo_AddLoader(&skelAttr_, 2, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&skelAttr_, 3, GPU_UNSIGNED_BYTE, 4);
    AttrInfo_AddLoader(&skelAttr_, 4, GPU_UNSIGNED_BYTE, 4);

    FogLut_Exp(&fogLut_, 0.018f, 1.5f, 0.18f, 115.0f);
    return true;
}

void Renderer::shutdown() {
    if (worldDvlb_) { shaderProgramFree(&worldProg_); DVLB_Free(worldDvlb_); worldDvlb_ = nullptr; }
    if (skelDvlb_)  { shaderProgramFree(&skelProg_);  DVLB_Free(skelDvlb_);  skelDvlb_ = nullptr; }
}

void Renderer::buildZoneFog(const ZoneAmbience& amb, float nearZ, float farZ) {
    // Exact 256-entry perspective-correct linear eye-depth fog LUT matching UE5 fog parameters
    float span = std::max(1.0f, amb.fogEnd - amb.fogStart);
    float dens = std::clamp(amb.fogDensity, 0.0f, 1.0f);
    float arr[256];
    for (int i = 0; i < 256; ++i) {
        float eyeZ = FogLut_CalcZ(float(i) / 255.0f, nearZ, farZ);
        float f = std::clamp((eyeZ - amb.fogStart) / span, 0.0f, 1.0f) * dens;
        arr[i] = 1.0f - f;
    }
    FogLut_FromArray(&fogLut_, arr);

    u8 r = amb.clearRgb[0], g = amb.clearRgb[1], b = amb.clearRgb[2];
    clearColor565_ = rgb565Clear(r, g, b);
    fogColorBgr_ = (u32(b) << 16) | (u32(g) << 8) | u32(r);

    // Character lighting lifted slightly above zone palette so Sybil/enemies read clearly
    skelAmb_[0] = std::min(1.0f, (amb.ambShadeRgb[0] / 255.0f) * 0.55f + 0.30f);
    skelAmb_[1] = std::min(1.0f, (amb.ambShadeRgb[1] / 255.0f) * 0.55f + 0.28f);
    skelAmb_[2] = std::min(1.0f, (amb.ambShadeRgb[2] / 255.0f) * 0.55f + 0.36f);
    skelDiff_[0] = std::min(1.0f, (amb.ambKeyRgb[0] / 255.0f) * 0.72f + 0.16f);
    skelDiff_[1] = std::min(1.0f, (amb.ambKeyRgb[1] / 255.0f) * 0.72f + 0.16f);
    skelDiff_[2] = std::min(1.0f, (amb.ambKeyRgb[2] / 255.0f) * 0.72f + 0.16f);
}

void Renderer::onZoneLoaded(const Zone& zone) {
    const auto& amb = zone.ambience();
    buildZoneFog(amb, 0.18f, amb.farZ);
    darkMul_ = 1.0f;
}

void Renderer::prepareFrame(const Zone& zone, const C3D_Mtx& view, const Vec3& camPos,
                            float fovDeg, float nearZ, float farZ, float iod, float screenDist,
                            WorldActors& actors, EnemySystem& enemies) {
    visibleOpaque_.clear();
    visibleTrans_.clear();
    drawnTris_ = 0;

    const auto& amb = zone.ambience();
    float effectiveFarZ = farZ;
    if (amb.fogDensity >= 0.78f && amb.fogEnd + 10.0f < farZ) {
        effectiveFarZ = std::max(45.0f, amb.fogEnd + 10.0f);
    }
    float effectiveFarZSq = effectiveFarZ * effectiveFarZ;

    C3D_Mtx projL, projR, vpL, vpR;
    Mtx_PerspStereo(&projL, C3D_AngleFromDegrees(fovDeg), C3D_AspectRatioTop, nearZ, effectiveFarZ, -iod, screenDist, false);
    Mtx_PerspStereo(&projR, C3D_AngleFromDegrees(fovDeg), C3D_AspectRatioTop, nearZ, effectiveFarZ, +iod, screenDist, false);
    Mtx_Multiply(&vpL, &projL, &view);
    Mtx_Multiply(&vpR, &projR, &view);

    Frustum fL, fR;
    fL.extractFromUntiltVP(vpL);
    fR.extractFromUntiltVP(vpR);

    struct VisCand {
        uint32_t idx;
        float distSq;
        uint16_t mat;
        uint16_t tris;
        bool trans;
    };
    static std::vector<VisCand> cands;
    cands.clear();

    const ZoneChunk* chunks = zone.chunks();
    const P3ZMaterial* mats = zone.materials();
    uint32_t nc = zone.numChunks();
    if (cands.capacity() < nc) cands.reserve(nc);

    uint32_t totalCandTris = 0;
    for (uint32_t i = 0; i < nc; ++i) {
        const ZoneChunk& ch = chunks[i];
        float d2 = pointToAABBDistSq(camPos, ch.aabbMin, ch.aabbMax);
        if (d2 > effectiveFarZSq) continue;
        if (fL.testAABB(ch.aabbMin, ch.aabbMax) ||
            (iod > 0.0f && fR.testAABB(ch.aabbMin, ch.aabbMax))) {
            uint16_t ntris = (uint16_t)std::min<uint32_t>(ch.numIndices / 3, 65535u);
            bool isTrans = (mats[ch.materialIndex].blendMode == 2) || ((mats[ch.materialIndex].flags & 2u) != 0);
            cands.push_back({i, d2, ch.materialIndex, ntris, isTrans});
            totalCandTris += ntris;
        }
    }

    // Stereo 3D / 2D triangle & chunk budget trim (prioritizes nearest chunks, never drops <28m)
    uint32_t maxTris = (iod > 0.0f) ? 17500u : 75000u;
    size_t maxChunks = (iod > 0.0f) ? 92u : 380u;
    if (totalCandTris > maxTris || cands.size() > maxChunks) {
        std::sort(cands.begin(), cands.end(), [](const VisCand& a, const VisCand& b) {
            return a.distSq < b.distSq;
        });
        uint32_t keptTris = 0;
        size_t keepN = 0;
        constexpr float kMustKeepDistSq = 28.0f * 28.0f;
        for (size_t i = 0; i < cands.size(); ++i) {
            if (cands[i].distSq > kMustKeepDistSq &&
                (keepN >= maxChunks || keptTris + cands[i].tris > maxTris)) {
                break;
            }
            keptTris += cands[i].tris;
            ++keepN;
        }
        cands.resize(keepN);
    }

    // Partition opaque chunks into Near (<34m) and Far (>=34m) so near geometry draws first,
    // while sorting each partition by materialIndex for minimal GPU state changes.
    constexpr float kNearSplitSq = 34.0f * 34.0f;
    static std::vector<VisCand> opNear, opFar, trList;
    opNear.clear();
    opFar.clear();
    trList.clear();
    for (const VisCand& c : cands) {
        drawnTris_ += c.tris;
        if (c.trans) trList.push_back(c);
        else if (c.distSq < kNearSplitSq) opNear.push_back(c);
        else opFar.push_back(c);
    }

    auto byMat = [](const VisCand& a, const VisCand& b) { return a.mat < b.mat; };
    std::sort(opNear.begin(), opNear.end(), byMat);
    std::sort(opFar.begin(), opFar.end(), byMat);
    // Light shafts (additive) go after the other see-through surfaces. The other way round, a real console sometimes
    // draws the shaft and the next surface with each other's blend mode; the emulator does not show it.
    std::sort(trList.begin(), trList.end(), [mats](const VisCand& a, const VisCand& b) {
        const bool addA = (mats[a.mat].flags & 2u) != 0, addB = (mats[b.mat].flags & 2u) != 0;
        return addA != addB ? addB : a.mat < b.mat;
    });

    visibleOpaque_.reserve(opNear.size() + opFar.size());
    for (const VisCand& c : opNear) visibleOpaque_.push_back(c.idx);
    for (const VisCand& c : opFar)  visibleOpaque_.push_back(c.idx);
    visibleTrans_.reserve(trList.size());
    for (const VisCand& c : trList) visibleTrans_.push_back(c.idx);

    actors.prepareVisible(fL, fR, iod > 0.0f, camPos, effectiveFarZ);
    enemies.prepareVisible(fL, fR, iod > 0.0f, camPos, effectiveFarZ);
}

void Renderer::renderEye(C3D_RenderTarget* target, const Zone& zone, const SkelMesh& sybil,
                         const PropMeshCache& props, const VfxSystem& vfx,
                         const WorldActors& actors, const EnemySystem& enemies,
                         const KeeperBoss& keeper, const PrincessBoss& boss,
                         const C3D_Mtx& sybilModel, const C3D_Mtx& camPosMtx,
                         const Vec3& camPos, const C3D_Mtx& view,
                         bool hasDreamBreaker, bool hasAscendantLight, bool weaponThrown,
                         const ThrownWeapon& thrownWeapon,
                         float fovDeg, float nearZ, float farZ, float iod, float screenDist,
                         TexCache& texCache, bool hideSybil) {
    (void)camPosMtx;
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, clearColor565_, 0);
    C3D_FrameDrawOn(target);

    C3D_Mtx proj;
    Mtx_PerspStereoTilt(&proj, C3D_AngleFromDegrees(fovDeg), C3D_AspectRatioTop, nearZ, farZ, iod, screenDist, false);

    C3D_LightEnvBind(nullptr);
    for (int i = 0; i < 6; ++i) {
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    }
    C3D_TexEnvBufUpdate(C3D_Both, 0);
    C3D_TexEnvBufColor(0);
    if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_DepthMap(true, -1.0f, 0.0f);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
    C3D_CullFace(GPU_CULL_BACK_CCW);
    C3D_ColorLogicOp(GPU_LOGICOP_COPY);
    C3D_AlphaTest(false, GPU_GREATER, 0);

    C3D_BindProgram(&worldProg_);
    C3D_SetAttrInfo(&worldAttr_);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldProj_, &proj);

    // 0. Draw camera-centered SM_SkySphere dome (fog OFF, depth-write OFF)
    const auto& amb = zone.ambience();
    if (amb.zoneFlags & 1u) {
        C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
        C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_COLOR);
        C3D_Mtx skyModel;
        Mtx_Identity(&skyModel);
        Mtx_Translate(&skyModel, camPos.x, camPos.y, camPos.z, true);
        float sr = amb.fogRgb[0] / 255.0f;
        float sg = amb.fogRgb[1] / 255.0f;
        float sb = amb.fogRgb[2] / 255.0f;
        props.draw((int)PropId::SkySphere, view, skyModel, uWorldMV_, uWorldUvOffset_, uWorldColorTint_,
                   texCache, std::min(1.0f, sr + 0.08f), std::min(1.0f, sg + 0.08f), std::min(1.0f, sb + 0.12f), 1.0f);
    }

    // Fog & depth state for world geometry
    bool allowFog = (debugMode_ != 2);
    C3D_FogColor(fogColorBgr_);
    C3D_FogLutBind(&fogLut_);
    C3D_FogGasMode(allowFog ? GPU_FOG : GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldMV_, &view);

    const ZoneChunk* chunks = zone.chunks();
    const P3ZMaterial* mats = zone.materials();

    int lastTwoSided = -1;
    int lastBlendType = -1; // 0=opaque, 1=masked, 2=translucent, 3=additive
    int lastFog = -1;
    int lastTexId = -32768;

    constexpr float kLightShaftDepthBias = 0.00005f; // about 3 cm at 10 m
    auto bindMatState = [&](const P3ZMaterial& m) {
        bool forceFull = (debugMode_ == 3);
        bool unlit = (m.flags & 1u) != 0;
        bool additive = (m.flags & 2u) != 0;
        bool scroll = (m.flags & 4u) != 0;

        float dm = unlit ? 1.0f : darkMul_;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldColorTint_, dm, dm, dm, 1.0f);
        if (scroll) {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldUvOffset_,
                          worldTime_ * (m.uvScrollU * 0.001f),
                          worldTime_ * (m.uvScrollV * 0.001f), 0.0f, 0.0f);
        } else {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldUvOffset_, 0.0f, 0.0f, 0.0f, 0.0f);
        }

        int ts = m.twoSided ? 1 : 0;
        if (forceFull || ts != lastTwoSided) {
            lastTwoSided = ts;
            C3D_CullFace(ts ? GPU_CULL_NONE : GPU_CULL_BACK_CCW);
        }

        int btype = additive ? 3 : (m.blendMode == 2 ? 2 : (m.blendMode == 1 ? 1 : 0));
        if (forceFull || btype != lastBlendType) {
            lastBlendType = btype;
            // Light shafts lie exactly on some walls: pull them slightly forward so the two do not fight for depth
            C3D_DepthMap(true, -1.0f, btype == 3 ? kLightShaftDepthBias : 0.0f);
            if (btype == 3) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
                C3D_AlphaTest(false, GPU_GREATER, 0);
            } else if (btype == 2) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
                C3D_AlphaTest(false, GPU_GREATER, 0);
            } else if (btype == 1) {
                C3D_ColorLogicOp(GPU_LOGICOP_COPY);
                C3D_AlphaTest(true, GPU_GREATER, 0x60);
            } else {
                C3D_ColorLogicOp(GPU_LOGICOP_COPY);
                C3D_AlphaTest(false, GPU_GREATER, 0);
            }
        }

        if (forceFull || m.texId != lastTexId) {
            lastTexId = m.texId;
            C3D_Tex* tex = texCache.get(m.texId);
            C3D_TexEnv* env0 = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env0);
            C3D_TexEnvOpRgb(env0, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
            C3D_TexEnvOpAlpha(env0, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA);
            C3D_TexEnvScale(env0, C3D_Both, GPU_TEVSCALE_1);
            if (tex) {
                C3D_TexBind(0, tex);
                C3D_TexEnvSrc(env0, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env0, C3D_RGB, GPU_MODULATE);
                C3D_TexEnvSrc(env0, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env0, C3D_Alpha, GPU_MODULATE);
            } else {
                if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);
                C3D_TexEnvSrc(env0, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env0, C3D_Both, GPU_REPLACE);
            }
        }

        // Apply FogGasMode AFTER TexBind/TexEnvInit (GPUREG_TEXENV_UPDATE_BUFFER shares 0x00E0 with fog mode)
        int wantFog = (allowFog && !additive) ? 1 : 0;
        if (forceFull || wantFog != lastFog) {
            lastFog = wantFog;
            C3D_FogGasMode(wantFog ? GPU_FOG : GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
        }
    };

    // Deterministic command-buffer ceiling guard: prevents GPUCMD_Add svcBreak under any camera/zone load
    constexpr float kWorldCmdBufCap = 0.60f;
    bool nearCmdBufCap = false;

    // Pass 1a: Opaque & alpha-tested world chunks (near-first, batched by materialIndex)
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    int lastMat = -1;
    for (size_t i = 0; i < visibleOpaque_.size(); ++i) {
        if ((i & 7u) == 0 || nearCmdBufCap) {
            float u = C3D_GetCmdBufUsage();
            if (u >= kWorldCmdBufCap) {
                ++cmdBufGuardTrips_;
                break;
            }
            if (u >= 0.48f) nearCmdBufCap = true;
        }
        const ZoneChunk& c = chunks[visibleOpaque_[i]];
        if ((int)c.materialIndex != lastMat) {
            lastMat = (int)c.materialIndex;
            bindMatState(mats[c.materialIndex]);
        }
        C3D_SetBufInfo(const_cast<C3D_BufInfo*>(&c.bufInfo));
        C3D_DrawElements(GPU_TRIANGLES, (int)c.numIndices, C3D_UNSIGNED_SHORT, c.indices);
    }

    // Pass 1b: Opaque actor props, enemy projectiles, keeper props & attached mainWeapon
    actors.drawProps(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, props, texCache, worldTime_, false);
    enemies.drawProjectiles(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, props, texCache);
    keeper.drawProps(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, props, texCache);

    if (hasDreamBreaker && !hideSybil) {
        C3D_Mtx wepModel;
        if (weaponThrown && thrownWeapon.active) {
            Mtx_Identity(&wepModel);
            Mtx_Translate(&wepModel, thrownWeapon.pos.x, thrownWeapon.pos.y, thrownWeapon.pos.z, true);
            Mtx_RotateY(&wepModel, worldTime_ * 14.0f, true);
            Mtx_RotateX(&wepModel, 1.57f, true);
        } else {
            sybil.getBoneWorldMatrix(sybil.socketBoneIdx(), sybilModel, wepModel);
        }
        float gr = hasAscendantLight ? 1.0f : 0.90f;
        float gg = hasAscendantLight ? 0.96f : 0.90f;
        float gb = hasAscendantLight ? 0.72f : 0.95f;
        props.draw((int)PropId::MainWeapon, view, wepModel, uWorldMV_, uWorldUvOffset_, uWorldColorTint_,
                   texCache, gr, gg, gb, 1.0f);
    }

    // Pass 1c: Opaque skeletal characters (drawn strictly before translucent/additive world passes)
    if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);
    C3D_FogGasMode(allowFog ? GPU_FOG : GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_CullFace(GPU_CULL_BACK_CCW);
    C3D_ColorLogicOp(GPU_LOGICOP_COPY);
    C3D_AlphaTest(false, GPU_GREATER, 0);

    C3D_BindProgram(&skelProg_);
    C3D_SetAttrInfo(&skelAttr_);

    float ar = skelAmb_[0] * std::max(0.45f, darkMul_);
    float ag = skelAmb_[1] * std::max(0.45f, darkMul_);
    float ab = skelAmb_[2] * std::max(0.45f, darkMul_);
    if (hasAscendantLight && darkMul_ < 0.75f) {
        ar = std::min(1.0f, ar + 0.25f);
        ag = std::min(1.0f, ag + 0.20f);
        ab = std::min(1.0f, ab + 0.08f);
    }

    if (!hideSybil) {
        sybil.draw(proj, view, sybilModel,
                   uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
                   texCache, ar, ag, ab, skelDiff_[0], skelDiff_[1], skelDiff_[2]);
    }

    actors.drawGoatlings(proj, view, uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
                         texCache, ar, ag, ab, skelDiff_[0], skelDiff_[1], skelDiff_[2]);
    enemies.drawSkinned(proj, view, uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
                        texCache, ar, ag, ab, skelDiff_[0], skelDiff_[1], skelDiff_[2]);
    keeper.drawSkinned(proj, view, uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
                       texCache, ar, ag, ab, skelDiff_[0], skelDiff_[1], skelDiff_[2]);
    boss.drawSkinned(proj, view, uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
                     texCache, ar, ag, ab, skelDiff_[0], skelDiff_[1], skelDiff_[2]);

    // Pass 2: Translucent & additive world chunks (water, ForceWalls, light shafts), translucent props & boss orbs
    if (debugMode_ != 1) {
        C3D_BindProgram(&worldProg_);
        C3D_SetAttrInfo(&worldAttr_);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldProj_, &proj);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldMV_, &view);
        C3D_FogColor(fogColorBgr_);
        C3D_FogLutBind(&fogLut_);
        C3D_FogGasMode(allowFog ? GPU_FOG : GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
        C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
        lastMat = -1;
        lastTwoSided = -1;
        lastBlendType = -1;
        lastFog = allowFog ? 1 : 0;
        lastTexId = -32768;
        for (size_t i = 0; i < visibleTrans_.size(); ++i) {
            if ((i & 7u) == 0 || nearCmdBufCap) {
                float u = C3D_GetCmdBufUsage();
                if (u >= kWorldCmdBufCap) {
                    ++cmdBufGuardTrips_;
                    break;
                }
                if (u >= 0.48f) nearCmdBufCap = true;
            }
            const ZoneChunk& c = chunks[visibleTrans_[i]];
            if ((int)c.materialIndex != lastMat) {
                lastMat = (int)c.materialIndex;
                bindMatState(mats[c.materialIndex]);
            }
            C3D_SetBufInfo(const_cast<C3D_BufInfo*>(&c.bufInfo));
            C3D_DrawElements(GPU_TRIANGLES, (int)c.numIndices, C3D_UNSIGNED_SHORT, c.indices);
        }
        C3D_DepthMap(true, -1.0f, 0.0f);
        actors.drawProps(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, props, texCache, worldTime_, true);
        boss.drawOrbs(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, props, texCache);
    }

    // Pass 3: Translucent Sybil speed afterimages and additive VFX billboards
    const auto* aimgs = vfx.afterimages();
    bool anyAfterimage = false;
    for (int i = 0; i < VfxSystem::kMaxAfterimages; ++i) {
        if (aimgs[i].active) { anyAfterimage = true; break; }
    }
    if (anyAfterimage) {
        C3D_BindProgram(&skelProg_);
        C3D_SetAttrInfo(&skelAttr_);
        C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);
        C3D_CullFace(GPU_CULL_BACK_CCW);
        for (int i = 0; i < VfxSystem::kMaxAfterimages; ++i) {
            if (!aimgs[i].active) continue;
            float dx = aimgs[i].model.r[0].w - sybilModel.r[0].w;
            float dy = aimgs[i].model.r[1].w - sybilModel.r[1].w;
            float dz = aimgs[i].model.r[2].w - sybilModel.r[2].w;
            if (dx * dx + dy * dy + dz * dz < 0.35f * 0.35f) continue;
            float a = 0.42f * (aimgs[i].life / std::max(0.01f, aimgs[i].maxLife));
            sybil.drawSnapshot(proj, view, aimgs[i].model, aimgs[i].skinMtx, aimgs[i].numBones,
                               uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
                               texCache, aimgs[i].r, aimgs[i].g, aimgs[i].b, a);
        }
    }

    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_BindProgram(&worldProg_);
    C3D_SetAttrInfo(&worldAttr_);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldProj_, &proj);
    vfx.drawParticles(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, texCache);

    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_ColorLogicOp(GPU_LOGICOP_COPY);
    C3D_CullFace(GPU_CULL_BACK_CCW);
}

void Renderer::renderTitleEye(C3D_RenderTarget* target, const SkelMesh& sybil, const VfxSystem& vfx,
                              const C3D_Mtx& sybilModel, const C3D_Mtx& view,
                              float fovDeg, float nearZ, float farZ, float iod, float screenDist,
                              TexCache& texCache) {
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, rgb565Clear(0x16, 0x0F, 0x26), 0);
    C3D_FrameDrawOn(target);

    C3D_Mtx proj;
    Mtx_PerspStereoTilt(&proj, C3D_AngleFromDegrees(fovDeg), C3D_AspectRatioTop, nearZ, farZ, iod, screenDist, false);

    C3D_LightEnvBind(nullptr);
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_DepthMap(true, -1.0f, 0.0f);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
    C3D_CullFace(GPU_CULL_BACK_CCW);
    C3D_ColorLogicOp(GPU_LOGICOP_COPY);
    C3D_AlphaTest(false, GPU_GREATER, 0);
    for (int i = 0; i < 6; ++i) C3D_TexEnvInit(C3D_GetTexEnv(i));
    C3D_TexEnvBufUpdate(C3D_Both, 0);
    C3D_TexEnvBufColor(0);
    if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);

    C3D_BindProgram(&skelProg_);
    C3D_SetAttrInfo(&skelAttr_);
    sybil.draw(proj, view, sybilModel,
               uSkelProj_, uSkelView_, uSkelLight_, uSkelAmb_, uSkelDiff_, uSkelBones_,
               texCache, 0.72f, 0.68f, 0.88f, 0.85f, 0.80f, 1.0f);

    C3D_BindProgram(&worldProg_);
    C3D_SetAttrInfo(&worldAttr_);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldProj_, &proj);
    vfx.drawParticles(view, uWorldMV_, uWorldUvOffset_, uWorldColorTint_, texCache);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_ColorLogicOp(GPU_LOGICOP_COPY);
    C3D_CullFace(GPU_CULL_BACK_CCW);
}
