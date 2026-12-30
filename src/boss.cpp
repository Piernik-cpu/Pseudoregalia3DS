#include "boss.h"
#include "collision.h"
#include <cmath>
#include <algorithm>

// ======================== BOSS 1: STRONG EYES (BP_Enemy_Keeper) ========================

bool KeeperBoss::init() { return true; }

void KeeperBoss::shutdown() {
    mesh_.shutdown();
    idle_.clear(); walk_.clear(); atk1_.clear(); atk2_.clear(); atkRev_.clear(); charge_.clear(); wake_.clear();
    loaded_ = false;
}

bool KeeperBoss::ensureLoaded(TexCache& texCache) {
    if (loaded_) return false;
    if (mesh_.load("romfs:/skel/enemy_keeper.p3sk")) {
        if (!idle_.load("romfs:/anim/keeper_idle.p3an")) idle_.load("romfs:/anim/statue_idle.p3an");
        walk_.load("romfs:/anim/keeper_walk.p3an");
        atk1_.load("romfs:/anim/statue_atk1.p3an");
        if (!atk2_.load("romfs:/anim/keeper_jumpattack.p3an")) atk2_.load("romfs:/anim/statue_atk2.p3an");
        atkRev_.load("romfs:/anim/keeper_atk_rev.p3an");
        charge_.load("romfs:/anim/keeper_charge.p3an");
        wake_.load("romfs:/anim/keeper_intro.p3an");
        mesh_.preloadTextures(texCache);
        loaded_ = true;
        return true;
    }
    return false;
}

void KeeperBoss::loadFromZone(const Zone& zone, bool alreadyDefeated, TexCache& texCache) {
    spawned_ = false;
    active_ = false;
    defeated_ = alreadyDefeated;
    for (int i = 0; i < kMaxRocks; ++i) rocks_[i].active = false;

    bool hasKeeper = false;
    const P3ZActor* za = zone.actors();
    for (uint32_t i = 0; i < zone.numActors(); ++i) {
        if (za[i].type == 11 && za[i].subtype == 10) {
            hasKeeper = true;
            spawned_ = !alreadyDefeated;
            home_ = {za[i].pos[0], za[i].pos[1], za[i].pos[2]};
            pos_ = home_;
            yaw_ = za[i].rot[1];
            encId_ = (za[i].iparam[0] > 0) ? za[i].iparam[0] : 1;
            hp_ = maxHp_ = 240.0f;
            phase_ = 1;
            hitFlash_ = 0.0f;
            stateTimer_ = 1.6f;
            curState_ = 0;
            moveIdx_ = 0;
            break;
        }
    }
    if (hasKeeper && !alreadyDefeated) {
        ensureLoaded(texCache);
    } else if (loaded_) {
        shutdown();
    }
}

bool KeeperBoss::activate(TexCache& texCache, AudioSystem& audio) {
    if (!spawned_ || active_ || defeated_) return false;
    bool didLazyIo = ensureLoaded(texCache);
    active_ = true;
    curState_ = 7;
    stateTimer_ = 1.6f;
    animTime_ = 0.0f;
    audio.playSFX(SfxId::KeeperHowl, 0.9f);
    return didLazyIo;
}

void KeeperBoss::spawnRock(const Vec3& p, const Vec3& v) {
    for (int i = 0; i < kMaxRocks; ++i) {
        if (!rocks_[i].active) {
            rocks_[i].active = true;
            rocks_[i].pos = p;
            rocks_[i].vel = v;
            rocks_[i].life = 3.0f;
            return;
        }
    }
}

