#!/usr/bin/env python3
"""Offline Texture2D & Material converter for Pseudoregalia3DS (.t3x + material_map.json)."""

from __future__ import annotations

import argparse
import json
import re
import struct
import subprocess
import sys
from pathlib import Path
from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
from ue5_parser import BinaryReader, UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
BUILD_DIR = Path("build")
ROMFS_TEX = BUILD_DIR / "romfs/tex"
TMP_TEX = BUILD_DIR / "tmp_tex"


def nearest_pow2_capped(val: int, cap: int) -> int:
    if val <= 8:
        return 8
    p = 1
    while p < val and p < cap:
        p <<= 1
    return max(8, min(cap, p))


def decode_texture2d(uasset_path: Path) -> tuple[Image.Image, str] | None:
    pkg = UEPackage(uasset_path)
    ex = next((e for e in pkg.exports if pkg.export_class_name(e) == "Texture2D"), None)
    if ex is None:
        return None
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    pkg.read_property_list(r, end)
    tail = pkg.full_bytes[r.pos : min(end, r.pos + 256)]
    m = re.search(rb"PF_[A-Za-z0-9_]+\x00", tail)
    if not m:
        return None
    pf = m.group(0)[:-1].decode("ascii")
    pf_off = r.pos + m.start() - 4
    sx, sy, _ = struct.unpack_from("<III", pkg.full_bytes, pf_off - 12)
    after_pf = pf_off + 4 + len(pf) + 1
    first_mip, _num_mips = struct.unpack_from("<ii", pkg.full_bytes, after_pf)
    sx = max(1, sx >> first_mip)
    sy = max(1, sy >> first_mip)
    hdr_off = after_pf + 8
    flags, _elem_cnt, disk_sz, file_off = struct.unpack_from("<IIIq", pkg.full_bytes, hdr_off)
    if flags & 0x0100:  # PayloadInSeparateFile
        raw = pkg.ubulk_bytes[file_off : file_off + disk_sz]
    else:
        raw = pkg.full_bytes[hdr_off + 20 : hdr_off + 20 + disk_sz]

    if pf == "PF_B8G8R8A8":
        img = Image.frombytes("RGBA", (sx, sy), raw, "raw", "BGRA")
    elif pf == "PF_G8":
        g = Image.frombytes("L", (sx, sy), raw)
        img = g.convert("RGBA")
    elif pf == "PF_DXT1":
        img = Image.frombytes("RGBA", (sx, sy), raw, "bcn", 1)
    elif pf == "PF_DXT5":
        img = Image.frombytes("RGBA", (sx, sy), raw, "bcn", 3)
    elif pf == "PF_BC7":
        img = Image.frombytes("RGBA", (sx, sy), raw, "bcn", 7)
    else:
        return None
    return img, pf


def resolve_pkg_path(game_path: str) -> Path | None:
    if not game_path.startswith("/Game/"):
        return None
    rel = game_path[len("/Game/") :]
    p = CONTENT_ROOT / f"{rel}.uasset"
    return p if p.exists() else None


