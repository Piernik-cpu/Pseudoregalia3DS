#include "prop_mesh.h"
#include "o3ds_logger.h"
#include <3ds.h>
#include <cstdio>
#include <cstring>

const char* PropMeshCache::pathForId(int id) {
    static const char* kPaths[(int)PropId::Count] = {
        "romfs:/props/sky_sphere.p3sm",
        "romfs:/props/upgrade_orb.p3sm",
        "romfs:/props/jump_bubble.p3sm",
        "romfs:/props/silver_orb.p3sm",
        "romfs:/props/enemy_orb.p3sm",
        "romfs:/props/bounce_hitter.p3sm",
        "romfs:/props/hp_hitable.p3sm",
        "romfs:/props/trial_gate.p3sm",
        "romfs:/props/force_wall.p3sm",
        "romfs:/props/save_crystal.p3sm",
        "romfs:/props/small_key.p3sm",
        "romfs:/props/big_key.p3sm",
        "romfs:/props/locked_door.p3sm",
        "romfs:/props/door_lock.p3sm",
        "romfs:/props/axe_swing.p3sm",
        "romfs:/props/axe_top.p3sm",
        "romfs:/props/stalactite.p3sm",
        "romfs:/props/chain_plane.p3sm",
        "romfs:/props/climb_pole.p3sm",
        "romfs:/props/moving_block.p3sm",
        "romfs:/props/first_mirror.p3sm",
        "romfs:/props/rest_chair.p3sm",
        "romfs:/props/breakable_block.p3sm",
        "romfs:/props/main_weapon.p3sm",
        "romfs:/props/keeper_sword.p3sm",
        "romfs:/props/lever.p3sm",
        "romfs:/props/megadoor.p3sm",
    };
    if (id < 0 || id >= (int)PropId::Count) return nullptr;
    return kPaths[id];
}

bool PropMeshCache::init() {
    for (int i = 0; i < (int)PropId::Count; ++i) {
        props_[i] = PropMesh{};
    }
    return true;
}

void PropMeshCache::shutdown() {
    for (int i = 0; i < (int)PropId::Count; ++i) {
        if (props_[i].vbo) linearFree(props_[i].vbo);
        if (props_[i].ibo) linearFree(props_[i].ibo);
        props_[i] = PropMesh{};
    }
}

bool PropMeshCache::ensureLoaded(int id, TexCache& texCache) {
    if (id < 0 || id >= (int)PropId::Count) return false;
    if (props_[id].loaded) return true;
    const char* path = pathForId(id);
    if (!path) return false;

    FILE* f = std::fopen(path, "rb");
    if (!f) {
        O3dsLogger::instance().logAssetError("PropMesh::fopen", id, path);
        return false;
    }
    P3SMHeader hdr{};
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || std::memcmp(hdr.magic, "P3SM", 4) != 0) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("PropMesh::hdr", id, path);
        return false;
    }

    size_t vbytes = sizeof(P3WorldVert) * hdr.numVertices;
    size_t ibytes = sizeof(uint16_t) * hdr.numIndices;
    size_t ibytesAligned = (ibytes + 3) & ~size_t(3);

    void* vbo = linearMemAlign(vbytes, 16);
    uint16_t* ibo = (uint16_t*)linearMemAlign(ibytesAligned, 16);
    if (!vbo || !ibo) {
        if (vbo) linearFree(vbo);
        if (ibo) linearFree(ibo);
        std::fclose(f);
        O3dsLogger::instance().logAssetError("PropMesh::oom", id, path);
        return false;
    }
    if (std::fread(vbo, 1, vbytes, f) != vbytes || std::fread(ibo, 1, ibytesAligned, f) != ibytesAligned) {
        linearFree(vbo);
        linearFree(ibo);
        std::fclose(f);
        O3dsLogger::instance().logAssetError("PropMesh::read", id, path);
        return false;
    }
    std::fclose(f);
    GSPGPU_FlushDataCache(vbo, vbytes);
    GSPGPU_FlushDataCache(ibo, ibytesAligned);

    PropMesh& pm = props_[id];
    pm.texId = hdr.texId;
    pm.blendMode = hdr.blendMode;
    pm.flags = hdr.flags;
    pm.numIndices = hdr.numIndices;
    if (hdr.numVertices > 0) {
        const P3WorldVert* verts = (const P3WorldVert*)vbo;
        Vec3 mn{verts[0].pos[0], verts[0].pos[1], verts[0].pos[2]};
        Vec3 mx = mn;
        for (uint32_t vi = 1; vi < hdr.numVertices; ++vi) {
            mn.x = std::min(mn.x, verts[vi].pos[0]);
            mn.y = std::min(mn.y, verts[vi].pos[1]);
            mn.z = std::min(mn.z, verts[vi].pos[2]);
            mx.x = std::max(mx.x, verts[vi].pos[0]);
            mx.y = std::max(mx.y, verts[vi].pos[1]);
            mx.z = std::max(mx.z, verts[vi].pos[2]);
        }
        pm.localMin = mn;
        pm.localMax = mx;
    }
    pm.vbo = vbo;
    pm.ibo = ibo;
    BufInfo_Init(&pm.bufInfo);
    BufInfo_Add(&pm.bufInfo, vbo, sizeof(P3WorldVert), 4, 0x3210);
    pm.loaded = true;
    if (pm.texId >= 0) texCache.preload(pm.texId);
    return true;
}

void PropMeshCache::preloadAll(TexCache& texCache) {
    for (int i = 0; i < (int)PropId::Count; ++i) {
        ensureLoaded(i, texCache);
    }
}

const PropMesh* PropMeshCache::get(int id) const {
    if (id < 0 || id >= (int)PropId::Count || !props_[id].loaded) return nullptr;
    return &props_[id];
}

void PropMeshCache::draw(int id, const C3D_Mtx& view, const C3D_Mtx& model,
                         int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                         TexCache& texCache,
                         float tintR, float tintG, float tintB, float tintA,
                         float uvOffX, float uvOffY) const {
    const PropMesh* pm = get(id);
    if (!pm) return;

    C3D_Mtx mv;
    Mtx_Multiply(&mv, &view, &model);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uWorldMV, &mv);
    if (uWorldUvOffset >= 0) C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldUvOffset, uvOffX, uvOffY, 0.0f, 0.0f);
    if (uWorldColorTint >= 0) C3D_FVUnifSet(GPU_VERTEX_SHADER, uWorldColorTint, tintR, tintG, tintB, tintA);

    C3D_CullFace((pm->flags & 4) ? GPU_CULL_NONE : GPU_CULL_BACK_CCW);
    if (pm->flags & 2) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
        C3D_AlphaTest(false, GPU_GREATER, 0);
    } else if (pm->blendMode == 2) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
        C3D_AlphaTest(false, GPU_GREATER, 0);
    } else if (pm->blendMode == 1) {
        C3D_ColorLogicOp(GPU_LOGICOP_COPY);
        C3D_AlphaTest(true, GPU_GREATER, 0x60);
    } else {
        C3D_ColorLogicOp(GPU_LOGICOP_COPY);
        C3D_AlphaTest(false, GPU_GREATER, 0);
    }

    C3D_Tex* tex = (pm->texId >= 0) ? texCache.get(pm->texId) : nullptr;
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

    C3D_SetBufInfo(const_cast<C3D_BufInfo*>(&pm->bufInfo));
    C3D_DrawElements(GPU_TRIANGLES, (int)pm->numIndices, C3D_UNSIGNED_SHORT, pm->ibo);
}
