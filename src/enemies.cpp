#include "enemies.h"
#include "collision.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace {
struct ArchAssets {
    const char* skel;
    const char* idle;
    const char* walk;
    const char* atk;
};

constexpr ArchAssets kArch[EnemySystem::kNumArchetypes] = {
    {"romfs:/skel/enemy_egg.p3sk",     "romfs:/anim/egg_idle.p3an",     "romfs:/anim/egg_walk.p3an",     "romfs:/anim/egg_walk.p3an"},
    {"romfs:/skel/enemy_horn.p3sk",    "romfs:/anim/horn_idle.p3an",    "romfs:/anim/horn_idle.p3an",    "romfs:/anim/horn_atk.p3an"},
    {"romfs:/skel/enemy_maid.p3sk",    "romfs:/anim/maid_cast.p3an",    "romfs:/anim/maid_cast.p3an",    "romfs:/anim/maid_atk1.p3an"},
    {"romfs:/skel/enemy_statue.p3sk",  "romfs:/anim/statue_idle.p3an",  "romfs:/anim/statue_walk.p3an",  "romfs:/anim/statue_atk1.p3an"},
    {"romfs:/skel/enemy_sword.p3sk",   "romfs:/anim/sword_idle.p3an",   "romfs:/anim/sword_walk.p3an",   "romfs:/anim/sword_spin.p3an"},
    {"romfs:/skel/enemy_trimask.p3sk", "romfs:/anim/trimask_anim.p3an", "romfs:/anim/trimask_anim.p3an", "romfs:/anim/trimask_anim.p3an"},
    {"romfs:/skel/enemy_ward.p3sk",    "romfs:/anim/ward_anim.p3an",    "romfs:/anim/ward_anim.p3an",    "romfs:/anim/ward_anim.p3an"},
    {"romfs:/skel/enemy_wheel.p3sk",   "romfs:/anim/wheel_anim.p3an",   "romfs:/anim/wheel_anim.p3an",   "romfs:/anim/wheel_anim.p3an"},
};
} // namespace

bool EnemySystem::initGraphics() {
    return true;
}

void EnemySystem::shutdownGraphics() {
    for (int i = 0; i < kNumArchetypes; ++i) {
        arch_[i].mesh.shutdown();
        arch_[i].idle.clear();
        arch_[i].walk.clear();
        arch_[i].atk.clear();
        arch_[i].loaded = false;
    }
}

void EnemySystem::ensureArchetype(int kind, TexCache& texCache) {
    if (kind < 0 || kind >= kNumArchetypes || arch_[kind].loaded) return;
    if (arch_[kind].mesh.load(kArch[kind].skel)) {
        arch_[kind].idle.load(kArch[kind].idle);
        arch_[kind].walk.load(kArch[kind].walk);
        arch_[kind].atk.load(kArch[kind].atk);
        arch_[kind].mesh.preloadTextures(texCache);
        arch_[kind].loaded = true;
    }
}

void EnemySystem::unloadUnused(const bool needed[kNumArchetypes]) {
    for (int i = 0; i < kNumArchetypes; ++i) {
        if (!needed[i] && arch_[i].loaded) {
            arch_[i].mesh.shutdown();
            arch_[i].idle.clear();
            arch_[i].walk.clear();
            arch_[i].atk.clear();
            arch_[i].loaded = false;
        }
    }
}