void KeeperBoss::update(const Zone& zone, Player& player, GameProgression& prog, float dt,
                        VfxSystem& vfx, AudioSystem& audio,
                        bool& outHitBoss, bool& outPlayerHurt, bool& outDefeatedNow) {
    outHitBoss = false;
    outPlayerHurt = false;
    outDefeatedNow = false;
    if (!active_) return;

    animTime_ += dt;
    if (hitFlash_ > 0.0f) hitFlash_ = std::max(0.0f, hitFlash_ - dt);
    stateTimer_ -= dt;

    const Vec3& pp = player.feetPos();
    Vec3 pCenter{pp.x, pp.y + 0.85f, pp.z};
    Vec3 toP = pCenter - pos_;
    Vec3 horizDir = normalize({toP.x, 0.0f, toP.z});
    float dist = length({toP.x, 0.0f, toP.z});

    if (phase_ == 1 && hp_ <= maxHp_ * 0.5f) {
        phase_ = 2;
        curState_ = 7;
        stateTimer_ = 1.5f;
        animTime_ = 0.0f;
        vfx.spawnShards(pos_ + Vec3{0, 0.5f, 0}, 14, 210, 195, 225);
        audio.playSFX(SfxId::KeeperEmbed, 0.95f);
    }

    if (curState_ == 0) { // Approach
        yaw_ = std::atan2(horizDir.x, horizDir.z);
        pos_ += horizDir * ((phase_ == 2 ? 4.4f : 3.2f) * dt);
        if (stateTimer_ <= 0.0f || dist < 4.0f) {
            // Cycle through all 6 authentic Strong Eyes attacks
            static const int kSeq[6] = {2, 4, 1, 3, 5, 6};
            curState_ = kSeq[moveIdx_++ % 6];
            animTime_ = 0.0f;
            if (curState_ == 1) { // Howl knockback
                stateTimer_ = 1.1f;
                audio.playSFX(SfxId::KeeperHowl, 0.95f);
                vfx.spawnKickRing(pos_ + Vec3{0, 1.5f, 0});
                if (dist < 10.0f) player.knockbackOnly(horizDir, 10.5f);
            } else if (curState_ == 2) { // Sword Swipe
                stateTimer_ = 0.95f;
                audio.playSFX(SfxId::StatueSwing, 0.85f);
            } else if (curState_ == 3) { // Jump Attack
                stateTimer_ = 1.1f;
                pos_ += horizDir * 3.8f;
                audio.playSFX(SfxId::KeeperSlam, 0.9f);
                vfx.spawnDust(pos_, 10);
            } else if (curState_ == 4) { // Sword Slam
                stateTimer_ = 0.9f;
                audio.playSFX(SfxId::KeeperSlam, 0.9f);
            } else if (curState_ == 5) { // Rock Barrage (1/2 heart!)
                stateTimer_ = 1.2f;
                for (int k = -1; k <= 1; ++k) {
                    float a = k * 0.22f;
                    float ca = std::cos(a), sa = std::sin(a);
                    Vec3 d{horizDir.x * ca - horizDir.z * sa, 0.05f, horizDir.x * sa + horizDir.z * ca};
                    spawnRock(pos_ + Vec3{0, 1.2f, 0}, d * 10.5f);
                }
                audio.playSFX(SfxId::RockBreak, 0.8f);
            } else if (curState_ == 6) { // Backstep swing
                stateTimer_ = 0.85f;
                pos_ -= horizDir * 3.2f;
                audio.playSFX(SfxId::StatueSwing, 0.8f);
            }
        }
    } else {
        if (curState_ == 2 || curState_ == 3 || curState_ == 4 || curState_ == 6) {
            if (dist < 3.1f && stateTimer_ > 0.25f && stateTimer_ < 0.65f) {
                if (player.takeDamage(prog, 2, horizDir)) {
                    outPlayerHurt = true;
                    audio.playSFX(SfxId::HitPlayer, 0.85f);
                }
            }
        }
        if (stateTimer_ <= 0.0f) {
            curState_ = 0;
            stateTimer_ = (phase_ == 2) ? 1.2f : 1.9f;
            animTime_ = 0.0f;
        }
    }

    // Player attacks vs Strong Eyes
    Vec3 bCenter = pos_ + Vec3{0, 1.4f, 0};
    Vec3 atkPos; float atkRad = 0.0f, atkDmg = 0.0f;
    bool atkActive = player.activeAttackHitbox(prog, atkPos, atkRad, atkDmg);
    const ThrownWeapon& tw = player.thrownWeapon();

    bool hitMe = false; float dmgTaken = 0.0f;
    if (atkActive && hitFlash_ <= 0.0f && lengthSq(atkPos - bCenter) <= (atkRad + 1.5f) * (atkRad + 1.5f)) {
        hitMe = true; dmgTaken = atkDmg;
    } else if (tw.active && hitFlash_ <= 0.0f && lengthSq(tw.pos - bCenter) <= 1.6f * 1.6f) {
        hitMe = true; dmgTaken = 45.0f;
    }
    if (hitMe) {
        hp_ -= dmgTaken;
        hitFlash_ = 0.22f;
        prog.power = std::min(prog.maxPower, prog.power + 7.0f + prog.empathyCount * 2.5f);
        outHitBoss = true;
        player.addHitstop(0.07f);
        vfx.spawnHitBurst(bCenter, 255, 220, 145);
        audio.playSFX(SfxId::HitEnemy, 0.9f);
        if (!player.grounded() && prog.has(Ability::AscendantLight)) player.pogoBounce(10.5f);
        if (hp_ <= 0.0f) {
            hp_ = 0.0f;
            active_ = false;
            defeated_ = true;
            outDefeatedNow = true;
            vfx.spawnDeathBurst(bCenter);
            audio.playSFX(SfxId::KeeperFall, 1.0f);
            return;
        }
    }

    for (int i = 0; i < kMaxRocks; ++i) {
        Rock& r = rocks_[i];
        if (!r.active) continue;
        r.life -= dt;
        if (r.life <= 0.0f) { r.active = false; continue; }
        r.pos += r.vel * dt;
        Vec3 hp, hn; float hd = 0.0f;
        if (raycastBVH(zone, r.pos, normalize(r.vel), length(r.vel) * dt + 0.15f, hp, hn, hd)) {
            r.active = false;
            vfx.spawnShards(r.pos, 4, 185, 175, 195);
            continue;
        }
        if (lengthSq(r.pos - pCenter) < 0.85f * 0.85f) {
            r.active = false;
            if (player.takeDamage(prog, 1, normalize(r.vel))) {
                outPlayerHurt = true;
                audio.playSFX(SfxId::HitPlayer, 0.85f);
            }
        }
    }
}

