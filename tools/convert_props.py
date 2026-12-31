#!/usr/bin/env python3
"""Offline static & bind-pose-baked prop mesh converter -> build/romfs/props/*.p3sm."""

from __future__ import annotations

import json
import math
import struct
import sys
from pathlib import Path
import numpy as np

sys.path.insert(0, str(Path(__file__).parent))
from convert_zone import load_static_mesh
from convert_skel import load_skeletal_mesh
from ue5_parser import UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
BUILD_DIR = Path("build")
ROMFS_PROPS = BUILD_DIR / "romfs/props"


def write_p3sm(out_path: Path, tex_id: int, blend_mode: int, flags: int,
               positions: np.ndarray, normals: np.ndarray, colors: np.ndarray,
               uvs: np.ndarray, indices: np.ndarray):
    nv = len(positions)
    ni = len(indices)
    out = bytearray(struct.pack("<4sIhBBII", b"P3SM", 1, int(tex_id), int(blend_mode), int(flags), nv, ni))
    for i in range(nv):
        nx = max(-127, min(127, int(normals[i, 0] * 127.0)))
        ny = max(-127, min(127, int(normals[i, 1] * 127.0)))
        nz = max(-127, min(127, int(normals[i, 2] * 127.0)))
        r = max(0, min(255, int(colors[i, 0])))
        g = max(0, min(255, int(colors[i, 1])))
        b = max(0, min(255, int(colors[i, 2])))
        a = max(0, min(255, int(colors[i, 3])))
        out += struct.pack(
            "<3f4b4B2f",
            float(positions[i, 0]), float(positions[i, 1]), float(positions[i, 2]),
            nx, ny, nz, 0,
            r, g, b, a,
            float(uvs[i, 0]), float(uvs[i, 1]),
        )
    out += np.asarray(indices, dtype=np.uint16).tobytes()
    if (ni * 2) % 4 != 0:
        out += b"\x00\x00"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))


def lin_to_srgb_255(c: float) -> int:
    c = max(0.0, min(1.0, float(c)))
    return int(round((c ** (1.0 / 2.2)) * 255.0))


