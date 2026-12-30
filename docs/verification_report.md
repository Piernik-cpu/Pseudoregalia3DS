# Pseudoregalia3DS — Final Verification & Regression-Proofing Report

## Final Artifact
- **Output CIA:** `dist/Pseudoregalia3DS.cia`
- **Size:** `124,272,640` bytes (`118.54 MiB`, `<= 160 MiB` budget)
- **SHA-256:** `e7a5788fd7ddf4d9754d2741289e03c43d8329025317c435ff6608ff47bd457a`
- **Build:** `arm-none-eabi-g++ -Wall -Wextra -O2 -std=gnu++17` with `-MMD -MP` header dependency tracking (**0 warnings, 0 errors**)
- **Content & ExHeader (`ctrtool --verify` / `ctrtool -t cia`):** NCCH Signature `GOOD`, Content Hash `GOOD`, `SystemMode: 64MB`, `IsSnakeOnly: false` (`268MHz`, L2 cache `NO`), `SaveDataSize: 512KB`, `StackSize: 0x40000`.

---

## Root-Cause Fixes & Permanent Runtime Safeguards

### 1. Gate 1 — GPU Command Buffer Overflow Guard (`src/renderer.cpp`, `src/enemies.cpp`)
- **Root Cause:** Historical `PREFETCH_ABORT` / `svcBreak` inside `GPUCMD_Add` when `C3D_GetCmdBufUsage()` exceeded `100%` in `ZONE_LowerCastle` (`90.8%`) and `Zone_Theatre` (`89.3%`) in Stereo 3D.
- **Permanent Fix & Guard:**
  - `Renderer::prepareFrame()` now performs tight `Frustum::testAABB()` + `pointToAABBDistSq()` culling, fog-matched `effectiveFarZ` culling (`fogEnd + 10m` when `fogDensity >= 0.78`), Stereo 3D triangle/chunk budget trim (`46,000` tris / `260` chunks, keeping all `< 28m` chunks), and Near/Far (`34m`) material-sorted partitioning so near geometry always draws first.
  - `Renderer::renderEye()` caches GPU state registers and enforces a deterministic `kWorldCmdBufCap = 0.60f` ceiling guard across both opaque and translucent world chunk loops; `EnemySystem::drawSkinned()` enforces `kEnemyCmdBufCap = 0.64f`.
  - **Measured Peak in Azahar Stereo 3D across all 9 zones:** `11.3%` (`<= 65%` ceiling, **0** `WARN CMDBUF`).

### 2. Gate 2 — Stereo 3D Performance & Enemy Skinning (`src/enemies.h/.cpp`, `src/skel.cpp`)
- **Root Cause:** `EnemySystem::kMaxCachedPoses = 16` caused visible enemies beyond slot 15 in `Zone_Caves` (`64` enemies) and `ZONE_LowerCastle` (`38` enemies) to re-run `evalPose()` twice per stereo frame inside `drawSkinned()`, alongside redundant per-entity `C3D_TexEnvInit(0..5)` and `C3D_FVUnifSet` bone uploads.
- **Permanent Fix & Guard:**
  - Raised `kMaxCachedPoses` to `32`, added distance culling (`<= 44m`) and closest-`24` cap (`kMaxRenderedEnemies = 24 <= kMaxCachedPoses`), so **0** enemies ever fall back to per-eye `evalPose()`.
  - Moved `SkelMesh` `NaN` bone sanitization into `evalPose()` once per frame and switched `SkelMesh::drawWithSkin()` to `C3D_FVUnifWritePtr()` direct uniform buffer writes.

### 3. Gate 3 — `ARCHIVE_SAVEDATA` Format (`0xE0E046BC`), Erase CRC32 & Options Debounce (`src/save_system.cpp`, `src/main.cpp`)
- **Root Cause:**
  1. `FSUSER_FormatSaveData(..., 64, ...)` passed invalid block size `64`, failing with `0xE0E046BC` (`RM_FS, RS_INVALIDARG, desc=700`).
  2. `SaveSystem::eraseSlot()` wrote zeroed `SaveSlotData` with `crc32 = 0` without computing `calcCrc32()`, triggering `ASSET_ERR Save::slot_crc` on `refreshSlots()`.
  3. `main.cpp` called `C3D_FrameSync()` + synchronous `saveSys.saveSettings()` on every Options D-pad tick.
