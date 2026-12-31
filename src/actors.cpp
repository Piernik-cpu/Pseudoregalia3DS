#include "actors.h"
#include "asset_path.h"
#include "zone_manager.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>

bool WorldActors::flagGet(const WorldFlags& fl, int zoneIdx, int actorIdx) {
    int bit = (zoneIdx * 56 + (actorIdx % 56)) & 511;
    return (fl.collectedMask[bit >> 5] & (1u << (bit & 31))) != 0;
}

void WorldActors::flagSet(WorldFlags& fl, int zoneIdx, int actorIdx) {
    int bit = (zoneIdx * 56 + (actorIdx % 56)) & 511;
    fl.collectedMask[bit >> 5] |= (1u << (bit & 31));
}

bool WorldActors::initGraphics() {
    goatlingIdle_.load("anim/goatling_idle.p3an");
    goatlingTalk_.load("anim/goatling_talk.p3an");
    return true;
}

void WorldActors::shutdownGraphics() {
    goatlingMesh_.shutdown();
    hasGoatlings_ = false;
}

bool WorldActors::loadDialogues(const char* assetPath) {
    dialogues_.clear();
    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    FILE* f = std::fopen(fullPath, "rb");
    if (!f) return false;
    char magic[4]{};
    uint32_t cnt = 0;
    if (std::fread(magic, 1, 4, f) != 4 || std::memcmp(magic, "P3DL", 4) != 0 || std::fread(&cnt, 4, 1, f) != 1) {
        std::fclose(f);
        return false;
    }
    dialogues_.resize(cnt);
    std::fread(dialogues_.data(), sizeof(DialogueEntry), cnt, f);
    std::fclose(f);
    return true;
}

void WorldActors::setToast(const char* msg, float dur) {
    std::snprintf(toast_, sizeof(toast_), "%s", msg);
    toastTimer_ = dur;
}

void WorldActors::loadFromZone(const Zone& zone, int zoneIndex, const WorldFlags& flags, TexCache& texCache,
                               const Vec3& spawnPos) {
    count_ = 0;
    dynColCount_ = 0;
    visOpaqueCount_ = 0;
    visTransCount_ = 0;
    visGoatlingCount_ = 0;
    trialRunning_ = false;
    activeTrialIdx_ = -1;
    activeTrialActor_ = -1;
    toastTimer_ = 0.0f;
    toast_[0] = '\0';
    interactPrompt_[0] = '\0';
    transHint_[0] = '\0';
    for (int i = 0; i < 1024; ++i) zoneToLocal_[i] = -1;

    const P3ZActor* za = zone.actors();
    uint32_t na = zone.numActors();
    bool needGoat = false;
    int nextPersist = 0;

    for (uint32_t i = 0; i < na && count_ < kMaxActors; ++i) {
        uint8_t t = za[i].type;
        // Type 10 (BP_Note) is an unfinished leftover with no text; the readable notes are type 14/2
        if (t == 0 || t == 6 || t == 10 || t == 11 || t == 17 || t == 23) continue;
        if (i < 1024) zoneToLocal_[i] = count_;
        RuntimeActor& ra = list_[count_];
        ra.type = t;
        ra.subtype = za[i].subtype;
        ra.flags = za[i].flags;
        ra.propMeshId = za[i].propMeshId;
        ra.persistIdx = -1;
        for (int k = 0; k < 4; ++k) ra.links[k] = za[i].linkedIdx[k];
        ra.basePos = {za[i].pos[0], za[i].pos[1], za[i].pos[2]};
        ra.pos = ra.basePos;
        ra.prevPos = ra.basePos;
        ra.rot = {za[i].rot[0], za[i].rot[1], za[i].rot[2]};
        ra.scale = {za[i].scale[0], za[i].scale[1], za[i].scale[2]};
        ra.extent = {za[i].extent[0], za[i].extent[1], za[i].extent[2]};
        ra.deltaPos = {za[i].deltaPos[0], za[i].deltaPos[1], za[i].deltaPos[2]};
        for (int k = 0; k < 4; ++k) ra.fparam[k] = za[i].fparam[k];
        ra.iparam[0] = za[i].iparam[0];
        ra.iparam[1] = za[i].iparam[1];
        std::memcpy(ra.tag, za[i].tag, 32);
        std::memcpy(ra.param, za[i].param, 32);
        ra.timer = 0.0f;
        ra.moveT = 0.0f;
        ra.dynIdx = -1;
        if ((t == 3 || t == 4 || t == 9 || t == 12 || t == 19) && nextPersist < 56) {
            ra.persistIdx = (int16_t)(nextPersist++);
            ra.triggered = flagGet(flags, zoneIndex, ra.persistIdx);
        } else {
            ra.triggered = false;
        }

        if (t == 14 && ra.subtype == 0) needGoat = true;
        if (t == 16 && ra.subtype == 0) {
            // Encounter ForceWall starts OPEN until triggered
            ra.active = false;
        } else if (t == 15) {
            // Trial gates/platforms hidden until trial crystal hit
            ra.active = false;
        } else {
            ra.active = !(ra.triggered && (t == 3 || t == 4 || t == 9 || t == 12));
        }

        // Allocate dynamic collider slots for solid actors
        if ((t == 4 || (t == 5 && ra.subtype == 1) || t == 9 || t == 16 || t == 19 || t == 22 || (t == 15 && ra.subtype == 1)) &&
            dynColCount_ < kMaxDynColliders) {
            if (!(t == 16 && ra.subtype == 1)) {
                ra.dynIdx = dynColCount_++;
            }
        }
        ++count_;
    }

    // Remap zone-indexed links into local list_ indices
    for (int i = 0; i < count_; ++i) {
        if (list_[i].type == 5 && list_[i].subtype == 0) {
            for (int k = 0; k < 4; ++k) {
                int zidx = list_[i].links[k];
                list_[i].links[k] = (zidx >= 0 && zidx < 1024) ? zoneToLocal_[zidx] : -1;
            }
        } else if (list_[i].type == 14 && list_[i].subtype == 1) {
            int rw = list_[i].iparam[1];
            list_[i].iparam[1] = (rw >= 0 && rw < 1024) ? zoneToLocal_[rw] : -1;
        }
    }

    // Lazy-load Goatling NPC skeletal mesh only in zones with NPCs
    if (needGoat && !hasGoatlings_) {
        hasGoatlings_ = goatlingMesh_.load("skel/goatling.p3sk");
        if (hasGoatlings_) goatlingMesh_.preloadTextures(texCache);
    } else if (!needGoat && hasGoatlings_) {
        goatlingMesh_.shutdown();
        hasGoatlings_ = false;
    }
    rebuildDynamicColliders();
    resetTransitionAnchor(spawnPos);
}

