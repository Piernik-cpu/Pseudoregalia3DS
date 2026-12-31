#include "asset_path.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace {

uint32_t calcCrc32(const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
        }
    }
    return ~crc;
}

constexpr const char* kSentinels[] = {
    "zones/ZONE_Dungeon.p3z",
    "zones/Zone_PrincessChambers.p3z",
    "tex/tex_manifest.bin",
    "ui/ui_atlas.t3x",
    "ui/ui_atlas.bin",
    "ui/font_display.t3x",
    "ui/font_body.t3x",
    "skel/outfit_0.p3sk",
    "anim/sybil_idle.p3an",
    "props/sky_sphere.p3sm",
    "maps/ZONE_Dungeon_full.t3x",
    "audio/bgm_title.p3adpcm",
    "data/notes.bin",
    "data/dialogues.bin",
};

constexpr size_t kMaxManifestBytes = 512u * 1024u;

AssetStatus sStatus = AssetStatus::MissingDir;
const char* sRoot = AssetPath::kSdmcAssetsRoot;
char sFoundVer[24]{};
char sMissingFile[72]{};
char sManifestDetail[80]{};
bool sHasDspFirm = false;
bool sUsingRomfsFallback = false;
uint32_t sAssetCount = 0;

void copyStr(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    std::snprintf(dst, cap, "%s", src);
}

bool findManifestEntrySize(const uint8_t* buf, uint32_t count, const char* rel, uint32_t& outSize) {
    const uint8_t* entriesBase = buf + sizeof(P3AMHeader);
    for (uint32_t i = 0; i < count; ++i) {
        const P3AMEntry* ent = reinterpret_cast<const P3AMEntry*>(entriesBase + size_t(i) * sizeof(P3AMEntry));
        char pathTmp[65]{};
        std::memcpy(pathTmp, ent->relPath, 64);
        pathTmp[64] = '\0';
        if (std::strcmp(pathTmp, rel) == 0) {
            outSize = ent->fileSize;
            return true;
        }
    }
    return false;
}

} // namespace

