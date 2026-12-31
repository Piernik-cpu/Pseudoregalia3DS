#include <3ds.h>
#include <citro3d.h>
#include <citro2d.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <malloc.h>

#include "zone_arena.h"
#include "tex_cache.h"
#include "zone_manager.h"
#include "skel.h"
#include "prop_mesh.h"
#include "vfx.h"
#include "player.h"
#include "camera.h"
#include "audio.h"
#include "renderer.h"
#include "progression.h"
#include "actors.h"
#include "enemies.h"
#include "boss.h"
#include "save_system.h"
#include "notes.h"
#include "ui_atlas.h"
#include "menus.h"
#include "ui_hud.h"
#include "map_ui.h"
#include "o3ds_logger.h"
#include "o3ds_remote.h"
#include "asset_path.h"

namespace {
constexpr u32 kDisplayTransferFlags565 =
    GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
    GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |
    GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) |
    GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);

constexpr float kBaseMaxIOD = 0.08f;
constexpr float kNearZ      = 0.18f;
constexpr float kScreenDist = 4.2f;

constexpr const char* kSybilAnimFiles[(int)PlayerAnimState::Count] = {
    "anim/sybil_idle.p3an",
    "anim/sybil_run.p3an",
    "anim/sybil_jump.p3an",
    "anim/sybil_fall.p3an",
    "anim/sybil_slide.p3an",
    "anim/sybil_longjump.p3an",
    "anim/sybil_backflip.p3an",
    "anim/sybil_highjump.p3an",
    "anim/sybil_crouch.p3an",
    "anim/sybil_plunge.p3an",
    "anim/sybil_wallkick.p3an",
    "anim/sybil_wallride_l.p3an",
    "anim/sybil_wallride_r.p3an",
    "anim/sybil_atk1.p3an",
    "anim/sybil_atk2.p3an",
    "anim/sybil_atk3.p3an",
    "anim/sybil_throw.p3an",
    "anim/sybil_heal.p3an",
    "anim/sybil_sit.p3an",
    "anim/sybil_land.p3an",
    "anim/sybil_hardland.p3an",
    "anim/sybil_polegrab.p3an",
    "anim/sybil_poleclimb.p3an",
    "anim/sybil_poledescend.p3an",
    "anim/sybil_poleperch.p3an",
    "anim/sybil_ledgegrab.p3an",
    "anim/sybil_ledgejump.p3an",
    "anim/sybil_bunnyhop.p3an",
    "anim/sybil_dropatk.p3an",
    "anim/sybil_atk_gl1.p3an",
    "anim/sybil_atk_gl2.p3an",
    "anim/sybil_guard.p3an",
    "anim/sybil_flinch.p3an",
    "anim/sybil_knockback.p3an",
};

constexpr int kCstickDeadZone = 20;
constexpr float kCstickRange = 146.0f;
constexpr uint64_t kExitNoticeDelayNs = 500000000ULL; // show "Saving log..." only if closing takes longer

