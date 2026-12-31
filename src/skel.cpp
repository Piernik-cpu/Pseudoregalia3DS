#include "skel.h"
#include "asset_path.h"
#include "o3ds_logger.h"
#include <3ds.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace {
char sSkelIoBuf[65536];
} // namespace

namespace {
// Far above any converted asset; a damaged header must not turn into a huge allocation (abort without exceptions)
constexpr uint32_t kMaxBones = 256;
constexpr uint32_t kMaxAnimFrames = 4096;
constexpr uint32_t kMaxBatches = 256;
constexpr uint32_t kMaxPaletteSize = 20;
constexpr uint32_t kMaxBatchElems = 1u << 20;
} // namespace

bool AnimClip::load(const char* assetPath) {
    clear();
    if (loadFile(assetPath)) return true;
    clear();
    return false;
}

bool AnimClip::loadFile(const char* assetPath) {
    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    FILE* f = std::fopen(fullPath, "rb");
    if (!f) {
        O3dsLogger::instance().logAssetError("AnimClip::fopen", 1, fullPath);
        return false;
    }
    std::setvbuf(f, sSkelIoBuf, _IOFBF, sizeof(sSkelIoBuf));
    P3ANHeader hdr{};
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || std::memcmp(hdr.magic, "P3AN", 4) != 0 ||
        hdr.numBones > kMaxBones || hdr.numFrames > kMaxAnimFrames) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("AnimClip::hdr", 2, fullPath);
        return false;
    }
    numBones = hdr.numBones;
    duration = hdr.duration;
    numFrames = hdr.numFrames;
    if (hdr.version >= 2) {
        size_t padFlags = (numBones + 3u) & ~size_t(3u);
        std::vector<uint8_t> rawFlags(padFlags, 0);
        if (std::fread(rawFlags.data(), 1, padFlags, f) != padFlags) {
            std::fclose(f);
            O3dsLogger::instance().logAssetError("AnimClip::flags", 4, fullPath);
            return false;
        }
        boneFlags.assign(rawFlags.begin(), rawFlags.begin() + numBones);
    } else {
        boneFlags.assign(numBones, 0x03u);
    }
    size_t cnt = (size_t)numBones * numFrames;
    frames.resize(cnt);
    if (std::fread(frames.data(), sizeof(P3ANBonePose), cnt, f) != cnt) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("AnimClip::read", 3, fullPath);
        return false;
    }
    std::fclose(f);
    return true;
}

bool SkelMesh::load(const char* assetPath) {
    shutdown();
    if (loadFile(assetPath)) return true;
    shutdown(); // never keep a half-read mesh: isLoaded() would report it as usable
    return false;
}

