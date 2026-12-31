# Debug and code audit report

Audited commit: `0610f79` (v0.1.0-alpha.1). All `file:line` references are to that commit. The fixes are in the commit that adds this report.

"Azahar" means the Old 3DS profile of the emulator, run with a separate copy of its data. Game scenarios used save Slot 2; only the repository's own Azahar suite uses Slot 0, inside that copy.

## 1. Summary

**The fixed CIA works on a real Old 3DS.** Everything tested there and in Azahar passes. Items not covered are in section 5.

- The audit confirmed 2 critical and 6 high bugs (save loss, wrong respawn, lost button presses, running on invalid data, assets leaking into a clean build, 3DSX saves). All are fixed.
- No save layout, asset format, Title ID, movement constant, memory budget or test threshold was changed.
- The user also confirmed by hand on the console: a CIA save after a restart, saving from the 3DSX under the Homebrew Launcher (B5), HOME and sleep, and quitting while a zone loads (B9).
- After the first audit pass, the user approved further changes: lore notes (N5), a debug menu for Sandbox and warp (N3, B10), and medal-based trial rewards (N4). See section 3.

## 2. Findings

Evidence: **R** = reproduced on the original build, **H** = host test, **C** = code reading only.

| ID | Severity | Where | Trigger | Player impact | Verdict | Status | Evidence |
|---|---|---|---|---|---|---|---|
| A1 | Critical | `actors.cpp:331`, `zone_manager.cpp:147` | Rest in zone A, rest in zone B, die | Zone A loads at zone B's coordinates, also after a restart | Confirmed | Fixed | R |
| A2 | Critical | `actors.cpp:192` | Beat Strong Eyes, then die, leave or quit before taking the key | The key is lost forever. The game has 7 small keys for 7 doors without it, so progress is not blocked | Confirmed | Fixed | R |
| A3 | High | `zone_manager.cpp:70-73`, `zone.cpp:18`, all `doZoneTransition()` callers | Missing or truncated zone file | Play continues on invalid data; the world vanishes and the player falls | Confirmed | Fixed | R |
| A4 | High | `main.cpp:600`, `save_system.cpp:96` | Any failed save | "Game Saved!" or "Rested & Saved" although nothing was stored | Confirmed | Fixed | R, H |
| A5 | High | `menus.cpp:171` | Damaged save file | Shown as "New Game"; the next save overwrites it | Confirmed | Fixed | R |
| A6 | Medium | `save_system.cpp:24-28, 113-122` | Power loss between delete and rename | The only good copy is deleted at the next boot | Confirmed | Fixed | R, H |
| A7 | High | `main.cpp:1275` | Press on a frame that runs no simulation tick | 25 of 1968 presses lost (1.27%); 1.17% of frames had no tick | Confirmed | Fixed | R |
| A8 | Medium | `player.cpp:23, 296` | Teleport, respawn or zone change during a mantle | Player is dragged toward the old ledge, 43–109 m off target | Confirmed | Fixed | R |
| B1 | High | `Makefile:130, 133` | `make cia EMBED_ROMFS=1`, then `make cia` | The asset-filled CIA can stay in `dist/` as the "clean" one | Confirmed | Fixed | R (make dry run) |
| B2 | Medium | `tex_cache.cpp:235-251` | Missing texture | Retried on every draw: 13 fps and 669 log lines in 10 s | Confirmed | Fixed | R |
| B3 | Medium | `main.cpp:150` | Outfit change | Buffers freed while the GPU may still read them; `C3D_FrameSync()` waits only for vblank | Confirmed | Fixed | C, plus library disassembly |
| B4 | Low | `skel.cpp:14, 55` | Damaged mesh or animation file | Half-loaded mesh is treated as usable; a huge count aborts the game | Confirmed | Fixed | C |
| B5 | High (3DSX) | `save_system.cpp:32-56, 88` | Saving from the 3DSX | May write to, or format, the save archive of the title hosting the Homebrew Launcher | Confirmed in code; effect not observed | Fixed | C, H |
| B6 | – | `save_system.cpp:47` | Save archive format size | Unclear whether `0x1000` is a block size or a count | **Unproven** | Unchanged | C |
| B7 | – | `actors.cpp:130, 367` | Reload a zone after using a lever | Levers are not saved; no trap or blocked path was found | **Unproven** | Unchanged | C |
| B8 | Medium | `main.cpp:606-608` | Jump, then save from the pause menu | The mid-air position is stored, possibly over a pit | Confirmed | Fixed | R |
| B9 | High | `o3ds_logger.cpp:798-799` | SD write stalls for over 2 s on exit | The thread is freed even if the join timed out. A tester on New 3DS got a crash screen this way | Confirmed | Fixed, see section 6 | R |
| B10 | Low | `main.cpp:1250-1257` | L+R+D-Pad in Diagnostics | Any player can warp between zones | Confirmed | Fixed: moved to the Debug Menu | R |
| N1 | Medium | `main.cpp:1340` | Return to the Strong Eyes arena after winning | The arena walls lock again and nothing opens them | Confirmed | Fixed | R |
| N2 | Medium | `main.cpp:917` | Title → Options → move down → B | The title has no selection and A quits the app | Confirmed | Fixed | R |
| N3 | Medium | `menus.cpp:357` | Press X in Options | Sandbox permanently overwrites abilities and outfits in a real save, without a warning | Confirmed | Fixed: Debug Menu with a warning | R |
| N4 | Low | `actors.cpp:550-575` | Finish a time trial slower than bronze | The outfit is given anyway. The original gives it only with a medal | Confirmed in the original blueprint | Fixed | R |
| N5 | Medium | `actors.cpp:431, 508` | Read any lore text | The readable texts were treated as plain dialogue and never recorded, so the counter stayed at 0/78 | Confirmed | Fixed in the game; no asset rebuild needed | R |
| N7 | Low | `menus.cpp` (popup) | Read a longer dialogue | 7 of 38 texts lost their last lines | Confirmed by measuring with the game font | Fixed | R |
| N6 | Low | `o3ds_remote.cpp:630` | Very long status reply (remote testing only) | Could send bytes past the buffer | Confirmed in code | Fixed | C |