def convert_static_prop(name: str, game_rel: str, mat_db: dict, out_dir: Path,
                        default_color=(255, 255, 255, 255), flags: int = 0, blend_override: int | None = None,
                        inward: bool = False, scale_override: float | tuple[float, float, float] = 1.0, mat_key: str | None = None) -> bool:
    p = CONTENT_ROOT / game_rel
    if not p.exists():
        print(f"  SKIP missing prop: {game_rel}")
        return False
    mesh = load_static_mesh(p)
    if mesh is None:
        print(f"  SKIP unparseable StaticMesh: {game_rel}")
        return False

    pos_ue = mesh["positions"].astype(np.float32) * np.float32(scale_override)
    pos = np.empty_like(pos_ue)
    pos[:, 0] = pos_ue[:, 1] * 0.01
    pos[:, 1] = pos_ue[:, 2] * 0.01
    pos[:, 2] = -pos_ue[:, 0] * 0.01

    n_ue = mesh["normals"].astype(np.float32)
    nrm = np.empty_like(n_ue)
    nrm[:, 0] = n_ue[:, 1]
    nrm[:, 1] = n_ue[:, 2]
    nrm[:, 2] = -n_ue[:, 0]
    nl = np.linalg.norm(nrm, axis=1, keepdims=True)
    nrm = np.where(nl > 1e-5, nrm / np.maximum(nl, 1e-5), np.array([0.0, 1.0, 0.0], dtype=np.float32))
    if inward:
        nrm = -nrm

    uvs = mesh["uvs"].astype(np.float32).copy()
    uvs[:, 1] = 1.0 - uvs[:, 1]

    mkey = mat_key or (mesh["materials"][0] if mesh["materials"] else "")
    minfo = mat_db.get(mkey, {})
    tex_id = int(minfo.get("tex_id", -1))
    col_lin = minfo.get("color", [1.0, 1.0, 1.0, 1.0])
    cr = lin_to_srgb_255(col_lin[0])
    cg = lin_to_srgb_255(col_lin[1])
    cb = lin_to_srgb_255(col_lin[2])
    ca = max(0, min(255, int(col_lin[3] * 255))) if len(col_lin) > 3 else 255
    if default_color != (255, 255, 255, 255):
        cr, cg, cb, ca = default_color

    bm_str = str(minfo.get("blend_mode", "BLEND_Opaque"))
    bm = 2 if "Translucent" in bm_str else (1 if "Masked" in bm_str else 0)
    if bm == 1 and not minfo.get("has_alpha", False):
        bm = 0
    if blend_override is not None:
        bm = blend_override
    if minfo.get("unlit", False):
        flags |= 1
    if minfo.get("additive", False):
        flags |= 2
    if minfo.get("two_sided", False):
        flags |= 4

    cols = np.empty((len(pos), 4), dtype=np.uint8)
    if name == "sky_sphere":
        # Store sky gradient weight directly in vertex color (dark zenith -> bright horizon)
        ymin = float(pos[:, 1].min())
        ymax = float(pos[:, 1].max())
        yspan = max(1e-3, ymax - ymin)
        for i in range(len(pos)):
            t = max(0.0, min(1.0, (pos[i, 1] - ymin) / yspan))
            # Horizon at lower/mid sphere (bright), zenith darker cool tint
            h = max(0.0, min(1.0, 1.0 - abs(t - 0.35) * 1.45))
            shade = int(round(135 + 120 * h))
            cols[i] = [shade, shade, min(255, shade + 12), 255]
        tex_id = -1 # Clean tinted gradient dome driven by per-zone clear/sky colors
    elif name == "save_crystal":
        # Crisp faceted crystal shading baked from each triangle's true face normal
        ymin = float(pos[:, 1].min())
        ymax = float(pos[:, 1].max())
        yspan = max(1e-3, ymax - ymin)
        key_dir = np.array([0.45, 0.72, 0.52], dtype=np.float32)
        key_dir /= np.linalg.norm(key_dir)
        rim_dir = np.array([-0.65, 0.25, -0.72], dtype=np.float32)
        rim_dir /= np.linalg.norm(rim_dir)
        for i in range(len(pos)):
            n = nrm[i]
            key = max(0.0, float(np.dot(n, key_dir)))
            rim = max(0.0, float(np.dot(n, rim_dir)))
            hemi = 0.5 + 0.5 * float(n[1])
            t_y = max(0.0, min(1.0, (float(pos[i, 1]) - ymin) / yspan))
            shade = max(0.35, min(1.0, 0.38 + 0.44 * key + 0.16 * rim + 0.12 * hemi + 0.08 * t_y))
            cols[i] = [
                min(255, int(round(cr * shade))),
                min(255, int(round(cg * shade))),
                min(255, int(round(cb * shade))),
                ca,
            ]
        tex_id = -1
    else:
        for i in range(len(pos)):
            if flags & 1:
                cols[i] = [cr, cg, cb, ca]
            else:
                hemi = 0.5 + 0.5 * float(nrm[i, 1])
                s = 0.55 + 0.45 * hemi
                cols[i] = [min(255, int(cr * s)), min(255, int(cg * s)), min(255, int(cb * s)), ca]

    idx = np.asarray(mesh["indices"], dtype=np.uint32)
    if inward:
        idx = idx.reshape((-1, 3))[:, [0, 2, 1]].reshape(-1)
    if len(pos) > 65535:
        print(f"  SKIP prop too large for u16 indices: {name} ({len(pos)} verts)")
        return False
    write_p3sm(out_dir / f"{name}.p3sm", tex_id, bm, flags, pos, nrm, cols, uvs, idx)
    print(f"  Prop {name}.p3sm: verts={len(pos)} tris={len(idx)//3} tex={tex_id} blend={bm} flags={flags}")
    return True


def make_sky_dome(out_dir: Path, radius: float = 85.0):
    """Build clean procedural sky sphere dome (works reliably regardless of SM_SkySphere winding)."""
    rings = 10
    segs = 18
    pos, nrm, col, uv, idx = [], [], [], [], []
    for r in range(rings + 1):
        phi = math.pi * (r / rings)  # 0=top zenith, pi=nadir
        y = math.cos(phi) * radius
        rad = math.sin(phi) * radius
        # Gradient weight: zenith=0.58, horizon (phi=pi/2)=1.0, nadir=0.82
        t_zen = max(0.0, math.cos(phi))
        shade = int(round(255 * (1.0 - 0.42 * (t_zen ** 0.85))))
        for s in range(segs + 1):
            theta = 2.0 * math.pi * (s / segs)
            x = math.cos(theta) * rad
            z = math.sin(theta) * rad
            pos.append([x, y, z])
            nrm.append([0.0, 1.0, 0.0])
            col.append([shade, shade, min(255, shade + 10), 255])
            uv.append([s / segs, r / rings])
    for r in range(rings):
        for s in range(segs):
            a = r * (segs + 1) + s
            b = a + 1
            c = a + (segs + 1)
            d = c + 1
            idx.extend([a, b, c, b, d, c])
    write_p3sm(
        out_dir / "sky_sphere.p3sm", -1, 0, 1 | 4,
        np.array(pos, np.float32), np.array(nrm, np.float32),
        np.array(col, np.uint8), np.array(uv, np.float32), np.array(idx, np.uint16),
    )
    print(f"  Prop sky_sphere.p3sm: verts={len(pos)} tris={len(idx)//3} (procedural horizon gradient dome)")


