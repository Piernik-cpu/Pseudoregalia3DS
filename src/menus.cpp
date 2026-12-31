#include "menus.h"
#include "zone_manager.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace {
constexpr const char* kOutfitNames[MenuSystem::kNumOutfits] = {
    "Basic Vest", "Sun Greaves", "Cling Sleeve", "XIX",
    "Big Pants", "Classy", "Professional", "Guardian",
    "Sleepytime", "Sol Sister", "Soldier", "Bleeding Heart",
};

constexpr int kNumUpgrades = 18;
constexpr int kMaxPauseNotes = 128;
constexpr int kDebugRows = 1 + ZoneManager::kNumZones; // Sandbox + one warp per zone
struct UpgradeUiMeta {
    uint32_t bit;
    UiSpriteId icon;
    const char* name;
    const char* desc;
};

constexpr UpgradeUiMeta kUpgrades[kNumUpgrades] = {
    {Ability::DreamBreaker,   UiSpriteId::IconAttack,         "Dream Breaker",   "Press %s to swing a 3-hit melee combo."},
    {Ability::SunGreaves,     UiSpriteId::IconGreaves,        "Sun Greaves",     "Press %s near a wall in midair to wall-kick (up to 3x)."},
    {Ability::Slide,          UiSpriteId::IconSlide,          "Slide",           "Press %s while running to slide under low gaps."},
    {Ability::Sunsetter,      UiSpriteId::IconPlunge,         "Sunsetter",       "Press %s in midair to plunge; jump on landing for a high flip."},
    {Ability::ClingGem,       UiSpriteId::IconClingGem,       "Cling Gem",       "Hold %s near a wall in midair to run along it."},
    {Ability::AscendantLight, UiSpriteId::IconLight,          "Ascendant Light", "Lights dark dungeon chambers and enables pogo bounces."},
    {Ability::SoulCutter,     UiSpriteId::IconProjectile,     "Soul Cutter",     "Press %s to hurl your weapon at distant switches and foes."},
    {Ability::Indignation,    UiSpriteId::IconIndignation,    "Indignation",     "Higher power boosts Dream Breaker damage (3 color tiers)."},
    {Ability::SolarWind,      UiSpriteId::IconSlideJump,      "Solar Wind",      "Jump while sliding to launch into a fast long-jump."},
    {Ability::Strikebreak,    UiSpriteId::IconChargeAttack,   "Strikebreak",     "Hold %s to charge a heavy shatter blow against cracked walls."},
    {Ability::Memento,        UiSpriteId::IconMemento,        "Memento",         "Reveals unexplored rooms across the castle map."},
    {Ability::HeliacalPower,  UiSpriteId::IconHeliacalPower,  "Heliacal Power",  "Adds a 4th Sun Greaves wall-kick before touching ground."},
    {Ability::AerialFinesse,  UiSpriteId::IconRecovery,       "Aerial Finesse",  "Press %s when knocked back to recover in midair."},
    {Ability::Pilgrimage,     UiSpriteId::IconPilgrimage,     "Pilgrimage",      "Allows focusing to heal even while airborne."},
    {Ability::GoodGraces,     UiSpriteId::IconGraces,         "Good Graces",     "Increases health restored when focusing to heal."},
    {Ability::ClearMind,      UiSpriteId::IconClearMind,      "Clear Mind",      "Expands maximum Power reserves."},
    {Ability::Empathy,        UiSpriteId::IconEmpathy,        "Empathy",         "Increases Power gained from strikes and crystals."},
    {Ability::MartialProwess, UiSpriteId::IconMartialProwess, "Martial Prowess", "Empowers melee and Strikebreak impact damage."},
};

const char* jumpBtnName(uint8_t preset) {
    return (preset == 1) ? "[Y]" : "[B]";
}
const char* atkBtnName(uint8_t preset) {
    return (preset == 1) ? "[B]" : "[Y]";
}
const char* slideBtnName(uint8_t preset) {
    return (preset == 2) ? "[L]" : "[R]";
}

UiSpriteId upgradeIdToSprite(int id) {
    switch (id) {
        case 0: return UiSpriteId::IconAttack;
        case 1: return UiSpriteId::IconGreaves;
        case 2: return UiSpriteId::IconSlide;
        case 3: return UiSpriteId::IconPlunge;
        case 4: return UiSpriteId::IconClingGem;
        case 5: return UiSpriteId::IconLight;
        case 6: return UiSpriteId::IconProjectile;
        case 8: return UiSpriteId::IconIndignation;
        case 9: return UiSpriteId::IconSlideJump;
        case 11: return UiSpriteId::IconChargeAttack;
        case 12: return UiSpriteId::IconMemento;
        case 20: return UiSpriteId::IconHeliacalPower;
        case 21: return UiSpriteId::IconMartialProwess;
        case 22: return UiSpriteId::IconClearMind;
        case 23: return UiSpriteId::IconEmpathy;
        case 24: return UiSpriteId::IconGraces;
        case 25: return UiSpriteId::IconRecovery;
        case 26: return UiSpriteId::IconPilgrimage;
        default: return UiSpriteId::IconAttack;
    }
}

const char* upgradeIdToTitle(int id, const char* fallback) {
    switch (id) {
        case 0: return "Dream Breaker";
        case 1: return "Sun Greaves";
        case 2: return "Slide";
        case 3: return "Sunsetter";
        case 4: return "Cling Gem";
        case 5: return "Ascendant Light";
        case 6: return "Soul Cutter";
        case 8: return "Indignation";
        case 9: return "Solar Wind";
        case 11: return "Strikebreak";
        case 12: return "Memento";
        case 20: return "Heliacal Power"; // Fixed original typo "Heliiacal Power"
        case 21: return "Martial Prowess";
        case 22: return "Clear Mind";
        case 23: return "Empathy";
        case 24: return "Good Graces";
        case 25: return "Aerial Finesse";
        case 26: return "Pilgrimage";
        case 30: return "Attire: Professional";
        case 31: return "Attire: Guardian";
        case 32: return "Attire: Soldier";
        case 33: return "Attire: Bleeding Heart";
        case 34: return "Attire: XIX";
        case 35: return "Attire: Sol Sister";
        case 36: return "Attire: Classy";
        case 37: return "Attire: Sleepytime";
        default: return fallback ? fallback : "Upgrade";
    }
}

