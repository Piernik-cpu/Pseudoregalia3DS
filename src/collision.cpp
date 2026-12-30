#include "collision.h"
#include <algorithm>
#include <cmath>

namespace {

CollisionFrameStats gColStats{};

Vec3 closestPointOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    Vec3 ab = b - a;
    Vec3 ac = c - a;
    Vec3 ap = p - a;
    float d1 = dot(ab, ap);
    float d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;

    Vec3 bp = p - b;
    float d3 = dot(ab, bp);
    float d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;

    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        return a + ab * v;
    }

    Vec3 cp = p - c;
    float d5 = dot(ab, cp);
    float d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;

    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        return a + ac * w;
    }

    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return b + (c - b) * w;
    }

    float denom = 1.0f / (va + vb + vc);
    float v = vb * denom;
    float w = vc * denom;
    return a + ab * v + ac * w;
}

inline bool aabbOverlap(const float aMin[3], const float aMax[3], const float bMin[3], const float bMax[3]) {
    return aMin[0] <= bMax[0] && aMax[0] >= bMin[0] &&
           aMin[1] <= bMax[1] && aMax[1] >= bMin[1] &&
           aMin[2] <= bMax[2] && aMax[2] >= bMin[2];
}

void queryBVH(const Zone& zone, const float qMin[3], const float qMax[3], uint32_t* outTris, uint32_t& outCount, uint32_t maxOut) {
    uint32_t nNodes = zone.numBvhNodes();
    if (nNodes == 0) return;
    ++gColStats.bvhQueries;
    const P3BvhNode* nodes = zone.bvhNodes();
    const P3ColTri* tris = zone.colTris();
    uint32_t stack[64];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        uint32_t idx = stack[--sp];
        ++gColStats.bvhNodes;
        const P3BvhNode& n = nodes[idx];
        if (!aabbOverlap(qMin, qMax, n.aabbMin, n.aabbMax)) continue;
        if (n.triCount > 0) {
            gColStats.bvhTris += n.triCount;
            for (uint16_t k = 0; k < n.triCount; ++k) {
                uint32_t tid = (uint32_t)(n.leftOrFirst + k);
                const P3ColTri& t = tris[tid];
                float tMin[3] = {
                    std::min({t.v0[0], t.v1[0], t.v2[0]}),
                    std::min({t.v0[1], t.v1[1], t.v2[1]}),
                    std::min({t.v0[2], t.v1[2], t.v2[2]}),
                };
                float tMax[3] = {
                    std::max({t.v0[0], t.v1[0], t.v2[0]}),
                    std::max({t.v0[1], t.v1[1], t.v2[1]}),
                    std::max({t.v0[2], t.v1[2], t.v2[2]}),
                };
                if (!aabbOverlap(qMin, qMax, tMin, tMax)) continue;
                if (outCount < maxOut) {
                    outTris[outCount++] = tid;
                } else {
                    ++gColStats.bvhOverflows;
                }
            }
        } else if (sp < 62) {
            stack[sp++] = idx + n.rightOffset;
            stack[sp++] = (uint32_t)n.leftOrFirst;
        }
    }
}

bool rayTriangle(const Vec3& orig, const Vec3& dir, const Vec3& a, const Vec3& b, const Vec3& c, float maxDist, float& outT) {
    Vec3 e1 = b - a;
    Vec3 e2 = c - a;
    Vec3 p = cross(dir, e2);
    float det = dot(e1, p);
    if (std::abs(det) < 1e-6f) return false;
    float invDet = 1.0f / det;
    Vec3 tvec = orig - a;
    float u = dot(tvec, p) * invDet;
    if (u < 0.0f || u > 1.0f) return false;
    Vec3 q = cross(tvec, e1);
    float v = dot(dir, q) * invDet;
    if (v < 0.0f || u + v > 1.0f) return false;
    float t = dot(e2, q) * invDet;
    if (t > 1e-4f && t < maxDist) {
        outT = t;
        return true;
    }
    return false;
}