void WorldActors::resetTransitionAnchor(const Vec3& pos) {
    spawnPos_ = pos;
    leftSpawnZone_ = false;
    transGraceTimer_ = 1.8f;
    Vec3 pCenter{pos.x, pos.y + 0.85f, pos.z};
    for (int i = 0; i < count_; ++i) {
        if (list_[i].type != 1) continue;
        Vec3 d = pCenter - list_[i].pos;
        list_[i].triggered = (std::abs(d.x) <= list_[i].extent.x + 0.5f &&
                              std::abs(d.y) <= list_[i].extent.y + 0.5f &&
                              std::abs(d.z) <= list_[i].extent.z + 0.5f);
    }
}

void WorldActors::rebuildDynamicColliders() {
    for (int i = 0; i < count_; ++i) {
        const RuntimeActor& a = list_[i];
        if (a.dynIdx < 0) continue;
        DynamicCollider& dc = dynCols_[a.dynIdx];
        dc.active = a.active;
        float c = std::abs(std::cos(a.rot.y));
        float s = std::abs(std::sin(a.rot.y));
        float ex = a.extent.x * c + a.extent.z * s;
        float ez = a.extent.x * s + a.extent.z * c;
        dc.minB = {a.pos.x - ex, a.pos.y - a.extent.y, a.pos.z - ez};
        dc.maxB = {a.pos.x + ex, a.pos.y + a.extent.y, a.pos.z + ez};
        dc.carryDelta = a.pos - a.prevPos;
    }
}

void WorldActors::setEncounterLocked(int encId, bool locked) {
    for (int i = 0; i < count_; ++i) {
        if (list_[i].type == 16 && list_[i].subtype == 0 && list_[i].iparam[0] == encId) {
            list_[i].active = locked;
        }
    }
    rebuildDynamicColliders();
}

namespace {
// The Strong Eyes key is spawned at runtime, so it has no per-zone persistIdx. Record its pickup in
// bit 504 of collectedMask: zones 0-8 only use bits 0-503.
constexpr int kKeeperKeyFlagZone = 9;
constexpr int kKeeperKeyFlagIdx = 0;
constexpr const char* kKeeperKeyTag = "KeeperKey";
constexpr float kRestRadius = 2.6f;
} // namespace

void WorldActors::spawnSmallKey(const Vec3& pos) {
    if (count_ >= kMaxActors) return;
    RuntimeActor& k = list_[count_++];
    k = RuntimeActor{};
    k.type = 12;
    k.subtype = 1;
    k.propMeshId = (int16_t)PropId::SmallKey;
    k.active = true;
    k.basePos = pos + Vec3{0.0f, 1.2f, 0.0f};
    k.pos = k.basePos;
    k.extent = {0.8f, 0.8f, 0.8f};
    k.iparam[0] = 0;
    std::snprintf(k.tag, sizeof(k.tag), "%s", kKeeperKeyTag);
}

// Put the key back if Strong Eyes was beaten but the key was never picked up (death, zone change, quit)
void WorldActors::restoreKeeperKey(const WorldFlags& flags, const Vec3& pos) {
    if (!flagGet(flags, kKeeperKeyFlagZone, kKeeperKeyFlagIdx)) spawnSmallKey(pos);
}

bool WorldActors::isRestPoint(const Vec3& feetPos) const {
    Vec3 pCenter{feetPos.x, feetPos.y + 0.85f, feetPos.z};
    for (int i = 0; i < count_; ++i) {
        float r = kRestRadius + 0.1f;
        if (list_[i].type == 2 && lengthSq(pCenter - list_[i].pos) < r * r) return true;
    }
    return false;
}