void drawPanelBox(const UiAtlas& ui, float x, float y, float w, float h, float z, u8 bgAlpha = 232) {
    if (ui.loaded()) {
        ui.drawSprite(UiSpriteId::UiBg, x, y, w, h, z, C2D_Color32(255, 255, 255, bgAlpha), 0.0f);
    } else {
        C2D_DrawRectSolid(x, y, z, w, h, C2D_Color32(20, 14, 34, bgAlpha));
    }
    u32 gold = C2D_Color32(215, 178, 92, 200);
    C2D_DrawRectSolid(x, y, z, w, 1.0f, gold);
    C2D_DrawRectSolid(x, y + h - 1.0f, z, w, 1.0f, gold);
    C2D_DrawRectSolid(x, y, z, 1.0f, h, gold);
    C2D_DrawRectSolid(x + w - 1.0f, y, z, 1.0f, h, gold);
}

constexpr const char* kCreditsLines[] = {
    "Pseudoregalia",
    "",
    "Original Game by rittzler",
    "",
    "Music & Soundtrack",
    "potatoTeto - Remnants of the Dream",
    "potatoTeto - Revival",
    "potatoTeto - Their Subdued History",
    "potatoTeto - A Forgotten Fortress",
    "potatoTeto - Outside the Castle Walls",
    "still crisp - The Fiercely Loyal",
    "pluswplus - Lonely Spire",
    "pluswplus - Obscure Voices",
    "potatoTeto - Pages of Solemnity",
    "potatoTeto - Delirious Acting",
    "still crisp - Paramnesiac",
    "",
    "Nintendo 3DS Clean-Room Port",
    "Native Old 3DS PICA200 Engine",
    "Stereoscopic 3D Hardware Pipeline",
    "DSP-ADPCM Multi-Voice Audio Engine",
    "Authentic UE5 Asset Conversion",
    "",
    "Made with devkitARM, libctru,",
    "citro3d, and citro2d",
    "",
    "Thank you for wandering",
    "through Castle Sansa.",
};
constexpr int kCreditsCount = (int)(sizeof(kCreditsLines) / sizeof(kCreditsLines[0]));
} // namespace

const char* MenuSystem::outfitName(int idx) {
    if (idx < 0 || idx >= kNumOutfits) return kOutfitNames[0];
    return kOutfitNames[idx];
}

const char* MenuSystem::upgradeName(int bitIdx) {
    if (bitIdx < 0 || bitIdx >= kNumUpgrades) return "";
    return kUpgrades[bitIdx].name;
}

bool MenuSystem::init() { return true; }
void MenuSystem::shutdown() {}

void MenuSystem::refreshSlots(SaveSystem& save) {
    for (int i = 0; i < SaveSystem::kNumSlots; ++i) {
        SaveReadStatus st = SaveReadStatus::Missing;
        bool ok = save.loadSlot(i, slots_[i], &st);
        slotDamaged_[i] = (st == SaveReadStatus::Corrupt);
        if (!ok) {
            slots_[i] = SaveSlotData{};
            slots_[i].used = 0;
        }
    }
}

void MenuSystem::resetTitle(const char* notice) {
    cursor_ = 0;
    std::snprintf(titleNotice_, sizeof(titleNotice_), "%s", notice ? notice : "");
}

void MenuSystem::showPopup(const ActorPopupEvent& ev) {
    popup_ = ev;
    // Blank lines between paragraphs would push the end of longer texts out of the popup box
    char* out = popup_.body;
    for (const char* p = popup_.body; *p; ++p) {
        if (*p != '\n' || (out != popup_.body && out[-1] != '\n')) *out++ = *p;
    }
    *out = '\0';
}

void MenuSystem::setEndingStats(float playTimeSec, int upgradesCount, int majorKeys, int notesFound, int notesTotal) {
    endTimeSec_ = playTimeSec;
    endUpgrades_ = upgradesCount;
    endKeys_ = majorKeys;
    endNotes_ = notesFound;
    endNotesTotal_ = notesTotal;
}