bool rayAABB(const Vec3& orig, const Vec3& invDir, const float bmin[3], const float bmax[3], float maxDist, float* outT = nullptr) {
    float tmin = 0.0f;
    float tmax = maxDist;
    for (int i = 0; i < 3; ++i) {
        float o = (i == 0) ? orig.x : ((i == 1) ? orig.y : orig.z);
        float d = (i == 0) ? invDir.x : ((i == 1) ? invDir.y : invDir.z);
        float t1 = (bmin[i] - o) * d;
        float t2 = (bmax[i] - o) * d;
        if (t1 > t2) std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmin > tmax) return false;
    }
    if (outT) *outT = tmin;
    return true;
}

void resolveDynAABB(const CapsuleCollider& cap, Vec3& centerPos, Vec3& velocity,
                    const DynamicCollider& dc, CollisionResult& res) {
    if (!dc.active) return;
    Vec3 segA = {centerPos.x, centerPos.y - cap.halfHeight, centerPos.z};
    Vec3 segB = {centerPos.x, centerPos.y + cap.halfHeight, centerPos.z};
    // Closest point on capsule segment to AABB center Y
    float midY = std::clamp((dc.minB.y + dc.maxB.y) * 0.5f, segA.y, segB.y);
    // Test 3 vertical samples
    const float ys[3] = {segA.y, midY, segB.y};
    for (int s = 0; s < 3; ++s) {
        Vec3 p{centerPos.x, ys[s], centerPos.z};
        Vec3 q{
            std::clamp(p.x, dc.minB.x, dc.maxB.x),
            std::clamp(p.y, dc.minB.y, dc.maxB.y),
            std::clamp(p.z, dc.minB.z, dc.maxB.z),
        };
        Vec3 diff = p - q;
        float d2 = lengthSq(diff);
        if (d2 < cap.radius * cap.radius) {
            Vec3 pushDir{0, 1, 0};
            float pen = 0.0f;
            if (d2 > 1e-8f) {
                float d = std::sqrt(d2);
                pushDir = diff * (1.0f / d);
                pen = cap.radius - d;
            } else {
                // Inside box: push along min penetration axis
                float dx0 = p.x - dc.minB.x, dx1 = dc.maxB.x - p.x;
                float dy0 = p.y - dc.minB.y, dy1 = dc.maxB.y - p.y;
                float dz0 = p.z - dc.minB.z, dz1 = dc.maxB.z - p.z;
                float m = std::min({dx0, dx1, dy0, dy1, dz0, dz1});
                if (m == dy1)      { pushDir = {0, 1, 0}; pen = dy1 + cap.radius; }
                else if (m == dy0) { pushDir = {0, -1, 0}; pen = dy0 + cap.radius; }
                else if (m == dx0) { pushDir = {-1, 0, 0}; pen = dx0 + cap.radius; }
                else if (m == dx1) { pushDir = {1, 0, 0}; pen = dx1 + cap.radius; }
                else if (m == dz0) { pushDir = {0, 0, -1}; pen = dz0 + cap.radius; }
                else               { pushDir = {0, 0, 1}; pen = dz1 + cap.radius; }
            }
            centerPos += pushDir * pen;
            segA.y += pushDir.y * pen;
            segB.y += pushDir.y * pen;
            if (pushDir.y > 0.65f) {
                res.grounded = true;
                res.groundNormal = pushDir;
                if (velocity.y < 0.0f) velocity.y = 0.0f;
            } else if (pushDir.y < -0.65f) {
                res.hitCeiling = true;
                if (velocity.y > 0.0f) velocity.y = 0.0f;
            } else {
                res.hitWall = true;
                res.wallNormal = pushDir;
                float vn = dot(velocity, pushDir);
                if (vn < 0.0f) velocity -= pushDir * vn;
            }
        }
    }
}

