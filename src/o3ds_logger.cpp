#include "o3ds_logger.h"
#include "asset_path.h"
#include "o3ds_remote.h"
#include "save_system.h"
#include "thread_util.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <malloc.h>
#include <sys/stat.h>

extern "C" {
    extern char* fake_heap_start;
    extern char* fake_heap_end;
    extern u32 __ctru_heap_size;
}

namespace {

constexpr uint64_t kTicksPerSec = SYSCLOCK_ARM11; // 268,111,856 Hz
constexpr uint64_t kEpoch1900To1970 = 2208988800ULL;

inline uint32_t ticksToUs(uint32_t ticks) {
    return (uint32_t)((uint64_t(ticks) * 1000000ULL) / kTicksPerSec);
}

inline uint32_t ticksToMs(uint64_t ticks) {
    return (uint32_t)((ticks * 1000ULL) / kTicksPerSec);
}

class TextWriter {
public:
    TextWriter(char* buf, size_t cap) : buf_(buf), cap_(cap), len_(0) {}

    size_t length() const { return len_; }
    size_t remaining() const { return (cap_ > len_) ? (cap_ - len_) : 0; }
    void reset() { len_ = 0; }

    void putChar(char c) {
        if (len_ < cap_) buf_[len_++] = c;
    }

    void putStr(const char* s) {
        if (!s) return;
        while (*s && len_ < cap_) buf_[len_++] = *s++;
    }

    void putU32(uint32_t v) {
        char tmp[12];
        int n = 0;
        if (v == 0) {
            putChar('0');
            return;
        }
        while (v > 0) {
            tmp[n++] = char('0' + (v % 10));
            v /= 10;
        }
        while (n > 0) putChar(tmp[--n]);
    }

    void putU32Pad(uint32_t v, int width) {
        char tmp[12];
        int n = 0;
        if (v == 0) tmp[n++] = '0';
        while (v > 0) {
            tmp[n++] = char('0' + (v % 10));
            v /= 10;
        }
        for (int pad = n; pad < width; ++pad) putChar('0');
        while (n > 0) putChar(tmp[--n]);
    }

    void putU64(uint64_t v) {
        char tmp[22];
        int n = 0;
        if (v == 0) {
            putChar('0');
            return;
        }
        while (v > 0) {
            tmp[n++] = char('0' + (v % 10));
            v /= 10;
        }
        while (n > 0) putChar(tmp[--n]);
    }

    void putI32(int32_t v) {
        if (v < 0) {
            putChar('-');
            putU32(uint32_t(-(int64_t(v))));
        } else {
            putU32(uint32_t(v));
        }
    }

    void putHex32(uint32_t v, int digits = 8) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        for (int i = digits - 1; i >= 0; --i) {
            putChar(kHex[(v >> (i * 4)) & 0xFu]);
        }
    }

    void putHex64(uint64_t v) {
        putHex32(uint32_t(v >> 32), 8);
        putHex32(uint32_t(v & 0xFFFFFFFFu), 8);
    }

    void putFixed1(int32_t scaled10) {
        if (scaled10 < 0) {
            putChar('-');
            uint32_t u = uint32_t(-(int64_t(scaled10)));
            putU32(u / 10);
            putChar('.');
            putChar(char('0' + (u % 10)));
        } else {
            uint32_t u = uint32_t(scaled10);
            putU32(u / 10);
            putChar('.');
            putChar(char('0' + (u % 10)));
        }
    }

    void putFixed2(int32_t scaled100) {
        if (scaled100 < 0) {
            putChar('-');
            uint32_t u = uint32_t(-(int64_t(scaled100)));
            putU32(u / 100);
            putChar('.');
            putU32Pad(u % 100, 2);
        } else {
            uint32_t u = uint32_t(scaled100);
            putU32(u / 100);
            putChar('.');
            putU32Pad(u % 100, 2);
        }
    }

    void putFixed3(int32_t scaled1000) {
        if (scaled1000 < 0) {
            putChar('-');
            uint32_t u = uint32_t(-(int64_t(scaled1000)));
            putU32(u / 1000);
            putChar('.');
            putU32Pad(u % 1000, 3);
        } else {
            uint32_t u = uint32_t(scaled1000);
            putU32(u / 1000);
            putChar('.');
            putU32Pad(u % 1000, 3);
        }
    }

    void putTicksUs(uint32_t ticks) {
        putU32(ticksToUs(ticks));
    }

    void putTicksMs2(uint32_t ticks) {
        uint32_t us = ticksToUs(ticks);
        putFixed2(int32_t(us / 10));
    }

    void putTimestamp(uint32_t relMs) {
        putChar('[');
        uint32_t s = relMs / 1000;
        uint32_t ms = relMs % 1000;
        putU32Pad(s, 5);
        putChar('.');
        putU32Pad(ms, 3);
        putStr("] ");
    }

private:
    char* buf_;
    size_t cap_;
    size_t len_;
};

const char* modelNameStr(u8 model) {
    switch (model) {
        case CFG_MODEL_3DS:    return "Old 3DS (CTR)";
        case CFG_MODEL_3DSXL:  return "Old 3DS XL (SPR)";
        case CFG_MODEL_N3DS:   return "New 3DS (KTR)";
        case CFG_MODEL_2DS:    return "Old 2DS (FTR)";
        case CFG_MODEL_N3DSXL: return "New 3DS XL (RED)";
        case CFG_MODEL_N2DSXL: return "New 2DS XL (JAN)";
        default:               return "Unknown";
    }
}

const char* regionNameStr(u8 reg) {
    switch (reg) {
        case CFG_REGION_JPN: return "JPN";
        case CFG_REGION_USA: return "USA";
        case CFG_REGION_EUR: return "EUR";
        case CFG_REGION_AUS: return "AUS";
        case CFG_REGION_CHN: return "CHN";
        case CFG_REGION_KOR: return "KOR";
        case CFG_REGION_TWN: return "TWN";
        default:             return "UNK";
    }
}

const char* langNameStr(u8 lang) {
    switch (lang) {
        case CFG_LANGUAGE_JP: return "JP";
        case CFG_LANGUAGE_EN: return "EN";
        case CFG_LANGUAGE_FR: return "FR";
        case CFG_LANGUAGE_DE: return "DE";
        case CFG_LANGUAGE_IT: return "IT";
        case CFG_LANGUAGE_ES: return "ES";
        case CFG_LANGUAGE_ZH: return "ZH";
        case CFG_LANGUAGE_KO: return "KO";
        case CFG_LANGUAGE_NL: return "NL";
        case CFG_LANGUAGE_PT: return "PT";
        case CFG_LANGUAGE_RU: return "RU";
        case CFG_LANGUAGE_TW: return "TW";
        default:              return "UNK";
    }
}

const char* stateNameStr(uint8_t st) {
    switch (st) {
        case 0:  return "Title";
        case 1:  return "FileSelect";
        case 2:  return "Playing";
        case 3:  return "Pause";
        case 4:  return "Popup";
        case 5:  return "Ending";
        case 6:  return "Credits";
        case 7:  return "ThankYou";
        case 8:  return "MissingAssets";
        default: return "?";
    }
}

const char* zoneShortStr(int idx) {
    switch (idx) {
        case 0:  return "Dungeon";
        case 1:  return "LowerCastle";
        case 2:  return "Exterior";
        case 3:  return "Library";
        case 4:  return "Caves";
        case 5:  return "Theatre";
        case 6:  return "Tower";
        case 7:  return "Upper";
        case 8:  return "PrincessCh";
        default: return "?";
    }
}

const char* gameplayKindStr(uint8_t k) {
    switch ((LogGameplayKind)k) {
        case LogGameplayKind::Upgrade:         return "UPGRADE";
        case LogGameplayKind::HeartPiece:      return "HEART_PIECE";
        case LogGameplayKind::Dialogue:        return "DIALOGUE";
        case LogGameplayKind::Note:            return "NOTE";
        case LogGameplayKind::BossStart:       return "BOSS_START";
        case LogGameplayKind::BossDefeat:      return "BOSS_DEFEAT";
        case LogGameplayKind::PlayerHurt:      return "PLAYER_HURT";
        case LogGameplayKind::PlayerDie:       return "PLAYER_DIE";
        case LogGameplayKind::Respawn:         return "RESPAWN";
        case LogGameplayKind::SaveSlot:        return "SAVE_SLOT";
        case LogGameplayKind::LoadSlot:        return "LOAD_SLOT";
        case LogGameplayKind::EraseSlot:       return "ERASE_SLOT";
        case LogGameplayKind::SettingsChanged: return "SETTINGS";
        case LogGameplayKind::OutfitSwap:      return "OUTFIT_SWAP";
        case LogGameplayKind::ZoneWarp:        return "ZONE_WARP";
        case LogGameplayKind::TrialStart:      return "TRIAL_START";
        case LogGameplayKind::TrialEnd:        return "TRIAL_END";
        default:                               return "GAMEPLAY";
    }
}

const char* audioKindStr(uint8_t k) {
    switch ((LogAudioKind)k) {
        case LogAudioKind::DspInit:        return "DSP_INIT";
        case LogAudioKind::BgmStart:       return "BGM_START";
        case LogAudioKind::BgmRefillSlow:  return "BGM_REFILL_SLOW";
        case LogAudioKind::VoiceSteal:     return "VOICE_STEAL";
        case LogAudioKind::BossBank:       return "BOSS_BANK";
        default:                           return "AUDIO";
    }
}

const char* aptHookStr(uint8_t h) {
    switch ((APT_HookType)h) {
        case APTHOOK_ONSUSPEND: return "ONSUSPEND";
        case APTHOOK_ONRESTORE: return "ONRESTORE";
        case APTHOOK_ONSLEEP:   return "ONSLEEP";
        case APTHOOK_ONWAKEUP:  return "ONWAKEUP";
        case APTHOOK_ONEXIT:    return "ONEXIT";
        default:                return "UNKNOWN";
    }
}

const char* excepTypeStr(ERRF_ExceptionType t) {
    switch (t) {
        case ERRF_EXCEPTION_PREFETCH_ABORT: return "PREFETCH_ABORT";
        case ERRF_EXCEPTION_DATA_ABORT:     return "DATA_ABORT";
        case ERRF_EXCEPTION_UNDEFINED:      return "UNDEFINED_INSN";
        case ERRF_EXCEPTION_VFP:            return "VFP";
        default:                            return "UNKNOWN";
    }
}

void copyTrunc(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void copyUtf16ToAscii(char* dst, size_t cap, const u16* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    while (i + 1 < cap && src[i] != 0) {
        dst[i] = (src[i] < 128) ? char(src[i]) : '?';
        ++i;
    }
    dst[i] = '\0';
}

} // namespace

O3dsLogger& O3dsLogger::instance() {
    static O3dsLogger sLogger;
    return sLogger;
}