MenuAction MenuSystem::update(AppState& state, u32 kDown, u32 kHeld, bool touchDown, int tx, int ty,
                              GameProgression& prog, SettingsData& settings, SaveSystem& save,
                              const NotesDB& notes, int& activeOutfit, float dt) {
    (void)kHeld;
    MenuAction act{};

    if (state == AppState::TitleScreen) {
        if (kDown & KEY_DUP)   { cursor_ = (cursor_ + 2) % 3; act.navSfx = true; }
        if (kDown & KEY_DDOWN) { cursor_ = (cursor_ + 1) % 3; act.navSfx = true; }
        if (touchDown && tx >= 60 && tx <= 260) {
            if (ty >= 72 && ty < 110)       { cursor_ = 0; kDown |= KEY_A; }
            else if (ty >= 118 && ty < 156) { cursor_ = 1; kDown |= KEY_A; }
            else if (ty >= 164 && ty < 202) { cursor_ = 2; kDown |= KEY_A; }
        }
        if (kDown & (KEY_A | KEY_START)) {
            act.selectSfx = true;
            titleNotice_[0] = '\0';
            if (cursor_ == 0) {
                refreshSlots(save);
                eraseConfirmSlot_ = -1;
                cursor_ = 0;
                state = AppState::FileSelect;
            } else if (cursor_ == 1) {
                pauseTab_ = 3;
                cursor_ = 0;
                debugPage_ = DebugPage::None;
                state = AppState::PauseMenu;
            } else {
                act.quitApp = true;
            }
        }
        return act;
    }

    if (state == AppState::FileSelect) {
        if (eraseConfirmSlot_ >= 0) {
            if (kDown & KEY_A) {
                bool erased = save.eraseSlot(eraseConfirmSlot_);
                refreshSlots(save);
                eraseConfirmSlot_ = -1;
                (erased ? act.deleteSfx : act.cancelSfx) = true;
            } else if (kDown & (KEY_B | KEY_X)) {
                eraseConfirmSlot_ = -1;
                act.cancelSfx = true;
            }
            return act;
        }
        if (kDown & KEY_DUP)   { cursor_ = (cursor_ + 2) % 3; act.navSfx = true; }
        if (kDown & KEY_DDOWN) { cursor_ = (cursor_ + 1) % 3; act.navSfx = true; }
        if (touchDown && ty >= 38 && ty < 204) {
            int s = (ty - 38) / 56;
            if (s >= 0 && s < 3) { cursor_ = s; kDown |= KEY_A; }
        }
        if (kDown & KEY_B) {
            cursor_ = 0;
            act.cancelSfx = true;
            state = AppState::TitleScreen;
            return act;
        }
        if (kDown & KEY_X) {
            if (slots_[cursor_].used || slotDamaged_[cursor_]) {
                eraseConfirmSlot_ = cursor_;
                act.navSfx = true;
            }
            return act;
        }
        if ((kDown & (KEY_A | KEY_START)) && slotDamaged_[cursor_]) {
            // Never start a new game over a damaged save without asking
            eraseConfirmSlot_ = cursor_;
            act.navSfx = true;
            return act;
        }
        if (kDown & (KEY_A | KEY_START)) {
            act.startNewOrLoadSlot = true;
            act.slotIndex = cursor_;
            act.startGameSfx = true;
            state = AppState::Playing;
        }
        return act;
    }

    if (state == AppState::Popup) {
        if (kDown & (KEY_A | KEY_B | KEY_START) || touchDown) {
            act.dialogueEndSfx = true;
            state = AppState::Playing;
        }
        return act;
    }

    if (state == AppState::PauseMenu) {
        if (kDown & KEY_START || kDown & (KEY_L | KEY_R) || (touchDown && ty < 30)) {
            if (debugPage_ != DebugPage::None) cursor_ = 0;
            debugPage_ = DebugPage::None;
        }
        if (debugPage_ == DebugPage::Warning) {
            if (kDown & KEY_A) {
                debugPage_ = DebugPage::Menu;
                cursor_ = 0;
                act.selectSfx = true;
            } else if (kDown & KEY_B) {
                debugPage_ = DebugPage::None;
                act.cancelSfx = true;
            }
            return act;
        }
        if (debugPage_ == DebugPage::Menu) {
            if (kDown & KEY_DUP)   { cursor_ = (cursor_ + kDebugRows - 1) % kDebugRows; act.navSfx = true; }
            if (kDown & KEY_DDOWN) { cursor_ = (cursor_ + 1) % kDebugRows; act.navSfx = true; }
            if (kDown & KEY_B) {
                debugPage_ = DebugPage::None;
                cursor_ = 0;
                act.cancelSfx = true;
            } else if ((kDown & KEY_A) && cursor_ == 0) {
                settings.sandboxAll = !settings.sandboxAll;
                if (settings.sandboxAll) {
                    prog.abilities = Ability::AllCoreSandbox;
                    prog.unlockedOutfitsMask = 0x0FFFu;
                }
                act.settingsChanged = true;
                act.selectSfx = true;
            } else if (kDown & KEY_A) {
                if (inGame_) {
                    act.warpZone = cursor_ - 1;
                    act.selectSfx = true;
                    debugPage_ = DebugPage::None;
                    cursor_ = 0;
                } else {
                    act.cancelSfx = true;
                }
            }
            return act;
        }
        if (kDown & KEY_L) { pauseTab_ = (pauseTab_ + 3) % 4; cursor_ = 0; act.navSfx = true; }
        if (kDown & KEY_R) { pauseTab_ = (pauseTab_ + 1) % 4; cursor_ = 0; act.navSfx = true; }
        if (touchDown && ty < 30) {
            int tab = tx / 80;
            if (tab >= 0 && tab < 4) { pauseTab_ = tab; cursor_ = 0; act.navSfx = true; }
        }
        if (kDown & (KEY_B | KEY_START)) {
            act.resumeGame = true;
            act.cancelSfx = true;
            state = AppState::Playing;
            return act;
        }

        if (pauseTab_ == 0) { // Upgrades grid (6x3 = 18 slots)
            if (kDown & KEY_DLEFT)  { cursor_ = (cursor_ + kNumUpgrades - 1) % kNumUpgrades; act.navSfx = true; }
            if (kDown & KEY_DRIGHT) { cursor_ = (cursor_ + 1) % kNumUpgrades; act.navSfx = true; }
            if (kDown & KEY_DUP)    { cursor_ = (cursor_ + kNumUpgrades - 6) % kNumUpgrades; act.navSfx = true; }
            if (kDown & KEY_DDOWN)  { cursor_ = (cursor_ + 6) % kNumUpgrades; act.navSfx = true; }
            if (touchDown && ty >= 34 && ty < 142 && tx >= 10 && tx < 310) {
                int col = (tx - 10) / 50;
                int row = (ty - 34) / 36;
                int idx = row * 6 + col;
                if (idx >= 0 && idx < kNumUpgrades) { cursor_ = idx; act.navSfx = true; }
            }
        } else if (pauseTab_ == 1) { // Attire (12 outfits + "Give Sybil Pants" toggle at [X])
            if (kDown & KEY_DUP)   { cursor_ = (cursor_ + kNumOutfits - 1) % kNumOutfits; act.navSfx = true; }
            if (kDown & KEY_DDOWN) { cursor_ = (cursor_ + 1) % kNumOutfits; act.navSfx = true; }
            if (kDown & KEY_X) {
                prog.pantsToggle ^= 1;
                act.equipOutfit = activeOutfit; // refresh mesh
                act.selectSfx = true;
            }
            if (kDown & KEY_A) {
                if (prog.hasOutfit(cursor_) || settings.sandboxAll) {
                    activeOutfit = cursor_;
                    act.equipOutfit = cursor_;
                    act.selectSfx = true;
                } else {
                    act.cancelSfx = true;
                }
            }
        } else if (pauseTab_ == 2) { // Notes (discovered only)
            int foundList[kMaxPauseNotes];
            int foundCnt = 0;
            for (int i = 0; i < notes.count() && foundCnt < kMaxPauseNotes; ++i) {
                if (NotesDB::isPlaced(i) && (prog.hasNote(i) || settings.sandboxAll)) foundList[foundCnt++] = i;
            }
            if (foundCnt > 0) {
                if (kDown & KEY_DUP)   { noteScroll_ = (noteScroll_ + foundCnt - 1) % foundCnt; act.navSfx = true; }
                if (kDown & KEY_DDOWN) { noteScroll_ = (noteScroll_ + 1) % foundCnt; act.navSfx = true; }
                if (noteScroll_ >= foundCnt) noteScroll_ = 0;
            }
            (void)foundList;
        } else if (pauseTab_ == 3) { // Options (11 items)
            constexpr int kOptCount = 11;
            if (kDown & KEY_DUP)   { cursor_ = (cursor_ + kOptCount - 1) % kOptCount; act.navSfx = true; }
            if (kDown & KEY_DDOWN) { cursor_ = (cursor_ + 1) % kOptCount; act.navSfx = true; }
            int dir = (kDown & KEY_DRIGHT) ? 1 : ((kDown & KEY_DLEFT) ? -1 : 0);
            if (dir != 0 || ((kDown & KEY_A) && cursor_ >= 3 && cursor_ <= 8)) {
                int s = (dir != 0) ? dir : 1;
                if (cursor_ == 0) settings.depthScale = std::clamp(settings.depthScale + s * 0.1f, 0.0f, 2.0f);
                if (cursor_ == 1) settings.bgmVol = std::clamp(settings.bgmVol + s * 0.1f, 0.0f, 1.0f);
                if (cursor_ == 2) settings.sfxVol = std::clamp(settings.sfxVol + s * 0.1f, 0.0f, 1.0f);
                if (cursor_ == 3) settings.camSensitivity = std::clamp(settings.camSensitivity + s * 0.15f, 0.5f, 2.0f);
                if (cursor_ == 4) settings.invertY = !settings.invertY;
                if (cursor_ == 5) settings.textureFilterCrisp = !settings.textureFilterCrisp;
                if (cursor_ == 6) settings.retroAnimFps = !settings.retroAnimFps;
                if (cursor_ == 7) settings.mapRevealAssist = !settings.mapRevealAssist;
                if (cursor_ == 8) settings.controlPreset = (uint8_t)((settings.controlPreset + (s > 0 ? 1 : 2)) % 3);
                act.settingsChanged = true;
                act.navSfx = true;
            }
            if (kDown & KEY_A) {
                if (cursor_ == 9) { act.saveNow = true; act.selectSfx = true; }
                if (cursor_ == 10) {
                    act.returnToTitle = true;
                    act.cancelSfx = true;
                    cursor_ = 0;
                    state = AppState::TitleScreen;
                }
            }
            if (kDown & KEY_X) {
                debugPage_ = DebugPage::Warning;
                act.navSfx = true;
            }
        }
        return act;
    }

    if (state == AppState::Ending) {
        if (kDown & (KEY_A | KEY_START)) {
            creditsScroll_ = 0.0f;
            act.selectSfx = true;
            state = AppState::Credits;
        }
        return act;
    }

    if (state == AppState::Credits) {
        creditsScroll_ += dt * ((kHeld & KEY_A) ? 60.0f : 22.0f);
        float maxScroll = float(kCreditsCount) * 20.0f + 260.0f;
        if (creditsScroll_ >= maxScroll || (kDown & (KEY_START | KEY_B))) {
            act.selectSfx = true;
            state = AppState::ThankYou;
        }
        return act;
    }

    if (state == AppState::ThankYou) {
        if (kDown & (KEY_A | KEY_START | KEY_B)) {
            act.returnToTitle = true;
            act.selectSfx = true;
            cursor_ = 0;
            state = AppState::TitleScreen;
        }
        return act;
    }

    return act;
}

