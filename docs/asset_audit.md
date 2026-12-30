# Pseudoregalia 3DS — Asset & Blueprint Audit (Milestone 0)

## 1. Verified Toolchain & Source Archive
```text
arm-none-eabi-gcc (devkitARM) 16.1.0
picasso 2.7.2 - Built on Jan 23 2024 22:24:03
tex3ds v2.3.0
CTR MAKEROM v0.19.0 (C) 3DSGuy
Built: 20:08:43 Dec 26 2026
CTRTool v1.3.0 (C) jakcron
Built: 20:10:11 Dec 26 2026
bannertool v1.2.3
```
- **Pak Archive:** `pseudoregalia-Windows.pak` (Pak v11, unencrypted index, 7,005 entries: 4,240 Oodle Kraken + 2,765 raw, 2,879.06 MiB extracted cleanly).
- **Scanned `.uasset`s:** 1798 packages.

## 2. Map & Geometry Budget Audit (All 12 Maps)
| Map | Exports | StaticMesh Instances | Unique Meshes | Est. Triangles | Lights | Transitions | Save/Chairs | Upgrades |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `EndScreen` | 13 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `TitleScreen` | 19 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `ZONE_Dungeon` | 2796 | 713 | 55 | 54,638 | 0 | 3 | 3 | 4 |
| `ZONE_Exterior` | 1316 | 419 | 65 | 28,271 | 0 | 4 | 1 | 3 |
| `ZONE_LowerCastle` | 4197 | 767 | 121 | 86,000 | 0 | 8 | 8 | 7 |
| `Zone_Caves` | 3723 | 365 | 62 | 96,009 | 0 | 3 | 5 | 4 |
| `Zone_Library` | 1679 | 407 | 30 | 32,211 | 0 | 1 | 5 | 3 |
| `Zone_PrincessChambers` | 295 | 22 | 8 | 1,412 | 0 | 1 | 0 | 0 |
| `Zone_Theatre` | 5139 | 1044 | 91 | 204,261 | 0 | 5 | 7 | 4 |
| `Zone_Tower` | 853 | 190 | 41 | 74,458 | 0 | 2 | 1 | 2 |
| `Zone_Upper` | 2457 | 428 | 59 | 57,786 | 0 | 5 | 5 | 4 |

## 3. Texture Audit
- **Total `Texture2D` assets:** 328
- **Formats:** `PF_B8G8R8A8`: 263, `PF_DXT5`: 34, `PF_DXT1`: 28, `PF_G8`: 2, `PF_BC7`: 1
- **Top Resolutions:** `64x64`: 70, `32x32`: 45, `2574x2132`: 37, `1830x1527`: 31, `1683x1520`: 25, `1429x1565`: 25, `2171x1694`: 23, `128x128`: 16, `833x1157`: 11, `256x256`: 5
- **o3DS Strategy:** Resize world/character textures > 256×256 to ≤ 256×256 (128×128 for standard props), convert to Morton-swizzled `ETC1` (4 bpp) / `ETC1A4` (8 bpp) via `tex3ds`, keeping UI/font atlases `RGBA5551`.

## 4. Skeletal Meshes & Animations
- **Total `Skeleton` assets:** 15
- **Total `SkeletalMesh` assets:** 28 (19 exceed 20 bones and **must** be split into submesh bone-palette batches offline)
- **Total `AnimSequence` assets:** 106

| SkeletalMesh | Skeleton | Bones |
|---|---|---:|
| `Meshes/Characters/dreamLady.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/dreamLady_Min.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/dreamLady_full.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/dreamLady_pants.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/dreamLady_pantsClass.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/dreamLady_pro.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_outfit_Flower.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_outfit_Jam.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_outfit_knight.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_outfit_nun.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_outfit_shoujo.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_outfit_sweater.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Characters/sybil_spiritForm.uasset` | `dreamLady_Skeleton` | 75 |
| `Meshes/Skeletal/psuedoPrincess.uasset` | `psuedoPrincess_Skeleton` | 68 |
| `Meshes/Skeletal/enemy_Keeper.uasset` | `enemy_Statue_Skeleton` | 48 |
| `Meshes/Skeletal/enemy_Statue.uasset` | `enemy_Statue_Skeleton` | 48 |
| `Meshes/Characters/goatling.uasset` | `goatling_Skeleton` | 35 |
| `Meshes/Skeletal/enemy_ward.uasset` | `enemy_ward_Skeleton` | 24 |
| `Meshes/Skeletal/enemy_dullahanMaid.uasset` | `enemy_dullahanMaid_Skeleton` | 21 |
| `Meshes/Skeletal/enemy_Horn.uasset` | `enemy_Horn_Skeleton` | 12 |

## 5. Audio Audit
- **Total `SoundWave` assets:** 161 (11 Music, 150 SFX)
- **Total Audio Duration:** 1462.1s (24.4 min)
- **Codecs:** `BinkAudio`: 161
- **o3DS Strategy:** Decode BinkAudio (`ABEU`) offline to PCM, resample (BGM 24 kHz, SFX 16–22 kHz), encode to Nintendo DSP-ADPCM.

## 6. Extracted Player Physics & Gameplay Constants (`BP_PlayerGoatMain` CDO)
- `runSpeed`: `550.0` | `sprintSpeed`: `850.0` | `bunnyhopJumpCap`: `1700.0`
- `longJumpForwardPower`: `1100.0` | `longJumpGravScale`: `0.800000011920929` | `highJumpVel`: `1275.0`
- `doubleJumpLiftStrength`: `500.0` | `defaultGrav`: `2.0` | `default Air Control`: `0.8999999761581421`
- `coyoteTimeWindow`: `0.12`s | `jumpBufferWindow`: `0.11999999731779099`s | `backjumpWindow`: `0.10000000149011612`s
- `slideDuration`: `0.6`s | `slideIframeWindow`: `0.12`s | `wallRunClingLimit`: `5`
- `lightAttackDamage`: `15.0` | `heavyAttackDamage`: `50.0` | `projectileFullDamage`: `45.0`
- `currentPower`: `20.0` | `maxPower`: `30.0` | `healAmountPerDing`: `10.0`

All extracted DataTables, curves, enums, and CDO JSONs are stored locally in `build/extracted_logic/` (generated during `make extract`).
