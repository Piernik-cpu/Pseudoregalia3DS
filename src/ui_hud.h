#pragma once
#include "progression.h"
#include "player.h"
#include "ui_atlas.h"
#include <citro2d.h>

class TopHUD {
public:
    void init();
    void shutdown();

    void triggerZoneBanner(const char* displayName, float duration = 3.2f);
    void update(float dt);

    void draw(const UiAtlas& ui, const BitmapFont& fontDisplay, const BitmapFont& fontBody,
              const GameProgression& prog, const Player& player, bool firstPerson,
              bool lockOnActive, float lockScreenX, float lockScreenY, float timeSec,
              const char* interactPrompt, const char* toastText,
              bool bossActive, const char* bossName, float bossHp, float bossMaxHp,
              bool trialActive, float trialTimer, int gatesPassed, int gatesTotal, float goalGold,
              bool dspMissing, const char* transitionHint = nullptr);

private:
    char bannerName_[48]{};
    float bannerTimer_ = 0.0f;
    float bannerDur_ = 3.2f;
};
