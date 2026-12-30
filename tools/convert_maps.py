#!/usr/bin/env python3
"""Offline UMG UI_Map_<Zone> + BP_MapVolume converter -> <zone>_full.t3x + <zone>_rooms.bin (P3MP v2)."""

from __future__ import annotations

import math
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
from convert_textures import decode_texture2d
from ue5_parser import BinaryReader, UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
BUILD_DIR = Path("build")
ROMFS_MAPS = BUILD_DIR / "romfs/maps"
TMP_MAPS = BUILD_DIR / "tmp_maps"

ZONE_MAP_META = [
    ("ZONE_Dungeon", "dungeon", "UI_Map_Dungeon"),
    ("ZONE_LowerCastle", "lowerCastle", "UI_Map_LowerCastle"),
    ("ZONE_Exterior", "bailey", "UI_Map_Bailey"),
    ("Zone_Library", "library", "UI_Map_Library"),
    ("Zone_Caves", "caves", "UI_Map_Caves"),
    ("Zone_Theatre", "theatre", "UI_Map_Theatre"),
    ("Zone_Tower", "tower", "UI_Map_Tower"),
    ("Zone_Upper", "keep", "UI_Map_Keep"),
]


def ue_rotator_matrix(pitch_deg: float, yaw_deg: float, roll_deg: float) -> np.ndarray:
    p, y, r = math.radians(pitch_deg), math.radians(yaw_deg), math.radians(roll_deg)
    cp, sp = math.cos(p), math.sin(p)
    cy, sy = math.cos(y), math.sin(y)
    cr, sr = math.cos(r), math.sin(r)
    return np.array([
        [cp * cy, sr * sp * cy - cr * sy, -(cr * sp * cy + sr * sy)],
        [cp * sy, sr * sp * sy + cr * cy, cy * sr - cr * sp * sy],
        [sp, -sr * cp, cr * cp],
    ], dtype=np.float64)


def make_transform(loc, rot, scale) -> np.ndarray:
    m = np.eye(4, dtype=np.float64)
    m[:3, :3] = ue_rotator_matrix(rot[0], rot[1], rot[2]) @ np.diag([scale[0], scale[1], scale[2]])
    m[:3, 3] = [loc[0], loc[1], loc[2]]
    return m