void resolveWithCandidates(const Zone& zone, const CapsuleCollider& cap, Vec3& centerPos, const Vec3& prevCenterPos,
                           Vec3& velocity, const DynamicCollider* dyn, int dynCount, CollisionResult& res,
                           const uint32_t* candTris, uint32_t candCount) {
    const float rSq = cap.radius * cap.radius;
    const P3ColTri* tris = zone.colTris();

    for (int iter = 0; iter < 3; ++iter) {
        if (candCount > 0) {
            Vec3 segA = {centerPos.x, centerPos.y - cap.halfHeight, centerPos.z};
            Vec3 segB = {centerPos.x, centerPos.y + cap.halfHeight, centerPos.z};
            // Pass 0: walkable floors first so wall pushes cannot shove capsule under a thin floor
            // Pass 1: walls and ceilings
            for (int pass = 0; pass < 2; ++pass) {
                for (uint32_t i = 0; i < candCount; ++i) {
                    const P3ColTri& t = tris[candTris[i]];
                    bool isFloor = (t.normal[1] > 0.65f);
                    if ((pass == 0) != isFloor) continue;

                    Vec3 a{t.v0[0], t.v0[1], t.v0[2]};
                    Vec3 b{t.v1[0], t.v1[1], t.v1[2]};
                    Vec3 c{t.v2[0], t.v2[1], t.v2[2]};
                    Vec3 bestP{0, 0, 0}, bestQ{0, 0, 0};
                    float bestDistSq = 1e30f;
                    const Vec3 samples[3] = {segA, centerPos, segB};
                    for (int s = 0; s < 3; ++s) {
                        Vec3 q = closestPointOnTriangle(samples[s], a, b, c);
                        float d2 = lengthSq(samples[s] - q);
                        if (d2 < bestDistSq) { bestDistSq = d2; bestP = samples[s]; bestQ = q; }
                    }
                    float ty = std::clamp(bestQ.y, segA.y, segB.y);
                    bestP = {centerPos.x, ty, centerPos.z};
                    bestQ = closestPointOnTriangle(bestP, a, b, c);
                    bestDistSq = lengthSq(bestP - bestQ);

                    if (bestDistSq < rSq) {
                        Vec3 triNrm{t.normal[0], t.normal[1], t.normal[2]};
                        Vec3 pushDir{0, 1, 0};
                        float pen = 0.0f;
                        if (bestDistSq <= 1e-10f) {
                            pushDir = triNrm;
                            pen = cap.radius;
                        } else {
                            float dist = std::sqrt(bestDistSq);
                            pushDir = (bestP - bestQ) * (1.0f / dist);
                            pen = cap.radius - dist;
                            // Prevent backface push-through on all triangles (floors, walls, ceilings)
                            if (dot(pushDir, triNrm) < 0.0f) {
                                Vec3 prevRef{
                                    prevCenterPos.x,
                                    std::clamp(bestQ.y, prevCenterPos.y - cap.halfHeight, prevCenterPos.y + cap.halfHeight),
                                    prevCenterPos.z
                                };
                                if (dot(prevRef - a, triNrm) >= -0.10f) {
                                    pushDir = triNrm;
                                    pen = cap.radius + dist;
                                } else if (!isFloor && dot(bestP - a, triNrm) < -0.15f) {
                                    continue;
                                }
                            }
                        }
                        centerPos += pushDir * pen;
                        segA.y += pushDir.y * pen;
                        segB.y += pushDir.y * pen;
                        if (pushDir.y > 0.65f) {
                            res.grounded = true;
                            res.groundNormal = pushDir;
                            if (velocity.y < 0.0f) velocity.y = 0.0f;
                        } else if (pushDir.y < -0.65f) {
                            res.hitCeiling = true;
                            if (velocity.y > 0.0f) velocity.y = 0.0f;
                        } else {
                            res.hitWall = true;
                            res.wallNormal = pushDir;
                            float vn = dot(velocity, pushDir);
                            if (vn < 0.0f) velocity -= pushDir * vn;
                        }
                    }
                }
            }
        }
        if (dyn && dynCount > 0) {
            for (int i = 0; i < dynCount; ++i) {
                resolveDynAABB(cap, centerPos, velocity, dyn[i], res);
            }
        }
    }
}

