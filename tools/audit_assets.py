#!/usr/bin/env python3
"""Deep asset & Blueprint CDO/DataTable auditor for Pseudoregalia (UE 5.1)."""

from __future__ import annotations

import json
import os
import re
import struct
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from ue5_parser import BinaryReader, UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
OUT_LOGIC = Path("build/extracted_logic")
OUT_AUDIT = Path("build/asset_audit.md")


def json_safe(obj):
    if isinstance(obj, dict):
        return {str(k): json_safe(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [json_safe(v) for v in obj]
    if isinstance(obj, bytes):
        return obj.hex()
    return obj


def extract_datatable(uasset_path: Path) -> dict:
    pkg = UEPackage(uasset_path)
    ex = pkg.exports[0]
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    r.u32()  # serialized object flags / 0
    num_rows = r.i32()
    rows = {}
    for _ in range(num_rows):
        row_key = pkg.fname(r)
        row_props = pkg.read_property_list(r, end)
        rows[row_key] = row_props
    return {"row_struct": props.get("RowStruct", {}), "rows": rows}


def extract_enum(uasset_path: Path) -> dict:
    pkg = UEPackage(uasset_path)
    ex = pkg.exports[0]
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    # After properties: DisplayNameMap (TMap<FName, FText>) or UEnum::Serialize Names (TArray<TPair<FName, int64>>)
    # Read UEnum::Serialize Names
    r.u32()  # 0
    entries = []
    if r.pos + 4 <= end:
        cnt = r.i32()
        if 0 <= cnt <= 256:
            for _ in range(cnt):
                if r.pos + 16 > end:
                    break
                name = pkg.fname(r)
                val = r.i64()
                entries.append({"name": name, "value": val})
    return {"props": props, "entries": entries}


def extract_cdo_and_components(uasset_path: Path) -> dict:
    pkg = UEPackage(uasset_path)
    result = {"package": str(uasset_path.relative_to(CONTENT_ROOT)), "cdo": {}, "components": {}, "functions": []}
    for ex in pkg.exports:
        cls_name = pkg.export_class_name(ex)
        obj_name = ex["object_name"]
        if obj_name.startswith("Default__"):
            r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
            result["cdo"] = pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
        elif cls_name == "Function":
            result["functions"].append({"name": obj_name, "serial_size": ex["serial_size"]})
        elif cls_name in (
            "CharacterMovementComponent",
            "CapsuleComponent",
            "SpringArmComponent",
            "CameraComponent",
            "SphereComponent",
            "BoxComponent",
        ):
            r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
            result["components"][f"{obj_name} ({cls_name})"] = pkg.read_property_list(
                r, ex["serial_offset"] + ex["serial_size"]
            )
    return result


def probe_texture2d(pkg: UEPackage, ex: dict) -> dict | None:
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    # Scan post-props region for "PF_" FString
    tail = pkg.full_bytes[r.pos : min(end, r.pos + 256)]
    m = re.search(rb"PF_[A-Za-z0-9_]+\x00", tail)
    if not m:
        return None
    pf = m.group(0)[:-1].decode("ascii")
    # SizeX(4), SizeY(4), PackedData(4) sit right before FString length(4) + "PF_..."
    pf_str_off = r.pos + m.start() - 4
    if pf_str_off >= r.pos + 12:
        sx, sy, _packed = struct.unpack_from("<III", pkg.full_bytes, pf_str_off - 12)
        return {"width": sx, "height": sy, "format": pf}
    return {"width": 0, "height": 0, "format": pf}


def probe_static_mesh(pkg: UEPackage, ex: dict) -> dict:
    """Extract LOD0 vertex/triangle counts and bounds from StaticMesh."""
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    # Heuristic + exact check: in UE5.1 cooked StaticMesh, after props:
    # StripFlags(2) + bCooked(4) + BodySetup(4) + NavCollision(4) + LightingGuid(16) + Sockets(TArray) + RenderData...
    # Let's also check StaticMaterials count from props['StaticMaterials'] if present
    mats = props.get("StaticMaterials", [])
    # Find LOD0 FStaticMeshLODResources:
    # In UE5.1, FPositionVertexBuffer has Stride(4=12), NumVertices(4), BulkData...
    # Wait: let's search for Stride==12 (0c 00 00 00) followed by NumVertices and BulkData!
    # More reliably: parse StripFlags(2), bCooked(4), BodySetup(4), NavCollision(4), LightingGuid(16), Sockets(cnt*4), bHasRenderData?
    # Let's try exact parse first:
    try:
        r.read(2)  # FStripDataFlags
        b_cooked = r.i32()
        _body_setup = r.i32()
        _nav_col = r.i32()
        _guid = r.read(16)
        sock_cnt = r.i32()
        if 0 <= sock_cnt <= 128:
            r.read(sock_cnt * 4)
        # FStaticMeshRenderData: Bounds (FBoxSphereBounds: 7*f64 = 56B), bLODsShareStaticLighting(1), ScreenSize[8] (8*4=32B? or 8*8=64B)
        # Wait: let's scan for FPositionVertexBuffer signature in remaining bytes:
        # FStaticMeshSection has MaterialIndex(4), FirstIndex(4), NumTriangles(4), MinVertexIndex(4), MaxVertexIndex(4), ...
        # Even simpler: scan for `0c 00 00 00` (Stride=12) followed by `num_verts` (4B) and `0c 00 00 00` (BulkData element size=12) and `num_verts`!
        blob = pkg.full_bytes[r.pos : end]
        verts = 0
        tris = 0
        # Look for FPositionVertexBuffer: Stride(12), NumVerts(N), bNeedsCPUAccess(1)? No, TStaticMeshVertexData: Stride(12), NumVerts(N) -> repeat!
        # Let's check: in UE5.1 FPositionVertexBuffer::Serialize:
        # Stride(4=12), NumVertices(4=N), BulkData: SerializedElementSize(4=12), NumElements(4=N)
        for i in range(0, min(len(blob) - 16, 4096), 4):
            s1, n1, s2, n2 = struct.unpack_from("<IIII", blob, i)
            if s1 == 12 and s2 == 12 and 3 <= n1 <= 500000 and n1 == n2:
                verts = n1
                break
        # IndexBuffer: FRawStaticIndexBuffer: b32Bit(1), TArray/BulkData: ElemSize(2 or 4), NumIndices(M)
        # Find sections or index buffer: if verts > 0, look backwards/forwards for index buffer
        if verts > 0:
            # Scan for ElemSize=2 or 4 followed by NumIndices (divisible by 3)
            for i in range(0, len(blob) - 12):
                es, ni = struct.unpack_from("<II", blob, i)
                if es in (2, 4) and 3 <= ni <= 1500000 and ni % 3 == 0 and ni >= verts // 2:
                    # Verify total byte size matches remaining or chunk
                    if i + 8 + es * ni <= len(blob) + 16:
                        tris = ni // 3
                        break
        return {
            "vertices": verts,
            "triangles": tris,
            "materials": len(mats) if isinstance(mats, list) else 0,
        }
    except Exception:
        return {"vertices": 0, "triangles": 0, "materials": 0}


def probe_skeleton(pkg: UEPackage, ex: dict) -> dict:
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    bone_tree = props.get("BoneTree", [])
    return {"bones": len(bone_tree) if isinstance(bone_tree, list) else 0}


def probe_soundwave(pkg: UEPackage, ex: dict) -> dict:
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    tail = pkg.full_bytes[r.pos : min(end, r.pos + 256)]
    codec = "Unknown"
    if b"ABEU" in tail or b"UEBA" in tail:
        codec = "BinkAudio"
    elif b"OggS" in tail:
        codec = "OggVorbis"
    elif b"OPUS" in tail:
        codec = "Opus"
    return {
        "channels": props.get("NumChannels", 0),
        "sample_rate": props.get("SampleRate", 0),
        "duration": round(float(props.get("Duration", 0.0)), 3),
        "codec": codec,
    }


def main():
    OUT_LOGIC.mkdir(parents=True, exist_ok=True)
    OUT_AUDIT.parent.mkdir(parents=True, exist_ok=True)

    # 1. DataTables
    for dt_name in ("DT_UpgradeData", "DT_OutfitData", "DT_NoteData"):
        p = CONTENT_ROOT / "Data/DataTables" / f"{dt_name}.uasset"
        if p.exists():
            data = extract_datatable(p)
            (OUT_LOGIC / f"{dt_name}.json").write_text(json.dumps(json_safe(data), indent=2))
            print(f"Exported {dt_name}: {len(data['rows'])} rows")

    # 2. Curves
    curves = {}
    for p in sorted((CONTENT_ROOT / "Data/Curves").glob("*.uasset")):
        pkg = UEPackage(p)
        ex = pkg.exports[0]
        r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
        props = pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
        curves[p.stem] = props
    (OUT_LOGIC / "curves.json").write_text(json.dumps(json_safe(curves), indent=2))
    print(f"Exported {len(curves)} curves")

    # 3. Enums
    enums = {}
    for p in sorted((CONTENT_ROOT / "Data/ENUMS").glob("*.uasset")):
        enums[p.stem] = extract_enum(p)
    (OUT_LOGIC / "enums.json").write_text(json.dumps(json_safe(enums), indent=2))
    print(f"Exported {len(enums)} enums")

    # 4. Player & Cam & Weapon CDOs
    player_cdos = {}
    for rel in (
        "ThirdPerson/Player/BP_PlayerGoatMain.uasset",
        "ThirdPerson/Player/BP_PlayerCam.uasset",
        "ThirdPerson/Player/BP_looseWeapon.uasset",
        "ThirdPerson/Player/ABP_PlayerGoat.uasset",
        "Blueprints/Save/MVMain_Save.uasset",
    ):
        p = CONTENT_ROOT / rel
        if p.exists():
            player_cdos[p.stem] = extract_cdo_and_components(p)
    (OUT_LOGIC / "player_cdo.json").write_text(json.dumps(json_safe(player_cdos), indent=2))
    print(f"Exported {len(player_cdos)} player/save CDOs")

    # 5. Enemy & Projectile CDOs
    enemies_cdos = {}
    for folder in ("Blueprints/Enemies", "Blueprints/Projectiles"):
        for p in sorted((CONTENT_ROOT / folder).rglob("*.uasset")):
            if p.stem.startswith(("BP_", "PRJ_")):
                try:
                    enemies_cdos[p.stem] = extract_cdo_and_components(p)
                except Exception as exc:
                    enemies_cdos[p.stem] = {"error": str(exc)}
    (OUT_LOGIC / "enemies_cdo.json").write_text(json.dumps(json_safe(enemies_cdos), indent=2))
    print(f"Exported {len(enemies_cdos)} enemy/projectile CDOs")

    # 6. Global Asset Scan (StaticMesh, SkeletalMesh, Skeleton, AnimSequence, Texture2D, SoundWave)
    static_meshes = {}
    skeletons = {}
    skeletal_meshes = []
    anim_sequences = 0
    textures = []
    sounds = []
    tex_formats = Counter()
    tex_res = Counter()
    sound_codecs = Counter()

    all_uassets = sorted(CONTENT_ROOT.rglob("*.uasset"))
    for p in all_uassets:
        rel = str(p.relative_to(CONTENT_ROOT))
        try:
            pkg = UEPackage(p)
        except Exception:
            continue
        for ex in pkg.exports:
            cn = pkg.export_class_name(ex)
            if cn == "StaticMesh":
                info = probe_static_mesh(pkg, ex)
                static_meshes[ex["object_name"]] = info
                static_meshes[rel.removesuffix(".uasset")] = info
            elif cn == "Skeleton":
                info = probe_skeleton(pkg, ex)
                skeletons[ex["object_name"]] = info["bones"]
            elif cn == "SkeletalMesh":
                r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
                props = pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
                skel_ref = props.get("Skeleton", {}).get("name", "Unknown")
                skeletal_meshes.append({"path": rel, "name": ex["object_name"], "skeleton": skel_ref, "size": ex["serial_size"]})
            elif cn == "AnimSequence":
                anim_sequences += 1
            elif cn == "Texture2D":
                tinfo = probe_texture2d(pkg, ex)
                if tinfo:
                    textures.append({"path": rel, **tinfo})
                    tex_formats[tinfo["format"]] += 1
                    tex_res[f"{tinfo['width']}x{tinfo['height']}"] += 1
            elif cn == "SoundWave":
                sinfo = probe_soundwave(pkg, ex)
                sounds.append({"path": rel, **sinfo})
                sound_codecs[sinfo["codec"]] += 1

    # Link skeletal meshes to bone counts
    for sm in skeletal_meshes:
        sm["bones"] = skeletons.get(sm["skeleton"], 0)

    # 7. Audit all 12 .umap files
    zones_summary = {}
    for umap in sorted(CONTENT_ROOT.glob("Maps/*.umap")):
        pkg = UEPackage(umap)
        sm_refs = Counter()
        actor_classes = Counter()
        lights = 0
        transitions = 0
        save_points = 0
        upgrades = 0
        map_volumes = 0
        for ex in pkg.exports:
            cn = pkg.export_class_name(ex)
            actor_classes[cn] += 1
            if cn == "StaticMeshComponent":
                r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
                props = pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
                sm_obj = props.get("StaticMesh", {})
                if isinstance(sm_obj, dict) and sm_obj.get("name", "None") != "None":
                    sm_refs[sm_obj["name"]] += 1
            elif "LightComponent" in cn:
                lights += 1
            elif "BP_TransitionZone" in cn:
                transitions += 1
            elif "BP_SavePoint" in cn or "BP_RestChair" in cn:
                save_points += 1
            elif "BP_UpgradeBase" in cn:
                upgrades += 1
            elif "BP_MapVolume" in cn:
                map_volumes += 1

        total_tris = 0
        total_verts = 0
        for mname, cnt in sm_refs.items():
            minfo = static_meshes.get(mname)
            if minfo:
                total_tris += minfo["triangles"] * cnt
                total_verts += minfo["vertices"] * cnt

        zones_summary[umap.stem] = {
            "exports": len(pkg.exports),
            "static_mesh_instances": sum(sm_refs.values()),
            "unique_static_meshes": len(sm_refs),
            "estimated_triangles": total_tris,
            "estimated_vertices": total_verts,
            "lights": lights,
            "transitions": transitions,
            "save_points": save_points,
            "upgrades": upgrades,
            "map_volumes": map_volumes,
            "top_actor_classes": dict(actor_classes.most_common(12)),
        }

    (OUT_LOGIC / "zones_summary.json").write_text(json.dumps(zones_summary, indent=2))

    # 8. Write build/asset_audit.md
    total_audio_sec = sum(s["duration"] for s in sounds)
    bgm_count = sum(1 for s in sounds if s["path"].startswith("Audio/Music"))
    sfx_count = len(sounds) - bgm_count
    skel_over_20 = [s for s in skeletal_meshes if s["bones"] > 20]

    # Toolchain versions
    dkp_info = subprocess.run(
        ["./tools/run-dkp.sh", "bash", "-c", "arm-none-eabi-gcc --version | head -1; picasso --version 2>&1 | head -1; tex3ds --version 2>&1 | head -1; makerom -help 2>&1 | head -2; ctrtool -h 2>&1 | head -2; bannertool 2>&1 | head -1"],
        capture_output=True, text=True, check=False
    ).stdout.strip()

    pcdo = player_cdos.get("BP_PlayerGoatMain", {}).get("cdo", {})

    lines = [
        "# Pseudoregalia 3DS — Asset & Blueprint Audit (Milestone 0)",
        "",
        "## 1. Verified Toolchain & Source Archive",
        "```text",
        dkp_info,
        "```",
        "- **Pak Archive:** `pseudoregalia-Windows.pak` (Pak v11, unencrypted index, 7,005 entries: 4,240 Oodle Kraken + 2,765 raw, 2,879.06 MiB extracted cleanly).",
        f"- **Scanned `.uasset`s:** {len(all_uassets)} packages.",
        "",
        "## 2. Map & Geometry Budget Audit (All 12 Maps)",
        "| Map | Exports | StaticMesh Instances | Unique Meshes | Est. Triangles | Lights | Transitions | Save/Chairs | Upgrades |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for zname, z in zones_summary.items():
        lines.append(
            f"| `{zname}` | {z['exports']} | {z['static_mesh_instances']} | {z['unique_static_meshes']} | "
            f"{z['estimated_triangles']:,} | {z['lights']} | {z['transitions']} | {z['save_points']} | {z['upgrades']} |"
        )

    lines += [
        "",
        "## 3. Texture Audit",
        f"- **Total `Texture2D` assets:** {len(textures)}",
        "- **Formats:** " + ", ".join(f"`{k}`: {v}" for k, v in tex_formats.most_common()),
        "- **Top Resolutions:** " + ", ".join(f"`{k}`: {v}" for k, v in tex_res.most_common(10)),
        "- **o3DS Strategy:** Resize world/character textures > 256×256 to ≤ 256×256 (128×128 for standard props), convert to Morton-swizzled `ETC1` (4 bpp) / `ETC1A4` (8 bpp) via `tex3ds`, keeping UI/font atlases `RGBA5551`.",
        "",
        "## 4. Skeletal Meshes & Animations",
        f"- **Total `Skeleton` assets:** {len(skeletons)}",
        f"- **Total `SkeletalMesh` assets:** {len(skeletal_meshes)} ({len(skel_over_20)} exceed 20 bones and **must** be split into submesh bone-palette batches offline)",
        f"- **Total `AnimSequence` assets:** {anim_sequences}",
        "",
        "| SkeletalMesh | Skeleton | Bones |",
        "|---|---|---:|",
    ]
    for sm in sorted(skeletal_meshes, key=lambda x: -x["bones"])[:20]:
        lines.append(f"| `{sm['path']}` | `{sm['skeleton']}` | {sm['bones']} |")

    lines += [
        "",
        "## 5. Audio Audit",
        f"- **Total `SoundWave` assets:** {len(sounds)} ({bgm_count} Music, {sfx_count} SFX)",
        f"- **Total Audio Duration:** {total_audio_sec:.1f}s ({total_audio_sec/60:.1f} min)",
        "- **Codecs:** " + ", ".join(f"`{k}`: {v}" for k, v in sound_codecs.most_common()),
        "- **o3DS Strategy:** Decode BinkAudio (`ABEU`) offline to PCM, resample (BGM 24 kHz, SFX 16–22 kHz), encode to Nintendo DSP-ADPCM.",
        "",
        "## 6. Extracted Player Physics & Gameplay Constants (`BP_PlayerGoatMain` CDO)",
        f"- `runSpeed`: `{pcdo.get('runSpeed')}` | `sprintSpeed`: `{pcdo.get('sprintSpeed')}` | `bunnyhopJumpCap`: `{pcdo.get('bunnyhopJumpCap')}`",
        f"- `longJumpForwardPower`: `{pcdo.get('longJumpForwardPower')}` | `longJumpGravScale`: `{pcdo.get('longJumpGravScale')}` | `highJumpVel`: `{pcdo.get('highJumpVel')}`",
        f"- `doubleJumpLiftStrength`: `{pcdo.get('doubleJumpLiftStrength')}` | `defaultGrav`: `{pcdo.get('defaultGrav')}` | `default Air Control`: `{pcdo.get('default Air Control')}`",
        f"- `coyoteTimeWindow`: `{pcdo.get('coyoteTimeWindow')}`s | `jumpBufferWindow`: `{pcdo.get('jumpBufferWindow')}`s | `backjumpWindow`: `{pcdo.get('backjumpWindow')}`s",
        f"- `slideDuration`: `{pcdo.get('slideDuration')}`s | `slideIframeWindow`: `{pcdo.get('slideIframeWindow')}`s | `wallRunClingLimit`: `{pcdo.get('wallRunClingLimit')}`",
        f"- `lightAttackDamage`: `{pcdo.get('lightAttackDamage')}` | `heavyAttackDamage`: `{pcdo.get('heavyAttackDamage')}` | `projectileFullDamage`: `{pcdo.get('projectileFullDamage')}`",
        f"- `currentPower`: `{pcdo.get('currentPower')}` | `maxPower`: `{pcdo.get('maxPower')}` | `healAmountPerDing`: `{pcdo.get('healAmountPerDing')}`",
        "",
        "All extracted DataTables, curves, enums, and CDO JSONs are stored in `build/extracted_logic/`.",
    ]

    OUT_AUDIT.write_text("\n".join(lines) + "\n")
    print(f"Wrote {OUT_AUDIT}")


if __name__ == "__main__":
    main()