def safe_props(pkg: UEPackage, ex: dict) -> dict:
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    try:
        return pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
    except Exception:
        return {}


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
    use_tex3ds: bool = False,
    no_encode: bool = False,
) -> dict:
    global CONTENT_ROOT, BUILD_DIR, ROMFS_MAPS, TMP_MAPS
    import shutil
    CONTENT_ROOT = Path(content_root)
    BUILD_DIR = Path(work_dir)
    ROMFS_MAPS = Path(out_dir) / "maps"
    TMP_MAPS = BUILD_DIR / "tmp_maps"
    bdir = Path(bin_dir) if bin_dir is not None else (Path(__file__).resolve().parent / "bin")
    enc = bdir / ("t3x_enc.exe" if sys.platform == "win32" else "t3x_enc")

    ROMFS_MAPS.mkdir(parents=True, exist_ok=True)
    TMP_MAPS.mkdir(parents=True, exist_ok=True)

    tex3ds_cmds = []
    converted = 0
    for zone_name, folder, ui_name in ZONE_MAP_META:
        ui_path = CONTENT_ROOT / "UI/Map" / f"{ui_name}.uasset"
        if not ui_path.exists():
            continue

        ui_pkg = UEPackage(ui_path)
        slots = {}
        room_chunks = []
        exit_chunks = []
        for ex in ui_pkg.exports:
            cn = ui_pkg.export_class_name(ex)
            props = safe_props(ui_pkg, ex)
            if cn == "CanvasPanelSlot":
                slots[ex["index"]] = props.get("LayoutData", {})
            elif cn == "UI_MapRoomChunk_C":
                sref = props.get("Slot", {}).get("ref", 0) if isinstance(props.get("Slot"), dict) else 0
                tref = props.get("mapTileImage", {})
                room_chunks.append({
                    "room_id": int(props.get("roomID", 0)),
                    "tile_name": tref.get("name", "") if isinstance(tref, dict) else "",
                    "slot_ref": sref,
                })
            elif cn == "UI_MapExitChunk_C":
                sref = props.get("Slot", {}).get("ref", 0) if isinstance(props.get("Slot"), dict) else 0
                exit_chunks.append({
                    "target_zone": str(props.get("targetZoneName", "")),
                    "exit_id": int(props.get("exitID", -1)),
                    "slot_ref": sref,
                })

        placed_rooms = []
        min_cx, min_cy = 1e9, 1e9
        max_cx, max_cy = -1e9, -1e9
        for rc in room_chunks:
            ld = slots.get(rc["slot_ref"], {})
            offs = ld.get("Offsets", {})
            align = ld.get("Alignment", [0.5, 0.5])
            left = float(offs.get("Left", 0.0))
            top = float(offs.get("Top", 0.0))
            w = float(offs.get("Right", 1098.0))
            h = float(offs.get("Bottom", 916.2))
            ax = float(align[0]) if isinstance(align, list) and len(align) >= 1 else 0.5
            ay = float(align[1]) if isinstance(align, list) and len(align) >= 2 else 0.5
            x0 = left - w * ax
            y0 = top - h * ay
            x1 = x0 + w
            y1 = y0 + h
            min_cx, min_cy = min(min_cx, x0), min(min_cy, y0)
            max_cx, max_cy = max(max_cx, x1), max(max_cy, y1)
            rc["rect"] = [x0, y0, x1, y1]
            placed_rooms.append(rc)

        canvas_w = max(1.0, max_cx - min_cx)
        canvas_h = max(1.0, max_cy - min_cy)
        aspect = canvas_w / canvas_h

        if canvas_w >= canvas_h:
            fit_w = 256
            fit_h = max(16, int(round(256.0 * (canvas_h / canvas_w))))
        else:
            fit_h = 256
            fit_w = max(16, int(round(256.0 * (canvas_w / canvas_h))))
        off_x = (256 - fit_w) // 2
        off_y = (256 - fit_h) // 2
        content_rect = [
            off_x / 256.0,
            off_y / 256.0,
            (off_x + fit_w) / 256.0,
            (off_y + fit_h) / 256.0,
        ]

        hi_max = 512
        if canvas_w >= canvas_h:
            hi_w = hi_max
            hi_h = max(32, int(round(hi_max * (canvas_h / canvas_w))))
        else:
            hi_h = hi_max
            hi_w = max(32, int(round(hi_max * (canvas_w / canvas_h))))

        def cx_to_px(x): return (x - min_cx) / canvas_w * hi_w
        def cy_to_px(y): return (y - min_cy) / canvas_h * hi_h

        hi_comp = Image.new("RGBA", (hi_w, hi_h), (18, 14, 28, 255))
        tile_uvs = {}
        for rc in placed_rooms:
            tp = CONTENT_ROOT / "UI/Map/mapTiles" / folder / f"{rc['tile_name']}.uasset"
            if not tp.exists():
                continue
            dec = decode_texture2d(tp)
            if dec is None:
                continue
            timg, _ = dec
            x0, y0, x1, y1 = rc["rect"]
            px0 = int(round(cx_to_px(x0)))
            py0 = int(round(cy_to_px(y0)))
            pw = max(1, int(round(cx_to_px(x1) - px0)))
            ph = max(1, int(round(cy_to_px(y1) - py0)))
            resized = timg.resize((pw, ph), Image.Resampling.BILINEAR)
            layer = Image.new("RGBA", (hi_w, hi_h), (0, 0, 0, 0))
            layer.alpha_composite(resized, (px0, py0))
            hi_comp = Image.alpha_composite(hi_comp, layer)

            alpha = np.array(layer.getchannel("A"))
            ys, xs = np.nonzero(alpha > 128)
            if len(xs) == 0:
                ys, xs = np.nonzero(alpha > 20)
            if len(xs) > 0:
                tile_uvs[rc["room_id"]] = {
                    "uv_bbox": [
                        float(xs.min()) / hi_w,
                        float(ys.min()) / hi_h,
                        float(xs.max()) / hi_w,
                        float(ys.max()) / hi_h,
                    ],
                    "uv_center": [
                        float(xs.mean()) / hi_w,
                        float(ys.mean()) / hi_h,
                    ],
                }

        out_img = Image.new("RGBA", (256, 256), (18, 14, 28, 255))
        fitted = hi_comp.resize((fit_w, fit_h), Image.Resampling.LANCZOS)
        out_img.paste(fitted, (off_x, off_y))

        t3x_p = ROMFS_MAPS / f"{zone_name}_full.t3x"
        if not no_encode:
            if use_tex3ds:
                png_p = TMP_MAPS / f"{zone_name}_full.png"
                out_img.save(png_p)
                tex3ds_cmds.append(f"tex3ds -f rgba5551 -o {t3x_p.as_posix()} {png_p.as_posix()}")
            else:
                rgba_p = TMP_MAPS / f"{zone_name}_full.rgba"
                rgba_p.write_bytes(out_img.convert("RGBA").tobytes())
                subprocess.run(
                    [str(enc.resolve()), "rgba5551", "256", "256", str(rgba_p), str(t3x_p)],
                    check=True,
                )

        umap = UEPackage(CONTENT_ROOT / "Maps" / f"{zone_name}.umap")
        exp_props = {}
        for ex in umap.exports:
            cn = umap.export_class_name(ex)
            if cn in ("BP_MapVolume_C", "SceneComponent", "BoxComponent"):
                exp_props[ex["index"]] = safe_props(umap, ex)

        def get_wm(idx: int, depth: int = 0) -> np.ndarray:
            if idx <= 0 or depth > 12:
                return np.eye(4, dtype=np.float64)
            pr = exp_props.get(idx, {})
            loc = pr.get("RelativeLocation") or [0.0, 0.0, 0.0]
            rot = pr.get("RelativeRotation") or [0.0, 0.0, 0.0]
            scl = pr.get("RelativeScale3D") or [1.0, 1.0, 1.0]
            lm = make_transform(loc, rot, scl)
            ap = pr.get("AttachParent", {})
            if isinstance(ap, dict) and ap.get("ref", 0) > 0:
                return get_wm(ap["ref"], depth + 1) @ lm
            return lm

        room_vols: dict[int, list[tuple[np.ndarray, np.ndarray]]] = {}
        for ex in umap.exports:
            if umap.export_class_name(ex) != "BP_MapVolume_C":
                continue
            pr = exp_props.get(ex["index"], {})
            rid = int(pr.get("roomID", 0))
            rc_idx = pr.get("RootComponent", {}).get("ref", 0) if isinstance(pr.get("RootComponent"), dict) else 0
            box_idx = pr.get("Box", {}).get("ref", 0) if isinstance(pr.get("Box"), dict) else 0
            wm = get_wm(box_idx if box_idx > 0 else rc_idx)
            bpr = exp_props.get(box_idx, {})
            bext = bpr.get("BoxExtent") or [32.0, 32.0, 32.0]
            corners = []
            for sx in (-1, 1):
                for sy in (-1, 1):
                    for sz in (-1, 1):
                        pt_ue = wm[:3, :3] @ np.array([sx * bext[0], sy * bext[1], sz * bext[2]]) + wm[:3, 3]
                        corners.append([pt_ue[1] * 0.01, pt_ue[2] * 0.01, -pt_ue[0] * 0.01])
            c_arr = np.array(corners)
            room_vols.setdefault(rid, []).append((c_arr.min(axis=0), c_arr.max(axis=0)))

        rooms_bin = []
        W_list, UV_list = [], []
        for rid, tinfo in sorted(tile_uvs.items()):
            uv_bbox = tinfo["uv_bbox"]
            uv_ctr = tinfo["uv_center"]
            if rid in room_vols:
                wmin = np.array([v[0] for v in room_vols[rid]]).min(axis=0)
                wmax = np.array([v[1] for v in room_vols[rid]]).max(axis=0)
                wcen = (wmin + wmax) * 0.5
                W_list.append([float(wcen[0]), float(wcen[1]), float(wcen[2]), 1.0])
                UV_list.append(uv_ctr)
                rooms_bin.append((rid, 1, uv_bbox, uv_ctr, wmin.tolist(), wmax.tolist()))
            else:
                rooms_bin.append((rid, 0, uv_bbox, uv_ctr, [0.0, 0.0, 0.0], [0.0, 0.0, 0.0]))

        W_mat = np.array(W_list, dtype=np.float64)
        UV_mat = np.array(UV_list, dtype=np.float64)

        coef_xz, _, _, _ = np.linalg.lstsq(W_mat[:, [0, 2, 3]], UV_mat, rcond=None)
        if zone_name == "ZONE_Exterior":
            affine_u = [float(coef_xz[0, 0]), 0.0, float(coef_xz[1, 0]), float(coef_xz[2, 0])]
            affine_v = [float(coef_xz[0, 1]), 0.0, float(coef_xz[1, 1]), float(coef_xz[2, 1])]
        else:
            coef_3d, _, _, _ = np.linalg.lstsq(W_mat, UV_mat, rcond=None)
            affine_u = [float(x) for x in coef_3d[:, 0]]
            affine_v = [float(x) for x in coef_3d[:, 1]]

        if zone_name == "Zone_Tower":
            axis_idx = (0, 1)
            axis_sign = (1.0, -1.0)
        else:
            ru = [float(coef_xz[0, 0]), 0.0, float(coef_xz[1, 0])]
            rv = [float(coef_xz[0, 1]), 0.0, float(coef_xz[1, 1])]
            iu = 0 if abs(ru[0]) >= abs(ru[2]) else 2
            iv = 2 if iu == 0 else 0
            axis_idx = (iu, iv)
            axis_sign = (1.0 if ru[iu] >= 0.0 else -1.0, 1.0 if rv[iv] >= 0.0 else -1.0)

        exits_bin = []
        for ec in exit_chunks:
            ld = slots.get(ec["slot_ref"], {})
            offs = ld.get("Offsets", {})
            align = ld.get("Alignment", [0.5, 0.5])
            left = float(offs.get("Left", 0.0))
            top = float(offs.get("Top", 0.0))
            w = float(offs.get("Right", 200.0))
            h = float(offs.get("Bottom", 60.0))
            ax = float(align[0]) if isinstance(align, list) and len(align) >= 1 else 0.5
            ay = float(align[1]) if isinstance(align, list) and len(align) >= 2 else 0.5
            cx = left - w * ax + w * 0.5
            cy = top - h * ay + h * 0.5
            u = (cx - min_cx) / canvas_w
            v = (cy - min_cy) / canvas_h
            exits_bin.append((u, v, ec["exit_id"], ec["target_zone"]))

        out = bytearray()
        out += struct.pack(
            "<4sIf4f4f4f2f2B2H",
            b"P3MP",
            2,
            float(aspect),
            *content_rect,
            *affine_u,
            *affine_v,
            float(axis_sign[0]), float(axis_sign[1]),
            int(axis_idx[0]), int(axis_idx[1]),
            len(rooms_bin),
            len(exits_bin),
        )
        for rid, flags, uv_bbox, uv_ctr, wmin, wmax in rooms_bin:
            out += struct.pack(
                "<hH4f2f3f3f",
                rid, flags,
                *uv_bbox,
                *uv_ctr,
                *wmin,
                *wmax,
            )
        for u, v, eid, label in exits_bin:
            lb = label.encode("ascii", "ignore")[:23].ljust(24, b"\x00")
            out += struct.pack("<2fhH24s", float(u), float(v), int(eid), 0, lb)

        (ROMFS_MAPS / f"{zone_name}_rooms.bin").write_bytes(bytes(out))
        ax_names = ["x", "y", "z"]
        print(
            f"Compiled {zone_name} P3MP v2: AR={aspect:.3f} fit={fit_w}x{fit_h}@({off_x},{off_y}) "
            f"rooms={len(rooms_bin)} exits={len(exits_bin)} "
            f"axis=({'+' if axis_sign[0]>0 else '-'}{ax_names[axis_idx[0]]},"
            f"{'+' if axis_sign[1]>0 else '-'}{ax_names[axis_idx[1]]})"
        )
        converted += 1

    if use_tex3ds and tex3ds_cmds and not no_encode:
        sh_p = TMP_MAPS / "run_maps_tex3ds.sh"
        sh_p.write_text("#!/usr/bin/env bash\nset -e\n" + "\n".join(tex3ds_cmds) + "\n")
        if shutil.which("tex3ds"):
            subprocess.run(["bash", str(sh_p)], check=True)
        else:
            subprocess.run(["./tools/run-dkp.sh", "bash", sh_p.as_posix()], check=True)
    return {"count": converted}


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--use-tex3ds", action="store_true")
    ap.add_argument("--no-tex3ds", action="store_true")
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=BUILD_DIR)
    ap.add_argument("--out-dir", type=Path, default=BUILD_DIR / "romfs")
    ap.add_argument("--bin-dir", type=Path, default=Path(__file__).resolve().parent / "bin")
    args = ap.parse_args()
    run(args.content_root, args.work_dir, args.out_dir, args.bin_dir, args.use_tex3ds, args.no_tex3ds)


if __name__ == "__main__":
    main()
