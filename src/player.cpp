#include "player.h"
#include "curves.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
constexpr float kRunSpeed          = 5.5f;
constexpr float kSprintSpeed       = 8.5f;
constexpr float kBunnyhopCap       = 17.0f;
constexpr float kLongJumpPower     = 11.0f;
constexpr float kLongJumpGravScale = 0.8f;
constexpr float kHighJumpVel       = 12.75f;
constexpr float kGravity           = 19.6f;
constexpr float kAirControl        = 0.9f;
constexpr float kCoyoteTime        = 0.12f;
constexpr float kRampAnimProbe     = 0.60f; // floor this close below keeps the ground animation
constexpr float kJumpBuffer        = 0.12f;
constexpr float kSlideDuration     = 0.60f;
constexpr float kChargeHoldTime    = 0.70f;
constexpr float kWeaponLaunchSpeed = 14.5f;
} // namespace

void Player::init(const Vec3& spawnPos, float spawnYaw) {
    feetPos_ = spawnPos;
    lastSafePos_ = spawnPos;
    velocity_ = {0.0f, 0.0f, 0.0f};
    yaw_ = spawnYaw;
    grounded_ = false;
    walkedOff_ = false;
    sitting_ = false;
    coyoteTimer_ = jumpBufferTimer_ = jumpCurveTimer_ = 0.0f;
    jumpCurveActive_ = false;
    landAnimTimer_ = hardLandTimer_ = peakFallSpeed_ = hitstopTimer_ = 0.0f;
    stepTimer_ = skidTimer_ = ultraWindowTimer_ = afterimageTimer_ = 0.0f;
    skidPrevDir_ = slideDir_ = {0.0f, 0.0f, 1.0f};
    ultrahopActive_ = false;
    sliding_ = false; slideTimer_ = 0.0f; longJumping_ = false;
    crouching_ = false; backflipping_ = false;
    plunging_ = false; plungeTimer_ = 0.0f; highJumpWindow_ = 0.0f; highJumping_ = false;
    airKicksLeft_ = 3; wallKickAnimTimer_ = 0.0f;
    wallRiding_ = false; wallRideTimer_ = 0.0f; wallClingsLeft_ = 5;
    ledgeGrabbing_ = false; ledgeJumpTimer_ = 0.0f; ledgeHoldTimer_ = 0.0f;
    ledgeTopPos_ = {0.0f, 0.0f, 0.0f};
    mantling_ = false; mantleTimer_ = 0.0f; mantleDur_ = 0.22f;
    mantleStart_ = mantleEnd_ = {0.0f, 0.0f, 0.0f};
    onPole_ = false; poleCooldown_ = 0.0f; climbSfxTimer_ = 0.0f;
    stuckTimer_ = 0.0f; stuckAnchor_ = spawnPos; safePosCheckTimer_ = 0.0f;
    comboStep_ = 0; attackTimer_ = comboWindowTimer_ = chargeHoldTimer_ = 0.0f;
    chargeReadyFired_ = false; strikebreakSwing_ = false; wasAttackHeld_ = false;
    weapon_ = ThrownWeapon{}; throwAnimTimer_ = 0.0f;
    healTimer_ = healStepTimer_ = hurtInvulnTimer_ = knockbackTimer_ = 0.0f;
    currentRoomId_ = -1;
    animState_ = PlayerAnimState::Idle;
    animTime_ = 0.0f;
}

float Player::horizSpeed() const {
    return std::sqrt(velocity_.x * velocity_.x + velocity_.z * velocity_.z);
}

// BP_HazardZone boxes (type 23) are the last actors of a zone. extent is in the box's own yaw frame.
static bool touchesHazard(const Zone& zone, const Vec3& feet, float radius, float height) {
    const P3ZActor* actors = zone.actors();
    for (uint32_t i = zone.numActors(); i > 0 && actors[i - 1].type == 23; --i) {
        const auto& h = actors[i - 1];
        if (feet.y >= h.pos[1] + h.extent[1] - 0.02f || feet.y + height <= h.pos[1] - h.extent[1]) continue;
        const float dx = feet.x - h.pos[0], dz = feet.z - h.pos[2];
        const float c = std::cos(h.rot[1]), s = std::sin(h.rot[1]);
        if (std::abs(c * dx - s * dz) < h.extent[0] + radius &&
            std::abs(s * dx + c * dz) < h.extent[2] + radius) return true;
    }
    return false;
}

void Player::updateCurrentRoom(const Zone& zone, GameProgression& prog, int zoneIdx) {
    const P3ZActor* actors = zone.actors();
    uint32_t na = zone.numActors();
    float bestVol = 1e30f;
    int bestRoom = -1;
    for (uint32_t i = 0; i < na; ++i) {
        if (actors[i].type == 17) { // BP_SafeZones
            const auto& s = actors[i];
            if (grounded_ &&
                std::abs(feetPos_.x - s.pos[0]) <= s.extent[0] &&
                std::abs(feetPos_.y - s.pos[1]) <= s.extent[1] + 1.0f &&
                std::abs(feetPos_.z - s.pos[2]) <= s.extent[2]) {
                lastSafePos_ = feetPos_;
            }
            continue;
        }
        if (actors[i].type != 6) continue;
        const auto& a = actors[i];
        if (std::abs(feetPos_.x - a.pos[0]) <= a.extent[0] &&
            std::abs(feetPos_.y - a.pos[1]) <= a.extent[1] &&
            std::abs(feetPos_.z - a.pos[2]) <= a.extent[2]) {
            float vol = a.extent[0] * a.extent[1] * a.extent[2];
            if (vol < bestVol) { bestVol = vol; bestRoom = std::atoi(a.tag); }
        }
    }
    if (bestRoom >= 0) {
        currentRoomId_ = bestRoom;
        if (zoneIdx >= 0 && zoneIdx < 9 && bestRoom < 64) {
            prog.visitedRooms[zoneIdx] |= (1ULL << bestRoom);
        }
    }
}

