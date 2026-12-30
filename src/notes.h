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
    const LoreNote& get(int idx) const { return notes_[idx]; }

private:
    std::vector<LoreNote> notes_;
};
