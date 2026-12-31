#include "audio.h"
#include "asset_path.h"
#include "o3ds_logger.h"
#include "thread_util.h"
#include <cstring>
#include <cmath>
#include <algorithm>

namespace {
char sSfxIoBuf[32768];

constexpr const char* kSfxPaths[AudioSystem::kNumSfx] = {
    // Movement (0..14)
    "audio/sfx_jump.p3adpcm",
    "audio/sfx_land.p3adpcm",
    "audio/sfx_slide.p3adpcm",
    "audio/sfx_longjump.p3adpcm",
    "audio/sfx_highjump.p3adpcm",
    "audio/sfx_backflip.p3adpcm",
    "audio/sfx_plunge_whoosh.p3adpcm",
    "audio/sfx_plunge_land.p3adpcm",
    "audio/sfx_wallkick.p3adpcm",
    "audio/sfx_walljump.p3adpcm",
    "audio/sfx_wallride.p3adpcm",
    "audio/sfx_wall_bad.p3adpcm",
    "audio/sfx_ledgegrab.p3adpcm",
    "audio/sfx_bunnyhop.p3adpcm",
    "audio/sfx_skid.p3adpcm",
    // Footsteps (15..20)
    "audio/sfx_step_stone1.p3adpcm",
    "audio/sfx_step_stone2.p3adpcm",
    "audio/sfx_step_stone3.p3adpcm",
    "audio/sfx_step_water.p3adpcm",
    "audio/sfx_climb1.p3adpcm",
    "audio/sfx_climb2.p3adpcm",
    // Combat (21..29)
    "audio/sfx_atk_swish1.p3adpcm",
    "audio/sfx_atk_swish2.p3adpcm",
    "audio/sfx_atk_swish3.p3adpcm",
    "audio/sfx_hit_enemy.p3adpcm",
    "audio/sfx_charge_ready.p3adpcm",
    "audio/sfx_proj_fire.p3adpcm",
    "audio/sfx_reflect.p3adpcm",
    "audio/sfx_guard.p3adpcm",
    "audio/sfx_no_weapon.p3adpcm",
    // Player status (30..34)
    "audio/sfx_heal_step.p3adpcm",
    "audio/sfx_heal_done.p3adpcm",
    "audio/sfx_hit_player.p3adpcm",
    "audio/sfx_player_die.p3adpcm",
    "audio/sfx_player_rez.p3adpcm",
    // Regular enemies (35..41)
    "audio/sfx_enemy_die.p3adpcm",
    "audio/sfx_horn_blow.p3adpcm",
    "audio/sfx_maid_cast.p3adpcm",
    "audio/sfx_statue_step.p3adpcm",
    "audio/sfx_statue_swing.p3adpcm",
    "audio/sfx_ward_charge.p3adpcm",
    "audio/sfx_ward_fire.p3adpcm",
    // Boss 1: Keeper (42..45)
    "audio/sfx_keeper_howl.p3adpcm",
    "audio/sfx_keeper_slam.p3adpcm",
    "audio/sfx_keeper_embed.p3adpcm",
    "audio/sfx_keeper_fall.p3adpcm",
    // Boss 2: Princess (46..52)
    "audio/sfx_princess_shot.p3adpcm",
    "audio/sfx_princess_rapid.p3adpcm",
    "audio/sfx_princess_hurt.p3adpcm",
    "audio/sfx_princess_charge.p3adpcm",
    "audio/sfx_princess_spin.p3adpcm",
    "audio/sfx_princess_clap.p3adpcm",
    "audio/sfx_vortex_open.p3adpcm",
    // World actors (53..65)
    "audio/sfx_save.p3adpcm",
    "audio/sfx_upgrade_get.p3adpcm",
    "audio/sfx_key_get.p3adpcm",
    "audio/sfx_switch_hit.p3adpcm",
    "audio/sfx_door_slide.p3adpcm",
    "audio/sfx_door_stop.p3adpcm",
    "audio/sfx_bubble_pop.p3adpcm",
    "audio/sfx_bubble_break.p3adpcm",
    "audio/sfx_rock_break.p3adpcm",
    "audio/sfx_glass_break.p3adpcm",
    "audio/sfx_axe_whoosh.p3adpcm",
    "audio/sfx_stalactite.p3adpcm",
    "audio/sfx_trial_gate.p3adpcm",
    // Environment (66)
    "audio/sfx_mirror_first.p3adpcm",
    // UI / System (67..74)
    "audio/sfx_ui_nav.p3adpcm",
    "audio/sfx_ui_select.p3adpcm",
    "audio/sfx_ui_cancel.p3adpcm",
    "audio/sfx_lock_on.p3adpcm",
    "audio/sfx_lock_off.p3adpcm",
    "audio/sfx_delete_save.p3adpcm",
    "audio/sfx_dialogue_end.p3adpcm",
    "audio/sfx_start_game.p3adpcm",
};

bool isKeeperBank(int idx) { return idx >= (int)SfxId::KeeperHowl && idx <= (int)SfxId::KeeperFall; }
bool isPrincessBank(int idx) { return idx >= (int)SfxId::PrincessShot && idx <= (int)SfxId::VortexOpen; }
} // namespace