def build_material_map() -> dict[str, dict]:
    """Scan all Material and MaterialInstanceConstant assets."""
    mats: dict[str, dict] = {}
    raw_mi: dict[str, dict] = {}

    for p in sorted(CONTENT_ROOT.rglob("*.uasset")):
        try:
            pkg = UEPackage(p)
        except Exception:
            continue
        for ex in pkg.exports:
            cn = pkg.export_class_name(ex)
            if cn not in ("Material", "MaterialInstanceConstant"):
                continue
            r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
            props = pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])

            rel_no_ext = str(p.relative_to(CONTENT_ROOT).with_suffix("")).replace("\\", "/")
            game_path = "/Game/" + rel_no_ext
            name = ex["object_name"]

            tex_path = None
            tex_params = props.get("TextureParameterValues") or []
            if isinstance(tex_params, list):
                for tp in tex_params:
                    if not isinstance(tp, dict):
                        continue
                    pname = str(tp.get("ParameterInfo", {}).get("Name", "")).lower()
                    pval = tp.get("ParameterValue", {})
                    ref = pval.get("ref", 0) if isinstance(pval, dict) else 0
                    if ref < 0 and (-ref - 1) < len(pkg.imports):
                        imp = pkg.imports[-ref - 1]
                        if imp["class_name"] == "Texture2D":
                            outer = pkg.resolve_index(imp["outer_index"])
                            if outer.startswith("/Game/"):
                                if not tex_path or any(k in pname for k in ("albedo", "diffuse", "base", "tex", "main", "color")):
                                    tex_path = outer

            if not tex_path and cn == "Material":
                for imp in pkg.imports:
                    if imp["class_name"] == "Texture2D":
                        outer = pkg.resolve_index(imp["outer_index"])
                        if outer.startswith("/Game/") and "Default" not in outer:
                            tex_path = outer
                            break

            color = [1.0, 1.0, 1.0, 1.0]
            has_exact_color = False
            xyz_size = None
            vec_params = props.get("VectorParameterValues") or []
            if isinstance(vec_params, list):
                for vp in vec_params:
                    if not isinstance(vp, dict):
                        continue
                    pname = str(vp.get("ParameterInfo", {}).get("Name", "")).strip().lower()
                    val = vp.get("ParameterValue")
                    if not (isinstance(val, list) and len(val) >= 3):
                        continue
                    if pname == "xyz size":
                        xyz_size = [float(val[0]), float(val[1]), float(val[2])]
                        continue
                    if any(excl in pname for excl in ("diecolor", "dissolvecolor", "outlinecolor")):
                        continue
                    if "color" in pname or "tint" in pname:
                        cval = [float(val[0]), float(val[1]), float(val[2]), float(val[3]) if len(val) > 3 else 1.0]
                        if pname == "color" or not has_exact_color:
                            color = cval
                            if pname == "color":
                                has_exact_color = True

            parent_ref = props.get("Parent", {})
            parent_path = None
            if isinstance(parent_ref, dict) and parent_ref.get("ref", 0) < 0:
                idx = -parent_ref["ref"] - 1
                if idx < len(pkg.imports):
                    parent_path = pkg.resolve_index(pkg.imports[idx]["outer_index"])

            blend = str(props.get("BlendMode", "BLEND_Opaque"))
            two_sided = bool(props.get("TwoSided", False))
            shading = str(props.get("ShadingModel", ""))
            base_ov = props.get("BasePropertyOverrides", {})
            if isinstance(base_ov, dict):
                if "BlendMode" in base_ov:
                    blend = str(base_ov["BlendMode"])
                if "TwoSided" in base_ov:
                    two_sided = bool(base_ov["TwoSided"])
                if "ShadingModel" in base_ov:
                    shading = str(base_ov["ShadingModel"])

            lower_gp = game_path.lower()
            # M64_TestBase / M_Mesh_MasterModified use MSM_Unlit in UE5 with custom lighting nodes,
            # so only treat genuinely emissive/sky/VFX materials as unlit.
            unlit = any(
                w in lower_gp for w in ("emissive", "glow", "flame", "torch", "forcewall", "lightshaft", "mirrorshine", "sky", "rune", "window1", "afterimage", "crystal", "bubble")
            )
            additive = ("Additive" in blend) or ("lightshaft" in lower_gp) or ("flameflare" in lower_gp)
            uv_scroll = [0.0, 0.0]
            if "water" in lower_gp:
                additive = False
                blend = "BLEND_Translucent"
                uv_scroll = [0.06, 0.03]
            elif "forcewall" in lower_gp:
                uv_scroll = [0.18, 0.12]
            elif "firetorch" in lower_gp:
                uv_scroll = [0.0, -0.45]

            entry = {
                "name": name,
                "game_path": game_path,
                "parent": parent_path,
                "tex_path": tex_path,
                "color": color,
                "xyz_size": xyz_size,
                "blend_mode": blend,
                "two_sided": two_sided,
                "unlit": unlit,
                "additive": additive,
                "uv_scroll": uv_scroll,
            }
            raw_mi[game_path] = entry
            mats[name] = entry
            mats[game_path] = entry

    for _ in range(4):
        for entry in raw_mi.values():
            p_path = entry.get("parent")
            if p_path and p_path in raw_mi:
                parent = raw_mi[p_path]
                if not entry["tex_path"] and parent["tex_path"]:
                    entry["tex_path"] = parent["tex_path"]
                if entry["color"] == [1.0, 1.0, 1.0, 1.0] and parent["color"] != [1.0, 1.0, 1.0, 1.0]:
                    entry["color"] = parent["color"]
                if entry["xyz_size"] is None and parent.get("xyz_size") is not None:
                    entry["xyz_size"] = parent["xyz_size"]
                if not entry["unlit"] and parent.get("unlit"):
                    entry["unlit"] = True
                if not entry["additive"] and parent.get("additive"):
                    entry["additive"] = True
                if entry["uv_scroll"] == [0.0, 0.0] and parent.get("uv_scroll", [0.0, 0.0]) != [0.0, 0.0]:
                    entry["uv_scroll"] = parent["uv_scroll"]

    for entry in raw_mi.values():
        if "water" in entry["game_path"].lower():
            entry["additive"] = False
            entry["blend_mode"] = "BLEND_Translucent"

    wa_parents = {
        "/Game/MatTex/Materials/Env/M64_TestBase",
        "/Game/MatTex/Materials/M_Mesh_MasterModified",
    }
    local_parents = {
        "/Game/MatTex/Materials/Env/M64_TestBaseLocal",
    }
    for entry in raw_mi.values():
        cur = entry["game_path"]
        world_aligned = None
        for _ in range(6):
            if cur in wa_parents:
                world_aligned = True
                break
            if cur in local_parents:
                world_aligned = False
                break
            parent_entry = raw_mi.get(cur)
            cur = parent_entry.get("parent") if parent_entry else None
            if not cur:
                break
        if world_aligned is None:
            world_aligned = entry["xyz_size"] is not None
        entry["world_aligned"] = world_aligned
        if world_aligned and entry["xyz_size"] is None:
            entry["xyz_size"] = [600.0, 600.0, 600.0]

    return mats


