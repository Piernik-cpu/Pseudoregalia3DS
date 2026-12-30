#include "vfx.h"
#include "tex_cache.h"
#include <3ds.h>
#include <cmath>
#include <cstring>
#include <algorithm>

static uint32_t gVfxRng = 0x13579BDFu;
float VfxSystem::randf(float lo, float hi) {
    gVfxRng ^= gVfxRng << 13;
    gVfxRng ^= gVfxRng >> 17;
    gVfxRng ^= gVfxRng << 5;
    float t = (gVfxRng & 0xFFFFu) / 65535.0f;
    return lo + (hi - lo) * t;
}

bool VfxSystem::init() {
    vbo_ = (P3WorldVert*)linearMemAlign(sizeof(P3WorldVert) * kMaxParticles * 6, 16);
    if (!vbo_) return false;
    BufInfo_Init(&bufInfo_);
    BufInfo_Add(&bufInfo_, vbo_, sizeof(P3WorldVert), 4, 0x3210);

    // Procedural 64x64 2x2 sprite atlas (RGBA8 in PICA200 8x8 Morton tile order)
    if (C3D_TexInit(&spriteTex_, 64, 64, GPU_RGBA8)) {
        u32* buf = (u32*)linearMemAlign(64 * 64 * 4, 16);
        if (buf) {
            auto sampleTile = [](int tile, float u, float v) -> float {
                // u, v in [-1, 1]
                float r = std::sqrt(u * u + v * v);
                if (tile == 0) {
                    // (0,0) Soft radial glow circle
                    float t = std::clamp(1.0f - r, 0.0f, 1.0f);
                    return t * t * std::sqrt(t);
                } else if (tile == 1) {
                    // (1,0) Soft smoke/dust puff (3 overlapping soft lobes)
                    auto lobe = [](float x, float y, float cx, float cy, float rad) {
                        float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / rad;
                        float t = std::clamp(1.0f - d, 0.0f, 1.0f);
                        return t * t;
                    };
                    float a = std::max({lobe(u, v, 0.0f, -0.05f, 0.78f),
                                        lobe(u, v, -0.26f, 0.14f, 0.56f),
                                        lobe(u, v, 0.26f, 0.12f, 0.56f)});
                    float outer = std::clamp((0.95f - r) / 0.25f, 0.0f, 1.0f);
                    return std::clamp(a * outer, 0.0f, 1.0f);
                } else if (tile == 2) {
                    // (0,1) 4-point star / spark flare
                    float core = std::clamp(1.0f - r * 1.8f, 0.0f, 1.0f);
                    float sx = std::clamp(1.0f - std::abs(v) * 6.5f, 0.0f, 1.0f) *
                               std::clamp(1.0f - std::abs(u) * 1.05f, 0.0f, 1.0f);
                    float sy = std::clamp(1.0f - std::abs(u) * 6.5f, 0.0f, 1.0f) *
                               std::clamp(1.0f - std::abs(v) * 1.05f, 0.0f, 1.0f);
                    float outer = std::clamp((0.95f - r) / 0.20f, 0.0f, 1.0f);
                    return std::clamp((core * core + (sx + sy) * 0.85f) * outer, 0.0f, 1.0f);
                } else {
                    // (1,1) Soft crescent / angular shard
                    float d = std::abs(u) * 1.15f + std::abs(v) * 0.85f;
                    float edge = std::clamp((0.88f - d) * 3.5f, 0.0f, 1.0f);
                    float outer = std::clamp((0.95f - r) / 0.18f, 0.0f, 1.0f);
                    return std::clamp(edge * outer, 0.0f, 1.0f);
                }
            };

            for (int y = 0; y < 64; ++y) {
                for (int x = 0; x < 64; ++x) {
                    int tx = x >> 5;
                    int ty = y >> 5;
                    int tile = (ty << 1) | tx;
                    float u = ((x & 31) + 0.5f) / 16.0f - 1.0f;
                    float v = ((y & 31) + 0.5f) / 16.0f - 1.0f;
                    u8 a = (u8)std::clamp(int(sampleTile(tile, u, v) * 255.0f + 0.5f), 0, 255);

                    int tileIdx = (y >> 3) * 8 + (x >> 3);
                    int lx = x & 7;
                    int ly = y & 7;
                    int morton = (lx & 1) | ((ly & 1) << 1) |
                                 ((lx & 2) << 1) | ((ly & 2) << 2) |
                                 ((lx & 4) << 2) | ((ly & 4) << 3);
                    buf[tileIdx * 64 + morton] = 0xFFFFFF00u | u32(a);
                }
            }
            GSPGPU_FlushDataCache(buf, 64 * 64 * 4);
            C3D_TexUpload(&spriteTex_, buf);
            C3D_TexFlush(&spriteTex_);
            linearFree(buf);
            C3D_TexSetFilter(&spriteTex_, GPU_LINEAR, GPU_LINEAR);
            C3D_TexSetWrap(&spriteTex_, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            spriteTexReady_ = true;
        }
    }

    clear();
    return true;
}

void VfxSystem::shutdown() {
    if (spriteTexReady_) {
        C3D_TexDelete(&spriteTex_);
        spriteTexReady_ = false;
    }
    if (vbo_) { linearFree(vbo_); vbo_ = nullptr; }
}

void VfxSystem::clear() {
    for (int i = 0; i < kMaxParticles; ++i) pool_[i].active = false;
    for (int i = 0; i < kMaxAfterimages; ++i) afterimages_[i].active = false;
    activeVerts_ = 0;
    alphaVerts_ = 0;
    addVerts_ = 0;
}

void VfxSystem::emit(const Vec3& pos, const Vec3& vel, float life, float s0, float s1,
                     float grav, u8 r, u8 g, u8 b, u8 a,
                     uint8_t spriteTile, bool additive) {
    int dst = -1;
    int oldest = 0;
    float minLife = 1e30f;
    for (int i = 0; i < kMaxParticles; ++i) {
        if (!pool_[i].active) {
            dst = i;
            break;
        }
        if (pool_[i].life < minLife) {
            minLife = pool_[i].life;
            oldest = i;
        }
    }
    if (dst < 0) dst = oldest;
    Particle& p = pool_[dst];
    p.active = true;
    p.pos = pos;
    p.vel = vel;
    p.life = life;
    p.maxLife = life;
    p.size0 = s0;
    p.size1 = s1;
    p.gravity = grav;
    p.r = r; p.g = g; p.b = b; p.a = a;
    p.spriteTile = spriteTile;
    p.additive = additive;
}

void VfxSystem::update(float dt) {
    for (int i = 0; i < kMaxParticles; ++i) {
        Particle& p = pool_[i];
        if (!p.active) continue;
        p.life -= dt;
        if (p.life <= 0.0f) { p.active = false; continue; }
        p.vel.y -= p.gravity * dt;
        p.pos += p.vel * dt;
    }
    for (int i = 0; i < kMaxAfterimages; ++i) {
        if (!afterimages_[i].active) continue;
        afterimages_[i].life -= dt;
        if (afterimages_[i].life <= 0.0f) afterimages_[i].active = false;
    }
}

void VfxSystem::buildBillboards(const Vec3& camRight, const Vec3& camUp) {
    if (!vbo_) return;
    int vi = 0;
    auto writePass = [&](bool wantAdditive) {
        for (int i = 0; i < kMaxParticles; ++i) {
            const Particle& p = pool_[i];
            if (!p.active || p.additive != wantAdditive) continue;
            float t = 1.0f - (p.life / std::max(0.001f, p.maxLife));
            float sz = (p.size0 + (p.size1 - p.size0) * t) * 0.5f;
            u8 alpha = (u8)std::clamp(int(p.a * (1.0f - t)), 0, 255);

            Vec3 rx = camRight * sz;
            Vec3 uy = camUp * sz;
            Vec3 p0 = p.pos - rx - uy;
            Vec3 p1 = p.pos + rx - uy;
            Vec3 p2 = p.pos + rx + uy;
            Vec3 p3 = p.pos - rx + uy;

            int tx = p.spriteTile & 1;
            int ty = (p.spriteTile >> 1) & 1;
            float u0 = tx * 0.5f + 0.015625f;
            float u1 = (tx + 1) * 0.5f - 0.015625f;
            float v0 = ty * 0.5f + 0.015625f;
            float v1 = (ty + 1) * 0.5f - 0.015625f;

            const Vec3 pts[6] = {p0, p1, p2, p0, p2, p3};
            const float uvs[6][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v0}, {u1, v1}, {u0, v1}};
            for (int k = 0; k < 6; ++k) {
                P3WorldVert& v = vbo_[vi++];
                v.pos[0] = pts[k].x; v.pos[1] = pts[k].y; v.pos[2] = pts[k].z;
                v.nrm[0] = 0; v.nrm[1] = 127; v.nrm[2] = 0; v.nrm[3] = 0;
                v.col[0] = p.r; v.col[1] = p.g; v.col[2] = p.b; v.col[3] = alpha;
                v.uv[0] = uvs[k][0]; v.uv[1] = uvs[k][1];
            }
        }
    };

    writePass(false);
    alphaVerts_ = vi;
    writePass(true);
    addVerts_ = vi - alphaVerts_;
    activeVerts_ = vi;
    if (activeVerts_ > 0) {
        GSPGPU_FlushDataCache(vbo_, sizeof(P3WorldVert) * activeVerts_);
    }
}

