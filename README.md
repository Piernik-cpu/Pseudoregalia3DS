# Pseudoregalia 3DS

This is an entirely vibecoded (unfortunately) project aiming to port the Steam version of *Pseudoregalia* to the Nintendo 3DS. I think the game suits the system, so I started using [Google Antigravity](https://antigravity.google) for fun to see if the game would've worked on the 3DS.

> **Notice — No Game Files Included / Early Alpha (WIP)**
> This repository and its GitHub Releases contain **only** clean-room engine source code, zero-copyright executables (`.cia` / `.3dsx`), and offline asset-conversion tools. **No copyrighted game files, textures, models, maps, dialogue, notes, or audio from *Pseudoregalia* are included or distributed.** To play, you must supply your own legally owned Steam copy of *Pseudoregalia* by [rittzler](https://rittz.itch.io/).
>
> This is an **unofficial, early alpha work-in-progress port** — not a definitive release. Expect differences from the PC original, bugs, and possible save-format changes in future updates.

---

## Quick Install (Early Alpha Pre-Release — No Compiler Needed!)

Prebuilt zero-copyright binaries are published on the [**v0.1.0-alpha.2 Pre-Release**](https://github.com/Piernik-cpu/Pseudoregalia3DS/releases/tag/v0.1.0-alpha.2) page:

1. **Install the clean `~0.6 MB` app on your 3DS** (zero copyrighted game files inside — RomFS contains only `version.txt`):
   - **FBI QR Code:** Open **FBI → Remote Install → Scan QR Code** and scan `Pseudoregalia3DS_FBI_QR.png` from the release page, **or**
   - Download `Pseudoregalia3DS.cia` (install with [FBI](https://github.com/Steveice10/FBI)) or `Pseudoregalia3DS.3dsx` (copy to `sdmc:/3ds/Pseudoregalia3DS/`).
2. **Build your external SD asset pack on PC** (zero devkitPro, Docker, FFmpeg, or Python required):
   - **Windows x64:** Download & extract `Pseudoregalia3DS-AssetBuilder-win64.zip`, then double-click `BUILD_ASSETS.bat` (auto-detects Steam) or drag-and-drop your `pseudoregalia-Windows.pak` / `Pseudoregalia` folder onto it.
   - **Linux x64:** Download & extract `Pseudoregalia3DS-AssetBuilder-linux-x64.tar.gz`, then run `./build_assets.sh` (or pass `--pak /path/to/pseudoregalia-Windows.pak`).
   - *Note:* The Windows Asset Builder is verified via CI `--self-test` on `windows-latest`; feedback from physical Windows PCs is welcome!
3. **Copy assets to your 3DS SD card:**
   - Copy the generated `output/3ds/Pseudoregalia3DS/assets` folder to `sdmc:/3ds/Pseudoregalia3DS/assets/` (existing `*.sav` files are never touched). *(Tip: copying the ~116 MB `assets` folder via a PC SD card reader takes ~5 seconds, vs ~25–30 minutes over Old 3DS Wi-Fi FTP.)*
   - Ensure DSP firmware is dumped at `sdmc:/3ds/dspfirm.cdc` (**Luma3DS:** `L + D-Pad Down + SELECT` → *Miscellaneous options...* → *Dump DSP firmware*).
   - If you launch the app before copying assets, the built-in **Setup Required** screen tells you exactly what is missing/outdated and lets you press **`[A] Rescan SD Card`** live!

---

## Current Status & Known Limitations

### What Works
- **Target Hardware:** Native C++17 / PICA200 (`citro3d` / `citro2d`) engine targeting the **Old Nintendo 3DS / Old 3DS XL / Old 2DS** (64 MB mode, 268 MHz ARM11).
- **Performance:** In automated real-hardware sweeps on an Old 3DS XL (Luma3DS) running from external SDMC assets, all 9 zones ran at **30–60 FPS** (`p95 frame time <= 28.3 ms`, zero frames `>= 33.3 ms` over 31,974 frames) even with full dual-eye **Stereoscopic 3D** enabled (see [docs/o3ds_hw_test_report.md](docs/o3ds_hw_test_report.md) and [docs/verification_report.md](docs/verification_report.md)).
- **World & Progression:** All 9 zones (*Dilapidated Dungeon*, *Castle Sansa*, *Empty Bailey*, *Listless Library*, *The Underbelly*, *Twilight Theatre*, *Tower Remains*, *Sansa Keep*, and *The Great Door*), both bosses (*Strong Eyes* and *The Princess*), 8 regular enemy archetypes, Goatling NPCs, 18 upgrades, 12 outfits (*Big Pants* through the *"Give Sybil Pants"* toggle), 5 Major Keys, Small Keys, Time Trials, 21 lore notes, Ending, and Credits.
- **Movement & Combat:** Core platforming and tech (*Slide*, *Solar Wind* long-jump, *Sunsetter* plunge & high flip, *Sun Greaves* multi wall-kick, *Cling Gem* wall-ride, ledge grab, pole climbing, *Dream Breaker* 3-hit combo, *Strikebreak*, *Soul Cutter*, *Focus Heal*, Lock-On, and First-Person view).
- **Audio:** 11 BGM tracks and 75 SFX cues converted to 4-bit Nintendo DSP-ADPCM (`.p3adpcm`) via `ndsp`.
- **External SD Assets & Native Setup Screen:** Loads converted game assets from `sdmc:/3ds/Pseudoregalia3DS/assets/` with `manifest.bin` (`P3AM v1` CRC32 & version check). If assets are missing, incomplete, or outdated, boots into a clean-room dual-screen **Setup Required** screen using the 3DS built-in system font (`[A] Rescan SD`, DSP firmware check, `[START/B] Exit`).
- **Clean-Room 3D HOME Menu Banner:** Original procedural animated 3D crystal & archway banner (`pycgfx`, rigid node TRS only), original 48×48 SMDH icon, and original synthesized 2.8s jingle — zero Steam assets.
- **Standalone PC Asset Builder:** Drag-and-drop Windows x64 (`.zip`) and Linux x64 (`.tar.gz`) PyInstaller bundles with built-in C++17 `t3x_enc` (replacing `tex3ds`) and pure-NumPy polyphase audio resampling (replacing `ffmpeg`).
- **Dual-Screen UI & Options:** Bottom-screen **Full Map** (touch pan/zoom/recenter), **Split Map + Touch Camera**, and **Diagnostics**; 3 save slots; adjustable 3D depth, BGM/SFX volume, camera sensitivity, Invert Y, Crisp (`NEAREST`) vs Linear textures, optional Retro 15 Hz animation stepping, Map Reveal Assist, 3 control presets, and a Debug Menu (Sandbox and zone warp) behind a warning.

### Known Limitations (Early Alpha — Not a Definitive Release)
- **Limited manual playthrough testing:** Only the first zone (*Dilapidated Dungeon*) has been manually playtested on hardware so far; later zones have only gone through automated sweeps.
- **New 3DS support is new:** The game uses the faster New 3DS CPU mode and the C-Stick (camera), but this has only been tested in an emulator. `ZL`/`ZR` are not used.
- **Windows Asset Builder field testing:** The Windows x64 Asset Builder passes automated CI `--self-test` checks on `windows-latest`, but has not yet been manually tested on a physical Windows PC.
- **PC parity:** Because this is a clean-room PICA200 reimplementation rather than Unreal Engine 5, some visual effects, lighting, AI details, and physics edge cases differ from the PC version.
- **Save compatibility:** Save data format (`v2`) may change in future alpha updates.

---

## Controls

Three presets are available under **Pause → Options → Control Preset** (`Standard`, `Swap B/Y`, `L-Slide`).

| Input | Standard (Default) | Swap B/Y | L-Slide |
| :--- | :--- | :--- | :--- |
| **Circle Pad** | Move Sybil | Move Sybil | Move Sybil |
| **D-Pad** | Orbit camera / Menu navigation | Orbit camera / Menu navigation | Orbit camera / Menu navigation |
| **C-Stick** (New 3DS) | Orbit camera | Orbit camera | Orbit camera |
| **B** | Jump / Wall-Kick / High Flip | Attack / Hold: Strikebreak | Jump / Wall-Kick / High Flip |
| **Y** | Attack / Hold: Strikebreak | Jump / Wall-Kick / High Flip | Attack / Hold: Strikebreak |
| **R** | Slide / Crouch / Plunge / Wall-Ride | Slide / Crouch / Plunge / Wall-Ride | Tap: Recenter / Hold: Lock-On |
| **L** | Tap: Recenter / Hold: Lock-On | Tap: Recenter / Hold: Lock-On | Slide / Crouch / Plunge / Wall-Ride |
| **X** | Soul Cutter (weapon throw) | Soul Cutter (weapon throw) | Soul Cutter (weapon throw) |
| **A** | Interact / Talk / Hold: Focus Heal | Interact / Talk / Hold: Focus Heal | Interact / Talk / Hold: Focus Heal |
| **SELECT** | Cycle Bottom Screen mode | Cycle Bottom Screen mode | Cycle Bottom Screen mode |
| **Lock + SELECT** | Toggle First-Person view | Toggle First-Person view | Toggle First-Person view |
| **START** | Pause Menu (`L`/`R` switches tabs) | Pause Menu (`L`/`R` switches tabs) | Pause Menu (`L`/`R` switches tabs) |
| **START + SELECT** | Exit to HOME Menu / HBL | Exit to HOME Menu / HBL | Exit to HOME Menu / HBL |

### Bottom Screen Touch Controls
- **Bottom Bar Tabs:** Tap to switch directly between **Full Map**, **Split Map + Touch Camera**, and **Diagnostics**.
- **Full Map:** Drag to pan; tap `+`, `-`, or `C` to zoom in/out and recenter.
- **Split Map + Camera:** Drag on the right half of the touch screen to orbit the camera.
- **Menus:** Tap tabs, save slots, upgrades, or dialog popups directly. In **Pause → Attire**, press **X** to toggle *"Give Sybil Pants"*.

---

## Building from Source

### Prerequisites
1. **A legally owned Steam copy of *Pseudoregalia*** (specifically `pseudoregalia/Content/Paks/pseudoregalia-Windows.pak`).
2. **3DS Toolchain (one of the following):**
   - **Podman** or **Docker** (automatically pulls `docker.io/devkitpro/devkitarm:latest`), **or**
   - Native **[devkitPro](https://devkitpro.org/)** with the `3ds-dev` group installed (`devkitARM`, `libctru`, `citro3d`, `citro2d`, `picasso`, `tex3ds`, `3dsxtool`).
3. **Host Tools (Linux `x86_64`):**
   - `python3` with [NumPy](https://numpy.org/), [Pillow](https://python-pillow.org/), and [`gltflib`](https://pypi.org/project/gltflib/) (`pip install -r requirements.txt gltflib` for the clean-room 3D banner)
   - `gcc`, `g++`, `make`, `git` (no `ffmpeg` required — `convert_audio.py` uses pure-NumPy polyphase resampling)
   - [`vgmstream-cli`](https://github.com/vgmstream/vgmstream) (for decoding UE5 BinkAudio 2.0 / UEBA streams) in `PATH` or `tools/bin/`
   - [`bannertool`](https://github.com/Epicpkmn11/bannertool) (for SMDH icon & Home Menu banner) in `PATH` or `tools/bin/`
   - [`makerom` and `ctrtool`](https://github.com/3DSGuy/Project_CTR) (required only for building/verifying `.cia`; optional for `.3dsx`)

> *Note:* [`ooz`](https://github.com/powzix/ooz) (Oodle Kraken decompressor), `t3x_enc` (clean-room Tex3DS encoder), and `dspadpcm_enc` (clean-room 4-bit DSP-ADPCM encoder) are compiled automatically during the build. `make banner` clones pinned [`pycgfx`](https://github.com/skyfloogle/pycgfx) and generates zero-copyright banner/icon/jingle assets.

### Build Steps

1. **Clone the repository and install Python dependencies:**
   ```bash
   git clone https://github.com/Piernik-cpu/Pseudoregalia3DS.git
   cd Pseudoregalia3DS
   pip install -r requirements.txt
   ```

2. **Check host tool prerequisites:**
   ```bash
   make check-deps
   ```

3. **Extract your legal Steam `.pak` file:**
   ```bash
   make extract PAK="/path/to/Steam/steamapps/common/Pseudoregalia/pseudoregalia/Content/Paks/pseudoregalia-Windows.pak"
   ```
   *(You can also set the `PSEUDOREGALIA_PAK` environment variable or let `tools/pak_extract.py` auto-detect default Steam paths.)*

4. **Convert assets for Nintendo 3DS:**
   ```bash
   make assets
   ```
   This converts world geometry (with 12-bin SAH collision BVHs), skeletal meshes & animations, props, textures (`t3x_enc`), minimaps, UI/fonts, lore notes, dialogue, BGM/SFX (`.p3adpcm`), and `manifest.bin` into `build/romfs/`. Copy `build/romfs/` (excluding `version.txt`) to `sdmc:/3ds/Pseudoregalia3DS/assets/` — or pass `EMBED_ROMFS=1` below to bundle them into RomFS for local dev testing.

5. **Compile the 3DS executable:**
   ```bash
   # Generate clean-room 3D banner, icon & jingle (zero Steam files)
   make banner

   # Build clean zero-copyright .cia & .3dsx (RomFS contains ONLY version.txt)
   make cia

   # Optional developer build with assets embedded in RomFS:
   make cia EMBED_ROMFS=1

   # Or build .3dsx only (does not require makerom):
   make 3dsx

   # Optional: verify CIA signature/hashes with ctrtool
   make verify
   ```

---

## Installation & Running on Nintendo 3DS

### Requirements
- A Nintendo 3DS / 2DS family console with Custom Firmware (e.g., [Luma3DS](https://github.com/LumaTeam/Luma3DS)).
- **Dumped DSP firmware (`sdmc:/3ds/dspfirm.cdc`)** — required for music and sound effects.
  - On Luma3DS, open the Rosalina menu (`L + D-Pad Down + SELECT`) → **Miscellaneous options...** → **Dump DSP firmware**, or run [DSP1](https://github.com/zoogie/DSP1).

### Installing
- **CIA (HOME Menu):** Copy `dist/Pseudoregalia3DS.cia` to your SD card and install it with [FBI](https://github.com/Steveice10/FBI).
  - Save data is stored in the title's internal `ARCHIVE_SAVEDATA` (Title ID `000400000F5E0D00`).
- **3DSX (Homebrew Launcher):** Copy `build/Pseudoregalia3DS.3dsx` to `sdmc:/3ds/Pseudoregalia3DS/Pseudoregalia3DS.3dsx` and launch via the Homebrew Launcher.
  - Save data (`settings.sav`, `slot0.sav`–`slot2.sav`): the CIA uses its own SaveData archive and falls back to `sdmc:/3ds/Pseudoregalia3DS/`; the 3DSX always saves in `sdmc:/3ds/Pseudoregalia3DS/`.

### Optional Debug & Telemetry Flags
Hardware telemetry logging and the local Wi-Fi debug server are **disabled by default**. To enable them on real hardware, create an empty marker file on your SD card:
- `sdmc:/3ds/Pseudoregalia3DS/enable_hw_log` — writes session logs and frame metrics to `sdmc:/3ds/Pseudoregalia3DS/logs/`.
- `sdmc:/3ds/Pseudoregalia3DS/enable_remote_test` — starts the local TCP (`:5678`) remote control/screenshot server used by `tools/o3ds_ctl.py`.

---

## Technical Overview & Documentation

- **Graphics:** Custom PICA200 vertex shaders (`src/shaders/*.v.pica`), frustum + fog-range + stereo triangle-budget culling, GPU command buffer overflow guard, and a zero-fragmentation `ZoneArena` allocator sized for 64 MB Old 3DS memory.
- **Custom Binary Formats:** `.p3z` (chunked static world geometry + 12-bin SAH collision BVH + actor tables), `.p3sk` / `.p3an` (skinned skeletal meshes & compressed keyframe tracks), `.p3sm` (dynamic prop meshes), `.p3mp` (room-local + affine minimap projection metadata), and `.p3adpcm` (hardware Nintendo DSP-ADPCM with per-file LPC predictors).
- **Documentation in `docs/`:**
  - [docs/asset_audit.md](docs/asset_audit.md) — technical asset budget & conversion strategy overview.
  - [docs/verification_report.md](docs/verification_report.md) — automated regression gates & [Azahar](https://github.com/azahar-emu/azahar) Old 3DS CIA verification results.
  - [docs/o3ds_hw_test_report.md](docs/o3ds_hw_test_report.md) — real Old 3DS XL hardware benchmark & fix verification report.

---

## Contributing & Feedback

I only tested the first zone of the game and I will gladly accept any help for testing and actual coding (since I'm not that good). Also I don't know how the game runs on New 3DS, because I don't have one, but I would like to see this port optimized for New 3DS performance and controls.

Feel free to open an issue for bugs, compatibility reports (especially on New 3DS / New 2DS XL or later zones), or submit a pull request!

---

## Credits & Acknowledgements

### Original Game & Soundtrack
- **Thanks to [rittzler](https://rittz.itch.io/) for the phenomenal game — please buy it!**
  - Buy *Pseudoregalia* on [Steam](https://store.steampowered.com/app/2365810/Pseudoregalia/) · [itch.io](https://rittz.itch.io/pseudoregalia) · [Humble Store](https://www.humblebundle.com/store/pseudoregalia)
- **Thanks to [potatoTeto](https://potatoteto.bandcamp.com/), [still crisp](https://soundcloud.com/stillcrisp), and [pluswplus (+w+)](https://plusw.bandcamp.com/) ([SoundCloud](https://soundcloud.com/pluswplus)) for the incredible soundtrack** *(my favourite track is Delirious Acting, gotta love the sax)*.
  - Buy the *Pseudoregalia Original Soundtrack*:
    - Digital: [Steam](https://store.steampowered.com/app/2528500/Pseudoregalia_Original_Soundtrack/) · [Bandcamp](https://potatoteto.bandcamp.com/album/pseudoregalia-ost)
    - Official 2xLP Vinyl: [Very Ok Vinyl](https://www.veryokvinyl.com/products/pseudoregalia) · [Materia Store (US)](https://materia.store/products/pseudoregalia-original-game-soundtrack-potatoteto-2xlp-vinyl-record) · [Black Screen Records (EU)](https://blackscreenrecords.com/products/pseudoregalia-original-soundtrack-2xlp)

### Tools, Libraries & Ecosystem
- **AI Development:** Built with [Google Antigravity](https://antigravity.google) (powered by Google Gemini).
- **3DS Toolchain & Libraries:** [devkitPro](https://devkitpro.org/) — [`libctru`](https://github.com/devkitPro/libctru), [`citro3d`](https://github.com/devkitPro/citro3d), [`citro2d`](https://github.com/devkitPro/citro2d), [`picasso`](https://github.com/devkitPro/picasso), [`tex3ds`](https://github.com/devkitPro/tex3ds), [`3dstools`](https://github.com/devkitPro/3dstools) (`3dsxtool`), and [`general-tools`](https://github.com/devkitPro/general-tools) (`bin2s`).
- **Asset Conversion, Banner & Packaging Tools:** [`pycgfx`](https://github.com/skyfloogle/pycgfx), [`gltflib`](https://pypi.org/project/gltflib/), [`vgmstream`](https://github.com/vgmstream/vgmstream), [`ooz`](https://github.com/powzix/ooz), [`bannertool`](https://github.com/Epicpkmn11/bannertool), [`Project_CTR`](https://github.com/3DSGuy/Project_CTR) (`makerom` & `ctrtool`), [NumPy](https://numpy.org/), [Pillow](https://python-pillow.org/), and [PyInstaller](https://pyinstaller.org/).
- **3DS Homebrew & Testing Ecosystem:** [Luma3DS](https://github.com/LumaTeam/Luma3DS), [FBI](https://github.com/Steveice10/FBI), [DSP1](https://github.com/zoogie/DSP1), and [Azahar](https://github.com/azahar-emu/azahar).

---

## Legal Disclaimer & License

### Disclaimer
- This project is an independent, non-commercial, unofficial fan port created for fun and educational purposes.
- It is **not affiliated with, endorsed by, sponsored by, or connected to rittzler, potatoTeto, still crisp, pluswplus, or Nintendo**.
- *Pseudoregalia*, its characters, levels, artwork, story, and music are the sole property of their respective copyright holders. Nintendo 3DS is a trademark of Nintendo Co., Ltd.
- **No copyrighted game assets or proprietary binaries are included in this repository.** Users must provide their own legally purchased copy of *Pseudoregalia*.
- **Takedown Policy:** If rittzler, any of the soundtrack composers, Nintendo, or any other rights holder objects to this project or requests its removal, this repository will be taken down immediately upon notice.

### License
All original engine code, shaders, and build/conversion scripts written for this repository are **100% open source** under the **[MIT License](LICENSE)** — you are free to use, modify, fork, redistribute, and build upon the code however you wish (with no warranty of any kind).