uint32_t O3dsLogger::queryFreeAppHeapKB() {
    struct mallinfo mi = mallinfo();
    size_t heapCap = (fake_heap_end > fake_heap_start)
        ? size_t(fake_heap_end - fake_heap_start)
        : size_t(__ctru_heap_size);
    size_t sbrkUsed = (mi.arena > 0) ? size_t(mi.arena) : 0;
    size_t unalloc = (heapCap > sbrkUsed) ? (heapCap - sbrkUsed) : 0;
    size_t freeInArena = (mi.fordblks > 0) ? size_t(mi.fordblks) : 0;
    size_t osFree = osGetMemRegionFree(MEMREGION_APPLICATION);
    return uint32_t((osFree + unalloc + freeInArena) / 1024);
}

bool O3dsLogger::detectHardware(u8& outModel, uint32_t& outFreeBytes, uint32_t& outClusterSize,
                                uint32_t& outTotalMB, uint32_t& outFreeMB) {
    outModel = 0xFF;
    outFreeBytes = 0;
    outClusterSize = 0;
    outTotalMB = 0;
    outFreeMB = 0;

    // 1. Opt-in logging:
    //    - On emulators: require sdmc:/3ds/Pseudoregalia3DS/enable_emu_log
    //    - On real hardware: require sdmc:/3ds/Pseudoregalia3DS/enable_hw_log
    s64 emuOut = 0;
    bool isEmu = (R_SUCCEEDED(svcGetSystemInfo(&emuOut, 0x20000, 0)) && emuOut != 0) ||
                 (OS_SharedConfig->running_hw == 0 || OS_KernelConfig->kernel_ver == 0);
    struct stat st{};
    if (isEmu) {
        if (stat("sdmc:/3ds/Pseudoregalia3DS/enable_emu_log", &st) != 0) {
            std::snprintf(statusReason_, sizeof(statusReason_), "Emu");
            return false;
        }
        std::snprintf(statusReason_, sizeof(statusReason_), "EmuLog");
    } else if (stat("sdmc:/3ds/Pseudoregalia3DS/enable_hw_log", &st) != 0) {
        std::snprintf(statusReason_, sizeof(statusReason_), "Off");
        return false;
    }

    // 2. Query 3DS/2DS model (log on all real hardware: Old 3DS, Old 2DS, New 3DS, New 2DS XL)
    bool cfguOk = R_SUCCEEDED(cfguInit());
    if (cfguOk) {
        u8 model = 0xFF;
        Result rc = CFGU_GetSystemModel(&model);
        cfguExit();
        if (R_SUCCEEDED(rc)) {
            outModel = model;
        }
    }

    // 3. SDMC presence, writability, and free space
    bool detected = false;
    if (R_FAILED(FSUSER_IsSdmcDetected(&detected)) || !detected) {
        std::snprintf(statusReason_, sizeof(statusReason_), "NoSD");
        return false;
    }
    bool writable = false;
    if (R_FAILED(FSUSER_IsSdmcWritable(&writable)) || !writable) {
        std::snprintf(statusReason_, sizeof(statusReason_), "SDRO");
        return false;
    }

    FS_ArchiveResource res{};
    if (R_SUCCEEDED(FSUSER_GetSdmcArchiveResource(&res))) {
        outClusterSize = res.clusterSize;
        uint64_t totalBytes = uint64_t(res.totalClusters) * uint64_t(res.clusterSize);
        uint64_t freeBytes = uint64_t(res.freeClusters) * uint64_t(res.clusterSize);
        outTotalMB = uint32_t(totalBytes / (1024ULL * 1024ULL));
        outFreeMB = uint32_t(freeBytes / (1024ULL * 1024ULL));
        outFreeBytes = (freeBytes > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : uint32_t(freeBytes);
        if (freeBytes < kMinFreeBytes) {
            std::snprintf(statusReason_, sizeof(statusReason_), "LowSD");
            return false;
        }
    } else {
        outFreeBytes = kMaxSessionBytesCap;
    }

    return true;
}

void O3dsLogger::rotateOldLogs() {
    Handle dirHandle = 0;
    if (R_FAILED(FSUSER_OpenDirectory(&dirHandle, sdmcArchive_,
                                      fsMakePath(PATH_ASCII, "/3ds/Pseudoregalia3DS/logs")))) {
        return;
    }

    char names[48][36];
    int count = 0;
    FS_DirectoryEntry entries[8];
    u32 readCnt = 0;
    while (count < 48 && R_SUCCEEDED(FSDIR_Read(dirHandle, &readCnt, 8, entries)) && readCnt > 0) {
        for (u32 i = 0; i < readCnt && count < 48; ++i) {
            char ascii[48];
            copyUtf16ToAscii(ascii, sizeof(ascii), entries[i].name);
            size_t len = std::strlen(ascii);
            if (len > 11 && std::strcmp(ascii + len - 11, "_events.log") == 0) {
                size_t baseLen = len - 11;
                if (baseLen < sizeof(names[0])) {
                    std::memcpy(names[count], ascii, baseLen);
                    names[count][baseLen] = '\0';
                    ++count;
                }
            }
        }
    }
    FSDIR_Close(dirHandle);

    if (count < kMaxKeptSessions) return;

    // Simple lexicographical sort (YYYYMMDD_HHMMSS sorts chronologically)
    for (int i = 0; i < count - 1; ++i) {
        for (int j = i + 1; j < count; ++j) {
            if (std::strcmp(names[i], names[j]) > 0) {
                char tmp[36];
                std::memcpy(tmp, names[i], sizeof(tmp));
                std::memcpy(names[i], names[j], sizeof(tmp));
                std::memcpy(names[j], tmp, sizeof(tmp));
            }
        }
    }

    // Keep (kMaxKeptSessions - 1) so opening the new session keeps total <= kMaxKeptSessions
    int toDelete = count - (kMaxKeptSessions - 1);
    for (int i = 0; i < toDelete; ++i) {
        char p1[96], p2[96];
        std::snprintf(p1, sizeof(p1), "/3ds/Pseudoregalia3DS/logs/%.35s_events.log", names[i]);
        std::snprintf(p2, sizeof(p2), "/3ds/Pseudoregalia3DS/logs/%.35s_frames.csv", names[i]);
        FSUSER_DeleteFile(sdmcArchive_, fsMakePath(PATH_ASCII, p1));
        FSUSER_DeleteFile(sdmcArchive_, fsMakePath(PATH_ASCII, p2));
    }
}

bool O3dsLogger::openSessionFiles(uint32_t freeBytes) {
    Result archRc = FSUSER_OpenArchive(&sdmcArchive_, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
    if (R_FAILED(archRc)) {
        std::snprintf(statusReason_, sizeof(statusReason_), "A%08lX", (unsigned long)archRc);
        return false;
    }

    FSUSER_CreateDirectory(sdmcArchive_, fsMakePath(PATH_ASCII, "/3ds"), 0);
    FSUSER_CreateDirectory(sdmcArchive_, fsMakePath(PATH_ASCII, "/3ds/Pseudoregalia3DS"), 0);
    FSUSER_CreateDirectory(sdmcArchive_, fsMakePath(PATH_ASCII, "/3ds/Pseudoregalia3DS/logs"), 0);

    rotateOldLogs();

    // Format UTC RTC timestamp
    u64 msSince1900 = osGetTime();
    time_t unixSec = (msSince1900 / 1000ULL > kEpoch1900To1970)
                         ? time_t(msSince1900 / 1000ULL - kEpoch1900To1970)
                         : time_t(0);
    struct tm tmUtc{};
    gmtime_r(&unixSec, &tmUtc);
    char stamp[24]{};
    if (std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tmUtc) == 0) {
        std::snprintf(stamp, sizeof(stamp), "00000000_000000");
    }

    char evPath[96], frPath[96];
    bool opened = false;
    Result lastOpenRc = 0;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (attempt == 0) {
            std::snprintf(sessionBase_, sizeof(sessionBase_), "%s", stamp);
        } else {
            std::snprintf(sessionBase_, sizeof(sessionBase_), "%s_%d", stamp, attempt);
        }
        std::snprintf(evPath, sizeof(evPath), "/3ds/Pseudoregalia3DS/logs/%s_events.log", sessionBase_);
        std::snprintf(frPath, sizeof(frPath), "/3ds/Pseudoregalia3DS/logs/%s_frames.csv", sessionBase_);

        // Probe collision only if file already exists
        Handle probe = 0;
        if (R_SUCCEEDED(FSUSER_OpenFile(&probe, sdmcArchive_, fsMakePath(PATH_ASCII, evPath), FS_OPEN_READ, 0))) {
            FSFILE_Close(probe);
            continue;
        }

        Result r1 = FSUSER_OpenFile(&eventsFile_, sdmcArchive_, fsMakePath(PATH_ASCII, evPath),
                                    FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
        if (R_FAILED(r1)) {
            lastOpenRc = r1;
            eventsFile_ = 0;
            break;
        }
        Result r2 = FSUSER_OpenFile(&framesFile_, sdmcArchive_, fsMakePath(PATH_ASCII, frPath),
                                    FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
        if (R_FAILED(r2)) {
            lastOpenRc = r2;
            FSFILE_Close(eventsFile_);
            eventsFile_ = 0;
            framesFile_ = 0;
            break;
        }
        FSFILE_SetSize(eventsFile_, 0);
        FSFILE_SetSize(framesFile_, 0);
        opened = true;
        break;
    }

    if (!opened) {
        FSUSER_CloseArchive(sdmcArchive_);
        sdmcArchive_ = 0;
        std::snprintf(statusReason_, sizeof(statusReason_), "O%08lX", (unsigned long)lastOpenRc);
        return false;
    }

    // Record latest.txt
    Handle latestFh = 0;
    if (R_SUCCEEDED(FSUSER_OpenFile(&latestFh, sdmcArchive_,
                                    fsMakePath(PATH_ASCII, "/3ds/Pseudoregalia3DS/logs/latest.txt"),
                                    FS_OPEN_WRITE | FS_OPEN_CREATE, 0))) {
        char latestLine[48];
        int n = std::snprintf(latestLine, sizeof(latestLine), "%s\n", sessionBase_);
        if (n > 0) {
            u32 wr = 0;
            FSFILE_SetSize(latestFh, 0);
            FSFILE_Write(latestFh, &wr, 0, latestLine, u32(n), FS_WRITE_FLUSH);
        }
        FSFILE_Close(latestFh);
    }

    uint32_t quarterFree = freeBytes / 4;
    maxSessionBytes_ = std::min<uint32_t>(kMaxSessionBytesCap, quarterFree);
    eventsOffset_ = 0;
    eventsOffsetSnap_.store(0, std::memory_order_relaxed);
    framesOffset_ = 0;
    filesOpen_ = true;
    return true;
}

void O3dsLogger::writeBootHeader(Result romfsRc, u8 model, uint32_t clusterSize,
                                 uint32_t totalMB, uint32_t freeMB) {
    char hdr[2048];
    TextWriter w(hdr, sizeof(hdr));

    w.putStr("=== Pseudoregalia3DS o3DS Hardware Session Log ===\n");
    w.putStr("Session: "); w.putStr(sessionBase_); w.putChar('\n');
    w.putStr("Build: "); w.putStr(__DATE__); w.putChar(' '); w.putStr(__TIME__); w.putChar('\n');

    // RomFS version.txt if available
    char romVer[64] = "unavailable";
    if (R_SUCCEEDED(romfsRc)) {
        FILE* vf = std::fopen("romfs:/version.txt", "rb");
        if (vf) {
            size_t n = std::fread(romVer, 1, sizeof(romVer) - 1, vf);
            romVer[n] = '\0';
            std::fclose(vf);
            while (n > 0 && (romVer[n - 1] == '\n' || romVer[n - 1] == '\r' || romVer[n - 1] == ' ')) {
                romVer[--n] = '\0';
            }
        }
    }
    w.putStr("RomFS: rc=0x"); w.putHex32(uint32_t(romfsRc)); w.putStr(" ver="); w.putStr(romVer); w.putChar('\n');
    w.putStr("Assets: status="); w.putStr(AssetPath::statusName());
    w.putStr(" src="); w.putStr(AssetPath::status() != AssetStatus::Ok ? "NONE" : (AssetPath::isUsingRomfsFallback() ? "ROMFS" : "SDMC"));
    w.putStr(" root="); w.putStr(AssetPath::root());
    w.putStr(" ver="); w.putStr(AssetPath::manifestVersion()[0] ? AssetPath::manifestVersion() : "none");
    w.putStr(" dsp="); w.putU32(AssetPath::hasDspFirm() ? 1u : 0u);
    w.putChar('\n');

    // Hardware / model / region / lang
    u8 region = 0xFF, lang = 0xFF;
    if (R_SUCCEEDED(cfguInit())) {
        CFGU_SecureInfoGetRegion(&region);
        CFGU_GetSystemLanguage(&lang);
        cfguExit();
    }
    w.putStr("Model: "); w.putStr(modelNameStr(model));
    w.putStr(" (id="); w.putU32(model);
    w.putStr(") running_hw="); w.putU32(OS_SharedConfig->running_hw);
    w.putStr(" mcu_hwinfo="); w.putU32(OS_SharedConfig->mcu_hwinfo);
    w.putStr(" memtype="); w.putU32(osGetApplicationMemType());
    w.putChar('\n');

    w.putStr("Region: "); w.putStr(regionNameStr(region));
    w.putStr(" Lang: "); w.putStr(langNameStr(lang)); w.putChar('\n');

    // Firmware / kernel / Luma3DS
    char sysver[32] = "unknown";
    OS_VersionBin nver{}, cver{};
    if (R_FAILED(osGetSystemVersionDataString(&nver, &cver, sysver, sizeof(sysver)))) {
        std::snprintf(sysver, sizeof(sysver), "unknown");
    }
    u32 kv = osGetKernelVersion();
    u32 fv = OS_KernelConfig->firm_ver;
    w.putStr("SysVer: "); w.putStr(sysver);
    w.putStr(" Kernel: "); w.putU32(GET_VERSION_MAJOR(kv)); w.putChar('.');
    w.putU32(GET_VERSION_MINOR(kv)); w.putChar('.'); w.putU32(GET_VERSION_REVISION(kv));
    w.putStr(" Firm: "); w.putU32(GET_VERSION_MAJOR(fv)); w.putChar('.');
    w.putU32(GET_VERSION_MINOR(fv)); w.putChar('.'); w.putU32(GET_VERSION_REVISION(fv));
    w.putStr(" CoreVer: "); w.putU32(osGetSystemCoreVersion());
    w.putChar('\n');

    s64 lumaVer = 0, lumaCommit = 0, lumaCfg = 0;
    if (R_SUCCEEDED(svcGetSystemInfo(&lumaVer, 0x10000, 0))) {
        svcGetSystemInfo(&lumaCommit, 0x10000, 1);
        svcGetSystemInfo(&lumaCfg, 0x10000, 2);
        w.putStr("Luma3DS: v"); w.putU32(uint32_t((lumaVer >> 24) & 0xFF));
        w.putChar('.'); w.putU32(uint32_t((lumaVer >> 16) & 0xFF));
        w.putChar('.'); w.putU32(uint32_t((lumaVer >> 8) & 0xFF));
        w.putStr(" commit=0x"); w.putHex32(uint32_t(lumaCommit));
        w.putStr(" cfg=0x"); w.putHex64(uint64_t(lumaCfg));
        w.putChar('\n');
    } else {
        w.putStr("Luma3DS: not reported\n");
    }

    // Launch / Title / Media
    u64 progId = 0;
    APT_GetProgramID(&progId);
    FS_MediaType media = MEDIATYPE_SD;
    FSUSER_GetMediaType(&media);
    w.putStr("Launch: "); w.putStr(envIsHomebrew() ? "3dsx" : "cia");
    w.putStr(" TitleID=0x"); w.putHex64(progId);
    w.putStr(" Media="); w.putU32(uint32_t(media));
    w.putChar('\n');

    // Power / peripherals
    u8 bat = 0, chg = 0;
    bool adapter = false;
    if (ptmuOk_) {
        PTMU_GetBatteryLevel(&bat);
        PTMU_GetBatteryChargeState(&chg);
        PTMU_GetAdapterState(&adapter);
    }
    w.putStr("Power: bat="); w.putU32(bat);
    w.putStr("/5 charging="); w.putU32(chg);
    w.putStr(" adapter="); w.putU32(adapter ? 1 : 0);
    w.putStr(" wifi="); w.putU32(osGetWifiStrength());
    w.putStr(" headset="); w.putU32(osIsHeadsetConnected() ? 1 : 0);
    w.putStr(" slider3d="); w.putFixed2(int32_t(osGet3DSliderState() * 100.0f));
    w.putChar('\n');

    // Memory regions & SD card
    w.putStr("MemRegions(KB): App="); w.putU32(osGetMemRegionSize(MEMREGION_APPLICATION) / 1024);
    w.putStr(" (free="); w.putU32(queryFreeAppHeapKB());
    w.putStr(") Sys="); w.putU32(osGetMemRegionSize(MEMREGION_SYSTEM) / 1024);
    w.putStr(" Base="); w.putU32(osGetMemRegionSize(MEMREGION_BASE) / 1024);
    w.putStr(" LinFree="); w.putU32(linearSpaceFree() / 1024);
    w.putStr(" VRAMFree="); w.putU32(vramSpaceFree() / 1024);
    w.putChar('\n');

    w.putStr("SDMC: cluster="); w.putU32(clusterSize);
    w.putStr("B total="); w.putU32(totalMB);
    w.putStr("MB free="); w.putU32(freeMB);
    w.putStr("MB cap="); w.putU32(maxSessionBytes_ / (1024 * 1024));
    w.putStr("MB\n");

    w.putStr("Ring: "); w.putU32(kRingCap);
    w.putStr("x128B="); w.putU32((kRingCap * sizeof(RecordSlot)) / 1024);
    w.putStr("KB\n");

    O3dsRemote::instance().onBootHeader(hdr, w.length());
    writeFileRaw(eventsFile_, eventsOffset_, hdr, w.length(), true);
}

void O3dsLogger::writeCsvHeader() {
    static constexpr char kCsvHdr[] =
        "frame,t_ms,state,zone,room,dt_us,fps,ticks,"
        "us_input,us_sim,us_aud_anim_vfx,us_cull_tex,us_frame_wait,us_submit_l,us_submit_r,us_bottom_end,"
        "c3d_cpu_ms,c3d_gpu_ms,cmdbuf_pct,slider_pct,"
        "vis_chunks,vis_trans,tot_chunks,tris,tex_loaded,tex_vram_kb,tex_evicts,tex_flushed,tex_lin_fb,"
        "vfx_parts,enemies,dyn_cols,bvh_q,bvh_tris,"
        "px_m,py_m,pz_m,vx_ms,vy_ms,vz_ms,yaw_deg,fov_deg,flags_hex,anim,hp,max_hp,pwr,"
        "app_free_kb,lin_free_kb,vram_free_kb,arena_lin_kb,arena_heap_kb,bgm_refills,sfx_voices\n";
    O3dsRemote::instance().onCsvHeader(kCsvHdr, sizeof(kCsvHdr) - 1);
    writeFileRaw(framesFile_, framesOffset_, kCsvHdr, sizeof(kCsvHdr) - 1, true);
}

void O3dsLogger::init(Result romfsRc) {
    if (active_) return;

    u8 model = 0xFF;
    uint32_t freeBytes = 0, clusterSize = 0, totalMB = 0, freeMB = 0;
    if (!detectHardware(model, freeBytes, clusterSize, totalMB, freeMB)) {
        active_ = false;
        return;
    }

    if (!openSessionFiles(freeBytes)) {
        active_ = false;
        return;
    }

    ptmuOk_ = R_SUCCEEDED(ptmuInit());
    startTick_ = svcGetSystemTick();

    head_.store(0, std::memory_order_relaxed);
    tail_.store(0, std::memory_order_relaxed);
    dropped_.store(0, std::memory_order_relaxed);
    bytesWritten_.store(0, std::memory_order_relaxed);
    stopping_.store(false, std::memory_order_relaxed);
    ioBusy_.store(false, std::memory_order_relaxed);
    urgentFlushReq_.store(false, std::memory_order_relaxed);
    flushDoneFlag_.store(false, std::memory_order_relaxed);
    inFsWrite_.store(false, std::memory_order_relaxed);
    writerEnabled_.store(true, std::memory_order_relaxed);

    // Write headers before starting writer thread so eventsOffset_/framesOffset_ are strictly single-threaded
    writeBootHeader(romfsRc, model, clusterSize, totalMB, freeMB);
    writeCsvHeader();

    LightEvent_Init(&wakeEvent_, RESET_ONESHOT);

    // Try spawning background writer thread on Core 1 (APT 25% within RSF MaxCpu: 0x9E)
    s32 mainPrio = 0x30;
    svcGetThreadPriority(&mainPrio, CUR_THREAD_HANDLE);

    Result aptRc = APT_SetAppCpuTimeLimit(25);
    if (R_SUCCEEDED(aptRc)) {
        s32 prio1 = std::min<s32>(0x3E, mainPrio + 2);
        writerThread_ = threadCreate(writerEntry, this, kWriterStackSize, prio1, 1, false);
        if (writerThread_) onCore1_ = true;
    }
    if (!writerThread_) {
        s32 prio0 = std::min<s32>(0x3F, mainPrio + 6);
        writerThread_ = threadCreate(writerEntry, this, kWriterStackSize, prio0, 0, false);
        onCore1_ = false;
    }
    if (!writerThread_) {
        closeFiles();
        if (ptmuOk_) { ptmuExit(); ptmuOk_ = false; }
        std::snprintf(statusReason_, sizeof(statusReason_), "ThrErr");
        active_ = false;
        return;
    }

    std::snprintf(statusReason_, sizeof(statusReason_), "%s", onCore1_ ? "ON(C1)" : "ON(C0)");

    aptHook(&aptCookie_, aptHookCallback, this);
    threadOnException(exceptionHandler, excStack_ + 1024, &excData_);

    active_ = true;
    logBootStage("SDLogWriter", 0, int32_t(aptRc), onCore1_ ? 1u : 0u, uint32_t(mainPrio));
}

void O3dsLogger::closeFiles() {
    if (eventsFile_) {
        FSFILE_Close(eventsFile_);
        eventsFile_ = 0;
    }
    if (framesFile_) {
        FSFILE_Close(framesFile_);
        framesFile_ = 0;
    }
    if (sdmcArchive_) {
        FSUSER_CloseArchive(sdmcArchive_);
        sdmcArchive_ = 0;
    }
    filesOpen_ = false;
}

void O3dsLogger::beginShutdown() {
    if (!active_) return;
    active_ = false;

    aptUnhook(&aptCookie_);

    stopping_.store(true, std::memory_order_release);
    urgentFlushReq_.store(true, std::memory_order_release);
    LightEvent_Signal(&wakeEvent_);

}

bool O3dsLogger::waitStopped(uint64_t timeoutNs) {
    return threadEnded(writerThread_, timeoutNs);
}

void O3dsLogger::shutdown() {
    beginShutdown();
    if (!writerThread_) return;

    // The writer uses its stack, this object and the files until it ends: free nothing before that
    if (!waitStopped(kThreadStopTimeoutNs)) exitProcessNow();
    threadFree(writerThread_);
    writerThread_ = nullptr;

    closeFiles();
    if (ptmuOk_) {
        ptmuExit();
        ptmuOk_ = false;
    }
}

uint32_t O3dsLogger::currentRelMs() const {
    return ticksToMs(svcGetSystemTick() - startTick_);
}

void O3dsLogger::requestFlush() {
    if (!active_) return;
    urgentFlushReq_.store(true, std::memory_order_release);
    LightEvent_Signal(&wakeEvent_);
}

bool O3dsLogger::pushSlot(const RecordSlot& slot, bool urgent) {
    if (!active_) return false;
    uint32_t head = head_.load(std::memory_order_relaxed);
    uint32_t tail = tail_.load(std::memory_order_acquire);
    uint32_t fill = head - tail;
    if (fill >= kRingCap) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    ring_[head & kRingMask] = slot;
    head_.store(head + 1, std::memory_order_release);

    if (urgent) {
        urgentFlushReq_.store(true, std::memory_order_release);
        LightEvent_Signal(&wakeEvent_);
    } else if (fill >= (kRingCap >> 1)) {
        LightEvent_Signal(&wakeEvent_);
    }
    return true;
}

void O3dsLogger::recordFrame(const FrameInput& in) {
    if (!active_) return;

    // Cache compact crash snapshot (relaxed 32-bit atomics only)
    snapFrame_.store(in.frameIdx, std::memory_order_relaxed);
    snapStateZoneRoom_.store(
        (uint32_t(in.appState) << 24) | (uint32_t(in.zoneIdx) << 16) | uint32_t(uint16_t(in.roomId)),
        std::memory_order_relaxed);
    snapPosX_.store(in.posX_cm, std::memory_order_relaxed);
    snapPosY_.store(in.posY_cm, std::memory_order_relaxed);
    snapPosZ_.store(in.posZ_cm, std::memory_order_relaxed);
    snapArenaKB_.store((std::min<uint32_t>(in.arenaLinKB, 0xFFFFu) << 16) |
                           std::min<uint32_t>(in.arenaHeapKB, 0xFFFFu),
                       std::memory_order_relaxed);
    snapMemKB_.store((std::min<uint32_t>(in.appFreeKB, 0xFFFFu) << 16) |
                         std::min<uint32_t>(in.linFreeKB, 0xFFFFu),
                     std::memory_order_relaxed);

    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::Frame;
    s.relMs = currentRelMs();
    FrameRecord& f = s.u.frame;
    f.frameIdx = in.frameIdx;
    f.dtUs = in.dtUs;
    f.tInput = in.tInput;
    f.tSim = in.tSim;
    f.tAudAnimVfx = in.tAudAnimVfx;
    f.tCullTex = in.tCullTex;
    f.tFrameWait = in.tFrameWait;
    f.tSubmitL = in.tSubmitL;
    f.tSubmitR = in.tSubmitR;
    f.tBottomEnd = in.tBottomEnd;

    f.tris = in.tris;
    f.posX_cm = in.posX_cm;
    f.posY_cm = in.posY_cm;
    f.posZ_cm = in.posZ_cm;

    f.fpsX10 = in.fpsX10;
    f.c3dCpuX100 = in.c3dCpuX100;
    f.c3dGpuX100 = in.c3dGpuX100;
    f.cmdBufX1000 = in.cmdBufX1000;
    f.sliderX100 = in.sliderX100;
    f.visChunks = in.visChunks;
    f.visTrans = (uint8_t)std::min<uint16_t>(in.visTrans, 255);
    f.totChunks = in.totChunks;
    f.texLoaded = in.texLoaded;
    f.texVramKB = in.texVramKB;
    f.texEvictsDelta = (uint8_t)std::min<uint16_t>(in.texEvictsDelta, 255);
    f.texFlushed = (uint8_t)std::min<uint16_t>(in.texFlushed, 255);
    f.texLinFb = (uint8_t)std::min<uint16_t>(in.texLinFb, 255);
    f.vfxParts = in.vfxParts;
    f.bvhQueries = in.bvhQueries;
    f.bvhTris = in.bvhTris;
    f.velX_cm = in.velX_cm;
    f.velY_cm = in.velY_cm;
    f.velZ_cm = in.velZ_cm;
    f.yawX10 = in.yawX10;
    f.fovX10 = in.fovX10;
    f.flags = in.flags;
    f.roomId = in.roomId;

    f.appFreeKB = (uint16_t)std::min<uint32_t>(in.appFreeKB, 0xFFFFu);
    f.linFreeKB = (uint16_t)std::min<uint32_t>(in.linFreeKB, 0xFFFFu);
    f.vramFreeKB = (uint16_t)std::min<uint32_t>(in.vramFreeKB, 0xFFFFu);
    f.arenaLinKB = (uint16_t)std::min<uint32_t>(in.arenaLinKB, 0xFFFFu);
    f.arenaHeapKB = (uint16_t)std::min<uint32_t>(in.arenaHeapKB, 0xFFFFu);

    f.appState = in.appState;
    f.zoneIdx = in.zoneIdx;
    f.simTicks = in.simTicks;
    f.enemies = in.enemies;
    f.dynCols = in.dynCols;
    f.animState = in.animState;
    f.hp = in.hp;
    f.maxHp = in.maxHp;
    f.pwrX2 = in.pwrX2;
    f.bgmRefills = in.bgmRefills;
    f.sfxVoices = in.sfxVoices;
    f.bvhOverflows = in.bvhOverflows;

    pushSlot(s, false);

    if (in.frameIdx - lastWakeFrame_ >= 30) {
        lastWakeFrame_ = in.frameIdx;
        LightEvent_Signal(&wakeEvent_);
    }
}

void O3dsLogger::logBootStage(const char* name, uint32_t ticksElapsed, int32_t rc, uint32_t a, uint32_t b) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::BootStage;
    s.relMs = currentRelMs();
    s.u.boot.name = name;
    s.u.boot.ticks = ticksElapsed;
    s.u.boot.rc = rc;
    s.u.boot.a = a;
    s.u.boot.b = b;
    pushSlot(s, false);
}

void O3dsLogger::logSettings(const SettingsData& st, bool initial) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::Settings;
    s.relMs = currentRelMs();
    s.u.settings.initial = initial ? 1 : 0;
    s.u.settings.flags = (st.invertY ? 1u : 0u) |
                         (st.textureFilterCrisp ? 2u : 0u) |
                         (st.retroAnimFps ? 4u : 0u) |
                         (st.mapRevealAssist ? 8u : 0u) |
                         (st.sandboxAll ? 16u : 0u);
    s.u.settings.preset = st.controlPreset;
    s.u.settings.depthX100 = (uint16_t)std::clamp(int(st.depthScale * 100.0f), 0, 500);
    s.u.settings.bgmX100 = (uint16_t)std::clamp(int(st.bgmVol * 100.0f), 0, 200);
    s.u.settings.sfxX100 = (uint16_t)std::clamp(int(st.sfxVol * 100.0f), 0, 200);
    s.u.settings.camSensX100 = (uint16_t)std::clamp(int(st.camSensitivity * 100.0f), 0, 500);
    pushSlot(s, false);
}