def make_octa_sphere(out_dir: Path, name: str, radius: float, color_rgba, subdivisions: int = 1,
                     blend_mode: int = 0, flags: int = 1, tex_id: int = -1):
    # Start from octahedron
    verts = [
        np.array([0, 1, 0], np.float32), np.array([1, 0, 0], np.float32), np.array([0, 0, 1], np.float32),
        np.array([-1, 0, 0], np.float32), np.array([0, 0, -1], np.float32), np.array([0, -1, 0], np.float32),
    ]
    tris = [
        (0, 2, 1), (0, 3, 2), (0, 4, 3), (0, 1, 4),
        (5, 1, 2), (5, 2, 3), (5, 3, 4), (5, 4, 1),
    ]
    for _ in range(subdivisions):
        mid_cache = {}
        def get_mid(a, b):
            k = (min(a, b), max(a, b))
            if k not in mid_cache:
                m = (verts[a] + verts[b]) * 0.5
                m /= max(1e-6, np.linalg.norm(m))
                mid_cache[k] = len(verts)
                verts.append(m)
            return mid_cache[k]
        ntris = []
        for a, b, c in tris:
            ab, bc, ca = get_mid(a, b), get_mid(b, c), get_mid(c, a)
            ntris.extend([(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)])
        tris = ntris
    pos = np.array([v * radius for v in verts], np.float32)
    nrm = np.array(verts, np.float32)
    cols = np.empty((len(pos), 4), np.uint8)
    for i in range(len(pos)):
        s = 0.72 + 0.28 * (0.5 + 0.5 * float(nrm[i, 1]))
        cols[i] = [
            min(255, int(color_rgba[0] * s)),
            min(255, int(color_rgba[1] * s)),
            min(255, int(color_rgba[2] * s)),
            color_rgba[3],
        ]
    uvs = np.zeros((len(pos), 2), np.float32)
    idx = np.array([i for t in tris for i in t], np.uint16)
    write_p3sm(out_dir / f"{name}.p3sm", tex_id, blend_mode, flags, pos, nrm, cols, uvs, idx)
    print(f"  Prop {name}.p3sm: verts={len(pos)} tris={len(idx)//3}")


def make_torus_ring(out_dir: Path, name: str, major_r: float = 1.6, minor_r: float = 0.16,
                    color_rgba=(255, 220, 95, 230), segs: int = 16, sides: int = 6):
    pos, nrm, cols, uvs, idx = [], [], [], [], []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        ca, sa = math.cos(a), math.sin(a)
        for j in range(sides):
            b = 2.0 * math.pi * j / sides
            cb, sb = math.cos(b), math.sin(b)
            x = (major_r + minor_r * cb) * ca
            y = (major_r + minor_r * cb) * sa
            z = minor_r * sb
            pos.append([x, y, z])
            nrm.append([cb * ca, cb * sa, sb])
            cols.append(list(color_rgba))
            uvs.append([i / segs, j / sides])
    for i in range(segs):
        ni = (i + 1) % segs
        for j in range(sides):
            nj = (j + 1) % sides
            a = i * sides + j
            b = ni * sides + j
            c = ni * sides + nj
            d = i * sides + nj
            idx.extend([a, b, c, a, c, d])
    write_p3sm(
        out_dir / f"{name}.p3sm", -1, 2, 1 | 2 | 4,
        np.array(pos, np.float32), np.array(nrm, np.float32),
        np.array(cols, np.uint8), np.array(uvs, np.float32), np.array(idx, np.uint16),
    )
    print(f"  Prop {name}.p3sm: verts={len(pos)} tris={len(idx)//3}")


def make_force_wall(out_dir: Path, tex_id: int):
    h = 0.5
    pos = np.array([
        [-h, -h, 0], [h, -h, 0], [h, h, 0], [-h, h, 0],
    ], np.float32)
    nrm = np.array([[0, 0, 1]] * 4, np.float32)
    cols = np.array([[135, 195, 255, 128]] * 4, np.uint8)
    uvs = np.array([[0, 0], [2, 0], [2, 2], [0, 2]], np.float32)
    idx = np.array([0, 1, 2, 0, 2, 3], np.uint16)
    write_p3sm(out_dir / "force_wall.p3sm", tex_id, 2, 1 | 2 | 4, pos, nrm, cols, uvs, idx)
    print(f"  Prop force_wall.p3sm: tex={tex_id}")


