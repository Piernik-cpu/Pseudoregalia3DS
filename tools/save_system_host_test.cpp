// Host test for src/save_system.cpp against a simulated SaveData archive. Built and run by
// tools/test_o3ds_ctl_unit.py, which supplies the stub 3ds.h / actors.h / o3ds_logger.h.
#include "save_system.h"
#include <3ds.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static const std::string kDir = "sdmc:/3ds/Pseudoregalia3DS/";

static void put(const std::string& name, const void* d, size_t n) {
    FILE* f = std::fopen((kDir + name).c_str(), "wb");
    CHECK(f && std::fwrite(d, 1, n, f) == n);
    std::fclose(f);
}
static bool exists(const std::string& name) {
    FILE* f = std::fopen((kDir + name).c_str(), "rb");
    if (f) std::fclose(f);
    return f != nullptr;
}
static void reset(bool homebrew) {
    gArc = FakeArchive{};
    gHomebrew = homebrew;
    for (int i = 0; i < 3; ++i) {
        std::string n = kDir + "slot" + std::to_string(i) + ".sav";
        std::remove(n.c_str());
        std::remove((n + ".tmp").c_str());
    }
}
static SaveSlotData slotWith(float t) { SaveSlotData d{}; d.playTimeSec = t; return d; }

int main() {
    static_assert(sizeof(SaveSlotData) == 328, "save layout changed");
    SaveSystem s;
    s.init();
    SaveSlotData in{}, out{};
    SaveReadStatus st;

    // Missing slot, normal save/load, erase
    reset(false);
    CHECK(!s.loadSlot(2, out, &st) && st == SaveReadStatus::Missing);
    in = slotWith(10); CHECK(s.saveSlot(2, in));
    CHECK(s.loadSlot(2, out, &st) && out.playTimeSec == 10 && out.used == 1);
    CHECK(!exists("slot2.sav"));
    CHECK(s.eraseSlot(2) && s.loadSlot(2, out, &st) && out.used == 0);

    // Damaged (bit flip, truncated) is reported as Corrupt, not as an empty slot
    in = slotWith(11); CHECK(s.saveSlot(2, in));
    gArc.committed["/slot2.sav"][100] ^= 1;
    CHECK(!s.loadSlot(2, out, &st) && st == SaveReadStatus::Corrupt);
    in = slotWith(11); CHECK(s.saveSlot(2, in));
    gArc.committed["/slot2.sav"].resize(50);
    CHECK(!s.loadSlot(2, out, &st) && st == SaveReadStatus::Corrupt);
    CHECK(s.eraseSlot(2) && s.loadSlot(2, out, &st) && out.used == 0);

    // Commit failure: falls back to SDMC, and the older archive copy must not hide the new save
    in = slotWith(20); CHECK(s.saveSlot(2, in));
    gArc.failWrites = true;
    in = slotWith(21); CHECK(s.saveSlot(2, in));
    CHECK(s.loadSlot(2, out, &st) && out.playTimeSec == 21);

    // Same, but the older copy cannot be removed: the save must be reported as failed
    reset(false);
    in = slotWith(30); CHECK(s.saveSlot(2, in));
    gArc.failCommits = true;
    in = slotWith(31); CHECK(!s.saveSlot(2, in));

    // Orphan .tmp recovery
    reset(true);
    in = slotWith(40); CHECK(s.saveSlot(2, in));
    put("slot2.sav.tmp", &in, sizeof(in));
    std::remove((kDir + "slot2.sav").c_str());
    s.init();
    CHECK(s.loadSlot(2, out, &st) && out.playTimeSec == 40 && !exists("slot2.sav.tmp"));
    // damaged real file + valid .tmp
    put("slot2.sav.tmp", &in, sizeof(in));
    put("slot2.sav", "x", 1);
    s.init();
    CHECK(s.loadSlot(2, out, &st) && out.playTimeSec == 40);
    // valid real file + truncated .tmp
    put("slot2.sav.tmp", &in, 20);
    s.init();
    CHECK(s.loadSlot(2, out, &st) && out.playTimeSec == 40 && !exists("slot2.sav.tmp"));
    // only a truncated .tmp
    std::remove((kDir + "slot2.sav").c_str());
    put("slot2.sav.tmp", &in, 20);
    s.init();
    CHECK(!s.loadSlot(2, out, &st) && st == SaveReadStatus::Missing && !exists("slot2.sav.tmp"));

    // 3DSX: the host title's archive is never written or formatted; an older save there stays readable
    reset(true);
    in = slotWith(50); CHECK(s.saveSlot(2, in));
    CHECK(gArc.writes == 0 && gArc.formats == 0 && exists("slot2.sav"));
    in = slotWith(51); in.used = 1; // build a valid image through SDMC, then move it to the archive
    CHECK(s.saveSlot(2, in));
    std::string img((const char*)&in, sizeof(in));
    std::remove((kDir + "slot2.sav").c_str());
    gArc.committed["/slot2.sav"] = img;
    CHECK(s.loadSlot(2, out, &st) && out.playTimeSec == 51);
    CHECK(gArc.writes == 0);

    std::puts("save_system host test OK");
    return 0;
}
