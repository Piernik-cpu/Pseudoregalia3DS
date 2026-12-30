#pragma once
#include "progression.h"
#include "actors.h"
#include <cstdint>

struct SaveSlotData {
    uint32_t magic = 0x56533350; // "P3SV"
    uint32_t version = 2;
    uint32_t crc32 = 0;
    uint8_t used = 0;
    uint8_t zoneIdx = 0;
    uint8_t activeOutfit = 0; // Basic Vest
    uint8_t bossKeeperDefeated = 0;
    uint8_t bossPrincessDefeated = 0;
    uint8_t pad0[3]{};
    float respawnPos[3]{};
    float respawnYaw = 0.0f;
    float playTimeSec = 0.0f;
    GameProgression prog{};
    WorldFlags flags{};
};

struct SettingsData {
    uint32_t magic = 0x54533350; // "P3ST"
    uint32_t version = 2;
    uint32_t crc32 = 0;
    float depthScale = 1.0f;
    float bgmVol = 0.55f;
    float sfxVol = 0.80f;
    float camSensitivity = 1.0f;
    bool invertY = false;
    bool textureFilterCrisp = true; // GPU_NEAREST retro N64/PS1 crisp default
    bool retroAnimFps = false;
    bool mapRevealAssist = false;
    bool sandboxAll = false;
    uint8_t controlPreset = 0; // 0=Standard (B Jump/Y Atk), 1=Swap B/Y, 2=Shoulder Slide/Swap R
};

class SaveSystem {
public:
    static constexpr int kNumSlots = 3;

    void init();
    bool loadSlot(int slot, SaveSlotData& out);
    bool saveSlot(int slot, SaveSlotData& data);
    void eraseSlot(int slot);

    bool loadSettings(SettingsData& out);
    bool saveSettings(SettingsData& data);

private:
    static uint32_t calcCrc32(const void* data, size_t len);
    bool readFile(const char* name, void* buf, size_t len);
    bool writeFile(const char* name, const void* buf, size_t len);
};
