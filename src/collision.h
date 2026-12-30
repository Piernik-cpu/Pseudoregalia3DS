#pragma once
#include "math3d.h"
#include "zone.h"

struct CapsuleCollider {
    float radius = 0.35f;
    float halfHeight = 0.50f;
};

struct DynamicCollider {
    Vec3 minB{0, 0, 0};
    Vec3 maxB{0, 0, 0};
    Vec3 carryDelta{0, 0, 0};
    bool active = false;
};

struct CollisionResult {
    bool grounded = false;
    bool hitWall = false;
    bool hitCeiling = false;
    Vec3 groundNormal{0.0f, 1.0f, 0.0f};
    Vec3 wallNormal{0.0f, 0.0f, 0.0f};
};

struct CollisionFrameStats {
    uint32_t bvhQueries = 0;
    uint32_t bvhNodes = 0;
    uint32_t bvhTris = 0;
    uint32_t raycasts = 0;
    uint32_t wallProbes = 0;
    uint32_t bvhOverflows = 0;
};

CollisionFrameStats collisionConsumeFrameStats();

CollisionResult moveAndCollideCapsule(const Zone& zone, const CapsuleCollider& cap,
                                      Vec3& centerPos, Vec3& velocity, float dt,
                                      const DynamicCollider* dyn = nullptr, int dynCount = 0);

bool raycastBVH(const Zone& zone, const Vec3& origin, const Vec3& dir, float maxDist,
                Vec3& outHitPos, Vec3& outNormal, float& outDist,
                const DynamicCollider* dyn = nullptr, int dynCount = 0);

bool probeWallAround(const Zone& zone, const Vec3& centerPos, float maxDist,
                     Vec3& outWallNormal, Vec3& outHitPos,
                     const DynamicCollider* dyn = nullptr, int dynCount = 0);

bool probeWallForward(const Zone& zone, const Vec3& origin, const Vec3& forwardDir,
                      float maxDist, float minDot,
                      Vec3& outWallNormal, Vec3& outHitPos,
                      const DynamicCollider* dyn = nullptr, int dynCount = 0);
