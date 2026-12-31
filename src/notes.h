#pragma once
#include <cstdint>
#include <vector>

struct LoreNote {
    char id[24];
    char prompt[16];
    char text[220];
};

class NotesDB {
public:
    bool load(const char* romfsPath);
    int count() const { return (int)notes_.size(); }
    // The table has 78 rows, but only these (examine points in the zones) can be read in the game
    static bool isPlaced(int idx) {
        return idx == 0 || idx == 3 || (idx >= 5 && idx <= 22) || idx == 77;
    }
    int placedCount() const {
        int c = 0;
        for (int i = 0; i < count(); ++i) if (isPlaced(i)) ++c;
        return c;
    }
    const LoreNote& get(int idx) const { return notes_[idx]; }

private:
    std::vector<LoreNote> notes_;
};
