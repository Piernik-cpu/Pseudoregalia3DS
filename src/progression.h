#pragma once
#include <cstdint>

namespace Ability {
enum Bits : uint32_t {
    DreamBreaker   = 1u << 0,
    SunGreaves     = 1u << 1,
    Slide          = 1u << 2,
    Sunsetter      = 1u << 3,
    ClingGem       = 1u << 4,
    AscendantLight = 1u << 5,
    SoulCutter     = 1u << 6,
    Indignation    = 1u << 7,
    SolarWind      = 1u << 8,
    Strikebreak    = 1u << 9,
    Memento        = 1u << 10,
    HeliacalPower  = 1u << 11,
    AerialFinesse  = 1u << 12,
    Pilgrimage     = 1u << 13,
    GoodGraces     = 1u << 14,
    ClearMind      = 1u << 15,
    Empathy        = 1u << 16,
    MartialProwess = 1u << 17,

    AllCoreSandbox = DreamBreaker | SunGreaves | Slide | Sunsetter | ClingGem |
                     AscendantLight | SoulCutter | Indignation | SolarWind |
                     Strikebreak | Memento | HeliacalPower | AerialFinesse |
                     Pilgrimage | GoodGraces | ClearMind | Empathy | MartialProwess,
};
} // namespace Ability

struct GameProgression {
    // Authentic New Game default: 0 abilities, 4 full hearts = 8 half-hearts, Basic Vest unlocked
    uint32_t abilities = 0;
    int health = 8;
    int maxHealth = 8;
    int healthPieces = 0;
    float power = 20.0f;
    float maxPower = 30.0f;
    int smallKeys = 0;
    bool majorKeys[5]{};
    uint8_t clearMindCount = 0;
    uint8_t goodGracesCount = 0;
    uint8_t empathyCount = 0;
    uint8_t pantsToggle = 0;
    uint16_t unlockedOutfitsMask = 1; // bit 0 = Basic Vest
    uint64_t visitedRooms[9]{};
    uint32_t collectedNotesMask[4]{};

    bool has(uint32_t bit) const { return (abilities & bit) != 0; }
    int maxAirKicks() const { return has(Ability::SunGreaves) ? (has(Ability::HeliacalPower) ? 4 : 3) : 0; }
    int majorKeyCount() const {
        int c = 0;
        for (int i = 0; i < 5; ++i) if (majorKeys[i]) ++c;
        return c;
    }
    bool hasOutfit(int idx) const {
        if (idx < 0 || idx >= 12) return false;
        return (unlockedOutfitsMask & (1u << idx)) != 0;
    }
    void unlockOutfit(int idx) {
        if (idx >= 0 && idx < 12) unlockedOutfitsMask |= (uint16_t)(1u << idx);
    }
    bool hasNote(int idx) const {
        if (idx < 0 || idx >= 128) return false;
        return (collectedNotesMask[idx >> 5] & (1u << (idx & 31))) != 0;
    }
    void collectNote(int idx) {
        if (idx >= 0 && idx < 128) collectedNotesMask[idx >> 5] |= (1u << (idx & 31));
    }
    void grantUpgradeById(int id) {
        switch (id) {
            case 0:  abilities |= Ability::DreamBreaker; break;
            case 1:  abilities |= Ability::SunGreaves; unlockOutfit(1); break;
            case 2:  abilities |= Ability::Slide; break;
            case 3:  abilities |= Ability::Sunsetter; break;
            case 4:  abilities |= Ability::ClingGem; unlockOutfit(2); break;
            case 5:  abilities |= Ability::AscendantLight; break;
            case 6:  abilities |= Ability::SoulCutter; break;
            case 8:  abilities |= Ability::Indignation; break;
            case 9:  abilities |= Ability::SolarWind; break;
            case 11: abilities |= Ability::Strikebreak; break;
            case 12: abilities |= Ability::Memento; break;
            case 20: abilities |= Ability::HeliacalPower; break;
            case 21: abilities |= Ability::MartialProwess; break;
            case 22:
                abilities |= Ability::ClearMind;
                if (clearMindCount < 3) ++clearMindCount;
                maxPower = 30.0f + (clearMindCount >= 3 ? 20.0f : clearMindCount * 5.0f);
                power = maxPower;
                break;
            case 23:
                abilities |= Ability::Empathy;
                if (empathyCount < 2) ++empathyCount;
                break;
            case 24:
                abilities |= Ability::GoodGraces;
                if (goodGracesCount < 2) ++goodGracesCount;
                break;
            case 25: abilities |= Ability::AerialFinesse; break;
            case 26: abilities |= Ability::Pilgrimage; break;
            case 30: unlockOutfit(6); break;  // Professional
            case 31: unlockOutfit(7); break;  // Guardian
            case 32: unlockOutfit(10); break; // Soldier
            case 33: unlockOutfit(11); break; // Bleeding Heart
            case 34: unlockOutfit(3); break;  // XIX
            case 35: unlockOutfit(9); break;  // Sol Sister
            case 36: unlockOutfit(5); break;  // Classy
            case 37: unlockOutfit(8); break;  // Sleepytime
            default: break;
        }
    }
};