void KeeperBoss::drawSkinned(const C3D_Mtx& proj, const C3D_Mtx& view,
                             int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                             TexCache& texCache,
                             float ambR, float ambG, float ambB,
                             float diffR, float diffG, float diffB) const {
    if (!active_ || !loaded_) return;
    const AnimClip* clip = &idle_;
    if (curState_ == 0) clip = &walk_;
    else if (curState_ == 2) clip = &atk1_;
    else if (curState_ == 3 || curState_ == 4) clip = &atk2_;
    else if (curState_ == 6) clip = &atkRev_;
    else if (curState_ == 1 || curState_ == 5) clip = &charge_;
    else if (curState_ == 7) clip = &wake_;

    const_cast<SkelMesh&>(mesh_).evalPose(clip, animTime_, curState_ == 0, 1.0f / 60.0f);

    C3D_Mtx model;
    Mtx_Identity(&model);
    Mtx_Translate(&model, pos_.x, pos_.y, pos_.z, true);
    Mtx_RotateY(&model, yaw_, true);
    float fr = (hitFlash_ > 0.0f) ? 1.0f : ambR;
    C3D_CullFace(GPU_CULL_NONE);
    mesh_.draw(proj, view, model, uProj, uView, uLight, uAmb, uDiff, uBones,
               texCache, fr, ambG, ambB, diffR, diffG, diffB);
    C3D_CullFace(GPU_CULL_BACK_CCW);
}

void KeeperBoss::drawProps(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                           const PropMeshCache& props, TexCache& texCache) const {
    if (!active_ || !loaded_) return;
    C3D_Mtx model;
    Mtx_Identity(&model);
    Mtx_Translate(&model, pos_.x, pos_.y, pos_.z, true);
    Mtx_RotateY(&model, yaw_, true);
    C3D_Mtx swordM;
    mesh_.getBoneWorldMatrix(mesh_.socketBoneIdx(), model, swordM);
    props.draw((int)PropId::KeeperSword, view, swordM, uWorldMV, uWorldUvOffset, uWorldColorTint, texCache);

    for (int i = 0; i < kMaxRocks; ++i) {
        if (!rocks_[i].active) continue;
        C3D_Mtx rm;
        Mtx_Identity(&rm);
        Mtx_Translate(&rm, rocks_[i].pos.x, rocks_[i].pos.y, rocks_[i].pos.z, true);
        Mtx_Scale(&rm, 0.45f, 0.45f, 0.45f);
        props.draw((int)PropId::BreakableBlock, view, rm, uWorldMV, uWorldUvOffset, uWorldColorTint, texCache);
    }
}

// ======================== BOSS 2: THE PRINCESS (BP_PrincessBoss) ========================

bool PrincessBoss::init() { return true; }

void PrincessBoss::shutdown() {
    mesh_.shutdown();
    idle_.clear(); clap_.clear(); fire1_.clear(); fireSpin_.clear(); charge_.clear();
    hurt_.clear(); melee1_.clear(); melee2_.clear(); spin_.clear();
    meshLoaded_ = false;
}