- **Permanent Fix & Guard:**
  - `openOrFormatSaveArchive()` formats with `0x1000` (`duplicateData=true`, with `0x0200` and `1024` fallbacks) — verified in Azahar `azahar_log.txt`: `FormatSaveData` succeeds on clean `00000001/` and writes `/settings.sav` and `/slot0.sav`.
  - `eraseSlot()` computes valid CRC32 on `used = 0` empty slot.
  - `main.cpp` debounces `saveSettings()` (`0.65s` idle / menu exit), only runs `C3D_FrameSync()` when `textureFilterCrisp` actually changes, and resets frame timers after I/O.

### 4. Gate 5 — Binned SAH BVH & Collision Query Caching (`tools/convert_zone.py`, `src/collision.cpp`, `src/player.cpp`)
- **Root Cause:** Median-split BVH produced overlapping leaf AABBs in `ZONE_Dungeon` Room `1` (`(2.38, 0.97, 17.64)`: `436` tris tested per `resolveOnce` despite only `4` overlapping triangles), plus `player.cpp` used `||` instead of `&&` on `safePosCheckTimer_`.
- **Permanent Fix & Guard:**
  - Upgraded `build_bvh()` in `tools/convert_zone.py` to 12-bin SAH (`maxLeaf = 14`, `rightOffset <= 65535` asserted). Reduced Dungeon `(2.38, 0.97, 17.64)` query from `436` → **`38` tris** (`11.5x` reduction).
  - `moveAndCollideCapsule()` caches a single swept-AABB BVH query across substeps; `player.cpp` uses `&&` on `safePosCheckTimer_`.
  - **Measured `bvh_tris` p95 in Azahar CIA Suites:** `10–96` across all 9 zones (down from `3,698`).

### 5. Gate 7 & Gate 8 — Audio BGM I/O & Upgrade Descriptions (`src/audio.cpp`, `src/main.cpp`, `src/menus.cpp`)
- Added `64 KB` `setvbuf` in `AudioSystem::startBGM()` and `consumeBgmLoaded()` timer reset in `main.cpp` to prevent RomFS BGM crossfade loads from triggering false `SIM_CLAMP` warnings.
- Fixed `Cling Gem`, `Aerial Finesse`, `Pilgrimage`, and `Good Graces` descriptions and dynamic button glyphs (`[B]`/`[Y]`/`[R]`/`[L]`) in `src/menus.cpp` to match `src/player.cpp` mechanics.
- Verified all `86` `.p3adpcm` files (`11` BGM all `<= 2304 KB`, `75` SFX, `dataBytes % 8 == 0`).

### 6. Gate 9 — Permanent Automated Regression Harness (`tools/`)
- **`tools/audit_o3ds_logs.py`:** Audits any `*_events.log` + `*_frames.csv` pair (real hardware `--strict-perf` or `--emulator`), enforcing `0` exceptions/panics, `0` `ASSET_ERR`, `0` `WARN CMDBUF` (peak `<= 65%`), `0` `WARN BVH_OVF`, `0` `BGM_REFILL_SLOW`, `dropped == 0`, `diskFull == 0`, `tex_lin_fb == 0`, `bvh_tris p95 <= 2500`, and `0 B` linear/VRAM leak across repeated zone visits.
- **`tools/verify_budgets.py`:** Extended with `P3AN v2`, `P3ADPCM` alignment & `<= 2304 KB` BGM cap, `max|UV| <= 256`, BVH `rightOffset <= 65535` & Dungeon hotspot `<= 120` tris, and `--cia-verify` (`ctrtool`).
- **`tools/test_cia_azahar.py`:** Repeatable end-to-end Azahar CIA test suite (installs `dist/Pseudoregalia3DS.cia`, tests clean SaveData/Options/Erase, Dungeon moveset/Attire/Pants/FullMap, Stereo 3D across all 9 zones + 36-transition leak loop, and Software Renderer) with opt-in `enable_emu_log` telemetry auditing.

---

## Azahar Old 3DS CIA Test Results (`is_new_3ds=false`, `use_hw_shader=true`, `resolution_factor=1`)