### B10: remote server

- The TCP server starts only with the `enable_remote_test` marker, or in an emulator with `enable_emu_log`.
- No command overflow was found.
- `TELEPORT` accepts NaN and infinity. This affects debugging only and is unchanged.

### Low-priority notes, not changed

- Dialogue, note and map loaders do not fully check counts or read results.
- A small theoretical GPU risk like B3 remains for textures that fall back to linear memory.
- Presses made during the 65 ms hit-stop are ignored. This may be intended.
- One Theatre NPC has empty dialogue. The misspelled `chamberStart` tag falls back to the default spawn with no visible effect.
- The best time is stored once per zone, although one zone has 2 trials. Rewards do not depend on it.
- CI does not run `test_t3x_enc.py`. `EMBED_ROMFS=1` tracks only the zone and data files.
- `docs/verification_report.md` describes an old CIA that contained assets.
- `test_cia_azahar.py` deletes this title's saves and logs in the active Azahar profile, uses Slot 0 and closes every open Azahar window. Do not run it on a profile you play on.

### Files read

All files in `src/` were read.

| Group | Result |
|---|---|
| Lifecycle | A1, A3, A4, A7, B3, B8, N1 |
| Persistence | A2, A4–A6, B5–B7, N3–N5 |
| Memory and assets | A3, B2, B4, loader notes above |
| Gameplay | A8; nothing else found in `collision.*`, `camera.*`, `curves.h` |
| Combat | A2, N1; nothing else found |
| Rendering | Nothing found |
| Audio | Nothing found |
| UI | A5, N2, N3 |
| Diagnostics | B9, B10, N6 |
| C++ against Python formats | All structs match |
| Progression and zone links | No blocker found by data analysis. Two trials give the same outfit, as in the original |

## 3. Fixes and how they were verified

Unless noted, each scenario was run on the original build and on the final build.

| ID | Change | Result on the final build |
|---|---|---|
| A1 | Resting stores the zone. Old saves are repaired on load when possible; otherwise death uses the zone's normal spawn | Correct zone and position, before and after a restart. Both kinds of old save recover |
| A2 | The key returns until it is collected. Its flag uses a spare bit in the existing save data | Real fight, death, key recovered. Death, zone change and restart never gave a second key |
| A3 | A failed load leaves an empty zone and returns to the title with a message; the zone version is checked | Missing and truncated files both show the message, and the save then loads normally. Progress since the last save is lost |
| A4 | Write and commit results are checked; "Save Failed! Check SD card space" | Shown for both rest and pause-menu saves |
| A5 | "Damaged Save" with an erase confirmation | Cancel leaves the file byte-identical; erase allows a new game |
| A6 | A valid `.tmp` is restored; an invalid one is deleted | Both cases correct |
| A7 | Presses are kept until a tick uses them, and cleared on state and zone changes | 2172 of 2172 delivered, 35 of them on frames with no tick. 330 s per build, with counters added to the same source, so not the release binary |
| A8 | `Player::init()` resets the mantle and other missed fields | 0.00–0.01 m from target in 3 of 3 attempts |
| B1 | Changing `EMBED_ROMFS` forces repacking | Repacks in both directions (dry run) |
| B2 | A failed texture is retried only by an explicit load | 59.8 fps, 9 log lines |
| B3 | Waits for the GPU before freeing the outfit | Not reproducible in Azahar; outfit cycling was not stress-tested |
| B4 | Partial loads are discarded; header limits are far above real assets | All real assets load; damaged files were not tested |
| B5 | The 3DSX writes only to the SD card and reads the old archive read-only | Host test; on hardware, the user confirmed that a 3DSX save survives a restart |
| B8 | Saves the last safe floor when airborne | Floor position stored |
| N1 | Walls unlock if the boss is already beaten | Open in a save with the boss beaten |
| N2 | The title selection is reset | "Start Game" is selected and works |
| N6 | The reply length is limited | Builds and unit tests pass; the long reply was not triggered |

