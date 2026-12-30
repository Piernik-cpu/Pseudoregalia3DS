#pragma once
#include "math3d.h"
#include "zone.h"
#include "player.h"
#include "collision.h"

class PlayerCamera {
public:
    void init(float yaw);
    void update(const Zone& zone, const Player& player,
                float orbitX, float orbitY, bool recenter, bool toggleFirstPerson,
                bool hasLockOn, const Vec3& lockTarget, float sensitivity, float dt,
                const DynamicCollider* dyn = nullptr, int dynCount = 0);

    static bool projectToScreen(const Vec3& worldPos, const C3D_Mtx& view, float fovDeg,
                                float aspect, float& outSx, float& outSy);

    const Vec3& pos() const { return pos_; }
    const Vec3& target() const { return target_; }
    Vec3 rightVec() const { return right_; }
    Vec3 upVec() const { return up_; }
    float yaw() const { return yaw_; }
    float fovDeg() const { return fovDeg_; }
    bool firstPerson() const { return firstPerson_; }
    bool shouldHidePlayer() const { return firstPerson_ || curArmLen_ < 0.78f; }

private:
    float yaw_ = 0.0f;
    float pitch_ = 0.28f;
    float targetYaw_ = 0.0f;
    float targetPitch_ = 0.28f;
    float curArmLen_ = 4.5f;
    float fovDeg_ = 52.0f;
    bool firstPerson_ = false;

    Vec3 pos_{0, 2, -4};
    Vec3 target_{0, 1, 0};
    Vec3 right_{1, 0, 0};
    Vec3 up_{0, 1, 0};
};
