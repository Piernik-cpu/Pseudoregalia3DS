#pragma once
#include "progression.h"
#include "save_system.h"
#include "notes.h"
#include "ui_atlas.h"
#include "actors.h"
#include <citro2d.h>

enum class AppState {
    TitleScreen,
    FileSelect,
    Playing,
    PauseMenu,
    Popup,
    Ending,
    Credits,
    ThankYou,
    MissingAssets,
};

struct MenuAction {
    bool startNewOrLoadSlot = false;
    int slotIndex = 0;
    bool quitApp = false;
    bool saveNow = false;
    bool returnToTitle = false;
    int equipOutfit = -1;
    bool settingsChanged = false;
    bool resumeGame = false;
    int warpZone = -1; // debug menu
    bool navSfx = false;
    bool selectSfx = false;
    bool cancelSfx = false;
    bool deleteSfx = false;
    bool startGameSfx = false;
    bool dialogueEndSfx = false;
};

class MenuSystem {
public:
    static constexpr int kNumOutfits = 12;
    static const char* outfitName(int idx);
    static const char* upgradeName(int bitIdx);

    bool init();
    void shutdown();

    void refreshSlots(SaveSystem& save);
    // Every path back to the title goes through here: other screens leave cursor_ out of the 0-2 range.
    // notice (optional) is shown under the title menu until the next choice.
    void resetTitle(const char* notice = nullptr);
    void showPopup(const ActorPopupEvent& ev);
    void setEndingStats(float playTimeSec, int upgradesCount, int majorKeys, int notesFound, int notesTotal);
    void setInGame(bool inGame) { inGame_ = inGame; }
    int pauseTab() const { return pauseTab_; }
    int cursor() const { return cursor_; }
    bool attirePreviewActive(AppState state) const { return state == AppState::PauseMenu && pauseTab_ == 1; }
    int previewOutfitIndex(int activeOutfit) const { return cursor_; (void)activeOutfit; }

    MenuAction update(AppState& state, u32 kDown, u32 kHeld, bool touchDown, int tx, int ty,
                      GameProgression& prog, SettingsData& settings, SaveSystem& save,
                      const NotesDB& notes, int& activeOutfit, float dt);

    void drawTop(AppState state, const UiAtlas& ui, const BitmapFont& fontDisplay,
                 const BitmapFont& fontBody, const SettingsData& settings, float dt);
    void drawBottom(AppState state, const UiAtlas& ui, const BitmapFont& fontDisplay,
                    const BitmapFont& fontBody, const GameProgression& prog,
                    const SettingsData& settings, const NotesDB& notes, int activeOutfit);

private:
    int cursor_ = 0;
    int pauseTab_ = 0; // 0=Upgrades, 1=Attire, 2=Notes, 3=Options
    int noteScroll_ = 0;
    enum class DebugPage { None, Warning, Menu };
    DebugPage debugPage_ = DebugPage::None; // submenu of Options
    bool inGame_ = false;
    int eraseConfirmSlot_ = -1;
    float creditsScroll_ = 0.0f;
    float endTimeSec_ = 0.0f;
    int endUpgrades_ = 0, endKeys_ = 0, endNotes_ = 0, endNotesTotal_ = 0;
    ActorPopupEvent popup_{};
    SaveSlotData slots_[SaveSystem::kNumSlots]{};
    bool slotDamaged_[SaveSystem::kNumSlots]{};
    char titleNotice_[64]{};
    char upgradeDescBuf_[256]{};
};