void O3dsLogger::logZoneLoad(int fromZone, int toZone, uint32_t transitionNum, bool ok,
                             uint32_t tFile, uint32_t tTex, uint32_t tEnt, uint32_t tTotal,
                             uint32_t numMats, uint32_t numChunks, uint32_t numColTris,
                             uint32_t numBvhNodes, uint32_t numActors,
                             uint32_t arenaLinKB, uint32_t arenaHeapKB,
                             uint32_t appFreeKB, uint32_t linFreeKB, uint32_t vramFreeKB,
                             uint32_t texLoaded, uint32_t texEvictsDelta, uint32_t texLinFb,
                             float spawnX, float spawnY, float spawnZ, const char* startTag) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::ZoneLoad;
    s.relMs = currentRelMs();
    ZoneLoadRecord& z = s.u.zoneLoad;
    z.fromZone = (int8_t)fromZone;
    z.toZone = (int8_t)toZone;
    z.ok = ok ? 1 : 0;
    z.texLinFb = (uint8_t)std::min<uint32_t>(texLinFb, 255);
    z.transNum = transitionNum;
    z.tFile = tFile;
    z.tTex = tTex;
    z.tEnt = tEnt;
    z.tTotal = tTotal;
    z.numMats = numMats;
    z.numChunks = numChunks;
    z.numColTris = numColTris;
    z.numBvhNodes = numBvhNodes;
    z.numActors = numActors;
    z.arenaLinKB = (uint16_t)std::min<uint32_t>(arenaLinKB, 0xFFFFu);
    z.arenaHeapKB = (uint16_t)std::min<uint32_t>(arenaHeapKB, 0xFFFFu);
    z.appFreeKB = (uint16_t)std::min<uint32_t>(appFreeKB, 0xFFFFu);
    z.linFreeKB = (uint16_t)std::min<uint32_t>(linFreeKB, 0xFFFFu);
    z.vramFreeKB = (uint16_t)std::min<uint32_t>(vramFreeKB, 0xFFFFu);
    z.texLoaded = (uint16_t)std::min<uint32_t>(texLoaded, 0xFFFFu);
    z.texEvictsDelta = (uint16_t)std::min<uint32_t>(texEvictsDelta, 0xFFFFu);
    z.spawnX_cm = int32_t(spawnX * 100.0f);
    z.spawnY_cm = int32_t(spawnY * 100.0f);
    z.spawnZ_cm = int32_t(spawnZ * 100.0f);
    copyTrunc(z.startTag, sizeof(z.startTag), startTag);
    pushSlot(s, true);
}