void resolveOnce(const Zone& zone, const CapsuleCollider& cap, Vec3& centerPos, const Vec3& prevCenterPos,
                 Vec3& velocity, const DynamicCollider* dyn, int dynCount, CollisionResult& res) {
    uint32_t candTris[1024];
    uint32_t candCount = 0;
    if (zone.numBvhNodes() > 0) {
        const float pad = cap.radius + 0.18f;
        float qMin[3] = {centerPos.x - pad, centerPos.y - cap.halfHeight - pad, centerPos.z - pad};
        float qMax[3] = {centerPos.x + pad, centerPos.y + cap.halfHeight + pad, centerPos.z + pad};
        queryBVH(zone, qMin, qMax, candTris, candCount, 1024);
    }
    resolveWithCandidates(zone, cap, centerPos, prevCenterPos, velocity, dyn, dynCount, res, candTris, candCount);
}

} // namespace

CollisionResult moveAndCollideCapsule(const Zone& zone, const CapsuleCollider& cap,
                                      Vec3& centerPos, Vec3& velocity, float dt,
                                      const DynamicCollider* dyn, int dynCount) {
    CollisionResult res{};

    // Apply moving platform carry if feet rest on a dynamic mover
    if (dyn && dynCount > 0) {
        float footY = centerPos.y - cap.halfHeight - cap.radius;
        for (int i = 0; i < dynCount; ++i) {
            if (!dyn[i].active) continue;
            if (lengthSq(dyn[i].carryDelta) < 1e-10f) continue;
            if (centerPos.x >= dyn[i].minB.x - cap.radius && centerPos.x <= dyn[i].maxB.x + cap.radius &&
                centerPos.z >= dyn[i].minB.z - cap.radius && centerPos.z <= dyn[i].maxB.z + cap.radius &&
                std::abs(footY - dyn[i].maxB.y) < 0.25f) {
                centerPos += dyn[i].carryDelta;
                break;
            }
        }
    }

    // Sub-step swept capsule when velocity * dt > cap.radius * 0.5 (prevents Solar Wind / Plunge tunneling!)
    float moveLen = length(velocity) * dt;
    float maxStep = std::max(0.05f, cap.radius * 0.5f);
    int steps = std::clamp((int)std::ceil(moveLen / maxStep), 1, 6);
    float subDt = dt / float(steps);

    // Query BVH once over the swept AABB when sub-stepping so multi-step frames do 1 BVH traversal instead of up to 6
    uint32_t sweptTris[1024];
    uint32_t sweptCount = 0;
    bool useSweptCache = (steps > 1 && zone.numBvhNodes() > 0);
    if (useSweptCache) {
        Vec3 endEst = centerPos + velocity * dt;
        const float pad = cap.radius + 0.28f;
        float qMin[3] = {
            std::min(centerPos.x, endEst.x) - pad,
            std::min(centerPos.y, endEst.y) - cap.halfHeight - pad,
            std::min(centerPos.z, endEst.z) - pad,
        };
        float qMax[3] = {
            std::max(centerPos.x, endEst.x) + pad,
            std::max(centerPos.y, endEst.y) + cap.halfHeight + pad,
            std::max(centerPos.z, endEst.z) + pad,
        };
        queryBVH(zone, qMin, qMax, sweptTris, sweptCount, 1024);
        if (sweptCount >= 1024) {
            useSweptCache = false;
        }
    }

    for (int s = 0; s < steps; ++s) {
        Vec3 prevCenter = centerPos;
        Vec3 prevHoriz{velocity.x, 0.0f, velocity.z};
        centerPos += velocity * subDt;

        // Swept downward floor safety raycast when descending so thin floors cannot be tunneled
        if (velocity.y < -0.5f) {
            Vec3 rayOrig = {prevCenter.x, prevCenter.y - cap.halfHeight, prevCenter.z};
            float rayLen = (prevCenter.y - centerPos.y) + cap.radius + 0.05f;
            Vec3 hp, hn;
            float hd = 0.0f;
            if (raycastBVH(zone, rayOrig, {0.0f, -1.0f, 0.0f}, rayLen, hp, hn, hd, dyn, dynCount) && hn.y > 0.65f) {
                float minCenterY = hp.y + cap.halfHeight + cap.radius;
                if (centerPos.y < minCenterY) {
                    centerPos.y = minCenterY;
                    velocity.y = 0.0f;
                    res.grounded = true;
                    res.groundNormal = hn;
                }
            }
        }

        if (useSweptCache) {
            resolveWithCandidates(zone, cap, centerPos, prevCenter, velocity, dyn, dynCount, res, sweptTris, sweptCount);
        } else {
            resolveOnce(zone, cap, centerPos, prevCenter, velocity, dyn, dynCount, res);
        }

        // Smooth stair / curb step-up (~0.42m) on horizontal wall contact
        if (res.hitWall && res.grounded && std::abs(res.wallNormal.y) < 0.35f && lengthSq(prevHoriz) > 0.25f) {
            Vec3 chp, chn;
            float chd = 0.0f;
            if (!raycastBVH(zone, centerPos + Vec3{0.0f, cap.halfHeight, 0.0f}, {0.0f, 1.0f, 0.0f},
                            0.45f + cap.radius, chp, chn, chd, dyn, dynCount)) {
                Vec3 stepDir = normalize(prevHoriz);
                Vec3 liftStart = centerPos + Vec3{0.0f, 0.44f, 0.0f};
                Vec3 lifted = liftStart + stepDir * 0.22f;
                Vec3 dummyVel{0, 0, 0};
                CollisionResult stepRes{};
                resolveOnce(zone, cap, lifted, liftStart, dummyVel, dyn, dynCount, stepRes);
                if (!stepRes.hitCeiling && dot(lifted - centerPos, stepDir) > 0.08f) {
                    Vec3 hp, hn;
                    float hd = 0.0f;
                    float downRayLen = 0.52f + cap.halfHeight + cap.radius;
                    if (raycastBVH(zone, lifted, {0, -1, 0}, downRayLen, hp, hn, hd, dyn, dynCount) && hn.y > 0.65f) {
                        float targetCenterY = hp.y + cap.halfHeight + cap.radius;
                        if (targetCenterY > centerPos.y + 0.02f && targetCenterY <= centerPos.y + 0.44f) {
                            Vec3 finalPos{lifted.x, targetCenterY, lifted.z};
                            Vec3 dummyVel2{0, 0, 0};
                            CollisionResult finalRes{};
                            resolveOnce(zone, cap, finalPos, lifted, dummyVel2, dyn, dynCount, finalRes);
                            if (!finalRes.hitCeiling &&
                                dot(finalPos - centerPos, stepDir) > 0.06f &&
                                finalPos.y <= centerPos.y + 0.46f) {
                                centerPos = finalPos;
                                velocity.x = prevHoriz.x;
                                velocity.z = prevHoriz.z;
                                res.grounded = true;
                                res.hitWall = false;
                            }
                        }
                    }
                }
            }
        }
    }
    return res;
}