void EnemySystem::loadFromZone(const Zone& zone, TexCache& texCache) {
    enemyCount_ = 0;
    visEnemyCount_ = 0;
    visProjCount_ = 0;
    for (int i = 0; i < kMaxProjectiles; ++i) projs_[i].active = false;

    bool needed[kNumArchetypes]{};
    const P3ZActor* za = zone.actors();
    uint32_t na = zone.numActors();
    for (uint32_t i = 0; i < na && enemyCount_ < kMaxEnemies; ++i) {
        if (za[i].type != 11 || za[i].subtype >= 8) continue;
        Enemy& e = enemies_[enemyCount_++];
        e.kind = za[i].subtype;
        needed[e.kind] = true;
        e.alive = true;
        e.pos = {za[i].pos[0], za[i].pos[1], za[i].pos[2]};
        e.home = e.pos;
        e.vel = {0, 0, 0};
        e.yaw = za[i].rot[1];
        e.hitFlash = 0.0f;
        e.animTime = float(enemyCount_) * 0.2f;
        e.phase = float(enemyCount_) * 0.7f;
        e.attacking = false;
        e.stateTimer = 1.0f + (enemyCount_ % 4) * 0.4f;
        switch (e.kind) {
            case 0: e.maxHp = 30.0f; break;
            case 1: e.maxHp = 45.0f; break;
            case 2: e.maxHp = 60.0f; break;
            case 3: e.maxHp = 90.0f; break;
            case 4: e.maxHp = 40.0f; break;
            case 5: e.maxHp = 30.0f; break;
            case 6: e.maxHp = 45.0f; break;
            case 7: e.maxHp = 30.0f; break;
        }
        e.hp = e.maxHp;
    }

    unloadUnused(needed);
    for (int k = 0; k < kNumArchetypes; ++k) {
        if (needed[k]) ensureArchetype(k, texCache);
    }
}

void EnemySystem::spawnProjectile(uint8_t kind, const Vec3& pos, const Vec3& vel) {
    for (int i = 0; i < kMaxProjectiles; ++i) {
        if (!projs_[i].active) {
            projs_[i].active = true;
            projs_[i].reflected = false;
            projs_[i].kind = kind;
            projs_[i].pos = pos;
            projs_[i].vel = vel;
            projs_[i].life = 3.5f;
            return;
        }
    }
}

int EnemySystem::aliveCount() const {
    int c = 0;
    for (int i = 0; i < enemyCount_; ++i) if (enemies_[i].alive) ++c;
    return c;
}

bool EnemySystem::findLockOnTarget(const Vec3& playerPos, const Vec3& camFwd, Vec3& outTarget) const {
    float bestScore = 1e9f;
    bool found = false;
    for (int i = 0; i < enemyCount_; ++i) {
        if (!enemies_[i].alive) continue;
        Vec3 d = enemies_[i].pos - playerPos;
        float dist = length(d);
        if (dist > 16.0f || dist < 0.2f) continue;
        float align = dot(d * (1.0f / dist), camFwd);
        if (align < 0.1f) continue;
        float score = dist * (1.5f - align);
        if (score < bestScore) {
            bestScore = score;
            outTarget = enemies_[i].pos + Vec3{0.0f, 0.9f, 0.0f};
            found = true;
        }
    }
    return found;
}

