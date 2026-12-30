#include "save_system.h"
#include "o3ds_logger.h"
#include <3ds.h>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

uint32_t SaveSystem::calcCrc32(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
        }
    }
    return ~crc;
}

void SaveSystem::init() {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/Pseudoregalia3DS", 0777);
    // Clean up any orphaned .tmp files from interrupted writes
    std::remove("sdmc:/3ds/Pseudoregalia3DS/settings.sav.tmp");
    for (int i = 0; i < kNumSlots; ++i) {
        char tmp[96];
        std::snprintf(tmp, sizeof(tmp), "sdmc:/3ds/Pseudoregalia3DS/slot%d.sav.tmp", i);
        std::remove(tmp);
    }
}

static bool openOrFormatSaveArchive(FS_Archive& archive, bool formatIfMissing) {
    static bool sArchiveFormatFailed = false;
    if (R_SUCCEEDED(FSUSER_OpenArchive(&archive, ARCHIVE_SAVEDATA, fsMakePath(PATH_EMPTY, "")))) {
        return true;
    }
    if (!formatIfMissing || sArchiveFormatFailed) return false;
    // 3DS FS:FormatSaveData (0x084C0242): try standard 4KB blockSize (0x1000, duplicateData=true),
    // then 512B blockSize (0x200, duplicateData=true), then 512KB/512B block count (1024, duplicateData=false).
    const struct { u32 blk; bool dup; } kAttempts[3] = {
        {0x1000u, true},
        {0x0200u, true},
        {1024u,   false},
    };
    Result rc = -1;
    for (int i = 0; i < 3; ++i) {
        rc = FSUSER_FormatSaveData(ARCHIVE_SAVEDATA, fsMakePath(PATH_EMPTY, ""),
                                   kAttempts[i].blk, 10, 10, 11, 11, kAttempts[i].dup);
        if (R_SUCCEEDED(rc)) break;
    }
    if (R_FAILED(rc)) {
        sArchiveFormatFailed = true;
        O3dsLogger::instance().logAssetError("Save::format", int32_t(rc), "ARCHIVE_SAVEDATA");
        return false;
    }
    return R_SUCCEEDED(FSUSER_OpenArchive(&archive, ARCHIVE_SAVEDATA, fsMakePath(PATH_EMPTY, "")));
}

bool SaveSystem::readFile(const char* name, void* buf, size_t len) {
    // Try CIA SaveData archive first, fallback to sdmc
    FS_Archive archive = 0;
    if (openOrFormatSaveArchive(archive, false)) {
        Handle fh = 0;
        char apath[64];
        std::snprintf(apath, sizeof(apath), "/%s", name);
        if (R_SUCCEEDED(FSUSER_OpenFile(&fh, archive, fsMakePath(PATH_ASCII, apath), FS_OPEN_READ, 0))) {
            u32 readBytes = 0;
            Result rc = FSFILE_Read(fh, &readBytes, 0, buf, (u32)len);
            FSFILE_Close(fh);
            FSUSER_CloseArchive(archive);
            if (R_SUCCEEDED(rc) && readBytes == len) return true;
        } else {
            FSUSER_CloseArchive(archive);
        }
    }

    char path[96];
    std::snprintf(path, sizeof(path), "sdmc:/3ds/Pseudoregalia3DS/%s", name);
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    bool ok = (std::fread(buf, 1, len, f) == len);
    std::fclose(f);
    return ok;
}