bool AudioSystem::init() {
    ndspRc_ = ndspInit();
    dspOk_ = R_SUCCEEDED(ndspRc_);
    O3dsLogger::instance().logAudio(LogAudioKind::DspInit, int32_t(ndspRc_), dspOk_ ? 1u : 0u, 0u, "");
    if (!dspOk_) return false;

    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    bgmRamBuf_ = (uint8_t*)linearAlloc(kBgmRamCapBytes);
    if (!bgmRamBuf_) {
        O3dsLogger::instance().logAssetError("Audio::bgm_ram_oom", int32_t(kBgmRamCapBytes), "bgmRamBuf_");
    }
    for (int i = 0; i < kBgmStreamSlots; ++i) {
        bgmStreamBuf_[i] = nullptr;
        bgmSlotState_[i].store(0, std::memory_order_relaxed);
    }

    // Load global 64-cue SFX bank; keep Keeper (4 cues) & Princess (7 cues) lazy-loaded
    for (int i = 0; i < kNumSfx; ++i) {
        if (!isKeeperBank(i) && !isPrincessBank(i)) {
            if (!loadSfxFile(i, kSfxPaths[i])) ++sfxFailCount_;
        }
    }
    return true;
}

void AudioSystem::muteAndClearChn(int chn) {
    if (!dspOk_) return;
    float zeroMix[12] = {0};
    ndspChnSetMix(chn, zeroMix);
    ndspChnWaveBufClear(chn);
}

void AudioSystem::stopBgmStreamThread() {
    if (bgmThread_) {
        bgmThreadStop_.store(true, std::memory_order_release);
        LightEvent_Signal(&bgmWake_);
        // The thread reads into the buffers freed below: never free them while it is alive
        if (!threadEnded(bgmThread_, kThreadStopTimeoutNs)) exitProcessNow();
        threadFree(bgmThread_);
        bgmThread_ = nullptr;
    }
    for (int i = 0; i < kBgmStreamSlots; ++i) {
        if (bgmStreamBuf_[i]) {
            linearFree(bgmStreamBuf_[i]);
            bgmStreamBuf_[i] = nullptr;
        }
        bgmSlotBytes_[i] = 0;
        bgmSlotSamples_[i] = 0;
        bgmSlotLoopStart_[i] = false;
        bgmSlotState_[i].store(0, std::memory_order_relaxed);
    }
}

void AudioSystem::shutdown() {
    stopBGM();
    if (bgmRamBuf_) { linearFree(bgmRamBuf_); bgmRamBuf_ = nullptr; }
    for (int v = 0; v < kNumVoices; ++v) {
        if (dspOk_) muteAndClearChn(kFirstVoiceChn + v);
        voices_[v].active = false;
    }
    for (int i = 0; i < kNumSfx; ++i) {
        unloadSfx(i);
    }
    if (dspOk_) {
        ndspExit();
        dspOk_ = false;
    }
}