| Zone (`P3Z v2`) | Mode | Frames | `dt_ms` p50 / p95 | `cmdMax%` | `chMax` | `triMax` | `bvh95` | Arena `(Lin, Heap)` | `Free(Lin, VRAM)` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `ZONE_Dungeon` | 2D | 967 | `16.7 / 16.8` | `4.4%` | `41` | `18,468` | `94` | `3,053K / 4,987K` | `10,808K / 4,936K` |
| `ZONE_Dungeon` | 3D | 350 | `16.7 / 16.8` | `8.4%` | `41` | `18,468` | `10` | `3,053K / 4,987K` | `10,808K / 4,715K` |
| `ZONE_LowerCastle` | 3D | 153 | `16.7 / 16.8` | `6.4%` | `73` | `13,822` | `38` | `5,848K / 8,982K` | `10,808K / 4,715K` |
| `ZONE_Exterior` | 3D | 268 | `16.7 / 16.9` | `11.3%` | `195` | `39,298` | `30` | `3,766K / 4,370K` | `10,808K / 4,715K` |
| `Zone_Library` | 3D | 218 | `16.7 / 16.9` | `5.6%` | `68` | `35,296` | `21` | `2,700K / 4,181K` | `10,808K / 4,715K` |
| `Zone_Caves` | 3D | 252 | `16.7 / 16.8` | `3.3%` | `17` | `17,503` | `19` | `6,311K / 12,050K` | `10,798K / 4,715K` |
| `Zone_Theatre` | 3D | 119 | `16.7 / 17.5` | `7.2%` | `106` | `17,985` | `72` | `8,294K / 14,001K` | `10,798K / 4,715K` |
| `Zone_Tower` | 3D | 207 | `16.7 / 16.9` | `7.9%` | `100` | `47,906` | `32` | `3,552K / 6,045K` | `10,824K / 4,715K` |
| `Zone_Upper` | 3D | 181 | `16.7 / 16.9` | `11.3%` | `94` | `34,925` | `62` | `5,122K / 5,010K` | `10,795K / 4,715K` |
| `Zone_PrincessChambers` | 3D | 250 | `16.7 / 17.5` | `3.4%` | `7` | `2,444` | `96` | `241K / 382K` | `10,795K / 4,715K` |

---

## Gates 1–9 Final Verification Table

| Gate | Scope | Status | Evidence |
| :--- | :--- | :---: | :--- |
| **Gate 1** | Zero CmdBuf Overflow (`<= 65%`) & Deterministic Guard | **PASS** | `kWorldCmdBufCap = 0.60f` + AABB/fog culling; peak `11.3%` in Stereo 3D across all 9 zones |
| **Gate 2** | Stereo 3D Performance & Enemy Skinning (`kMaxCachedPoses=32`) | **PASS** | `kMaxRenderedEnemies = 24 <= 32`, `C3D_FVUnifWritePtr`; `dt p95 <= 17.5 ms` in Azahar 3D |
| **Gate 3** | `ARCHIVE_SAVEDATA` Format, Cold Reload, Erase & Options Debounce | **PASS** | Suites A1/A2: `FormatSaveData` + `/settings.sav` + `/slot0.sav` + Erase CRC32, `0 ASSET_ERR` |
| **Gate 4** | Zone Transitions, No Ping-Pong, Zero Leaks | **PASS** | Suite C 36-transition loop across all 9 zones: `0 B` linear/VRAM leak, `texLinFb = 0` |
| **Gate 5** | SAH BVH Collision & Movement Tech | **PASS** | 12-bin SAH BVH (`436 -> 38` tris in Dungeon `rm=1`), `bvh95 = 10–96`, `0 BVH_OVF` |
| **Gate 6** | 3D Visuals, Attire/Pants, Fog, Stereo 3D & Software Renderer | **PASS** | All Suites A–D PNGs inspected (`read_file`); clean OpenGL 2D/3D and Software Renderer |
| **Gate 7** | Audio Engine (`11` BGM `<= 2304 KB`, `75` SFX, `64 KB` I/O) | **PASS** | `verify_budgets.py` + `O3dsLogger`: `0` `Audio::*` errors, `0` `BGM_REFILL_SLOW` |
| **Gate 8** | UI, HUD, Minimaps, Upgrade Descriptions & Controls | **PASS** | Fixed 4 Upgrade descriptions/glyphs in `menus.cpp`; Title/HUD/FullMap/Pause verified |
| **Gate 9** | `O3dsLogger` & Permanent Regression Harness | **PASS** | `tools/audit_o3ds_logs.py`, `tools/test_cia_azahar.py`, `tools/verify_budgets.py --cia-verify` |