EXTRA_SKELETAL_AND_PROP_ASSETS = [
    # Sybil outfits + spiritForm + weapon + goatling
    "Meshes/Characters/dreamLady_Min.uasset",
    "Meshes/Characters/dreamLady.uasset",
    "Meshes/Characters/dreamLady_full.uasset",
    "Meshes/Characters/sybil_outfit_Jam.uasset",
    "Meshes/Characters/dreamLady_pants.uasset",
    "Meshes/Characters/dreamLady_pantsClass.uasset",
    "Meshes/Characters/dreamLady_pro.uasset",
    "Meshes/Characters/sybil_outfit_shoujo.uasset",
    "Meshes/Characters/sybil_outfit_sweater.uasset",
    "Meshes/Characters/sybil_outfit_nun.uasset",
    "Meshes/Characters/sybil_outfit_knight.uasset",
    "Meshes/Characters/sybil_outfit_Flower.uasset",
    "Meshes/Characters/sybil_spiritForm.uasset",
    "Meshes/Characters/mainWeapon.uasset",
    "Meshes/Characters/goatling.uasset",
    # Bosses & Regular Enemies
    "Meshes/Skeletal/psuedoPrincess.uasset",
    "Meshes/Skeletal/enemy_Keeper.uasset",
    "Meshes/Skeletal/Material/keeper_Sword.uasset",
    "Meshes/Skeletal/enemy_egg.uasset",
    "Meshes/Skeletal/enemy_Horn.uasset",
    "Meshes/Skeletal/enemy_dullahanMaid.uasset",
    "Meshes/Skeletal/enemy_Statue.uasset",
    "Meshes/Skeletal/enemy_sword.uasset",
    "Meshes/Skeletal/enemy_triMask.uasset",
    "Meshes/Skeletal/enemy_ward.uasset",
    "Meshes/Skeletal/enemy_wheel.uasset",
    # Key props & skybox
    "Meshes/Environment/Props/save_crystal.uasset",
    "Meshes/Environment/Props/smallKey.uasset",
    "Meshes/Environment/Props/bigKey.uasset",
    "Meshes/Environment/Props/lock.uasset",
    "Meshes/Environment/Props/SK_leverArmatture.uasset",
    "Meshes/Environment/Props/SK_Megadoor.uasset",
    "Meshes/Environment/Props/chainPlane.uasset",
    "Meshes/Environment/Props/firstMirror.uasset",
    "Meshes/Environment/axeSwingPart.uasset",
    "Meshes/Environment/axeTopDiamond.uasset",
    "Meshes/Environment/stalactite.uasset",
    "Maps/_GENERATED/rittz/Lockeddoor.uasset",
    "Maps/_GENERATED/rittz/SM_WideBox.uasset",
]

