#pragma once
#include <3ds.h>
#include <cstddef>
#include <cstdint>

enum class AssetStatus : uint8_t {
    Ok = 0,
    MissingDir,
    MissingManifest,
    VersionMismatch,
    IncompletePack,
};

struct __attribute__((packed)) P3AMHeader {
    char magic[4];            // "P3AM"
    uint32_t formatVersion;   // 1
    uint32_t assetCount;
    uint32_t flags;           // 0
    uint64_t totalBytes;
    char appVer[16];          // null-terminated version string
    uint32_t crc32;           // IEEE CRC32 over entire file with crc32 field zeroed
};
static_assert(sizeof(P3AMHeader) == 44, "P3AMHeader must be 44 bytes");

struct __attribute__((packed)) P3AMEntry {
    char relPath[64];         // null-terminated POSIX relative path
    uint32_t fileSize;
    uint32_t fileCrc32;
};
static_assert(sizeof(P3AMEntry) == 72, "P3AMEntry must be 72 bytes");

class AssetPath {
public:
    static constexpr const char* kAssetPackVersion = "0.1.0-alpha.2";
    // Same file format, still playable, but built before the white surface fixes
    static constexpr const char* kOlderPackVersion = "0.1.0-alpha.1";
    static constexpr const char* kSdmcAssetsDir    = "sdmc:/3ds/Pseudoregalia3DS/assets";
    static constexpr const char* kSdmcAssetsRoot   = "sdmc:/3ds/Pseudoregalia3DS/assets/";
    static constexpr const char* kDspFirmPath      = "sdmc:/3ds/dspfirm.cdc";

    static void init(Result romfsRc);
    static const char* resolve(const char* relPath, char* outBuf, size_t outCap);

    static const char* root();
    static AssetStatus status();
    static const char* statusName();
    static const char* manifestVersion();
    static const char* expectedVersion();
    static const char* missingFile();
    static const char* manifestDetail();
    static bool hasDspFirm();
    static bool isUsingRomfsFallback();
    static bool isOlderPack();
    static uint32_t manifestAssetCount();
};