void MenuSystem::drawTop(AppState state, const UiAtlas& ui, const BitmapFont& fontDisplay,
                         const BitmapFont& fontBody, const SettingsData& settings, float dt) {
    (void)dt;
    const float z = 1.0f;

    if (state == AppState::TitleScreen || state == AppState::FileSelect) {
        // Clean CovGarden title logo floating over Sybil spiritForm — zero debug clutter!
        C2D_DrawRectSolid(42.0f, 12.0f, z, 316.0f, 44.0f, C2D_Color32(14, 9, 24, 155));
        C2D_DrawRectSolid(74.0f, 52.0f, z, 252.0f, 1.0f, C2D_Color32(228, 192, 108, 220));
        fontDisplay.drawCentered("Pseudoregalia", 200.0f, 16.0f, z, 1.48f, C2D_Color32(252, 232, 168, 255));
        return;
    }

    if (state == AppState::Popup) {
        if (popup_.kind == ActorPopupEvent::Upgrade) {
            drawPanelBox(ui, 44.0f, 46.0f, 312.0f, 148.0f, z, 238);
            const char* title = upgradeIdToTitle(popup_.id, popup_.title);
            if (ui.loaded() && popup_.id < 30) {
                ui.drawSprite(upgradeIdToSprite(popup_.id), 176.0f, 56.0f, 48.0f, 48.0f, z);
            }
            fontDisplay.drawCentered(title, 200.0f, 106.0f, z, 1.05f, C2D_Color32(252, 226, 138, 255));

            // Dynamic control button text matching active preset
            const char* desc = "A newfound power awakens within you.";
            for (int i = 0; i < kNumUpgrades; ++i) {
                int idMap[18] = {0,1,2,3,4,5,6,8,9,11,12,20,25,26,24,22,23,21};
                if (idMap[i] == popup_.id) {
                    const char* btn = (popup_.id == 0 || popup_.id == 11) ? atkBtnName(settings.controlPreset)
                                    : ((popup_.id == 1 || popup_.id == 25) ? jumpBtnName(settings.controlPreset)
                                    : ((popup_.id == 2 || popup_.id == 3 || popup_.id == 4) ? slideBtnName(settings.controlPreset)
                                    : "[X]"));
                    std::snprintf(upgradeDescBuf_, sizeof(upgradeDescBuf_), kUpgrades[i].desc, btn);
                    desc = upgradeDescBuf_;
                    break;
                }
            }
            fontBody.drawWrapped(desc, 62.0f, 134.0f, 276.0f, z, 0.92f, C2D_Color32(238, 232, 250, 255), 3);
            fontBody.drawCentered("[A] Continue", 200.0f, 174.0f, z, 0.85f, C2D_Color32(205, 190, 230, 255));
        } else if (popup_.kind == ActorPopupEvent::HeartPiece) {
            drawPanelBox(ui, 82.0f, 58.0f, 236.0f, 124.0f, z, 238);
            UiSpriteId hs = (popup_.id == 1) ? UiSpriteId::HeartPiece1
                          : (popup_.id == 2 ? UiSpriteId::HeartPiece2 : UiSpriteId::HeartPieceFull);
            if (ui.loaded()) {
                ui.drawSprite(UiSpriteId::HeartPieceBack, 176.0f, 70.0f, 48.0f, 48.0f, z);
                ui.drawSprite(hs, 176.0f, 70.0f, 48.0f, 48.0f, z);
            }
            fontDisplay.drawCentered(popup_.id == 0 ? "Health Increased!" : "Heart Piece!", 200.0f, 122.0f, z, 1.0f, C2D_Color32(255, 165, 195, 255));
            fontBody.drawCentered("[A] Continue", 200.0f, 158.0f, z, 0.85f, C2D_Color32(215, 200, 235, 255));
        } else if (popup_.kind == ActorPopupEvent::Dialogue || popup_.kind == ActorPopupEvent::Note) {
            drawPanelBox(ui, 26.0f, 118.0f, 348.0f, 108.0f, z, 240);
            fontDisplay.drawText(popup_.title, 40.0f, 124.0f, z, 0.82f, C2D_Color32(250, 224, 140, 255));
            fontBody.drawWrapped(popup_.body, 40.0f, 148.0f, 320.0f, z, 0.90f, C2D_Color32(242, 236, 252, 255), 5);
            fontBody.drawText("[A]", 344.0f, 204.0f, z, 0.82f, C2D_Color32(212, 185, 125, 255));
        }
        return;
    }

    if (state == AppState::PauseMenu && pauseTab_ == 1) {
        // Leave top screen clear for live 3D rotating Sybil attire preview + outfit name plaque!
        drawPanelBox(ui, 92.0f, 192.0f, 216.0f, 34.0f, z, 200);
        fontDisplay.drawCentered(outfitName(cursor_), 200.0f, 196.0f, z, 0.95f, C2D_Color32(252, 232, 168, 255));
        return;
    }

    if (state == AppState::Ending) {
        C2D_DrawRectSolid(0.0f, 0.0f, z, 400.0f, 240.0f, C2D_Color32(14, 10, 24, 242));
        drawPanelBox(ui, 22.0f, 28.0f, 356.0f, 184.0f, z, 220);
        fontDisplay.drawCentered("Castle Sansa Awakens", 200.0f, 48.0f, z, 1.15f, C2D_Color32(252, 224, 138, 255));
        fontBody.drawWrapped("The Princess has been freed from her endless dream.\nSybil steps forward into the waking dawn.",
                             52.0f, 98.0f, 296.0f, z, 1.0f, C2D_Color32(236, 228, 248, 255), 4);
        fontBody.drawCentered("Press [A] to continue", 200.0f, 178.0f, z, 0.90f, C2D_Color32(195, 182, 222, 255));
        return;
    }

    if (state == AppState::Credits) {
        C2D_DrawRectSolid(0.0f, 0.0f, z, 400.0f, 240.0f, C2D_Color32(10, 7, 18, 255));
        float baseY = 240.0f - creditsScroll_;
        for (int i = 0; i < kCreditsCount; ++i) {
            float y = baseY + i * 20.0f;
            if (y < -28.0f || y > 248.0f) continue;
            bool isHdr = (i == 0 || i == 4 || i == 17);
            if (isHdr) {
                fontDisplay.drawCentered(kCreditsLines[i], 200.0f, y, z, i == 0 ? 1.35f : 0.85f, C2D_Color32(252, 224, 138, 255));
            } else if (kCreditsLines[i][0] != '\0') {
                fontBody.drawCentered(kCreditsLines[i], 200.0f, y, z, 0.94f, C2D_Color32(232, 226, 248, 255));
            }
        }
        return;
    }

    if (state == AppState::ThankYou) {
        C2D_DrawRectSolid(0.0f, 0.0f, z, 400.0f, 240.0f, C2D_Color32(12, 9, 22, 255));
        drawPanelBox(ui, 36.0f, 24.0f, 328.0f, 192.0f, z, 232);
        fontDisplay.drawCentered("Thank You for Playing", 200.0f, 40.0f, z, 1.08f, C2D_Color32(252, 224, 138, 255));
        int hrs = int(endTimeSec_) / 3600;
        int mins = (int(endTimeSec_) % 3600) / 60;
        int secs = int(endTimeSec_) % 60;
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "Clear Time:  %02d:%02d:%02d\nUpgrades:    %d / 18\nMajor Keys:  %d / 5\nNotes Found: %d / %d",
                      hrs, mins, secs, endUpgrades_, endKeys_, endNotes_, endNotesTotal_);
        fontBody.drawText(buf, 118.0f, 92.0f, z, 1.05f, C2D_Color32(240, 234, 252, 255));
        fontBody.drawCentered("Press [A] for Title Screen", 200.0f, 184.0f, z, 0.88f, C2D_Color32(205, 192, 232, 255));
    }
}