void O3dsLogger::logStateChange(uint8_t prevState, uint8_t newState, uint32_t extra0, uint32_t extra1) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::StateChange;
    s.relMs = currentRelMs();
    s.u.stateChange.prevState = prevState;
    s.u.stateChange.newState = newState;
    s.u.stateChange.extra0 = extra0;
    s.u.stateChange.extra1 = extra1;
    pushSlot(s, false);
}

void O3dsLogger::logRoomChange(int zoneIdx, int prevRoom, int newRoom, float px, float py, float pz) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::RoomChange;
    s.relMs = currentRelMs();
    s.u.roomChange.zoneIdx = (int16_t)zoneIdx;
    s.u.roomChange.prevRoom = (int16_t)prevRoom;
    s.u.roomChange.newRoom = (int16_t)newRoom;
    s.u.roomChange.posX_cm = int32_t(px * 100.0f);
    s.u.roomChange.posY_cm = int32_t(py * 100.0f);
    s.u.roomChange.posZ_cm = int32_t(pz * 100.0f);
    pushSlot(s, false);
}

void O3dsLogger::logGameplay(LogGameplayKind kind, int32_t id, int32_t val0, int32_t val1, const char* label) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::Gameplay;
    s.relMs = currentRelMs();
    s.u.gameplay.kind = (uint8_t)kind;
    s.u.gameplay.id = id;
    s.u.gameplay.val0 = val0;
    s.u.gameplay.val1 = val1;
    copyTrunc(s.u.gameplay.label, sizeof(s.u.gameplay.label), label);
    bool urgent = (kind == LogGameplayKind::SaveSlot ||
                   kind == LogGameplayKind::EraseSlot ||
                   kind == LogGameplayKind::BossDefeat ||
                   kind == LogGameplayKind::PlayerDie);
    pushSlot(s, urgent);
}