void VfxSystem::drawParticles(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint, TexCache& texCache) const {
    if (!vbo_ || activeVerts_ <= 0) return;
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldMV, &view);
    if (uWorldUvOffset >= 0) C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldUvOffset, 0.0f, 0.0f, 0.0f, 0.0f);
    if (uWorldColorTint >= 0) C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldColorTint, 1.0f, 1.0f, 1.0f, 1.0f);

    C3D_CullFace(GPU_CULL_NONE);
    C3D_AlphaTest(false, GPU_GREATER, 0);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);

    if (spriteTexReady_) C3D_TexBind(0, const_cast<C3D_Tex*>(&spriteTex_));
    else if (C3D_Tex* wt = texCache.whiteTex()) C3D_TexBind(0, wt);

    C3D_TexEnv* env0 = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env0);
    C3D_TexEnvSrc(env0, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env0, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvSrc(env0, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env0, C3D_Alpha, GPU_MODULATE);

    C3D_SetBufInfo(const_cast<C3D_BufInfo*>(&bufInfo_));
    if (alphaVerts_ > 0) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
        C3D_DrawArrays(GPU_TRIANGLES, 0, alphaVerts_);
    }
    if (addVerts_ > 0) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
        C3D_DrawArrays(GPU_TRIANGLES, alphaVerts_, addVerts_);
    }
}