void MenuSystem::drawBottom(AppState state, const UiAtlas& ui, const BitmapFont& fontDisplay,
                            const BitmapFont& fontBody, const GameProgression& prog,
                            const SettingsData& settings, const NotesDB& notes, int activeOutfit) {
    const float z = 0.5f;

    if (state == AppState::TitleScreen) {
        fontDisplay.drawCentered("Main Menu", 160.0f, 24.0f, z, 1.05f, C2D_Color32(242, 222, 165, 255));
        const char* opts[3] = {"Start Game", "Options", "Quit"};
        for (int i = 0; i < 3; ++i) {
            bool sel = (cursor_ == i);
            float y = 72.0f + i * 46.0f;
            drawPanelBox(ui, 60.0f, y, 200.0f, 36.0f, z, sel ? 245 : 205);
            if (ui.loaded() && sel) {
                ui.drawSprite(UiSpriteId::TabButtonHover, 76.0f, y + 26.0f, 168.0f, 10.0f, z);
            }
            fontDisplay.drawCentered(opts[i], 160.0f, y + 6.0f, z, 0.92f,
                                     sel ? C2D_Color32(255, 238, 178, 255) : C2D_Color32(228, 220, 242, 255));
        }
        if (titleNotice_[0] != '\0') {
            fontBody.drawCentered(titleNotice_, 160.0f, 214.0f, z, 0.86f, C2D_Color32(255, 150, 165, 255));
        }
        return;
    }

    if (state == AppState::FileSelect) {
        fontDisplay.drawCentered("Select File", 160.0f, 8.0f, z, 0.92f, C2D_Color32(248, 226, 162, 255));
        for (int i = 0; i < 3; ++i) {
            bool sel = (cursor_ == i);
            float y = 38.0f + i * 56.0f;
            drawPanelBox(ui, 14.0f, y, 292.0f, 48.0f, z, sel ? 245 : 195);
            if (sel) C2D_DrawRectSolid(16.0f, y + 2.0f, z, 4.0f, 44.0f, C2D_Color32(250, 212, 102, 255));
            char line[96];
            if (slots_[i].used) {
                int mins = int(slots_[i].playTimeSec) / 60;
                int secs = int(slots_[i].playTimeSec) % 60;
                int keys = slots_[i].prog.majorKeyCount();
                std::snprintf(line, sizeof(line), "File %d - %s", i + 1, ZoneManager::zoneDisplayName(slots_[i].zoneIdx));
                fontBody.drawText(line, 26.0f, y + 6.0f, z, 0.92f, C2D_Color32(252, 234, 178, 255));
                std::snprintf(line, sizeof(line), "%d.%d Hearts  Keys:%d/5  %02d:%02d%s",
                              slots_[i].prog.health / 2, (slots_[i].prog.health & 1) ? 5 : 0,
                              keys, mins, secs, slots_[i].bossPrincessDefeated ? " [CLEAR]" : "");
                fontBody.drawText(line, 26.0f, y + 26.0f, z, 0.85f, C2D_Color32(226, 220, 244, 255));
            } else if (slotDamaged_[i]) {
                std::snprintf(line, sizeof(line), "File %d - Damaged Save", i + 1);
                fontBody.drawText(line, 26.0f, y + 6.0f, z, 0.92f, C2D_Color32(255, 150, 165, 255));
                fontBody.drawText("Cannot be read. [X] Erase to reuse.", 26.0f, y + 26.0f, z, 0.85f, C2D_Color32(226, 220, 244, 255));
            } else {
                std::snprintf(line, sizeof(line), "File %d - New Game", i + 1);
                fontBody.drawText(line, 26.0f, y + 16.0f, z, 0.95f, C2D_Color32(195, 185, 220, 255));
            }
        }
        if (eraseConfirmSlot_ >= 0) {
            drawPanelBox(ui, 36.0f, 80.0f, 248.0f, 76.0f, z + 0.1f, 250);
            char msg[48];
            std::snprintf(msg, sizeof(msg), "Erase File %d?", eraseConfirmSlot_ + 1);
            fontDisplay.drawCentered(msg, 160.0f, 92.0f, z + 0.1f, 0.95f, C2D_Color32(255, 150, 165, 255));
            fontBody.drawCentered("[A] Confirm    [B] Cancel", 160.0f, 126.0f, z + 0.1f, 0.90f, C2D_Color32(242, 236, 252, 255));
        } else {
            fontBody.drawCentered("[A] Play   [X] Erase   [B] Back", 160.0f, 214.0f, z, 0.86f, C2D_Color32(205, 195, 230, 255));
        }
        return;
    }

    if (state == AppState::PauseMenu) {
        if (ui.loaded()) ui.drawSprite(UiSpriteId::UiPauseTop, 0.0f, 0.0f, 320.0f, 28.0f, z);
        const char* tabs[4] = {"UPGRADES", "ATTIRE", "NOTES", "OPTIONS"};
        for (int i = 0; i < 4; ++i) {
            bool active = (pauseTab_ == i);
            C2D_DrawRectSolid(i * 80.0f + 1.0f, 1.0f, z, 78.0f, 26.0f, C2D_Color32(28, 20, 44, active ? 245 : 190));
            if (active && ui.loaded()) ui.drawSprite(UiSpriteId::TabButtonHover, i * 80.0f + 4.0f, 19.0f, 72.0f, 8.0f, z);
            fontBody.drawCentered(tabs[i], i * 80.0f + 40.0f, 6.0f, z, 0.84f,
                                  active ? C2D_Color32(252, 230, 160, 255) : C2D_Color32(195, 185, 220, 255));
        }

        if (debugPage_ == DebugPage::Warning) {
            drawPanelBox(ui, 10.0f, 34.0f, 300.0f, 174.0f, z, 232);
            fontDisplay.drawCentered("Warning: Debug Menu", 160.0f, 42.0f, z, 0.86f, C2D_Color32(255, 150, 165, 255));
            fontBody.drawWrapped("These options are for testing and can spoil or break your progress.\n"
                                 "Sandbox unlocks every ability and outfit, also in new games. Warp skips parts of the story.\n"
                                 "Once you save, this cannot be undone, even if you turn Sandbox off. Use a spare file.",
                                 22.0f, 70.0f, 276.0f, z, 0.84f, C2D_Color32(238, 232, 252, 255), 9);
            fontBody.drawCentered("[A] I understand   [B] Back", 160.0f, 216.0f, z, 0.84f, C2D_Color32(228, 215, 170, 255));
        } else if (debugPage_ == DebugPage::Menu) {
            fontBody.drawCentered("Saving makes these changes permanent!", 160.0f, 31.0f, z, 0.82f, C2D_Color32(255, 150, 165, 255));
            for (int i = 0; i < kDebugRows; ++i) {
                float y = 48.0f + i * 16.5f;
                char line[48];
                if (i == 0) std::snprintf(line, sizeof(line), "Sandbox (unlock all):  < %s >", settings.sandboxAll ? "ON" : "OFF");
                else std::snprintf(line, sizeof(line), "Warp: %s", ZoneManager::zoneDisplayName(i - 1));
                if (cursor_ == i) C2D_DrawRectSolid(12.0f, y, z, 296.0f, 16.0f, C2D_Color32(105, 66, 155, 240));
                bool enabled = (i == 0 || inGame_);
                fontBody.drawText(line, 20.0f, y + 1.0f, z, 0.80f,
                                  enabled ? C2D_Color32(246, 238, 255, 255) : C2D_Color32(130, 120, 155, 255));
            }
            fontBody.drawCentered(inGame_ ? "[A] Select   [B] Back" : "Warp needs a loaded game   [B] Back",
                                  160.0f, 220.0f, z, 0.78f, C2D_Color32(215, 198, 155, 255));
        } else if (pauseTab_ == 0) {
            for (int i = 0; i < kNumUpgrades; ++i) {
                int col = i % 6, row = i / 6;
                float x = 10.0f + col * 50.0f;
                float y = 34.0f + row * 36.0f;
                bool has = prog.has(kUpgrades[i].bit);
                bool sel = (cursor_ == i);
                C2D_DrawRectSolid(x + 2.0f, y, z, 44.0f, 32.0f,
                                  sel ? C2D_Color32(110, 68, 160, 230) : C2D_Color32(26, 18, 40, 200));
                if (ui.loaded()) {
                    ui.drawSprite(kUpgrades[i].icon, x + 10.0f, y + 2.0f, 28.0f, 28.0f, z,
                                  has ? 0xFFFFFFFFu : C2D_Color32(42, 34, 54, 150), has ? 0.0f : 0.78f);
                }
            }
            drawPanelBox(ui, 10.0f, 146.0f, 300.0f, 62.0f, z, 224);
            const UpgradeUiMeta& sel = kUpgrades[cursor_];
            bool has = prog.has(sel.bit);
            fontDisplay.drawText(has ? sel.name : "???", 22.0f, 152.0f, z, 0.78f,
                                 has ? C2D_Color32(252, 226, 145, 255) : C2D_Color32(150, 140, 175, 255));
            if (has) {
                const char* btn = (sel.bit == Ability::DreamBreaker || sel.bit == Ability::Strikebreak) ? atkBtnName(settings.controlPreset)
                                : ((sel.bit == Ability::SunGreaves || sel.bit == Ability::AerialFinesse) ? jumpBtnName(settings.controlPreset)
                                : ((sel.bit == Ability::Slide || sel.bit == Ability::Sunsetter || sel.bit == Ability::ClingGem) ? slideBtnName(settings.controlPreset) : "[X]"));
                char desc[160];
                std::snprintf(desc, sizeof(desc), sel.desc, btn);
                fontBody.drawWrapped(desc, 22.0f, 173.0f, 276.0f, z, 0.82f, C2D_Color32(236, 230, 250, 255), 2);
            } else {
                fontBody.drawText("Not yet discovered.", 22.0f, 175.0f, z, 0.84f, C2D_Color32(160, 150, 185, 255));
            }
            fontBody.drawCentered("[L/R] Tabs   [B] Resume", 160.0f, 216.0f, z, 0.82f, C2D_Color32(200, 190, 225, 255));
        } else if (pauseTab_ == 1) {
            for (int i = 0; i < kNumOutfits; ++i) {
                int col = i / 6, row = i % 6;
                float x = 10.0f + col * 155.0f;
                float y = 34.0f + row * 28.0f;
                bool unlocked = prog.hasOutfit(i) || settings.sandboxAll;
                if (cursor_ == i) C2D_DrawRectSolid(x, y, z, 148.0f, 24.0f, C2D_Color32(105, 66, 155, 240));
                char buf[36];
                std::snprintf(buf, sizeof(buf), "%s%s", (activeOutfit == i) ? "* " : "  ", unlocked ? kOutfitNames[i] : "Locked");
                fontBody.drawText(buf, x + 6.0f, y + 4.0f, z, 0.88f,
                                  unlocked ? C2D_Color32(246, 238, 255, 255) : C2D_Color32(130, 120, 155, 255));
            }
            char pbuf[48];
            std::snprintf(pbuf, sizeof(pbuf), "[A] Equip  [X] Pants:%s  [B] Back", prog.pantsToggle ? "ON" : "OFF");
            fontBody.drawCentered(pbuf, 160.0f, 214.0f, z, 0.84f, C2D_Color32(228, 215, 170, 255));
        } else if (pauseTab_ == 2) {
            int foundList[kMaxPauseNotes];
            int foundCnt = 0;
            for (int i = 0; i < notes.count() && foundCnt < kMaxPauseNotes; ++i) {
                if (NotesDB::isPlaced(i) && (prog.hasNote(i) || settings.sandboxAll)) foundList[foundCnt++] = i;
            }
            drawPanelBox(ui, 10.0f, 34.0f, 300.0f, 174.0f, z, 226);
            if (foundCnt > 0) {
                if (noteScroll_ >= foundCnt) noteScroll_ = 0;
                const LoreNote& n = notes.get(foundList[noteScroll_]);
                char hdr[64];
                std::snprintf(hdr, sizeof(hdr), "Note %d/%d  (%d/%d found)", noteScroll_ + 1, foundCnt, foundCnt, notes.placedCount());
                fontDisplay.drawCentered(hdr, 160.0f, 41.0f, z, 0.72f, C2D_Color32(252, 226, 145, 255));
                fontBody.drawWrapped(n.text, 22.0f, 66.0f, 276.0f, z, 0.84f, C2D_Color32(238, 232, 252, 255), 9);
            } else {
                fontBody.drawCentered("No notes discovered yet.", 160.0f, 108.0f, z, 0.94f, C2D_Color32(180, 170, 205, 255));
            }
            fontBody.drawCentered("[U/D] Note   [L/R] Tabs   [B] Resume", 160.0f, 216.0f, z, 0.82f, C2D_Color32(200, 190, 225, 255));
        } else if (pauseTab_ == 3) {
            constexpr int kOptCount = 11;
            const char* presetLbl = (settings.controlPreset == 0) ? "Standard"
                                  : (settings.controlPreset == 1 ? "Swap B/Y" : "L-Slide");
            char lines[kOptCount][48];
            std::snprintf(lines[0], 48, "3D Depth Scale:   < %.1f >", settings.depthScale);
            std::snprintf(lines[1], 48, "BGM Volume:       < %d%% >", int(settings.bgmVol * 100.0f + 0.5f));
            std::snprintf(lines[2], 48, "SFX Volume:       < %d%% >", int(settings.sfxVol * 100.0f + 0.5f));
            std::snprintf(lines[3], 48, "Cam Sensitivity:  < %.2f >", settings.camSensitivity);
            std::snprintf(lines[4], 48, "Invert Look Y:    < %s >", settings.invertY ? "ON" : "OFF");
            std::snprintf(lines[5], 48, "Crisp Textures:   < %s >", settings.textureFilterCrisp ? "NEAR" : "LIN");
            std::snprintf(lines[6], 48, "Retro 15Hz Anim:  < %s >", settings.retroAnimFps ? "ON" : "OFF");
            std::snprintf(lines[7], 48, "Map Reveal:       < %s >", settings.mapRevealAssist ? "ON" : "OFF");
            std::snprintf(lines[8], 48, "Control Preset:   < %s >", presetLbl);
            std::snprintf(lines[9], 48, "Save Game Now");
            std::snprintf(lines[10], 48, "Return to Title Screen");
            for (int i = 0; i < kOptCount; ++i) {
                float y = 31.0f + i * 17.0f;
                if (cursor_ == i) C2D_DrawRectSolid(12.0f, y, z, 296.0f, 16.0f, C2D_Color32(105, 66, 155, 240));
                fontBody.drawText(lines[i], 20.0f, y + 1.0f, z, 0.80f, C2D_Color32(246, 238, 255, 255));
            }
            char sbuf[48];
            std::snprintf(sbuf, sizeof(sbuf), "[X] Debug Menu   [B] Resume");
            fontBody.drawCentered(sbuf, 160.0f, 220.0f, z, 0.78f, C2D_Color32(215, 198, 155, 255));
        }
        return;
    }

    if (state == AppState::Popup) {
        drawPanelBox(ui, 32.0f, 84.0f, 256.0f, 72.0f, z, 232);
        const char* hdr = (popup_.kind == ActorPopupEvent::Upgrade) ? "Upgrade Acquired"
                        : (popup_.kind == ActorPopupEvent::HeartPiece ? "Heart Piece"
                        : (popup_.kind == ActorPopupEvent::Note ? "Lore Note" : "Dialogue"));
        fontDisplay.drawCentered(hdr, 160.0f, 94.0f, z, 0.86f, C2D_Color32(252, 226, 145, 255));
        fontBody.drawCentered("[A] or Tap Screen to Continue", 160.0f, 128.0f, z, 0.90f, C2D_Color32(236, 230, 252, 255));
    } else if (state == AppState::Credits) {
        fontBody.drawCentered("Hold [A] Fast Forward  |  [Start] Skip", 160.0f, 112.0f, z, 0.88f, C2D_Color32(210, 200, 235, 255));
    } else if (state == AppState::ThankYou) {
        fontBody.drawCentered("Press [A] to return to Title", 160.0f, 112.0f, z, 0.90f, C2D_Color32(220, 208, 245, 255));
    }
}