void O3dsLogger::logAssetError(const char* subsystem, int32_t code, const char* path) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::AssetError;
    s.relMs = currentRelMs();
    s.u.assetErr.subsystem = subsystem;
    s.u.assetErr.code = code;
    copyTrunc(s.u.assetErr.path, sizeof(s.u.assetErr.path), path);
    pushSlot(s, true);
}

void O3dsLogger::logAudio(LogAudioKind kind, int32_t rc, uint32_t v0, uint32_t v1, const char* path) {
    if (!active_) return;
    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::AudioInfo;
    s.relMs = currentRelMs();
    s.u.audio.subKind = (uint8_t)kind;
    s.u.audio.rc = rc;
    s.u.audio.v0 = v0;
    s.u.audio.v1 = v1;
    copyTrunc(s.u.audio.path, sizeof(s.u.audio.path), path);
    bool urgent = (kind == LogAudioKind::DspInit && rc != 0);
    pushSlot(s, urgent);
}

void O3dsLogger::formatDiagStatus(char* out, size_t outSize) const {
    if (!out || outSize == 0) return;
    if (!active_) {
        std::snprintf(out, outSize, "OFF(%s)", statusReason_);
        return;
    }
    uint32_t kb = bytesWritten_.load(std::memory_order_relaxed) / 1024;
    uint32_t dr = dropped_.load(std::memory_order_relaxed);
    std::snprintf(out, outSize, "%s %luK d%lu",
                  diskFull_ ? "CAP" : (onCore1_ ? "C1" : "C0"),
                  (unsigned long)kb, (unsigned long)dr);
}

void O3dsLogger::writerEntry(void* arg) {
    static_cast<O3dsLogger*>(arg)->writerLoop();
}

bool O3dsLogger::writeFileRaw(Handle fh, uint64_t& offset, const char* data, size_t len, bool doFlush) {
    if (!fh || len == 0 || diskFull_ || !writerEnabled_.load(std::memory_order_relaxed)) return false;

    uint32_t curBytes = bytesWritten_.load(std::memory_order_relaxed);
    if (curBytes + uint32_t(len) > maxSessionBytes_) {
        diskFull_ = true;
        writerEnabled_.store(false, std::memory_order_relaxed);
        return false;
    }

    uint64_t t0 = svcGetSystemTick();
    inFsWrite_.store(true, std::memory_order_release);
#ifdef P3_TEST_SD_STALL_MS
    svcSleepThread(s64(P3_TEST_SD_STALL_MS) * 1000000LL); // test builds only: simulate a stalling SD card
#endif
    u32 written = 0;
    Result rc = FSFILE_Write(fh, &written, offset, data, u32(len), doFlush ? FS_WRITE_FLUSH : 0);
    inFsWrite_.store(false, std::memory_order_release);
    uint32_t dtUs = ticksToUs(uint32_t(svcGetSystemTick() - t0));

    sdSlow_ = dtUs > kSlowSdWriteUs;
    ++statSdWrites_;
    statSdWriteSumUs_ += dtUs;
    if (dtUs > statSdWriteMaxUs_) statSdWriteMaxUs_ = dtUs;

    if (R_FAILED(rc) || written == 0) {
        diskFull_ = true;
        writerEnabled_.store(false, std::memory_order_relaxed);
        return false;
    }

    offset += written;
    if (fh == eventsFile_) {
        eventsOffsetSnap_.store(uint32_t(offset), std::memory_order_release);
    }
    bytesWritten_.fetch_add(written, std::memory_order_relaxed);
    return true;
}

void O3dsLogger::flushBuffers(bool forceEvents, bool forceFrames, bool fsFlushEvents, bool fsFlushFrames) {
    if (eventStageLen_ > 0 && (forceEvents || eventStageLen_ >= kEventFlushThreshold)) {
        writeFileRaw(eventsFile_, eventsOffset_, eventStage_, eventStageLen_, fsFlushEvents);
        eventStageLen_ = 0;
    }
    if (sdSlow_ && stopping_.load(std::memory_order_acquire)) frameStageLen_ = 0; // closing: events only
    if (frameStageLen_ > 0 && (forceFrames || frameStageLen_ >= kFrameFlushThreshold)) {
        writeFileRaw(framesFile_, framesOffset_, frameStage_, frameStageLen_, fsFlushFrames);
        frameStageLen_ = 0;
    }
}