void VfxSystem::spawnDust(const Vec3& pos, int count) {
    for (int i = 0; i < count; ++i) {
        Vec3 v{randf(-1.2f, 1.2f), randf(0.4f, 1.6f), randf(-1.2f, 1.2f)};
        emit(pos + Vec3{randf(-0.2f, 0.2f), 0.1f, randf(-0.2f, 0.2f)}, v,
             randf(0.24f, 0.40f), 0.16f, 0.34f, 0.5f, 200, 195, 215, 140, 1, false);
    }
}

void VfxSystem::spawnSparks(const Vec3& pos, int count, u8 r, u8 g, u8 b) {
    for (int i = 0; i < count; ++i) {
        Vec3 v{randf(-3.2f, 3.2f), randf(1.2f, 4.0f), randf(-3.2f, 3.2f)};
        emit(pos, v, randf(0.18f, 0.35f), 0.14f, 0.05f, 9.0f, r, g, b, 255, 2, true);
    }
}

void VfxSystem::spawnKickRing(const Vec3& pos) {
    for (int i = 0; i < 8; ++i) {
        float a = 6.2831853f * (i / 8.0f);
        emit(pos, Vec3{std::cos(a) * 2.6f, randf(-0.4f, 1.4f), std::sin(a) * 2.6f},
             0.28f, 0.22f, 0.07f, 0.0f, 255, 215, 95, 240, 2, true);
    }
}

void VfxSystem::spawnSlashArc(const Vec3& pos, float yaw, int comboStep, bool tier2, bool tier3) {
    int cnt = tier2 ? 11 : 8;
    u8 r = tier3 ? 255 : (tier2 ? 255 : 210);
    u8 g = tier3 ? 190 : (tier2 ? 235 : 230);
    u8 b = tier3 ? 95  : (tier2 ? 140 : 255);
    float rad = tier2 ? 1.75f : 1.25f;
    float baseA = yaw - 1.15f;
    for (int i = 0; i < cnt; ++i) {
        float frac = i / float(cnt - 1);
        float a = (comboStep == 2) ? (baseA + 2.3f * (1.0f - frac)) : (baseA + 2.3f * frac);
        Vec3 p = pos + Vec3{std::sin(a) * rad, (comboStep == 3 ? (frac - 0.5f) * 0.6f : 0.0f), std::cos(a) * rad};
        emit(p, Vec3{std::sin(a) * 1.4f, 0.2f, std::cos(a) * 1.4f}, 0.18f, 0.30f, 0.06f, 0.0f, r, g, b, 245, 3, true);
    }
}

void VfxSystem::spawnHitBurst(const Vec3& pos, u8 r, u8 g, u8 b) {
    spawnSparks(pos, 8, r, g, b);
    emit(pos, {0, 0, 0}, 0.18f, 0.35f, 1.05f, 0.0f, r, g, b, 220, 2, true);
}

void VfxSystem::spawnDeathBurst(const Vec3& pos) {
    for (int i = 0; i < 14; ++i) {
        Vec3 v{randf(-4.5f, 4.5f), randf(0.5f, 5.2f), randf(-4.5f, 4.5f)};
        emit(pos, v, randf(0.35f, 0.65f), 0.32f, 0.07f, 6.5f, 255, 130, 190, 240, 2, true);
    }
}

