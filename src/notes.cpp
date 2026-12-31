#include "notes.h"
#include "asset_path.h"
#include <cstdio>
#include <cstring>

namespace {
// "[#cf2525](tower)" -> "tower": the bitmap font has no inline colours
void stripColorTags(char* s, size_t cap) {
    s[cap - 1] = '\0';
    char* out = s;
    bool inTag = false;
    for (const char* p = s; *p;) {
        if (p[0] == '[' && p[1] == '#') {
            const char* open = std::strstr(p, "](");
            if (open) {
                p = open + 2;
                inTag = true;
                continue;
            }
        }
        if (inTag && *p == ')') {
            inTag = false;
            ++p;
            continue;
        }
        *out++ = *p++;
    }
    *out = '\0';
}
} // namespace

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
    for (LoreNote& n : notes_) stripColorTags(n.text, sizeof(n.text));
    return true;
}
