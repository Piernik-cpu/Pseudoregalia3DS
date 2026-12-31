#pragma once
#include "math3d.h"
#include "zone.h"
#include "collision.h"
#include "progression.h"

enum class PlayerAnimState {
    Idle,
    Run,
    Jump,
    Fall,
    Slide,
    LongJump,
    BackFlip,
    HighJump,
    Crouch,
    Plunge,
    WallKick,
    WallRideL,
    WallRideR,
    Atk1,
    Atk2,
    Atk3,
    Throw,
    Heal,
    Sit,
    Land,
    HardLand,
    PoleGrab,
    PoleClimb,
    PoleDescend,
    PolePerch,
    LedgeGrab,
    LedgeJump,
    Bunnyhop,
    DropAtk,
    AtkGL1,
    AtkGL2,
    Guard,
    Flinch,
    KnockBack,
    Count
};

struct PlayerInput {
    float moveX = 0.0f;
    float moveY = 0.0f;
    bool jumpDown = false;
    bool jumpHeld = false;
    bool slideDown = false;
    bool slideHeld = false;
    bool attackDown = false;
    bool attackHeld = false;
    bool throwDown = false;
    bool healHeld = false;
    bool interactDown = false;
};

struct PlayerEvents {
    bool jumped = false;
    bool landed = false;
    bool hardLanded = false;
    bool stepped = false;
    bool slid = false;
    bool longJumped = false;
    bool highJumped = false;
    bool backFlipped = false;
    bool sideFlipped = false;
    bool bunnyhopped = false;
    bool skidded = false;
    bool plunged = false;
    bool plungeLanded = false;
    bool ledgeGrabbed = false;
    bool climbed = false;
    bool wallKicked = false;
    bool wallRideStarted = false;
    bool attacked = false;
    int atkCombo = 1;
    bool noWeapon = false;
    bool chargeReady = false;
    bool threwWeapon = false;
    bool healTick = false;
    bool healed = false;
    bool hurt = false;
    bool died = false;
    bool spawnAfterimage = false;
    bool afterimageGold = false;
    Vec3 effectPos{0, 0, 0};
};

struct ThrownWeapon {
    bool active = false;
    bool returning = false;
    Vec3 pos{0, 0, 0};
    Vec3 vel{0, 0, 0};
    float timer = 0.0f;
};

class Player {
public:
    void init(const Vec3& spawnPos, float spawnYaw);
    void updateCurrentRoom(const Zone& zone, GameProgression& prog, int zoneIdx);
    void update(const Zone& zone, GameProgression& prog, const PlayerInput& in,
                float camYaw, float dt, PlayerEvents& outEvents, int zoneIdx = 0,
                const DynamicCollider* dyn = nullptr, int dynCount = 0);

    const Vec3& feetPos() const { return feetPos_; }
    const Vec3& velocity() const { return velocity_; }
    float horizSpeed() const;
    float yaw() const { return yaw_; }
    bool grounded() const { return grounded_; }
    bool isSliding() const { return sliding_; }
    bool isWallRiding() const { return wallRiding_; }
    bool isOnPole() const { return onPole_; }
    bool isLedgeGrabbing() const { return ledgeGrabbing_; }
    int airKicksRemaining() const { return airKicksLeft_; }
    int currentRoomId() const { return currentRoomId_; }
    const ThrownWeapon& thrownWeapon() const { return weapon_; }
    const Vec3& lastSafePos() const { return lastSafePos_; }
    const Vec3& wallRideNormal() const { return wallRideNormal_; }
    bool wallRideRight() const { return wallRideRight_; }

    void setFeetPos(const Vec3& p) { feetPos_ = p; }
    void setLastSafePos(const Vec3& p) { lastSafePos_ = p; }
    void setSitting(bool s) { sitting_ = s; }
    void pogoBounce(float velY = 10.2f);
    void addHitstop(float sec) { hitstopTimer_ = std::max(hitstopTimer_, sec); }
    bool inHitstop() const { return hitstopTimer_ > 0.0f; }
    bool takeDamage(GameProgression& prog, int halfHearts, const Vec3& knockDir);
    void knockbackOnly(const Vec3& knockDir, float power = 9.0f);
    bool activeAttackHitbox(const GameProgression& prog, Vec3& outCenter, float& outRadius, float& outDamage) const;
    bool isHurtInvuln() const { return hurtInvulnTimer_ > 0.0f; }
    bool isPlunging() const { return plunging_; }
    bool isStrikebreaking() const { return strikebreakSwing_; }