bool SaveSystem::writeFile(const char* name, const void* buf, size_t len) {
    FS_Archive archive = 0;
    if (openOrFormatSaveArchive(archive, true)) {
        Handle fh = 0;
        char apath[64];
        std::snprintf(apath, sizeof(apath), "/%s", name);
        if (R_SUCCEEDED(FSUSER_OpenFile(&fh, archive, fsMakePath(PATH_ASCII, apath), FS_OPEN_WRITE | FS_OPEN_CREATE, 0))) {
            u32 written = 0;
            Result rc = FSFILE_Write(fh, &written, 0, buf, (u32)len, FS_WRITE_FLUSH);
            FSFILE_Close(fh);
            FSUSER_ControlArchive(archive, ARCHIVE_ACTION_COMMIT_SAVE_DATA, nullptr, 0, nullptr, 0);
            FSUSER_CloseArchive(archive);
            if (R_SUCCEEDED(rc) && written == len) return true;
        } else {
            FSUSER_CloseArchive(archive);
        }
    }

    char tmp[112], path[96];
    std::snprintf(tmp, sizeof(tmp), "sdmc:/3ds/Pseudoregalia3DS/%s.tmp", name);
    std::snprintf(path, sizeof(path), "sdmc:/3ds/Pseudoregalia3DS/%s", name);
    FILE* f = std::fopen(tmp, "wb");
    if (!f) return false;
    bool ok = (std::fwrite(buf, 1, len, f) == len);
    std::fclose(f);
    if (ok) {
        // On 3DS SDMC, rename() fails if destination already exists; remove destination first
        std::remove(path);
        if (std::rename(tmp, path) != 0) {
            std::remove(tmp);
            FILE* f2 = std::fopen(path, "wb");
            if (!f2) return false;
            ok = (std::fwrite(buf, 1, len, f2) == len);
            std::fclose(f2);
        }
    } else {
        std::remove(tmp);
    }
    return ok;
}

bool SaveSystem::loadSlot(int slot, SaveSlotData& out) {
    char name[32];
    std::snprintf(name, sizeof(name), "slot%d.sav", slot);
    SaveSlotData tmp{};
    if (!readFile(name, &tmp, sizeof(tmp))) return false;
    if (tmp.magic != 0x56533350 || tmp.version != 2) {
        O3dsLogger::instance().logAssetError("Save::slot_hdr", slot, name);
        return false;
    }
    uint32_t expected = tmp.crc32;
    tmp.crc32 = 0;
    if (calcCrc32(&tmp, sizeof(tmp)) != expected) {
        O3dsLogger::instance().logAssetError("Save::slot_crc", slot, name);
        return false;
    }
    tmp.crc32 = expected;
    out = tmp;
    O3dsLogger::instance().logGameplay(LogGameplayKind::LoadSlot, slot, int32_t(tmp.zoneIdx), int32_t(tmp.used), name);
    return true;
}

bool SaveSystem::saveSlot(int slot, SaveSlotData& data) {
    char name[32];
    std::snprintf(name, sizeof(name), "slot%d.sav", slot);
    data.magic = 0x56533350;
    data.version = 2;
    data.used = 1;
    data.crc32 = 0;
    data.crc32 = calcCrc32(&data, sizeof(data));
    bool ok = writeFile(name, &data, sizeof(data));
    if (ok) {
        O3dsLogger::instance().logGameplay(LogGameplayKind::SaveSlot, slot, int32_t(data.zoneIdx), 1, name);
    } else {
        O3dsLogger::instance().logAssetError("Save::slot_write", slot, name);
    }
    return ok;
}

void SaveSystem::eraseSlot(int slot) {
    SaveSlotData empty{};
    empty.magic = 0x56533350;
    empty.version = 2;
    empty.used = 0;
    empty.crc32 = 0;
    empty.crc32 = calcCrc32(&empty, sizeof(empty));
    char name[32];
    std::snprintf(name, sizeof(name), "slot%d.sav", slot);
    bool ok = writeFile(name, &empty, sizeof(empty));
    O3dsLogger::instance().logGameplay(LogGameplayKind::EraseSlot, slot, ok ? 1 : 0, 0, name);
}

bool SaveSystem::loadSettings(SettingsData& out) {
    SettingsData tmp{};
    if (!readFile("settings.sav", &tmp, sizeof(tmp))) return false;
    if (tmp.magic != 0x54533350 || tmp.version != 2) {
        O3dsLogger::instance().logAssetError("Save::cfg_hdr", int32_t(tmp.version), "settings.sav");
        return false;
    }
    uint32_t expected = tmp.crc32;
    tmp.crc32 = 0;
    if (calcCrc32(&tmp, sizeof(tmp)) != expected) {
        O3dsLogger::instance().logAssetError("Save::cfg_crc", 0, "settings.sav");
        return false;
    }
    tmp.crc32 = expected;
    out = tmp;
    return true;
}

bool SaveSystem::saveSettings(SettingsData& data) {
    data.magic = 0x54533350;
    data.version = 2;
    data.crc32 = 0;
    data.crc32 = calcCrc32(&data, sizeof(data));
    bool ok = writeFile("settings.sav", &data, sizeof(data));
    if (!ok) O3dsLogger::instance().logAssetError("Save::cfg_write", 0, "settings.sav");
    return ok;
}