bool SkelMesh::loadFile(const char* assetPath) {
    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    FILE* f = std::fopen(fullPath, "rb");
    if (!f) {
        O3dsLogger::instance().logAssetError("SkelMesh::fopen", 1, fullPath);
        return false;
    }
    std::setvbuf(f, sSkelIoBuf, _IOFBF, sizeof(sSkelIoBuf));

    P3SKHeader hdr{};
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || std::memcmp(hdr.magic, "P3SK", 4) != 0 ||
        hdr.numBones > kMaxBones || hdr.numBatches > kMaxBatches) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("SkelMesh::hdr", 2, fullPath);
        return false;
    }

    socketBoneIdx_ = (hdr.version >= 2) ? (int)hdr.socketBoneIdx : -1;
    bones_.resize(hdr.numBones);
    prevTrans_.resize(hdr.numBones);
    prevQuat_.resize(hdr.numBones);
    curTrans_.resize(hdr.numBones);
    curQuat_.resize(hdr.numBones);
    globalPose_.resize(hdr.numBones);
    skinMtx_.resize(hdr.numBones);
    lastClip_ = nullptr;
    blendTimer_ = 0.0f;

    if (std::fread(bones_.data(), sizeof(P3SKBone), hdr.numBones, f) != hdr.numBones) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("SkelMesh::bones", 3, fullPath);
        return false;
    }

    batches_.resize(hdr.numBatches);
    totalTris_ = 0;
    for (uint32_t i = 0; i < hdr.numBatches; ++i) {
        P3SKBatchHeader bh{};
        if (std::fread(&bh, sizeof(bh), 1, f) != 1 || bh.paletteSize > kMaxPaletteSize ||
            bh.numVertices > kMaxBatchElems || bh.numIndices > kMaxBatchElems) {
            std::fclose(f);
            O3dsLogger::instance().logAssetError("SkelMesh::bh", 4, fullPath);
            return false;
        }

        size_t vbytes = sizeof(P3SkelVert) * bh.numVertices;
        size_t ibytes = sizeof(uint16_t) * bh.numIndices;
        size_t ibytesAligned = (ibytes + 3) & ~size_t(3);

        Batch& b = batches_[i];
        b.texId = bh.texId;
        b.paletteSize = bh.paletteSize;
        std::memcpy(b.palette, bh.palette, 20);
        b.numIndices = bh.numIndices;
        b.vbo = linearMemAlign(vbytes, 16);
        b.ibo = (uint16_t*)linearMemAlign(ibytesAligned, 16);
        if (!b.vbo || !b.ibo) {
            std::fclose(f);
            O3dsLogger::instance().logAssetError("SkelMesh::oom", int32_t(vbytes + ibytesAligned), fullPath);
            return false;
        }

        if (std::fread(b.vbo, 1, vbytes, f) != vbytes) {
            std::fclose(f);
            O3dsLogger::instance().logAssetError("SkelMesh::vbo", 5, fullPath);
            return false;
        }
        if (std::fread(b.ibo, 1, ibytesAligned, f) != ibytesAligned) {
            std::fclose(f);
            O3dsLogger::instance().logAssetError("SkelMesh::ibo", 6, fullPath);
            return false;
        }
        GSPGPU_FlushDataCache(b.vbo, vbytes);
        GSPGPU_FlushDataCache(b.ibo, ibytesAligned);

        BufInfo_Init(&b.bufInfo);
        BufInfo_Add(&b.bufInfo, b.vbo, sizeof(P3SkelVert), 5, 0x43210);
        totalTris_ += b.numIndices / 3;
    }

    std::fclose(f);
    for (uint32_t i = 0; i < hdr.numBones; ++i) {
        curTrans_[i] = {bones_[i].refTrans[0], bones_[i].refTrans[1], bones_[i].refTrans[2]};
        curQuat_[i] = {bones_[i].refQuat[0], bones_[i].refQuat[1], bones_[i].refQuat[2], bones_[i].refQuat[3]};
        prevTrans_[i] = curTrans_[i];
        prevQuat_[i] = curQuat_[i];
    }
    evalPose(nullptr, 0.0f, true);
    return true;
}

void SkelMesh::shutdown() {
    for (auto& b : batches_) {
        if (b.vbo) linearFree(b.vbo);
        if (b.ibo) linearFree(b.ibo);
    }
    batches_.clear();
    bones_.clear();
    lastClip_ = nullptr;
}

void SkelMesh::preloadTextures(TexCache& texCache, bool pinTextures) const {
    for (const auto& b : batches_) {
        if (b.texId >= 0) texCache.preload(b.texId, pinTextures);
    }
}