void VfxSystem::spawnSparkle(const Vec3& pos, int count, u8 r, u8 g, u8 b) {
    for (int i = 0; i < count; ++i) {
        emit(pos + Vec3{randf(-0.6f, 0.6f), randf(0.1f, 0.9f), randf(-0.6f, 0.6f)},
             Vec3{randf(-0.6f, 0.6f), randf(1.2f, 2.8f), randf(-0.6f, 0.6f)},
             randf(0.45f, 0.85f), 0.22f, 0.05f, 0.0f, r, g, b, 245, 0, true);
    }
}

void VfxSystem::spawnHealRing(const Vec3& pos) {
    for (int i = 0; i < 10; ++i) {
        float a = 6.2831853f * (i / 10.0f);
        emit(pos + Vec3{std::cos(a) * 0.65f, 0.2f, std::sin(a) * 0.65f},
             Vec3{0.0f, 2.8f, 0.0f}, 0.55f, 0.22f, 0.07f, 0.0f, 130, 235, 255, 220, 0, true);
    }
}

void VfxSystem::spawnShards(const Vec3& pos, int count, u8 r, u8 g, u8 b) {
    for (int i = 0; i < count; ++i) {
        emit(pos + Vec3{randf(-0.4f, 0.4f), randf(-0.3f, 0.5f), randf(-0.4f, 0.4f)},
             Vec3{randf(-3.8f, 3.8f), randf(1.8f, 5.4f), randf(-3.8f, 3.8f)},
             randf(0.45f, 0.75f), 0.26f, 0.12f, 14.0f, r, g, b, 235, 3, false);
    }
}

void VfxSystem::spawnBubblePop(const Vec3& pos) {
    for (int i = 0; i < 10; ++i) {
        float a = 6.2831853f * (i / 10.0f);
        emit(pos, Vec3{std::cos(a) * 2.8f, randf(-1.5f, 2.5f), std::sin(a) * 2.8f},
             0.32f, 0.24f, 0.06f, 1.5f, 125, 235, 255, 235, 0, true);
    }
}

void VfxSystem::spawnWarpVortex(const Vec3& pos) {
    for (int i = 0; i < 12; ++i) {
        float a = 6.2831853f * (i / 12.0f);
        emit(pos + Vec3{std::cos(a) * 0.9f, randf(0.2f, 2.2f), std::sin(a) * 0.9f},
             Vec3{-std::cos(a) * 1.4f, randf(0.2f, 1.2f), -std::sin(a) * 1.4f},
             0.45f, 0.30f, 0.05f, 0.0f, 215, 130, 255, 240, 0, true);
    }
}

void VfxSystem::spawnTrail(const Vec3& pos, u8 r, u8 g, u8 b) {
    emit(pos, {randf(-0.2f, 0.2f), randf(-0.2f, 0.2f), randf(-0.2f, 0.2f)},
         0.20f, 0.24f, 0.05f, 0.0f, r, g, b, 195, 0, true);
}

void VfxSystem::spawnDreamMotes(float dt) {
    moteTimer_ += dt;
    if (moteTimer_ >= 0.14f) {
        moteTimer_ = 0.0f;
        emit(Vec3{randf(-2.4f, 2.4f), randf(-0.2f, 1.4f), randf(-0.9f, 1.4f)},
             Vec3{randf(-0.10f, 0.10f), randf(0.18f, 0.42f), randf(-0.08f, 0.08f)},
             randf(1.8f, 3.0f), randf(0.06f, 0.11f), 0.025f, 0.0f, 240, 215, 255, 165, 0, true);
    }
}

void VfxSystem::spawnPortalMote(const Vec3& pos) {
    emit(pos, Vec3{randf(-0.18f, 0.18f), randf(0.35f, 0.85f), randf(-0.18f, 0.18f)},
         randf(0.8f, 1.4f), 0.14f, 0.04f, 0.0f, 175, 200, 255, 165, 0, true);
}

void VfxSystem::pushAfterimage(const C3D_Mtx& model, const Mat3x4* skinMtx, uint32_t numBones,
                               float r, float g, float b) {
    Afterimage& ai = afterimages_[nextAfterimage_];
    nextAfterimage_ = (nextAfterimage_ + 1) % kMaxAfterimages;
    ai.active = true;
    ai.life = 0.24f;
    ai.maxLife = 0.24f;
    ai.r = r; ai.g = g; ai.b = b;
    ai.model = model;
    ai.numBones = std::min<uint32_t>(numBones, 80);
    std::memcpy(ai.skinMtx, skinMtx, sizeof(Mat3x4) * ai.numBones);
}