EXTRA_TEXTURES = [
    "/Game/RetroGraphics/DemoContent/Textures/T_Sky",
    "/Game/MatTex/Textures/Misc/sky1",
    "/Game/MatTex/Textures/T_GridChecker_A",
    "/Game/MatTex/Textures/T_FluidWater",
    "/Game/MatTex/Textures/VFX/lowCircleA",
]


def collect_needed_textures(mats: dict[str, dict], zone_names: list[str], include_all: bool) -> list[str]:
    if include_all:
        paths = []
        for p in sorted(CONTENT_ROOT.rglob("*.uasset")):
            try:
                pkg = UEPackage(p)
                if any(pkg.export_class_name(e) == "Texture2D" for e in pkg.exports):
                    paths.append("/Game/" + str(p.relative_to(CONTENT_ROOT).with_suffix("")).replace("\\", "/"))
            except Exception:
                continue
        return sorted(set(paths))

    needed: set[str] = set()
    for tp in EXTRA_TEXTURES:
        if resolve_pkg_path(tp):
            needed.add(tp)

    for zname in zone_names:
        umap_p = CONTENT_ROOT / "Maps" / f"{zname}.umap"
        if not umap_p.exists():
            continue
        umap = UEPackage(umap_p)
        for imp in umap.imports:
            if imp["class_name"] == "StaticMesh":
                sm_game = umap.resolve_index(imp["outer_index"])
                sm_p = resolve_pkg_path(sm_game)
                if sm_p:
                    smpkg = UEPackage(sm_p)
                    for mimp in smpkg.imports:
                        if mimp["class_name"] in ("Material", "MaterialInstanceConstant"):
                            mg = smpkg.resolve_index(mimp["outer_index"])
                            if mg in mats and mats[mg]["tex_path"]:
                                needed.add(mats[mg]["tex_path"])
            elif imp["class_name"] in ("Material", "MaterialInstanceConstant"):
                mg = umap.resolve_index(imp["outer_index"])
                if mg in mats and mats[mg]["tex_path"]:
                    needed.add(mats[mg]["tex_path"])

    for sm_rel in EXTRA_SKELETAL_AND_PROP_ASSETS:
        sp = CONTENT_ROOT / sm_rel
        if sp.exists():
            spkg = UEPackage(sp)
            for imp in spkg.imports:
                if imp["class_name"] in ("Material", "MaterialInstanceConstant"):
                    mg = spkg.resolve_index(imp["outer_index"])
                    if mg in mats and mats[mg]["tex_path"]:
                        needed.add(mats[mg]["tex_path"])
                elif imp["class_name"] == "Texture2D":
                    tg = spkg.resolve_index(imp["outer_index"])
                    if tg.startswith("/Game/") and "Default" not in tg:
                        needed.add(tg)

    return sorted(needed)


ALL_PLAYABLE_ZONES = [
    "ZONE_Dungeon",
    "ZONE_LowerCastle",
    "ZONE_Exterior",
    "Zone_Library",
    "Zone_Caves",
    "Zone_Theatre",
    "Zone_Tower",
    "Zone_Upper",
    "Zone_PrincessChambers",
]


