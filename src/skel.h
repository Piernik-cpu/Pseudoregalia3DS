#pragma once
#include "formats.h"
#include "math3d.h"
#include "tex_cache.h"
#include <citro3d.h>
#include <vector>

struct AnimClip {
    uint32_t numBones = 0;
    float duration = 1.0f;
    uint32_t numFrames = 0;
    std::vector<uint8_t> boneFlags; // bit 0: animated trans, bit 1: animated rot
    std::vector<P3ANBonePose> frames;

    bool load(const char* romfsPath);
    bool loadFile(const char* assetPath);
    void clear() { numBones = 0; numFrames = 0; boneFlags.clear(); frames.clear(); }
};

class SkelMesh {
public:
    bool load(const char* romfsPath);
    void shutdown();

    bool isLoaded() const { return !batches_.empty(); }
    int socketBoneIdx() const { return socketBoneIdx_; }

    // Preload all batch textures outside C3D_FrameBegin..C3D_FrameEnd
    void preloadTextures(TexCache& texCache, bool pinTextures = false) const;

    // Evaluate pose ONCE per frame with crossfade blending & optional 15Hz retro quantization
    void evalPose(const AnimClip* clip, float timeSec, bool loop, float dt = 1.0f / 60.0f, bool retro15Hz = false);

    // Get world-space matrix of any bone (e.g. handSlot_R for mainWeapon attachment)
    void getBoneWorldMatrix(int boneIdx, const C3D_Mtx& model, C3D_Mtx& out) const;

    const Mat3x4* skinMatrices() const { return skinMtx_.data(); }

    // Draw using already-evaluated skinMtx_ with dynamic zone lighting
    void draw(const C3D_Mtx& proj, const C3D_Mtx& view, const C3D_Mtx& model,
              int uLocProj, int uLocView, int uLocLight, int uLocAmb, int uLocDiff, int uLocBones,
              TexCache& texCache,
              float ambR = 0.55f, float ambG = 0.52f, float ambB = 0.62f,
              float diffR = 0.78f, float diffG = 0.75f, float diffB = 0.72f) const;

    void drawWithSkin(const C3D_Mtx& proj, const C3D_Mtx& view, const C3D_Mtx& model,
                      const Mat3x4* skin, uint32_t skinBones,
                      int uLocProj, int uLocView, int uLocLight, int uLocAmb, int uLocDiff, int uLocBones,
                      TexCache& texCache,
                      float ambR = 0.55f, float ambG = 0.52f, float ambB = 0.62f,
                      float diffR = 0.78f, float diffG = 0.75f, float diffB = 0.72f) const;

    // Draw faded additive afterimage snapshot using saved bone matrices
    void drawSnapshot(const C3D_Mtx& proj, const C3D_Mtx& view, const C3D_Mtx& model,
                      const Mat3x4* snapshotSkin, uint32_t snapBones,
                      int uLocProj, int uLocView, int uLocLight, int uLocAmb, int uLocDiff, int uLocBones,
                      TexCache& texCache,
                      float r, float g, float b, float alpha) const;

    uint32_t numBones() const { return (uint32_t)bones_.size(); }
    uint32_t totalTriangles() const { return totalTris_; }

private:
    bool loadFile(const char* assetPath);

    struct Batch {
        int16_t texId = -1;
        uint8_t paletteSize = 0;
        uint8_t palette[20]{};
        uint32_t numIndices = 0;
        void* vbo = nullptr;
        uint16_t* ibo = nullptr;
        C3D_BufInfo bufInfo{};
    };

    int socketBoneIdx_ = -1;
    std::vector<P3SKBone> bones_;
    std::vector<Vec3> prevTrans_;
    std::vector<Quat> prevQuat_;
    std::vector<Vec3> curTrans_;
    std::vector<Quat> curQuat_;
    const AnimClip* lastClip_ = nullptr;
    float blendTimer_ = 0.0f;
    static constexpr float kBlendDur = 0.10f;

    std::vector<Mat3x4> globalPose_;
    std::vector<Mat3x4> skinMtx_;
    std::vector<Batch> batches_;
    uint32_t totalTris_ = 0;
};