bool AudioSystem::loadSfxFile(int idx, const char* assetPath) {
    if (idx < 0 || idx >= kNumSfx) return false;
    if (sfx_[idx].loaded) return true;
    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    FILE* f = std::fopen(fullPath, "rb");
    if (!f) {
        O3dsLogger::instance().logAssetError("Audio::sfx_open", idx, fullPath);
        return false;
    }
    std::setvbuf(f, sSfxIoBuf, _IOFBF, sizeof(sSfxIoBuf));

    SfxSample& s = sfx_[idx];
    if (std::fread(&s.hdr, sizeof(s.hdr), 1, f) != 1 || std::memcmp(s.hdr.magic, "P3AD", 4) != 0) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("Audio::sfx_hdr", idx, fullPath);
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    long total = std::ftell(f);
    if (total <= (long)sizeof(P3ADHeader)) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("Audio::sfx_size", idx, fullPath);
        return false;
    }
    s.dataBytes = (uint32_t)(total - sizeof(P3ADHeader));
    s.buf = (uint8_t*)linearAlloc(s.dataBytes);
    if (!s.buf) {
        std::fclose(f);
        O3dsLogger::instance().logAssetError("Audio::sfx_oom", int32_t(s.dataBytes), fullPath);
        return false;
    }

    std::fseek(f, sizeof(P3ADHeader), SEEK_SET);
    if (std::fread(s.buf, 1, s.dataBytes, f) != s.dataBytes) {
        linearFree(s.buf);
        s.buf = nullptr;
        s.dataBytes = 0;
        std::fclose(f);
        O3dsLogger::instance().logAssetError("Audio::sfx_read", idx, fullPath);
        return false;
    }
    std::fclose(f);
    DSP_FlushDataCache(s.buf, s.dataBytes);
    sfxLinearBytes_ += s.dataBytes;
    s.loaded = true;
    return true;
}

void AudioSystem::unloadSfx(int idx) {
    if (idx < 0 || idx >= kNumSfx || !sfx_[idx].loaded) return;
    if (sfx_[idx].buf) {
        if (sfxLinearBytes_ >= sfx_[idx].dataBytes) sfxLinearBytes_ -= sfx_[idx].dataBytes;
        else sfxLinearBytes_ = 0;
        linearFree(sfx_[idx].buf);
        sfx_[idx].buf = nullptr;
    }
    sfx_[idx].dataBytes = 0;
    sfx_[idx].loaded = false;
}

void AudioSystem::loadBossBank(int bank) {
    if (!dspOk_ || bank == activeBossBank_) return;
    // Clear any voices referencing boss buffers before freeing linear memory
    for (int v = 0; v < kNumVoices; ++v) {
        if (voices_[v].active) muteAndClearChn(kFirstVoiceChn + v);
        voices_[v].active = false;
    }
    if (activeBossBank_ == 1) {
        for (int i = (int)SfxId::KeeperHowl; i <= (int)SfxId::KeeperFall; ++i) unloadSfx(i);
    } else if (activeBossBank_ == 2) {
        for (int i = (int)SfxId::PrincessShot; i <= (int)SfxId::VortexOpen; ++i) unloadSfx(i);
    }
    activeBossBank_ = 0;
    if (bank == 1) {
        for (int i = (int)SfxId::KeeperHowl; i <= (int)SfxId::KeeperFall; ++i) loadSfxFile(i, kSfxPaths[i]);
        activeBossBank_ = 1;
    } else if (bank == 2) {
        for (int i = (int)SfxId::PrincessShot; i <= (int)SfxId::VortexOpen; ++i) loadSfxFile(i, kSfxPaths[i]);
        activeBossBank_ = 2;
    }
    O3dsLogger::instance().logAudio(LogAudioKind::BossBank, 0, uint32_t(activeBossBank_),
                                    uint32_t(sfxLinearBytes_ / 1024), "");
}

int AudioSystem::sfxLoadedCount() const {
    int c = 0;
    for (int i = 0; i < kNumSfx; ++i) if (sfx_[i].loaded) ++c;
    return c;
}

int AudioSystem::activeVoiceCount() const {
    int c = 0;
    for (int v = 0; v < kNumVoices; ++v) if (voices_[v].active) ++c;
    return c;
}

