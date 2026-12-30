#include "notes.h"
#include "asset_path.h"
#include <cstdio>
#include <cstring>

bool NotesDB::load(const char* assetPath) {
    char fullPath[128];
    AssetPath::resolve(assetPath, fullPath, sizeof(fullPath));
    FILE* f = std::fopen(fullPath, "rb");
    if (!f) return false;
    char magic[4]{};
    uint32_t cnt = 0;
    if (std::fread(magic, 1, 4, f) != 4 || std::memcmp(magic, "P3NT", 4) != 0) {
        std::fclose(f);
        return false;
    }
    if (std::fread(&cnt, 4, 1, f) != 1) {
        std::fclose(f);
        return false;
    }
    notes_.resize(cnt);
    if (cnt > 0 && std::fread(notes_.data(), sizeof(LoreNote), cnt, f) != cnt) {
        notes_.clear();
        std::fclose(f);
        return false;
    }
    std::fclose(f);
    return true;
}