def convert_skel_as_static_prop(name: str, game_rel: str, out_dir: Path, color_rgba=(245, 240, 255, 255), flags: int = 0, align_skel_forward: bool = False) -> bool:
    p = CONTENT_ROOT / game_rel
    if not p.exists():
        print(f"  SKIP missing skel prop: {game_rel}")
        return False
    try:
        sm = load_skeletal_mesh(p)
    except Exception as e:
        print(f"  SKIP skel prop {name} parse error: {e}")
        return False
    pos_ue = sm["positions"].astype(np.float32)
    pos = np.empty_like(pos_ue)
    n_ue = sm["normals"].astype(np.float32)
    nrm = np.empty_like(n_ue)
    if align_skel_forward:
        pos[:, 0] = pos_ue[:, 0] * 0.01
        pos[:, 1] = pos_ue[:, 2] * 0.01
        pos[:, 2] = pos_ue[:, 1] * 0.01
        nrm[:, 0] = n_ue[:, 0]
        nrm[:, 1] = n_ue[:, 2]
        nrm[:, 2] = n_ue[:, 1]
    else:
        pos[:, 0] = pos_ue[:, 1] * 0.01
        pos[:, 1] = pos_ue[:, 2] * 0.01
        pos[:, 2] = -pos_ue[:, 0] * 0.01
        nrm[:, 0] = n_ue[:, 1]
        nrm[:, 1] = n_ue[:, 2]
        nrm[:, 2] = -n_ue[:, 0]
    nl = np.linalg.norm(nrm, axis=1, keepdims=True)
    nrm = np.where(nl > 1e-5, nrm / np.maximum(nl, 1e-5), np.array([0.0, 1.0, 0.0], np.float32))
    uvs = sm["uvs"].astype(np.float32).copy()
    uvs[:, 1] = 1.0 - uvs[:, 1]
    cols = np.empty((len(pos), 4), np.uint8)
    for i in range(len(pos)):
        s = 0.65 + 0.35 * (0.5 + 0.5 * float(nrm[i, 1]))
        cols[i] = [min(255, int(color_rgba[0] * s)), min(255, int(color_rgba[1] * s)), min(255, int(color_rgba[2] * s)), color_rgba[3]]
    tex_id = sm["mat_tex_ids"][0] if sm["mat_tex_ids"] else -1
    idx = np.asarray(sm["indices"], dtype=np.uint16)
    write_p3sm(out_dir / f"{name}.p3sm", tex_id, 0, flags, pos, nrm, cols, uvs, idx)
    print(f"  Prop {name}.p3sm (baked skel): verts={len(pos)} tris={len(idx)//3} tex={tex_id}")
    return True


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
) -> dict:
    global CONTENT_ROOT, BUILD_DIR, ROMFS_PROPS
    del bin_dir
    import convert_zone
    import convert_skel
    CONTENT_ROOT = Path(content_root)
    BUILD_DIR = Path(work_dir)
    ROMFS_PROPS = Path(out_dir) / "props"
    convert_zone.CONTENT_ROOT = CONTENT_ROOT
    convert_zone.BUILD_DIR = BUILD_DIR
    convert_skel.CONTENT_ROOT = CONTENT_ROOT
    convert_skel.BUILD_DIR = BUILD_DIR

    ROMFS_PROPS.mkdir(parents=True, exist_ok=True)
    mat_db = json.loads((BUILD_DIR / "material_map.json").read_text()) if (BUILD_DIR / "material_map.json").exists() else {}
    tex_idx = json.loads((BUILD_DIR / "tex_index.json").read_text()) if (BUILD_DIR / "tex_index.json").exists() else {}

    make_sky_dome(ROMFS_PROPS, 85.0)
    make_octa_sphere(ROMFS_PROPS, "upgrade_orb", 0.42, (255, 248, 210, 255), subdivisions=1, blend_mode=0, flags=1)
    make_octa_sphere(ROMFS_PROPS, "jump_bubble", 0.58, (110, 225, 255, 195), subdivisions=1, blend_mode=2, flags=1 | 2)
    make_octa_sphere(ROMFS_PROPS, "silver_orb", 0.34, (225, 238, 255, 255), subdivisions=1, blend_mode=2, flags=1 | 2)
    make_octa_sphere(ROMFS_PROPS, "enemy_orb", 0.28, (255, 120, 185, 255), subdivisions=1, blend_mode=0, flags=1)
    make_octa_sphere(ROMFS_PROPS, "bounce_hitter", 0.52, (255, 185, 95, 255), subdivisions=0, blend_mode=0, flags=1)
    make_octa_sphere(ROMFS_PROPS, "hp_hitable", 0.36, (255, 125, 160, 255), subdivisions=0, blend_mode=0, flags=1)
    make_torus_ring(ROMFS_PROPS, "trial_gate", 1.7, 0.14, (255, 220, 95, 225))
    fw_tex = tex_idx.get("/Game/MatTex/Textures/T_GridChecker_A", -1)
    make_force_wall(ROMFS_PROPS, fw_tex)

    convert_static_prop("save_crystal", "Meshes/Environment/Props/save_crystal.uasset", mat_db, ROMFS_PROPS, default_color=(242, 252, 255, 255), flags=0, scale_override=0.62)
    convert_static_prop("small_key", "Meshes/Environment/Props/smallKey.uasset", mat_db, ROMFS_PROPS, default_color=(215, 230, 250, 255), flags=1)
    convert_static_prop("big_key", "Meshes/Environment/Props/bigKey.uasset", mat_db, ROMFS_PROPS, default_color=(255, 212, 85, 255), flags=1)
    convert_static_prop("locked_door", "Maps/_GENERATED/rittz/Lockeddoor.uasset", mat_db, ROMFS_PROPS)
    convert_static_prop("door_lock", "Meshes/Environment/Props/lock.uasset", mat_db, ROMFS_PROPS, default_color=(230, 200, 120, 255))
    convert_static_prop("axe_swing", "Meshes/Environment/axeSwingPart.uasset", mat_db, ROMFS_PROPS, default_color=(150, 155, 175, 255))
    convert_static_prop("axe_top", "Meshes/Environment/axeTopDiamond.uasset", mat_db, ROMFS_PROPS, default_color=(135, 138, 155, 255))
    convert_static_prop("stalactite", "Meshes/Environment/stalactite.uasset", mat_db, ROMFS_PROPS,
                        mat_key="/Game/MatTex/Materials/Env/M64_CavesLocal")
    convert_static_prop("chain_plane", "Meshes/Environment/Props/chainPlane.uasset", mat_db, ROMFS_PROPS, flags=4)
    convert_static_prop("climb_pole", "Meshes/Environment/BlockoutMeshes/SM_Cylinder.uasset", mat_db, ROMFS_PROPS, default_color=(145, 125, 105, 255))
    convert_static_prop("moving_block", "Maps/_GENERATED/rittz/SM_WideBox.uasset", mat_db, ROMFS_PROPS,
                        mat_key="/Game/MatTex/Materials/Env/M64_LocalFenceSmall")  # the material the switch and trial blocks use
    convert_static_prop("first_mirror", "Meshes/Environment/Props/firstMirror.uasset", mat_db, ROMFS_PROPS, default_color=(235, 215, 165, 255), flags=1)
    convert_static_prop("rest_chair", "Maps/_GENERATED/rittz/Cylinder_80E0306B.uasset", mat_db, ROMFS_PROPS,
                        scale_override=(1.0, 1.0, 1.1), mat_key="/Game/MatTex/Materials/Env/M64_WoodLocal")
    convert_static_prop("breakable_block", "Maps/_GENERATED/rittz/Box_D2745303.uasset", mat_db, ROMFS_PROPS, default_color=(210, 165, 140, 255))
    if not (ROMFS_PROPS / "breakable_block.p3sm").exists():
        make_octa_sphere(ROMFS_PROPS, "breakable_block", 0.9, (210, 165, 140, 255), subdivisions=0, flags=0)

    convert_skel_as_static_prop("main_weapon", "Meshes/Characters/mainWeapon.uasset", ROMFS_PROPS, color_rgba=(245, 248, 255, 255), flags=1, align_skel_forward=True)
    convert_skel_as_static_prop("keeper_sword", "Meshes/Skeletal/Material/keeper_Sword.uasset", ROMFS_PROPS, color_rgba=(220, 210, 235, 255), align_skel_forward=True)
    convert_skel_as_static_prop("lever", "Meshes/Environment/Props/SK_leverArmatture.uasset", ROMFS_PROPS, color_rgba=(235, 195, 115, 255))
    convert_skel_as_static_prop("megadoor", "Meshes/Environment/Props/SK_Megadoor.uasset", ROMFS_PROPS, color_rgba=(185, 150, 95, 255))
    return {"count": len(list(ROMFS_PROPS.glob("*.p3sm")))}


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=BUILD_DIR)
    ap.add_argument("--out-dir", type=Path, default=BUILD_DIR / "romfs")
    args = ap.parse_args()
    run(args.content_root, args.work_dir, args.out_dir)


if __name__ == "__main__":
    main()