void AssetPath::init(Result romfsRc) {
    struct stat st{};
    sHasDspFirm = (stat(kDspFirmPath, &st) == 0 && st.st_size > 0);

    sStatus = AssetStatus::MissingDir;
    sRoot = kSdmcAssetsRoot;
    sFoundVer[0] = '\0';
    sMissingFile[0] = '\0';
    sManifestDetail[0] = '\0';
    sUsingRomfsFallback = false;
    sAssetCount = 0;

    // Priority 1: External SDMC asset pack
    if (stat(kSdmcAssetsDir, &st) == 0 && S_ISDIR(st.st_mode)) {
        char mpath[128];
        std::snprintf(mpath, sizeof(mpath), "%s/manifest.bin", kSdmcAssetsDir);
        FILE* f = std::fopen(mpath, "rb");
        if (!f) {
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "manifest.bin not found");
            return;
        }

        std::fseek(f, 0, SEEK_END);
        long msz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (msz < (long)sizeof(P3AMHeader) || msz > (long)kMaxManifestBytes) {
            std::fclose(f);
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "manifest.bin invalid size");
            return;
        }

        uint8_t* buf = static_cast<uint8_t*>(std::malloc((size_t)msz));
        if (!buf) {
            std::fclose(f);
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "Out of memory reading manifest.bin");
            return;
        }

        size_t got = std::fread(buf, 1, (size_t)msz, f);
        std::fclose(f);
        if (got != (size_t)msz) {
            std::free(buf);
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "manifest.bin read error");
            return;
        }

        P3AMHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (std::memcmp(hdr.magic, "P3AM", 4) != 0) {
            std::free(buf);
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "manifest.bin bad magic");
            return;
        }
        if (hdr.formatVersion != 1) {
            std::free(buf);
            sStatus = AssetStatus::MissingManifest;
            std::snprintf(sManifestDetail, sizeof(sManifestDetail),
                          "manifest.bin format v%lu unsupported", (unsigned long)hdr.formatVersion);
            return;
        }
        size_t expectedSize = sizeof(P3AMHeader) + size_t(hdr.assetCount) * sizeof(P3AMEntry);
        if ((size_t)msz != expectedSize) {
            std::free(buf);
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "manifest.bin table size mismatch");
            return;
        }

        uint32_t storedCrc = hdr.crc32;
        std::memset(buf + offsetof(P3AMHeader, crc32), 0, sizeof(uint32_t));
        uint32_t calcCrc = calcCrc32(buf, (size_t)msz);
        if (calcCrc != storedCrc) {
            std::free(buf);
            sStatus = AssetStatus::MissingManifest;
            copyStr(sManifestDetail, sizeof(sManifestDetail), "manifest.bin corrupt / CRC mismatch");
            return;
        }

        char verTmp[17]{};
        std::memcpy(verTmp, hdr.appVer, 16);
        verTmp[16] = '\0';
        copyStr(sFoundVer, sizeof(sFoundVer), verTmp);
        sAssetCount = hdr.assetCount;

        if (std::strcmp(sFoundVer, kAssetPackVersion) != 0 && std::strcmp(sFoundVer, kOlderPackVersion) != 0) {
            std::free(buf);
            sStatus = AssetStatus::VersionMismatch;
            std::snprintf(sManifestDetail, sizeof(sManifestDetail),
                          "Found %s, need %s", sFoundVer[0] ? sFoundVer : "?", kAssetPackVersion);
            return;
        }

        for (size_t i = 0; i < sizeof(kSentinels) / sizeof(kSentinels[0]); ++i) {
            char spath[128];
            std::snprintf(spath, sizeof(spath), "%s%s", kSdmcAssetsRoot, kSentinels[i]);
            struct stat sst{};
            if (stat(spath, &sst) != 0 || sst.st_size <= 0) {
                std::free(buf);
                sStatus = AssetStatus::IncompletePack;
                copyStr(sMissingFile, sizeof(sMissingFile), kSentinels[i]);
                std::snprintf(sManifestDetail, sizeof(sManifestDetail), "Missing: %s", kSentinels[i]);
                return;
            }
            uint32_t expectedFileSz = 0;
            if (findManifestEntrySize(buf, hdr.assetCount, kSentinels[i], expectedFileSz) &&
                uint32_t(sst.st_size) != expectedFileSz) {
                std::free(buf);
                sStatus = AssetStatus::IncompletePack;
                copyStr(sMissingFile, sizeof(sMissingFile), kSentinels[i]);
                std::snprintf(sManifestDetail, sizeof(sManifestDetail), "Size mismatch: %s", kSentinels[i]);
                return;
            }
        }

        std::free(buf);
        sStatus = AssetStatus::Ok;
        sRoot = kSdmcAssetsRoot;
        sUsingRomfsFallback = false;
        copyStr(sManifestDetail, sizeof(sManifestDetail), "Verified");
        return;
    }

    // Priority 2: Optional embedded developer RomFS fallback
    if (R_SUCCEEDED(romfsRc)) {
        struct stat st1{}, st2{};
        if (stat("romfs:/data/notes.bin", &st1) == 0 && st1.st_size > 0 &&
            stat("romfs:/zones/ZONE_Dungeon.p3z", &st2) == 0 && st2.st_size > 0) {
            sStatus = AssetStatus::Ok;
            sRoot = "romfs:/";
            sUsingRomfsFallback = true;
            copyStr(sFoundVer, sizeof(sFoundVer), "embedded");
            copyStr(sManifestDetail, sizeof(sManifestDetail), "Embedded dev RomFS");
            return;
        }
    }

    sStatus = AssetStatus::MissingDir;
    copyStr(sManifestDetail, sizeof(sManifestDetail), "assets/ folder not found");
}

const char* AssetPath::resolve(const char* relPath, char* outBuf, size_t outCap) {
    if (!outBuf || outCap == 0) return "";
    if (!relPath || relPath[0] == '\0') {
        outBuf[0] = '\0';
        return outBuf;
    }
    if (std::strstr(relPath, ":/") != nullptr) {
        std::snprintf(outBuf, outCap, "%s", relPath);
        return outBuf;
    }
    while (*relPath == '/') ++relPath;
    std::snprintf(outBuf, outCap, "%s%s", sRoot, relPath);
    return outBuf;
}

const char* AssetPath::root() { return sRoot; }
AssetStatus AssetPath::status() { return sStatus; }

const char* AssetPath::statusName() {
    switch (sStatus) {
        case AssetStatus::Ok:              return "OK";
        case AssetStatus::MissingDir:      return "MISSING_DIR";
        case AssetStatus::MissingManifest: return "MISSING_MANIFEST";
        case AssetStatus::VersionMismatch: return "VERSION_MISMATCH";
        case AssetStatus::IncompletePack:  return "INCOMPLETE_PACK";
        default:                           return "UNKNOWN";
    }
}

const char* AssetPath::manifestVersion() { return sFoundVer; }
const char* AssetPath::expectedVersion() { return kAssetPackVersion; }
const char* AssetPath::missingFile() { return sMissingFile; }
const char* AssetPath::manifestDetail() { return sManifestDetail; }
bool AssetPath::hasDspFirm() { return sHasDspFirm; }
bool AssetPath::isOlderPack() { return sStatus == AssetStatus::Ok && std::strcmp(sFoundVer, kOlderPackVersion) == 0; }
bool AssetPath::isUsingRomfsFallback() { return sUsingRomfsFallback; }
uint32_t AssetPath::manifestAssetCount() { return sAssetCount; }