void WorldActors::update(const Zone& zone, int zoneIndex, Player& player, GameProgression& prog,
                         WorldFlags& flags, bool interactDown, float dt,
                         VfxSystem& vfx, AudioSystem& audio,
                         PendingTransition& outTrans, ActorPopupEvent& outPopup,
                         bool& outStartKeeperBoss, bool& outSaveNow) {
    (void)zone;
    outTrans.triggered = false;
    outPopup = ActorPopupEvent{};
    outStartKeeperBoss = false;
    outSaveNow = false;
    interactPrompt_[0] = '\0';
    transHint_[0] = '\0';

    animPhase_ += dt * 2.5f;
    goatTime_ += dt;
    if (hasGoatlings_ && visGoatlingCount_ > 0) goatlingMesh_.evalPose(&goatlingIdle_, goatTime_, true, dt);
    if (transGraceTimer_ > 0.0f) transGraceTimer_ = std::max(0.0f, transGraceTimer_ - dt);
    if (toastTimer_ > 0.0f) toastTimer_ = std::max(0.0f, toastTimer_ - dt);

    const Vec3& pp = player.feetPos();
    Vec3 pCenter{pp.x, pp.y + 0.85f, pp.z};
    if (!leftSpawnZone_) {
        float dx = pp.x - spawnPos_.x;
        float dz = pp.z - spawnPos_.z;
        if (dx * dx + dz * dz > 1.0f * 1.0f) leftSpawnZone_ = true;
    }
    float bestHintDistSq = 6.0f * 6.0f;

    Vec3 atkPos; float atkRad = 0.0f, atkDmg = 0.0f;
    bool atkActive = player.activeAttackHitbox(prog, atkPos, atkRad, atkDmg);
    const ThrownWeapon& tw = player.thrownWeapon();

    // Update active Time Trial timer
    if (trialRunning_) {
        trialTimer_ += dt;
    }

    for (int i = 0; i < count_; ++i) {
        RuntimeActor& a = list_[i];
        a.prevPos = a.pos;
        if (a.timer > 0.0f) a.timer = std::max(0.0f, a.timer - dt);

        // Moving gates / LockDoor smooth slide animations
        if (a.type == 4 && a.triggered) {
            if (a.moveT < 1.0f) {
                a.moveT = std::min(1.0f, a.moveT + dt * 0.9f);
                a.pos = a.basePos + Vec3{0.0f, -4.9f * a.moveT, 0.0f};
                if (a.moveT >= 1.0f) { a.active = false; audio.playSFX(SfxId::DoorStop, 0.7f); }
            }
            continue;
        }
        if (a.type == 5 && a.subtype == 1) {
            float target = a.triggered ? 1.0f : 0.0f;
            if (std::abs(a.moveT - target) > 0.001f) {
                float step = dt * 0.7f;
                if (a.moveT < target) a.moveT = std::min(target, a.moveT + step);
                else a.moveT = std::max(target, a.moveT - step);
                a.pos = a.basePos + a.deltaPos * a.moveT;
                if (a.moveT == target) audio.playSFX(SfxId::DoorStop, 0.65f);
            }
            continue;
        }
        if (a.type == 19 && a.triggered) {
            if (a.moveT < 1.0f) {
                a.moveT = std::min(1.0f, a.moveT + dt * 1.8f);
                a.pos = a.basePos + a.deltaPos * a.moveT;
            }
        }
        // JumpBubble respawn after pop
        if (a.type == 8 && !a.active) {
            if (a.timer <= 0.0f) a.active = true;
            continue;
        }

        if (!a.active) continue;

        Vec3 d = pCenter - a.pos;
        float distSq = lengthSq(d);

        if (a.type == 1) { // TransitionZone
            bool insidePad = (std::abs(d.x) <= a.extent.x + 0.5f &&
                              std::abs(d.y) <= a.extent.y + 0.5f &&
                              std::abs(d.z) <= a.extent.z + 0.5f);
            if (a.triggered && !insidePad) {
                a.triggered = false;
            }
            if (distSq < 18.0f * 18.0f && a.timer <= 0.0f) {
                a.timer = 0.24f;
                float rx = (float((int(animPhase_ * 17.0f) + i * 31) % 100) / 50.0f - 1.0f) * std::min(a.extent.x * 0.6f, 1.2f);
                float ry = (float((int(animPhase_ * 29.0f) + i * 13) % 100) / 50.0f - 1.0f) * std::min(a.extent.y * 0.6f, 1.2f);
                float rz = (float((int(animPhase_ * 43.0f) + i * 19) % 100) / 50.0f - 1.0f) * std::min(a.extent.z * 0.6f, 1.2f);
                vfx.spawnPortalMote(a.pos + Vec3{rx, ry, rz});
            }
            if (distSq < bestHintDistSq) {
                int zIdx = ZoneManager::findZoneIndex(a.tag);
                if (zIdx >= 0) {
                    bestHintDistSq = distSq;
                    std::snprintf(transHint_, sizeof(transHint_), "-> %s", ZoneManager::zoneDisplayName(zIdx));
                }
            }
            if (transGraceTimer_ <= 0.0f && leftSpawnZone_ && !a.triggered &&
                std::abs(d.x) <= a.extent.x &&
                std::abs(d.y) <= a.extent.y &&
                std::abs(d.z) <= a.extent.z) {
                // Block Zone_Tower PrincessChambers transition until 5 Major Keys held
                if (std::strcmp(a.param, "chamberStart") == 0 && prog.majorKeyCount() < 5) {
                    char msg[64];
                    std::snprintf(msg, sizeof(msg), "Sealed - Requires %d/5 Major Keys", prog.majorKeyCount());
                    setToast(msg, 2.0f);
                } else {
                    outTrans.triggered = true;
                    std::snprintf(outTrans.targetZone, sizeof(outTrans.targetZone), "%s", a.tag);
                    std::snprintf(outTrans.startTag, sizeof(outTrans.startTag), "%s", a.param);
                    return;
                }
            }
        } else if (a.type == 2) { // Save Crystal / Rest Chair
            if (distSq < kRestRadius * kRestRadius) {
                std::snprintf(interactPrompt_, sizeof(interactPrompt_), "[A] Rest");
                if (interactDown) {
                    prog.health = prog.maxHealth;
                    prog.power = prog.maxPower;
                    std::snprintf(flags.respawnZone, sizeof(flags.respawnZone), "%s", ZoneManager::zoneName(zoneIndex));
                    flags.respawnPos = pp;
                    flags.respawnYaw = player.yaw();
                    flags.hasRespawn = true;
                    if (a.subtype == 1) player.setSitting(true);
                    vfx.spawnSparkle(a.pos, 10, 110, 255, 175);
                    audio.playSFX(SfxId::Save, 0.85f);
                    outSaveNow = true;
                    setToast("Rested & Saved (HP/MP Restored)");
                }
            }
        } else if (a.type == 3) { // Upgrade Orb
            // Skip Time Trial reward orb until trial earned
            if (a.iparam[0] >= 30 && !a.triggered) continue;
            if (distSq < 1.65f * 1.65f) {
                a.active = false;
                if (a.persistIdx >= 0) flagSet(flags, zoneIndex, a.persistIdx);
                prog.grantUpgradeById(a.iparam[0]);
                vfx.spawnSparkle(a.pos, 14, 255, 240, 140);
                audio.playSFX(SfxId::UpgradeGet, 0.9f);
                outPopup.kind = ActorPopupEvent::Upgrade;
                outPopup.id = a.iparam[0];
                std::snprintf(outPopup.title, sizeof(outPopup.title), "%s", a.tag);
            }
        } else if (a.type == 4) { // Locked Door
            if (distSq < 3.0f * 3.0f && !a.triggered) {
                if (prog.smallKeys > 0) {
                    std::snprintf(interactPrompt_, sizeof(interactPrompt_), "[A] Unlock");
                    if (interactDown) {
                        --prog.smallKeys;
                        a.triggered = true;
                        if (a.persistIdx >= 0) flagSet(flags, zoneIndex, a.persistIdx);
                        audio.playSFX(SfxId::DoorSlide, 0.85f);
                        setToast("Door Unlocked");
                    }
                } else {
                    std::snprintf(interactPrompt_, sizeof(interactPrompt_), "Locked (Need Small Key)");
                }
            }
        } else if (a.type == 5 && a.subtype == 0) { // HitSwitch lever
            bool hit = (atkActive && lengthSq(atkPos - a.pos) <= (atkRad + 1.2f) * (atkRad + 1.2f)) ||
                       (tw.active && lengthSq(tw.pos - a.pos) <= 1.4f * 1.4f);
            if (hit && a.timer <= 0.0f && !((a.flags & 1u) && a.triggered)) {
                a.triggered = !a.triggered;
                a.timer = 0.55f;
                for (int k = 0; k < 4; ++k) {
                    int li = a.links[k];
                    if (li >= 0 && li < count_) {
                        list_[li].triggered = !list_[li].triggered;
                    }
                }
                vfx.spawnSparks(a.pos, 8, 255, 220, 120);
                audio.playSFX(SfxId::SwitchHit, 0.85f);
                audio.playSFX(SfxId::DoorSlide, 0.55f);
                setToast("Switch Activated!");
                if (!player.grounded() && prog.has(Ability::AscendantLight)) player.pogoBounce();
            }
        } else if (a.type == 8) { // JumpBubble
            bool hit = distSq < 1.35f * 1.35f ||
                       (atkActive && lengthSq(atkPos - a.pos) <= (atkRad + 0.9f) * (atkRad + 0.9f));
            if (hit) {
                a.active = false;
                a.timer = 2.0f;
                player.pogoBounce(13.8f);
                vfx.spawnBubblePop(a.pos);
                audio.playSFX(SfxId::BubblePop, 0.85f);
            }
        } else if (a.type == 9) { // BreakableWall / BreakFloor
            bool hit = false;
            if (a.subtype == 0 && atkActive && (atkDmg >= 40.0f || player.isStrikebreaking()) &&
                lengthSq(atkPos - a.pos) <= (atkRad + 1.6f) * (atkRad + 1.6f)) hit = true;
            if (a.subtype == 1 && player.isPlunging() && distSq < 2.2f * 2.2f) hit = true;
            if (hit) {
                a.active = false;
                if (a.persistIdx >= 0) flagSet(flags, zoneIndex, a.persistIdx);
                vfx.spawnShards(a.pos, 12, 200, 165, 140);
                audio.playSFX(SfxId::RockBreak, 0.9f);
                setToast("Barrier Shattered!");
            }
        } else if (a.type == 12) { // Health Piece / Small Key / Major Key
            if (distSq < 1.55f * 1.55f) {
                a.active = false;
                if (a.persistIdx >= 0) flagSet(flags, zoneIndex, a.persistIdx);
                vfx.spawnSparkle(a.pos, 12, 255, 225, 95);
                if (a.subtype == 1) {
                    ++prog.smallKeys;
                    if (std::strcmp(a.tag, kKeeperKeyTag) == 0) flagSet(flags, kKeeperKeyFlagZone, kKeeperKeyFlagIdx);
                    audio.playSFX(SfxId::KeyGet, 0.9f);
                    setToast("Obtained Small Key");
                } else if (a.subtype == 2) {
                    int kid = std::clamp((int)a.iparam[0] - 1, 0, 4);
                    prog.majorKeys[kid] = true;
                    audio.playSFX(SfxId::UpgradeGet, 0.95f);
                    char msg[48];
                    std::snprintf(msg, sizeof(msg), "Obtained Major Key (%d/5)!", prog.majorKeyCount());
                    setToast(msg, 3.5f);
                } else {
                    ++prog.healthPieces;
                    audio.playSFX(SfxId::UpgradeGet, 0.85f);
                    if (prog.healthPieces >= 3) {
                        prog.healthPieces -= 3;
                        prog.maxHealth += 2; // +1 full heart = +2 half-hearts
                        prog.health = prog.maxHealth;
                    }
                    outPopup.kind = ActorPopupEvent::HeartPiece;
                    outPopup.id = prog.healthPieces;
                }
            }
        } else if (a.type == 13 && a.subtype == 1) { // Swinging Hazard Axe
            float len = a.fparam[0];
            float delay = a.fparam[1];
            float period = (a.fparam[2] > 0.2f) ? a.fparam[2] : 2.0f;
            float maxA = (a.fparam[3] > 0.1f) ? a.fparam[3] : 0.785f;
            float ang = std::sin(((animPhase_ * 0.4f) + delay) * (6.2831853f / period)) * maxA;
            // Local pendulum swing in YZ plane rotated into world by a.rot.y
            float ly = -std::cos(ang) * len;
            float lz = -std::sin(ang) * len;
            float cy = std::cos(a.rot.y), sy = std::sin(a.rot.y);
            Vec3 tip = a.basePos + Vec3{lz * sy, ly, lz * cy};
            if (atkActive && !player.grounded() && prog.has(Ability::AscendantLight) &&
                lengthSq(atkPos - tip) <= (atkRad + 1.1f) * (atkRad + 1.1f)) {
                player.pogoBounce(10.5f);
                audio.playSFX(SfxId::HitEnemy, 0.75f);
                vfx.spawnSparks(tip, 6, 255, 235, 160);
            } else if (lengthSq(pCenter - tip) < 1.25f * 1.25f) {
                if (player.takeDamage(prog, 1, normalize(pCenter - tip))) {
                    audio.playSFX(SfxId::HitPlayer, 0.85f);
                }
            }
        } else if (a.type == 13 && a.subtype == 2) { // Falling Stalactite
            if (!a.triggered && std::abs(pCenter.x - a.pos.x) < 2.2f && std::abs(pCenter.z - a.pos.z) < 2.2f &&
                pCenter.y < a.pos.y && pCenter.y > a.pos.y - 12.0f) {
                a.triggered = true;
                a.timer = 0.45f;
                audio.playSFX(SfxId::Stalactite, 0.8f);
            }
            if (a.triggered && a.timer <= 0.0f) {
                a.pos.y -= 14.0f * dt;
                if (distSq < 1.2f * 1.2f) {
                    if (player.takeDamage(prog, 1, normalize(d))) audio.playSFX(SfxId::HitPlayer, 0.8f);
                }
                if (a.pos.y < a.basePos.y - 14.0f) {
                    a.active = false;
                    vfx.spawnShards(a.pos, 8, 170, 155, 175);
                    audio.playSFX(SfxId::RockBreak, 0.7f);
                }
            }
        } else if (a.type == 14 && (a.subtype == 0 || a.subtype == 2)) { // Goatling NPC / ExamineTextPopup
            if (distSq < 2.6f * 2.6f) {
                std::snprintf(interactPrompt_, sizeof(interactPrompt_),
                              (a.subtype == 0) ? "[A] Talk" : "[A] %s",
                              (a.subtype == 0) ? "" : a.tag);
                if (interactDown && a.iparam[0] >= 0 && a.iparam[0] < (int)dialogues_.size()) {
                    // Examine points carry their row in the notes table (1-based): they are the lore notes
                    bool isNote = (a.subtype == 2 && a.iparam[1] > 0);
                    outPopup.kind = isNote ? ActorPopupEvent::Note : ActorPopupEvent::Dialogue;
                    outPopup.id = isNote ? a.iparam[1] - 1 : a.iparam[0];
                    std::snprintf(outPopup.title, sizeof(outPopup.title), "%s",
                                  (a.subtype == 0) ? "Goatling" : a.tag);
                    std::snprintf(outPopup.body, sizeof(outPopup.body), "%s", dialogues_[a.iparam[0]].text);
                    audio.playSFX(SfxId::UiSelect, 0.7f);
                }
            }
        } else if (a.type == 14 && a.subtype == 1) { // Time Trial crystal
            bool hit = (atkActive && lengthSq(atkPos - a.pos) <= (atkRad + 1.2f) * (atkRad + 1.2f)) ||
                       (tw.active && lengthSq(tw.pos - a.pos) <= 1.3f * 1.3f);
            if (hit && a.timer <= 0.0f) {
                a.timer = 1.0f;
                trialRunning_ = true;
                activeTrialIdx_ = a.iparam[0];
                activeTrialActor_ = i;
                trialTimer_ = 0.0f;
                trialGatesPassed_ = 0;
                trialGoals_[0] = a.fparam[0];
                trialGoals_[1] = a.fparam[1];
                trialGoals_[2] = a.fparam[2];
                trialGatesTotal_ = (int)a.fparam[3];
                trialOpenOrder_ = (a.flags & 1u) != 0;
                for (int k = 0; k < count_; ++k) {
                    if (list_[k].type == 15 && list_[k].iparam[0] == activeTrialIdx_) {
                        list_[k].active = true;
                        list_[k].triggered = false;
                    }
                }
                vfx.spawnSparkle(a.pos, 12, 255, 110, 175);
                audio.playSFX(SfxId::TrialGate, 0.9f);
                setToast("Time Trial Started!");
            }
        } else if (a.type == 15 && a.subtype == 0 && trialRunning_ && a.iparam[0] == activeTrialIdx_) {
            if (!a.triggered && distSq < 2.2f * 2.2f) {
                a.triggered = true;
                a.active = false;
                ++trialGatesPassed_;
                vfx.spawnSparkle(a.pos, 10, 255, 225, 95);
                audio.playSFX(SfxId::TrialGate, 0.85f);
                if (trialGatesPassed_ >= trialGatesTotal_) {
                    trialRunning_ = false;
                    int medal = (trialTimer_ <= trialGoals_[2]) ? 3 :
                                ((trialTimer_ <= trialGoals_[1]) ? 2 :
                                ((trialTimer_ <= trialGoals_[0]) ? 1 : 0));
                    int slot = std::clamp(zoneIndex, 0, 9);
                    if (flags.timeTrialBest[slot] <= 0.0f || trialTimer_ < flags.timeTrialBest[slot]) {
                        flags.timeTrialBest[slot] = trialTimer_;
                    }
                    if (medal > flags.timeTrialMedal[slot]) flags.timeTrialMedal[slot] = (int8_t)medal;
                    // Like the original, the reward needs at least the bronze time
                    if (medal > 0 && activeTrialActor_ >= 0 && list_[activeTrialActor_].iparam[1] >= 0) {
                        int rwIdx = list_[activeTrialActor_].iparam[1];
                        if (rwIdx < count_) {
                            list_[rwIdx].triggered = true;
                            list_[rwIdx].active = true;
                            prog.grantUpgradeById(list_[rwIdx].iparam[0]);
                            outPopup.kind = ActorPopupEvent::Upgrade;
                            outPopup.id = list_[rwIdx].iparam[0];
                            std::snprintf(outPopup.title, sizeof(outPopup.title), "%s", list_[rwIdx].tag);
                        }
                    }
                    for (int k = 0; k < count_; ++k) {
                        if (list_[k].type == 15 && list_[k].iparam[0] == activeTrialIdx_) list_[k].active = false;
                    }
                    if (medal > 0) {
                        audio.playSFX(SfxId::UpgradeGet, 0.95f);
                        setToast("Time Trial Complete!");
                    } else {
                        char msg[48];
                        std::snprintf(msg, sizeof(msg), "Too slow! Bronze time: %.0f s", trialGoals_[0]);
                        audio.playSFX(SfxId::UiCancel, 0.8f);
                        setToast(msg, 3.5f);
                    }
                }
            }
        } else if (a.type == 16 && a.subtype == 1) { // Encounter Trigger (Strong Eyes!)
            if (!a.triggered &&
                std::abs(d.x) <= a.extent.x && std::abs(d.y) <= a.extent.y && std::abs(d.z) <= a.extent.z) {
                a.triggered = true;
                outStartKeeperBoss = true;
                setEncounterLocked(a.iparam[0], true);
            }
        } else if (a.type == 18) { // BounceHitter pogo lantern
            if (atkActive && lengthSq(atkPos - a.pos) <= (atkRad + 1.0f) * (atkRad + 1.0f) && a.timer <= 0.0f) {
                a.timer = 0.28f;
                player.pogoBounce(11.6f);
                vfx.spawnHitBurst(a.pos, 255, 200, 95);
                audio.playSFX(SfxId::HitEnemy, 0.8f);
            }
        } else if (a.type == 19 && !a.triggered) { // CutAndDropPlatform
            if ((atkActive && lengthSq(atkPos - (a.pos + Vec3{0, 1.5f, 0})) <= (atkRad + 1.5f) * (atkRad + 1.5f)) ||
                (tw.active && lengthSq(tw.pos - (a.pos + Vec3{0, 1.5f, 0})) <= 1.6f * 1.6f)) {
                a.triggered = true;
                if (a.persistIdx >= 0) flagSet(flags, zoneIndex, a.persistIdx);
                vfx.spawnSparks(a.pos + Vec3{0, 1.5f, 0}, 8, 255, 210, 120);
                audio.playSFX(SfxId::RockBreak, 0.8f);
                setToast("Platform Released!");
            }
        } else if (a.type == 20) { // HpHitable breakable crystal/pot
            if ((atkActive && lengthSq(atkPos - a.pos) <= (atkRad + 0.9f) * (atkRad + 0.9f)) ||
                (tw.active && lengthSq(tw.pos - a.pos) <= 1.1f * 1.1f)) {
                a.active = false;
                prog.power = std::min(prog.maxPower, prog.power + 4.0f + prog.empathyCount * 1.5f);
                vfx.spawnShards(a.pos, 8, 255, 130, 175);
                audio.playSFX(SfxId::GlassBreak, 0.7f);
            }
        } else if (a.type == 21 && !flags.mirrorSeen) { // Intro Mirror vision
            if (distSq < 4.5f * 4.5f) {
                flags.mirrorSeen = true;
                vfx.spawnSparkle(a.pos, 16, 235, 215, 255);
                audio.playSFX(SfxId::MirrorFirst, 0.9f);
                setToast("The dream beckons...", 3.5f);
            }
        } else if (a.type == 22) { // Tower 5-Major-Key Great Door
            if (prog.majorKeyCount() >= 5 && a.active) {
                a.active = false;
                audio.playSFX(SfxId::DoorSlide, 0.9f);
                vfx.spawnSparkle(a.pos, 20, 255, 220, 110);
                setToast("The Great Door Opens!");
            } else if (distSq < 4.2f * 4.2f) {
                std::snprintf(interactPrompt_, sizeof(interactPrompt_), "Great Door (%d/5 Major Keys)", prog.majorKeyCount());
            }
        }
    }

    rebuildDynamicColliders();
}