void SkelMesh::evalPose(const AnimClip* clip, float timeSec, bool loop, float dt, bool retro15Hz) {
    uint32_t nb = (uint32_t)bones_.size();
    if (nb == 0) return;

    if (clip != lastClip_) {
        if (lastClip_ != nullptr) {
            prevTrans_ = curTrans_;
            prevQuat_ = curQuat_;
            blendTimer_ = kBlendDur;
        }
        lastClip_ = clip;
    } else if (blendTimer_ > 0.0f) {
        blendTimer_ = std::max(0.0f, blendTimer_ - dt);
    }

    float evalTime = retro15Hz ? (std::floor(timeSec * 15.0f) / 15.0f) : timeSec;
    uint32_t f0 = 0, f1 = 0;
    float alpha = 0.0f;

    if (clip && clip->numFrames > 1 && clip->numBones == nb) {
        float t = evalTime;
        if (loop && clip->duration > 0.0f) {
            t = std::fmod(t, clip->duration);
            if (t < 0.0f) t += clip->duration;
        } else {
            t = std::clamp(t, 0.0f, clip->duration);
        }
        float fpos = (clip->duration > 0.0f) ? (t / clip->duration) * (clip->numFrames - 1) : 0.0f;
        f0 = (uint32_t)fpos;
        if (f0 >= clip->numFrames - 1) {
            f0 = f1 = clip->numFrames - 1;
            alpha = 0.0f;
        } else {
            f1 = f0 + 1;
            alpha = fpos - float(f0);
        }
    }

    float blendAlpha = (blendTimer_ > 0.0f) ? (1.0f - (blendTimer_ / kBlendDur)) : 1.0f;

    for (uint32_t i = 0; i < nb; ++i) {
        Vec3 tr{bones_[i].refTrans[0], bones_[i].refTrans[1], bones_[i].refTrans[2]};
        Quat qr{bones_[i].refQuat[0], bones_[i].refQuat[1], bones_[i].refQuat[2], bones_[i].refQuat[3]};

        if (clip && clip->numFrames > 0 && clip->numBones == nb) {
            uint8_t bf = (i < clip->boneFlags.size()) ? clip->boneFlags[i] : 0x03u;
            const P3ANBonePose& p0 = clip->frames[f0 * nb + i];
            const P3ANBonePose& p1 = clip->frames[f1 * nb + i];
            if (bf & 1u) {
                tr = {
                    p0.trans[0] + (p1.trans[0] - p0.trans[0]) * alpha,
                    p0.trans[1] + (p1.trans[1] - p0.trans[1]) * alpha,
                    p0.trans[2] + (p1.trans[2] - p0.trans[2]) * alpha,
                };
            }
            if (bf & 2u) {
                qr = nlerp(
                    {p0.quat[0], p0.quat[1], p0.quat[2], p0.quat[3]},
                    {p1.quat[0], p1.quat[1], p1.quat[2], p1.quat[3]},
                    alpha
                );
            }
        }

        if (blendAlpha < 1.0f) {
            tr = {
                prevTrans_[i].x + (tr.x - prevTrans_[i].x) * blendAlpha,
                prevTrans_[i].y + (tr.y - prevTrans_[i].y) * blendAlpha,
                prevTrans_[i].z + (tr.z - prevTrans_[i].z) * blendAlpha,
            };
            qr = nlerp(prevQuat_[i], qr, blendAlpha);
        }

        curTrans_[i] = tr;
        curQuat_[i] = qr;

        Vec3 sc{bones_[i].refScale[0], bones_[i].refScale[1], bones_[i].refScale[2]};
        Mat3x4 local = mat3x4FromTRS(tr, qr, sc);
        int32_t parent = bones_[i].parent;
        globalPose_[i] = (parent >= 0 && parent < (int32_t)i) ? mulMat3x4(globalPose_[parent], local) : local;

        Mat3x4 invB{};
        std::memcpy(invB.m, bones_[i].invBind, sizeof(invB.m));
        skinMtx_[i] = mulMat3x4(globalPose_[i], invB);
        bool finite = true;
        for (int m = 0; m < 12; ++m) {
            if (!std::isfinite(skinMtx_[i].m[m])) { finite = false; break; }
        }
        if (!finite) {
            static bool sLoggedNanMtx = false;
            if (!sLoggedNanMtx) {
                sLoggedNanMtx = true;
                O3dsLogger::instance().logAssetError("SkelMesh::nan_mtx", int32_t(i), "");
            }
            skinMtx_[i] = Mat3x4{{
                1.0f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f
            }};
        }
    }
}

void SkelMesh::getBoneWorldMatrix(int boneIdx, const C3D_Mtx& model, C3D_Mtx& out) const {
    if (boneIdx < 0 || boneIdx >= (int)globalPose_.size()) {
        out = model;
        return;
    }
    const float* bm = globalPose_[boneIdx].m;
    C3D_Mtx local;
    local.r[0] = FVec4_New(bm[0], bm[1], bm[2], bm[3]);
    local.r[1] = FVec4_New(bm[4], bm[5], bm[6], bm[7]);
    local.r[2] = FVec4_New(bm[8], bm[9], bm[10], bm[11]);
    local.r[3] = FVec4_New(0.0f,  0.0f,  0.0f,  1.0f);
    Mtx_Multiply(&out, &model, &local);
}

void SkelMesh::draw(const C3D_Mtx& proj, const C3D_Mtx& view, const C3D_Mtx& model,
                    int uLocProj, int uLocView, int uLocLight, int uLocAmb, int uLocDiff, int uLocBones,
                    TexCache& texCache,
                    float ambR, float ambG, float ambB,
                    float diffR, float diffG, float diffB) const {
    drawWithSkin(proj, view, model, skinMtx_.data(), (uint32_t)skinMtx_.size(),
                 uLocProj, uLocView, uLocLight, uLocAmb, uLocDiff, uLocBones,
                 texCache, ambR, ambG, ambB, diffR, diffG, diffB);
}

