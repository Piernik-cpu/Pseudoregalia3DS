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

namespace {
constexpr uint32_t kSlotMagic = 0x56533350;     // "P3SV"
constexpr uint32_t kSettingsMagic = 0x54533350; // "P3ST"
constexpr uint32_t kSaveVersion = 2;

// Both save structs start with magic, version, crc32.
struct SaveFileHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t crc32;
};

constexpr size_t kMaxSaveFile = sizeof(SaveSlotData) > sizeof(SettingsData) ? sizeof(SaveSlotData) : sizeof(SettingsData);

// A 3DSX runs inside the host title's process, so ARCHIVE_SAVEDATA is that title's own save:
// never write to it or format it from there.
bool useSaveArchiveForWrites() { return !envIsHomebrew(); }
} // namespace

bool SaveSystem::isValid(const void* buf, size_t len, uint32_t magic) {
    uint8_t tmp[kMaxSaveFile];
    if (len < sizeof(SaveFileHeader) || len > sizeof(tmp)) return false;
    std::memcpy(tmp, buf, len);
    SaveFileHeader hdr{};
    std::memcpy(&hdr, tmp, sizeof(hdr));
    if (hdr.magic != magic || hdr.version != kSaveVersion) return false;
    uint32_t expected = hdr.crc32;
    hdr.crc32 = 0;
    std::memcpy(tmp, &hdr, sizeof(hdr));
    return calcCrc32(tmp, len) == expected;
}

SaveReadStatus SaveSystem::readSdmcFile(const char* path, void* buf, size_t len, uint32_t magic) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return SaveReadStatus::Missing;
    bool ok = (std::fread(buf, 1, len, f) == len);
    std::fclose(f);
    return (ok && isValid(buf, len, magic)) ? SaveReadStatus::Ok : SaveReadStatus::Corrupt;
}

// writeFile() removes the old file before renaming the .tmp over it, so a power cut in between
// leaves the only good copy in the .tmp. Restore it unless the real file is still valid.
void SaveSystem::recoverTmp(const char* name, size_t len, uint32_t magic) {
    char tmp[112], path[96];
    std::snprintf(path, sizeof(path), "sdmc:/3ds/Pseudoregalia3DS/%s", name);
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    uint8_t buf[kMaxSaveFile];
    if (readSdmcFile(tmp, buf, len, magic) == SaveReadStatus::Ok &&
        readSdmcFile(path, buf, len, magic) != SaveReadStatus::Ok) {
        std::remove(path);
        if (std::rename(tmp, path) != 0) {
            O3dsLogger::instance().logAssetError("Save::tmp_recover", 0, name);
        }
        return; // keep the .tmp if the rename failed
    }
    std::remove(tmp);
}

void SaveSystem::init() {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/Pseudoregalia3DS", 0777);
    recoverTmp("settings.sav", sizeof(SettingsData), kSettingsMagic);
    for (int i = 0; i < kNumSlots; ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "slot%d.sav", i);
        recoverTmp(name, sizeof(SaveSlotData), kSlotMagic);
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

SaveReadStatus SaveSystem::readArchiveFile(const char* name, void* buf, size_t len, uint32_t magic) {
    FS_Archive archive = 0;
    if (!openOrFormatSaveArchive(archive, false)) return SaveReadStatus::Missing;
    SaveReadStatus st = SaveReadStatus::Missing;
    Handle fh = 0;
    char apath[64];
    std::snprintf(apath, sizeof(apath), "/%s", name);
    if (R_SUCCEEDED(FSUSER_OpenFile(&fh, archive, fsMakePath(PATH_ASCII, apath), FS_OPEN_READ, 0))) {
        u32 readBytes = 0;
        Result rc = FSFILE_Read(fh, &readBytes, 0, buf, (u32)len);
        FSFILE_Close(fh);
        st = (R_SUCCEEDED(rc) && readBytes == len && isValid(buf, len, magic)) ? SaveReadStatus::Ok
                                                                               : SaveReadStatus::Corrupt;
    }
    FSUSER_CloseArchive(archive);
    return st;
}

// CIA: SaveData archive first, then SDMC. 3DSX: SDMC first, then the archive (read-only, for saves
// written there by older versions). A damaged copy only counts if the other place has no valid one.
SaveReadStatus SaveSystem::readFile(const char* name, void* buf, size_t len, uint32_t magic) {
    char path[96];
    std::snprintf(path, sizeof(path), "sdmc:/3ds/Pseudoregalia3DS/%s", name);
    SaveReadStatus result = SaveReadStatus::Missing;
    for (int pass = 0; pass < 2; ++pass) {
        bool archivePass = (pass == 0) == useSaveArchiveForWrites();
        SaveReadStatus st = archivePass ? readArchiveFile(name, buf, len, magic)
                                        : readSdmcFile(path, buf, len, magic);
        if (st == SaveReadStatus::Ok) return st;
        if (st == SaveReadStatus::Corrupt) {
            O3dsLogger::instance().logAssetError("Save::corrupt", archivePass ? 1 : 2, name);
            result = st;
        }
    }
    return result;
}

static bool writeArchiveFile(const char* name, const void* buf, size_t len) {
    FS_Archive archive = 0;
    if (!openOrFormatSaveArchive(archive, true)) return false;
    bool ok = false;
    Handle fh = 0;
    char apath[64];
    std::snprintf(apath, sizeof(apath), "/%s", name);
    if (R_SUCCEEDED(FSUSER_OpenFile(&fh, archive, fsMakePath(PATH_ASCII, apath), FS_OPEN_WRITE | FS_OPEN_CREATE, 0))) {
        u32 written = 0;
        Result rc = FSFILE_Write(fh, &written, 0, buf, (u32)len, FS_WRITE_FLUSH);
        FSFILE_Close(fh);
        // Uncommitted data is rolled back, so commit only a complete write
        ok = R_SUCCEEDED(rc) && written == len &&
             R_SUCCEEDED(FSUSER_ControlArchive(archive, ARCHIVE_ACTION_COMMIT_SAVE_DATA, nullptr, 0, nullptr, 0));
    }
    FSUSER_CloseArchive(archive);
    return ok;
}

static void deleteArchiveFile(const char* name) {
    FS_Archive archive = 0;
    if (!openOrFormatSaveArchive(archive, false)) return;
    char apath[64];
    std::snprintf(apath, sizeof(apath), "/%s", name);
    if (R_SUCCEEDED(FSUSER_DeleteFile(archive, fsMakePath(PATH_ASCII, apath)))) {
        FSUSER_ControlArchive(archive, ARCHIVE_ACTION_COMMIT_SAVE_DATA, nullptr, 0, nullptr, 0);
    }
    FSUSER_CloseArchive(archive);
}

static bool writeWholeFile(const char* path, const void* buf, size_t len) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    bool ok = (std::fwrite(buf, 1, len, f) == len);
    return (std::fclose(f) == 0) && ok; // buffered data is written by fclose
}