Also changed: `make extract` now pins the same `ooz` commit as the release workflow (not run), and the README save location is corrected.

### Changes approved after the first pass

- **Lore notes (N5).** The original table has 78 rows, but only 21 different texts are placed in the zones, at 22 points. Many other rows are empty. The existing asset pack already contains the row number of each point, so only the game changed. The counter now goes to 21. Four unfinished, textless note objects are no longer shown. Test: all 22 points read, 21 notes saved and still there after a restart.
- **Debug Menu (N3, B10).** Options > `[X]` opens a warning, then Sandbox and a warp to each zone. Warp is disabled without a loaded game. The L+R+D-Pad shortcut now works only while the remote test server is active. Test: cancel changes nothing; warp, Sandbox and leaving the menu work.
- **Time trials (N4).** The original blueprint gives the reward only when the medal tier is above 0, so at least the bronze time is needed. Test in Castle Sansa: over 15 s gives "Too slow!" and no outfit; a fast run gives the outfit.
- **Big Pants (N4).** In the original this outfit comes from a "Give Sybil Pants" option, not from a trial. The port already does this; the README wording was corrected.

Players who already took the Strong Eyes key in an old save will find it once more. The extra key is harmless.

### Regression checks added

- `tools/test_o3ds_ctl_unit.py`: player reset, and the real save code against a simulated file system (`tools/save_system_host_test.cpp`).
- `tools/verify_budgets.py`: keys against doors, major keys, placed lore notes, saved-item limits, zone links and start tags.

## 4. Baseline before and after

| Command | Before | After |
|---|---|---|
| `test_o3ds_ctl_unit.py` | Pass, 5 tests | Pass, 7 tests |
| `test_t3x_enc.py` | Pass | Pass |
| `verify_budgets.py` | Pass | Pass |
| `asset_manifest.py build/romfs` | 355 files, 122,058,209 bytes, CRC `0xC7786426` | Identical |
| `verify_budgets.py --assets-dir … --verify-crcs` | Pass | Pass |
| `verify_budgets.py --clean-cia … --clean-3dsx …` | Pass, only `version.txt` | Pass, only `version.txt` |
| `make cia && make verify` | Pass, 0 warnings | Pass, 0 warnings, 25 of 25 files compiled |

The last build check ran in a clean copy of the sources, with the whole build inside one container. Its stripped ELF differs from the tested one in 5 bytes; the build time is embedded in the program. `ctrtool` reports the signature as FAIL before and after, which is normal for unsigned homebrew.

### Azahar on the final build

- **`test_cia_azahar.py`: all suites pass.** It ran from a copy adapted to use an isolated profile, another screenshot tool and a narrower process kill; the checks were unchanged. Two earlier attempts were discarded because that adaptation left emulators running.
- **All 9 zones twice, in 2D and in 3D:** no asset errors. Free VRAM falls from 4952 to 4731 KB while caches fill in the first pass, then stays at 4731 KB for the whole second pass. Free application memory also settles, within 1 KB. Each zone uses the same linear memory in both passes.
- All screenshots were inspected. In the suite, `a01_title` and `d01_sw_title` were taken before the first frame, and the Suite C images lag their file names by about one zone or show a loading screen. `e02` shows only a wall: a burst of captures showed the camera passing briefly under the low slide gap, and the slide then finishes normally.

### Real Old 3DS on the final build

The CIA was installed by hand and driven through the game's own remote input, because Luma input redirection was off. The 3D slider was at maximum. The new build was recognised by its Debug Menu.