void EnemySystem::update(const Zone& zone, Player& player, GameProgression& prog, float dt,
                         VfxSystem& vfx, AudioSystem& audio,
                         const DynamicCollider* dyn, int dynCount,
                         bool& outHitEnemy, bool& outPlayerHurt, bool& outReflected) {
    outHitEnemy = false;
    outPlayerHurt = false;
    outReflected = false;

    const Vec3& pp = player.feetPos();
    Vec3 pCenter{pp.x, pp.y + 0.85f, pp.z};

    Vec3 atkPos; float atkRad = 0.0f, atkDmg = 0.0f;
    bool atkActive = player.activeAttackHitbox(prog, atkPos, atkRad, atkDmg);
    const ThrownWeapon& tw = player.thrownWeapon();

    for (int i = 0; i < enemyCount_; ++i) {
        Enemy& e = enemies_[i];
        if (!e.alive) continue;

        e.phase += dt * 2.5f;
        e.animTime += dt;
        if (e.hitFlash > 0.0f) e.hitFlash = std::max(0.0f, e.hitFlash - dt);
        if (e.stateTimer > 0.0f) e.stateTimer -= dt;
        e.attacking = false;

        Vec3 toP = pCenter - e.pos;
        float dist = length(toP);

        if (e.kind == 5) { // Floater mask
            e.pos.y = e.home.y + std::sin(e.phase) * 1.2f;
        } else if (e.kind == 7) { // WheelCrawler
            e.pos.x = e.home.x + std::sin(e.phase * 0.8f) * 3.5f;
        } else if (e.kind == 6) { // WardHand
            if (dist < 16.0f && e.stateTimer <= 0.0f) {
                e.stateTimer = 2.6f;
                e.attacking = true;
                spawnProjectile(2, e.pos + Vec3{0, 0.8f, 0}, normalize(toP) * 7.2f);
                audio.playSFX(SfxId::WardFire, 0.7f);
            } else if (dist < 16.0f && e.stateTimer < 0.6f && e.stateTimer > 0.55f) {
                audio.playSFX(SfxId::WardCharge, 0.55f);
            }
        } else if (e.kind == 1) { // Horn
            if (dist < 18.0f) {
                e.yaw = std::atan2(toP.x, toP.z);
                if (e.stateTimer <= 0.0f) {
                    e.stateTimer = 2.3f;
                    e.attacking = true;
                    spawnProjectile(0, e.pos + Vec3{0, 1.0f, 0}, normalize(toP) * 8.5f);
                    audio.playSFX(SfxId::HornBlow, 0.75f);
                }
            }
        } else if (e.kind == 2 && dist < 16.0f && e.stateTimer <= 0.0f) { // Maid casts delayed projectile
            e.stateTimer = 2.8f;
            e.attacking = true;
            spawnProjectile(1, e.pos + Vec3{0, 1.2f, 0}, normalize(toP) * 6.0f);
            audio.playSFX(SfxId::MaidCast, 0.75f);
        }

        if ((e.kind == 0 || e.kind == 2 || e.kind == 3 || e.kind == 4) && dist < 14.0f && e.hitFlash <= 0.0f) {
            float spd = (e.kind == 2) ? 4.8f : (e.kind == 3 ? 2.6f : 3.6f);
            Vec3 dir{toP.x, 0.0f, toP.z};
            if (length(dir) > 0.5f) {
                dir = normalize(dir);
                e.yaw = std::atan2(dir.x, dir.z);
                e.vel.x = dir.x * spd;
                e.vel.z = dir.z * spd;
            }
            if (e.kind == 4 && e.stateTimer <= 0.0f) {
                e.stateTimer = 2.0f;
                e.vel.y = 8.5f;
                e.attacking = true;
            }
            e.vel.y = std::max(-20.0f, e.vel.y - 19.6f * dt);
            CapsuleCollider ec{0.4f, 0.45f};
            Vec3 c = e.pos + Vec3{0, 0.85f, 0};
            moveAndCollideCapsule(zone, ec, c, e.vel, dt, dyn, dynCount);
            e.pos = c - Vec3{0, 0.85f, 0};
        }

        Vec3 eCenter = e.pos + Vec3{0, 0.8f, 0};
        bool hitMe = false;
        float dmgTaken = 0.0f;
        if (atkActive && e.hitFlash <= 0.0f && lengthSq(atkPos - eCenter) <= (atkRad + 0.9f) * (atkRad + 0.9f)) {
            hitMe = true; dmgTaken = atkDmg;
        } else if (tw.active && e.hitFlash <= 0.0f && lengthSq(tw.pos - eCenter) <= 1.2f * 1.2f) {
            hitMe = true; dmgTaken = 45.0f;
        }

        if (hitMe) {
            e.hp -= dmgTaken;
            e.hitFlash = 0.25f;
            Vec3 kb = normalize(eCenter - pCenter);
            e.vel.x = kb.x * 6.0f; e.vel.z = kb.z * 6.0f;
            prog.power = std::min(prog.maxPower, prog.power + 6.0f + prog.empathyCount * 2.5f);
            outHitEnemy = true;
            player.addHitstop(0.06f);
            vfx.spawnHitBurst(eCenter);
            audio.playSFX(SfxId::HitEnemy, 0.85f);
            if (!player.grounded() && prog.has(Ability::AscendantLight)) player.pogoBounce(10.2f);
            if (e.hp <= 0.0f) {
                e.alive = false;
                vfx.spawnDeathBurst(eCenter);
                audio.playSFX(SfxId::EnemyDie, 0.85f);
                continue;
            }
        }

        if (lengthSq(pCenter - eCenter) < 0.95f * 0.95f && e.hitFlash <= 0.0f) {
            int dmg = (e.kind == 3) ? 4 : 2; // Statue hits 2 hearts (4 half-hearts), others 1 heart (2 half-hearts)
            if (player.takeDamage(prog, dmg, normalize(pCenter - eCenter))) {
                outPlayerHurt = true;
                audio.playSFX(SfxId::HitPlayer, 0.85f);
            }
        }
    }

    // Update projectiles (including Dream Breaker deflection!)
    for (int i = 0; i < kMaxProjectiles; ++i) {
        Projectile& pr = projs_[i];
        if (!pr.active) continue;
        pr.life -= dt;
        if (pr.life <= 0.0f) { pr.active = false; continue; }
        pr.pos += pr.vel * dt;
        vfx.spawnTrail(pr.pos, pr.reflected ? 140 : 255, pr.reflected ? 235 : 130, 215);

        Vec3 hp, hn; float hd = 0.0f;
        if (raycastBVH(zone, pr.pos, normalize(pr.vel), length(pr.vel) * dt + 0.15f, hp, hn, hd, dyn, dynCount)) {
            pr.active = false;
            continue;
        }
        if (!pr.reflected && atkActive && lengthSq(pr.pos - atkPos) < (atkRad + 0.7f) * (atkRad + 0.7f)) {
            pr.reflected = true;
            pr.vel = pr.vel * -1.8f;
            outReflected = true;
            player.addHitstop(0.05f);
            vfx.spawnSparks(pr.pos, 8, 160, 235, 255);
            audio.playSFX(SfxId::Reflect, 0.85f);
            continue;
        }
        if (pr.reflected) {
            for (int e = 0; e < enemyCount_; ++e) {
                if (!enemies_[e].alive) continue;
                if (lengthSq(pr.pos - (enemies_[e].pos + Vec3{0, 0.8f, 0})) < 1.1f * 1.1f) {
                    enemies_[e].hp -= 35.0f;
                    pr.active = false;
                    vfx.spawnHitBurst(enemies_[e].pos + Vec3{0, 0.8f, 0}, 150, 235, 255);
                    if (enemies_[e].hp <= 0.0f) {
                        enemies_[e].alive = false;
                        vfx.spawnDeathBurst(enemies_[e].pos + Vec3{0, 0.8f, 0});
                        audio.playSFX(SfxId::EnemyDie, 0.85f);
                    }
                    break;
                }
            }
        } else if (lengthSq(pr.pos - pCenter) < 0.75f * 0.75f) {
            pr.active = false;
            if (player.takeDamage(prog, 1, normalize(pr.vel))) {
                outPlayerHurt = true;
                audio.playSFX(SfxId::HitPlayer, 0.85f);
            }
        }
    }
}