CollisionFrameStats collisionConsumeFrameStats() {
    CollisionFrameStats out = gColStats;
    gColStats = CollisionFrameStats{};
    return out;
}

bool raycastBVH(const Zone& zone, const Vec3& origin, const Vec3& dir, float maxDist,
                Vec3& outHitPos, Vec3& outNormal, float& outDist,
                const DynamicCollider* dyn, int dynCount) {
    ++gColStats.raycasts;
    Vec3 invDir{
        (std::abs(dir.x) > 1e-7f) ? (1.0f / dir.x) : 1e7f,
        (std::abs(dir.y) > 1e-7f) ? (1.0f / dir.y) : 1e7f,
        (std::abs(dir.z) > 1e-7f) ? (1.0f / dir.z) : 1e7f,
    };

    float bestT = maxDist;
    bool hit = false;

    uint32_t nNodes = zone.numBvhNodes();
    if (nNodes > 0) {
        const P3BvhNode* nodes = zone.bvhNodes();
        const P3ColTri* tris = zone.colTris();
        uint32_t stack[64];
        int sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            uint32_t idx = stack[--sp];
            ++gColStats.bvhNodes;
            const P3BvhNode& n = nodes[idx];
            if (!rayAABB(origin, invDir, n.aabbMin, n.aabbMax, bestT)) continue;
            if (n.triCount > 0) {
                gColStats.bvhTris += n.triCount;
                for (uint16_t k = 0; k < n.triCount; ++k) {
                    const P3ColTri& t = tris[n.leftOrFirst + k];
                    Vec3 a{t.v0[0], t.v0[1], t.v0[2]};
                    Vec3 b{t.v1[0], t.v1[1], t.v1[2]};
                    Vec3 c{t.v2[0], t.v2[1], t.v2[2]};
                    float hitT = 0.0f;
                    if (rayTriangle(origin, dir, a, b, c, bestT, hitT)) {
                        bestT = hitT;
                        outNormal = {t.normal[0], t.normal[1], t.normal[2]};
                        if (dot(outNormal, dir) > 0.0f) outNormal = outNormal * -1.0f;
                        hit = true;
                    }
                }
            } else if (sp < 62) {
                stack[sp++] = idx + n.rightOffset;
                stack[sp++] = (uint32_t)n.leftOrFirst;
            }
        }
    }

    if (dyn && dynCount > 0) {
        for (int i = 0; i < dynCount; ++i) {
            if (!dyn[i].active) continue;
            float bmin[3] = {dyn[i].minB.x, dyn[i].minB.y, dyn[i].minB.z};
            float bmax[3] = {dyn[i].maxB.x, dyn[i].maxB.y, dyn[i].maxB.z};
            float hitT = 0.0f;
            if (rayAABB(origin, invDir, bmin, bmax, bestT, &hitT) && hitT > 1e-4f && hitT < bestT) {
                bestT = hitT;
                Vec3 hp = origin + dir * hitT;
                float dx0 = std::abs(hp.x - bmin[0]), dx1 = std::abs(bmax[0] - hp.x);
                float dy0 = std::abs(hp.y - bmin[1]), dy1 = std::abs(bmax[1] - hp.y);
                float dz0 = std::abs(hp.z - bmin[2]), dz1 = std::abs(bmax[2] - hp.z);
                float m = std::min({dx0, dx1, dy0, dy1, dz0, dz1});
                if (m == dy1)      outNormal = {0, 1, 0};
                else if (m == dy0) outNormal = {0, -1, 0};
                else if (m == dx0) outNormal = {-1, 0, 0};
                else if (m == dx1) outNormal = {1, 0, 0};
                else if (m == dz0) outNormal = {0, 0, -1};
                else               outNormal = {0, 0, 1};
                hit = true;
            }
        }
    }

    if (hit) {
        outDist = bestT;
        outHitPos = origin + dir * bestT;
    }
    return hit;
}

