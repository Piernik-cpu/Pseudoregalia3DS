#include "ui_hud.h"
#include <cstdio>
#include <cmath>
#include <algorithm>

void TopHUD::init() {
    bannerName_[0] = '\0';
    bannerTimer_ = 0.0f;
}

void TopHUD::shutdown() {}

void TopHUD::triggerZoneBanner(const char* displayName, float duration) {
    if (!displayName || !displayName[0]) return;
    std::snprintf(bannerName_, sizeof(bannerName_), "%s", displayName);
    bannerDur_ = std::max(1.0f, duration);
    bannerTimer_ = bannerDur_;
}

void TopHUD::update(float dt) {
    if (bannerTimer_ > 0.0f) bannerTimer_ = std::max(0.0f, bannerTimer_ - dt);
}

void TopHUD::draw(const UiAtlas& ui, const BitmapFont& fontDisplay, const BitmapFont& fontBody,
                  const GameProgression& prog, const Player& player, bool firstPerson,
                  bool lockOnActive, float lockScreenX, float lockScreenY, float timeSec,
                  const char* interactPrompt, const char* toastText,
                  bool bossActive, const char* bossName, float bossHp, float bossMaxHp,
                  bool trialActive, float trialTimer, int gatesPassed, int gatesTotal, float goalGold,
                  bool dspMissing, const char* transitionHint) {
    // Strictly zero parallax (z = 1.0f) so HUD stays locked to top screen surface in Stereo 3D!
    const float z = 1.0f;

    // --- HUD Backing Chrome (authentic hudBackground + hudBase) ---
    // In ui_atlas (128x64), the ornate vertical crest is x=0..28 (u=0..0.25) and the gold divider is at y=15/64.
    // Draw the left crest cap at native 1:2 aspect (26x52) and stretch only the right bar (u=0.25..1.0)
    // so the crest never overlaps heart #1 or the power bar, and the gold divider separates hearts above & bar below.
    int fullHeartSlots = std::max(1, (prog.maxHealth + 1) / 2);
    float barW = std::max(68.0f, float(fullHeartSlots) * 15.0f - 2.0f);
    float crestW = 26.0f;
    float chromeH = 52.0f;
    float tailW = barW + 12.0f;
    if (ui.loaded()) {
        ui.drawSprite(UiSpriteId::HudBackground, 4.0f, 4.0f, crestW, chromeH, z,
                      C2D_Color32(255, 255, 255, 195), 0.0f, 0.0f, 0.0f, 0.25f, 1.0f);
        ui.drawSprite(UiSpriteId::HudBackground, 4.0f + crestW, 4.0f, tailW, chromeH, z,
                      C2D_Color32(255, 255, 255, 195), 0.0f, 0.25f, 0.0f, 1.0f, 1.0f);
        ui.drawSprite(UiSpriteId::HudBase, 4.0f, 4.0f, crestW, chromeH, z,
                      C2D_Color32(255, 255, 255, 235), 0.0f, 0.0f, 0.0f, 0.25f, 1.0f);
        ui.drawSprite(UiSpriteId::HudBase, 4.0f + crestW, 4.0f, tailW, chromeH, z,
                      C2D_Color32(255, 255, 255, 235), 0.0f, 0.25f, 0.0f, 1.0f, 1.0f);
    } else {
        C2D_DrawRectSolid(6.0f, 6.0f, z, crestW + tailW, 38.0f, C2D_Color32(18, 12, 26, 195));
    }

    // --- Half-Heart Health Display (strictly right of crest and above gold divider) ---
    for (int i = 0; i < fullHeartSlots; ++i) {
        float hx = 34.0f + i * 15.0f;
        float hy = 3.0f;
        int hpInHeart = std::clamp(prog.health - i * 2, 0, 2);
        if (ui.loaded()) {
            ui.drawSprite(UiSpriteId::HeartOuter, hx, hy, 13.0f, 13.0f, z);
            if (hpInHeart == 2) {
                ui.drawSprite(UiSpriteId::HeartFill, hx, hy, 13.0f, 13.0f, z, C2D_Color32(236, 76, 118, 255), 1.0f);
            } else if (hpInHeart == 1) {
                // Clip UV cleanly to left half [0..0.5] for authentic half-heart fill
                ui.drawSprite(UiSpriteId::HeartFill, hx, hy, 6.5f, 13.0f, z, C2D_Color32(236, 76, 118, 255), 1.0f, 0.0f, 0.0f, 0.5f, 1.0f);
            }
        } else {
            C2D_DrawRectSolid(hx, hy, z, 12.0f, 11.0f, C2D_Color32(60, 42, 68, 220));
            if (hpInHeart > 0) {
                C2D_DrawRectSolid(hx, hy, z, hpInHeart == 2 ? 12.0f : 6.0f, 11.0f, C2D_Color32(235, 72, 110, 255));
            }
        }
    }

    // --- Power / Focus Bar with 3-Tier Indignation Color Shift (below gold divider) ---
    float fill = (prog.maxPower > 0.0f) ? std::clamp(prog.power / prog.maxPower, 0.0f, 1.0f) : 0.0f;
    u32 mpCol = C2D_Color32(130, 195, 255, 255);
    if (prog.has(Ability::Indignation)) {
        if (fill >= 0.99f) mpCol = C2D_Color32(255, 195, 95, 255);
        else if (fill >= 0.50f) mpCol = C2D_Color32(245, 115, 200, 255);
    }
    C2D_DrawRectSolid(34.0f, 20.0f, z, barW, 6.0f, C2D_Color32(24, 20, 42, 220));
    if (ui.loaded() && fill > 0.01f) {
        ui.drawSprite(UiSpriteId::PowerBar, 34.0f, 20.0f, barW * fill, 6.0f, z, mpCol, 1.0f, 0.0f, 0.0f, fill, 1.0f);
    } else if (fill > 0.01f) {
        C2D_DrawRectSolid(34.0f, 20.0f, z, barW * fill, 6.0f, mpCol);
    }

    // --- Sun Greaves Air-Kick Pips ---
    int maxKicks = prog.maxAirKicks();
    int remKicks = player.airKicksRemaining();
    for (int i = 0; i < maxKicks; ++i) {
        u32 kc = (i < remKicks) ? C2D_Color32(250, 212, 92, 255) : C2D_Color32(72, 62, 50, 175);
        C2D_DrawRectSolid(34.0f + i * 10.0f, 29.0f, z, 8.0f, 4.0f, kc);
    }

    // --- Small Keys & 5 Major Keys Counter (top-right compact badge) ---
    if (prog.smallKeys > 0 || prog.majorKeyCount() > 0) {
        C2D_DrawRectSolid(298.0f, 6.0f, z, 96.0f, 24.0f, C2D_Color32(18, 12, 28, 190));
        float kx = 302.0f;
        if (ui.loaded()) ui.drawSprite(UiSpriteId::KeySmall, kx, 9.0f, 16.0f, 16.0f, z);
        char kbuf[16];
        std::snprintf(kbuf, sizeof(kbuf), "x%d", prog.smallKeys);
        fontBody.drawText(kbuf, kx + 17.0f, 10.0f, z, 0.9f, C2D_Color32(245, 228, 175, 255));
        for (int i = 0; i < 5; ++i) {
            float mx = 338.0f + i * 11.0f;
            if (ui.loaded()) {
                u32 kt = prog.majorKeys[i] ? 0xFFFFFFFFu : C2D_Color32(60, 50, 75, 130);
                ui.drawSprite(UiSpriteId::BigKey, mx, 10.0f, 12.0f, 14.0f, z, kt, prog.majorKeys[i] ? 0.0f : 0.75f);
            } else {
                C2D_DrawRectSolid(mx, 12.0f, z, 7.0f, 9.0f, prog.majorKeys[i] ? C2D_Color32(250, 210, 85, 255) : C2D_Color32(65, 55, 80, 150));
            }
        }
    }

    // --- 3D-Projected Spinning Lock-On Reticle (M_LockonIcon) ---
    if (lockOnActive && ui.loaded()) {
        float pulse = 1.0f + 0.12f * std::sin(timeSec * 8.0f);
        float sz = 28.0f * pulse;
        ui.drawSpriteRotated(UiSpriteId::LockonIcon, lockScreenX, lockScreenY, sz, sz, z, timeSec * 2.4f);
    }

    // --- First-Person Reticle ---
    if (firstPerson) {
        u32 rc = C2D_Color32(245, 225, 150, 225);
        C2D_DrawRectSolid(196.0f, 119.0f, z, 8.0f, 2.0f, rc);
        C2D_DrawRectSolid(199.0f, 116.0f, z, 2.0f, 8.0f, rc);
    }

    // --- Boss Health Bar (STRONG EYES / THE PRINCESS) ---
    if (bossActive && bossMaxHp > 0.0f) {
        float bf = std::clamp(bossHp / bossMaxHp, 0.0f, 1.0f);
        C2D_DrawRectSolid(84.0f, 204.0f, z, 232.0f, 26.0f, C2D_Color32(18, 10, 24, 215));
        C2D_DrawRectSolid(86.0f, 206.0f, z, 228.0f, 1.0f, C2D_Color32(215, 175, 95, 200));
        C2D_DrawRectSolid(90.0f, 219.0f, z, 220.0f, 7.0f, C2D_Color32(42, 24, 48, 240));
        C2D_DrawRectSolid(90.0f, 219.0f, z, 220.0f * bf, 7.0f, C2D_Color32(235, 68, 102, 255));
        if (bossName && bossName[0]) {
            fontDisplay.drawCentered(bossName, 200.0f, 204.0f, z, 0.62f, C2D_Color32(248, 228, 170, 255));
        }
    }

    // --- Time Trial Timer (UI_Timer) ---
    if (trialActive) {
        int mins = int(trialTimer) / 60;
        int secs = int(trialTimer) % 60;
        int cs = int((trialTimer - std::floor(trialTimer)) * 100.0f);
        char tbuf[48];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d.%02d  [%d/%d]", mins, secs, cs, gatesPassed, gatesTotal);
        C2D_DrawRectSolid(130.0f, 8.0f, z, 140.0f, 24.0f, C2D_Color32(22, 12, 32, 210));
        u32 tcol = (trialTimer <= goalGold) ? C2D_Color32(255, 220, 110, 255) : C2D_Color32(235, 225, 248, 255);
        fontBody.drawCentered(tbuf, 200.0f, 12.0f, z, 1.0f, tcol);
    }

    // --- Zone Entry Name Banner (CoventryGarden fade-in/hold/fade-out) ---
    if (bannerTimer_ > 0.0f && bannerName_[0] && !bossActive) {
        float t = bannerTimer_;
        float alpha = 1.0f;
        if (t > bannerDur_ - 0.5f) alpha = (bannerDur_ - t) / 0.5f;
        else if (t < 0.7f) alpha = t / 0.7f;
        u8 a8 = (u8)std::clamp(alpha * 255.0f, 0.0f, 255.0f);
        C2D_DrawRectSolid(70.0f, 48.0f, z, 260.0f, 34.0f, C2D_Color32(14, 10, 24, (u8)(a8 * 0.72f)));
        C2D_DrawRectSolid(96.0f, 78.0f, z, 208.0f, 1.0f, C2D_Color32(215, 178, 92, (u8)(a8 * 0.85f)));
        fontDisplay.drawCentered(bannerName_, 200.0f, 52.0f, z, 0.96f, C2D_Color32(250, 232, 176, a8));
    }

    // --- Contextual Interact Prompt ([A] Rest / Talk / Unlock) or Doorway Destination Hint ---
    const char* promptStr = (interactPrompt && interactPrompt[0]) ? interactPrompt : transitionHint;
    if (promptStr && promptStr[0] && !bossActive) {
        bool isHint = !(interactPrompt && interactPrompt[0]);
        float pw = fontBody.measureWidth(promptStr, 0.95f) + 22.0f;
        float px = 200.0f - pw * 0.5f;
        C2D_DrawRectSolid(px, 174.0f, z, pw, 22.0f, C2D_Color32(16, 12, 28, 215));
        C2D_DrawRectSolid(px, 174.0f, z, pw, 1.0f,
                          isHint ? C2D_Color32(140, 185, 245, 180) : C2D_Color32(212, 176, 88, 180));
        fontBody.drawCentered(promptStr, 200.0f, 177.0f, z, 0.95f,
                              isHint ? C2D_Color32(195, 224, 255, 255) : C2D_Color32(248, 234, 190, 255));
    }

    // --- Toast Notification Banner ---
    if (toastText && toastText[0] != '\0' && !bossActive) {
        float tw = std::min(340.0f, fontBody.measureWidth(toastText, 0.92f) + 24.0f);
        float tx = 200.0f - tw * 0.5f;
        C2D_DrawRectSolid(tx, 204.0f, z, tw, 24.0f, C2D_Color32(20, 14, 34, 215));
        fontBody.drawCentered(toastText, 200.0f, 209.0f, z, 0.92f, C2D_Color32(248, 228, 160, 255));
    }

    // --- Graceful Audio Notice if dspfirm.cdc missing ---
    if (dspMissing) {
        fontBody.drawText("No dspfirm.cdc (Muted)", 8.0f, 222.0f, z, 0.72f, C2D_Color32(240, 170, 150, 190));
    }
}