- **`test_o3ds_hw.py --suite all`:** every gameplay check passes. The run itself ended with an error, because `audit_o3ds_logs.py` cannot read a CSV whose last line was cut off when the stream stopped. Without that line, the strict audit passes. The script was not changed.
- **`audit_o3ds_logs.py --strict-perf`:** passes for all 9 zones in 3D. The 95th percentile frame time was 17 to 29 ms (limit 33.4 ms). No errors or warnings.
- **All 9 zones, two more passes:** free linear memory, VRAM and application memory are identical in both.
- **Lore notes:** 21 of 21 recorded, saved and present after returning to the title and reloading.
- **Debug Menu:** warning, cancel, Sandbox and warp work.
- **Time trial:** slow run gives no outfit; fast run gives Professional.
- **A1:** correct zone and position after dying in the same zone, in another zone, and after reloading. **B8:** a save made in mid-air reloads on the floor.
- **A7:** 114 of 114 single presses in the popup test were registered once.
- One remote screenshot timed out just after resting. It did not happen again in 8 retries, and the cause is unknown. It affects only the test tool, as far as seen.

**Checked by the user at the console:** File 3 is intact after closing and reopening the CIA; HOME and sleep resume correctly; closing during a zone load does not freeze; a 3DSX save is still there after reopening it from the Homebrew Launcher.

Tested files (SHA-256):

- CIA: `46b997b76b9e53a78cf22a2d39be80b9e846f914d8661d319b7df4bc57beba1f`
- 3DSX: `3705617979f9fafd3eca0c3e80a07b0a8c5953cb84afb23261adbd4d250cec16`

This build includes the changes approved after the first pass. The baseline commands, the full Azahar suite, the tests for those changes, the reproducible bug scenarios in section 3 and the two-pass zone test were all run on it. A7 is the exception: it was measured on instrumented builds. The missing-file test for A3 failed once because the emulator did not connect, and passed when repeated.

## 5. Not verified

| Item | Reason |
|---|---|
| 2D mode performance on hardware | The 3D slider was at maximum; 3D is the heavier case |
| B9: a really stalled SD card on a console | Simulated in the emulator only (section 6) |
| B6: actual archive size | Needs a hardware measurement |
| A6 with a real power cut | Simulated with leftover files only |
| A2: quitting after the real fight | Covered only with a prepared save; death was tested with the real fight |
| A full playthrough to the ending | Progression was checked from data, not played |
| Remote `SHOT` command | Times out in Azahar on both builds, so it is not a regression |
| `make extract` with the pinned commit | Not run; it would download and regenerate files |

## 6. Tester report on a New 3DS XL

A tester ran `v0.1.0-alpha.1` on a New 3DS XL and sent logs and photos. The fixes below were made after the audit above and are in `v0.1.0-alpha.2`. The table lists the checks made in Azahar with a separate copy of its data. The final build was then tested on a real Old 3DS (below).

| Issue | Cause | Status | Proof |
|---|---|---|---|
| Crash screen when closing the game | B9. The log's SD writes were slow, the 2 s wait ran out, and the thread's memory was freed while it was still running | Fixed. Memory is freed only after the thread has ended, for the log, music and remote threads. "Saving log..." appears if closing takes over 0.5 s | With every SD write delayed by 5 s, the old code loses the end of the log and the new code does not: title 10.4 s, play 17.3 s, setup 5.1 s, zone load 16.7 s. Without a delay, closing takes 0.3 s |
| Falling out of the map next to a white block | The original has hazard zones over its pits. The port had none, so the player stayed at the bottom, outside the room | Fixed with a rebuilt asset pack. Touching one costs half a heart and returns the player to the last safe place, and the pit has the original's dark surface | Walking off the block on each of its 4 sides returns to the block |
| White blocks, platforms and a doorway | Empty material slots, materials stored inside the map, and two props without their texture | Fixed with a rebuilt asset pack | `verify_budgets.py` now fails on white world surfaces and untextured props: the old pack fails, the new one passes. Triangles, collision and existing actors are unchanged |
| Flickering light from a window | One side of the light beam lies exactly on the wall, so the two fight for depth | Fixed in the game, also with an old pack | Same 14 small camera steps: 5,787 blinking pixels before, 1,191 after. The rest is normal texture shimmer |
| Falling animation on ramps | The feet leave the floor for a few frames when walking downhill | Fixed. Animation only, movement is unchanged | 12 runs on slopes: 129 falling samples before, 0 after, identical end positions. Jumps still show the jump and fall animations |
| C-stick does nothing | It was never read | Added: it always moves the camera | Works in New 3DS mode; no effect in Old 3DS mode |
| Slower with 3D on | The game never asked for the New 3DS speed | The faster CPU mode is now requested | The log shows the mode as accepted. The real gain has not been measured |
| Purple area and purple lines on the ground in the Underbelly | The original's magenta fog. The area is 32 to 78 m away, seen through a doorway; the walls around it are 7 to 11 m away. Fog colour, density and distances match the original map | Not a bug, unchanged | Distances measured in the room of the photo |
| Log says "Target: Old Nintendo 3DS" | Fixed text in `version.txt` | Fixed | Log checked |