    static constexpr float kCapRadius = 0.22f;
    static constexpr float kCapStandHalfHeight = 0.43f;  // 2*(0.43+0.22) = 1.30m (matches UE5 CDO)
    static constexpr float kCapCrouchHalfHeight = 0.04f; // 2*(0.04+0.22) = 0.52m (clears 0.69m gaps)
    static constexpr float kCapStandTotalHeight = 2.0f * (kCapStandHalfHeight + kCapRadius);

    PlayerAnimState animState() const { return animState_; }
    float animTime() const { return animTime_; }

private:
    CapsuleCollider cap_{kCapRadius, kCapStandHalfHeight};
    Vec3 feetPos_{0.0f, 0.0f, 0.0f};
    Vec3 lastSafePos_{0.0f, 0.0f, 0.0f};
    Vec3 velocity_{0.0f, 0.0f, 0.0f};
    float yaw_ = 0.0f;

    bool grounded_ = false;
    bool sitting_ = false;
    float coyoteTimer_ = 0.0f;
    float jumpBufferTimer_ = 0.0f;
    float jumpCurveTimer_ = 0.0f;
    bool jumpCurveActive_ = false;
    bool walkedOff_ = false; // left the ground without jumping (animation only)
    float stepTimer_ = 0.0f;
    float landAnimTimer_ = 0.0f;
    float hardLandTimer_ = 0.0f;
    float peakFallSpeed_ = 0.0f;
    float hitstopTimer_ = 0.0f;

    // Sideflip / Ultra Sideflip / Bunnyhop
    float skidTimer_ = 0.0f;
    Vec3 skidPrevDir_{0, 0, 1};
    float ultraWindowTimer_ = 0.0f;
    float afterimageTimer_ = 0.0f;
    bool ultrahopActive_ = false;

    // Slide & Solar Wind
    bool sliding_ = false;
    float slideTimer_ = 0.0f;
    Vec3 slideDir_{0, 0, 1};
    bool longJumping_ = false;

    // Crouch & Backflip
    bool crouching_ = false;
    bool backflipping_ = false;

    // Sunsetter Plunge & High Jump
    bool plunging_ = false;
    float plungeTimer_ = 0.0f;
    float highJumpWindow_ = 0.0f;
    bool highJumping_ = false;

    // Sun Greaves
    int airKicksLeft_ = 3;
    float wallKickAnimTimer_ = 0.0f;

    // Cling Gem Wall-Ride
    bool wallRiding_ = false;
    float wallRideTimer_ = 0.0f;
    int wallClingsLeft_ = 5;
    Vec3 wallRideNormal_{1, 0, 0};
    bool wallRideRight_ = true;

    // Ledge Grab, Mantle & Pole Climb
    bool ledgeGrabbing_ = false;
    bool mantling_ = false;
    float mantleTimer_ = 0.0f;
    float mantleDur_ = 0.22f;
    Vec3 mantleStart_{0, 0, 0};
    Vec3 mantleEnd_{0, 0, 0};
    float ledgeJumpTimer_ = 0.0f;
    float ledgeHoldTimer_ = 0.0f;
    Vec3 ledgeNormal_{0, 0, 1};
    Vec3 ledgeTopPos_{0, 0, 0};
    bool onPole_ = false;
    Vec3 polePos_{0, 0, 0};
    float poleMinY_ = 0.0f;
    float poleMaxY_ = 4.0f;
    float poleCooldown_ = 0.0f;
    float climbSfxTimer_ = 0.0f;
    float stuckTimer_ = 0.0f;
    Vec3 stuckAnchor_{0, 0, 0};
    float safePosCheckTimer_ = 0.0f;

    // Dream Breaker & Strikebreak
    int comboStep_ = 0;
    float attackTimer_ = 0.0f;
    float comboWindowTimer_ = 0.0f;
    float chargeHoldTimer_ = 0.0f;
    bool chargeReadyFired_ = false;
    bool strikebreakSwing_ = false;
    bool wasAttackHeld_ = false;

    // Soul Cutter
    ThrownWeapon weapon_{};
    float throwAnimTimer_ = 0.0f;

    // Heal & Damage
    float healTimer_ = 0.0f;
    float healStepTimer_ = 0.0f;
    float hurtInvulnTimer_ = 0.0f;
    float knockbackTimer_ = 0.0f;

    int currentRoomId_ = -1;
    PlayerAnimState animState_ = PlayerAnimState::Idle;
    float animTime_ = 0.0f;

    void updateThrownWeapon(const Zone& zone, float dt, const DynamicCollider* dyn, int dynCount);
};