void Player::updateThrownWeapon(const Zone& zone, float dt, const DynamicCollider* dyn, int dynCount) {
    if (!weapon_.active) return;
    weapon_.timer += dt;
    if (!weapon_.returning) {
        Vec3 hitPos, hitNrm;
        float dist = 0.0f;
        float step = length(weapon_.vel) * dt;
        if (step > 1e-4f && raycastBVH(zone, weapon_.pos, normalize(weapon_.vel), step + 0.25f, hitPos, hitNrm, dist, dyn, dynCount)) {
            weapon_.pos = hitPos;
            weapon_.returning = true;
        } else {
            weapon_.pos += weapon_.vel * dt;
        }
        if (weapon_.timer >= 0.72f) weapon_.returning = true;
    } else {
        Vec3 target{feetPos_.x, feetPos_.y + 1.0f, feetPos_.z};
        Vec3 toPlayer = target - weapon_.pos;
        float d = length(toPlayer);
        if (d < 0.8f || weapon_.timer > 2.8f) weapon_.active = false;
        else weapon_.pos += (toPlayer * (1.0f / d)) * (19.0f * dt);
    }
}

void Player::pogoBounce(float velY) {
    velocity_.y = velY;
    grounded_ = false;
    plunging_ = false;
    jumpCurveActive_ = false;
    onPole_ = false;
    ledgeGrabbing_ = false;
    airKicksLeft_ = std::max(airKicksLeft_, 1);
}

void Player::knockbackOnly(const Vec3& knockDir, float power) {
    velocity_.x = knockDir.x * power;
    velocity_.z = knockDir.z * power;
    velocity_.y = 6.0f;
    grounded_ = false;
    sliding_ = false;
    wallRiding_ = false;
    onPole_ = false;
    ledgeGrabbing_ = false;
    knockbackTimer_ = 0.55f;
}

bool Player::takeDamage(GameProgression& prog, int halfHearts, const Vec3& knockDir) {
    if (hurtInvulnTimer_ > 0.0f || (sliding_ && slideTimer_ < 0.12f)) return false;
    prog.health = std::max(0, prog.health - halfHearts);
    hurtInvulnTimer_ = 1.0f;
    knockbackTimer_ = 0.42f;
    velocity_.x = knockDir.x * 5.4f;
    velocity_.z = knockDir.z * 5.4f;
    velocity_.y = 5.8f;
    grounded_ = false;
    sliding_ = false;
    wallRiding_ = false;
    onPole_ = false;
    ledgeGrabbing_ = false;
    sitting_ = false;
    return true;
}

bool Player::activeAttackHitbox(const GameProgression& prog, Vec3& outCenter, float& outRadius, float& outDamage) const {
    if (attackTimer_ <= 0.10f) return false;
    Vec3 fwd{std::sin(yaw_), 0.0f, std::cos(yaw_)};
    outCenter = Vec3{feetPos_.x, feetPos_.y + 0.9f, feetPos_.z} + fwd * 1.15f;
    bool tier2 = prog.has(Ability::Indignation) && prog.power >= 20.0f;
    bool tier3 = prog.has(Ability::Indignation) && prog.power >= 30.0f;
    outRadius = tier2 ? 2.1f : 1.55f;
    float base = (comboStep_ == 3 || strikebreakSwing_) ? 50.0f : 15.0f;
    if (tier3) base *= 1.35f;
    if (prog.has(Ability::MartialProwess)) base *= 1.25f;
    outDamage = base;
    return true;
}