bool probeWallAround(const Zone& zone, const Vec3& centerPos, float maxDist,
                     Vec3& outWallNormal, Vec3& outHitPos,
                     const DynamicCollider* dyn, int dynCount) {
    ++gColStats.wallProbes;
    float bestD2 = maxDist * maxDist;
    bool found = false;

    if (zone.numBvhNodes() > 0) {
        float qMin[3] = {centerPos.x - maxDist, centerPos.y - 0.35f, centerPos.z - maxDist};
        float qMax[3] = {centerPos.x + maxDist, centerPos.y + 0.35f, centerPos.z + maxDist};
        uint32_t candTris[512];
        uint32_t candCount = 0;
        queryBVH(zone, qMin, qMax, candTris, candCount, 512);
        const P3ColTri* tris = zone.colTris();
        for (uint32_t i = 0; i < candCount; ++i) {
            const P3ColTri& t = tris[candTris[i]];
            if (std::abs(t.normal[1]) > 0.38f) continue;
            Vec3 a{t.v0[0], t.v0[1], t.v0[2]};
            Vec3 b{t.v1[0], t.v1[1], t.v1[2]};
            Vec3 c{t.v2[0], t.v2[1], t.v2[2]};
            Vec3 q = closestPointOnTriangle(centerPos, a, b, c);
            float d2 = lengthSq(centerPos - q);
            if (d2 < bestD2 && d2 > 1e-8f) {
                bestD2 = d2;
                outHitPos = q;
                outWallNormal = normalize(Vec3{centerPos.x - q.x, 0.0f, centerPos.z - q.z});
                found = true;
            }
        }
    }

    if (dyn && dynCount > 0) {
        for (int i = 0; i < dynCount; ++i) {
            if (!dyn[i].active) continue;
            Vec3 q{
                std::clamp(centerPos.x, dyn[i].minB.x, dyn[i].maxB.x),
                std::clamp(centerPos.y, dyn[i].minB.y, dyn[i].maxB.y),
                std::clamp(centerPos.z, dyn[i].minB.z, dyn[i].maxB.z),
            };
            Vec3 d = centerPos - q;
            if (std::abs(d.y) > 0.4f) continue;
            float d2 = lengthSq(d);
            if (d2 < bestD2 && d2 > 1e-8f) {
                bestD2 = d2;
                outHitPos = q;
                outWallNormal = normalize(Vec3{d.x, 0.0f, d.z});
                found = true;
            }
        }
    }
    return found;
}

