# Pseudoregalia3DS — Real-Hardware Test Report (Old 3DS XL, Luma3DS v13.5.0)

- **Date**: 2026-12-30
- **Console**: Old 3DS XL (`SPR`, EUR/IT) at `<console-ip>`
- **Firmware**: Luma3DS v13.5.0 (SysVer `11.17.0-50E`, Kernel `2.58.0`)
- **Final Verified Build**: `Dec 30 2026 13:10:55` (`dist/Pseudoregalia3DS.cia`, 118 MB, `0` compiler warnings, `ctrtool --verify` passed)
- **Final Verified Session ID**: `20261230_144234`
- **Live Logs**: local session `20261230_144410` (`14,610` streamed frames, `262` events, `35` zone transitions, `0` dropped packets)
- **Screenshots**: local capture set `20261230_144410` (plus companion `Popup` & `NOTE 78/78` captures in `20261230_135330`)
- **Baseline Session (Pre-Fix)**: `20261230_125837` (initial full audit baseline)
- **Control & Telemetry Stack**: Luma3DS Rosalina InputRedirection (`UDP 4950`) + in-app `O3dsRemote` (`TCP 5678`) — host unit tests [tools/test_o3ds_ctl_unit.py](../tools/test_o3ds_ctl_unit.py) passed `4/4`.

---

## Overall Verdict: **PASS**

- **`python3 tools/audit_o3ds_logs.py logs/hw_fix_audit/20261230_144410 --strict-perf` exited `0` (`[PASS] 20261230_144234_events.log`).**
- **`0` warnings, `0` errors, `0` gameplay hitches, `0` `WARN SIM_CLAMP`, `0` `WARN MEM_LOW`, `0` `ASSET_ERR`, `0` `WARN CMDBUF`, `0` `WARN BVH_OVF`, `0` `BGM_REFILL_SLOW`, `0` `tex_lin_fb`, `0` `tex_evicts`, `0` dropped log packets.**
- **All 9 zones held `dt_ms p95 <= 29.1 ms` (> 34 FPS) in full dual-eye stereoscopic 3D (`slider3d=1.00`, `depthScale=2.0`)** on real Old 3DS XL hardware.
- User Save Slots `0` and `1` were left untouched (Slot `2` / File 3 used), and original settings (`preset=0`, `depth=2.00`, `bgm=0.95`, `sfx=0.80`, `RDBG=0`) were preserved/restored.

---

## Before vs After Comparison