void PrincessBoss::loadFromZone(const Zone& zone, bool alreadyDefeated, TexCache& texCache) {
    active_ = false;
    defeated_ = alreadyDefeated;
    warpCount_ = 0;
    for (int i = 0; i < kMaxBossOrbs; ++i) orbs_[i].active = false;

    bool found = false;
    const P3ZActor* za = zone.actors();
    for (uint32_t i = 0; i < zone.numActors(); ++i) {
        if (za[i].type == 11 && za[i].subtype == 8) {
            found = true;
            if (!alreadyDefeated) {
                active_ = true;
                pos_ = {za[i].pos[0], za[i].pos[1], za[i].pos[2]};
                yaw_ = za[i].rot[1];
                hp_ = maxHp_ = 300.0f;
                phase_ = 1;
                phase2Staggered_ = false;
                hitFlash_ = 0.0f;
                warpTimer_ = 4.2f;
                attackTimer_ = 1.8f;
                animState_ = 0;
                animTime_ = 0.0f;
                actionLockTimer_ = 0.0f;
            }
        } else if (za[i].type == 11 && za[i].subtype == 9 && warpCount_ < kMaxWarpPoints) {
            warpPoints_[warpCount_++] = {za[i].pos[0], za[i].pos[1], za[i].pos[2]};
        }
    }

    if (found && !alreadyDefeated && !meshLoaded_) {
        if (mesh_.load("romfs:/skel/princess.p3sk")) {
            idle_.load("romfs:/anim/princess_idle.p3an");
            clap_.load("romfs:/anim/princess_clap.p3an");
            fire1_.load("romfs:/anim/princess_fire1.p3an");
            fireSpin_.load("romfs:/anim/princess_firespin.p3an");
            charge_.load("romfs:/anim/princess_charge.p3an");
            hurt_.load("romfs:/anim/princess_hurt.p3an");
            melee1_.load("romfs:/anim/princess_melee1.p3an");
            melee2_.load("romfs:/anim/princess_melee2.p3an");
            spin_.load("romfs:/anim/princess_spin.p3an");
            mesh_.preloadTextures(texCache);
            meshLoaded_ = true;
        }
    } else if (!found && meshLoaded_) {
        shutdown();
    }
}

void PrincessBoss::spawnOrb(const Vec3& pos, const Vec3& vel, bool homing) {
    for (int i = 0; i < kMaxBossOrbs; ++i) {
        if (!orbs_[i].active) {
            orbs_[i].active = true;
            orbs_[i].homing = homing;
            orbs_[i].reflected = false;
            orbs_[i].pos = pos;
            orbs_[i].vel = vel;
            orbs_[i].life = 4.2f;
            return;
        }
    }
}