void SkelMesh::drawWithSkin(const C3D_Mtx& proj, const C3D_Mtx& view, const C3D_Mtx& model,
                            const Mat3x4* skin, uint32_t skinBones,
                            int uLocProj, int uLocView, int uLocLight, int uLocAmb, int uLocDiff, int uLocBones,
                            TexCache& texCache,
                            float ambR, float ambG, float ambB,
                            float diffR, float diffG, float diffB) const {
    if (batches_.empty() || !skin || skinBones == 0) return;
    C3D_Mtx mv;
    Mtx_Multiply(&mv, &view, &model);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLocProj, &proj);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLocView, &mv);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocLight, 0.35f, 0.70f, 0.62f, 0.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocAmb,   ambR, ambG, ambB, 1.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocDiff,  diffR, diffG, diffB, 1.0f);

    C3D_LightEnvBind(nullptr);
    C3D_TexEnvBufUpdate(C3D_Both, 0);
    C3D_TexEnvBufColor(0);

    static constexpr float kIdentity3x4[12] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
    };

    int16_t boundTexId = -32768;
    for (const auto& b : batches_) {
        C3D_FVec* bonePtr = C3D_FVUnifWritePtr(GPU_VERTEX_SHADER, uLocBones, int(b.paletteSize) * 3);
        for (uint8_t k = 0; k < b.paletteSize; ++k) {
            uint8_t bi = b.palette[k];
            const float* bm = (bi < skinBones) ? skin[bi].m : kIdentity3x4;
            bonePtr[k * 3 + 0] = FVec4_New(bm[0], bm[1], bm[2], bm[3]);
            bonePtr[k * 3 + 1] = FVec4_New(bm[4], bm[5], bm[6], bm[7]);
            bonePtr[k * 3 + 2] = FVec4_New(bm[8], bm[9], bm[10], bm[11]);
        }

        if (b.texId != boundTexId) {
            boundTexId = b.texId;
            C3D_Tex* tex = texCache.get(b.texId);
            C3D_TexEnv* env0 = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env0);
            C3D_TexEnvOpRgb(env0, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
            C3D_TexEnvOpAlpha(env0, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA);
            if (tex) {
                C3D_TexBind(0, tex);
                C3D_TexEnvSrc(env0, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env0, C3D_RGB, GPU_MODULATE);
                C3D_TexEnvSrc(env0, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env0, C3D_Alpha, GPU_REPLACE);
                if (texCache.hasAlpha(b.texId)) {
                    C3D_AlphaTest(true, GPU_GREATER, 0x40);
                } else {
                    C3D_AlphaTest(false, GPU_GREATER, 0);
                }
            } else {
                if (b.texId >= 0) {
                    O3dsLogger::instance().logAssetError("SkelMesh::tex_miss", b.texId, "");
                }
                if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);
                C3D_TexEnvSrc(env0, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env0, C3D_Both, GPU_REPLACE);
                C3D_AlphaTest(false, GPU_GREATER, 0);
            }
        }

        C3D_SetBufInfo(const_cast<C3D_BufInfo*>(&b.bufInfo));
        C3D_DrawElements(GPU_TRIANGLES, (int)b.numIndices, C3D_UNSIGNED_SHORT, b.ibo);
    }
    C3D_AlphaTest(false, GPU_GREATER, 0);
}

void SkelMesh::drawSnapshot(const C3D_Mtx& proj, const C3D_Mtx& view, const C3D_Mtx& model,
                            const Mat3x4* snapshotSkin, uint32_t snapBones,
                            int uLocProj, int uLocView, int uLocLight, int uLocAmb, int uLocDiff, int uLocBones,
                            TexCache& texCache,
                            float r, float g, float b, float alpha) const {
    if (batches_.empty() || !snapshotSkin || snapBones == 0) return;
    C3D_Mtx mv;
    Mtx_Multiply(&mv, &view, &model);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLocProj, &proj);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLocView, &mv);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocLight, 0.0f, 1.0f, 0.0f, 0.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocAmb,   r * alpha, g * alpha, b * alpha, alpha);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocDiff,  0.0f, 0.0f, 0.0f, 1.0f);

    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
    C3D_AlphaTest(false, GPU_GREATER, 0);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);

    if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);
    C3D_TexEnv* env0 = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env0);
    C3D_TexEnvSrc(env0, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env0, C3D_Both, GPU_REPLACE);

    for (const auto& bt : batches_) {
        for (uint8_t k = 0; k < bt.paletteSize; ++k) {
            uint32_t bi = std::min<uint32_t>(bt.palette[k], snapBones - 1);
            const float* bm = snapshotSkin[bi].m;
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocBones + k * 3 + 0, bm[0], bm[1], bm[2], bm[3]);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocBones + k * 3 + 1, bm[4], bm[5], bm[6], bm[7]);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocBones + k * 3 + 2, bm[8], bm[9], bm[10], bm[11]);
        }
        C3D_SetBufInfo(const_cast<C3D_BufInfo*>(&bt.bufInfo));
        C3D_DrawElements(GPU_TRIANGLES, (int)bt.numIndices, C3D_UNSIGNED_SHORT, bt.ibo);
    }
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}