void WorldActors::prepareVisible(const Frustum& fL, const Frustum& fR, bool stereo, const Vec3& camPos, float farZ) {
    visOpaqueCount_ = 0;
    visTransCount_ = 0;
    visGoatlingCount_ = 0;
    for (int i = 0; i < count_; ++i) {
        const RuntimeActor& a = list_[i];
        if (!a.active) continue;
        if (a.type == 14 && a.subtype == 0) {
            float rad = 2.0f;
            float maxD = farZ + rad;
            if (lengthSq(a.pos - camPos) > maxD * maxD) continue;
            float sc[3] = {a.pos.x, a.pos.y + 0.9f, a.pos.z};
            if (!fL.testSphere(sc, rad) && !(stereo && fR.testSphere(sc, rad))) continue;
            if (visGoatlingCount_ < 32) visGoatlings_[visGoatlingCount_++] = i;
            continue;
        }
        if (a.type == 1 || a.propMeshId < 0) continue;
        if (a.type == 3 && a.iparam[0] >= 30 && !a.triggered) continue;
        float rad = std::max({a.extent.x, a.extent.y, a.extent.z, 1.5f});
        if (a.type == 13 && a.subtype == 1) rad = std::max(rad, a.fparam[0] + 1.5f);
        float maxD = farZ + rad;
        if (lengthSq(a.pos - camPos) > maxD * maxD) continue;
        float sc[3] = {a.pos.x, a.pos.y, a.pos.z};
        if (!fL.testSphere(sc, rad) && !(stereo && fR.testSphere(sc, rad))) continue;
        bool isTrans = (a.type == 8 || a.type == 15 || a.type == 16);
        if (isTrans) visTrans_[visTransCount_++] = i;
        else visOpaque_[visOpaqueCount_++] = i;
    }
}