### Found on the console

| Issue | Cause | Status | Proof on a real Old 3DS |
|---|---|---|---|
| The dark surface of a pit sometimes flashed bright. New in this build, never published | When a light shaft was drawn just before that surface, the two sometimes got each other's blend mode. The emulator never shows it. The reason inside the GPU is not known: waiting for the GPU to finish between the two draws does not help, but changing the order does | Fixed. Light shafts are drawn after the other see-through surfaces | With the "full state reset" debug mode, which makes it frequent: 18 of 23 captures wrong before, 0 of 20 after. Normal mode: 5 of 149 before, 0 of 20 after |
| Rest chairs looked like a large beige block | They used the wrong model, a throne 2.6 m tall | Fixed with a rebuilt asset pack: the original wooden stool, plus the hay bales, checkered stool and hidden seat that some maps set | Seen in three zones. Collision and all other actors are unchanged |

### Asset pack version

The pack version is now `0.1.0-alpha.2`. An `0.1.0-alpha.1` pack still works, and the title screen suggests rebuilding it. The file format is unchanged; hazard zones use a new actor type placed after all existing ones, so saves are not affected.

### Corrupted data from the Linux Asset Builder

Found while comparing two asset packs built from the same game file; the tester did not report it.

- **Cause.** `ooz`, which unpacks the game's files, copies memory in overlapping 8-byte steps. GCC's vectorizer merged some of them, so a few blocks came out wrong while the library still reported success. The release runner's compiler also targeted x86-64-v3 by default, so the Linux helpers needed a CPU with AVX2.
- **Effect.** Of the game's 47,781 compressed blocks, the `v0.1.0-alpha.1` Linux builder got 40 wrong, in 35 files. In the finished asset pack only `Zone_Upper` changed: 8 characters and 3 arrival points in the Upper Castle faced the wrong way. The development machine's own copy of the library got 76 wrong, in 70 files, but none of them changed the finished pack, so the tests in this section remain valid.
- **Fix.** `ooz` is built without vectorization or strict-aliasing assumptions, and all Linux helpers for baseline x86-64. The new library gets 0 blocks wrong and matches a build without any optimization.
- **Check added.** `tools/test_ooz.py` unpacks `ooz`'s public test files and compares SHA-256 values that three codecs agree on. It fails on both old Linux libraries. CI runs it on Linux and Windows, and the Windows library passes.

### Real Old 3DS on the release build

The CIA came from the CI build of commit `6dfe65d` and ran with a new asset pack and the 3D slider at maximum.

- **`test_o3ds_hw.py --suite all`:** passes, including the strict performance audit. The 95th percentile frame time was 17.5 to 29.3 ms across the 9 zones (limit 33.4 ms).
- **Pits:** walking off each of the 4 sides of the white block returns to the block. One fall costs half a heart.
- **Ramps:** 0 falling samples of 648. A jump still shows the jump and fall animations.
- **Window light:** no flicker in 12 captures while turning the camera next to the window. This was checked on a test build with the same drawing code.
- **All 9 zones twice:** each zone has the same free linear memory in both passes. Free VRAM and application memory settle in the first pass and stay constant in the second.
- **Closing the game:** on an earlier test build with the same exit code, the user saw no crash after a remote quit during play.
- Remote screenshots sometimes time out, as in section 4. This affects only the test tool.

### Known differences from the original

- **38 pits have no hazard.** A switch or cut-down platform crosses them, and the port draws those platforms at a different size. Making these pits dangerous could leave a player stuck, so they stay walkable, as in alpha.1.
- **Switch gates and platforms** keep a simplified size and move only between their first two positions.
- **Invisible blocking volumes** (14, in the Dungeon, Castle and Exterior) are not converted.

### Not verified

- Everything on a real New 3DS: the C-stick, the faster CPU mode, performance and the exit crash on the tester's own console.
- Closing the game on a console with an SD card as slow as the tester's.
- The Windows Asset Builder on a real Windows PC. Its automated tests pass.
- With SD writes delayed by 12 s each and a zone load in progress, the last log line was not written within 60 s. The emulator reported no error.