void Player::update(const Zone& zone, GameProgression& prog, const PlayerInput& in,
                    float camYaw, float dt, PlayerEvents& outEvents, int zoneIdx,
                    const DynamicCollider* dyn, int dynCount) {
    outEvents = {};
    if (hitstopTimer_ > 0.0f) {
        hitstopTimer_ = std::max(0.0f, hitstopTimer_ - dt);
        return;
    }

    if (hurtInvulnTimer_ > 0.0f) hurtInvulnTimer_ = std::max(0.0f, hurtInvulnTimer_ - dt);
    if (knockbackTimer_ > 0.0f)  knockbackTimer_  = std::max(0.0f, knockbackTimer_ - dt);
    if (landAnimTimer_ > 0.0f)   landAnimTimer_   = std::max(0.0f, landAnimTimer_ - dt);
    if (hardLandTimer_ > 0.0f)   hardLandTimer_   = std::max(0.0f, hardLandTimer_ - dt);
    if (skidTimer_ > 0.0f)       skidTimer_       = std::max(0.0f, skidTimer_ - dt);
    if (ultraWindowTimer_ > 0.0f) ultraWindowTimer_ = std::max(0.0f, ultraWindowTimer_ - dt);
    if (poleCooldown_ > 0.0f)    poleCooldown_    = std::max(0.0f, poleCooldown_ - dt);
    if (ledgeJumpTimer_ > 0.0f)  ledgeJumpTimer_  = std::max(0.0f, ledgeJumpTimer_ - dt);
    if (ledgeHoldTimer_ > 0.0f)  ledgeHoldTimer_  = std::max(0.0f, ledgeHoldTimer_ - dt);
    if (wallKickAnimTimer_ > 0.0f) wallKickAnimTimer_ = std::max(0.0f, wallKickAnimTimer_ - dt);
    if (highJumpWindow_ > 0.0f)  highJumpWindow_  = std::max(0.0f, highJumpWindow_ - dt);
    if (afterimageTimer_ > 0.0f) afterimageTimer_ = std::max(0.0f, afterimageTimer_ - dt);
    if (safePosCheckTimer_ > 0.0f) safePosCheckTimer_ = std::max(0.0f, safePosCheckTimer_ - dt);

    auto canStandUp = [&]() -> bool {
        static constexpr float kOff[5][2] = {
            {0.0f, 0.0f},
            {kCapRadius * 0.85f, 0.0f}, {-kCapRadius * 0.85f, 0.0f},
            {0.0f, kCapRadius * 0.85f}, {0.0f, -kCapRadius * 0.85f}
        };
        for (int k = 0; k < 5; ++k) {
            Vec3 hp, hn;
            float hd = 0.0f;
            Vec3 orig{feetPos_.x + kOff[k][0], feetPos_.y + kCapRadius, feetPos_.z + kOff[k][1]};
            if (raycastBVH(zone, orig, {0.0f, 1.0f, 0.0f}, kCapStandTotalHeight - kCapRadius + 0.05f, hp, hn, hd, dyn, dynCount)) {
                return false;
            }
        }
        return true;
    };

    // Camera-relative wish direction (right-handed: cross(camFwd, up) = {-cy, 0, sy})
    float sy = std::sin(camYaw), cy = std::cos(camYaw);
    Vec3 camFwd{sy, 0.0f, cy};
    Vec3 camRight{-cy, 0.0f, sy};
    Vec3 wish = camRight * in.moveX + camFwd * in.moveY;
    float mag = length(wish);
    if (mag > 1.0f) { wish = wish * (1.0f / mag); mag = 1.0f; }

    if (mag > 0.1f || in.jumpDown || in.attackDown) sitting_ = false;

    // --- Aerial Finesse knockback recovery ---
    if (knockbackTimer_ > 0.0f && in.jumpDown && prog.has(Ability::AerialFinesse)) {
        knockbackTimer_ = 0.0f;
        velocity_.y = 7.8f;
        outEvents.jumped = true;
    }

    // --- Pole Grab, Climb & Perch ---
    if (!onPole_ && !grounded_ && !mantling_ && poleCooldown_ <= 0.0f && !plunging_) {
        const P3ZActor* actors = zone.actors();
        for (uint32_t i = 0; i < zone.numActors(); ++i) {
            if (actors[i].type != 7) continue; // BP_ClimbPole (pos.y = bottom, scale.y = height)
            float dx = feetPos_.x - actors[i].pos[0];
            float dz = feetPos_.z - actors[i].pos[2];
            float bot = actors[i].pos[1];
            float poleH = (actors[i].scale[1] > 0.5f) ? actors[i].scale[1] : actors[i].extent[1];
            float top = bot + poleH;
            if (dx * dx + dz * dz < 0.72f * 0.72f && feetPos_.y >= bot - 0.35f && feetPos_.y <= top + 0.35f) {
                onPole_ = true;
                polePos_ = {actors[i].pos[0], actors[i].pos[1], actors[i].pos[2]};
                poleMinY_ = bot + 0.05f;
                poleMaxY_ = top;
                feetPos_.y = std::clamp(feetPos_.y, poleMinY_, poleMaxY_);
                velocity_ = {0, 0, 0};
                wallRiding_ = false;
                ledgeGrabbing_ = false;
                jumpCurveActive_ = false;
                outEvents.ledgeGrabbed = true;
                break;
            }
        }
    }

    if (onPole_) {
        float climb = in.moveY;
        bool atTop = (feetPos_.y >= poleMaxY_ - 0.08f && climb >= 0.0f);
        if (atTop) {
            feetPos_.x = polePos_.x;
            feetPos_.z = polePos_.z;
            feetPos_.y = poleMaxY_;
        } else {
            feetPos_.x = polePos_.x - std::sin(yaw_) * 0.22f;
            feetPos_.z = polePos_.z - std::cos(yaw_) * 0.22f;
            feetPos_.y = std::clamp(feetPos_.y + climb * 3.8f * dt, poleMinY_, poleMaxY_);
        }
        yaw_ -= in.moveX * 2.8f * dt;
        if (std::abs(climb) > 0.25f && !atTop) {
            climbSfxTimer_ += dt;
            if (climbSfxTimer_ >= 0.26f) {
                climbSfxTimer_ = 0.0f;
                outEvents.climbed = true;
            }
        }
        if (in.jumpDown) {
            onPole_ = false;
            poleCooldown_ = 0.35f;
            velocity_.x = -std::sin(yaw_) * 6.5f;
            velocity_.z = -std::cos(yaw_) * 6.5f;
            velocity_.y = 10.6f;
            outEvents.jumped = true;
        } else if (in.slideDown || (climb < -0.25f && feetPos_.y <= poleMinY_ + 0.04f)) {
            onPole_ = false;
            poleCooldown_ = 0.35f;
            feetPos_.y = std::max(feetPos_.y, poleMinY_ - 0.05f);
            velocity_.y = in.slideDown ? -1.5f : 0.0f;
        }
        PlayerAnimState poleNext = (feetPos_.y >= poleMaxY_ - 0.08f) ? PlayerAnimState::PolePerch :
                     (climb > 0.2f ? PlayerAnimState::PoleClimb :
                     (climb < -0.2f ? PlayerAnimState::PoleDescend : PlayerAnimState::PoleGrab));
        if (poleNext != animState_) {
            animState_ = poleNext;
            animTime_ = 0.0f;
        } else {
            animTime_ += dt;
        }
        updateCurrentRoom(zone, prog, zoneIdx);
        return;
    }

    // --- Smooth Ledge Mantle Interpolation ---
    if (mantling_) {
        mantleTimer_ += dt;
        float u = std::clamp(mantleTimer_ / mantleDur_, 0.0f, 1.0f);
        auto smooth01 = [](float t) { return t * t * (3.0f - 2.0f * t); };
        float ty = smooth01(std::clamp(u / 0.65f, 0.0f, 1.0f));
        float txz = smooth01(std::clamp((u - 0.25f) / 0.75f, 0.0f, 1.0f));
        feetPos_.x = mantleStart_.x + (mantleEnd_.x - mantleStart_.x) * txz;
        feetPos_.y = mantleStart_.y + (mantleEnd_.y - mantleStart_.y) * ty;
        feetPos_.z = mantleStart_.z + (mantleEnd_.z - mantleStart_.z) * txz;
        if (u >= 1.0f) {
            mantling_ = false;
            grounded_ = true;
            velocity_ = {std::sin(yaw_) * 1.4f, 0.0f, std::cos(yaw_) * 1.4f};
        }
        if (animState_ != PlayerAnimState::LedgeJump) {
            animState_ = PlayerAnimState::LedgeJump;
            animTime_ = 0.0f;
        } else {
            animTime_ += dt;
        }
        updateCurrentRoom(zone, prog, zoneIdx);
        return;
    }

    // --- Ledge Grab & Mantle ---
    if (!ledgeGrabbing_ && !grounded_ && velocity_.y < 2.2f && velocity_.y > -12.0f && !plunging_ && !wallRiding_ && ledgeJumpTimer_ <= 0.0f) {
        Vec3 chest{feetPos_.x, feetPos_.y + 1.15f, feetPos_.z};
        Vec3 probeFwd = (mag > 0.2f) ? normalize(wish) : Vec3{std::sin(yaw_), 0.0f, std::cos(yaw_)};
        Vec3 wNrm, wHit;
        if (probeWallForward(zone, chest, probeFwd, 0.60f, 0.45f, wNrm, wHit, dyn, dynCount)) {
            Vec3 head{feetPos_.x, feetPos_.y + 1.90f, feetPos_.z};
            Vec3 hPos, hNrm; float hDist = 0.0f;
            if (!raycastBVH(zone, head, wNrm * -1.0f, 0.65f, hPos, hNrm, hDist, dyn, dynCount)) {
                Vec3 aboveLedge = wHit - wNrm * 0.25f + Vec3{0.0f, 0.95f, 0.0f};
                Vec3 fPos, fNrm; float fDist = 0.0f;
                if (raycastBVH(zone, aboveLedge, {0, -1, 0}, 1.45f, fPos, fNrm, fDist, dyn, dynCount) && fNrm.y > 0.75f) {
                    if (fPos.y >= feetPos_.y + 0.65f && fPos.y <= feetPos_.y + 1.75f) {
                        Vec3 cPos, cNrm; float cDist = 0.0f;
                        if (!raycastBVH(zone, fPos + Vec3{0.0f, 0.15f, 0.0f}, {0, 1, 0}, 1.35f, cPos, cNrm, cDist, dyn, dynCount)) {
                            ledgeGrabbing_ = true;
                            ledgeNormal_ = wNrm;
                            ledgeTopPos_ = fPos;
                            ledgeHoldTimer_ = 0.14f;
                            feetPos_ = {
                                wHit.x + wNrm.x * (cap_.radius + 0.06f),
                                fPos.y - 1.32f,
                                wHit.z + wNrm.z * (cap_.radius + 0.06f)
                            };
                            yaw_ = std::atan2(-wNrm.x, -wNrm.z);
                            velocity_ = {0, 0, 0};
                            jumpCurveActive_ = false;
                            airKicksLeft_ = prog.maxAirKicks();
                            wallClingsLeft_ = 5;
                            outEvents.ledgeGrabbed = true;
                        }
                    }
                }
            }
        }
    }

    if (ledgeGrabbing_) {
        Vec3 fPos, fNrm; float fDist = 0.0f;
        if (!raycastBVH(zone, ledgeTopPos_ + Vec3{0.0f, 0.45f, 0.0f}, {0, -1, 0}, 0.85f, fPos, fNrm, fDist, dyn, dynCount) || fNrm.y <= 0.75f) {
            ledgeGrabbing_ = false;
            ledgeJumpTimer_ = 0.20f;
        } else {
            ledgeTopPos_.y = fPos.y;
            feetPos_.y = fPos.y - 1.32f;
            float intoWall = (mag > 0.1f) ? dot(wish, ledgeNormal_ * -1.0f) : 0.0f;
            if (in.jumpDown || (ledgeHoldTimer_ <= 0.0f && intoWall > 0.55f)) {
                Vec3 cPos, cNrm; float cDist = 0.0f;
                if (!raycastBVH(zone, ledgeTopPos_ + Vec3{0.0f, 0.15f, 0.0f}, {0, 1, 0}, kCapStandTotalHeight + 0.05f, cPos, cNrm, cDist, dyn, dynCount)) {
                    ledgeGrabbing_ = false;
                    mantling_ = true;
                    mantleTimer_ = 0.0f;
                    mantleStart_ = feetPos_;
                    // Verify forward clearance onto ledge top using standing capsule
                    CapsuleCollider standCap{kCapRadius, kCapStandHalfHeight};
                    float totalH = kCapStandHalfHeight + kCapRadius;
                    Vec3 fwdDir{-ledgeNormal_.x, 0.0f, -ledgeNormal_.z};
                    Vec3 center{ledgeTopPos_.x, ledgeTopPos_.y + 0.04f + totalH, ledgeTopPos_.z};
                    Vec3 pushVel{fwdDir.x * 16.0f, 0.0f, fwdDir.z * 16.0f};
                    moveAndCollideCapsule(zone, standCap, center, pushVel, 1.0f / 60.0f, dyn, dynCount);
                    mantleEnd_ = {center.x, ledgeTopPos_.y + 0.02f, center.z};
                    velocity_ = {0, 0, 0};
                    outEvents.jumped = true;
                }
            } else if (in.slideDown || (ledgeHoldTimer_ <= 0.0f && intoWall < -0.55f)) {
                ledgeGrabbing_ = false;
                ledgeJumpTimer_ = 0.28f;
                velocity_ = ledgeNormal_ * 2.5f + Vec3{0, -1.5f, 0};
            }
        }
        if (ledgeGrabbing_) {
            if (animState_ != PlayerAnimState::LedgeGrab) {
                animState_ = PlayerAnimState::LedgeGrab;
                animTime_ = 0.0f;
            } else {
                animTime_ += dt;
            }
            updateCurrentRoom(zone, prog, zoneIdx);
            return;
        }
    }

    // --- Heal Focus (Good Graces boosts +1 half-heart per stack) ---
    bool healing = false;
    if (in.healHeld && prog.power >= 10.0f && prog.health < prog.maxHealth &&
        (grounded_ || prog.has(Ability::Pilgrimage))) {
        healing = true;
        healTimer_ += dt;
        healStepTimer_ += dt;
        if (healStepTimer_ >= 0.28f) { healStepTimer_ = 0.0f; outEvents.healTick = true; }
        if (healTimer_ >= 0.85f) {
            healTimer_ = 0.0f;
            prog.power = std::max(0.0f, prog.power - 10.0f);
            int healAmt = 2 + (int)prog.goodGracesCount; // 1 full heart + 1/2 heart per Good Graces
            prog.health = std::min(prog.maxHealth, prog.health + healAmt);
            outEvents.healed = true;
            outEvents.effectPos = feetPos_;
        }
    } else {
        healTimer_ = 0.0f;
        healStepTimer_ = 0.0f;
    }

    // --- Dream Breaker Combo & Strikebreak Charge ---
    if (attackTimer_ > 0.0f) {
        attackTimer_ = std::max(0.0f, attackTimer_ - dt);
        if (attackTimer_ <= 0.0f) strikebreakSwing_ = false;
    }
    if (comboWindowTimer_ > 0.0f) comboWindowTimer_ = std::max(0.0f, comboWindowTimer_ - dt);
    else if (attackTimer_ <= 0.0f) comboStep_ = 0;

    if (in.attackDown && !prog.has(Ability::DreamBreaker)) {
        outEvents.noWeapon = true;
    }

    if (prog.has(Ability::DreamBreaker)) {
        if (in.attackDown && attackTimer_ <= 0.10f) {
            comboStep_ = (comboStep_ % 3) + 1;
            attackTimer_ = 0.32f;
            comboWindowTimer_ = 0.60f;
            strikebreakSwing_ = false;
            outEvents.attacked = true;
            outEvents.atkCombo = comboStep_;
        }
        if (in.attackHeld && prog.has(Ability::Strikebreak)) {
            chargeHoldTimer_ += dt;
            if (!chargeReadyFired_ && chargeHoldTimer_ >= kChargeHoldTime) {
                chargeReadyFired_ = true;
                outEvents.chargeReady = true;
            }
        } else {
            if (wasAttackHeld_ && chargeHoldTimer_ >= kChargeHoldTime && prog.has(Ability::Strikebreak)) {
                comboStep_ = 3;
                attackTimer_ = 0.44f;
                strikebreakSwing_ = true;
                outEvents.attacked = true;
                outEvents.atkCombo = 3;
                if (prog.has(Ability::SoulCutter) && !weapon_.active) {
                    weapon_.active = true; weapon_.returning = false; weapon_.timer = 0.0f;
                    weapon_.pos = {feetPos_.x, feetPos_.y + 1.0f, feetPos_.z};
                    weapon_.vel = Vec3{std::sin(yaw_), 0.0f, std::cos(yaw_)} * kWeaponLaunchSpeed;
                    throwAnimTimer_ = 0.30f;
                    outEvents.threwWeapon = true;
                }
            }
            chargeHoldTimer_ = 0.0f;
            chargeReadyFired_ = false;
        }
    }
    wasAttackHeld_ = in.attackHeld;

    // --- Soul Cutter quick throw (X) ---
    if (throwAnimTimer_ > 0.0f) throwAnimTimer_ = std::max(0.0f, throwAnimTimer_ - dt);
    if (in.throwDown && prog.has(Ability::SoulCutter)) {
        if (!weapon_.active) {
            weapon_.active = true; weapon_.returning = false; weapon_.timer = 0.0f;
            weapon_.pos = {feetPos_.x, feetPos_.y + 1.0f, feetPos_.z};
            weapon_.vel = Vec3{std::sin(yaw_), 0.0f, std::cos(yaw_)} * kWeaponLaunchSpeed;
            throwAnimTimer_ = 0.32f;
            outEvents.threwWeapon = true;
        } else {
            weapon_.returning = true;
        }
    }
    updateThrownWeapon(zone, dt, dyn, dynCount);

    // --- Cling Gem Wall-Ride (smoothly wraps around curved walls & corners) ---
    if (wallRideTimer_ > 0.0f) wallRideTimer_ += dt;
    if (!grounded_ && in.slideHeld && prog.has(Ability::ClingGem) && !plunging_) {
        Vec3 center = {feetPos_.x, feetPos_.y + 0.85f, feetPos_.z};
        Vec3 wNrm, wHit;
        if (!wallRiding_ && wallClingsLeft_ > 0 && probeWallAround(zone, center, 0.72f, wNrm, wHit, dyn, dynCount)) {
            wallRiding_ = true;
            wallRideTimer_ = 0.01f;
            wallRideNormal_ = wNrm;
            --wallClingsLeft_;
            Vec3 fwd{std::sin(yaw_), 0.0f, std::cos(yaw_)};
            Vec3 right{-wNrm.z, 0.0f, wNrm.x};
            wallRideRight_ = dot(fwd, right) >= 0.0f;
            longJumping_ = false; backflipping_ = false;
            outEvents.wallRideStarted = true;
        } else if (wallRiding_) {
            Vec3 tang{-wallRideNormal_.z, 0.0f, wallRideNormal_.x};
            if (!wallRideRight_) tang = tang * -1.0f;
            Vec3 lookAhead = center + tang * 0.45f;
            Vec3 nA, hA;
            bool hitNow = probeWallAround(zone, center, 0.85f, wNrm, wHit, dyn, dynCount);
            bool hitAhead = probeWallAround(zone, lookAhead, 0.92f, nA, hA, dyn, dynCount);
            if ((!hitNow && !hitAhead) || wallRideTimer_ > 2.6f) {
                wallRiding_ = false;
            } else {
                Vec3 tgtN = hitNow ? wNrm : nA;
                if (hitNow && hitAhead) tgtN = normalize(wNrm * 0.55f + nA * 0.45f);
                wallRideNormal_ = normalize(wallRideNormal_ * 0.65f + tgtN * 0.35f);
            }
        }
    } else if (wallRiding_) {
        wallRiding_ = false;
    }

    // --- Slide, Crouch & Sunsetter Plunge ---
    if (grounded_) {
        if (in.slideDown && prog.has(Ability::Slide) && horizSpeed() > 2.2f && !sliding_) {
            sliding_ = true; slideTimer_ = 0.0f;
            slideDir_ = normalize(Vec3{velocity_.x, 0.0f, velocity_.z});
            crouching_ = false;
            hardLandTimer_ = 0.0f;
            outEvents.slid = true;
        } else if (in.slideHeld && !sliding_) {
            crouching_ = true;
        } else if (!in.slideHeld && crouching_) {
            if (canStandUp()) crouching_ = false;
        }
    } else {
        crouching_ = false; sliding_ = false;
        if (in.slideDown && prog.has(Ability::Sunsetter) && !plunging_ && !wallRiding_) {
            plunging_ = true; plungeTimer_ = 0.0f; jumpCurveActive_ = false;
            velocity_.x *= 0.25f; velocity_.z *= 0.25f; velocity_.y = 0.0f;
            outEvents.plunged = true;
        }
    }

    // --- Horizontal Movement & Sideflip Skid Detection ---
    if (wallRiding_) {
        Vec3 tang{-wallRideNormal_.z, 0.0f, wallRideNormal_.x};
        if (!wallRideRight_) tang = tang * -1.0f;
        float hSpd = Curves::wallRunHoriz(wallRideTimer_);
        float vSpd = Curves::wallRunVert(wallRideTimer_);
        velocity_.x = tang.x * hSpd - wallRideNormal_.x * 1.5f;
        velocity_.z = tang.z * hSpd - wallRideNormal_.z * 1.5f;
        velocity_.y = vSpd;
        yaw_ = std::atan2(tang.x, tang.z);
    } else if (plunging_) {
        plungeTimer_ += dt;
        velocity_.x = 0.0f; velocity_.z = 0.0f;
        velocity_.y = (plungeTimer_ < 0.14f) ? 1.5f : -22.0f;
    } else if (sliding_) {
        slideTimer_ += dt;
        float sSpd = Curves::slideSpeed(slideTimer_);
        // Preserve ultra momentum if slide-jumping repeatedly!
        if (ultrahopActive_) sSpd = std::min(kBunnyhopCap, std::max(sSpd, horizSpeed()));
        velocity_.x = slideDir_.x * sSpd;
        velocity_.z = slideDir_.z * sSpd;
        if (slideTimer_ >= kSlideDuration) {
            sliding_ = false;
            if (!canStandUp()) crouching_ = true;
        }
    } else if (knockbackTimer_ <= 0.0f) {
        float hSpdCur = horizSpeed();
        if (grounded_ && hSpdCur > 4.2f && mag > 0.35f) {
            Vec3 curDir{velocity_.x / hSpdCur, 0.0f, velocity_.z / hSpdCur};
            if (dot(wish, curDir) < -0.52f && skidTimer_ <= 0.0f) {
                skidTimer_ = 0.18f;
                skidPrevDir_ = curDir;
                outEvents.skidded = true;
            }
        }

        float targetSpeed = healing ? 1.5f : (crouching_ ? 2.2f : (hardLandTimer_ > 0.0f ? 1.2f : ((mag > 0.75f ? kSprintSpeed : kRunSpeed) * mag)));
        if (!grounded_ && hSpdCur > targetSpeed && mag > 0.1f) {
            targetSpeed = std::min(kBunnyhopCap, hSpdCur);
        }
        Vec3 targetVel = (mag > 0.05f) ? normalize(wish) * targetSpeed : Vec3{0.0f, 0.0f, 0.0f};
        float accel = grounded_ ? 48.0f : (48.0f * kAirControl);
        Vec3 horiz{velocity_.x, 0.0f, velocity_.z};
        Vec3 delta = targetVel - horiz;
        float dlen = length(delta);
        float maxStep = accel * dt;
        if (dlen > maxStep && dlen > 1e-5f) delta = delta * (maxStep / dlen);
        velocity_.x += delta.x;
        velocity_.z += delta.z;

        if (mag > 0.08f && !crouching_) {
            float targetYaw = std::atan2(wish.x, wish.z);
            float diff = targetYaw - yaw_;
            while (diff >  3.14159265f) diff -= 6.2831853f;
            while (diff < -3.14159265f) diff += 6.2831853f;
            yaw_ += diff * std::min(1.0f, 14.0f * dt);
        }
    }

    // --- Jump / Solar Wind / Ultra Sideflip / Backflip / High-Jump / Angle-Dependent Sun Greaves ---
    if (grounded_) coyoteTimer_ = kCoyoteTime;
    else           coyoteTimer_ = std::max(0.0f, coyoteTimer_ - dt);
    if (in.jumpDown) jumpBufferTimer_ = kJumpBuffer;
    else             jumpBufferTimer_ = std::max(0.0f, jumpBufferTimer_ - dt);

    if (jumpBufferTimer_ > 0.0f) {
        if (wallRiding_) {
            wallRiding_ = false;
            velocity_.x = wallRideNormal_.x * 8.5f + velocity_.x * 0.5f;
            velocity_.z = wallRideNormal_.z * 8.5f + velocity_.z * 0.5f;
            velocity_.y = 10.6f;
            jumpCurveActive_ = false; jumpBufferTimer_ = 0.0f;
            outEvents.jumped = true;
        } else if (coyoteTimer_ > 0.0f) {
            if (sliding_ && prog.has(Ability::SolarWind)) {
                sliding_ = false; longJumping_ = true;
                float boost = std::min(kBunnyhopCap, std::max(kLongJumpPower, horizSpeed() * 1.15f));
                velocity_.x = slideDir_.x * boost;
                velocity_.z = slideDir_.z * boost;
                velocity_.y = 8.6f;
                jumpCurveActive_ = false;
                ultrahopActive_ = true;
                outEvents.longJumped = true;
                outEvents.spawnAfterimage = true;
                outEvents.afterimageGold = (boost >= 13.0f);
            } else if (highJumpWindow_ > 0.0f) {
                highJumping_ = true; highJumpWindow_ = 0.0f;
                velocity_.y = kHighJumpVel;
                jumpCurveActive_ = false;
                outEvents.highJumped = true;
            } else if (skidTimer_ > 0.0f) {
                // Sideflip / Ultra Sideflip!
                bool ultra = (ultraWindowTimer_ > 0.0f);
                skidTimer_ = 0.0f;
                backflipping_ = true;
                float spd = ultra ? std::min(kBunnyhopCap, std::max(10.5f, horizSpeed() * 1.25f)) : 5.8f;
                velocity_.x = -skidPrevDir_.x * spd;
                velocity_.z = -skidPrevDir_.z * spd;
                velocity_.y = ultra ? 12.6f : 11.4f;
                yaw_ = std::atan2(-skidPrevDir_.x, -skidPrevDir_.z);
                jumpCurveActive_ = false;
                outEvents.sideFlipped = true;
                if (ultra) {
                    ultrahopActive_ = true;
                    outEvents.bunnyhopped = true;
                    outEvents.spawnAfterimage = true;
                    outEvents.afterimageGold = true;
                }
            } else if (crouching_ && canStandUp()) {
                crouching_ = false; backflipping_ = true;
                velocity_.x = -std::sin(yaw_) * 4.5f;
                velocity_.z = -std::cos(yaw_) * 4.5f;
                velocity_.y = kHighJumpVel * 0.92f;
                jumpCurveActive_ = false;
                outEvents.backFlipped = true;
            } else if (!crouching_) {
                jumpCurveActive_ = true; jumpCurveTimer_ = 0.0f;
                velocity_.y = Curves::jumpVelStandard(0.0f);
                if (horizSpeed() > 10.5f) outEvents.bunnyhopped = true;
                outEvents.jumped = true;
            }
            grounded_ = false; coyoteTimer_ = 0.0f; jumpBufferTimer_ = 0.0f; hardLandTimer_ = 0.0f;
        } else if (airKicksLeft_ > 0 && prog.has(Ability::SunGreaves)) {
            // Angle-dependent Sun Greaves wall-kick!
            Vec3 center = {feetPos_.x, feetPos_.y + 0.85f, feetPos_.z};
            Vec3 wNrm, wHit;
            if (probeWallAround(zone, center, 1.08f, wNrm, wHit, dyn, dynCount)) {
                --airKicksLeft_;
                wallKickAnimTimer_ = 0.35f;
                plunging_ = false; jumpCurveActive_ = false;

                Vec3 hVel{velocity_.x, 0.0f, velocity_.z};
                float hSpd = length(hVel);
                Vec3 inDir = (hSpd > 0.5f) ? (hVel * (1.0f / hSpd)) : Vec3{std::sin(yaw_), 0.0f, std::cos(yaw_)};
                float perp = std::clamp(-dot(inDir, wNrm), 0.0f, 1.0f); // 1=head-on, 0=parallel skim

                // Head-on -> maximum height; Parallel skim -> maximum horizontal speed/distance
                velocity_.y = 8.2f + (11.8f - 8.2f) * perp;
                Vec3 tang = inDir - wNrm * dot(inDir, wNrm);
                float tLen = length(tang);
                if (tLen > 1e-4f) tang = tang * (1.0f / tLen);
                float outHoriz = std::min(13.8f, std::max(7.2f, hSpd * (1.15f - 0.15f * perp)));
                float pushOff = 6.2f + 2.6f * perp;
                velocity_.x = tang.x * outHoriz * (1.0f - perp * 0.65f) + wNrm.x * pushOff;
                velocity_.z = tang.z * outHoriz * (1.0f - perp * 0.65f) + wNrm.z * pushOff;
                float resSpd = horizSpeed();
                if (resSpd > 13.8f) {
                    velocity_.x *= 13.8f / resSpd;
                    velocity_.z *= 13.8f / resSpd;
                }
                yaw_ = std::atan2(velocity_.x, velocity_.z);
                jumpBufferTimer_ = 0.0f;
                outEvents.wallKicked = true;
                outEvents.effectPos = wHit;
                outEvents.spawnAfterimage = true;
                outEvents.afterimageGold = true;
            }
        }
    }

    // Speed afterimage trail during high-speed Solar Wind / Ultra tech
    if (!grounded_ && horizSpeed() > 11.2f && afterimageTimer_ <= 0.0f) {
        afterimageTimer_ = 0.09f;
        outEvents.spawnAfterimage = true;
        outEvents.afterimageGold = (horizSpeed() > 13.5f);
    }

    // --- Gravity & JumpCurve ---
    if (!wallRiding_ && !plunging_) {
        if (jumpCurveActive_) {
            jumpCurveTimer_ += dt;
            if (!in.jumpHeld || jumpCurveTimer_ >= 0.48f) jumpCurveActive_ = false;
            else velocity_.y = Curves::jumpVelStandard(jumpCurveTimer_);
        }
        if (!jumpCurveActive_) {
            float gScale = longJumping_ ? kLongJumpGravScale : 1.0f;
            if (!in.jumpHeld && velocity_.y > 3.5f && !backflipping_ && !highJumping_) gScale *= 1.4f;
            velocity_.y = std::max(-28.0f, velocity_.y - kGravity * gScale * dt);
        }
        if (!grounded_ && velocity_.y < peakFallSpeed_) peakFallSpeed_ = velocity_.y;
    }

    // --- Capsule Collision (Sub-stepped + Step-up + Dynamic Actors) ---
    cap_.radius = kCapRadius;
    cap_.halfHeight = (sliding_ || crouching_) ? kCapCrouchHalfHeight : kCapStandHalfHeight;
    float totalHalf = cap_.halfHeight + cap_.radius;
    Vec3 center = {feetPos_.x, feetPos_.y + totalHalf, feetPos_.z};
    CollisionResult col = moveAndCollideCapsule(zone, cap_, center, velocity_, dt, dyn, dynCount);
    feetPos_ = {center.x, center.y - totalHalf, center.z};

    if (col.grounded) {
        stuckTimer_ = 0.0f;
        stuckAnchor_ = feetPos_;
        if (!grounded_) {
            if (plunging_) {
                plunging_ = false;
                highJumpWindow_ = 0.18f;
                outEvents.plungeLanded = true;
            } else if (peakFallSpeed_ < -20.0f) {
                hardLandTimer_ = 0.65f;
                outEvents.hardLanded = true;
            } else if (peakFallSpeed_ < -4.0f) {
                landAnimTimer_ = 0.24f;
                outEvents.landed = true;
            }
            if (longJumping_) ultraWindowTimer_ = 0.18f;
            peakFallSpeed_ = 0.0f;
        }
        grounded_ = true;
        walkedOff_ = false;
        longJumping_ = false; backflipping_ = false; highJumping_ = false;
        if (!sliding_ && horizSpeed() < 9.5f) ultrahopActive_ = false;
        airKicksLeft_ = prog.maxAirKicks();
        wallClingsLeft_ = 5;
        if (col.groundNormal.y > 0.90f && hurtInvulnTimer_ <= 0.0f && horizSpeed() < 9.0f &&
            (safePosCheckTimer_ <= 0.0f && lengthSq(feetPos_ - lastSafePos_) > 0.25f)) {
            safePosCheckTimer_ = 0.25f;
            // Verify solid static floor in 4 directions around feet so we never save a ledge edge
            static constexpr float kOffsets[4][2] = {{0.38f, 0.0f}, {-0.38f, 0.0f}, {0.0f, 0.38f}, {0.0f, -0.38f}};
            bool allSolid = true;
            for (int k = 0; k < 4; ++k) {
                Vec3 hp, hn;
                float hd = 0.0f;
                Vec3 probeOrig{feetPos_.x + kOffsets[k][0], feetPos_.y + 0.35f, feetPos_.z + kOffsets[k][1]};
                if (!raycastBVH(zone, probeOrig, {0.0f, -1.0f, 0.0f}, 0.95f, hp, hn, hd) || hn.y <= 0.65f) {
                    allSolid = false;
                    break;
                }
            }
            if (allSolid && !touchesHazard(zone, feetPos_, kCapRadius, kCapStandTotalHeight)) lastSafePos_ = feetPos_;
        }
    } else {
        // Every jump clears grounded_ before the move, so this is only true when the floor drops away
        if (grounded_) walkedOff_ = true;
        grounded_ = false;
        if (!onPole_ && !ledgeGrabbing_ && !wallRiding_ && mag > 0.25f) {
            if (lengthSq(feetPos_ - stuckAnchor_) < 0.02f * 0.02f) {
                stuckTimer_ += dt;
                if (stuckTimer_ >= 0.50f) {
                    Vec3 nudge = col.hitWall ? (col.wallNormal * 0.25f) : (normalize(wish) * 0.18f);
                    feetPos_ += nudge + Vec3{0.0f, 0.20f, 0.0f};
                    velocity_.y = std::max(velocity_.y, 2.5f);
                    stuckTimer_ = 0.0f;
                    stuckAnchor_ = feetPos_;
                }
            } else {
                stuckAnchor_ = feetPos_;
                stuckTimer_ = 0.0f;
            }
        } else {
            stuckAnchor_ = feetPos_;
            stuckTimer_ = 0.0f;
        }
    }

    // Pit-fall and hazard zone SafeZone respawn (costs 1 half-heart)
    const float capHeight = 2.0f * (cap_.halfHeight + cap_.radius);
    if (feetPos_.y < -55.0f ||
        (touchesHazard(zone, feetPos_, cap_.radius, capHeight) &&
         !touchesHazard(zone, lastSafePos_, kCapRadius, kCapStandTotalHeight))) {
        prog.health = std::max(0, prog.health - 1);
        feetPos_ = lastSafePos_;
        velocity_ = {0, 0, 0};
        ledgeGrabbing_ = mantling_ = onPole_ = wallRiding_ = false;
        sliding_ = longJumping_ = plunging_ = false;
        peakFallSpeed_ = 0.0f;
        hurtInvulnTimer_ = 1.0f;
        outEvents.hurt = true;
        if (prog.health <= 0) outEvents.died = true;
    }

    updateCurrentRoom(zone, prog, zoneIdx);

    // --- Animation State Machine ---
    PlayerAnimState nextState = PlayerAnimState::Idle;
    float hSpd = horizSpeed();
    // Going down a ramp leaves the floor for a few ticks: keep the ground animation while it is just below
    if (walkedOff_) {
        Vec3 hp, hn;
        float hd = 0.0f;
        walkedOff_ = !grounded_ && velocity_.y < 3.0f && !onPole_ && !ledgeGrabbing_ &&
                     raycastBVH(zone, feetPos_ + Vec3{0.0f, 0.10f, 0.0f}, {0.0f, -1.0f, 0.0f}, kRampAnimProbe + 0.10f,
                                hp, hn, hd, dyn, dynCount) && hn.y > 0.65f;
    }
    const bool animGrounded = grounded_ || walkedOff_;
    if (sitting_)                    nextState = PlayerAnimState::Sit;
    else if (knockbackTimer_ > 0.1f) nextState = PlayerAnimState::KnockBack;
    else if (throwAnimTimer_ > 0.0f) nextState = PlayerAnimState::Throw;
    else if (attackTimer_ > 0.0f)    nextState = (comboStep_ == 2) ? PlayerAnimState::Atk2 : (comboStep_ == 3 ? PlayerAnimState::Atk3 : PlayerAnimState::Atk1);
    else if (healing)                nextState = PlayerAnimState::Heal;
    else if (wallRiding_)            nextState = wallRideRight_ ? PlayerAnimState::WallRideR : PlayerAnimState::WallRideL;
    else if (plunging_)              nextState = PlayerAnimState::Plunge;
    else if (wallKickAnimTimer_ > 0.0f) nextState = PlayerAnimState::WallKick;
    else if (ledgeJumpTimer_ > 0.0f) nextState = PlayerAnimState::LedgeJump;
    else if (sliding_)               nextState = PlayerAnimState::Slide;
    else if (crouching_)             nextState = PlayerAnimState::Crouch;
    else if (hardLandTimer_ > 0.0f)  nextState = PlayerAnimState::HardLand;
    else if (!animGrounded) {
        if (backflipping_)           nextState = PlayerAnimState::BackFlip;
        else if (longJumping_)       nextState = PlayerAnimState::LongJump;
        else if (highJumping_)       nextState = PlayerAnimState::HighJump;
        else if (hSpd > 11.5f)       nextState = PlayerAnimState::Bunnyhop;
        else if (velocity_.y >= 0.0f) nextState = PlayerAnimState::Jump;
        else                         nextState = PlayerAnimState::Fall;
    } else if (landAnimTimer_ > 0.0f && hSpd < 2.0f) {
        nextState = PlayerAnimState::Land;
    } else if (hSpd > 0.6f) {
        nextState = PlayerAnimState::Run;
        stepTimer_ += dt * (hSpd / kRunSpeed);
        if (stepTimer_ >= 0.34f) {
            stepTimer_ = 0.0f;
            outEvents.stepped = true;
        }
    } else {
        stepTimer_ = 0.25f;
    }

    if (nextState != animState_) {
        animState_ = nextState;
        animTime_ = 0.0f;
    } else {
        animTime_ += dt;
    }
}