bool probeWallForward(const Zone& zone, const Vec3& origin, const Vec3& forwardDir,
                      float maxDist, float minDot,
                      Vec3& outWallNormal, Vec3& outHitPos,
                      const DynamicCollider* dyn, int dynCount) {
    ++gColStats.wallProbes;
    Vec3 fwd = normalize(Vec3{forwardDir.x, 0.0f, forwardDir.z});
    float bestD2 = maxDist * maxDist;
    bool found = false;

    if (zone.numBvhNodes() > 0) {
        float qMin[3] = {origin.x - maxDist, origin.y - 0.35f, origin.z - maxDist};
        float qMax[3] = {origin.x + maxDist, origin.y + 0.35f, origin.z + maxDist};
        uint32_t candTris[512];
        uint32_t candCount = 0;
        queryBVH(zone, qMin, qMax, candTris, candCount, 512);
        const P3ColTri* tris = zone.colTris();
        for (uint32_t i = 0; i < candCount; ++i) {
            const P3ColTri& t = tris[candTris[i]];
            if (std::abs(t.normal[1]) > 0.38f) continue;
            Vec3 a{t.v0[0], t.v0[1], t.v0[2]};
            Vec3 b{t.v1[0], t.v1[1], t.v1[2]};
            Vec3 c{t.v2[0], t.v2[1], t.v2[2]};
            Vec3 q = closestPointOnTriangle(origin, a, b, c);
            Vec3 delta = q - origin;
            if (dot(delta, fwd) <= 0.0f) continue;
            float d2 = lengthSq(delta);
            if (d2 < bestD2 && d2 > 1e-8f) {
                Vec3 wNrm = normalize(Vec3{origin.x - q.x, 0.0f, origin.z - q.z});
                if (dot(fwd, wNrm * -1.0f) < minDot) continue;
                bestD2 = d2;
                outHitPos = q;
                outWallNormal = wNrm;
                found = true;
            }
        }
    }

    if (dyn && dynCount > 0) {
        for (int i = 0; i < dynCount; ++i) {
            if (!dyn[i].active) continue;
            Vec3 q{
                std::clamp(origin.x, dyn[i].minB.x, dyn[i].maxB.x),
                std::clamp(origin.y, dyn[i].minB.y, dyn[i].maxB.y),
                std::clamp(origin.z, dyn[i].minB.z, dyn[i].maxB.z),
            };
            Vec3 d = origin - q;
            if (std::abs(d.y) > 0.4f) continue;
            if (dot(q - origin, fwd) <= 0.0f) continue;
            float d2 = lengthSq(d);
            if (d2 < bestD2 && d2 > 1e-8f) {
                Vec3 wNrm = normalize(Vec3{d.x, 0.0f, d.z});
                if (dot(fwd, wNrm * -1.0f) < minDot) continue;
                bestD2 = d2;
                outHitPos = q;
                outWallNormal = wNrm;
                found = true;
            }
        }
    }
    return found;
}