void prepareC2D(bool hasDepth) {
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_AlphaTest(false, GPU_GREATER, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    C2D_Prepare();
    if (!hasDepth) {
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    }
}

bool isLoopingAnim(PlayerAnimState st) {
    switch (st) {
        case PlayerAnimState::Idle:
        case PlayerAnimState::Run:
        case PlayerAnimState::Fall:
        case PlayerAnimState::Heal:
        case PlayerAnimState::Sit:
        case PlayerAnimState::WallRideL:
        case PlayerAnimState::WallRideR:
        case PlayerAnimState::PoleClimb:
            return true;
        default:
            return false;
    }
}

const char* animName(PlayerAnimState s) {
    switch (s) {
        case PlayerAnimState::Idle:        return "Idle";
        case PlayerAnimState::Run:         return "Run";
        case PlayerAnimState::Jump:        return "Jump";
        case PlayerAnimState::Fall:        return "Fall";
        case PlayerAnimState::Slide:       return "Slide";
        case PlayerAnimState::LongJump:    return "LongJump";
        case PlayerAnimState::BackFlip:    return "BackFlip";
        case PlayerAnimState::HighJump:    return "HighJump";
        case PlayerAnimState::Crouch:      return "Crouch";
        case PlayerAnimState::Plunge:      return "Plunge";
        case PlayerAnimState::WallKick:    return "WallKick";
        case PlayerAnimState::WallRideL:   return "WallRideL";
        case PlayerAnimState::WallRideR:   return "WallRideR";
        case PlayerAnimState::Atk1:        return "Atk1";
        case PlayerAnimState::Atk2:        return "Atk2";
        case PlayerAnimState::Atk3:        return "Atk3";
        case PlayerAnimState::Throw:       return "Throw";
        case PlayerAnimState::Heal:        return "Heal";
        case PlayerAnimState::Sit:         return "Sit";
        case PlayerAnimState::Land:        return "Land";
        case PlayerAnimState::HardLand:    return "HardLand";
        case PlayerAnimState::PoleGrab:    return "PoleGrab";
        case PlayerAnimState::PoleClimb:   return "PoleClimb";
        case PlayerAnimState::PoleDescend: return "PoleDescend";
        case PlayerAnimState::PolePerch:   return "PolePerch";
        case PlayerAnimState::LedgeGrab:   return "LedgeGrab";
        case PlayerAnimState::LedgeJump:   return "LedgeJump";
        case PlayerAnimState::Bunnyhop:    return "Bunnyhop";
        case PlayerAnimState::DropAtk:     return "DropAtk";
        case PlayerAnimState::AtkGL1:      return "AtkGL1";
        case PlayerAnimState::AtkGL2:      return "AtkGL2";
        case PlayerAnimState::Guard:       return "Guard";
        case PlayerAnimState::Flinch:      return "Flinch";
        case PlayerAnimState::KnockBack:   return "KnockBack";
        default:                           return "?";
    }
}

// C3D_FrameSync() only waits for vblank. C3D_FrameBegin() also waits until the GPU finished the last frame.
void waitGpuIdle() {
    if (C3D_FrameBegin(0)) C3D_FrameEnd(0);
}

bool loadSybilOutfit(SkelMesh& sybil, TexCache& texCache, int outfitIdx, uint8_t pantsToggle) {
    waitGpuIdle(); // sybil.load() frees the vertex buffers the last frame was drawn from
    texCache.unpinAll();
    // "Give Sybil Pants" visibly equips Big Pants mesh (outfit_4) when Basic Vest (0) is selected
    int meshIdx = (pantsToggle != 0 && outfitIdx == 0) ? 4 : std::clamp(outfitIdx, 0, 11);
    char opath[64];
    std::snprintf(opath, sizeof(opath), "skel/outfit_%d.p3sk", meshIdx);
    bool ok = sybil.load(opath);
    if (ok) sybil.preloadTextures(texCache, true);
    return ok;
}

void playMenuSfx(AudioSystem& audio, const MenuAction& mact) {
    if (mact.navSfx)         { audio.playSFX(SfxId::UiNav, 0.55f);       O3dsRemote::instance().recordSfxEvent(1u << 14); }
    if (mact.selectSfx)      { audio.playSFX(SfxId::UiSelect, 0.70f);    O3dsRemote::instance().recordSfxEvent(1u << 15); }
    if (mact.cancelSfx)      audio.playSFX(SfxId::UiCancel, 0.65f);
    if (mact.deleteSfx)      audio.playSFX(SfxId::DeleteSave, 0.80f);
    if (mact.startGameSfx)   { audio.playSFX(SfxId::StartGame, 0.85f);   O3dsRemote::instance().recordSfxEvent(1u << 16); }
    if (mact.dialogueEndSfx) audio.playSFX(SfxId::DialogueEnd, 0.65f);
}

int countBits(uint32_t mask) {
    int c = 0;
    while (mask) { c += (int)(mask & 1u); mask >>= 1; }
    return c;
}

int countFoundNotes(const GameProgression& prog, int total) {
    int c = 0;
    for (int i = 0; i < total; ++i) {
        if (prog.hasNote(i) && NotesDB::isPlaced(i)) ++c;
    }
    return c;
}

void drawSetupText(C2D_Font font, C2D_TextBuf buf, const char* str,
                   float x, float y, float z, float sx, float sy, u32 col) {
    C2D_Text txt;
    if (font) C2D_TextFontParse(&txt, font, buf, str);
    else C2D_TextParse(&txt, buf, str);
    C2D_TextOptimize(&txt);
    C2D_DrawText(&txt, C2D_WithColor, x, y, z, sx, sy, col);
}

void drawSetupCentered(C2D_Font font, C2D_TextBuf buf, const char* str,
                       float cx, float y, float z, float sx, float sy, u32 col) {
    C2D_Text txt;
    if (font) C2D_TextFontParse(&txt, font, buf, str);
    else C2D_TextParse(&txt, buf, str);
    C2D_TextOptimize(&txt);
    float w = 0.0f, h = 0.0f;
    C2D_TextGetDimensions(&txt, sx, sy, &w, &h);
    C2D_DrawText(&txt, C2D_WithColor, cx - w * 0.5f, y, z, sx, sy, col);
}

struct CpuSpeedInfo {
    bool isNew3DS = false;
    Result sysmRc = 0; // access to ptm:sysm (declared in the RSF)
    Result setRc = 0;
};

// New 3DS family only: 804 MHz clock and L2 cache. An Old 3DS is left untouched.
CpuSpeedInfo enableNew3DSSpeed() {
    CpuSpeedInfo info;
    if (R_FAILED(APT_CheckNew3DS(&info.isNew3DS)) || !info.isNew3DS) return info;
    osSetSpeedupEnable(true); // libctru also restores it after HOME and sleep, but reports no error
    info.sysmRc = ptmSysmInit();
    if (R_SUCCEEDED(info.sysmRc)) {
        info.setRc = PTMSYSM_ConfigureNew3DSCPU(3);
        ptmSysmExit();
    }
    return info;
}

void readAppVersion(Result romfsRc, char* out, size_t cap) {
    std::snprintf(out, cap, "%s", AssetPath::kAssetPackVersion);
    if (R_FAILED(romfsRc)) return;
    FILE* vf = std::fopen("romfs:/version.txt", "rb");
    if (!vf) return;
    char tmp[64]{};
    size_t n = std::fread(tmp, 1, sizeof(tmp) - 1, vf);
    std::fclose(vf);
    tmp[n] = '\0';
    for (size_t i = 0; i < n; ++i) {
        if (tmp[i] == '\r' || tmp[i] == '\n') { tmp[i] = '\0'; break; }
    }
    if (tmp[0] != '\0') std::snprintf(out, cap, "%s", tmp);
}

void drawSetupTop(C2D_Font font, C2D_TextBuf buf, const char* appVer) {
    const u32 bg      = C2D_Color32(0x14, 0x0E, 0x22, 0xFF);
    const u32 panel   = C2D_Color32(0x1F, 0x16, 0x36, 0xFF);
    const u32 gold    = C2D_Color32(0xD7, 0xB2, 0x5C, 0xFF);
    const u32 cream   = C2D_Color32(0xF6, 0xEC, 0xCF, 0xFF);
    const u32 sub     = C2D_Color32(0xC8, 0xC0, 0xDF, 0xFF);
    const u32 okCol   = C2D_Color32(0x5B, 0xDF, 0x8A, 0xFF);
    const u32 warnCol = C2D_Color32(0xF2, 0xB8, 0x4B, 0xFF);
    const u32 errCol  = C2D_Color32(0xEF, 0x62, 0x6C, 0xFF);

    C2D_DrawRectSolid(0, 0, 0.0f, 400, 240, bg);
    C2D_DrawRectSolid(10, 10, 0.1f, 380, 220, gold);
    C2D_DrawRectSolid(12, 12, 0.2f, 376, 216, panel);

    drawSetupCentered(font, buf, "Pseudoregalia 3DS - Setup Required", 200.0f, 20.0f, 0.5f, 0.54f, 0.54f, gold);
    char verLine[64];
    std::snprintf(verLine, sizeof(verLine), "Build v%s  |  Clean-Room Engine (No Game Files)", appVer);
    drawSetupCentered(font, buf, verLine, 200.0f, 42.0f, 0.5f, 0.34f, 0.34f, sub);
    C2D_DrawRectSolid(24, 58, 0.3f, 352, 1, C2D_Color32(0x58, 0x44, 0x80, 0xFF));

    AssetStatus st = AssetPath::status();
    bool dirOk = (st != AssetStatus::MissingDir);
    bool manOk = (st == AssetStatus::Ok);
    bool dspOk = AssetPath::hasDspFirm();

    auto drawRow = [&](float y, const char* badge, u32 badgeCol, const char* label, const char* detail) {
        C2D_DrawRectSolid(24, y, 0.3f, 352, 46, C2D_Color32(0x16, 0x10, 0x28, 0xFF));
        C2D_DrawRectSolid(24, y, 0.35f, 4, 46, badgeCol);
        drawSetupText(font, buf, badge, 34.0f, y + 6.0f, 0.5f, 0.40f, 0.40f, badgeCol);
        drawSetupText(font, buf, label, 120.0f, y + 6.0f, 0.5f, 0.40f, 0.40f, cream);
        drawSetupText(font, buf, detail, 34.0f, y + 25.0f, 0.5f, 0.34f, 0.34f, sub);
    };

    drawRow(66.0f,
            dirOk ? "[OK]" : "[MISSING]",
            dirOk ? okCol : errCol,
            "Assets Folder",
            dirOk ? "sdmc:/3ds/Pseudoregalia3DS/assets/" : "Missing: sdmc:/3ds/Pseudoregalia3DS/assets/");

    const char* manBadge = manOk ? "[OK]"
                         : (st == AssetStatus::VersionMismatch ? "[OUTDATED]"
                         : (st == AssetStatus::IncompletePack ? "[INCOMPLETE]" : "[MISSING]"));
    u32 manCol = manOk ? okCol : (st == AssetStatus::VersionMismatch ? warnCol : errCol);
    char manDetail[96];
    if (st == AssetStatus::VersionMismatch) {
        std::snprintf(manDetail, sizeof(manDetail), "Pack v%s != app v%s (rebuild assets)",
                      AssetPath::manifestVersion()[0] ? AssetPath::manifestVersion() : "?",
                      AssetPath::expectedVersion());
    } else if (st == AssetStatus::IncompletePack) {
        std::snprintf(manDetail, sizeof(manDetail), "Missing/bad: %s", AssetPath::missingFile());
    } else if (st == AssetStatus::MissingManifest) {
        std::snprintf(manDetail, sizeof(manDetail), "%s", AssetPath::manifestDetail());
    } else if (st == AssetStatus::MissingDir) {
        std::snprintf(manDetail, sizeof(manDetail), "Run Asset Builder to generate assets + manifest.bin");
    } else {
        std::snprintf(manDetail, sizeof(manDetail), "manifest.bin v%s verified", AssetPath::manifestVersion());
    }
    drawRow(119.0f, manBadge, manCol, "Asset Pack Manifest", manDetail);

    drawRow(172.0f,
            dspOk ? "[OK]" : "[MISSING]",
            dspOk ? okCol : warnCol,
            "Audio DSP Firmware",
            dspOk ? "sdmc:/3ds/dspfirm.cdc found" : "L+Down+SELECT -> Misc -> Dump DSP firmware");
}

void drawSetupBottom(C2D_Font font, C2D_TextBuf buf) {
    const u32 bg    = C2D_Color32(0x14, 0x0E, 0x22, 0xFF);
    const u32 panel = C2D_Color32(0x1F, 0x16, 0x36, 0xFF);
    const u32 gold  = C2D_Color32(0xD7, 0xB2, 0x5C, 0xFF);
    const u32 cream = C2D_Color32(0xF6, 0xEC, 0xCF, 0xFF);
    const u32 sub   = C2D_Color32(0xC8, 0xC0, 0xDF, 0xFF);

    C2D_DrawRectSolid(0, 0, 0.0f, 320, 240, bg);
    C2D_DrawRectSolid(8, 8, 0.1f, 304, 168, gold);
    C2D_DrawRectSolid(10, 10, 0.2f, 300, 164, panel);

    drawSetupCentered(font, buf, "How to Install Game Assets", 160.0f, 16.0f, 0.5f, 0.46f, 0.46f, gold);
    drawSetupText(font, buf, "1. Own Pseudoregalia on Steam (no game", 18.0f, 40.0f, 0.5f, 0.36f, 0.36f, cream);
    drawSetupText(font, buf, "   files are included in this CIA/3DSX).", 18.0f, 54.0f, 0.5f, 0.36f, 0.36f, sub);
    drawSetupText(font, buf, "2. Download Pseudoregalia3DS-AssetBuilder:", 18.0f, 74.0f, 0.5f, 0.36f, 0.36f, cream);
    drawSetupText(font, buf, "   github.com/Piernik-cpu/Pseudoregalia3DS", 18.0f, 88.0f, 0.5f, 0.33f, 0.33f, gold);
    drawSetupText(font, buf, "3. Run it (auto-detect or drag-and-drop", 18.0f, 108.0f, 0.5f, 0.36f, 0.36f, cream);
    drawSetupText(font, buf, "   your Steam .pak or game folder).", 18.0f, 122.0f, 0.5f, 0.36f, 0.36f, sub);
    drawSetupText(font, buf, "4. Copy the generated 'assets' folder to:", 18.0f, 142.0f, 0.5f, 0.36f, 0.36f, cream);
    drawSetupText(font, buf, "   sdmc:/3ds/Pseudoregalia3DS/assets/", 18.0f, 156.0f, 0.5f, 0.34f, 0.34f, gold);

    // Two large touch-friendly buttons
    C2D_DrawRectSolid(16, 186, 0.2f, 138, 40, gold);
    C2D_DrawRectSolid(18, 188, 0.3f, 134, 36, C2D_Color32(0x3B, 0x29, 0x62, 0xFF));
    drawSetupCentered(font, buf, "[A] Rescan SD", 85.0f, 197.0f, 0.5f, 0.42f, 0.42f, cream);

    C2D_DrawRectSolid(166, 186, 0.2f, 138, 40, C2D_Color32(0x8E, 0x52, 0x5C, 0xFF));
    C2D_DrawRectSolid(168, 188, 0.3f, 134, 36, C2D_Color32(0x38, 0x1D, 0x2A, 0xFF));
    drawSetupCentered(font, buf, "[START/B] Exit", 235.0f, 197.0f, 0.5f, 0.40f, 0.40f, cream);
}
} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    gfxSet3D(true);

    C3D_Init(0x180000); // 1.5 MB GPU command buffer (handles dense Exterior/Theatre zones + stereo 3D)
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);

    const CpuSpeedInfo cpuSpeed = enableNew3DSSpeed();

    Result romfsRc = romfsInit();

    C3D_RenderTarget* targetLeft = C3D_RenderTargetCreate(240, 400, GPU_RB_RGB565, GPU_RB_DEPTH24_STENCIL8);
    C3D_RenderTarget* targetRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGB565, -1);
    C3D_FrameBufDepth(&targetRight->frameBuf, targetLeft->frameBuf.depthBuf, GPU_RB_DEPTH24_STENCIL8);
    targetRight->ownsDepth = false;

    C3D_RenderTargetSetOutput(targetLeft,  GFX_TOP, GFX_LEFT,  kDisplayTransferFlags565);
    C3D_RenderTargetSetOutput(targetRight, GFX_TOP, GFX_RIGHT, kDisplayTransferFlags565);

    C3D_RenderTarget* targetBottom = C3D_RenderTargetCreate(240, 320, GPU_RB_RGB565, -1);
    C3D_RenderTargetSetOutput(targetBottom, GFX_BOTTOM, GFX_LEFT, kDisplayTransferFlags565);

    AssetPath::init(romfsRc);
    char appVerStr[48]{};
    readAppVersion(romfsRc, appVerStr, sizeof(appVerStr));

    O3dsLogger& logger = O3dsLogger::instance();
    logger.init(romfsRc);
    // a=1 on New 3DS; rc is the first failing step, 0 when the faster clock is on (or not needed)
    logger.logBootStage("CpuSpeed", 0, R_FAILED(cpuSpeed.sysmRc) ? cpuSpeed.sysmRc : cpuSpeed.setRc, cpuSpeed.isNew3DS ? 1u : 0u, 0);
    O3dsRemote& remote = O3dsRemote::instance();
    remote.init(logger.sessionBase());
    u64 tBoot = svcGetSystemTick();
    logger.logBootStage("RemoteTest", 0, remote.isActive() ? 0 : -1, 0, 0);

    // Clean-room setup screen if external SD assets are missing, outdated, or incomplete
    if (AssetPath::status() != AssetStatus::Ok) {
        C2D_Font sysFont = C2D_FontLoadSystem(CFG_REGION_USA);
        C2D_TextBuf setupTextBuf = C2D_TextBufNew(2048);
        bool setupExit = false;
        uint32_t setupFrame = 0;
        logger.logStateChange(uint8_t(AppState::TitleScreen), uint8_t(AppState::MissingAssets),
                              uint32_t(AssetPath::status()), AssetPath::hasDspFirm() ? 1u : 0u);

        while (aptMainLoop() && AssetPath::status() != AssetStatus::Ok) {
            hidScanInput();
            u32 kHeld = hidKeysHeld();
            u32 kDown = hidKeysDown();
            touchPosition touch{};
            hidTouchRead(&touch);
            bool touchDown = (kDown & KEY_TOUCH) != 0;
            bool touchHeld = (kHeld & KEY_TOUCH) != 0;
            remote.applyInput(kHeld, kDown, touch, touchDown, touchHeld);

            O3dsRemote::PendingCommand rcmd{};
            while (remote.pollCommand(rcmd)) {
                if (rcmd.type == O3dsRemote::PendingCommand::Quit) {
                    setupExit = true;
                } else if (rcmd.type == O3dsRemote::PendingCommand::Flush) {
                    logger.requestFlush();
                }
            }
            if (setupExit) break;

            if (((kHeld & KEY_START) && (kHeld & KEY_SELECT)) ||
                (kDown & (KEY_START | KEY_B)) ||
                (touchDown && touch.px >= 166 && touch.px <= 304 && touch.py >= 186 && touch.py <= 226)) {
                setupExit = true;
                break;
            }
            if ((kDown & KEY_A) ||
                (touchDown && touch.px >= 16 && touch.px <= 154 && touch.py >= 186 && touch.py <= 226)) {
                AssetPath::init(romfsRc);
                if (AssetPath::status() == AssetStatus::Ok) {
                    logger.logStateChange(uint8_t(AppState::MissingAssets), uint8_t(AppState::TitleScreen),
                                          AssetPath::manifestAssetCount(), AssetPath::hasDspFirm() ? 1u : 0u);
                    break;
                }
            }

            float slider = osGet3DSliderState();
            if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
                C2D_TextBufClear(setupTextBuf);
                C3D_RenderTargetClear(targetLeft, C3D_CLEAR_COLOR, rgb565Clear(0x14, 0x0E, 0x22), 0);
                prepareC2D(false);
                C2D_SceneBegin(targetLeft);
                drawSetupTop(sysFont, setupTextBuf, appVerStr);
                C2D_Flush();

                if (slider > 0.0f) {
                    C3D_FrameSplit(0);
                    C2D_TextBufClear(setupTextBuf);
                    C3D_RenderTargetClear(targetRight, C3D_CLEAR_COLOR, rgb565Clear(0x14, 0x0E, 0x22), 0);
                    prepareC2D(false);
                    C2D_SceneBegin(targetRight);
                    drawSetupTop(sysFont, setupTextBuf, appVerStr);
                    C2D_Flush();
                }

                C2D_TextBufClear(setupTextBuf);
                C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x14, 0x0E, 0x22), 0);
                prepareC2D(false);
                C2D_SceneBegin(targetBottom);
                drawSetupBottom(sysFont, setupTextBuf);
                C2D_Flush();

                remote.prepareFrameEndCapture(slider);
                C3D_FrameEnd(0);
                remote.onFrameEnd(slider, setupFrame, uint8_t(AppState::MissingAssets), 0, -1, 600);
            }
            ++setupFrame;
            if (remote.isActive()) {
                O3dsRemote::StatusSnapshot rs{};
                rs.frameIdx = setupFrame;
                rs.appState = uint8_t(AppState::MissingAssets);
                rs.roomId = -1;
                rs.slider3d = slider;
                rs.linFreeKB = uint32_t(linearSpaceFree() / 1024);
                rs.vramFreeKB = uint32_t(vramSpaceFree() / 1024);
                rs.appFreeKB = O3dsLogger::queryFreeAppHeapKB();
                remote.updateStatus(rs);
            }
        }

        const bool leaving = setupExit || AssetPath::status() != AssetStatus::Ok;
        if (leaving) {
            remote.shutdown();
            logger.beginShutdown();
            if (!logger.waitStopped(kExitNoticeDelayNs)) {
                C3D_FrameSync();
                if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
                    C2D_TextBufClear(setupTextBuf);
                    C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x14, 0x0E, 0x22), 0);
                    prepareC2D(false);
                    C2D_SceneBegin(targetBottom);
                    drawSetupCentered(sysFont, setupTextBuf, "Saving log...", 160.0f, 112.0f, 0.5f, 0.46f, 0.46f,
                                      C2D_Color32(0xF6, 0xEC, 0xCF, 0xFF));
                    C2D_Flush();
                    C3D_FrameEnd(0);
                }
                C3D_FrameSync();
            }
            logger.shutdown();
        }

        if (setupTextBuf) C2D_TextBufDelete(setupTextBuf);
        if (sysFont) C2D_FontFree(sysFont);

        if (leaving) {
            C3D_RenderTargetDelete(targetBottom);
            C3D_RenderTargetDelete(targetRight);
            C3D_RenderTargetDelete(targetLeft);
            if (R_SUCCEEDED(romfsRc)) romfsExit();
            C2D_Fini();
            C3D_Fini();
            gfxExit();
            return 0;
        }
        tBoot = svcGetSystemTick();
    }

    static ZoneArena arena;
    bool arenaOk = arena.init(22 * 1024 * 1024, 4 * 1024 * 1024);
    u64 tNow = svcGetSystemTick();
    logger.logBootStage("ZoneArena", uint32_t(tNow - tBoot), arenaOk ? 0 : -1,
                        uint32_t(arena.linearCap() / 1024), uint32_t(arena.heapCap() / 1024));
    tBoot = tNow;

    static TexCache texCache;
    texCache.init(3000 * 1024); // Leaves room for 704 KB UI/fonts + ~950 KB render targets within 6 MB VRAM

    static SaveSystem saveSys;
    saveSys.init();
    static SettingsData settings{};
    bool cfgLoaded = saveSys.loadSettings(settings);
    texCache.setFilterMode(settings.textureFilterCrisp);
    tNow = svcGetSystemTick();
    logger.logBootStage("TexCache+Save", uint32_t(tNow - tBoot), cfgLoaded ? 1 : 0,
                        uint32_t(texCache.vramCap() / 1024), 0);
    logger.logSettings(settings, true);
    tBoot = tNow;

    static PropMeshCache props;
    props.init();
    props.preloadAll(texCache);
    tNow = svcGetSystemTick();
    logger.logBootStage("Props", uint32_t(tNow - tBoot), 0, texCache.loadedCount(), 0);
    tBoot = tNow;

    static VfxSystem vfx;
    vfx.init();

    static UiAtlas uiAtlas;
    bool uiOk = uiAtlas.load("ui/ui_atlas.t3x", "ui/ui_atlas.bin");
    static BitmapFont fontDisplay;
    bool fdOk = fontDisplay.load("ui/font_display.t3x", "ui/font_display.bin");
    static BitmapFont fontBody;
    bool fbOk = fontBody.load("ui/font_body.t3x", "ui/font_body.bin");
    tNow = svcGetSystemTick();
    logger.logBootStage("Vfx+UI+Fonts", uint32_t(tNow - tBoot), (uiOk && fdOk && fbOk) ? 0 : -1,
                        (uiOk ? 1u : 0u) | (fdOk ? 2u : 0u) | (fbOk ? 4u : 0u), 0);
    tBoot = tNow;

    static SkelMesh sybil;
    int activeOutfit = 0; // Authentic New Game default: Basic Vest
    int loadedPreviewOutfit = -1;
    bool skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, 0);

    static SkelMesh titleSybil;
    bool titleSkelOk = titleSybil.load("skel/sybil_spiritForm.p3sk");
    if (!titleSkelOk) titleSkelOk = titleSybil.load("skel/outfit_0.p3sk");
    if (titleSkelOk) titleSybil.preloadTextures(texCache);

    static AnimClip titleFloatAnim;
    if (!titleFloatAnim.load("anim/sybil_titlefloat.p3an")) {
        titleFloatAnim.load("anim/sybil_idle.p3an");
    }

    static AnimClip anims[(int)PlayerAnimState::Count];
    uint32_t animFailCount = 0;
    for (int i = 0; i < (int)PlayerAnimState::Count; ++i) {
        if (!anims[i].load(kSybilAnimFiles[i]) && i > 0) {
            anims[i] = anims[0];
            ++animFailCount;
        }
    }
    tNow = svcGetSystemTick();
    logger.logBootStage("Sybil+Anims", uint32_t(tNow - tBoot), (skelOk && titleSkelOk) ? 0 : -1,
                        uint32_t(PlayerAnimState::Count), animFailCount);
    tBoot = tNow;

    static AudioSystem audio;
    audio.init();
    audio.setBgmVolume(settings.bgmVol);
    audio.setSfxVolume(settings.sfxVol);
    tNow = svcGetSystemTick();
    logger.logBootStage("Audio", uint32_t(tNow - tBoot), int32_t(audio.ndspInitResult()),
                        uint32_t(audio.sfxLoadedCount()), uint32_t(audio.sfxLinearBytes() / 1024));
    tBoot = tNow;

    static NotesDB notes;
    notes.load("data/notes.bin");

    static Renderer renderer;
    bool renOk = renderer.init();

    static WorldActors actors;
    actors.initGraphics();
    actors.loadDialogues("data/dialogues.bin");

    static EnemySystem enemies;
    enemies.initGraphics();

    static KeeperBoss keeper;
    keeper.init();

    static PrincessBoss boss;
    boss.init();

    static GameProgression prog{};
    static WorldFlags flags{};
    static Player player;
    static PlayerCamera cam;
    static TopHUD topHud;
    topHud.init();

    static BottomMapUI bottomMap;
    bottomMap.init();

    static MenuSystem menus;
    menus.init();
    if (AssetPath::isOlderPack()) menus.resetTitle("Rebuild your assets to fix white surfaces");
    tNow = svcGetSystemTick();
    logger.logBootStage("Systems+UI", uint32_t(tNow - tBoot), renOk ? 0 : -1,
                        uint32_t(notes.count()), O3dsLogger::queryFreeAppHeapKB());

    static ZoneManager zoneMgr;
    AppState appState = AppState::TitleScreen;
    bool inGameActive = false;
    int activeSlot = 0;
    float playTimeSec = 0.0f;
    bool bossKeeperDefeated = false;
    bool bossPrincessDefeated = false;
    bool prevLockOn = false;
    int stepVariant = 0;
    int climbVariant = 0;
    float titleYaw = 0.0f;
    float worldTimeSec = 0.0f;

    u64 prevMs = osGetTime();
    u64 prevFrameTick = svcGetSystemTick();
    float accum = 0.0f;
    auto resetFrameTimers = [&]() {
        prevMs = osGetTime();
        prevFrameTick = svcGetSystemTick();
        accum = 0.0f;
    };
    auto reevalFrozenSybilPose = [&]() {
        if (inGameActive && skelOk) {
            PlayerAnimState st = player.animState();
            sybil.evalPose(&anims[(int)st], player.animTime(), isLoopingAnim(st), 0.0f, settings.retroAnimFps);
        }
    };

    auto writeCurrentSave = [&]() -> bool {
        SaveSlotData sd{};
        sd.zoneIdx = (uint8_t)zoneMgr.currentZoneIndex();
        sd.activeOutfit = (uint8_t)activeOutfit;
        sd.bossKeeperDefeated = bossKeeperDefeated ? 1 : 0;
        sd.bossPrincessDefeated = bossPrincessDefeated ? 1 : 0;
        // Saving in midair could reload over a pit: use the last solid floor instead
        const Vec3& savePos = player.grounded() ? player.feetPos() : player.lastSafePos();
        sd.respawnPos[0] = savePos.x;
        sd.respawnPos[1] = savePos.y;
        sd.respawnPos[2] = savePos.z;
        sd.respawnYaw = player.yaw();
        sd.playTimeSec = playTimeSec;
        sd.prog = prog;
        sd.flags = flags;
        bool ok = saveSys.saveSlot(activeSlot, sd);
        if (!ok) actors.setToast("Save Failed! Check SD card space", 4.0f);
        resetFrameTimers();
        return ok;
    };

    // Authentic 3.0s delayed Title Screen music autoplay
    audio.startBGMDelayed("audio/bgm_title.p3adpcm", 3.0f);
    float zoneFadeInTimer = 0.0f;
    int activeLightTransIdx = -1;
    bool settingsDirty = false;
    float settingsSaveDelay = 0.0f;
    bool prevCrispFilter = settings.textureFilterCrisp;

    auto renderLoadingScreen = [&](const char* targetZoneName) {
        int zIdx = ZoneManager::findZoneIndex(targetZoneName);
        const char* dispName = (zIdx >= 0) ? ZoneManager::zoneDisplayName(zIdx) : targetZoneName;
        char msg[80];
        std::snprintf(msg, sizeof(msg), "Loading %s...", dispName);
        float slider = osGet3DSliderState();
        C3D_FrameSync();
        if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
            C3D_RenderTargetClear(targetLeft, C3D_CLEAR_COLOR, rgb565Clear(0x0A, 0x07, 0x12), 0);
            prepareC2D(false);
            C2D_SceneBegin(targetLeft);
            fontDisplay.drawCentered(msg, 200.0f, 96.0f, 1.0f, 0.90f, C2D_Color32(248, 232, 180, 255));
            fontBody.drawCentered("Preparing world & textures...", 200.0f, 130.0f, 1.0f, 0.85f, C2D_Color32(180, 175, 210, 230));
            C2D_Flush();

            if (slider > 0.0f) {
                C3D_FrameSplit(0);
                C3D_RenderTargetClear(targetRight, C3D_CLEAR_COLOR, rgb565Clear(0x0A, 0x07, 0x12), 0);
                prepareC2D(false);
                C2D_SceneBegin(targetRight);
                fontDisplay.drawCentered(msg, 200.0f, 96.0f, 1.0f, 0.90f, C2D_Color32(248, 232, 180, 255));
                fontBody.drawCentered("Preparing world & textures...", 200.0f, 130.0f, 1.0f, 0.85f, C2D_Color32(180, 175, 210, 230));
                C2D_Flush();
            }

            C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x0A, 0x07, 0x12), 0);
            prepareC2D(false);
            C2D_SceneBegin(targetBottom);
            fontBody.drawCentered(dispName, 160.0f, 112.0f, 1.0f, 0.95f, C2D_Color32(215, 195, 145, 220));
            C2D_Flush();
            C3D_FrameEnd(0);
        }
        C3D_FrameSync();
    };

    auto doZoneTransition = [&](const char* targetZone, const char* startTag) -> bool {
        renderLoadingScreen(targetZone);
        bool ok = zoneMgr.transitionTo(targetZone, startTag, arena, texCache,
                                       renderer, topHud, player, cam, bottomMap, audio,
                                       actors, enemies, keeper, boss, vfx, flags,
                                       bossKeeperDefeated, bossPrincessDefeated);
        if (ok) {
            player.updateCurrentRoom(zoneMgr.zone(), prog, zoneMgr.currentZoneIndex());
        }
        prevMs = osGetTime();
        prevFrameTick = svcGetSystemTick();
        accum = 0.0f;
        activeLightTransIdx = -1;
        zoneFadeInTimer = 0.25f;
        return ok;
    };
    // A zone that cannot be loaded leaves nothing to play in: go back to the title with a message
    auto abortToTitle = [&](const char* notice) {
        appState = AppState::TitleScreen;
        inGameActive = false;
        loadedPreviewOutfit = -1;
        titleYaw = 0.0f;
        menus.resetTitle(notice);
        audio.loadBossBank(0);
        audio.startBGMDelayed("audio/bgm_title.p3adpcm", 3.0f);
    };
    constexpr const char* kZoneLoadError = "Area data missing or damaged. Reinstall assets.";
    // Button presses not yet seen by a 60 Hz tick (some frames run no tick at all)
    PlayerInput edges{};
    bool edgeRecenter = false, edgeToggleFP = false;
    bool clearSaveFailed = false;
    auto clearInputEdges = [&]() {
        edges = PlayerInput{};
        edgeRecenter = edgeToggleFP = false;
    };
    float fps = 0.0f;
    u32 fcount = 0;
    u64 fpsMs = prevMs;
    uint32_t frameIdx = 0;
    AppState prevAppState = appState;
    int prevRoomId = -1;
    uint32_t prevTexEvicts = texCache.evictionCount();
    auto queryFreeAppKB = [&]() -> uint32_t {
        return O3dsLogger::queryFreeAppHeapKB();
    };
    uint32_t cachedAppFreeKB = queryFreeAppKB();
    uint32_t cachedLinFreeKB = uint32_t(linearSpaceFree() / 1024);
    uint32_t cachedVramFreeKB = uint32_t(vramSpaceFree() / 1024);
    bool memRefreshNeeded = false;
    // Frame recording expects a report even for loop iterations that draw nothing
    auto skipRecFrame = [&](bool recStepping) {
        if (!recStepping) return;
        remote.recOnFrameSkipped(osGet3DSliderState(), frameIdx, uint8_t(appState),
                                 uint8_t(zoneMgr.currentZoneIndex()),
                                 int16_t(player.currentRoomId()),
                                 uint16_t(std::clamp(int(fps * 10.0f), 0, 9999)));
        resetFrameTimers();
    };

    while (aptMainLoop()) {
        u64 tLoopStart = svcGetSystemTick();
        uint32_t rawFrameDtUs = uint32_t(((tLoopStart - prevFrameTick) * 1000000ULL) / SYSCLOCK_ARM11);
        prevFrameTick = tLoopStart;

        hidScanInput();
        u32 kHeld = hidKeysHeld();
        u32 kDown = hidKeysDown();

        if ((kHeld & KEY_START) && (kHeld & KEY_SELECT)) {
            if (settingsDirty) {
                saveSys.saveSettings(settings);
                logger.logSettings(settings, false);
                settingsDirty = false;
            }
            break;
        }

        touchPosition touch{};
        hidTouchRead(&touch);
        bool touchDown = (kDown & KEY_TOUCH) != 0;
        bool touchHeld = (kHeld & KEY_TOUCH) != 0;

        bool recStepping = false;
        if (remote.isRecActive()) {
            if (!remote.recBeginFrame(kHeld, kDown, touch, touchDown, touchHeld, recStepping)) {
                resetFrameTimers();
            }
        } else {
            remote.applyInput(kHeld, kDown, touch, touchDown, touchHeld);
        }

        O3dsRemote::PendingCommand rcmd{};
        bool quitByRemote = false;
        bool hadInlineCmd = false;
        while (remote.pollCommand(rcmd)) {
            hadInlineCmd = true;
            switch (rcmd.type) {
                case O3dsRemote::PendingCommand::Quit:
                    quitByRemote = true;
                    break;
                case O3dsRemote::PendingCommand::Flush:
                    logger.requestFlush();
                    break;
                case O3dsRemote::PendingCommand::BottomMode:
                    bottomMap.setMode((BottomMode)rcmd.bottomMode);
                    break;
                case O3dsRemote::PendingCommand::SetProg:
                    prog.abilities = rcmd.abilities;
                    if (rcmd.maxHp > 0) prog.maxHealth = rcmd.maxHp;
                    if (rcmd.hp >= 0) prog.health = rcmd.hp;
                    if (rcmd.outfitsMask >= 0) prog.unlockedOutfitsMask = uint16_t(rcmd.outfitsMask);
                    break;
                case O3dsRemote::PendingCommand::ReturnTitle:
                    abortToTitle(nullptr);
                    memRefreshNeeded = true;
                    resetFrameTimers();
                    break;
                case O3dsRemote::PendingCommand::SetOutfit:
                    activeOutfit = std::clamp(int(rcmd.outfitIdx), 0, 11);
                    prog.pantsToggle = rcmd.pantsToggle ? 1 : 0;
                    skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                    loadedPreviewOutfit = activeOutfit;
                    reevalFrozenSybilPose();
                    resetFrameTimers();
                    break;
                case O3dsRemote::PendingCommand::Teleport:
                    if (inGameActive) {
                        float tyaw = rcmd.hasYaw ? rcmd.yaw : player.yaw();
                        player.init({rcmd.x, rcmd.y, rcmd.z}, tyaw);
                        player.updateCurrentRoom(zoneMgr.zone(), prog, zoneMgr.currentZoneIndex());
                        cam.init(tyaw);
                        actors.resetTransitionAnchor(player.feetPos());
                        clearInputEdges();
                        prevRoomId = -1;
                    }
                    break;
                case O3dsRemote::PendingCommand::Warp:
                    if (arenaOk) {
                        if (!inGameActive) {
                            prog = GameProgression{};
                            if (settings.sandboxAll) {
                                prog.abilities = Ability::AllCoreSandbox;
                                prog.unlockedOutfitsMask = 0x0FFFu;
                            }
                            flags = WorldFlags{};
                            activeOutfit = 0;
                            bossKeeperDefeated = false;
                            bossPrincessDefeated = false;
                            playTimeSec = 0.0f;
                            skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                            inGameActive = true;
                            loadedPreviewOutfit = -1;
                            prevLockOn = false;
                        }
                        logger.logGameplay(LogGameplayKind::ZoneWarp, zoneMgr.currentZoneIndex(), rcmd.zoneIdx, 0,
                                           ZoneManager::zoneName(rcmd.zoneIdx));
                        if (doZoneTransition(ZoneManager::zoneName(rcmd.zoneIdx), rcmd.startTag)) {
                            appState = AppState::Playing;
                        } else {
                            abortToTitle(kZoneLoadError);
                        }
                        clearInputEdges();
                        prevRoomId = -1;
                        memRefreshNeeded = true;
                    }
                    break;
                default:
                    break;
            }
        }
        if (quitByRemote) {
            if (settingsDirty) {
                saveSys.saveSettings(settings);
                logger.logSettings(settings, false);
                settingsDirty = false;
            }
            break;
        }
        if (remote.isRecActive() && !recStepping && hadInlineCmd) {
            resetFrameTimers();
            continue;
        }

        u64 nowMs = osGetTime();
        float dt = recStepping ? remote.recStepDt() : std::clamp((nowMs - prevMs) * 0.001f, 0.0f, 0.1f);
        prevMs = nowMs;
        worldTimeSec += dt;

        ++fcount;
        if (!remote.isRecActive() && nowMs - fpsMs >= 500) {
            fps = fcount * 1000.0f / float(nowMs - fpsMs);
            fcount = 0;
            fpsMs = nowMs;
        }

        if (appState != prevAppState) {
            logger.logStateChange(uint8_t(prevAppState), uint8_t(appState),
                                  uint32_t(zoneMgr.currentZoneIndex()), uint32_t(activeSlot));
            prevAppState = appState;
            memRefreshNeeded = true;
            resetFrameTimers();
        }

        if (memRefreshNeeded || (frameIdx & 15u) == 0) {
            cachedAppFreeKB = queryFreeAppKB();
            cachedLinFreeKB = uint32_t(linearSpaceFree() / 1024);
            cachedVramFreeKB = uint32_t(vramSpaceFree() / 1024);
            memRefreshNeeded = false;
        }

        topHud.update(dt);
        renderer.setAnimTime(worldTimeSec);
        u64 tAfterInput = svcGetSystemTick();

        // --- Non-Playing States (Title / FileSelect / Pause / Popup / Ending / Credits / ThankYou) ---
        if (appState != AppState::Playing) {
            clearInputEdges();
            bool wasAttirePreview = menus.attirePreviewActive(appState);

            menus.setInGame(inGameActive);
            MenuAction mact = menus.update(appState, kDown, kHeld, touchDown, touch.px, touch.py,
                                           prog, settings, saveSys, notes, activeOutfit, dt);
            if (appState == AppState::FileSelect && (kDown & KEY_A)) {
                resetFrameTimers();
            }
            playMenuSfx(audio, mact);

            if (mact.settingsChanged) {
                audio.setBgmVolume(settings.bgmVol);
                audio.setSfxVolume(settings.sfxVol);
                if (settings.textureFilterCrisp != prevCrispFilter) {
                    C3D_FrameSync();
                    texCache.setFilterMode(settings.textureFilterCrisp);
                    prevCrispFilter = settings.textureFilterCrisp;
                    prevMs = osGetTime();
                    prevFrameTick = svcGetSystemTick();
                }
                settingsDirty = true;
                settingsSaveDelay = 0.65f;
            }
            if (settingsDirty) {
                settingsSaveDelay -= dt;
                if (settingsSaveDelay <= 0.0f || mact.resumeGame || mact.returnToTitle || mact.quitApp) {
                    saveSys.saveSettings(settings);
                    logger.logSettings(settings, false);
                    settingsDirty = false;
                    prevMs = osGetTime();
                    prevFrameTick = svcGetSystemTick();
                    accum = 0.0f;
                }
            }
            if (mact.quitApp) break;
            if (mact.equipOutfit >= 0) {
                skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                loadedPreviewOutfit = activeOutfit;
                reevalFrozenSybilPose();
                logger.logGameplay(LogGameplayKind::OutfitSwap, activeOutfit, prog.pantsToggle, 0,
                                   MenuSystem::outfitName(activeOutfit));
                prevMs = osGetTime();
                prevFrameTick = svcGetSystemTick();
                accum = 0.0f;
            }
            if (mact.saveNow && inGameActive) {
                if (writeCurrentSave()) actors.setToast("Game Saved!", 2.0f);
                prevMs = osGetTime();
                prevFrameTick = svcGetSystemTick();
                accum = 0.0f;
            }
            if (mact.warpZone >= 0 && inGameActive) { // Debug menu
                logger.logGameplay(LogGameplayKind::ZoneWarp, zoneMgr.currentZoneIndex(), mact.warpZone, 0,
                                   ZoneManager::zoneName(mact.warpZone));
                if (doZoneTransition(ZoneManager::zoneName(mact.warpZone), "")) {
                    appState = AppState::Playing;
                } else {
                    abortToTitle(kZoneLoadError);
                }
                prevRoomId = -1;
                memRefreshNeeded = true;
            }
            if (mact.returnToTitle) {
                inGameActive = false;
                loadedPreviewOutfit = -1;
                menus.resetTitle(clearSaveFailed ? "Save Failed! The clear was not stored." : nullptr);
                clearSaveFailed = false;
                audio.loadBossBank(0);
                audio.startBGMDelayed("audio/bgm_title.p3adpcm", 3.0f);
            }
            if (mact.resumeGame) {
                if (loadedPreviewOutfit != -1 && loadedPreviewOutfit != activeOutfit) {
                    skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                    loadedPreviewOutfit = -1;
                    reevalFrozenSybilPose();
                    prevMs = osGetTime();
                    prevFrameTick = svcGetSystemTick();
                    accum = 0.0f;
                } else if (wasAttirePreview) {
                    reevalFrozenSybilPose();
                }
                if (!inGameActive) {
                    appState = AppState::TitleScreen;
                    menus.resetTitle();
                }
            }
            if (mact.startNewOrLoadSlot && !arenaOk) {
                abortToTitle("Not enough memory to start the game.");
            } else if (mact.startNewOrLoadSlot) {
                SaveSlotData sd{};
                SaveReadStatus slotStatus = SaveReadStatus::Missing;
                bool slotOk = saveSys.loadSlot(mact.slotIndex, sd, &slotStatus);
                bool zoneOk = false;
                if (slotStatus == SaveReadStatus::Corrupt) {
                    // Turned unreadable after the file list was built: do not start a new game over it
                    menus.refreshSlots(saveSys);
                    appState = AppState::FileSelect;
                } else if (slotOk && sd.used) {
                    activeSlot = mact.slotIndex;
                    prog = sd.prog;
                    flags = sd.flags;
                    // Older versions did not store the chair's zone. If this save was written by resting,
                    // the player position is the chair position and the save's zone is the chair's zone.
                    if (flags.hasRespawn && std::memcmp(sd.respawnPos, &flags.respawnPos, sizeof(sd.respawnPos)) == 0) {
                        std::snprintf(flags.respawnZone, sizeof(flags.respawnZone), "%s", ZoneManager::zoneName(sd.zoneIdx));
                    }
                    activeOutfit = sd.activeOutfit;
                    bossKeeperDefeated = (sd.bossKeeperDefeated != 0);
                    bossPrincessDefeated = (sd.bossPrincessDefeated != 0);
                    playTimeSec = sd.playTimeSec;
                    skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                    zoneOk = doZoneTransition(ZoneManager::zoneName(sd.zoneIdx), "");
                    player.init({sd.respawnPos[0], sd.respawnPos[1], sd.respawnPos[2]}, sd.respawnYaw);
                    player.updateCurrentRoom(zoneMgr.zone(), prog, zoneMgr.currentZoneIndex());
                    cam.init(sd.respawnYaw);
                    actors.resetTransitionAnchor(player.feetPos());
                } else {
                    activeSlot = mact.slotIndex;
                    prog = GameProgression{}; // Authentic: 0 abilities, Basic Vest, 8 half-hearts
                    if (settings.sandboxAll) {
                        prog.abilities = Ability::AllCoreSandbox;
                        prog.unlockedOutfitsMask = 0x0FFFu;
                    }
                    flags = WorldFlags{};
                    activeOutfit = 0;
                    bossKeeperDefeated = false;
                    bossPrincessDefeated = false;
                    playTimeSec = 0.0f;
                    skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                    zoneOk = doZoneTransition("ZONE_Dungeon", "gameStart");
                }
                if (zoneOk) {
                    inGameActive = true;
                    appState = AppState::Playing;
                } else if (slotStatus != SaveReadStatus::Corrupt) {
                    abortToTitle(kZoneLoadError);
                }
                loadedPreviewOutfit = -1;
                prevLockOn = false;
                prevRoomId = -1;
                memRefreshNeeded = true;
            }

            // Handle live Attire preview outfit swap (show unlocked preview or currently equipped)
            bool isAttirePreview = menus.attirePreviewActive(appState);
            if (isAttirePreview) {
                if (!wasAttirePreview) titleYaw = 0.0f;
                int want = menus.previewOutfitIndex(activeOutfit);
                int show = (prog.hasOutfit(want) || settings.sandboxAll) ? want : activeOutfit;
                if (show != loadedPreviewOutfit) {
                    skelOk = loadSybilOutfit(sybil, texCache, show, prog.pantsToggle);
                    loadedPreviewOutfit = show;
                    prevMs = osGetTime();
                    prevFrameTick = svcGetSystemTick();
                    accum = 0.0f;
                }
            } else if (wasAttirePreview && !isAttirePreview) {
                if (loadedPreviewOutfit != -1 && loadedPreviewOutfit != activeOutfit) {
                    skelOk = loadSybilOutfit(sybil, texCache, activeOutfit, prog.pantsToggle);
                    loadedPreviewOutfit = -1;
                    prevMs = osGetTime();
                    prevFrameTick = svcGetSystemTick();
                    accum = 0.0f;
                }
                reevalFrozenSybilPose();
            }

            u64 tAfterSim = svcGetSystemTick();
            audio.update(dt);
            if (audio.consumeBgmLoaded()) {
                resetFrameTimers();
            }
            titleYaw += dt * 0.65f;

            float slider = osGet3DSliderState();
            float iod = slider * kBaseMaxIOD * settings.depthScale;
            bool showFrozenWorld = inGameActive && (appState == AppState::Popup ||
                                   (appState == AppState::PauseMenu && !isAttirePreview));

            u64 tAfterAudAnimVfx = tAfterSim;
            u64 tAfterCullTex = tAfterSim;
            u64 tAfterFrameBegin = tAfterSim;
            u64 tAfterLeft = tAfterSim;
            u64 tAfterRight = tAfterSim;
            u64 tAfterEnd = tAfterSim;
            uint32_t nonPlayTris = 0;

            if (showFrozenWorld) {
                tAfterAudAnimVfx = svcGetSystemTick();
                texCache.flushPendingLoads();
                Vec3 cp = cam.pos();
                Vec3 ct = cam.target();
                C3D_Mtx view, sybilModel, camPosMtx;
                Mtx_LookAt(&view, FVec3_New(cp.x, cp.y, cp.z), FVec3_New(ct.x, ct.y, ct.z), FVec3_New(0.0f, 1.0f, 0.0f), false);
                Mtx_Identity(&sybilModel);
                Mtx_Translate(&sybilModel, player.feetPos().x, player.feetPos().y, player.feetPos().z, true);
                Mtx_RotateY(&sybilModel, player.yaw(), true);
                Mtx_Identity(&camPosMtx);
                Mtx_Translate(&camPosMtx, cp.x, cp.y, cp.z, true);
                float farZ = zoneMgr.zone().ambience().farZ;
                float fov = cam.fovDeg();
                renderer.prepareFrame(zoneMgr.zone(), view, cp, fov, kNearZ, farZ, iod, kScreenDist, actors, enemies);
                tAfterCullTex = svcGetSystemTick();

                if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
                    tAfterFrameBegin = svcGetSystemTick();
                    renderer.renderEye(targetLeft, zoneMgr.zone(), sybil, props, vfx, actors, enemies, keeper, boss,
                                       sybilModel, camPosMtx, cp, view,
                                       prog.has(Ability::DreamBreaker), prog.has(Ability::AscendantLight),
                                       player.thrownWeapon().active, player.thrownWeapon(),
                                       fov, kNearZ, farZ, -iod, kScreenDist, texCache);
                    prepareC2D(true);
                    C2D_SceneBegin(targetLeft);
                    menus.drawTop(appState, uiAtlas, fontDisplay, fontBody, settings, dt);
                    C2D_Flush();
                    tAfterLeft = svcGetSystemTick();
                    tAfterRight = tAfterLeft;

                    if (iod > 0.0f) {
                        C3D_FrameSplit(0);
                        renderer.renderEye(targetRight, zoneMgr.zone(), sybil, props, vfx, actors, enemies, keeper, boss,
                                           sybilModel, camPosMtx, cp, view,
                                           prog.has(Ability::DreamBreaker), prog.has(Ability::AscendantLight),
                                           player.thrownWeapon().active, player.thrownWeapon(),
                                           fov, kNearZ, farZ, +iod, kScreenDist, texCache);
                        prepareC2D(true);
                        C2D_SceneBegin(targetRight);
                        menus.drawTop(appState, uiAtlas, fontDisplay, fontBody, settings, dt);
                        C2D_Flush();
                        tAfterRight = svcGetSystemTick();
                    }

                    C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x12, 0x0D, 0x1E), 0);
                    prepareC2D(false);
                    C2D_SceneBegin(targetBottom);
                    menus.drawBottom(appState, uiAtlas, fontDisplay, fontBody, prog, settings, notes, activeOutfit);
                    C2D_Flush();
                    remote.prepareFrameEndCapture(slider);
                    C3D_FrameEnd(0);
                    if (remote.onFrameEnd(slider, frameIdx, uint8_t(appState),
                                          uint8_t(zoneMgr.currentZoneIndex()),
                                          int16_t(player.currentRoomId()),
                                          uint16_t(std::clamp(int(fps * 10.0f), 0, 9999)))) {
                        resetFrameTimers();
                    }
                } else {
                    tAfterFrameBegin = tAfterLeft = tAfterRight = svcGetSystemTick();
                }
                tAfterEnd = svcGetSystemTick();
                nonPlayTris = renderer.drawnTriangles() + sybil.totalTriangles();
            } else {
                texCache.flushPendingLoads();
                const SkelMesh& dispMesh = (isAttirePreview && skelOk) ? sybil : (titleSkelOk ? titleSybil : sybil);
                if (isAttirePreview && skelOk) {
                    sybil.evalPose(&anims[0], worldTimeSec, true, dt, settings.retroAnimFps);
                } else if (titleSkelOk) {
                    titleSybil.evalPose(&titleFloatAnim, worldTimeSec, true, dt, settings.retroAnimFps);
                }

                vfx.spawnDreamMotes(dt);
                vfx.update(dt);
                tAfterAudAnimVfx = svcGetSystemTick();

                C3D_Mtx view, model;
                float bob = isAttirePreview ? 0.0f : (0.06f * std::sin(worldTimeSec * 1.4f));
                if (isAttirePreview) {
                    Mtx_LookAt(&view, FVec3_New(0.0f, 1.18f, 3.15f), FVec3_New(0.0f, 0.92f, 0.0f), FVec3_New(0.0f, 1.0f, 0.0f), false);
                } else {
                    Mtx_LookAt(&view, FVec3_New(0.0f, 0.55f, 2.50f), FVec3_New(0.0f, 0.28f, 0.0f), FVec3_New(0.0f, 1.0f, 0.0f), false);
                }
                Mtx_Identity(&model);
                Mtx_Translate(&model, 0.0f, bob, 0.0f, true);
                Mtx_RotateY(&model, titleYaw, true);
                tAfterCullTex = svcGetSystemTick();

                if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
                    tAfterFrameBegin = svcGetSystemTick();
                    vfx.buildBillboards({1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
                    renderer.renderTitleEye(targetLeft, dispMesh, vfx, model, view, 48.0f, kNearZ, 60.0f, -iod, 3.15f, texCache);
                    prepareC2D(true);
                    C2D_SceneBegin(targetLeft);
                    menus.drawTop(appState, uiAtlas, fontDisplay, fontBody, settings, dt);
                    C2D_Flush();
                    tAfterLeft = svcGetSystemTick();
                    tAfterRight = tAfterLeft;

                    if (iod > 0.0f) {
                        C3D_FrameSplit(0);
                        renderer.renderTitleEye(targetRight, dispMesh, vfx, model, view, 48.0f, kNearZ, 60.0f, +iod, 3.15f, texCache);
                        prepareC2D(true);
                        C2D_SceneBegin(targetRight);
                        menus.drawTop(appState, uiAtlas, fontDisplay, fontBody, settings, dt);
                        C2D_Flush();
                        tAfterRight = svcGetSystemTick();
                    }

                    C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x12, 0x0D, 0x1E), 0);
                    prepareC2D(false);
                    C2D_SceneBegin(targetBottom);
                    menus.drawBottom(appState, uiAtlas, fontDisplay, fontBody, prog, settings, notes, activeOutfit);
                    C2D_Flush();
                    remote.prepareFrameEndCapture(slider);
                    C3D_FrameEnd(0);
                    if (remote.onFrameEnd(slider, frameIdx, uint8_t(appState),
                                          uint8_t(zoneMgr.currentZoneIndex()),
                                          int16_t(player.currentRoomId()),
                                          uint16_t(std::clamp(int(fps * 10.0f), 0, 9999)))) {
                        resetFrameTimers();
                    }
                } else {
                    tAfterFrameBegin = tAfterLeft = tAfterRight = svcGetSystemTick();
                }
                tAfterEnd = svcGetSystemTick();
                nonPlayTris = dispMesh.totalTriangles();
            }

            if (logger.isActive()) {
                uint32_t curEvicts = texCache.evictionCount();
                O3dsLogger::FrameInput fi{};
                fi.frameIdx = ++frameIdx;
                fi.appState = uint8_t(appState);
                fi.zoneIdx = uint8_t(zoneMgr.currentZoneIndex());
                fi.roomId = int16_t(player.currentRoomId());
                fi.dtUs = rawFrameDtUs;
                fi.fpsX10 = uint16_t(std::clamp(int(fps * 10.0f), 0, 9999));
                fi.simTicks = 0;
                fi.bottomMode = uint8_t(bottomMap.mode());
                fi.tInput = uint32_t(tAfterInput - tLoopStart);
                fi.tSim = uint32_t(tAfterSim - tAfterInput);
                fi.tAudAnimVfx = uint32_t(tAfterAudAnimVfx - tAfterSim);
                fi.tCullTex = uint32_t(tAfterCullTex - tAfterAudAnimVfx);
                fi.tFrameWait = uint32_t(tAfterFrameBegin - tAfterCullTex);
                fi.tSubmitL = uint32_t(tAfterLeft - tAfterFrameBegin);
                fi.tSubmitR = uint32_t(tAfterRight - tAfterLeft);
                fi.tBottomEnd = uint32_t(tAfterEnd - tAfterRight);
                fi.c3dCpuX100 = uint16_t(std::clamp(int(C3D_GetProcessingTime() * 100.0f), 0, 65535));
                fi.c3dGpuX100 = uint16_t(std::clamp(int(C3D_GetDrawingTime() * 100.0f), 0, 65535));
                fi.cmdBufX1000 = uint16_t(std::clamp(int(C3D_GetCmdBufUsage() * 1000.0f), 0, 1000));
                fi.sliderX100 = uint16_t(std::clamp(int(slider * 100.0f), 0, 100));
                fi.visChunks = showFrozenWorld ? uint16_t(renderer.visibleChunks()) : 0;
                fi.totChunks = showFrozenWorld ? uint16_t(zoneMgr.zone().numChunks()) : 0;
                fi.tris = nonPlayTris;
                fi.texLoaded = uint16_t(texCache.loadedCount());
                fi.texVramKB = uint16_t(texCache.vramUsed() / 1024);
                fi.texEvictsDelta = uint16_t(curEvicts - prevTexEvicts);
                fi.texFlushed = uint16_t(texCache.lastFlushCount());
                fi.texLinFb = uint16_t(texCache.linearFallbackActive());
                fi.vfxParts = uint16_t(vfx.activeParticleCount());
                fi.enemies = showFrozenWorld ? uint8_t(enemies.aliveCount()) : 0;
                fi.dynCols = showFrozenWorld ? uint8_t(actors.dynamicColliderCount()) : 0;
                fi.flags = (iod > 0.0f ? LFF_STEREO : 0) |
                           (inGameActive ? LFF_IN_GAME : 0) |
                           (showFrozenWorld ? LFF_FROZEN_WORLD : 0) |
                           (isAttirePreview ? LFF_ATTIRE_PREV : 0);
                fi.hp = uint8_t(std::clamp(prog.health, 0, 255));
                fi.maxHp = uint8_t(std::clamp(prog.maxHealth, 0, 255));
                fi.pwrX2 = uint8_t(std::clamp(int(prog.power * 2.0f), 0, 255));
                fi.appFreeKB = cachedAppFreeKB;
                fi.linFreeKB = cachedLinFreeKB;
                fi.vramFreeKB = cachedVramFreeKB;
                fi.arenaLinKB = uint32_t(arena.linearUsed() / 1024);
                fi.arenaHeapKB = uint32_t(arena.heapUsed() / 1024);
                fi.bgmRefills = uint8_t(std::min<uint32_t>(audio.consumeBgmRefills(), 255));
                fi.sfxVoices = uint8_t(audio.activeVoiceCount());
                logger.recordFrame(fi);
                prevTexEvicts = curEvicts;
            } else {
                ++frameIdx;
            }
            if (remote.isActive()) {
                O3dsRemote::StatusSnapshot rs{};
                rs.frameIdx = frameIdx;
                rs.appState = uint8_t(appState);
                rs.zoneIdx = uint8_t(zoneMgr.currentZoneIndex());
                rs.roomId = int16_t(player.currentRoomId());
                rs.posX = player.feetPos().x;
                rs.posY = player.feetPos().y;
                rs.posZ = player.feetPos().z;
                rs.yawRad = player.yaw();
                rs.hp = prog.health;
                rs.maxHp = prog.maxHealth;
                rs.power = prog.power;
                rs.abilities = prog.abilities;
                rs.fps = fps;
                rs.c3dCpuMs = C3D_GetProcessingTime();
                rs.c3dGpuMs = C3D_GetDrawingTime();
                rs.cmdBufPct = C3D_GetCmdBufUsage() * 100.0f;
                rs.slider3d = slider;
                rs.visChunks = showFrozenWorld ? uint16_t(renderer.visibleChunks()) : 0;
                rs.totChunks = showFrozenWorld ? uint16_t(zoneMgr.zone().numChunks()) : 0;
                rs.tris = nonPlayTris;
                rs.linFreeKB = cachedLinFreeKB;
                rs.vramFreeKB = cachedVramFreeKB;
                rs.appFreeKB = cachedAppFreeKB;
                rs.arenaLinKB = uint32_t(arena.linearUsed() / 1024);
                rs.arenaHeapKB = uint32_t(arena.heapUsed() / 1024);
                rs.bottomMode = uint8_t(bottomMap.mode());
                rs.debugMode = uint8_t(renderer.debugRenderMode());
                remote.updateStatus(rs);
            }
            continue;
        }

        // --- AppState::Playing ---
        playTimeSec += dt;
        if (kDown & KEY_START) {
            audio.playSFX(SfxId::UiSelect, 0.55f);
            remote.recordSfxEvent(1u << 15);
            appState = AppState::PauseMenu;
            skipRecFrame(recStepping);
            continue;
        }

        // Preset 0: Standard (B Jump, Y Atk, R Slide, L Lock/Recenter)
        // Preset 1: Swap B/Y (Y Jump, B Atk, R Slide, L Lock/Recenter)
        // Preset 2: Shoulder Swap (B Jump, Y Atk, L Slide, R Lock/Recenter)
        bool swapBY = (settings.controlPreset == 1);
        bool swapLR = (settings.controlPreset == 2);
        u32 jumpMask  = swapBY ? KEY_Y : KEY_B;
        u32 atkMask   = swapBY ? KEY_B : KEY_Y;
        u32 slideMask = swapLR ? KEY_L : KEY_R;
        u32 lockMask  = swapLR ? KEY_R : KEY_L;

        bool toggleFP = (kHeld & lockMask) && (kDown & KEY_SELECT);
        if (!toggleFP && (kDown & KEY_SELECT)) {
            bottomMap.cycleMode();
            audio.playSFX(SfxId::UiNav, 0.45f);
        }

        // Shortcut for test tools only; players warp from Options > Debug Menu
        if (remote.isActive() && (kHeld & KEY_L) && (kHeld & KEY_R) && bottomMap.mode() == BottomMode::Diagnostics) {
            int nextZ = -1;
            if (kDown & KEY_DRIGHT) nextZ = (zoneMgr.currentZoneIndex() + 1) % ZoneManager::kNumZones;
            if (kDown & KEY_DLEFT)  nextZ = (zoneMgr.currentZoneIndex() + ZoneManager::kNumZones - 1) % ZoneManager::kNumZones;
            if (nextZ >= 0) {
                logger.logGameplay(LogGameplayKind::ZoneWarp, zoneMgr.currentZoneIndex(), nextZ, 0,
                                   ZoneManager::zoneName(nextZ));
                bool warpOk = doZoneTransition(ZoneManager::zoneName(nextZ), "");
                clearInputEdges();
                prevRoomId = -1;
                memRefreshNeeded = true;
                if (!warpOk) {
                    abortToTitle(kZoneLoadError);
                    skipRecFrame(recStepping);
                    continue;
                }
            }
        }

        if (bottomMap.mode() == BottomMode::Diagnostics && touchDown && touch.px >= 248 && touch.py <= 28) {
            renderer.cycleDebugRenderMode();
            audio.playSFX(SfxId::UiNav, 0.45f);
        }

        float touchCamX = 0.0f, touchCamY = 0.0f;
        bottomMap.handleTouch(touchDown, touchHeld, touch.px, touch.py, touchCamX, touchCamY);

        circlePosition cpad{};
        hidCircleRead(&cpad);
        remote.applyCirclePad(cpad);

        PlayerInput pin{};
        if (std::abs(cpad.dx) > 16) pin.moveX = cpad.dx / 156.0f;
        if (std::abs(cpad.dy) > 16) pin.moveY = cpad.dy / 156.0f;
        // Presses stay latched until a tick consumes them (cleared after the tick loop)
        edges.jumpDown     |= (kDown & jumpMask) != 0;
        edges.slideDown    |= (kDown & slideMask) != 0;
        edges.attackDown   |= (kDown & atkMask) != 0;
        edges.throwDown    |= (kDown & KEY_X) != 0;
        edges.interactDown |= (kDown & KEY_A) != 0;
        edgeRecenter       |= (kDown & lockMask) != 0;
        edgeToggleFP       |= toggleFP;
        toggleFP = edgeToggleFP;
        pin.jumpDown     = edges.jumpDown;
        pin.jumpHeld     = (kHeld & jumpMask) != 0;
        pin.slideDown    = edges.slideDown;
        pin.slideHeld    = (kHeld & slideMask) != 0;
        pin.attackDown   = edges.attackDown;
        pin.attackHeld   = (kHeld & atkMask) != 0;
        pin.throwDown    = edges.throwDown;
        pin.healHeld     = (kHeld & KEY_A) != 0;
        pin.interactDown = edges.interactDown;

        float orbitX = touchCamX;
        float orbitY = touchCamY;
        if (kHeld & KEY_DLEFT)  orbitX -= 1.0f;
        if (kHeld & KEY_DRIGHT) orbitX += 1.0f;
        if (kHeld & KEY_DUP)    orbitY += 1.0f;
        if (kHeld & KEY_DDOWN)  orbitY -= 1.0f;
        circlePosition cstick{}; // New 3DS only; always centred on Old 3DS
        hidCstickRead(&cstick);
        if (std::abs(cstick.dx) > kCstickDeadZone) orbitX += cstick.dx / kCstickRange;
        if (std::abs(cstick.dy) > kCstickDeadZone) orbitY += cstick.dy / kCstickRange;
        const float orbitCapX = std::max(1.0f, std::abs(touchCamX)); // touch drags may exceed 1 on their own
        const float orbitCapY = std::max(1.0f, std::abs(touchCamY));
        orbitX = std::clamp(orbitX, -orbitCapX, orbitCapX);
        orbitY = std::clamp(orbitY, -orbitCapY, orbitCapY);
        if (settings.invertY)   orbitY = -orbitY;
        bool recenter = edgeRecenter;

        Vec3 lockTarget{0, 0, 0};
        bool lockOn = false;
        if (kHeld & lockMask) {
            if (keeper.active()) {
                lockTarget = keeper.pos() + Vec3{0.0f, 1.8f, 0.0f};
                lockOn = true;
            } else if (boss.active()) {
                lockTarget = boss.pos() + Vec3{0.0f, 1.25f, 0.0f};
                lockOn = true;
            } else {
                Vec3 camFwd = normalize(cam.target() - cam.pos());
                lockOn = enemies.findLockOnTarget(player.feetPos(), camFwd, lockTarget);
            }
        }
        if (lockOn != prevLockOn) {
            audio.playSFX(lockOn ? SfxId::LockOn : SfxId::LockOff, 0.55f);
            prevLockOn = lockOn;
        }

        constexpr float kFixedDt = 1.0f / 60.0f;
        int maxTicks = 4;
        if (recStepping) {
            accum = kFixedDt * float(remote.recFixedTicks()) + 0.0001f;
            maxTicks = remote.recFixedTicks();
        } else {
            accum += dt;
        }
        int ticks = 0;
        PendingTransition pendingTrans{};
        bool anyHurtThisFrame = false;
        bool zoneLoadFailed = false;
        while (accum >= kFixedDt && ticks < maxTicks) {
            clearInputEdges(); // this tick consumes them through pin/recenter/toggleFP
            PlayerEvents ev{};
            player.update(zoneMgr.zone(), prog, pin, cam.yaw(), kFixedDt, ev,
                          zoneMgr.currentZoneIndex(), actors.dynamicColliders(), actors.dynamicColliderCount());
            cam.update(zoneMgr.zone(), player, orbitX, orbitY, recenter, toggleFP, lockOn, lockTarget,
                       settings.camSensitivity, kFixedDt, actors.dynamicColliders(), actors.dynamicColliderCount());

            ActorPopupEvent popupEv{};
            bool startKeeper = false, saveNow = false;
            actors.update(zoneMgr.zone(), zoneMgr.currentZoneIndex(), player, prog, flags,
                          pin.interactDown, kFixedDt, vfx, audio,
                          pendingTrans, popupEv, startKeeper, saveNow);

            // The trigger locks the arena on every visit; nobody is left to unlock it after the win
            if (startKeeper && bossKeeperDefeated) actors.setEncounterLocked(keeper.encounterId(), false);
            if (startKeeper && !bossKeeperDefeated) {
                bool didLazyIo = keeper.activate(texCache, audio);
                audio.fadeOutTo("audio/bgm_boss_keeper.p3adpcm", 0.25f);
                remote.recordSfxEvent(1u << 17);
                logger.logGameplay(LogGameplayKind::BossStart, 1, int32_t(keeper.hp()), 0, "StrongEyes");
                if (didLazyIo) {
                    resetFrameTimers();
                    break;
                }
            }

            bool hitEnemy = false, enemyHurtP = false, reflected = false;
            enemies.update(zoneMgr.zone(), player, prog, kFixedDt, vfx, audio,
                           actors.dynamicColliders(), actors.dynamicColliderCount(),
                           hitEnemy, enemyHurtP, reflected);

            bool hitKeeper = false, keeperHurtP = false, keeperDefeatedNow = false;
            keeper.update(zoneMgr.zone(), player, prog, kFixedDt, vfx, audio,
                          hitKeeper, keeperHurtP, keeperDefeatedNow);

            bool hitBoss = false, bossHurtP = false, princessDefeatedNow = false;
            boss.update(zoneMgr.zone(), player, prog, kFixedDt, vfx, audio,
                        hitBoss, bossHurtP, princessDefeatedNow);

            // Emit player movement/combat SFX & VFX
            if (ev.stepped) {
                SfxId stepId = (stepVariant == 0) ? SfxId::StepStone1
                             : (stepVariant == 1 ? SfxId::StepStone2 : SfxId::StepStone3);
                stepVariant = (stepVariant + 1) % 3;
                audio.playSFX(stepId, 0.36f, 0.05f);
            }
            if (ev.jumped)      { audio.playSFX(SfxId::Jump, 0.65f, 0.04f); remote.recordSfxEvent(1u << 0); vfx.spawnDust(player.feetPos(), 4); }
            if (ev.landed)      { audio.playSFX(SfxId::Land, 0.50f, 0.05f); remote.recordSfxEvent(1u << 1); vfx.spawnDust(player.feetPos(), 5); }
            if (ev.hardLanded)  { audio.playSFX(SfxId::PlungeLand, 0.72f, 0.04f); remote.recordSfxEvent(1u << 10); vfx.spawnDust(player.feetPos(), 10); }
            if (ev.slid)        { audio.playSFX(SfxId::Slide, 0.62f, 0.04f); remote.recordSfxEvent(1u << 2); vfx.spawnDust(player.feetPos(), 6); }
            if (ev.longJumped)  { audio.playSFX(SfxId::LongJump, 0.72f); remote.recordSfxEvent(1u << 3); vfx.spawnKickRing(player.feetPos()); }
            if (ev.highJumped)  { audio.playSFX(SfxId::HighJump, 0.72f); remote.recordSfxEvent(1u << 11); vfx.spawnKickRing(player.feetPos()); }
            if (ev.backFlipped) { audio.playSFX(SfxId::BackFlip, 0.70f); remote.recordSfxEvent(1u << 12); }
            if (ev.sideFlipped) { audio.playSFX(SfxId::Bunnyhop, 0.72f); }
            if (ev.bunnyhopped) { audio.playSFX(SfxId::Bunnyhop, 0.68f); }
            if (ev.skidded)     { audio.playSFX(SfxId::Skid, 0.52f); vfx.spawnDust(player.feetPos(), 4); }
            if (ev.plunged)     { audio.playSFX(SfxId::PlungeWhoosh, 0.70f); }
            if (ev.plungeLanded){ audio.playSFX(SfxId::PlungeLand, 0.85f); remote.recordSfxEvent(1u << 10); vfx.spawnShards(player.feetPos(), 8, 220, 200, 175); }
            if (ev.ledgeGrabbed){ audio.playSFX(SfxId::LedgeGrab, 0.65f); }
            if (ev.climbed) {
                audio.playSFX((climbVariant & 1) ? SfxId::Climb2 : SfxId::Climb1, 0.48f, 0.05f);
                remote.recordSfxEvent(1u << 13);
                climbVariant ^= 1;
            }
            if (ev.wallKicked) {
                audio.playSFX(SfxId::WallKick, 0.70f, 0.04f);
                audio.playSFX(SfxId::WallJump, 0.65f, 0.04f);
                remote.recordSfxEvent(1u << 4);
                vfx.spawnKickRing(ev.effectPos);
            }
            if (ev.wallRideStarted) { audio.playSFX(SfxId::WallRide, 0.55f); }
            if (ev.attacked) {
                SfxId sw = (ev.atkCombo == 2) ? SfxId::AtkSwish2
                         : (ev.atkCombo == 3 ? SfxId::AtkSwish3 : SfxId::AtkSwish1);
                audio.playSFX(sw, 0.68f, 0.05f);
                uint32_t atkBit = (ev.atkCombo == 2) ? (1u << 6) : (ev.atkCombo == 3 ? (1u << 7) : (1u << 5));
                remote.recordSfxEvent(atkBit);
                bool tier2 = prog.has(Ability::Indignation) && prog.power >= prog.maxPower * 0.5f;
                bool tier3 = prog.has(Ability::Indignation) && prog.power >= prog.maxPower * 0.99f;
                vfx.spawnSlashArc(player.feetPos() + Vec3{0, 0.95f, 0}, player.yaw(), ev.atkCombo, tier2, tier3);
            }
            if (ev.noWeapon)    { audio.playSFX(SfxId::NoWeapon, 0.60f); }
            if (ev.chargeReady) { audio.playSFX(SfxId::ChargeReady, 0.75f); vfx.spawnSparkle(player.feetPos() + Vec3{0, 1.0f, 0}, 6, 255, 225, 110); }
            if (ev.threwWeapon) { audio.playSFX(SfxId::ProjFire, 0.72f); remote.recordSfxEvent(1u << 9); }
            if (ev.healTick)    { audio.playSFX(SfxId::HealStep, 0.55f); }
            if (ev.healed)      { audio.playSFX(SfxId::HealDone, 0.80f); vfx.spawnHealRing(player.feetPos()); }
            if (ev.hurt || enemyHurtP || keeperHurtP || bossHurtP) {
                audio.playSFX(SfxId::HitPlayer, 0.82f);
                anyHurtThisFrame = true;
            }
            if (hitEnemy || hitKeeper || hitBoss) {
                player.addHitstop(0.065f);
                remote.recordSfxEvent(1u << 8);
            }
            if (bossHurtP) {
                remote.recordSfxEvent(1u << 18);
            }
            if (keeperHurtP) {
                remote.recordSfxEvent(1u << 17);
            }
            if (ev.spawnAfterimage && skelOk) {
                C3D_Mtx am;
                Mtx_Identity(&am);
                Mtx_Translate(&am, player.feetPos().x, player.feetPos().y, player.feetPos().z, true);
                Mtx_RotateY(&am, player.yaw(), true);
                vfx.pushAfterimage(am, sybil.skinMatrices(), sybil.numBones(),
                                   ev.afterimageGold ? 1.0f : 0.42f,
                                   ev.afterimageGold ? 0.82f : 0.78f,
                                   ev.afterimageGold ? 0.28f : 1.0f);
            }

            if (keeperDefeatedNow) {
                bossKeeperDefeated = true;
                actors.setEncounterLocked(keeper.encounterId(), false);
                actors.spawnSmallKey(keeper.pos());
                audio.fadeOutTo(ZoneManager::zoneBgmPath(0), 0.50f);
                actors.setToast("Strong Eyes Defeated!", 3.2f);
                logger.logGameplay(LogGameplayKind::BossDefeat, 1, int32_t(playTimeSec), 0, "StrongEyes");
                writeCurrentSave();
            }

            if (princessDefeatedNow) {
                bossPrincessDefeated = true;
                logger.logGameplay(LogGameplayKind::BossDefeat, 2, int32_t(playTimeSec), 0, "ThePrincess");
                // The toast is not visible on the ending screens: tell the player at the title instead
                clearSaveFailed = !writeCurrentSave();
                menus.setEndingStats(playTimeSec, countBits(prog.abilities),
                                     prog.majorKeyCount(),
                                     countFoundNotes(prog, notes.count()), notes.placedCount());
                audio.fadeOutTo("audio/bgm_title.p3adpcm", 0.6f);
                appState = AppState::Ending;
                break;
            }

            if (saveNow) {
                writeCurrentSave();
            }

            if (popupEv.kind != ActorPopupEvent::None) {
                if (popupEv.kind == ActorPopupEvent::Note) {
                    prog.collectNote(popupEv.id);
                }
                LogGameplayKind gk = (popupEv.kind == ActorPopupEvent::Upgrade) ? LogGameplayKind::Upgrade
                                   : (popupEv.kind == ActorPopupEvent::HeartPiece) ? LogGameplayKind::HeartPiece
                                   : (popupEv.kind == ActorPopupEvent::Note) ? LogGameplayKind::Note
                                   : LogGameplayKind::Dialogue;
                logger.logGameplay(gk, popupEv.id, zoneMgr.currentZoneIndex(), player.currentRoomId(), popupEv.title);
                menus.showPopup(popupEv);
                appState = AppState::Popup;
                break;
            }

            if (ev.died || prog.health <= 0) {
                audio.playSFX(SfxId::PlayerDie, 0.88f);
                logger.logGameplay(LogGameplayKind::PlayerDie, zoneMgr.currentZoneIndex(),
                                   player.currentRoomId(), int32_t(prog.health), "Died");
                prog.health = prog.maxHealth;
                prog.power = prog.maxPower;
                if (!doZoneTransition(flags.respawnZone, "")) {
                    zoneLoadFailed = true;
                    break;
                }
                // Saves from older versions can pair a chair position with another zone's name.
                // Without a chair there, stay at the zone's own spawn instead of falling into the void.
                if (flags.hasRespawn && !actors.isRestPoint(flags.respawnPos)) {
                    flags.hasRespawn = false;
                    flags.respawnPos = player.feetPos();
                    flags.respawnYaw = player.yaw();
                }
                player.init(flags.respawnPos, flags.respawnYaw);
                player.updateCurrentRoom(zoneMgr.zone(), prog, zoneMgr.currentZoneIndex());
                cam.init(flags.respawnYaw);
                actors.resetTransitionAnchor(player.feetPos());
                audio.playSFX(SfxId::PlayerRez, 0.82f);
                actors.setToast("Respawned at Last Chair", 2.4f);
                logger.logGameplay(LogGameplayKind::Respawn, zoneMgr.currentZoneIndex(),
                                   0, 0, flags.respawnZone);
                prevRoomId = -1;
                memRefreshNeeded = true;
                break;
            }

            if (pendingTrans.triggered) {
                zoneLoadFailed = !doZoneTransition(pendingTrans.targetZone, pendingTrans.startTag);
                prevRoomId = -1;
                memRefreshNeeded = true;
                break;
            }

            pin.jumpDown = false;
            pin.slideDown = false;
            pin.attackDown = false;
            pin.throwDown = false;
            pin.interactDown = false;
            recenter = false;
            toggleFP = false;
            accum -= kFixedDt;
            ++ticks;
        }
        if (zoneLoadFailed) {
            abortToTitle(kZoneLoadError);
            memRefreshNeeded = true;
            skipRecFrame(recStepping);
            continue;
        }
        u64 tAfterSim = svcGetSystemTick();

        if (anyHurtThisFrame) {
            logger.logGameplay(LogGameplayKind::PlayerHurt, zoneMgr.currentZoneIndex(),
                               prog.health, prog.maxHealth, animName(player.animState()));
        }
        int curRoom = player.currentRoomId();
        if (curRoom != prevRoomId) {
            logger.logRoomChange(zoneMgr.currentZoneIndex(), prevRoomId, curRoom,
                                 player.feetPos().x, player.feetPos().y, player.feetPos().z);
            prevRoomId = curRoom;
        }

        // Smooth dark-room lighting transition with 0.35m exit hysteresis (Dungeon BP_LightTransition_C)
        {
            const P3ZLightTransition* lts = zoneMgr.zone().lightTransitions();
            uint32_t nlt = zoneMgr.zone().numLightTransitions();
            Vec3 p = player.feetPos();
            if (activeLightTransIdx >= 0 && uint32_t(activeLightTransIdx) < nlt) {
                const auto& cur = lts[activeLightTransIdx];
                if (std::abs(p.x - cur.pos[0]) > cur.extent[0] + 0.35f ||
                    std::abs(p.y - cur.pos[1]) > cur.extent[1] + 0.35f ||
                    std::abs(p.z - cur.pos[2]) > cur.extent[2] + 0.35f) {
                    activeLightTransIdx = -1;
                }
            }
            for (uint32_t i = 0; i < nlt; ++i) {
                if (std::abs(p.x - lts[i].pos[0]) <= lts[i].extent[0] &&
                    std::abs(p.y - lts[i].pos[1]) <= lts[i].extent[1] &&
                    std::abs(p.z - lts[i].pos[2]) <= lts[i].extent[2]) {
                    if (activeLightTransIdx < 0 ||
                        lts[i].targetIntensity < lts[activeLightTransIdx].targetIntensity) {
                        activeLightTransIdx = (int)i;
                    }
                }
            }
            float targetDark = (activeLightTransIdx >= 0) ? lts[activeLightTransIdx].targetIntensity : 1.0f;
            float curDark = renderer.darkRoomMul();
            renderer.setDarkRoomMul(curDark + (targetDark - curDark) * std::min(1.0f, dt * 2.5f));
        }

        if (zoneFadeInTimer > 0.0f) {
            zoneFadeInTimer = std::max(0.0f, zoneFadeInTimer - dt);
        }

        audio.updateListener(cam.pos(), cam.rightVec());
        audio.update(dt);
        if (audio.consumeBgmLoaded()) {
            prevMs = osGetTime();
            prevFrameTick = svcGetSystemTick();
            accum = 0.0f;
        }

        if (skelOk) {
            PlayerAnimState st = player.animState();
            sybil.evalPose(&anims[(int)st], player.animTime(), isLoopingAnim(st), dt, settings.retroAnimFps);
        }

        vfx.update(dt);
        u64 tAfterAudAnimVfx = svcGetSystemTick();

        Vec3 cp = cam.pos();
        Vec3 ct = cam.target();
        C3D_Mtx view, sybilModel, camPosMtx;
        Mtx_LookAt(&view, FVec3_New(cp.x, cp.y, cp.z), FVec3_New(ct.x, ct.y, ct.z), FVec3_New(0.0f, 1.0f, 0.0f), false);
        Mtx_Identity(&sybilModel);
        Mtx_Translate(&sybilModel, player.feetPos().x, player.feetPos().y, player.feetPos().z, true);
        Mtx_RotateY(&sybilModel, player.yaw(), true);
        Mtx_Identity(&camPosMtx);
        Mtx_Translate(&camPosMtx, cp.x, cp.y, cp.z, true);

        float slider = osGet3DSliderState();
        float iod = slider * kBaseMaxIOD * settings.depthScale;
        float fov = cam.fovDeg();
        float farZ = zoneMgr.zone().ambience().farZ;

        float lockSx = 200.0f, lockSy = 120.0f;
        bool lockVisible = lockOn && PlayerCamera::projectToScreen(lockTarget, view, fov, C3D_AspectRatioTop, lockSx, lockSy);

        bool anyBoss = keeper.active() || boss.active();
        const char* bossName = keeper.active() ? "Strong Eyes" : (boss.active() ? "The Princess" : "");
        float bossHp = keeper.active() ? keeper.hp() : (boss.active() ? boss.hp() : 0.0f);
        float bossMaxHp = keeper.active() ? keeper.maxHp() : (boss.active() ? boss.maxHp() : 1.0f);
        Vec3 bossPos = keeper.active() ? keeper.pos() : boss.pos();

        renderer.prepareFrame(zoneMgr.zone(), view, cp, fov, kNearZ, farZ, iod, kScreenDist, actors, enemies);
        texCache.flushPendingLoads();
        u64 tAfterCullTex = svcGetSystemTick();

        u64 tAfterFrameBegin = tAfterCullTex;
        u64 tAfterLeft = tAfterCullTex;
        u64 tAfterRight = tAfterCullTex;
        if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
            tAfterFrameBegin = svcGetSystemTick();
            vfx.buildBillboards(cam.rightVec(), cam.upVec());
            tAfterLeft = tAfterFrameBegin;
            tAfterRight = tAfterFrameBegin;

            renderer.renderEye(targetLeft, zoneMgr.zone(), sybil, props, vfx, actors, enemies, keeper, boss,
                               sybilModel, camPosMtx, cp, view,
                               prog.has(Ability::DreamBreaker), prog.has(Ability::AscendantLight),
                               player.thrownWeapon().active, player.thrownWeapon(),
                               fov, kNearZ, farZ, -iod, kScreenDist, texCache, cam.shouldHidePlayer());
            prepareC2D(true);
            C2D_SceneBegin(targetLeft);
            topHud.draw(uiAtlas, fontDisplay, fontBody, prog, player, cam.firstPerson(),
                        lockVisible, lockSx, lockSy, worldTimeSec,
                        actors.interactPrompt(), actors.toastText(),
                        anyBoss, bossName, bossHp, bossMaxHp,
                        actors.trialActive(), actors.trialTimer(), actors.trialGatesPassed(),
                        actors.trialGatesTotal(), actors.trialGoalGold(),
                        !audio.dspAvailable(), actors.transitionHint());
            if (zoneFadeInTimer > 0.0f) {
                u8 fa = (u8)std::clamp(int((zoneFadeInTimer / 0.25f) * 255.0f), 0, 255);
                C2D_DrawRectSolid(0.0f, 0.0f, 1.0f, 400.0f, 240.0f, C2D_Color32(10, 7, 18, fa));
            }
            C2D_Flush();
            tAfterLeft = svcGetSystemTick();
            tAfterRight = tAfterLeft;

            if (iod > 0.0f) {
                C3D_FrameSplit(0);
                renderer.renderEye(targetRight, zoneMgr.zone(), sybil, props, vfx, actors, enemies, keeper, boss,
                                   sybilModel, camPosMtx, cp, view,
                                   prog.has(Ability::DreamBreaker), prog.has(Ability::AscendantLight),
                                   player.thrownWeapon().active, player.thrownWeapon(),
                                   fov, kNearZ, farZ, +iod, kScreenDist, texCache, cam.shouldHidePlayer());
                prepareC2D(true);
                C2D_SceneBegin(targetRight);
                topHud.draw(uiAtlas, fontDisplay, fontBody, prog, player, cam.firstPerson(),
                            lockVisible, lockSx, lockSy, worldTimeSec,
                            actors.interactPrompt(), actors.toastText(),
                            anyBoss, bossName, bossHp, bossMaxHp,
                            actors.trialActive(), actors.trialTimer(), actors.trialGatesPassed(),
                            actors.trialGatesTotal(), actors.trialGoalGold(),
                            !audio.dspAvailable(), actors.transitionHint());
                if (zoneFadeInTimer > 0.0f) {
                    u8 fa = (u8)std::clamp(int((zoneFadeInTimer / 0.25f) * 255.0f), 0, 255);
                    C2D_DrawRectSolid(0.0f, 0.0f, 1.0f, 400.0f, 240.0f, C2D_Color32(10, 7, 18, fa));
                }
                C2D_Flush();
                tAfterRight = svcGetSystemTick();
            }

            C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x12, 0x0D, 0x1E), 0);
            prepareC2D(false);
            C2D_SceneBegin(targetBottom);

            char diagBuf[640];
            char logStatus[24];
            char netStatus[32];
            logger.formatDiagStatus(logStatus, sizeof(logStatus));
            remote.formatDiagStatus(netStatus, sizeof(netStatus));
            Vec3 p = player.feetPos();
            std::snprintf(
                diagBuf, sizeof(diagBuf),
                "%s (Tr:%lu) | En:%d\n"
                "FPS:%.1f CPU:%.2fms GPU:%.2fms\n"
                "3D:%.2f Ch:%lu/%lu Tris:%lu\n"
                "Pos:(%.1f,%.1f,%.1f) %s %s\n"
                "Arena L:%lu/%luK H:%lu/%luK\n"
                "Free:%luK Lin:%luK VRAM:%luK\n"
                "SFX:%d(%luK) SDLog:%s\n"
                "Net:%s RDBG:%s\n"
                "[Start]Pause%s",
                zoneMgr.currentZoneName(),
                (unsigned long)zoneMgr.transitionCount(),
                enemies.aliveCount(),
                fps, C3D_GetProcessingTime(), C3D_GetDrawingTime(),
                slider, (unsigned long)renderer.visibleChunks(), (unsigned long)zoneMgr.zone().numChunks(),
                (unsigned long)(renderer.drawnTriangles() + sybil.totalTriangles()),
                p.x, p.y, p.z, player.grounded() ? "Gnd" : "Air", animName(player.animState()),
                (unsigned long)(arena.linearUsed() / 1024), (unsigned long)(arena.linearCap() / 1024),
                (unsigned long)(arena.heapUsed() / 1024), (unsigned long)(arena.heapCap() / 1024),
                (unsigned long)(cachedAppFreeKB),
                (unsigned long)(cachedLinFreeKB),
                (unsigned long)(cachedVramFreeKB),
                audio.sfxLoadedCount(),
                (unsigned long)(audio.sfxLinearBytes() / 1024),
                logStatus,
                netStatus,
                renderer.debugRenderModeName(),
                remote.isActive() ? " [L+R+DP]Warp" : ""
            );
            bottomMap.draw(zoneMgr.zone(), player, prog, diagBuf, settings.mapRevealAssist, anyBoss, bossPos);
            C2D_Flush();
            remote.prepareFrameEndCapture(slider);
            C3D_FrameEnd(0);
            if (remote.onFrameEnd(slider, frameIdx, uint8_t(appState),
                                  uint8_t(zoneMgr.currentZoneIndex()),
                                  int16_t(player.currentRoomId()),
                                  uint16_t(std::clamp(int(fps * 10.0f), 0, 9999)))) {
                resetFrameTimers();
            }
        }
        u64 tAfterEnd = svcGetSystemTick();

        if (logger.isActive()) {
            CollisionFrameStats cfs = collisionConsumeFrameStats();
            uint32_t curEvicts = texCache.evictionCount();
            Vec3 p = player.feetPos();
            Vec3 v = player.velocity();
            uint16_t flags16 = LFF_IN_GAME |
                               (player.grounded() ? LFF_GROUNDED : 0) |
                               (player.isSliding() ? LFF_SLIDING : 0) |
                               (player.isWallRiding() ? LFF_WALLRIDING : 0) |
                               (player.isOnPole() ? LFF_ONPOLE : 0) |
                               (player.isLedgeGrabbing() ? LFF_LEDGEGRAB : 0) |
                               (cam.firstPerson() ? LFF_FIRSTPERSON : 0) |
                               (lockOn ? LFF_LOCKON : 0) |
                               (anyBoss ? LFF_BOSS_ACTIVE : 0) |
                               (actors.trialActive() ? LFF_TRIAL_ACTIVE : 0) |
                               (iod > 0.0f ? LFF_STEREO : 0) |
                               (player.inHitstop() ? LFF_HITSTOP : 0) |
                               (player.isPlunging() ? LFF_PLUNGING : 0);

            O3dsLogger::FrameInput fi{};
            fi.frameIdx = ++frameIdx;
            fi.appState = uint8_t(appState);
            fi.zoneIdx = uint8_t(zoneMgr.currentZoneIndex());
            fi.roomId = int16_t(player.currentRoomId());
            fi.dtUs = rawFrameDtUs;
            fi.fpsX10 = uint16_t(std::clamp(int(fps * 10.0f), 0, 9999));
            fi.simTicks = uint8_t(ticks);
            fi.bottomMode = uint8_t(bottomMap.mode());
            fi.tInput = uint32_t(tAfterInput - tLoopStart);
            fi.tSim = uint32_t(tAfterSim - tAfterInput);
            fi.tAudAnimVfx = uint32_t(tAfterAudAnimVfx - tAfterSim);
            fi.tCullTex = uint32_t(tAfterCullTex - tAfterAudAnimVfx);
            fi.tFrameWait = uint32_t(tAfterFrameBegin - tAfterCullTex);
            fi.tSubmitL = uint32_t(tAfterLeft - tAfterFrameBegin);
            fi.tSubmitR = uint32_t(tAfterRight - tAfterLeft);
            fi.tBottomEnd = uint32_t(tAfterEnd - tAfterRight);
            fi.c3dCpuX100 = uint16_t(std::clamp(int(C3D_GetProcessingTime() * 100.0f), 0, 65535));
            fi.c3dGpuX100 = uint16_t(std::clamp(int(C3D_GetDrawingTime() * 100.0f), 0, 65535));
            fi.cmdBufX1000 = uint16_t(std::clamp(int(C3D_GetCmdBufUsage() * 1000.0f), 0, 1000));
            fi.sliderX100 = uint16_t(std::clamp(int(slider * 100.0f), 0, 100));
            fi.visChunks = uint16_t(renderer.visibleChunks());
            fi.visTrans = uint16_t(renderer.visibleTransChunks());
            fi.totChunks = uint16_t(zoneMgr.zone().numChunks());
            fi.tris = renderer.drawnTriangles() + sybil.totalTriangles();
            fi.texLoaded = uint16_t(texCache.loadedCount());
            fi.texVramKB = uint16_t(texCache.vramUsed() / 1024);
            fi.texEvictsDelta = uint16_t(curEvicts - prevTexEvicts);
            fi.texFlushed = uint16_t(texCache.lastFlushCount());
            fi.texLinFb = uint16_t(texCache.linearFallbackActive());
            fi.vfxParts = uint16_t(vfx.activeParticleCount());
            fi.enemies = uint8_t(enemies.aliveCount());
            fi.dynCols = uint8_t(actors.dynamicColliderCount());
            fi.bvhQueries = uint16_t(std::min<uint32_t>(cfs.bvhQueries, 0xFFFFu));
            fi.bvhTris = uint16_t(std::min<uint32_t>(cfs.bvhTris, 0xFFFFu));
            fi.bvhOverflows = uint8_t(std::min<uint32_t>(cfs.bvhOverflows, 255u));
            fi.posX_cm = int32_t(p.x * 100.0f);
            fi.posY_cm = int32_t(p.y * 100.0f);
            fi.posZ_cm = int32_t(p.z * 100.0f);
            fi.velX_cm = int16_t(std::clamp(int(v.x * 100.0f), -32767, 32767));
            fi.velY_cm = int16_t(std::clamp(int(v.y * 100.0f), -32767, 32767));
            fi.velZ_cm = int16_t(std::clamp(int(v.z * 100.0f), -32767, 32767));
            fi.yawX10 = int16_t(std::clamp(int(player.yaw() * 572.9578f), -32767, 32767));
            fi.fovX10 = uint16_t(std::clamp(int(fov * 10.0f), 0, 65535));
            fi.flags = flags16;
            fi.animState = uint8_t(player.animState());
            fi.hp = uint8_t(std::clamp(prog.health, 0, 255));
            fi.maxHp = uint8_t(std::clamp(prog.maxHealth, 0, 255));
            fi.pwrX2 = uint8_t(std::clamp(int(prog.power * 2.0f), 0, 255));
            fi.appFreeKB = cachedAppFreeKB;
            fi.linFreeKB = cachedLinFreeKB;
            fi.vramFreeKB = cachedVramFreeKB;
            fi.arenaLinKB = uint32_t(arena.linearUsed() / 1024);
            fi.arenaHeapKB = uint32_t(arena.heapUsed() / 1024);
            fi.bgmRefills = uint8_t(std::min<uint32_t>(audio.consumeBgmRefills(), 255));
            fi.sfxVoices = uint8_t(audio.activeVoiceCount());
            logger.recordFrame(fi);
            prevTexEvicts = curEvicts;
        } else {
            ++frameIdx;
        }
        if (remote.isActive()) {
            O3dsRemote::StatusSnapshot rs{};
            rs.frameIdx = frameIdx;
            rs.appState = uint8_t(appState);
            rs.zoneIdx = uint8_t(zoneMgr.currentZoneIndex());
            rs.roomId = int16_t(player.currentRoomId());
            rs.posX = player.feetPos().x;
            rs.posY = player.feetPos().y;
            rs.posZ = player.feetPos().z;
            rs.velX = player.velocity().x;
            rs.velY = player.velocity().y;
            rs.velZ = player.velocity().z;
            rs.yawRad = player.yaw();
            rs.grounded = player.grounded();
            rs.animState = uint8_t(player.animState());
            rs.hp = prog.health;
            rs.maxHp = prog.maxHealth;
            rs.power = prog.power;
            rs.abilities = prog.abilities;
            rs.fps = fps;
            rs.c3dCpuMs = C3D_GetProcessingTime();
            rs.c3dGpuMs = C3D_GetDrawingTime();
            rs.cmdBufPct = C3D_GetCmdBufUsage() * 100.0f;
            rs.slider3d = slider;
            rs.visChunks = uint16_t(renderer.visibleChunks());
            rs.totChunks = uint16_t(zoneMgr.zone().numChunks());
            rs.tris = renderer.drawnTriangles() + sybil.totalTriangles();
            rs.linFreeKB = cachedLinFreeKB;
            rs.vramFreeKB = cachedVramFreeKB;
            rs.appFreeKB = cachedAppFreeKB;
            rs.arenaLinKB = uint32_t(arena.linearUsed() / 1024);
            rs.arenaHeapKB = uint32_t(arena.heapUsed() / 1024);
            rs.bottomMode = uint8_t(bottomMap.mode());
            rs.debugMode = uint8_t(renderer.debugRenderMode());
            remote.updateStatus(rs);
        }
    }

    remote.shutdown();
    // Finish the log first: nothing may be freed while the writer thread is still running
    logger.beginShutdown();
    if (!logger.waitStopped(kExitNoticeDelayNs)) {
        C3D_FrameSync();
        if (C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
            C3D_RenderTargetClear(targetLeft, C3D_CLEAR_COLOR, rgb565Clear(0x0A, 0x07, 0x12), 0);
            C3D_RenderTargetClear(targetRight, C3D_CLEAR_COLOR, rgb565Clear(0x0A, 0x07, 0x12), 0);
            C3D_RenderTargetClear(targetBottom, C3D_CLEAR_COLOR, rgb565Clear(0x0A, 0x07, 0x12), 0);
            prepareC2D(false);
            C2D_SceneBegin(targetBottom);
            fontBody.drawCentered("Saving log...", 160.0f, 112.0f, 1.0f, 0.95f, C2D_Color32(215, 195, 145, 220));
            C2D_Flush();
            C3D_FrameEnd(0);
        }
        C3D_FrameSync();
    }
    logger.shutdown();

    menus.shutdown();
    bottomMap.shutdown();
    topHud.shutdown();
    boss.shutdown();
    keeper.shutdown();
    enemies.shutdownGraphics();
    actors.shutdownGraphics();
    renderer.shutdown();
    audio.shutdown();
    for (int i = 0; i < (int)PlayerAnimState::Count; ++i) anims[i].clear();
    titleFloatAnim.clear();
    titleSybil.shutdown();
    sybil.shutdown();
    fontBody.shutdown();
    fontDisplay.shutdown();
    uiAtlas.shutdown();
    vfx.shutdown();
    props.shutdown();
    texCache.shutdown();
    arena.shutdown();

    C3D_RenderTargetDelete(targetBottom);
    C3D_RenderTargetDelete(targetRight);
    C3D_RenderTargetDelete(targetLeft);

    if (R_SUCCEEDED(romfsRc)) romfsExit();
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