void EnemySystem::prepareVisible(const Frustum& fL, const Frustum& fR, bool stereo, const Vec3& camPos, float farZ) {
    visEnemyCount_ = 0;
    visProjCount_ = 0;
    float maxEnemyD = std::min(farZ, 44.0f) + 2.0f;
    float maxEnemyDSq = maxEnemyD * maxEnemyD;

    struct VisCand { int idx; float d2; };
    VisCand cands[kMaxEnemies];
    int candCount = 0;

    for (int i = 0; i < enemyCount_; ++i) {
        const Enemy& e = enemies_[i];
        if (!e.alive || e.kind >= kNumArchetypes) continue;
        float d2 = lengthSq(e.pos - camPos);
        if (d2 > maxEnemyDSq) continue;
        float sc[3] = {e.pos.x, e.pos.y + 0.9f, e.pos.z};
        if (!fL.testSphere(sc, 2.0f) && !(stereo && fR.testSphere(sc, 2.0f))) continue;
        cands[candCount++] = {i, d2};
    }

    if (candCount > kMaxRenderedEnemies) {
        std::sort(cands, cands + candCount, [](const VisCand& a, const VisCand& b) {
            return a.d2 < b.d2;
        });
        candCount = kMaxRenderedEnemies;
    }

    for (int slot = 0; slot < candCount; ++slot) {
        int i = cands[slot].idx;
        const Enemy& e = enemies_[i];
        visEnemies_[visEnemyCount_++] = i;
        Archetype& a = arch_[e.kind];
        if (a.loaded && slot < kMaxCachedPoses) {
            const AnimClip* clip = e.attacking ? &a.atk : (lengthSq({e.vel.x, 0, e.vel.z}) > 0.2f ? &a.walk : &a.idle);
            if (clip->numFrames == 0) clip = &a.idle;
            a.mesh.evalPose(clip, e.animTime, true, 1.0f / 60.0f);
            uint32_t nb = std::min<uint32_t>(a.mesh.numBones(), 48);
            visSkinBones_[slot] = nb;
            if (nb > 0) {
                std::memcpy(visSkin_[slot], a.mesh.skinMatrices(), sizeof(Mat3x4) * nb);
            }
        }
    }

    float maxProjD = farZ + 1.0f;
    float maxProjDSq = maxProjD * maxProjD;
    for (int i = 0; i < kMaxProjectiles; ++i) {
        const Projectile& pr = projs_[i];
        if (!pr.active) continue;
        if (lengthSq(pr.pos - camPos) > maxProjDSq) continue;
        float sc[3] = {pr.pos.x, pr.pos.y, pr.pos.z};
        if (!fL.testSphere(sc, 0.8f) && !(stereo && fR.testSphere(sc, 0.8f))) continue;
        visProjs_[visProjCount_++] = i;
    }
}