void PrincessBoss::update(const Zone& zone, Player& player, GameProgression& prog, float dt,
                          VfxSystem& vfx, AudioSystem& audio,
                          bool& outHitBoss, bool& outPlayerHurt, bool& outDefeatedNow) {
    outHitBoss = false;
    outPlayerHurt = false;
    outDefeatedNow = false;
    if (!active_) return;

    animTime_ += dt;
    if (hitFlash_ > 0.0f) hitFlash_ = std::max(0.0f, hitFlash_ - dt);
    if (actionLockTimer_ > 0.0f) {
        actionLockTimer_ -= dt;
        if (actionLockTimer_ <= 0.0f) { animState_ = 0; animTime_ = 0.0f; }
    }

    const Vec3& pp = player.feetPos();
    Vec3 pCenter{pp.x, pp.y + 0.85f, pp.z};
    Vec3 toP = pCenter - pos_;
    float dist = length(toP);
    yaw_ = std::atan2(toP.x, toP.z);

    // Authentic 2-Phase transition at <= 45% HP with shatter cue
    if (!phase2Staggered_ && hp_ <= maxHp_ * 0.45f) {
        phase_ = 2;
        phase2Staggered_ = true;
        animState_ = 8; // Hurt stagger
        animTime_ = 0.0f;
        actionLockTimer_ = 1.2f;
        vfx.spawnShards(pos_ + Vec3{0, 1.4f, 0}, 16, 235, 225, 255);
        audio.playSFX(SfxId::GlassBreak, 0.95f);
        audio.playSFX(SfxId::PrincessHurt, 0.9f);
    }

    float warpInterval = (phase_ == 1) ? 4.4f : 2.8f;
    float atkInterval  = (phase_ == 1) ? 2.1f : 1.5f;

    warpTimer_ -= dt;
    if (warpTimer_ <= 0.0f && warpCount_ > 0 && actionLockTimer_ <= 0.0f) {
        warpTimer_ = warpInterval;
        vfx.spawnWarpVortex(pos_);
        curWarp_ = (curWarp_ + 3) % warpCount_;
        pos_ = warpPoints_[curWarp_];
        vfx.spawnWarpVortex(pos_);
        audio.playSFX(SfxId::VortexOpen, 0.85f);
    }

    attackTimer_ -= dt;
    if (attackTimer_ <= 0.0f && actionLockTimer_ <= 0.0f) {
        attackTimer_ = atkInterval;
        Vec3 origin = pos_ + Vec3{0, 1.35f, 0};
        Vec3 dir = normalize(pCenter - origin);

        if (dist < 4.5f) {
            // Close-range melee combo / spin / clap
            static int mCnt = 0;
            int pick = mCnt++ % 3;
            animState_ = (pick == 0) ? 3 : (pick == 1 ? 5 : 6);
            animTime_ = 0.0f;
            actionLockTimer_ = 0.95f;
            audio.playSFX(pick == 2 ? SfxId::PrincessClap : SfxId::PrincessSpin, 0.85f);
            if (dist < 3.6f && player.takeDamage(prog, 1, dir)) {
                outPlayerHurt = true;
                audio.playSFX(SfxId::HitPlayer, 0.85f);
            }
        } else if (phase_ == 1) {
            // Phase 1: fast homing deflectable Silver Shot
            animState_ = 1; animTime_ = 0.0f; actionLockTimer_ = 0.7f;
            spawnOrb(origin, dir * 9.5f, true);
            audio.playSFX(SfxId::PrincessShot, 0.85f);
        } else {
            // Phase 2: rapid multi-shot homing Silver Shots
            animState_ = 2; animTime_ = 0.0f; actionLockTimer_ = 0.9f;
            for (int k = -1; k <= 1; ++k) {
                float a = k * 0.28f;
                float ca = std::cos(a), sa = std::sin(a);
                Vec3 d{dir.x * ca - dir.z * sa, dir.y, dir.x * sa + dir.z * ca};
                spawnOrb(origin, d * 10.5f, true);
            }
            audio.playSFX(SfxId::PrincessRapid, 0.9f);
        }
    }

    // Player attacks vs Princess
    Vec3 bCenter = pos_ + Vec3{0, 1.25f, 0};
    Vec3 atkPos; float atkRad = 0.0f, atkDmg = 0.0f;
    bool atkActive = player.activeAttackHitbox(prog, atkPos, atkRad, atkDmg);
    const ThrownWeapon& tw = player.thrownWeapon();

    bool hitMe = false; float dmgTaken = 0.0f;
    if (atkActive && hitFlash_ <= 0.0f && lengthSq(atkPos - bCenter) <= (atkRad + 1.25f) * (atkRad + 1.25f)) {
        hitMe = true; dmgTaken = atkDmg;
    } else if (tw.active && hitFlash_ <= 0.0f && lengthSq(tw.pos - bCenter) <= 1.45f * 1.45f) {
        hitMe = true; dmgTaken = 45.0f;
    }
    if (hitMe) {
        hp_ -= dmgTaken;
        hitFlash_ = 0.22f;
        prog.power = std::min(prog.maxPower, prog.power + 8.0f + prog.empathyCount * 2.5f);
        outHitBoss = true;
        player.addHitstop(0.06f);
        vfx.spawnHitBurst(bCenter, 240, 220, 255);
        audio.playSFX(SfxId::PrincessHurt, 0.85f);
        if (!player.grounded() && prog.has(Ability::AscendantLight)) player.pogoBounce(10.5f);
        if (hp_ <= 0.0f) {
            hp_ = 0.0f;
            active_ = false;
            defeated_ = true;
            outDefeatedNow = true;
            vfx.spawnDeathBurst(bCenter);
            return;
        }
    }

    // Homing & Deflectable Silver Shots
    for (int i = 0; i < kMaxBossOrbs; ++i) {
        Orb& o = orbs_[i];
        if (!o.active) continue;
        o.life -= dt;
        if (o.life <= 0.0f) { o.active = false; continue; }

        if (o.homing && !o.reflected) {
            Vec3 steer = normalize(pCenter - o.pos);
            float spd = length(o.vel);
            o.vel = normalize(o.vel + steer * (3.2f * dt)) * spd;
        }
        o.pos += o.vel * dt;
        vfx.spawnTrail(o.pos, o.reflected ? 255 : 210, o.reflected ? 225 : 235, 255);

        // Deflect back at The Princess!
        if (!o.reflected && atkActive && lengthSq(o.pos - atkPos) < (atkRad + 0.85f) * (atkRad + 0.85f)) {
            o.reflected = true;
            o.homing = false;
            o.life = 3.0f;
            o.vel = normalize(bCenter - o.pos) * 19.0f;
            player.addHitstop(0.06f);
            vfx.spawnSparks(o.pos, 10, 255, 240, 175);
            audio.playSFX(SfxId::Reflect, 0.95f);
            continue;
        }

        if (o.reflected && lengthSq(o.pos - bCenter) < 1.35f * 1.35f) {
            o.active = false;
            hp_ -= 45.0f;
            hitFlash_ = 0.25f;
            animState_ = 8; animTime_ = 0.0f; actionLockTimer_ = 0.55f;
            vfx.spawnHitBurst(bCenter, 225, 245, 255);
            audio.playSFX(SfxId::PrincessHurt, 0.95f);
            outHitBoss = true;
            if (hp_ <= 0.0f) {
                hp_ = 0.0f;
                active_ = false;
                defeated_ = true;
                outDefeatedNow = true;
                return;
            }
            continue;
        }

        Vec3 hp, hn; float hd = 0.0f;
        if (raycastBVH(zone, o.pos, normalize(o.vel), length(o.vel) * dt + 0.15f, hp, hn, hd)) {
            o.active = false;
            continue;
        }
        if (!o.reflected && lengthSq(o.pos - pCenter) < 0.8f * 0.8f) {
            o.active = false;
            if (player.takeDamage(prog, 1, normalize(o.vel))) {
                outPlayerHurt = true;
                audio.playSFX(SfxId::HitPlayer, 0.85f);
            }
        }
    }
}

