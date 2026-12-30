#include "camera.h"
#include "curves.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kPitchMinRad = -0.85f;
constexpr float kPitchMaxRad =  1.25f;
constexpr float kCamLagSpeed = 14.0f;
constexpr float kProbeRadius = 0.30f;
} // namespace

void PlayerCamera::init(float yaw) {
    yaw_ = targetYaw_ = yaw;
    pitch_ = targetPitch_ = 0.28f;
    curArmLen_ = 4.5f;
    fovDeg_ = 52.0f;
    firstPerson_ = false;
}

void PlayerCamera::update(const Zone& zone, const Player& player,
                          float orbitX, float orbitY, bool recenter, bool toggleFirstPerson,
                          bool hasLockOn, const Vec3& lockTarget, float sensitivity, float dt,
                          const DynamicCollider* dyn, int dynCount) {
    if (toggleFirstPerson) {
        firstPerson_ = !firstPerson_;
        if (firstPerson_) targetYaw_ = player.yaw();
    }

    if (hasLockOn && !firstPerson_) {
        Vec3 toE = lockTarget - player.feetPos();
        targetYaw_ = std::atan2(toE.x, toE.z);
    } else if (recenter) {
        targetYaw_ = player.yaw();
        targetPitch_ = 0.28f;
    } else if (player.isWallRiding() && std::abs(orbitX) < 0.05f) {
        // Auto-align camera subtly along wall-ride tangent
        float diff = player.yaw() - targetYaw_;
        while (diff >  3.14159265f) diff -= 6.2831853f;
        while (diff < -3.14159265f) diff += 6.2831853f;
        targetYaw_ += diff * std::min(1.0f, 3.2f * dt);
    }

    targetYaw_   -= orbitX * 2.6f * sensitivity * dt;
    targetPitch_ = std::clamp(targetPitch_ + orbitY * 1.9f * sensitivity * dt, kPitchMinRad, kPitchMaxRad);

    float lagAlpha = std::min(1.0f, kCamLagSpeed * dt);
    float yawDiff = targetYaw_ - yaw_;
    while (yawDiff >  3.14159265f) yawDiff -= 6.2831853f;
    while (yawDiff < -3.14159265f) yawDiff += 6.2831853f;
    yaw_   += yawDiff * lagAlpha;
    pitch_ += (targetPitch_ - pitch_) * lagAlpha;

    float ueFov = Curves::speedVsFov(player.horizSpeed());
    float desiredFov = 50.0f + (ueFov - 90.0f) * 0.5f;
    fovDeg_ += (desiredFov - fovDeg_) * std::min(1.0f, 8.0f * dt);

    const Vec3& fp = player.feetPos();
    if (firstPerson_) {
        pos_ = {fp.x, fp.y + 1.45f, fp.z};
        float cp = std::cos(pitch_);
        target_ = {
            pos_.x + std::sin(yaw_) * cp,
            pos_.y - std::sin(pitch_),
            pos_.z + std::cos(yaw_) * cp,
        };
        Vec3 fwd = normalize(target_ - pos_);
        right_ = normalize(cross(fwd, {0, 1, 0}));
        up_ = cross(right_, fwd);
        return;
    }

    target_ = {fp.x, fp.y + 1.15f, fp.z};
    float pitchDegFromTop = std::clamp(90.0f - pitch_ * (180.0f / 3.14159265f), 10.0f, 110.0f);
    float desiredArm = Curves::armVsPitchDeg(pitchDegFromTop);

    float cp = std::cos(pitch_), sp = std::sin(pitch_);
    float sy = std::sin(yaw_), cy = std::cos(yaw_);
    Vec3 armDir = normalize(Vec3{-sy * cp, sp, -cy * cp});
    Vec3 probeRight = normalize(cross(armDir * -1.0f, {0, 1, 0}));
    Vec3 probeUp = cross(probeRight, armDir * -1.0f);

    // 5-ray frustum whisker probe prevents near-plane clipping into walls/ceilings in corners
    static constexpr float kWhisker[5][2] = {
        {0.0f, 0.0f}, {0.22f, 0.0f}, {-0.22f, 0.0f}, {0.0f, 0.18f}, {0.0f, -0.18f}
    };
    float minHitDist = desiredArm;
    bool anyHit = false;
    for (int k = 0; k < 5; ++k) {
        Vec3 orig = target_ + probeRight * kWhisker[k][0] + probeUp * kWhisker[k][1];
        Vec3 hitPos, hitNrm;
        float hitDist = desiredArm;
        if (raycastBVH(zone, orig, armDir, desiredArm, hitPos, hitNrm, hitDist, dyn, dynCount)) {
            anyHit = true;
            if (hitDist < minHitDist) minHitDist = hitDist;
        }
    }
    float targetArm = desiredArm;
    if (anyHit) {
        targetArm = std::max(0.55f, minHitDist - kProbeRadius);
    }

    // Fast pull-in on wall contact, smooth pull-out on release
    float speed = (targetArm < curArmLen_) ? 24.0f : 5.5f;
    curArmLen_ += (targetArm - curArmLen_) * std::min(1.0f, speed * dt);
    pos_ = target_ + armDir * curArmLen_;

    Vec3 fwd = normalize(target_ - pos_);
    right_ = normalize(cross(fwd, {0, 1, 0}));
    up_ = cross(right_, fwd);
}

bool PlayerCamera::projectToScreen(const Vec3& worldPos, const C3D_Mtx& view, float fovDeg,
                                   float aspect, float& outSx, float& outSy) {
    float vx = view.r[0].x * worldPos.x + view.r[0].y * worldPos.y + view.r[0].z * worldPos.z + view.r[0].w;
    float vy = view.r[1].x * worldPos.x + view.r[1].y * worldPos.y + view.r[1].z * worldPos.z + view.r[1].w;
    float vz = view.r[2].x * worldPos.x + view.r[2].y * worldPos.y + view.r[2].z * worldPos.z + view.r[2].w;
    if (vz >= -0.2f) return false; // behind camera
    float f = 1.0f / std::tan(fovDeg * (3.14159265f / 360.0f));
    float nx = (vx * (f / aspect)) / (-vz);
    float ny = (vy * f) / (-vz);
    if (nx < -1.2f || nx > 1.2f || ny < -1.2f || ny > 1.2f) return false;
    outSx = (nx * 0.5f + 0.5f) * 400.0f;
    outSy = (0.5f - ny * 0.5f) * 240.0f;
    return true;
}