void O3dsLogger::processFrame(const FrameRecord& f, uint32_t relMs) {
    ++totalFramesLogged_;
    lastZoneIdx_ = f.zoneIdx;
    lastState_ = f.appState;
    lastAppFreeKB_ = f.appFreeKB;
    lastLinFreeKB_ = f.linFreeKB;
    lastVramFreeKB_ = f.vramFreeKB;
    lastArenaLinKB_ = f.arenaLinKB;
    lastArenaHeapKB_ = f.arenaHeapKB;

    // Frame-time histogram
    if (f.dtUs < 16700)      ++histBuckets_[0];
    else if (f.dtUs < 20000) ++histBuckets_[1];
    else if (f.dtUs < 25000) ++histBuckets_[2];
    else if (f.dtUs < 33333) ++histBuckets_[3];
    else if (f.dtUs < 50000) ++histBuckets_[4];
    else if (f.dtUs < 100000)++histBuckets_[5];
    else                     ++histBuckets_[6];

    // Rolling 5s stats
    ++statFrames_;
    if (f.dtUs < statDtMinUs_) statDtMinUs_ = f.dtUs;
    if (f.dtUs > statDtMaxUs_) statDtMaxUs_ = f.dtUs;
    statDtSumUs_ += f.dtUs;
    if (statDtSampleCount_ < 320) {
        statDtSamples_[statDtSampleCount_++] = (uint16_t)std::min<uint32_t>(f.dtUs / 100, 0xFFFFu);
    }
    statCpuSumX100_ += f.c3dCpuX100;
    if (f.c3dCpuX100 > statCpuMaxX100_) statCpuMaxX100_ = f.c3dCpuX100;
    statGpuSumX100_ += f.c3dGpuX100;
    if (f.c3dGpuX100 > statGpuMaxX100_) statGpuMaxX100_ = f.c3dGpuX100;
    if (f.cmdBufX1000 > statCmdMaxX1000_) statCmdMaxX1000_ = f.cmdBufX1000;

    uint32_t simUs = ticksToUs(f.tSim);
    uint32_t waitUs = ticksToUs(f.tFrameWait);
    uint32_t subUs = ticksToUs(f.tSubmitL + f.tSubmitR + f.tBottomEnd);
    statSimSumUs_ += simUs;
    if (simUs > statSimMaxUs_) statSimMaxUs_ = simUs;
    statWaitSumUs_ += waitUs;
    statSubmitSumUs_ += subUs;
    if (subUs > statSubmitMaxUs_) statSubmitMaxUs_ = subUs;

    // Make sure CSV line fits; flush first without forcing synchronous SD commit
    if (frameStageLen_ + 512 > kFrameStageCap) {
        flushBuffers(false, true, false, false);
    }

    const size_t frameStart = frameStageLen_;
    TextWriter w(frameStage_ + frameStageLen_, kFrameStageCap - frameStageLen_);
    w.putU32(f.frameIdx); w.putChar(',');
    w.putU32(relMs); w.putChar(',');
    w.putU32(f.appState); w.putChar(',');
    w.putU32(f.zoneIdx); w.putChar(',');
    w.putI32(f.roomId); w.putChar(',');
    w.putU32(f.dtUs); w.putChar(',');
    w.putFixed1(f.fpsX10); w.putChar(',');
    w.putU32(f.simTicks); w.putChar(',');

    w.putTicksUs(f.tInput); w.putChar(',');
    w.putTicksUs(f.tSim); w.putChar(',');
    w.putTicksUs(f.tAudAnimVfx); w.putChar(',');
    w.putTicksUs(f.tCullTex); w.putChar(',');
    w.putTicksUs(f.tFrameWait); w.putChar(',');
    w.putTicksUs(f.tSubmitL); w.putChar(',');
    w.putTicksUs(f.tSubmitR); w.putChar(',');
    w.putTicksUs(f.tBottomEnd); w.putChar(',');

    w.putFixed2(f.c3dCpuX100); w.putChar(',');
    w.putFixed2(f.c3dGpuX100); w.putChar(',');
    w.putFixed1(f.cmdBufX1000); w.putChar(',');
    w.putU32(f.sliderX100); w.putChar(',');

    w.putU32(f.visChunks); w.putChar(',');
    w.putU32(f.visTrans); w.putChar(',');
    w.putU32(f.totChunks); w.putChar(',');
    w.putU32(f.tris); w.putChar(',');
    w.putU32(f.texLoaded); w.putChar(',');
    w.putU32(f.texVramKB); w.putChar(',');
    w.putU32(f.texEvictsDelta); w.putChar(',');
    w.putU32(f.texFlushed); w.putChar(',');
    w.putU32(f.texLinFb); w.putChar(',');

    w.putU32(f.vfxParts); w.putChar(',');
    w.putU32(f.enemies); w.putChar(',');
    w.putU32(f.dynCols); w.putChar(',');
    w.putU32(f.bvhQueries); w.putChar(',');
    w.putU32(f.bvhTris); w.putChar(',');

    w.putFixed2(f.posX_cm); w.putChar(',');
    w.putFixed2(f.posY_cm); w.putChar(',');
    w.putFixed2(f.posZ_cm); w.putChar(',');
    w.putFixed2(f.velX_cm); w.putChar(',');
    w.putFixed2(f.velY_cm); w.putChar(',');
    w.putFixed2(f.velZ_cm); w.putChar(',');
    w.putFixed1(f.yawX10); w.putChar(',');
    w.putFixed1(f.fovX10); w.putChar(',');
    w.putHex32(f.flags, 4); w.putChar(',');
    w.putU32(f.animState); w.putChar(',');
    w.putU32(f.hp); w.putChar(',');
    w.putU32(f.maxHp); w.putChar(',');
    w.putFixed1(int32_t(f.pwrX2) * 5); w.putChar(',');

    w.putU32(f.appFreeKB); w.putChar(',');
    w.putU32(f.linFreeKB); w.putChar(',');
    w.putU32(f.vramFreeKB); w.putChar(',');
    w.putU32(f.arenaLinKB); w.putChar(',');
    w.putU32(f.arenaHeapKB); w.putChar(',');
    w.putU32(f.bgmRefills); w.putChar(',');
    w.putU32(f.sfxVoices); w.putChar('\n');
    frameStageLen_ += w.length();
    O3dsRemote::instance().onFrameBytes(frameStage_ + frameStart, w.length());

    // Automatic anomaly alerts into events.log
    auto ensureEventSpace = [&]() {
        if (eventStageLen_ + 384 > kEventStageCap) flushBuffers(true, false, false, false);
    };

    // 1. Frame hitch (> 33.33 ms, rate-limited 1 per 250ms)
    if (f.dtUs > 33333 && f.frameIdx > 5) {
        if (relMs - lastHitchMs_ >= 250) {
            ensureEventSpace();
            const size_t evStart = eventStageLen_;
            TextWriter ew(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
            ew.putTimestamp(relMs);
            ew.putStr("HITCH f="); ew.putU32(f.frameIdx);
            ew.putStr(" dt="); ew.putFixed2(int32_t(f.dtUs / 10)); ew.putStr("ms");
            if (suppressedHitches_ > 0) {
                ew.putStr(" (+"); ew.putU32(suppressedHitches_); ew.putStr(" supp)");
                suppressedHitches_ = 0;
            }
            ew.putStr(" "); ew.putStr(stateNameStr(f.appState));
            ew.putStr("/"); ew.putStr(zoneShortStr(f.zoneIdx));
            ew.putStr(" rm="); ew.putI32(f.roomId);
            ew.putStr(" pos=("); ew.putFixed1(f.posX_cm / 10); ew.putChar(',');
            ew.putFixed1(f.posY_cm / 10); ew.putChar(',');
            ew.putFixed1(f.posZ_cm / 10); ew.putStr(")");
            ew.putStr(" ms[in="); ew.putTicksMs2(f.tInput);
            ew.putStr(" sim="); ew.putTicksMs2(f.tSim);
            ew.putStr(" aav="); ew.putTicksMs2(f.tAudAnimVfx);
            ew.putStr(" cull="); ew.putTicksMs2(f.tCullTex);
            ew.putStr(" wait="); ew.putTicksMs2(f.tFrameWait);
            ew.putStr(" L="); ew.putTicksMs2(f.tSubmitL);
            ew.putStr(" R="); ew.putTicksMs2(f.tSubmitR);
            ew.putStr(" bot="); ew.putTicksMs2(f.tBottomEnd);
            ew.putStr("] c3d="); ew.putFixed2(f.c3dCpuX100); ew.putChar('/'); ew.putFixed2(f.c3dGpuX100);
            ew.putStr(" cmd="); ew.putFixed1(f.cmdBufX1000); ew.putStr("%");
            ew.putStr(" ch="); ew.putU32(f.visChunks); ew.putChar('/'); ew.putU32(f.totChunks);
            ew.putStr(" tri="); ew.putU32(f.tris);
            ew.putStr(" tex="); ew.putU32(f.texFlushed); ew.putChar('/'); ew.putU32(f.texEvictsDelta); ew.putChar('/'); ew.putU32(f.texLinFb);
            ew.putStr(" bgmR="); ew.putU32(f.bgmRefills);
            ew.putStr(" bvhT="); ew.putU32(f.bvhTris);
            ew.putChar('\n');
            eventStageLen_ += ew.length();
            O3dsRemote::instance().onEventBytes(eventStage_ + evStart, ew.length());
            ++totalEventsLogged_;
            lastHitchMs_ = relMs;
        } else {
            ++suppressedHitches_;
        }
    }

    // 2. GPU Command buffer tracking + near overflow warning (>= 75%)
    if (f.cmdBufX1000 > maxCmdBufX1000_) maxCmdBufX1000_ = f.cmdBufX1000;
    if (f.cmdBufX1000 >= 750 && (f.cmdBufX1000 >= maxCmdBufX1000_ || relMs - lastCmdBufWarnMs_ >= 1000)) {
        lastCmdBufWarnMs_ = relMs;
        ensureEventSpace();
        const size_t evStart = eventStageLen_;
        TextWriter ew(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
        ew.putTimestamp(relMs);
        ew.putStr("WARN CMDBUF f="); ew.putU32(f.frameIdx);
        ew.putStr(" pct="); ew.putFixed1(f.cmdBufX1000); ew.putStr("% peak=");
        ew.putFixed1(maxCmdBufX1000_); ew.putStr("% ch="); ew.putU32(f.visChunks);
        ew.putStr(" tri="); ew.putU32(f.tris); ew.putChar('\n');
        eventStageLen_ += ew.length();
        O3dsRemote::instance().onEventBytes(eventStage_ + evStart, ew.length());
        ++totalEventsLogged_;
    }

    // 3. Low memory watermark drop (>= 64 KB below previous session minimum while in low-headroom territory)
    {
        bool firstApp = (minAppFreeKB_ == 0xFFFFFFFFu);
        bool firstLin = (minLinFreeKB_ == 0xFFFFFFFFu);
        bool firstVram = (minVramFreeKB_ == 0xFFFFFFFFu);
        bool appDrop = (f.appFreeKB > 0) && !firstApp && (uint32_t(f.appFreeKB) + 64u <= minAppFreeKB_) && (f.appFreeKB < 2048u);
        bool linDrop = (f.linFreeKB > 0) && !firstLin && (uint32_t(f.linFreeKB) + 64u <= minLinFreeKB_) && (f.linFreeKB < 1536u);
        bool vramDrop = (f.vramFreeKB > 0) && !firstVram && (uint32_t(f.vramFreeKB) + 64u <= minVramFreeKB_) && (f.vramFreeKB < 1024u);
        if (f.appFreeKB > 0 && f.appFreeKB < minAppFreeKB_) minAppFreeKB_ = f.appFreeKB;
        if (f.linFreeKB > 0 && f.linFreeKB < minLinFreeKB_) minLinFreeKB_ = f.linFreeKB;
        if (f.vramFreeKB > 0 && f.vramFreeKB < minVramFreeKB_) minVramFreeKB_ = f.vramFreeKB;
        if (appDrop || linDrop || vramDrop) {
            ensureEventSpace();
            const size_t evStart = eventStageLen_;
            TextWriter ew(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
            ew.putTimestamp(relMs);
            ew.putStr("WARN MEM_LOW f="); ew.putU32(f.frameIdx);
            ew.putStr(" App="); ew.putU32(f.appFreeKB); ew.putStr("K(min="); ew.putU32(minAppFreeKB_ == 0xFFFFFFFFu ? 0 : minAppFreeKB_);
            ew.putStr("K) Lin="); ew.putU32(f.linFreeKB); ew.putStr("K(min="); ew.putU32(minLinFreeKB_ == 0xFFFFFFFFu ? 0 : minLinFreeKB_);
            ew.putStr("K) VRAM="); ew.putU32(f.vramFreeKB); ew.putStr("K(min="); ew.putU32(minVramFreeKB_ == 0xFFFFFFFFu ? 0 : minVramFreeKB_);
            ew.putStr("K) "); ew.putStr(zoneShortStr(f.zoneIdx)); ew.putChar('\n');
            eventStageLen_ += ew.length();
            O3dsRemote::instance().onEventBytes(eventStage_ + evStart, ew.length());
            ++totalEventsLogged_;
        }
    }

    // 4. Texture cache thrash or linear fallback increase during gameplay
    if (f.texEvictsDelta > 0 || f.texLinFb > lastTexLinFb_) {
        if (f.appState == 2) {
            ensureEventSpace();
            const size_t evStart = eventStageLen_;
            TextWriter ew(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
            ew.putTimestamp(relMs);
            ew.putStr("WARN TEX_THRASH f="); ew.putU32(f.frameIdx);
            ew.putStr(" evicts="); ew.putU32(f.texEvictsDelta);
            ew.putStr(" linFb="); ew.putU32(f.texLinFb);
            ew.putStr(" loaded="); ew.putU32(f.texLoaded);
            ew.putStr(" vram="); ew.putU32(f.texVramKB); ew.putStr("K ");
            ew.putStr(zoneShortStr(f.zoneIdx)); ew.putChar('\n');
            eventStageLen_ += ew.length();
            O3dsRemote::instance().onEventBytes(eventStage_ + evStart, ew.length());
            ++totalEventsLogged_;
        }
    }
    lastTexLinFb_ = f.texLinFb;

    // 5. Simulation fixed-step clamp
    if (f.simTicks >= 4 && relMs - lastSimClampWarnMs_ >= 1000) {
        lastSimClampWarnMs_ = relMs;
        ensureEventSpace();
        const size_t evStart = eventStageLen_;
        TextWriter ew(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
        ew.putTimestamp(relMs);
        ew.putStr("WARN SIM_CLAMP f="); ew.putU32(f.frameIdx);
        ew.putStr(" ticks="); ew.putU32(f.simTicks);
        ew.putStr(" dt="); ew.putFixed2(int32_t(f.dtUs / 10)); ew.putStr("ms\n");
        eventStageLen_ += ew.length();
        O3dsRemote::instance().onEventBytes(eventStage_ + evStart, ew.length());
        ++totalEventsLogged_;
    }

    // 6. BVH candidate truncation overflow
    if (f.bvhOverflows > 0) {
        ensureEventSpace();
        const size_t evStart = eventStageLen_;
        TextWriter ew(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
        ew.putTimestamp(relMs);
        ew.putStr("WARN BVH_OVF f="); ew.putU32(f.frameIdx);
        ew.putStr(" ovf="); ew.putU32(f.bvhOverflows);
        ew.putStr(" "); ew.putStr(zoneShortStr(f.zoneIdx));
        ew.putStr(" rm="); ew.putI32(f.roomId); ew.putChar('\n');
        eventStageLen_ += ew.length();
        O3dsRemote::instance().onEventBytes(eventStage_ + evStart, ew.length());
        ++totalEventsLogged_;
    }
}

void O3dsLogger::processSlot(const RecordSlot& slot) {
    if ((RecordKind)slot.kind == RecordKind::Frame) {
        processFrame(slot.u.frame, slot.relMs);
        return;
    }

    if (eventStageLen_ + 512 > kEventStageCap) {
        flushBuffers(true, false, false, false);
    }
    const size_t evStart = eventStageLen_;
    TextWriter w(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
    w.putTimestamp(slot.relMs);

    switch ((RecordKind)slot.kind) {
        case RecordKind::BootStage: {
            const auto& b = slot.u.boot;
            w.putStr("BOOT "); w.putStr(b.name ? b.name : "?");
            w.putStr(" "); w.putTicksMs2(b.ticks); w.putStr("ms rc=");
            w.putI32(b.rc);
            if (b.a || b.b) {
                w.putStr(" a="); w.putU32(b.a); w.putStr(" b="); w.putU32(b.b);
            }
            w.putChar('\n');
            break;
        }
        case RecordKind::Settings: {
            const auto& st = slot.u.settings;
            w.putStr(st.initial ? "SETTINGS_INIT" : "SETTINGS_CHG");
            w.putStr(" preset="); w.putU32(st.preset);
            w.putStr(" depth="); w.putFixed2(st.depthX100);
            w.putStr(" bgm="); w.putFixed2(st.bgmX100);
            w.putStr(" sfx="); w.putFixed2(st.sfxX100);
            w.putStr(" sens="); w.putFixed2(st.camSensX100);
            w.putStr(" invY="); w.putU32(st.flags & 1);
            w.putStr(" crisp="); w.putU32((st.flags >> 1) & 1);
            w.putStr(" retro15="); w.putU32((st.flags >> 2) & 1);
            w.putStr(" mapRev="); w.putU32((st.flags >> 3) & 1);
            w.putStr(" sandbox="); w.putU32((st.flags >> 4) & 1);
            w.putChar('\n');
            break;
        }
        case RecordKind::ZoneLoad: {
            const auto& z = slot.u.zoneLoad;
            w.putStr(z.ok ? "ZONE_LOAD " : "ZONE_LOAD_FAIL ");
            w.putStr(zoneShortStr(z.fromZone)); w.putStr(" -> "); w.putStr(zoneShortStr(z.toZone));
            w.putStr(" tr="); w.putU32(z.transNum);
            if (z.startTag[0]) { w.putStr(" tag="); w.putStr(z.startTag); }
            w.putStr(" ms[tot="); w.putTicksMs2(z.tTotal);
            w.putStr(" file="); w.putTicksMs2(z.tFile);
            w.putStr(" tex="); w.putTicksMs2(z.tTex);
            w.putStr(" ent="); w.putTicksMs2(z.tEnt);
            w.putStr("] cnt[m="); w.putU32(z.numMats);
            w.putStr(" ch="); w.putU32(z.numChunks);
            w.putStr(" col="); w.putU32(z.numColTris);
            w.putStr(" bvh="); w.putU32(z.numBvhNodes);
            w.putStr(" act="); w.putU32(z.numActors);
            w.putStr("] arena[L="); w.putU32(z.arenaLinKB);
            w.putStr("K H="); w.putU32(z.arenaHeapKB);
            w.putStr("K] free[App="); w.putU32(z.appFreeKB);
            w.putStr("K Lin="); w.putU32(z.linFreeKB);
            w.putStr("K VRAM="); w.putU32(z.vramFreeKB);
            w.putStr("K] tex[ld="); w.putU32(z.texLoaded);
            w.putStr(" ev="); w.putU32(z.texEvictsDelta);
            w.putStr(" linFb="); w.putU32(z.texLinFb);
            w.putStr("] spawn=("); w.putFixed2(z.spawnX_cm); w.putChar(',');
            w.putFixed2(z.spawnY_cm); w.putChar(',');
            w.putFixed2(z.spawnZ_cm); w.putStr(")\n");
            break;
        }
        case RecordKind::StateChange: {
            const auto& sc = slot.u.stateChange;
            w.putStr("STATE "); w.putStr(stateNameStr(sc.prevState));
            w.putStr(" -> "); w.putStr(stateNameStr(sc.newState));
            if (sc.extra0 || sc.extra1) {
                w.putStr(" e0="); w.putU32(sc.extra0);
                w.putStr(" e1="); w.putU32(sc.extra1);
            }
            w.putChar('\n');
            break;
        }
        case RecordKind::RoomChange: {
            const auto& rc = slot.u.roomChange;
            w.putStr("ROOM "); w.putStr(zoneShortStr(rc.zoneIdx));
            w.putChar(' '); w.putI32(rc.prevRoom); w.putStr(" -> "); w.putI32(rc.newRoom);
            w.putStr(" pos=("); w.putFixed1(rc.posX_cm / 10); w.putChar(',');
            w.putFixed1(rc.posY_cm / 10); w.putChar(',');
            w.putFixed1(rc.posZ_cm / 10); w.putStr(")\n");
            break;
        }
        case RecordKind::Gameplay: {
            const auto& g = slot.u.gameplay;
            w.putStr(gameplayKindStr(g.kind));
            w.putStr(" id="); w.putI32(g.id);
            w.putStr(" v0="); w.putI32(g.val0);
            w.putStr(" v1="); w.putI32(g.val1);
            if (g.label[0]) {
                w.putStr(" "); w.putStr(g.label);
            }
            w.putChar('\n');
            break;
        }
        case RecordKind::AssetError: {
            const auto& e = slot.u.assetErr;
            w.putStr("ASSET_ERR "); w.putStr(e.subsystem ? e.subsystem : "?");
            w.putStr(" code="); w.putI32(e.code);
            w.putStr(" path="); w.putStr(e.path);
            w.putChar('\n');
            break;
        }
        case RecordKind::AudioInfo: {
            const auto& a = slot.u.audio;
            w.putStr(audioKindStr(a.subKind));
            w.putStr(" rc=0x"); w.putHex32(uint32_t(a.rc));
            w.putStr(" v0="); w.putU32(a.v0);
            w.putStr(" v1="); w.putU32(a.v1);
            if (a.path[0]) { w.putStr(" "); w.putStr(a.path); }
            w.putChar('\n');
            break;
        }
        case RecordKind::AptEvent: {
            w.putStr("APT "); w.putStr(aptHookStr(slot.u.apt.hookType));
            w.putStr(" f="); w.putU32(snapFrame_.load(std::memory_order_relaxed));
            w.putChar('\n');
            break;
        }
        default:
            return;
    }

    eventStageLen_ += w.length();
    O3dsRemote::instance().onEventBytes(eventStage_ + evStart, w.length());
    ++totalEventsLogged_;
}

void O3dsLogger::emitStatSummary(uint32_t nowMs) {
    if (statFrames_ == 0) return;

    // Sort small sample buffer (<= 320 entries) with insertion sort for p95
    for (uint32_t i = 1; i < statDtSampleCount_; ++i) {
        uint16_t key = statDtSamples_[i];
        int j = int(i) - 1;
        while (j >= 0 && statDtSamples_[j] > key) {
            statDtSamples_[j + 1] = statDtSamples_[j];
            --j;
        }
        statDtSamples_[j + 1] = key;
    }
    uint32_t p95Us = (statDtSampleCount_ > 0)
                         ? uint32_t(statDtSamples_[(statDtSampleCount_ * 95) / 100]) * 100
                         : 0;
    uint32_t avgDtUs = uint32_t(statDtSumUs_ / statFrames_);
    uint32_t avgCpuX100 = statCpuSumX100_ / statFrames_;
    uint32_t avgGpuX100 = statGpuSumX100_ / statFrames_;
    uint32_t avgSimUs = statSimSumUs_ / statFrames_;
    uint32_t avgWaitUs = statWaitSumUs_ / statFrames_;
    uint32_t avgSubUs = statSubmitSumUs_ / statFrames_;
    uint32_t avgSdUs = (statSdWrites_ > 0) ? (statSdWriteSumUs_ / statSdWrites_) : 0;

    u8 bat = 0, chg = 0;
    bool adapter = false;
    if (ptmuOk_) {
        PTMU_GetBatteryLevel(&bat);
        PTMU_GetBatteryChargeState(&chg);
        PTMU_GetAdapterState(&adapter);
    }

    if (eventStageLen_ + 512 > kEventStageCap) {
        flushBuffers(true, false, false, false);
    }
    const size_t statStart = eventStageLen_;
    TextWriter w(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
    w.putTimestamp(nowMs);
    w.putStr("STAT "); w.putStr(stateNameStr(lastState_));
    w.putChar('/'); w.putStr(zoneShortStr(lastZoneIdx_));
    w.putStr(" n="); w.putU32(statFrames_);
    w.putStr(" dt(ms)[min="); w.putFixed2(int32_t(statDtMinUs_ / 10));
    w.putStr(" avg="); w.putFixed2(int32_t(avgDtUs / 10));
    w.putStr(" p95="); w.putFixed2(int32_t(p95Us / 10));
    w.putStr(" max="); w.putFixed2(int32_t(statDtMaxUs_ / 10));
    w.putStr("] c3d(ms)[cpu="); w.putFixed2(int32_t(avgCpuX100));
    w.putChar('/'); w.putFixed2(int32_t(statCpuMaxX100_));
    w.putStr(" gpu="); w.putFixed2(int32_t(avgGpuX100));
    w.putChar('/'); w.putFixed2(int32_t(statGpuMaxX100_));
    w.putStr(" cmdMax="); w.putFixed1(int32_t(statCmdMaxX1000_));
    w.putStr("%] ph(ms)[sim="); w.putFixed2(int32_t(avgSimUs / 10));
    w.putChar('/'); w.putFixed2(int32_t(statSimMaxUs_ / 10));
    w.putStr(" wait="); w.putFixed2(int32_t(avgWaitUs / 10));
    w.putStr(" sub="); w.putFixed2(int32_t(avgSubUs / 10));
    w.putChar('/'); w.putFixed2(int32_t(statSubmitMaxUs_ / 10));
    w.putStr("] mem(K)[App="); w.putU32(lastAppFreeKB_);
    w.putStr(" Lin="); w.putU32(lastLinFreeKB_);
    w.putStr(" VRAM="); w.putU32(lastVramFreeKB_);
    w.putStr(" A="); w.putU32(lastArenaLinKB_); w.putChar('/'); w.putU32(lastArenaHeapKB_);
    w.putStr("] hw[bat="); w.putU32(bat);
    w.putStr(" chg="); w.putU32(chg);
    w.putStr(" ac="); w.putU32(adapter ? 1 : 0);
    w.putStr(" wifi="); w.putU32(osGetWifiStrength());
    w.putStr(" hs="); w.putU32(osIsHeadsetConnected() ? 1 : 0);
    w.putStr(" 3d="); w.putU32(uint32_t(osGet3DSliderState() * 100.0f));
    w.putStr("] log[rp="); w.putU32(statRingPeakPct_);
    w.putStr("% sd="); w.putU32(statSdWrites_);
    w.putChar('('); w.putFixed2(int32_t(avgSdUs / 10));
    w.putChar('/'); w.putFixed2(int32_t(statSdWriteMaxUs_ / 10));
    w.putStr("ms) tot="); w.putU32(bytesWritten_.load(std::memory_order_relaxed) / 1024);
    w.putStr("K dr="); w.putU32(dropped_.load(std::memory_order_relaxed));
    w.putStr("]\n");
    eventStageLen_ += w.length();
    O3dsRemote::instance().onEventBytes(eventStage_ + statStart, w.length());
    ++totalEventsLogged_;

    // Reset rolling window
    statFrames_ = 0;
    statDtMinUs_ = 0xFFFFFFFFu;
    statDtMaxUs_ = 0;
    statDtSumUs_ = 0;
    statCpuSumX100_ = 0;
    statCpuMaxX100_ = 0;
    statGpuSumX100_ = 0;
    statGpuMaxX100_ = 0;
    statCmdMaxX1000_ = 0;
    statSimSumUs_ = 0;
    statSimMaxUs_ = 0;
    statWaitSumUs_ = 0;
    statSubmitSumUs_ = 0;
    statSubmitMaxUs_ = 0;
    statDtSampleCount_ = 0;
    statRingPeakPct_ = 0;
    statSdWrites_ = 0;
    statSdWriteSumUs_ = 0;
    statSdWriteMaxUs_ = 0;
}

void O3dsLogger::emitSessionEnd() {
    uint32_t nowMs = currentRelMs();
    emitStatSummary(nowMs);
    if (eventStageLen_ + 512 > kEventStageCap) flushBuffers(true, false, true, false);

    const size_t endStart = eventStageLen_;
    TextWriter w(eventStage_ + eventStageLen_, kEventStageCap - eventStageLen_);
    w.putTimestamp(nowMs);
    w.putStr("=== SESSION_END === dur="); w.putU32(nowMs / 1000); w.putChar('s');
    w.putStr(" frames="); w.putU32(totalFramesLogged_);
    w.putStr(" events="); w.putU32(totalEventsLogged_);
    w.putStr(" dropped="); w.putU32(dropped_.load(std::memory_order_relaxed));
    w.putStr(" bytes="); w.putU32(bytesWritten_.load(std::memory_order_relaxed));
    w.putStr(" diskFull="); w.putU32(diskFull_ ? 1 : 0);
    w.putStr("\nMinFree(K): App="); w.putU32(minAppFreeKB_ == 0xFFFFFFFFu ? 0 : minAppFreeKB_);
    w.putStr(" Lin="); w.putU32(minLinFreeKB_ == 0xFFFFFFFFu ? 0 : minLinFreeKB_);
    w.putStr(" VRAM="); w.putU32(minVramFreeKB_ == 0xFFFFFFFFu ? 0 : minVramFreeKB_);
    w.putStr(" MaxCmdBuf="); w.putFixed1(int32_t(maxCmdBufX1000_));
    w.putStr("%\nHist: <16.7ms="); w.putU32(histBuckets_[0]);
    w.putStr(" 16.7-20="); w.putU32(histBuckets_[1]);
    w.putStr(" 20-25="); w.putU32(histBuckets_[2]);
    w.putStr(" 25-33.3="); w.putU32(histBuckets_[3]);
    w.putStr(" 33.3-50="); w.putU32(histBuckets_[4]);
    w.putStr(" 50-100="); w.putU32(histBuckets_[5]);
    w.putStr(" >=100="); w.putU32(histBuckets_[6]);
    w.putChar('\n');
    eventStageLen_ += w.length();
    O3dsRemote::instance().onEventBytes(eventStage_ + endStart, w.length());
}

// On a slow card, closing must not wait for the queued per-frame rows: keep the events only
bool O3dsLogger::skipFrameOnStop(const RecordSlot& s) const {
    return sdSlow_ && s.kind == (uint8_t)RecordKind::Frame && stopping_.load(std::memory_order_acquire);
}

void O3dsLogger::writerLoop() {
    while (true) {
        LightEvent_WaitTimeout(&wakeEvent_, 250000000ULL); // 250ms wake interval

        bool isStopping = stopping_.load(std::memory_order_acquire);
        bool urgentReq = urgentFlushReq_.exchange(false, std::memory_order_acq_rel);

        // Drain ring buffer
        uint32_t tail = tail_.load(std::memory_order_relaxed);
        uint32_t head = head_.load(std::memory_order_acquire);
        uint32_t avail = head - tail;
        uint32_t pct = (avail * 100) / kRingCap;
        if (pct > statRingPeakPct_) statRingPeakPct_ = pct;

        uint32_t drained = 0;
        while (tail != head) {
            RecordSlot s = ring_[tail & kRingMask];
            ++tail;
            tail_.store(tail, std::memory_order_release);
            if (skipFrameOnStop(s)) dropped_.fetch_add(1, std::memory_order_relaxed);
            else                    processSlot(s);
            ++drained;
            if ((drained & 63u) == 0) {
                head = head_.load(std::memory_order_acquire);
            }
        }

        uint32_t nowMs = currentRelMs();
        if (nowMs - lastStatMs_ >= 5000) {
            emitStatSummary(nowMs);
            lastStatMs_ = nowMs;
        }

        // Defer non-urgent SD writes during zone RomFS loads to prevent bus contention
        bool defer = ioBusy_.load(std::memory_order_acquire) && !isStopping && !urgentReq;
        // Closing on a slow card: the final write below holds everything, so do not write twice
        if (isStopping && sdSlow_) defer = true;
        if (!defer) {
            bool periodicFlush = (nowMs - lastFlushMs_ >= 3000);
            bool needEv = urgentReq || periodicFlush || (eventStageLen_ >= kEventFlushThreshold);
            bool needFr = urgentReq || periodicFlush || (frameStageLen_ >= kFrameFlushThreshold);
            if (needEv || needFr) {
                flushBuffers(needEv, needFr, urgentReq, urgentReq);
                lastFlushMs_ = nowMs;
            }
        }

        if (urgentReq) {
            flushDoneFlag_.store(true, std::memory_order_release);
        }

        if (isStopping) {
            // Final drain in case main pushed right before join
            tail = tail_.load(std::memory_order_relaxed);
            head = head_.load(std::memory_order_acquire);
            while (tail != head) {
                RecordSlot s = ring_[tail & kRingMask];
                ++tail;
                tail_.store(tail, std::memory_order_release);
                if (skipFrameOnStop(s)) dropped_.fetch_add(1, std::memory_order_relaxed);
                else                    processSlot(s);
            }
            emitSessionEnd();
            flushBuffers(true, true, true, true);
            break;
        }
    }
    threadExit(0);
}

void O3dsLogger::aptHookCallback(APT_HookType hook, void* param) {
    auto* self = static_cast<O3dsLogger*>(param);
    if (!self || !self->active_) return;

    RecordSlot s{};
    s.kind = (uint8_t)RecordKind::AptEvent;
    s.relMs = self->currentRelMs();
    s.u.apt.hookType = (uint8_t)hook;

    bool shouldWaitFlush = (hook == APTHOOK_ONSUSPEND ||
                            hook == APTHOOK_ONSLEEP ||
                            hook == APTHOOK_ONEXIT);
    if (shouldWaitFlush) {
        self->flushDoneFlag_.store(false, std::memory_order_release);
    }
    self->pushSlot(s, shouldWaitFlush);

    if (shouldWaitFlush) {
        // Bounded wait <= 400ms so HOME menu/sleep never hangs
        for (int i = 0; i < 40; ++i) {
            if (self->flushDoneFlag_.load(std::memory_order_acquire)) break;
            svcSleepThread(10000000LL); // 10ms
        }
    }
}

void O3dsLogger::exceptionHandler(ERRF_ExceptionInfo* excep, CpuRegisters* regs) {
    O3dsLogger::instance().handleException(excep, regs);
    ERRF_ExceptionHandler(excep, regs);
}

void O3dsLogger::handleException(ERRF_ExceptionInfo* excep, CpuRegisters* regs) {
    if (!filesOpen_ || !eventsFile_ || diskFull_ || inFsWrite_.load(std::memory_order_acquire)) {
        return;
    }

    TextWriter w(excBuf_, sizeof(excBuf_));
    w.putStr("\n!!! CPU EXCEPTION !!!\n");
    w.putStr("Type: "); w.putStr(excep ? excepTypeStr(excep->type) : "?");
    if (excep) {
        w.putStr(" FSR=0x"); w.putHex32(excep->fsr);
        w.putStr(" FAR=0x"); w.putHex32(excep->far);
        w.putStr(" FPEXC=0x"); w.putHex32(excep->fpexc);
    }
    w.putChar('\n');

    if (regs) {
        w.putStr("PC=0x"); w.putHex32(regs->pc);
        w.putStr(" LR=0x"); w.putHex32(regs->lr);
        w.putStr(" SP=0x"); w.putHex32(regs->sp);
        w.putStr(" CPSR=0x"); w.putHex32(regs->cpsr);
        w.putChar('\n');
        for (int i = 0; i < 13; ++i) {
            w.putChar('R'); w.putU32(uint32_t(i)); w.putStr("=0x");
            w.putHex32(regs->r[i]);
            w.putChar(((i % 4) == 3 || i == 12) ? '\n' : ' ');
        }
    }

    uint32_t packed = snapStateZoneRoom_.load(std::memory_order_relaxed);
    uint8_t st = uint8_t((packed >> 24) & 0xFFu);
    uint8_t zn = uint8_t((packed >> 16) & 0xFFu);
    int16_t rm = int16_t(uint16_t(packed & 0xFFFFu));
    uint32_t arenaP = snapArenaKB_.load(std::memory_order_relaxed);
    uint32_t memP = snapMemKB_.load(std::memory_order_relaxed);

    w.putStr("Snap: f="); w.putU32(snapFrame_.load(std::memory_order_relaxed));
    w.putStr(" state="); w.putStr(stateNameStr(st));
    w.putStr(" zone="); w.putStr(zoneShortStr(zn));
    w.putStr(" rm="); w.putI32(rm);
    w.putStr(" pos=("); w.putFixed2(snapPosX_.load(std::memory_order_relaxed)); w.putChar(',');
    w.putFixed2(snapPosY_.load(std::memory_order_relaxed)); w.putChar(',');
    w.putFixed2(snapPosZ_.load(std::memory_order_relaxed)); w.putStr(")");
    w.putStr(" arena="); w.putU32(arenaP >> 16); w.putStr("K/"); w.putU32(arenaP & 0xFFFFu);
    w.putStr("K free="); w.putU32(memP >> 16); w.putStr("K/"); w.putU32(memP & 0xFFFFu);
    w.putStr("K\n");

    u32 wr = 0;
    FSFILE_Write(eventsFile_, &wr, uint64_t(eventsOffsetSnap_.load(std::memory_order_acquire)),
                 excBuf_, u32(w.length()), FS_WRITE_FLUSH);
}