def _encode_t3x(fmt: str, img: Image.Image, out_t3x: Path, work_dir: Path, bin_dir: Path, use_tex3ds: bool) -> None:
    if use_tex3ds:
        png_path = work_dir / f"{out_t3x.stem}.png"
        img.save(png_path)
        if shutil.which("tex3ds"):
            subprocess.run(["tex3ds", "-f", fmt, "-o", str(out_t3x), str(png_path)], check=True)
        else:
            subprocess.run(["./tools/run-dkp.sh", "tex3ds", "-f", fmt, "-o", out_t3x.as_posix(), png_path.as_posix()], check=True)
        return
    enc = bin_dir / ("t3x_enc.exe" if sys.platform == "win32" else "t3x_enc")
    rgba_path = work_dir / f"{out_t3x.stem}.rgba"
    rgba_path.write_bytes(img.convert("RGBA").tobytes())
    subprocess.run([str(enc.resolve()), fmt, str(img.width), str(img.height), str(rgba_path), str(out_t3x)], check=True)


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
    zones: list[str] | None = None,
    all_zones: bool = True,
    include_all: bool = False,
    materials_only: bool = False,
    use_tex3ds: bool = False,
    no_encode: bool = False,
) -> dict:
    global CONTENT_ROOT, BUILD_DIR, ROMFS_TEX, TMP_TEX
    import shutil as _shutil
    CONTENT_ROOT = Path(content_root)
    BUILD_DIR = Path(work_dir)
    ROMFS_TEX = Path(out_dir) / "tex"
    TMP_TEX = BUILD_DIR / "tmp_tex"
    bdir = Path(bin_dir) if bin_dir is not None else (Path(__file__).resolve().parent / "bin")
    zones = ALL_PLAYABLE_ZONES if (all_zones or not zones) else zones

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    ROMFS_TEX.mkdir(parents=True, exist_ok=True)
    TMP_TEX.mkdir(parents=True, exist_ok=True)

    mats = build_material_map()
    if materials_only:
        tex_index = json.loads((BUILD_DIR / "tex_index.json").read_text())
        tex_has_alpha: dict[int, bool] = {}
        manifest_path = ROMFS_TEX / "tex_manifest.bin"
        if manifest_path.exists():
            mbuf = manifest_path.read_bytes()
            _magic, mcount = struct.unpack_from("<4sI", mbuf, 0)
            for i in range(mcount):
                tid, _tw, _th, _fmt, has_a = struct.unpack_from("<HHHBB", mbuf, 8 + i * 8)
                tex_has_alpha[int(tid)] = bool(has_a)
        for entry in mats.values():
            tp = entry.get("tex_path")
            tid = tex_index.get(tp, -1) if tp else -1
            entry["tex_id"] = tid
            entry["has_alpha"] = tex_has_alpha.get(tid, False)
        (BUILD_DIR / "material_map.json").write_text(json.dumps(mats, indent=2))
        print(f"Updated material_map.json with {len(mats)} entries (materials-only mode, {len(tex_index)} textures mapped)")
        return {"count": len(tex_index)}

    tex_paths = collect_needed_textures(mats, zones, include_all)
    print(f"Found {len(mats)} material entries; converting {len(tex_paths)} textures...")

    tex_index: dict[str, int] = {}
    tex_has_alpha: dict[int, bool] = {}
    commands: list[str] = []
    manifest_entries: list[tuple[int, int, int, int, int]] = []
    enc = bdir / ("t3x_enc.exe" if sys.platform == "win32" else "t3x_enc")

    for tid, game_path in enumerate(tex_paths):
        uasset_p = resolve_pkg_path(game_path)
        if not uasset_p:
            continue
        decoded = decode_texture2d(uasset_p)
        if decoded is None:
            continue
        img, _pf = decoded
        is_ui = "/UI/" in game_path
        is_sky = "sky" in game_path.lower()
        is_char = "/Characters/" in game_path
        cap = 256 if (is_ui or is_sky or max(img.size) >= 512) else 128
        tw = nearest_pow2_capped(img.width, cap)
        th = nearest_pow2_capped(img.height, cap)
        if (img.width, img.height) != (tw, th):
            resample = Image.Resampling.NEAREST if (max(img.size) <= 128 and not is_sky) else Image.Resampling.BILINEAR
            img = img.resize((tw, th), resample)

        alpha_extrema = img.getchannel("A").getextrema()
        has_alpha = alpha_extrema[0] < 255
        if is_ui:
            fmt_flag = "rgba5551"
            fmt_id = 2
        elif is_char:
            alpha_arr = img.getchannel("A").tobytes()
            zero_frac = alpha_arr.count(0) / max(1, len(alpha_arr))
            if has_alpha and zero_frac > 0.20:
                fmt_flag = "rgba5551"
                fmt_id = 2
            else:
                img.putalpha(255)
                has_alpha = False
                fmt_flag = "rgb565"
                fmt_id = 2
        elif has_alpha:
            fmt_flag = "etc1a4"
            fmt_id = 1
        else:
            fmt_flag = "etc1"
            fmt_id = 0

        if has_alpha and not is_ui and "/VFX/" not in game_path:
            import numpy as np
            arr = np.array(img, dtype=np.float32)
            a_mask = arr[:, :, 3] > 0
            if np.any(a_mask) and np.any(~a_mask):
                valid = a_mask.copy()
                rgb = arr[:, :, :3].copy()
                rgb[~valid] = 0.0
                for _ in range(6):
                    if np.all(valid):
                        break
                    acc = np.zeros_like(rgb)
                    cnt = np.zeros(valid.shape, dtype=np.float32)
                    for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                        sy0 = max(0, -dy); sy1 = rgb.shape[0] - max(0, dy)
                        sx0 = max(0, -dx); sx1 = rgb.shape[1] - max(0, dx)
                        ty0 = max(0, dy);  ty1 = rgb.shape[0] - max(0, -dy)
                        tx0 = max(0, dx);  tx1 = rgb.shape[1] - max(0, -dx)
                        vm = valid[sy0:sy1, sx0:sx1]
                        acc[ty0:ty1, tx0:tx1] += rgb[sy0:sy1, sx0:sx1] * vm[:, :, None]
                        cnt[ty0:ty1, tx0:tx1] += vm.astype(np.float32)
                    fill = (~valid) & (cnt > 0)
                    if not np.any(fill):
                        break
                    rgb[fill] = acc[fill] / cnt[fill, None]
                    valid[fill] = True
                arr[:, :, :3] = np.clip(rgb, 0.0, 255.0)
                arr[~valid, :3] = 0.0
                img = Image.fromarray(arr.astype(np.uint8), mode="RGBA")

        t3x_path = ROMFS_TEX / f"{tid}.t3x"
        if not no_encode:
            if use_tex3ds:
                png_path = TMP_TEX / f"{tid}.png"
                img.save(png_path)
                commands.append(f"tex3ds -f {fmt_flag} -o {t3x_path.as_posix()} {png_path.as_posix()}")
            else:
                rgba_path = TMP_TEX / f"{tid}.rgba"
                rgba_path.write_bytes(img.convert("RGBA").tobytes())
                subprocess.run(
                    [str(enc.resolve()), fmt_flag, str(tw), str(th), str(rgba_path), str(t3x_path)],
                    check=True,
                )
        tex_index[game_path] = tid
        tex_has_alpha[tid] = has_alpha
        manifest_entries.append((tid, tw, th, fmt_id, 1 if has_alpha else 0))

    if use_tex3ds and commands and not no_encode:
        script_path = TMP_TEX / "run_tex3ds.sh"
        script_path.write_text("#!/usr/bin/env bash\nset -e\n" + "\n".join(commands) + "\n")
        if _shutil.which("tex3ds"):
            subprocess.run(["bash", str(script_path)], check=True)
        else:
            subprocess.run(["./tools/run-dkp.sh", "bash", script_path.as_posix()], check=True)

    manifest_buf = bytearray(struct.pack("<4sI", b"P3TX", len(manifest_entries)))
    for tid, tw, th, fmt_id, has_alpha in manifest_entries:
        manifest_buf += struct.pack("<HHHBB", tid, tw, th, fmt_id, has_alpha)
    (ROMFS_TEX / "tex_manifest.bin").write_bytes(bytes(manifest_buf))

    for entry in mats.values():
        tp = entry.get("tex_path")
        tid = tex_index.get(tp, -1) if tp else -1
        entry["tex_id"] = tid
        entry["has_alpha"] = tex_has_alpha.get(tid, False)

    (BUILD_DIR / "material_map.json").write_text(json.dumps(mats, indent=2))
    (BUILD_DIR / "tex_index.json").write_text(json.dumps(tex_index, indent=2))
    total_t3x = sum(p.stat().st_size for p in ROMFS_TEX.glob("*.t3x"))
    print(f"Prepared {len(manifest_entries)} textures ({total_t3x / 1024:.1f} KB .t3x)")
    return {"count": len(manifest_entries), "total_bytes": total_t3x}


def main():
    ap = argparse.ArgumentParser(description="Convert UE5 Texture2Ds to 3DS .t3x")
    ap.add_argument("--zones", nargs="*", default=["ZONE_Dungeon"])
    ap.add_argument("--all-zones", action="store_true")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--materials-only", action="store_true")
    ap.add_argument("--use-tex3ds", action="store_true")
    ap.add_argument("--no-tex3ds", action="store_true")
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=BUILD_DIR)
    ap.add_argument("--out-dir", type=Path, default=BUILD_DIR / "romfs")
    ap.add_argument("--bin-dir", type=Path, default=Path(__file__).resolve().parent / "bin")
    args = ap.parse_args()

    run(
        content_root=args.content_root,
        work_dir=args.work_dir,
        out_dir=args.out_dir,
        bin_dir=args.bin_dir,
        zones=args.zones,
        all_zones=args.all_zones,
        include_all=args.all,
        materials_only=args.materials_only,
        use_tex3ds=args.use_tex3ds,
        no_encode=args.no_tex3ds,
    )


if __name__ == "__main__":
    main()