| Metric / Defect | Baseline (`20261230_125837`) | Post-Fix Final (`20261230_144234`) | Status |
| --- | --- | --- | :---: |
| `audit_o3ds_logs.py --strict-perf` | Exit `1` (`WARN SIM_CLAMP=1`) | **Exit `0` (`[PASS]`, 0 warnings, 0 errors)** | PASS |
| `WARN SIM_CLAMP` on Strong Eyes wake | `1` (`dt=167.07 ms`) | **`0`** | PASS |
| `WARN MEM_LOW` | `0` (2 false positives in intermediate run `20261230_135230`) | **`0`** (threshold-gated on real low headroom) | PASS |
| `app_free_kb` minimum | `9 KB` (`fordblks` only; hid un-sbrk'd heap) | **`21,986 KB`** (median `23,670 KB`, max `23,682 KB`) | PASS |
| `Zone_Theatre` arena headroom `(Lin, Heap)` | `H=13,992K / 14,336K` (`344 KB` free) | **`L=20,282/22,528K` (`2,246 KB` free), `H=1,880/4,096K` (`2,216 KB` free)** | PASS |
| `linearSpaceFree()` minimum | `10,779 KB` (before colTris linear move) | **`2,577 KB`** (gate `>= 2,000 KB`) | PASS |
| `ZONE_Dungeon` linear delta across Strong Eyes | `-29 KB` | **`0 KB`** (`2,577 KB -> 2,577 KB` across `tr=4..35`) | PASS |
| Screenshot `shotBuf_` leak (`top`/`bot`/`both`/`3d`) | Unchecked | **`0 KB`** (`2,577K -> 2,577K` lin, `23,310K -> 23,310K` app) | PASS |
| `ZONE_Exterior` 3D `dt_ms p95` | `26.1 ms` (`34.0 ms` in `20261230_135230`) | **`26.5 ms`** (`gpu95=13.7 ms`, `cpu95=7.3 ms`, `51.5–59.8 FPS`) | PASS |
| Max `dt_ms p95` (all 9 zones, dual-eye 3D) | `28.6 ms` | **`29.1 ms`** (`ZONE_LowerCastle`; gate `<= 33.4 ms`) | PASS |
| Gameplay `HITCH` events | `1` (`167.07 ms`) | **`0`** (2 pre-gameplay `Title`/`FileSelect` only) | PASS |
| `Strong Eyes` mesh / Room 17 barrier (P2) | Detached cape + vertical green spike | Attached ponytail, hanging bandage, clean weapon, clean barrier | PASS |
| Pause Notes cap & header (P3) | Capped at `64/78`, corner overlap | **`78/78 FOUND`**, centered header, clean wrap-around | PASS |
| Mid-pan vertical tear seam (P4a) | Present on rapid horizontal pans | **Zero** vertical seams in 2D and dual-eye 3D | PASS |
| Empty Bailey Save Crystal (P4b) | Oversized green diamond | Sleek faceted emerald-aqua hovering crystal | PASS |
| Doorway `TransitionZone` quads (P4c) | Visible green checker quads | **Hidden** (encounter barriers `type==16` retained) | PASS |
| Floor T-junction hairline seams (P4d) | Visible dotted lines | **Eliminated** | PASS |
| Mid-session `STREAM` header replay (P5a) | Missing initial boot & CSV headers | Both `BOOT` and `CSV` headers delivered immediately | PASS |
| Sybil pose exiting `Attire` tab (P5b) | Temporary A-pose | Preserves normal gameplay pose | PASS |
| Pause Upgrades icon uniqueness (P5c) | Duplicate icon (`Aerial Finesse` / `Pilgrimage`) | **18 distinct icons** (dedicated `IconMemento` added) | PASS |
| Minimap exit labels (P5d) | Overlap `+`/`-`/`C` and room geometry | Clamped left of buttons, de-overlapped, dark contrast pills | PASS |
| `AppState::Popup` bottom screen (P5e) | Blank purple | Framed panel `"[A] or Tap Screen to Continue"`, touch dismisses | PASS |
| `player.currentRoomId()` on warp/teleport (P5f) | Brief `-1` | Immediate valid `roomId` (`Dungeon=0`, `Theatre=23`, `LowerCastle=5`, `Tower=2`) | PASS |

---

## Hard Regression Gates Summary (`20261230_144234`)

| Gate | Requirement | Actual | Result |
| --- | --- | --- | :---: |
| `audit_o3ds_logs.py --strict-perf` | Exit `0` | Exit `0` (`[PASS]`) | PASS |
| CPU Exceptions / Panics / Aborts | `0` | `0` | PASS |
| `ASSET_ERR` | `0` | `0` | PASS |
| `WARN CMDBUF` / Peak `cmdbuf_pct` | `0` / `<= 65.0%` | `0` / **`7.8%`** | PASS |
| `WARN BVH_OVF` / `bvh_tris p95` | `0` / `<= 2500` | `0` / **`384`** (`Zone_Theatre`) | PASS |
| `BGM_REFILL_SLOW` | `0` | `0` | PASS |
| `WARN SIM_CLAMP` | `0` | **`0`** | PASS |
| `WARN MEM_LOW` / `WARN TEX_THRASH` | `0` / `0` | **`0` / `0`** | PASS |
| `tex_lin_fb` / `tex_evicts` | `0` / `0` | **`0` / `0`** | PASS |
| `O3dsLogger` `dropped` (`dr=`) | `0` | **`0`** | PASS |
| Frame pacing `dt_ms p95` (all 9 zones, 3D) | `<= 33.4 ms` (>=30 FPS) | Max **`29.1 ms`** | PASS |
| `app_free_kb` minimum | `>= 4,000 KB` | **`21,986 KB`** | PASS |
| `Zone_Theatre` arena headroom (L / H) | `>= 1,500 KB` each | **`2,246 KB` / `2,216 KB`** | PASS |
| `lin_free_kb` minimum | `>= 2,000 KB` | **`2,577 KB`** | PASS |
| Steady-state VRAM & Linear leak (35 transitions) | `0 KB` | **`0 KB`** (`VRAM=4,731K` `tr=21..35`; `Lin` `0 KB` delta across all 9 zones post-cache fill) | PASS |
| Dungeon Room 10 slide gap | `pos.x > -6.50` | **`5.28`** (Room `8`) | PASS |
| Dungeon Room 6 8m climb pole | `pos.y > 20.50` | **`28.00`** | PASS |
| `RDBG` bottom touch cycle | `[1, 2, 3, 0]` | **`[1, 2, 3, 0]`** | PASS |
| `make cia && make verify` | Exit `0`, 0 warnings | Exit `0`, **0 warnings** | PASS |
| `tools/test_o3ds_ctl_unit.py` | `4/4` pass | **`4/4` pass** | PASS |

> [!NOTE]
> Initial one-time texture cache fill (`ld=34 -> ld=89`) moved `VRAMFree` from `4,952K` (`tr=1`) to `4,731K` (`tr=21`) and `LinFree` in `ZONE_Dungeon` from `2,587K` (`tr=1`, pre-`Tower`) to `2,577K` (`tr=4`, post-`Tower`). Once `ld=89` plateaued, every repeated visit across all 9 zones — including before and after Strong Eyes (`tr=9`) and two full 9-zone dual-eye 3D cycles (`tr=17..35`) — showed **0 KB** linear delta, **0 KB** VRAM delta (`4,731K`), and **0 KB** App Heap delta (`22,450K`).

---

## Per-Zone Dual-Eye 3D Performance & Memory Table (`slider3d=1.00`, `depthScale=2.0`)

| Zone | Frames | `dt p50` (ms) | `dt p95` (ms) | `cpu95` (ms) | `gpu95` (ms) | `sim95` (ms) | `cmdMax` | `chMax` | `triMax` | `bvh95` | Arena `(Lin, Heap)` | Min Free `(Lin, VRAM)` | Load (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- | ---: |
| `ZONE_Dungeon` | 2,636 | 16.8 | 18.0 | 6.2 | 11.8 | 1.5 | 6.7% | 44 | 19,863 | 177 | `(7357K, 657K)` | `(2577K, 4731K)` | 976–1567 |
| `ZONE_LowerCastle` | 384 | 17.3 | 29.1 | 9.8 | 12.5 | 2.9 | 6.8% | 71 | 17,807 | 164 | `(13505K, 1255K)` | `(2606K, 4731K)` | 1886–2064 |
| `ZONE_Exterior` | 722 | 18.1 | 26.5 | 7.3 | 13.7 | 1.9 | 7.8% | 92 | 19,903 | 232 | `(7264K, 645K)` | `(2607K, 4731K)` | 1162–1229 |
| `Zone_Library` | 445 | 17.6 | 22.2 | 4.8 | 14.2 | 1.2 | 3.9% | 44 | 23,669 | 42 | `(6321K, 538K)` | `(2691K, 4731K)` | 862–928 |
| `Zone_Caves` | 268 | 16.7 | 17.6 | 5.7 | 11.8 | 1.6 | 3.5% | 17 | 17,990 | 79 | `(16743K, 1528K)` | `(2596K, 4731K)` | 2425–2450 |
| `Zone_Theatre` | 528 | 21.7 | 28.5 | 9.4 | 13.9 | 2.8 | 7.2% | 92 | 19,896 | 384 | **`(20282K, 1880K)`** | `(2622K, 4731K)` | 2619–2999 |
| `Zone_Tower` | 365 | 16.9 | 20.0 | 6.3 | 12.1 | 1.0 | 5.4% | 37 | 19,859 | 48 | `(8815K, 784K)` | `(2701K, 4731K)` | 1160–1254 |
| `Zone_Upper` | 377 | 17.1 | 25.1 | 7.3 | 11.4 | 1.6 | 5.8% | 69 | 19,880 | 88 | `(9168K, 689K)` | `(2594K, 4731K)` | 1390–1649 |
| `Zone_PrincessChambers` | 430 | 16.7 | 17.3 | 4.9 | 7.9 | 1.0 | 3.3% | 7 | 2,892 | 280 | `(569K, 54K)` | `(2696K, 4731K)` | 436–470 |

---

## Verified Fixes & Screenshot Evidence

### Final C++ Polish (Applied in Latest Build)
- **Stereo 3D far-chunk budget** ([src/renderer.cpp](../src/renderer.cpp#L134-L136)): Tightened stereo 3D (`iod > 0.0f`) caps to `maxTris = 17500u`, `maxChunks = 92u` (keeping `< 28m` geometry unconditional and 2D caps untouched), bringing `ZONE_Exterior` 3D down from `dt p95=34.0 ms` to **`26.5 ms`** (`gpu95=13.7 ms`, Statue spot at `59.8 FPS`).
- **Accurate Application Heap reporting** ([src/o3ds_logger.h](../src/o3ds_logger.h#L125), [src/o3ds_logger.cpp](../src/o3ds_logger.cpp#L333-L343), [src/main.cpp](../src/main.cpp#L326), [src/zone_manager.cpp](../src/zone_manager.cpp#L81)): Added `O3dsLogger::queryFreeAppHeapKB()` summing `osGetMemRegionFree`, un-sbrk'd `[sbrk_end, fake_heap_end]`, and `mallinfo().fordblks` (single `osGetMemRegionFree` call site codebase-wide).
- **Threshold-gated `WARN MEM_LOW`** ([src/o3ds_logger.cpp](../src/o3ds_logger.cpp#L1294-L1319)): Preserves exact session minimums while alerting only when dropping `>= 64 KB` in real low-headroom territory (`App < 2048K`, `Lin < 1536K`, `VRAM < 1024K`).

### Visual & Functional Screenshot Verification (`20261230_144410`)
- **Menus, Icons, Notes & Pose (P3, P5b, P5c)**: `01_pause_upgrades.png` (18 distinct crisp icons), `02_pause_notes_1.png` (`NOTE 1/78 (78/78 FOUND)` centered, normal Sybil pose after exiting `Attire`), plus companion `06_pause_notes_78.png` (`78/78` wrap-around) and `07_popup_both.png` (framed `Popup` prompt on bottom screen).
- **Diagnostics, First-Person & Physics (P0, P4d, P5f)**: `05_diag_dungeon.png` (`Free:22781K`), `06_firstperson.png` (`59.9 FPS`, crisp crosshair), `07_diag_theatre.png` (`Arena L:20282/22528K H:1880/4096K`, `Free:23182K`), `08_rm10_slide_pass.png` (`x=5.28`, Room `8`), `09_rm6_pole.png` (zero floor hairlines), `10_rm6_climbed.png` (`y=28.00`).
- **Strong Eyes Boss (P1, P2)**: `11_strong_eyes_wake.png`, `12_strong_eyes_walk.png`, `13_strong_eyes_atk.png` — attached ponytail, hanging bandage, sword seated in hand, intact ForceWall, `0` `SIM_CLAMP`, `0 KB` linear delta.
- **Dual-Eye 3D, Tear-Free Pans, Props, Doorways & Minimaps (P4a–P4d, P5d)**: `14_exterior_spawn_3d.png` (`51.5 FPS`), `15_pan_3d_exterior.png` (`56.4 FPS`, sleek save crystal, zero tear), `16_exterior_statue_3d.png` (`59.8 FPS`), `17_pan_lowercastle.png`, `18_pan_library.png`, `19_pan_3d_theatre.png` (`58.3 FPS`), `20_upper_spawn.png`, `21_princess.png` (`59.8 FPS`).

---

## Addendum — External SDMC Assets, Standalone Asset Builder & Clean-Room 3D Banner (`v0.1.0-alpha.1`)

- **Build**: `Dec 30 2026 20:50:31` ([Pseudoregalia3DS.cia](../dist/Pseudoregalia3DS.cia) `0.61 MiB`, `Pseudoregalia3DS.3dsx` `0.80 MiB`, `0` compiler warnings, `ctrtool --verify` PASS, RomFS contains **only** `version.txt`).
- **Clean-Room 3D HOME Menu Banner (Step 5a — User-Confirmed on Physical Old 3DS XL)**:
  - Generated purely procedurally via pinned `skyfloogle/pycgfx` (`tools/make_3d_banner.py`, zero Steam assets): `banner.cgfx` `155.6 KB` (`COMMON`, rigid node TRS animations only — zero skeletal skinning/joints/weights), `banner.bin` `145.6 KB`, `icon.bin` `14,016 B`, original 2.80 s synthesized chime (`clip=0.000%`).
  - Physically confirmed on Old 3DS XL HOME Menu with 3D slider UP: zero freeze/crash, smooth animation with true stereoscopic 3D depth, crisp 48×48 icon, clean jingle playback.
- **Clean-Room Setup Screen (Step 5b)**:
  - Verified on physical Old 3DS XL (`appState=8 MissingAssets`, `60.0 FPS`, `slider3d=1.0`, `linFreeKB=29622`, `vramFreeKB=5244`, `appFreeKB=29877`).
  - Crisp 3DS system-font UI, accurate `[MISSING]` Assets Folder / Manifest and `[OK]` `sdmc:/3ds/dspfirm.cdc`, safe `[A]` Rescan while missing, and clean `[START]` exit to HOME Menu.
- **Full 9-Zone Dual-Eye 3D SDMC Hardware Audit (Step 5c — Session `20261230_230425`)**:
  - **Assets Source**: Exact output of standalone Linux PC Asset Builder (`354` files + `manifest.bin` `P3AM v1` `ver=0.1.0-alpha.1`, `116.41 MiB`, `t3x_enc` textures, pure-NumPy polyphase-resampled DSP-ADPCM audio) installed at `sdmc:/3ds/Pseudoregalia3DS/assets/` (`Assets: status=OK src=SDMC ver=0.1.0-alpha.1 dsp=1`).
  - **Audit Result**: `python3 tools/audit_o3ds_logs.py --strict-perf` -> **Exit `0` (`[PASS]`)** across **`31,974` frames** (`606s`, `231` events, `19` zone transitions, `dropped=0`, `diskFull=0`).
  - **Zero Issues**: `0` warnings, `0` errors, `0` `ASSET_ERR`, `0` `WARN SIM_CLAMP`, `0` `BGM_REFILL_SLOW`, `0` `HITCH`, and **`0` frames `>= 33.3 ms`** (`Hist: <16.7ms=15734, 16.7-20=15632, 20-25=297, 25-33.3=311, >=33.3=0`).
  - **Memory & GPU Headroom**: `MaxCmdBuf=7.6%`, `MinFree(K): App=21664, Lin=2583, VRAM=4731`. **Exact `0 KB` steady-state leak** across Cycle 1 -> Cycle 2 (`VRAM=4731K`, `App=22185K`, `dLin=+0K` on all 9 zones).
  - **Gameplay & Visual Checks**: Room 10 slide gap cleared (`x=5.28`, Room `8`), Room 6 8m climb pole cleared (`y=28.00`), `RDBG` touch cycle `[1, 2, 3, 0]`, Save Slots `0` & `1` untouched (Slot `2` used). All 16 real-hardware screenshots inspected visually — zero `t3x_enc` color-swap, alpha-fringe, vertical-flip, or tiling glitches.
  - **Cold Boot from SDMC**: `~9.0 s` (`Props 1.83 s`, `Sybil+Anims 2.29 s`, `Audio 3.96 s`). Warm zone-load overhead vs RomFS: `+0.2 s` to `+1.9 s` (`Zone_Theatre` 22 MB matches RomFS at `2.94 s` vs `2.62–3.00 s`).

### Per-Zone Dual-Eye 3D Performance & SDMC vs RomFS Load Times (`slider3d=1.00`, `depthScale=2.0`)

| Zone | Frames | `dt p50` (ms) | `dt p95` (ms) | `cpu95` (ms) | `gpu95` (ms) | `cmdMax` | RomFS Load (ms) | SDMC Warm Load (ms) | SDMC Cold Load (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `ZONE_Dungeon` | 9,705 | 16.7 | 17.5 | 6.3 | 11.0 | 5.7% | 976–1567 | 2048–2311 | 4092 |
| `ZONE_LowerCastle` | 251 | 17.3 | 27.9 | 8.4 | 11.9 | 6.4% | 1886–2064 | 3211 | 5099 |
| `ZONE_Exterior` | 592 | 19.8 | 27.5 | 8.6 | 14.3 | 7.6% | 1162–1229 | 1924 | 2100 |
| `Zone_Library` | 265 | 17.9 | 24.3 | 6.4 | 13.7 | 4.2% | 862–928 | 1167 | 1992 |
| `Zone_Caves` | 318 | 16.7 | 17.5 | 5.9 | 11.0 | 3.4% | 2425–2450 | 4329 | 4161 |
| `Zone_Theatre` | 328 | 17.8 | **28.3** | 9.2 | 13.2 | 6.9% | 2619–2999 | 2938 | 3250 |
| `Zone_Tower` | 268 | 16.9 | 23.0 | 7.6 | 11.0 | 5.5% | 1160–1254 | 1613 | 1920 |
| `Zone_Upper` | 297 | 16.9 | 20.8 | 7.8 | 10.8 | 5.7% | 1390–1649 | 2624 | 2880 |
| `Zone_PrincessChambers` | 7,044 | 16.7 | 17.4 | 6.5 | 6.3 | 3.5% | 436–470 | 1061 | 1186 |