void EnemySystem::drawSkinned(const C3D_Mtx& proj, const C3D_Mtx& view,
                              int uProj, int uView, int uLight, int uAmb, int uDiff, int uBones,
                              TexCache& texCache,
                              float ambR, float ambG, float ambB,
                              float diffR, float diffG, float diffB) const {
    constexpr float kEnemyCmdBufCap = 0.64f;
    for (int vi = 0; vi < visEnemyCount_; ++vi) {
        if ((vi & 3) == 0 && C3D_GetCmdBufUsage() >= kEnemyCmdBufCap) break;
        int i = visEnemies_[vi];
        const Enemy& e = enemies_[i];
        if (!e.alive || e.kind >= kNumArchetypes) continue;
        Archetype& a = const_cast<Archetype&>(arch_[e.kind]);
        if (!a.loaded) continue;

        C3D_Mtx model;
        Mtx_Identity(&model);
        Mtx_Translate(&model, e.pos.x, e.pos.y, e.pos.z, true);
        Mtx_RotateY(&model, e.yaw, true);
        float sc = (e.hitFlash > 0.0f) ? 1.12f : 1.0f;
        if (sc != 1.0f) Mtx_Scale(&model, sc, sc, sc);

        float fr = (e.hitFlash > 0.0f) ? 1.0f : ambR;
        float fg = (e.hitFlash > 0.0f) ? 0.55f : ambG;
        float fb = (e.hitFlash > 0.0f) ? 0.55f : ambB;
        if (vi < kMaxCachedPoses && visSkinBones_[vi] > 0) {
            a.mesh.drawWithSkin(proj, view, model, visSkin_[vi], visSkinBones_[vi],
                                uProj, uView, uLight, uAmb, uDiff, uBones,
                                texCache, fr, fg, fb, diffR, diffG, diffB);
        } else {
            const AnimClip* clip = e.attacking ? &a.atk : (lengthSq({e.vel.x, 0, e.vel.z}) > 0.2f ? &a.walk : &a.idle);
            if (clip->numFrames == 0) clip = &a.idle;
            a.mesh.evalPose(clip, e.animTime, true, 1.0f / 60.0f);
            a.mesh.draw(proj, view, model, uProj, uView, uLight, uAmb, uDiff, uBones,
                        texCache, fr, fg, fb, diffR, diffG, diffB);
        }
    }
}

void EnemySystem::drawProjectiles(const C3D_Mtx& view, int uWorldMV, int uWorldUvOffset, int uWorldColorTint,
                                  const PropMeshCache& props, TexCache& texCache) const {
    for (int vi = 0; vi < visProjCount_; ++vi) {
        const Projectile& pr = projs_[visProjs_[vi]];
        if (!pr.active) continue;
        C3D_Mtx model;
        Mtx_Identity(&model);
        Mtx_Translate(&model, pr.pos.x, pr.pos.y, pr.pos.z, true);
        float r = pr.reflected ? 0.6f : 1.0f;
        float g = pr.reflected ? 0.95f : (pr.kind == 2 ? 0.95f : 0.45f);
        float b = pr.reflected ? 1.0f : (pr.kind == 1 ? 0.95f : 0.75f);
        props.draw((int)PropId::EnemyOrb, view, model, uWorldMV, uWorldUvOffset, uWorldColorTint,
                   texCache, r, g, b, 1.0f);
    }
}