void WorldActors::drawProps(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                            const PropMeshCache& props, TexCache& texCache, float timeSec, bool translucentPass) const {
    const int* vis = translucentPass ? visTrans_ : visOpaque_;
    int visCount = translucentPass ? visTransCount_ : visOpaqueCount_;
    for (int vi = 0; vi < visCount; ++vi) {
        int i = vis[vi];
        const RuntimeActor& a = list_[i];
        if (!a.active) continue;
        if (a.propMeshId < 0) continue;

        if (a.type == 13 && a.subtype == 1) { // Swinging Hazard Axe pendulum
            float len = a.fparam[0];
            float delay = a.fparam[1];
            float period = (a.fparam[2] > 0.2f) ? a.fparam[2] : 2.0f;
            float maxA = (a.fparam[3] > 0.1f) ? a.fparam[3] : 0.785f;
            float ang = std::sin(((animPhase_ * 0.4f) + delay) * (6.2831853f / period)) * maxA;

            C3D_Mtx topM;
            Mtx_Identity(&topM);
            Mtx_Translate(&topM, a.basePos.x, a.basePos.y, a.basePos.z, true);
            Mtx_RotateY(&topM, a.rot.y, true);
            props.draw((int)PropId::AxeTop, view, topM, uWorldMV, uWorldUvOffset, uWorldColorTint, texCache);

            // Connecting chain/shaft: chain_plane.p3sm spans Y=[0,4], so translate down -len and scale Y by len/4
            C3D_Mtx chainM;
            Mtx_Identity(&chainM);
            Mtx_Translate(&chainM, a.basePos.x, a.basePos.y, a.basePos.z, true);
            Mtx_RotateY(&chainM, a.rot.y, true);
            Mtx_RotateX(&chainM, ang, true);
            Mtx_Translate(&chainM, 0.0f, -len, 0.0f, true);
            Mtx_Scale(&chainM, 1.0f, len * 0.25f, 1.0f);
            props.draw((int)PropId::ChainPlane, view, chainM, uWorldMV, uWorldUvOffset, uWorldColorTint, texCache);

            // Blade head hangs at local (0, -len, 0) in the swung YZ pendulum frame at 1:1 scale
            C3D_Mtx armM;
            Mtx_Identity(&armM);
            Mtx_Translate(&armM, a.basePos.x, a.basePos.y, a.basePos.z, true);
            Mtx_RotateY(&armM, a.rot.y, true);
            Mtx_RotateX(&armM, ang, true);
            Mtx_Translate(&armM, 0.0f, -len, 0.0f, true);
            props.draw((int)PropId::AxeSwing, view, armM, uWorldMV, uWorldUvOffset, uWorldColorTint, texCache);
            continue;
        }

        C3D_Mtx model;
        Mtx_Identity(&model);
        float bob = (a.type == 3 || a.type == 8 || a.type == 12 || a.type == 18) ? (0.16f * std::sin(animPhase_ + i)) : 0.0f;
        Mtx_Translate(&model, a.pos.x, a.pos.y + bob, a.pos.z, true);

        float tr = 1.0f, tg = 1.0f, tb = 1.0f, ta = 1.0f;
        float uo = 0.0f, vo = 0.0f;
        int drawPropId = a.propMeshId;

        if (a.type == 2 && a.subtype == 0) {
            Mtx_Translate(&model, 0.0f, 0.18f, 0.0f, true);
            Mtx_RotateY(&model, animPhase_ * 0.7f + i, true);
            tr = 0.42f; tg = 0.90f; tb = 0.78f;
        } else if (a.type == 3) {
            Mtx_RotateY(&model, animPhase_ + i, true);
            if (a.iparam[0] == 0) {
                drawPropId = (int)PropId::MainWeapon;
                Mtx_RotateX(&model, 0.45f, true);
                Mtx_Scale(&model, 1.35f, 1.35f, 1.35f);
                tr = 0.92f; tg = 0.95f; tb = 1.0f;
            } else {
                tr = 1.0f; tg = 0.96f; tb = 0.78f;
            }
        } else if (a.type == 12) {
            Mtx_RotateY(&model, animPhase_ * 1.1f + i, true);
            if (a.subtype == 2) { Mtx_Scale(&model, 1.25f, 1.25f, 1.25f); tr = 1.0f; tg = 0.85f; tb = 0.3f; }
            else if (a.subtype == 0) { tr = 1.0f; tg = 0.45f; tb = 0.65f; }
        } else if (a.type == 5 && a.subtype == 0) {
            Mtx_RotateY(&model, a.rot.y, true);
            Mtx_RotateX(&model, a.triggered ? 0.55f : -0.35f, true);
        } else if ((a.type == 5 && a.subtype == 1) || a.type == 4 || a.type == 9 || a.type == 19 || a.type == 22 ||
                   (a.type == 15 && a.subtype == 1)) {
            const PropMesh* pm = props.get(a.propMeshId);
            Vec3 sz = pm ? (pm->localMax - pm->localMin) : Vec3{2.0f, 2.0f, 2.0f};
            Vec3 ctr = pm ? ((pm->localMin + pm->localMax) * 0.5f) : Vec3{0.0f, 0.0f, 0.0f};
            Mtx_RotateY(&model, a.rot.y, true);
            Mtx_Scale(&model,
                      (sz.x > 1e-4f) ? (2.0f * a.extent.x / sz.x) : 1.0f,
                      (sz.y > 1e-4f) ? (2.0f * a.extent.y / sz.y) : 1.0f,
                      (sz.z > 1e-4f) ? (2.0f * a.extent.z / sz.z) : 1.0f);
            Mtx_Translate(&model, -ctr.x, -ctr.y, -ctr.z, true);
        } else if (a.type == 7) {
            Mtx_Scale(&model, a.scale.x, a.scale.y, a.scale.z);
        } else if (a.type == 14 && a.subtype == 1) {
            Mtx_RotateY(&model, animPhase_ * 0.8f, true);
            tr = 1.0f; tg = 0.35f; tb = 0.65f;
        } else if (a.type == 16 && a.subtype == 0) {
            Mtx_RotateY(&model, a.rot.y, true);
            Mtx_Scale(&model, a.extent.x * 2.0f, a.extent.y * 2.0f, 1.0f);
            uo = timeSec * 0.22f; vo = timeSec * 0.14f;
            tr = 0.55f; tg = 0.80f; tb = 1.0f; ta = 0.55f;
        } else if (a.type == 15 && a.subtype == 0) {
            Mtx_RotateY(&model, a.rot.y, true);
            tr = 1.0f; tg = 0.88f; tb = 0.35f; ta = 0.88f;
        } else {
            Mtx_RotateY(&model, a.rot.y, true);
        }

        props.draw(drawPropId, view, model, uWorldMV, uWorldUvOffset, uWorldColorTint,
                   texCache, tr, tg, tb, ta, uo, vo);
    }
}

void WorldActors::drawGoatlings(const C3D_Mtx& proj, const C3D_Mtx& view,
                                int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                                TexCache& texCache,
                                float ambR, float ambG, float ambB,
                                float diffR, float diffG, float diffB) const {
    if (!hasGoatlings_) return;
    for (int vi = 0; vi < visGoatlingCount_; ++vi) {
        const RuntimeActor& a = list_[visGoatlings_[vi]];
        if (!a.active) continue;
        C3D_Mtx model;
        Mtx_Identity(&model);
        Mtx_Translate(&model, a.pos.x, a.pos.y, a.pos.z, true);
        Mtx_RotateY(&model, a.rot.y, true);
        goatlingMesh_.draw(proj, view, model, uProj, uView, uLight, uAmb, uDiff, uBones,
                           texCache, ambR, ambG, ambB, diffR, diffG, diffB);
    }
}