void AudioSystem::applyBgmMix() {
    if (!dspOk_ || !bgmActive_) return;
    float v = bgmVol_ * bgmGain_;
    float mix[12] = {0};
    mix[0] = v;
    mix[1] = v;
    ndspChnSetMix(kBgmChn, mix);
}

bool AudioSystem::startBGM(const char* assetPath) {
    if (!dspOk_ || !assetPath) return false;
    startDelayTimer_ = 0.0f;
    fadeState_ = BgmFade::None;
    bgmGain_ = 1.0f;
    pendingBgmPath_[0] = '\0';

    if (bgmActive_ && std::strcmp(curBgmPath_, assetPath) == 0) {
        applyBgmMix();
        return true;
    }

    stopBGM();

    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    bgmFile_ = std::fopen(fullPath, "rb");
    if (!bgmFile_) {
        O3dsLogger::instance().logAssetError("Audio::bgm_open", 1, fullPath);
        return false;
    }
    static char sBgmIoBuf[65536];
    std::setvbuf(bgmFile_, sBgmIoBuf, _IOFBF, sizeof(sBgmIoBuf));

    if (std::fread(&bgmHdr_, sizeof(bgmHdr_), 1, bgmFile_) != 1 || std::memcmp(bgmHdr_.magic, "P3AD", 4) != 0) {
        std::fclose(bgmFile_);
        bgmFile_ = nullptr;
        O3dsLogger::instance().logAssetError("Audio::bgm_hdr", 2, fullPath);
        return false;
    }

    bgmDataStart_ = sizeof(P3ADHeader);
    std::fseek(bgmFile_, 0, SEEK_END);
    long total = std::ftell(bgmFile_);
    bgmDataBytes_ = (uint32_t)((total > (long)bgmDataStart_) ? (total - bgmDataStart_) : 0);
    bgmDataBytes_ &= ~uint32_t(7);
    if (bgmDataBytes_ == 0) {
        std::fclose(bgmFile_);
        bgmFile_ = nullptr;
        return false;
    }
    bgmFilePos_ = 0;
    bgmSamplesPlayed_ = 0;
    nextChunkIsLoopStart_ = true;
    bgmInRam_ = false;
    std::fseek(bgmFile_, bgmDataStart_, SEEK_SET);
    std::snprintf(curBgmPath_, sizeof(curBgmPath_), "%s", assetPath);

#ifdef P3_TEST_BGM_STALL_MS
    if (false) { // test builds only: always use the streaming thread
#else
    if (bgmRamBuf_ && bgmDataBytes_ <= kBgmRamCapBytes) {
#endif
        size_t got = std::fread(bgmRamBuf_, 1, bgmDataBytes_, bgmFile_);
        std::fclose(bgmFile_);
        bgmFile_ = nullptr;
        got &= ~size_t(7);
        if (got == 0) {
            curBgmPath_[0] = '\0';
            O3dsLogger::instance().logAssetError("Audio::bgm_read", 3, fullPath);
            return false;
        }
        bgmDataBytes_ = (uint32_t)got;
        DSP_FlushDataCache(bgmRamBuf_, bgmDataBytes_);
        bgmInRam_ = true;
    } else {
        // Fallback for oversized tracks: low-priority background reader thread with 3x64 KB buffers
        for (int i = 0; i < kBgmStreamSlots; ++i) {
            bgmStreamBuf_[i] = (uint8_t*)linearAlloc(kBgmChunkBytes);
            bgmSlotState_[i].store(0, std::memory_order_relaxed);
            if (!bgmStreamBuf_[i]) {
                stopBgmStreamThread();
                std::fclose(bgmFile_);
                bgmFile_ = nullptr;
                curBgmPath_[0] = '\0';
                O3dsLogger::instance().logAssetError("Audio::bgm_stream_oom", int32_t(kBgmChunkBytes), fullPath);
                return false;
            }
        }
        LightEvent_Init(&bgmWake_, RESET_ONESHOT);
        bgmThreadStop_.store(false, std::memory_order_relaxed);
        s32 mainPrio = 0x30;
        svcGetThreadPriority(&mainPrio, CUR_THREAD_HANDLE);
        s32 bgmPrio = std::min<s32>(0x3E, mainPrio + 4);
        bgmThread_ = threadCreate(bgmThreadEntry, this, 8 * 1024, bgmPrio, -1, false);
        if (!bgmThread_) {
            stopBgmStreamThread();
            std::fclose(bgmFile_);
            bgmFile_ = nullptr;
            curBgmPath_[0] = '\0';
            O3dsLogger::instance().logAssetError("Audio::bgm_thr", -1, fullPath);
            return false;
        }
        LightEvent_Signal(&bgmWake_);
    }

    ndspChnReset(kBgmChn);
    ndspChnSetInterp(kBgmChn, NDSP_INTERP_POLYPHASE);
    ndspChnSetRate(kBgmChn, float(bgmHdr_.sampleRate));
    ndspChnSetFormat(kBgmChn, NDSP_FORMAT_ADPCM);
    ndspChnSetAdpcmCoefs(kBgmChn, reinterpret_cast<u16*>(bgmHdr_.coefs));

    std::memset(bgmAdpcm_, 0, sizeof(bgmAdpcm_));
    std::memset(bgmWave_, 0, sizeof(bgmWave_));
    bgmActive_ = true;
    bgmLoadedThisFrame_ = true;
    applyBgmMix();
    if (bgmInRam_) {
        fillBgmBuffer(0);
        fillBgmBuffer(1);
    }
    O3dsLogger::instance().logAudio(LogAudioKind::BgmStart, 0, uint32_t(bgmHdr_.sampleRate),
                                    uint32_t(bgmDataBytes_ / 1024), fullPath);
    return true;
}

void AudioSystem::startBGMDelayed(const char* romfsPath, float delaySec) {
    if (!dspOk_ || !romfsPath) return;
    stopBGM();
    std::snprintf(pendingBgmPath_, sizeof(pendingBgmPath_), "%s", romfsPath);
    startDelayTimer_ = std::max(0.01f, delaySec);
    fadeState_ = BgmFade::None;
}

void AudioSystem::fadeOutTo(const char* romfsPath, float fadeSec) {
    if (!dspOk_ || !romfsPath) return;
    if (std::strcmp(curBgmPath_, romfsPath) == 0 && bgmActive_ && fadeState_ == BgmFade::None) return;
    if (!bgmActive_) {
        startBGM(romfsPath);
        bgmGain_ = 0.0f;
        fadeDur_ = std::max(0.1f, fadeSec);
        fadeTimer_ = 0.0f;
        fadeState_ = BgmFade::FadeIn;
        applyBgmMix();
        return;
    }
    std::snprintf(pendingBgmPath_, sizeof(pendingBgmPath_), "%s", romfsPath);
    fadeDur_ = std::max(0.08f, fadeSec);
    fadeTimer_ = 0.0f;
    fadeState_ = BgmFade::FadeOut;
    startDelayTimer_ = 0.0f;
}

void AudioSystem::stopBGM() {
    muteAndClearChn(kBgmChn);
    stopBgmStreamThread();
    if (bgmFile_) { std::fclose(bgmFile_); bgmFile_ = nullptr; }
    bgmActive_ = false;
    bgmInRam_ = false;
    curBgmPath_[0] = '\0';
}

void AudioSystem::bgmThreadEntry(void* arg) {
    static_cast<AudioSystem*>(arg)->bgmThreadLoop();
}

void AudioSystem::bgmThreadLoop() {
    while (!bgmThreadStop_.load(std::memory_order_acquire)) {
        bool didWork = false;
        for (int i = 0; i < kBgmStreamSlots; ++i) {
            if (bgmThreadStop_.load(std::memory_order_acquire)) break;
            if (bgmSlotState_[i].load(std::memory_order_acquire) != 0) continue;
            if (!bgmFile_ || !bgmStreamBuf_[i] || bgmDataBytes_ == 0) continue;

            if (bgmFilePos_ >= bgmDataBytes_) {
                bgmFilePos_ = 0;
                bgmSamplesPlayed_ = 0;
                std::fseek(bgmFile_, bgmDataStart_, SEEK_SET);
                nextChunkIsLoopStart_ = true;
            }
            uint32_t rem = bgmDataBytes_ - bgmFilePos_;
            uint32_t toRead = std::min<uint32_t>((uint32_t)kBgmChunkBytes, rem) & ~uint32_t(7);
            if (toRead == 0) {
                bgmFilePos_ = 0;
                bgmSamplesPlayed_ = 0;
                std::fseek(bgmFile_, bgmDataStart_, SEEK_SET);
                nextChunkIsLoopStart_ = true;
                toRead = std::min<uint32_t>((uint32_t)kBgmChunkBytes, bgmDataBytes_) & ~uint32_t(7);
            }

#ifdef P3_TEST_BGM_STALL_MS
            svcSleepThread(s64(P3_TEST_BGM_STALL_MS) * 1000000LL);
#endif
            size_t got = std::fread(bgmStreamBuf_[i], 1, toRead, bgmFile_);
            got &= ~size_t(7);
            if (got == 0) continue;
            bgmFilePos_ += (uint32_t)got;
            DSP_FlushDataCache(bgmStreamBuf_[i], got);

            u32 maxSamples = (u32)((got / 8) * 14);
            u32 remSamples = (bgmHdr_.sampleCount > bgmSamplesPlayed_) ? (bgmHdr_.sampleCount - bgmSamplesPlayed_) : maxSamples;
            u32 nsamples = std::min(maxSamples, remSamples);
            if (nsamples == 0) nsamples = maxSamples;
            bgmSamplesPlayed_ += nsamples;

            bgmSlotBytes_[i] = (uint32_t)got;
            bgmSlotSamples_[i] = nsamples;
            bgmSlotLoopStart_[i] = nextChunkIsLoopStart_;
            nextChunkIsLoopStart_ = false;
            if (bgmFilePos_ >= bgmDataBytes_) {
                bgmFilePos_ = 0;
                bgmSamplesPlayed_ = 0;
                std::fseek(bgmFile_, bgmDataStart_, SEEK_SET);
                nextChunkIsLoopStart_ = true;
            }
            bgmSlotState_[i].store(1, std::memory_order_release);
            didWork = true;
        }
        if (!didWork) {
            LightEvent_WaitTimeout(&bgmWake_, 100000000ULL);
        }
    }
    threadExit(0);
}

void AudioSystem::submitStreamSlot(int idx) {
    if (bgmSlotState_[idx].load(std::memory_order_acquire) != 1 || !bgmStreamBuf_[idx]) return;
    ndspWaveBuf& wb = bgmWave_[idx];
    std::memset(&wb, 0, sizeof(wb));
    wb.data_adpcm = bgmStreamBuf_[idx];
    wb.nsamples = bgmSlotSamples_[idx];
    if (bgmSlotLoopStart_[idx]) {
        bgmAdpcm_[idx].index = (u16)bgmHdr_.initPs;
        bgmAdpcm_[idx].history0 = bgmHdr_.initYn1;
        bgmAdpcm_[idx].history1 = bgmHdr_.initYn2;
        wb.adpcm_data = &bgmAdpcm_[idx];
    }
    bgmSlotState_[idx].store(2, std::memory_order_release);
    ndspChnWaveBufAdd(kBgmChn, &wb);
    ++bgmRefillsThisFrame_;
}

void AudioSystem::fillBgmBuffer(int idx) {
    if (!bgmInRam_ || !bgmRamBuf_ || bgmDataBytes_ == 0) return;
    if (bgmFilePos_ >= bgmDataBytes_) {
        bgmFilePos_ = 0;
        bgmSamplesPlayed_ = 0;
        nextChunkIsLoopStart_ = true;
    }
    // Never cross loop boundary inside a single waveBuf so DSP predictor resets cleanly on wrap.
    uint32_t rem = bgmDataBytes_ - bgmFilePos_;
    uint32_t chunkBytes = std::min<uint32_t>((uint32_t)kBgmChunkBytes, rem) & ~uint32_t(7);
    if (chunkBytes == 0) {
        bgmFilePos_ = 0;
        bgmSamplesPlayed_ = 0;
        nextChunkIsLoopStart_ = true;
        chunkBytes = std::min<uint32_t>((uint32_t)kBgmChunkBytes, bgmDataBytes_) & ~uint32_t(7);
        if (chunkBytes == 0) return;
    }

    uint8_t* ptr = bgmRamBuf_ + bgmFilePos_;
    bgmFilePos_ += chunkBytes;

    u32 maxSamples = (u32)((chunkBytes / 8) * 14);
    u32 remSamples = (bgmHdr_.sampleCount > bgmSamplesPlayed_) ? (bgmHdr_.sampleCount - bgmSamplesPlayed_) : maxSamples;
    u32 nsamples = std::min(maxSamples, remSamples);
    if (nsamples == 0) nsamples = maxSamples;
    bgmSamplesPlayed_ += nsamples;

    ndspWaveBuf& wb = bgmWave_[idx];
    std::memset(&wb, 0, sizeof(wb));
    wb.data_adpcm = ptr;
    wb.nsamples = nsamples;
    if (nextChunkIsLoopStart_) {
        bgmAdpcm_[idx].index = (u16)bgmHdr_.initPs;
        bgmAdpcm_[idx].history0 = bgmHdr_.initYn1;
        bgmAdpcm_[idx].history1 = bgmHdr_.initYn2;
        wb.adpcm_data = &bgmAdpcm_[idx];
        nextChunkIsLoopStart_ = false;
    }
    if (bgmFilePos_ >= bgmDataBytes_) {
        bgmFilePos_ = 0;
        bgmSamplesPlayed_ = 0;
        nextChunkIsLoopStart_ = true;
    }
    ndspChnWaveBufAdd(kBgmChn, &wb);
    ++bgmRefillsThisFrame_;
}

void AudioSystem::update(float dt) {
    if (!dspOk_) return;

    if (startDelayTimer_ > 0.0f) {
        startDelayTimer_ -= dt;
        if (startDelayTimer_ <= 0.0f && pendingBgmPath_[0] != '\0') {
            char tmp[96];
            std::snprintf(tmp, sizeof(tmp), "%s", pendingBgmPath_);
            pendingBgmPath_[0] = '\0';
            startBGM(tmp);
        }
    }

    if (fadeState_ == BgmFade::FadeOut) {
        fadeTimer_ += dt;
        bgmGain_ = std::max(0.0f, 1.0f - fadeTimer_ / fadeDur_);
        applyBgmMix();
        if (fadeTimer_ >= fadeDur_) {
            char tmp[96];
            std::snprintf(tmp, sizeof(tmp), "%s", pendingBgmPath_);
            pendingBgmPath_[0] = '\0';
            if (tmp[0] != '\0' && startBGM(tmp)) {
                bgmGain_ = 0.0f;
                fadeTimer_ = 0.0f;
                fadeState_ = BgmFade::FadeIn;
                applyBgmMix();
            } else {
                fadeState_ = BgmFade::None;
            }
        }
    } else if (fadeState_ == BgmFade::FadeIn) {
        fadeTimer_ += dt;
        bgmGain_ = std::min(1.0f, fadeTimer_ / fadeDur_);
        applyBgmMix();
        if (fadeTimer_ >= fadeDur_) {
            bgmGain_ = 1.0f;
            fadeState_ = BgmFade::None;
            applyBgmMix();
        }
    }

    if (bgmActive_) {
        if (bgmInRam_) {
            for (int i = 0; i < 2; ++i) {
                if (bgmWave_[i].status == NDSP_WBUF_DONE) {
                    fillBgmBuffer(i);
                }
            }
        } else {
            bool freed = false;
            for (int i = 0; i < kBgmStreamSlots; ++i) {
                uint8_t st = bgmSlotState_[i].load(std::memory_order_acquire);
                if (st == 2 && bgmWave_[i].status == NDSP_WBUF_DONE) {
                    bgmSlotState_[i].store(0, std::memory_order_release);
                    freed = true;
                } else if (st == 1) {
                    submitStreamSlot(i);
                }
            }
            if (freed) LightEvent_Signal(&bgmWake_);
        }
    }

    for (int v = 0; v < kNumVoices; ++v) {
        if (voices_[v].active && voices_[v].wave.status == NDSP_WBUF_DONE) {
            voices_[v].active = false;
        }
    }
}

void AudioSystem::setBgmVolume(float vol) {
    bgmVol_ = std::clamp(vol, 0.0f, 1.0f);
    applyBgmMix();
}

void AudioSystem::updateListener(const Vec3& pos, const Vec3& rightVec) {
    listenerPos_ = pos;
    listenerRight_ = rightVec;
}

float AudioSystem::randJitter(float amount) {
    rngState_ = rngState_ * 1664525u + 1013904223u;
    float u = float((rngState_ >> 8) & 0xFFFF) / 32767.5f - 1.0f; // [-1..1]
    return 1.0f + u * amount;
}

int AudioSystem::allocVoice() {
    for (int v = 0; v < kNumVoices; ++v) {
        if (!voices_[v].active) return v;
    }
    int oldest = 0;
    for (int v = 1; v < kNumVoices; ++v) {
        if (voices_[v].age < voices_[oldest].age) oldest = v;
    }
    ++sfxStealCount_;
    return oldest;
}

void AudioSystem::playOnVoice(SfxId id, float vol, float pan, float pitchScale) {
    int idx = (int)id;
    if (!dspOk_ || idx < 0 || idx >= kNumSfx || !sfx_[idx].loaded) return;
    float finalVol = std::clamp(vol * sfxVol_, 0.0f, 1.0f);
    if (finalVol <= 0.01f) return;

    int v = allocVoice();
    Voice& vc = voices_[v];
    int chn = kFirstVoiceChn + v;
    const SfxSample& s = sfx_[idx];

    if (vc.active) muteAndClearChn(chn);
    ndspChnReset(chn);
    ndspChnSetInterp(chn, NDSP_INTERP_LINEAR);
    ndspChnSetRate(chn, float(s.hdr.sampleRate) * std::clamp(pitchScale, 0.7f, 1.35f));
    ndspChnSetFormat(chn, NDSP_FORMAT_ADPCM);

    float p = std::clamp(pan, -1.0f, 1.0f);
    float gainL = finalVol * std::sqrt(0.5f * (1.0f - p));
    float gainR = finalVol * std::sqrt(0.5f * (1.0f + p));
    float mix[12] = {0};
    mix[0] = gainL;
    mix[1] = gainR;
    ndspChnSetMix(chn, mix);
    ndspChnSetAdpcmCoefs(chn, reinterpret_cast<u16*>(const_cast<int16_t*>(s.hdr.coefs)));

    std::memset(&vc.adpcm, 0, sizeof(vc.adpcm));
    vc.adpcm.index = (u16)s.hdr.initPs;
    vc.adpcm.history0 = s.hdr.initYn1;
    vc.adpcm.history1 = s.hdr.initYn2;

    std::memset(&vc.wave, 0, sizeof(vc.wave));
    vc.wave.data_adpcm = s.buf;
    vc.wave.nsamples = s.hdr.sampleCount;
    vc.wave.adpcm_data = &vc.adpcm;
    ndspChnWaveBufAdd(chn, &vc.wave);

    vc.active = true;
    vc.age = ++voiceCounter_;
}

void AudioSystem::playSFX(SfxId id, float volume, float pitchJitter) {
    float ps = (pitchJitter > 0.0f) ? randJitter(pitchJitter) : 1.0f;
    playOnVoice(id, volume, 0.0f, ps);
}

void AudioSystem::playSFX3D(SfxId id, const Vec3& worldPos, float volume, float maxDist) {
    Vec3 d = worldPos - listenerPos_;
    float dist = length(d);
    if (dist >= maxDist) return;
    float att = 1.0f - (dist / maxDist);
    att = att * att;
    float pan = (dist > 0.05f) ? std::clamp(dot(d * (1.0f / dist), listenerRight_), -1.0f, 1.0f) : 0.0f;
    playOnVoice(id, volume * att, pan, randJitter(0.05f));
}