bool SaveSystem::writeFile(const char* name, const void* buf, size_t len, uint32_t magic) {
    if (useSaveArchiveForWrites() && writeArchiveFile(name, buf, len)) return true;

    char tmp[112], path[96];
    std::snprintf(path, sizeof(path), "sdmc:/3ds/Pseudoregalia3DS/%s", name);
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (!writeWholeFile(tmp, buf, len)) {
        std::remove(tmp);
        return false;
    }
    // On 3DS SDMC, rename() fails if destination already exists; remove destination first
    std::remove(path);
    if (std::rename(tmp, path) != 0) {
        if (!writeWholeFile(path, buf, len)) return false; // the .tmp stays for recoverTmp()
        std::remove(tmp);
    }

    if (useSaveArchiveForWrites()) {
        // readFile() prefers the archive: an older copy left there would hide this save
        uint8_t old[kMaxSaveFile];
        if (readArchiveFile(name, old, len, magic) != SaveReadStatus::Missing) {
            deleteArchiveFile(name);
            if (readArchiveFile(name, old, len, magic) == SaveReadStatus::Ok) return false;
        }
    }
    return true;
}

bool SaveSystem::loadSlot(int slot, SaveSlotData& out, SaveReadStatus* status) {
    char name[32];
    std::snprintf(name, sizeof(name), "slot%d.sav", slot);
    SaveSlotData tmp{};
    SaveReadStatus st = readFile(name, &tmp, sizeof(tmp), kSlotMagic);
    if (status) *status = st;
    if (st != SaveReadStatus::Ok) return false;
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
    bool ok = writeFile(name, &data, sizeof(data), kSlotMagic);
    if (ok) {
        O3dsLogger::instance().logGameplay(LogGameplayKind::SaveSlot, slot, int32_t(data.zoneIdx), 1, name);
    } else {
        O3dsLogger::instance().logAssetError("Save::slot_write", slot, name);
    }
    return ok;
}

bool SaveSystem::eraseSlot(int slot) {
    SaveSlotData empty{};
    empty.magic = 0x56533350;
    empty.version = 2;
    empty.used = 0;
    empty.crc32 = 0;
    empty.crc32 = calcCrc32(&empty, sizeof(empty));
    char name[32];
    std::snprintf(name, sizeof(name), "slot%d.sav", slot);
    bool ok = writeFile(name, &empty, sizeof(empty), kSlotMagic);
    O3dsLogger::instance().logGameplay(LogGameplayKind::EraseSlot, slot, ok ? 1 : 0, 0, name);
    return ok;
}

bool SaveSystem::loadSettings(SettingsData& out) {
    SettingsData tmp{};
    if (readFile("settings.sav", &tmp, sizeof(tmp), kSettingsMagic) != SaveReadStatus::Ok) return false;
    out = tmp;
    return true;
}

bool SaveSystem::saveSettings(SettingsData& data) {
    data.magic = 0x54533350;
    data.version = 2;
    data.crc32 = 0;
    data.crc32 = calcCrc32(&data, sizeof(data));
    bool ok = writeFile("settings.sav", &data, sizeof(data), kSettingsMagic);
    if (!ok) O3dsLogger::instance().logAssetError("Save::cfg_write", 0, "settings.sav");
    return ok;
}