void PrincessBoss::drawSkinned(const C3D_Mtx& proj, const C3D_Mtx& view,
                               int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                               TexCache& texCache,
                               float ambR, float ambG, float ambB,
                               float diffR, float diffG, float diffB) const {
    if (!active_ || !meshLoaded_) return;
    const AnimClip* clip = &idle_;
    switch (animState_) {
        case 1: clip = &fire1_; break;
        case 2: clip = &fireSpin_; break;
        case 3: clip = &melee1_; break;
        case 4: clip = &melee2_; break;
        case 5: clip = &spin_; break;
        case 6: clip = &clap_; break;
        case 7: clip = &charge_; break;
        case 8: clip = &hurt_; break;
        default: clip = &idle_; break;
    }
    const_cast<SkelMesh&>(mesh_).evalPose(clip, animTime_, animState_ == 0, 1.0f / 60.0f);

    C3D_Mtx model;
    Mtx_Identity(&model);
    Mtx_Translate(&model, pos_.x, pos_.y, pos_.z, true);
    Mtx_RotateY(&model, yaw_, true);
    float fr = (hitFlash_ > 0.0f) ? 1.0f : ambR;
    C3D_CullFace(GPU_CULL_NONE);
    mesh_.draw(proj, view, model, uProj, uView, uLight, uAmb, uDiff, uBones,
               texCache, fr, ambG, ambB, diffR, diffG, diffB);
    C3D_CullFace(GPU_CULL_BACK_CCW);
}

void PrincessBoss::drawOrbs(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                            const PropMeshCache& props, TexCache& texCache) const {
    if (!active_) return;
    for (int i = 0; i < kMaxBossOrbs; ++i) {
        const Orb& o = orbs_[i];
        if (!o.active) continue;
        C3D_Mtx model;
        Mtx_Identity(&model);
        Mtx_Translate(&model, o.pos.x, o.pos.y, o.pos.z, true);
        float sc = o.reflected ? 1.3f : 1.0f;
        Mtx_Scale(&model, sc, sc, sc);
        props.draw((int)PropId::SilverOrb, view, model, uWorldMV, uWorldUvOffset, uWorldColorTint,
                   texCache, o.reflected ? 1.0f : 0.85f, o.reflected ? 0.92f : 0.95f, 1.0f, 1.0f);
    }
}
