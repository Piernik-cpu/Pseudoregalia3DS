#!/usr/bin/env python3
"""Offline UE5.1 .umap + StaticMesh compiler -> .p3z (P3Z1 v2) + dialogues.bin (P3DL)."""

from __future__ import annotations

import argparse
import json
import math
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path
import numpy as np

sys.path.insert(0, str(Path(__file__).parent))
from ue5_parser import BinaryReader, UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
BUILD_DIR = Path("build")
ROMFS_ZONES = BUILD_DIR / "romfs/zones"
ROMFS_DATA = BUILD_DIR / "romfs/data"

SKIP_MESH_NAMES = {"Fog_Box", "SM_SkySphere", "Sphere", "Plane_Trigger"}

# Dynamic actor classes excluded from static world chunks & static BVH
DYNAMIC_OWNER_PREFIXES = (
    "BP_HazardAxe",
    "BP_BreakableWall",
    "BP_BreakFloor",
    "BP_Stalactite",
    "BP_BounceHitter",
    "BP_TrialPlatform",
    "BP_TrialGate",
    "BP_LockDoor",
    "BP_SavePoint",
    "BP_RestChair",
    "BP_GenericKey",
    "BP_HealthPiece",
    "BP_SwA_StaticMesh",
    "BP_TimeTrial",
    "BP_CutAndDropPlatform",
    "BP_JumpBubble",
    "BP_HpHitable",
    "BP_UpgradeBase",
    "BP_HitSwitch",
    "BP_NPC",
    "BP_EncounterManager",
    "BP_EncounterTrigger",
    "BP_Trigger",
    "BP_MapVolume",
    "BP_SafeZone",
    "BP_TransitionZone",
    "BP_LightShaft",
    "BP_LightTransition",
    "BP_HazardZone",
)

AMB_DEFAULTS = {
    "Intensity": 0.6,
    "Color": [1.0, 0.9488, 0.8698, 1.0],
    "VertexNormalInfluence": 0.5,
    "FogColor": [0.038, 0.031, 0.099, 1.0],
    "FogDensity": 0.8,
    "FogStartDistance": 800.0,
    "FogFadeLength": 4500.0,
    "ShadeColor": [0.018, 0.012, 0.052, 0.0],
}

# Prop mesh IDs matching PropMeshCache in src/prop_mesh.h
PROP_IDS = {
    "none": -1,
    "sky_sphere": 0,
    "upgrade_orb": 1,
    "jump_bubble": 2,
    "silver_orb": 3,
    "enemy_orb": 4,
    "bounce_hitter": 5,
    "hp_hitable": 6,
    "trial_gate": 7,
    "force_wall": 8,
    "save_crystal": 9,
    "small_key": 10,
    "big_key": 11,
    "locked_door": 12,
    "door_lock": 13,
    "axe_swing": 14,
    "axe_top": 15,
    "stalactite": 16,
    "chain_plane": 17,
    "climb_pole": 18,
    "moving_block": 19,
    "first_mirror": 20,
    "rest_chair": 21,
    "breakable_block": 22,
    "main_weapon": 23,
    "keeper_sword": 24,
    "lever": 25,
    "megadoor": 26,
}

# For a mesh with no material at all (one Theatre doorway): the brick used by the wall next to it
EMPTY_MESH_MATERIAL = "/Game/MatTex/Materials/Env/Walls/M64_DarkTriBricks"

# Mesh and scale that BP_RestChair gives to its seat; a map only stores what it changes
REST_CHAIR_MESH = "/Game/Maps/_GENERATED/rittz/Cylinder_80E0306B"
REST_CHAIR_SCALE = [1.0, 1.0, 1.1]

RICH_TAG_RE = re.compile(r"\[[^\]]*\]\(([^)]*)\)")


def clean_dialogue_text(s: str) -> str:
    s = str(s).replace("\r\n", "\n").replace("\r", "\n")
    s = RICH_TAG_RE.sub(r"\1", s)
    return s.strip()


def lin_to_srgb_byte(c: float) -> int:
    c = max(0.0, min(1.0, float(c)))
    return int(round((c ** (1.0 / 2.2)) * 255.0))


def ue_to_engine_pos(ux: float, uy: float, uz: float) -> tuple[float, float, float]:
    return (uy * 0.01, uz * 0.01, -ux * 0.01)


def ue_rotator_matrix(pitch_deg: float, yaw_deg: float, roll_deg: float) -> np.ndarray:
    p = math.radians(pitch_deg)
    y = math.radians(yaw_deg)
    r = math.radians(roll_deg)
    cp, sp = math.cos(p), math.sin(p)
    cy, sy = math.cos(y), math.sin(y)
    cr, sr = math.cos(r), math.sin(r)
    return np.array(
        [
            [cp * cy, sr * sp * cy - cr * sy, -(cr * sp * cy + sr * sy)],
            [cp * sy, sr * sp * sy + cr * cy, cy * sr - cr * sp * sy],
            [sp, -sr * cp, cr * cp],
        ],
        dtype=np.float64,
    )


def make_transform(loc, rot, scale) -> np.ndarray:
    m = np.eye(4, dtype=np.float64)
    m[:3, :3] = ue_rotator_matrix(rot[0], rot[1], rot[2]) @ np.diag([scale[0], scale[1], scale[2]])
    m[:3, 3] = [loc[0], loc[1], loc[2]]
    return m


def load_static_mesh(uasset_path: Path) -> dict | None:
    pkg = UEPackage(uasset_path)
    ex = next((e for e in pkg.exports if pkg.export_class_name(e) == "StaticMesh"), None)
    if ex is None:
        return None
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    blob = pkg.full_bytes[r.pos : end]

    pos_off = -1
    nverts = 0
    for i in range(0, len(blob) - 16):
        s1, n1, s2, n2 = struct.unpack_from("<IIII", blob, i)
        if s1 == 12 and s2 == 12 and 3 <= n1 <= 500000 and n1 == n2:
            pos_off = i
            nverts = n1
            break
    if pos_off < 0:
        return None

    positions = np.frombuffer(blob, dtype=np.float32, count=nverts * 3, offset=pos_off + 16).reshape((nverts, 3))
    after_pos = pos_off + 16 + nverts * 12
    _sf, num_uvs, nv2, full_uv, high_tan = struct.unpack_from("<HIIII", blob, after_pos)
    tan_off = after_pos + 18
    tan_es, tan_ne = struct.unpack_from("<II", blob, tan_off)
    tan_data_off = tan_off + 8
    normals = np.zeros((nverts, 3), dtype=np.float32)
    if high_tan == 0 and tan_es == 8:
        tan_raw = np.frombuffer(blob, dtype=np.int8, count=nverts * 8, offset=tan_data_off).reshape((nverts, 8))
        normals[:, 0] = tan_raw[:, 4] / 127.0
        normals[:, 1] = tan_raw[:, 5] / 127.0
        normals[:, 2] = tan_raw[:, 6] / 127.0
    else:
        normals[:, 2] = 1.0

    uv_off = tan_data_off + tan_es * tan_ne
    uv_es, uv_ne = struct.unpack_from("<II", blob, uv_off)
    uv_data_off = uv_off + 8
    uvs = np.zeros((nverts, 2), dtype=np.float32)
    expected_uv_bytes = nverts * num_uvs * (8 if full_uv else 4)
    if num_uvs >= 1 and uv_es * uv_ne >= expected_uv_bytes:
        if full_uv == 0:
            uv_raw = np.frombuffer(blob, dtype=np.float16, count=nverts * 2 * num_uvs, offset=uv_data_off).reshape((nverts, num_uvs, 2))
            uvs[:] = uv_raw[:, 0, :].astype(np.float32)
        else:
            uv_raw = np.frombuffer(blob, dtype=np.float32, count=nverts * 2 * num_uvs, offset=uv_data_off).reshape((nverts, num_uvs, 2))
            uvs[:] = uv_raw[:, 0, :]

    after_uv = uv_data_off + uv_es * uv_ne
    _csf, _col_stride, col_nv = struct.unpack_from("<HII", blob, after_uv)
    after_col = after_uv + 10
    if col_nv > 0:
        c_es, c_ne = struct.unpack_from("<II", blob, after_col)
        after_col += 8 + c_es * c_ne

    b32, _ib_es, ib_nb = struct.unpack_from("<III", blob, after_col)
    ib_data_off = after_col + 12
    if b32:
        indices = np.frombuffer(blob, dtype=np.uint32, count=ib_nb // 4, offset=ib_data_off)
    else:
        indices = np.frombuffer(blob, dtype=np.uint16, count=ib_nb // 2, offset=ib_data_off).astype(np.uint32)

    total_tris = len(indices) // 3
    sections = []
    for nsec in range(1, 32):
        cand = pos_off - 14 - 40 * nsec - 4
        if cand >= 0 and struct.unpack_from("<I", blob, cand)[0] == nsec:
            parsed = []
            tri_sum = 0
            valid = True
            for si in range(nsec):
                mat_idx, first_idx, ntris, _minv, _maxv, en_col, _shad, _fo, _rt, _df = struct.unpack_from(
                    "<10I", blob, cand + 4 + si * 40
                )
                if ntris > total_tris or first_idx + ntris * 3 > len(indices):
                    valid = False
                    break
                parsed.append((mat_idx, first_idx, ntris, bool(en_col)))
                tri_sum += ntris
            if valid and tri_sum == total_tris:
                sections = parsed
                break
    if not sections:
        sections = [(0, 0, total_tris, True)]

    mat_names = []
    for sm_entry in (props.get("StaticMaterials") or []):
        if isinstance(sm_entry, dict):
            mi = sm_entry.get("MaterialInterface", {})
            ref = mi.get("ref", 0) if isinstance(mi, dict) else 0
            if ref < 0 and (-ref - 1) < len(pkg.imports):
                mat_names.append(pkg.resolve_index(pkg.imports[-ref - 1]["outer_index"]))
            else:
                mat_names.append(mi.get("name", "Default"))
        else:
            mat_names.append("Default")

    return {
        "positions": positions,
        "normals": normals,
        "uvs": uvs,
        "indices": indices,
        "sections": sections,
        "materials": mat_names,
    }


def build_bvh(col_tris: list) -> tuple[list, list]:
    if not col_tris:
        return [], []
    centroids = np.array([(t[0] + t[1] + t[2]) / 3.0 for t in col_tris], dtype=np.float32)
    tri_mins = np.array([np.minimum(np.minimum(t[0], t[1]), t[2]) for t in col_tris], dtype=np.float32)
    tri_maxs = np.array([np.maximum(np.maximum(t[0], t[1]), t[2]) for t in col_tris], dtype=np.float32)
    order = np.arange(len(col_tris), dtype=np.int32)
    nodes = []
    NUM_BINS = 12
    INF_POS = np.array([1e30, 1e30, 1e30], dtype=np.float32)
    INF_NEG = np.array([-1e30, -1e30, -1e30], dtype=np.float32)

    def surf_area(bmin: np.ndarray, bmax: np.ndarray) -> float:
        e = np.maximum(bmax - bmin, 0.0)
        return float(e[0] * e[1] + e[1] * e[2] + e[2] * e[0])

    def recurse(start: int, end: int) -> int:
        node_idx = len(nodes)
        nodes.append(None)
        idxs = order[start:end]
        bmin = tri_mins[idxs].min(axis=0)
        bmax = tri_maxs[idxs].max(axis=0)
        count = end - start
        if count <= 14:
            nodes[node_idx] = (bmin, bmax, start, count, 0)
            return node_idx

        c_sub = centroids[idxs]
        cmin = c_sub.min(axis=0)
        cmax = c_sub.max(axis=0)
        cext = cmax - cmin

        best_cost = 1e30
        best_axis = -1
        best_split_val = 0.0

        # Binned SAH across all 3 axes to minimize overlapping bounding boxes
        for axis in range(3):
            if cext[axis] < 1e-4:
                continue
            scale = NUM_BINS / float(cext[axis])
            bins = np.clip(((c_sub[:, axis] - cmin[axis]) * scale).astype(np.int32), 0, NUM_BINS - 1)
            bin_cnt = np.zeros(NUM_BINS, dtype=np.int32)
            bin_min = np.tile(INF_POS, (NUM_BINS, 1))
            bin_max = np.tile(INF_NEG, (NUM_BINS, 1))
            tmins = tri_mins[idxs]
            tmaxs = tri_maxs[idxs]
            for b in range(NUM_BINS):
                m = (bins == b)
                if np.any(m):
                    bin_cnt[b] = int(np.count_nonzero(m))
                    bin_min[b] = tmins[m].min(axis=0)
                    bin_max[b] = tmaxs[m].max(axis=0)

            l_cnt = np.zeros(NUM_BINS - 1, dtype=np.int32)
            l_area = np.zeros(NUM_BINS - 1, dtype=np.float32)
            cur_min = INF_POS.copy()
            cur_max = INF_NEG.copy()
            cur_n = 0
            for b in range(NUM_BINS - 1):
                if bin_cnt[b] > 0:
                    cur_n += int(bin_cnt[b])
                    cur_min = np.minimum(cur_min, bin_min[b])
                    cur_max = np.maximum(cur_max, bin_max[b])
                l_cnt[b] = cur_n
                l_area[b] = surf_area(cur_min, cur_max) if cur_n > 0 else 0.0

            cur_min = INF_POS.copy()
            cur_max = INF_NEG.copy()
            cur_n = 0
            for b in range(NUM_BINS - 1, 0, -1):
                if bin_cnt[b] > 0:
                    cur_n += int(bin_cnt[b])
                    cur_min = np.minimum(cur_min, bin_min[b])
                    cur_max = np.maximum(cur_max, bin_max[b])
                lc = int(l_cnt[b - 1])
                if lc > 0 and cur_n > 0:
                    cost = float(l_area[b - 1]) * lc + surf_area(cur_min, cur_max) * cur_n
                    if cost < best_cost:
                        best_cost = cost
                        best_axis = axis
                        best_split_val = float(cmin[axis]) + (b / scale)

        if best_axis >= 0:
            left_mask = c_sub[:, best_axis] < best_split_val
            mid_rel = int(np.count_nonzero(left_mask))
            if 0 < mid_rel < count:
                order[start:end] = np.concatenate((idxs[left_mask], idxs[~left_mask]))
                mid = start + mid_rel
            else:
                best_axis = -1

        if best_axis < 0:
            extent = bmax - bmin
            axis = int(np.argmax(extent))
            if extent[axis] < 1e-4:
                nodes[node_idx] = (bmin, bmax, start, count, 0)
                return node_idx
            perm = np.argsort(c_sub[:, axis], kind="quicksort")
            order[start:end] = idxs[perm]
            mid = start + count // 2

        left = recurse(start, mid)
        right = recurse(mid, end)
        assert (right - node_idx) <= 65535, f"BVH rightOffset overflow: {right - node_idx}"
        nodes[node_idx] = (bmin, bmax, left, 0, right - node_idx)
        return node_idx

    recurse(0, len(order))
    return [col_tris[int(i)] for i in order], nodes


def make_actor_rec(atype=0, sub=0, flags=0, prop_id=-1, links=(-1, -1, -1, -1),
                   pos=(0.0, 0.0, 0.0), rot=(0.0, 0.0, 0.0), scale=(1.0, 1.0, 1.0),
                   extent=(1.0, 1.0, 1.0), delta=(0.0, 0.0, 0.0),
                   fparam=(0.0, 0.0, 0.0, 0.0), iparam=(0, 0), tag="", param=""):
    return {
        "type": int(atype), "sub": int(sub), "flags": int(flags), "prop_id": int(prop_id),
        "links": [int(x) for x in links],
        "pos": list(pos), "rot": list(rot), "scale": list(scale),
        "extent": list(extent), "delta": list(delta),
        "fparam": [float(x) for x in fparam], "iparam": [int(x) for x in iparam],
        "tag": str(tag)[:31], "param": str(param)[:31],
    }


def convert_zone(zone_name: str, mat_db: dict, dialogues_out: list[tuple[str, str]]):
    ROMFS_ZONES.mkdir(parents=True, exist_ok=True)
    umap_path = CONTENT_ROOT / "Maps" / f"{zone_name}.umap"
    umap = UEPackage(umap_path)

    exp_map = {ex["index"]: ex for ex in umap.exports}
    exp_props: dict[int, dict] = {}
    for ex in umap.exports:
        cn = umap.export_class_name(ex)
        if cn in ("StaticMeshComponent", "SceneComponent", "BillboardComponent", "CapsuleComponent", "BoxComponent", "ArrowComponent") or cn.startswith(("BP_", "PlayerStart", "PRJ_")):
            r = BinaryReader(umap.full_bytes, ex["serial_offset"])
            try:
                exp_props[ex["index"]] = umap.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
            except Exception:
                exp_props[ex["index"]] = {}

    # Seats changed by the map (a hay bale, another material) are baked into the zone; hidden ones are not drawn at all
    changed_seats: set[int] = set()
    seatless_chairs: set[int] = set()
    for ex in umap.exports:
        owner = exp_map.get(ex["outer_index"])
        if umap.export_class_name(ex) != "StaticMeshComponent" or not owner or "BP_RestChair" not in umap.export_class_name(owner):
            continue
        seat = exp_props[ex["index"]]
        seat.setdefault("RelativeScale3D", REST_CHAIR_SCALE)
        if "StaticMesh" in seat or "OverrideMaterials" in seat:
            changed_seats.add(ex["index"])
        if ex["index"] in changed_seats or seat.get("bHiddenInGame", False):
            seatless_chairs.add(owner["index"])

    def get_world_transform(exp_idx: int, depth: int = 0) -> np.ndarray:
        if exp_idx <= 0 or depth > 12:
            return np.eye(4, dtype=np.float64)
        props = exp_props.get(exp_idx, {})
        loc = props.get("RelativeLocation") or [0.0, 0.0, 0.0]
        rot = props.get("RelativeRotation") or [0.0, 0.0, 0.0]
        scale = props.get("RelativeScale3D") or [1.0, 1.0, 1.0]
        local_m = make_transform(loc, rot, scale)
        ap = props.get("AttachParent", {})
        if isinstance(ap, dict) and ap.get("ref", 0) > 0:
            return get_world_transform(ap["ref"], depth + 1) @ local_m
        return local_m

    def resolve_material_ref(ref: int, depth: int = 0) -> str | None:
        """Material path of an import, or of the parent of an instance stored inside the map."""
        if ref < 0 and (-ref - 1) < len(umap.imports):
            return umap.resolve_index(umap.imports[-ref - 1]["outer_index"])
        inst = exp_map.get(ref) if ref > 0 and depth < 8 else None
        if inst is None:
            return None
        r = BinaryReader(umap.full_bytes, inst["serial_offset"])
        parent = umap.read_property_list(r, inst["serial_offset"] + inst["serial_size"]).get("Parent")
        return resolve_material_ref(parent.get("ref", 0), depth + 1) if isinstance(parent, dict) else None

    def actor_label(ex: dict) -> str:
        owner = exp_map.get(ex["outer_index"])
        return owner["object_name"] if owner else ex["object_name"]

    def world_box_extent(wm: np.ndarray, b_ext, b_scl, min_xz: float = 1.5, min_y: float = 1.0) -> tuple[float, float, float]:
        local_ext = np.array([abs(float(b_ext[0]) * float(b_scl[0])),
                              abs(float(b_ext[1]) * float(b_scl[1])),
                              abs(float(b_ext[2]) * float(b_scl[2]))], dtype=np.float64)
        world_ext_ue = np.abs(wm[:3, :3]) @ local_ext
        return (
            max(min_xz, float(world_ext_ue[1]) * 0.01),
            max(min_y,  float(world_ext_ue[2]) * 0.01),
            max(min_xz, float(world_ext_ue[0]) * 0.01),
        )

    def get_actor_pos_rot_scl(props_dict):
        rc = props_dict.get("RootComponent", {})
        rc_idx = rc.get("ref", 0) if isinstance(rc, dict) else 0
        wm = get_world_transform(rc_idx)
        pos = ue_to_engine_pos(*wm[:3, 3])
        rc_props = exp_props.get(rc_idx, {})
        r_ue = rc_props.get("RelativeRotation") or [0.0, 0.0, 0.0]
        s_ue = rc_props.get("RelativeScale3D") or [1.0, 1.0, 1.0]
        rot = (math.radians(r_ue[0]), math.radians(-r_ue[1]), math.radians(r_ue[2]))
        scl = (abs(float(s_ue[1])), abs(float(s_ue[2])), abs(float(s_ue[0])))
        return pos, rot, scl, wm

    # --- 1. Parse Ambience, SkySphere, Vertex Lights, LightTransitions, LightShafts ---
    amb_props = {}
    svls = []  # (pos_eng_np3, col_lin_np3, intensity, radius_m)
    light_transitions = []
    light_shaft_exports = []
    for ex in umap.exports:
        cn = umap.export_class_name(ex)
        pr = exp_props.get(ex["index"], {})
        if cn == "BP_Ambience_C":
            amb_props = pr
        elif cn == "BP_StaticVertexLight_C":
            pos, _, _, _ = get_actor_pos_rot_scl(pr)
            lc = pr.get("LightColor") or [1.0, 1.0, 1.0, 1.0]
            intensity = float(pr.get("Intensity", 3.0))
            radius_m = max(1.0, float(pr.get("Radius", 600.0)) * 0.01)
            svls.append((np.array(pos, dtype=np.float32), np.array(lc[:3], dtype=np.float32), intensity, radius_m))
        elif cn == "BP_LightTransition_C":
            pos, _, _, wm = get_actor_pos_rot_scl(pr)
            to_dark = pr.get("toDark", {})
            b_idx = to_dark.get("ref", 0) if isinstance(to_dark, dict) else 0
            bpr = exp_props.get(b_idx, {})
            bext = bpr.get("BoxExtent") or [400.0, 400.0, 400.0]
            b_scl = bpr.get("RelativeScale3D") or [1.0, 1.0, 1.0]
            ex_x, ex_y, ex_z = world_box_extent(wm, bext, b_scl, min_xz=2.0, min_y=2.0)
            tgt = float(pr.get("2Target", pr.get("target", 0.05)))
            light_transitions.append((pos, (ex_x, ex_y, ex_z), tgt))
        elif cn == "BP_LightShaft_C":
            light_shaft_exports.append((ex, pr))

    has_sky_sphere = any(
        imp["class_name"] == "StaticMesh" and "SM_SkySphere" in imp["object_name"]
        for imp in umap.imports
    )
    key_lin = np.array((amb_props.get("Color") or AMB_DEFAULTS["Color"])[:3], dtype=np.float32)
    shade_lin = np.array((amb_props.get("ShadeColor") or AMB_DEFAULTS["ShadeColor"])[:3], dtype=np.float32)
    fog_lin = np.array((amb_props.get("FogColor") or AMB_DEFAULTS["FogColor"])[:3], dtype=np.float32)
    amb_int = float(amb_props.get("Intensity", AMB_DEFAULTS["Intensity"]))
    vni = float(amb_props.get("VertexNormalInfluence", AMB_DEFAULTS["VertexNormalInfluence"]))
    fog_density = float(amb_props.get("FogDensity", AMB_DEFAULTS["FogDensity"]))
    fog_start = float(amb_props.get("FogStartDistance", AMB_DEFAULTS["FogStartDistance"])) * 0.01
    fog_fade = float(amb_props.get("FogFadeLength", AMB_DEFAULTS["FogFadeLength"])) * 0.01
    fog_end = fog_start + fog_fade
    far_z = max(115.0, min(170.0, fog_end + 15.0))

    fog_srgb = [lin_to_srgb_byte(fog_lin[c]) for c in range(3)]
    key_srgb = [lin_to_srgb_byte(key_lin[c]) for c in range(3)]
    shade_srgb = [lin_to_srgb_byte(shade_lin[c]) for c in range(3)]
    zone_flags = (1 if has_sky_sphere else 0) | (2 if light_transitions else 0)

    # --- 2. Material Table Builder ---
    mat_list: list[dict] = []
    mat_to_id: dict[str, int] = {}

    def get_mat_id(mat_key: str) -> int:
        if mat_key in mat_to_id:
            return mat_to_id[mat_key]
        info = mat_db.get(mat_key) or {}
        tex_id = int(info.get("tex_id", -1))
        col_lin = [float(x) for x in (info.get("color") or [1.0, 1.0, 1.0, 1.0])[:4]]
        if str(info.get("tex_path")).endswith("/sidewaysGradient"):
            # The light bridge uses this black and white texture as an opacity mask, not as a color
            tex_id, col_lin = -1, [*col_lin[:3], 0.75]
        bm_str = str(info.get("blend_mode", "BLEND_Opaque"))
        bm = 2 if ("Translucent" in bm_str or "Additive" in bm_str) else (1 if "Masked" in bm_str else 0)
        if bm == 1 and not info.get("has_alpha", False):
            bm = 0
        ts = 1 if info.get("two_sided", False) else 0
        unlit = bool(info.get("unlit", False))
        additive = bool(info.get("additive", False))
        uv_scr = info.get("uv_scroll") or [0.0, 0.0]
        mflags = (1 if unlit else 0) | (2 if additive else 0) | (4 if (uv_scr[0] != 0.0 or uv_scr[1] != 0.0) else 0)
        world_aligned = bool(info.get("world_aligned", False))
        xyz_raw = info.get("xyz_size") or [600.0, 600.0, 600.0]
        xyz_size_m = [max(0.1, float(x) * 0.01) for x in xyz_raw[:3]]
        mid = len(mat_list)
        mat_list.append({
            "tex_id": tex_id,
            "blend": bm,
            "two_sided": ts,
            "tint_lin": col_lin[:3],
            "tint_a": max(0, min(255, int(col_lin[3] * 255))) if len(col_lin) > 3 else 255,
            "tint_srgb": [lin_to_srgb_byte(col_lin[0]), lin_to_srgb_byte(col_lin[1]), lin_to_srgb_byte(col_lin[2]), max(0, min(255, int(col_lin[3] * 255))) if len(col_lin) > 3 else 255],
            "flags": mflags,
            "uv_scroll_u": int(round(uv_scr[0] * 1000.0)),
            "uv_scroll_v": int(round(uv_scr[1] * 1000.0)),
            "unlit": unlit,
            "world_aligned": world_aligned,
            "xyz_size_m": xyz_size_m,
        })
        mat_to_id[mat_key] = mid
        return mid

    # --- 3. Collect Rich 128B Actors & Link Tables ---
    spawn_pos = (0.0, 2.0, 0.0)
    spawn_yaw = 0.0
    has_default_spawn = False
    actors: list[dict] = []
    ue_ref_to_actor_idx: dict[int, int] = {}
    pending_switch_links: list[tuple[int, list[int]]] = []
    pending_trials: list[tuple[int, int, int, list[int], list[int]]] = []
    encounter_idx_map: dict[int, int] = {}

    for ex in umap.exports:
        cn = umap.export_class_name(ex)
        props = exp_props.get(ex["index"], {})
        if cn == "PlayerStart":
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            rc_idx = props.get("RootComponent", {}).get("ref", 0) if isinstance(props.get("RootComponent"), dict) else 0
            r_ue = exp_props.get(rc_idx, {}).get("RelativeRotation") or [0.0, 0.0, 0.0]
            yaw_eng = math.atan2(math.sin(math.pi - math.radians(r_ue[1])), math.cos(math.pi - math.radians(r_ue[1])))
            rot = (rot[0], yaw_eng, rot[2])
            ptag = str(props.get("PlayerStartTag", "Start"))
            if not has_default_spawn or ptag.lower() == "gamestart":
                spawn_pos = pos
                spawn_yaw = yaw_eng
                if ptag.lower() == "gamestart":
                    has_default_spawn = True
            actors.append(make_actor_rec(0, 0, 0, -1, pos=pos, rot=rot, extent=(0.5, 1.0, 0.5), tag=ptag))
        elif "BP_TransitionZone" in cn:
            pos, rot, _, wm = get_actor_pos_rot_scl(props)
            lvl = props.get("Level", {})
            tzone = lvl.get("asset_path", "").split(".")[-1] if isinstance(lvl, dict) else "Zone"
            stag = str(props.get("startTag", ""))
            box_ref = props.get("Box", {})
            b_idx = box_ref.get("ref", 0) if isinstance(box_ref, dict) else 0
            b_props = exp_props.get(b_idx, {})
            b_scale = b_props.get("RelativeScale3D") or [1.0, 1.0, 1.0]
            b_ext = b_props.get("BoxExtent") or [100.0, 100.0, 150.0]
            ex_x, ex_y, ex_z = world_box_extent(wm, b_ext, b_scale, min_xz=1.5, min_y=1.5)
            idx = len(actors)
            actors.append(make_actor_rec(1, 0, 0, -1, pos=pos, rot=rot, extent=(ex_x, ex_y, ex_z), tag=tzone, param=stag))
            ue_ref_to_actor_idx[ex["index"]] = idx
            if zone_name == "Zone_Tower" and stag.lower() == "chamberstart":
                # Inject 5-Major-Key Great Door blocking PrincessChambers transition!
                actors.append(make_actor_rec(22, 0, 0, PROP_IDS["megadoor"], pos=pos, rot=rot, extent=(3.0, 4.5, 1.2), tag="GreatDoor"))
        elif "BP_SavePoint" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            actors.append(make_actor_rec(2, 0, 0, PROP_IDS["save_crystal"], pos=pos, rot=rot, extent=(0.8, 1.2, 0.8), tag=ex["object_name"]))
        elif "BP_RestChair" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            seat_prop = PROP_IDS["none" if ex["index"] in seatless_chairs else "rest_chair"]
            actors.append(make_actor_rec(2, 1, 0, seat_prop, pos=pos, rot=rot, extent=(0.9, 1.0, 0.9), tag=ex["object_name"]))
        elif "BP_UpgradeBase" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            uid = int(props.get("ID", 0))
            ud = props.get("upgradeData", {})
            dname = next((v for k, v in ud.items() if k.startswith("DisplayName")), ex["object_name"]) if isinstance(ud, dict) else ex["object_name"]
            idx = len(actors)
            actors.append(make_actor_rec(3, 0, 0, PROP_IDS["upgrade_orb"], pos=pos, rot=rot, extent=(0.8, 0.8, 0.8), iparam=(uid, 0), tag=dname))
            ue_ref_to_actor_idx[ex["index"]] = idx
        elif "BP_LockDoor" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            actors.append(make_actor_rec(4, 0, 0, PROP_IDS["locked_door"], pos=pos, rot=rot, extent=(1.8, 2.6, 0.7), tag=ex["object_name"]))
        elif "BP_HitSwitch" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            one_time = 1 if props.get("oneTimeUse?", False) else 0
            refs = [r["ref"] for r in (props.get("associatedActors") or []) if isinstance(r, dict) and r.get("ref", 0) > 0]
            idx = len(actors)
            actors.append(make_actor_rec(5, 0, one_time, PROP_IDS["lever"], pos=pos, rot=rot, extent=(0.9, 1.0, 0.9), tag=ex["object_name"]))
            ue_ref_to_actor_idx[ex["index"]] = idx
            pending_switch_links.append((idx, refs))
        elif "BP_SwA_StaticMesh" in cn:
            pos, rot, scl, _ = get_actor_pos_rot_scl(props)
            sp = props.get("statePositions") or []
            delta = (0.0, 3.8, 0.0)
            if isinstance(sp, list) and len(sp) >= 2:
                t0 = sp[0].get("Translation", [0, 0, 0]) if isinstance(sp[0], dict) else [0, 0, 0]
                t1 = sp[1].get("Translation", [0, 0, 0]) if isinstance(sp[1], dict) else [0, 0, 0]
                delta = ue_to_engine_pos(t1[0] - t0[0], t1[1] - t0[1], t1[2] - t0[2])
            ext = (max(1.2, scl[0] * 1.2), max(1.0, scl[1] * 1.2), max(1.2, scl[2] * 1.2))
            idx = len(actors)
            actors.append(make_actor_rec(5, 1, 0, PROP_IDS["moving_block"], pos=pos, rot=rot, scale=scl, extent=ext, delta=delta, tag=ex["object_name"]))
            ue_ref_to_actor_idx[ex["index"]] = idx
        elif "BP_MapVolume" in cn:
            pos, rot, _, wm = get_actor_pos_rot_scl(props)
            box_ref = props.get("Box", {})
            b_idx = box_ref.get("ref", 0) if isinstance(box_ref, dict) else 0
            b_props = exp_props.get(b_idx, {})
            b_scale = b_props.get("RelativeScale3D") or [1.0, 1.0, 1.0]
            b_ext = b_props.get("BoxExtent") or [32.0, 32.0, 32.0]
            ex_x, ex_y, ex_z = world_box_extent(wm, b_ext, b_scale, min_xz=2.0, min_y=2.0)
            rid = str(props.get("roomID", 0))
            actors.append(make_actor_rec(6, 0, 0, -1, pos=pos, rot=rot, extent=(ex_x, ex_y, ex_z), tag=rid))
        elif "BP_ClimbPole" in cn:
            pos, rot, scl, _ = get_actor_pos_rot_scl(props)
            pole_h = max(2.0, 8.0 * scl[1])
            actors.append(make_actor_rec(7, 0, 0, PROP_IDS["climb_pole"], pos=pos, rot=rot, scale=(0.14, pole_h, 0.14), extent=(0.45, pole_h, 0.45), tag=ex["object_name"]))
        elif "BP_JumpBubble" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            actors.append(make_actor_rec(8, 0, 0, PROP_IDS["jump_bubble"], pos=pos, rot=rot, extent=(1.1, 1.1, 1.1), tag=ex["object_name"]))
        elif "BP_BreakableWall" in cn or "BP_BreakFloor" in cn:
            pos, rot, scl, _ = get_actor_pos_rot_scl(props)
            sub = 1 if "BreakFloor" in cn else 0
            base = (1.6, 0.5, 1.6) if sub == 1 else (1.5, 1.8, 0.8)
            ext = (base[0] * scl[0], base[1] * scl[1], base[2] * scl[2])
            actors.append(make_actor_rec(9, sub, 0, PROP_IDS["breakable_block"], pos=pos, rot=rot, scale=ext, extent=ext, tag=ex["object_name"]))
        elif "BP_Note" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            nid = str(props.get("NoteName", props.get("NoteRow", ex["object_name"])))
            actors.append(make_actor_rec(10, 0, 0, PROP_IDS["upgrade_orb"], pos=pos, rot=rot, extent=(0.7, 0.7, 0.7), tag=nid))
        elif "Enemy" in cn or "Hazemy" in cn or "hazemy" in cn or "PrincessBoss" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            sub = 0
            if "Horn" in cn: sub = 1
            elif "Maid" in cn: sub = 2
            elif "Statue" in cn: sub = 3
            elif "Keeper" in cn: sub = 10
            elif "Jumper" in cn: sub = 4
            elif "Floater" in cn: sub = 5
            elif "WardHand" in cn: sub = 6
            elif "WheelCrawler" in cn: sub = 7
            elif "PrincessBoss" in cn: sub = 8
            elif "WarpPoints" in cn: sub = 9
            actors.append(make_actor_rec(11, sub, 0, -1, pos=pos, rot=rot, extent=(0.5, 1.0, 0.5), tag=cn))
        elif "BP_HealthPiece" in cn or "BP_GenericKey" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            if "Key" in cn:
                kid = int(props.get("keyID", 0))
                pid = PROP_IDS["big_key"] if kid > 0 else PROP_IDS["small_key"]
                actors.append(make_actor_rec(12, 1 if kid == 0 else 2, 0, pid, pos=pos, rot=rot, extent=(0.8, 0.8, 0.8), iparam=(kid, 0), tag=ex["object_name"]))
            else:
                actors.append(make_actor_rec(12, 0, 0, PROP_IDS["upgrade_orb"], pos=pos, rot=rot, extent=(0.8, 0.8, 0.8), tag=ex["object_name"]))
        elif "BP_HazardAxe" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            length_m = max(2.0, float(props.get("length", 500.0)) * 0.01)
            delay = float(props.get("startDelay", 0.0))
            actors.append(make_actor_rec(13, 1, 0, PROP_IDS["axe_swing"], pos=pos, rot=rot, extent=(1.2, 1.2, 1.2), fparam=(length_m, delay, 2.0, 0.785), tag="HazardAxe"))
        elif "BP_Stalactite" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            actors.append(make_actor_rec(13, 2, 0, PROP_IDS["stalactite"], pos=pos, rot=rot, extent=(0.9, 1.6, 0.9), tag="Stalactite"))
        elif "BP_NPC" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            tw = props.get("textWindows") or []
            d_txt = "\n\n".join(clean_dialogue_text(t) for t in tw if clean_dialogue_text(t))
            did = -1
            if d_txt:
                did = len(dialogues_out)
                dialogues_out.append((ex["object_name"], d_txt))
            actors.append(make_actor_rec(14, 0, 0, -1, pos=pos, rot=rot, extent=(0.7, 1.4, 0.7), iparam=(did, 0), tag=ex["object_name"]))
        elif "BP_ExamineTextPopup" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            tw = props.get("textWindows") or []
            d_txt = "\n\n".join(clean_dialogue_text(t) for t in tw if clean_dialogue_text(t))
            did = -1
            if d_txt:
                did = len(dialogues_out)
                dialogues_out.append((ex["object_name"], d_txt))
            actors.append(make_actor_rec(14, 2, 0, -1, pos=pos, rot=rot, extent=(1.2, 1.2, 1.2), iparam=(did, int(props.get("readID", 0))), tag=str(props.get("popupPrompt", "EXAMINE"))))
        elif "BP_TimeTrial" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            gts = props.get("goalTimes") or [60.0, 40.0, 30.0]
            open_ord = 1 if props.get("openOrder?", False) else 0
            rw_ref = props.get("rewardRef", {}).get("ref", 0) if isinstance(props.get("rewardRef"), dict) else 0
            g_refs = [r["ref"] for r in (props.get("trialGates") or []) if isinstance(r, dict) and r.get("ref", 0) > 0]
            p_refs = [r["ref"] for r in (props.get("trialObjects") or []) if isinstance(r, dict) and r.get("ref", 0) > 0]
            t_idx = len(pending_trials)
            idx = len(actors)
            actors.append(make_actor_rec(14, 1, open_ord, PROP_IDS["save_crystal"], pos=pos, rot=rot, extent=(1.0, 1.3, 1.0),
                                         fparam=(float(gts[0]), float(gts[1]) if len(gts) > 1 else 40.0, float(gts[2]) if len(gts) > 2 else 30.0, float(len(g_refs))),
                                         iparam=(t_idx, -1), tag=ex["object_name"]))
            pending_trials.append((idx, t_idx, rw_ref, g_refs, p_refs))
        elif "BP_TrialGate" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            idx = len(actors)
            actors.append(make_actor_rec(15, 0, 0, PROP_IDS["trial_gate"], pos=pos, rot=rot, extent=(1.8, 1.8, 0.8), iparam=(-1, 0), tag=ex["object_name"]))
            ue_ref_to_actor_idx[ex["index"]] = idx
        elif "BP_TrialPlatform" in cn:
            pos, rot, scl, _ = get_actor_pos_rot_scl(props)
            idx = len(actors)
            actors.append(make_actor_rec(15, 1, 0, PROP_IDS["moving_block"], pos=pos, rot=rot, scale=scl, extent=(max(1.2, scl[0]), 0.5, max(1.2, scl[2])), iparam=(-1, 0), tag=ex["object_name"]))
            ue_ref_to_actor_idx[ex["index"]] = idx
        elif "BP_EncounterManager" in cn:
            pos, rot, _, wm = get_actor_pos_rot_scl(props)
            enc_id = len(encounter_idx_map) + 1
            encounter_idx_map[ex["index"]] = enc_id
            # Spawn ForceWalls aligned with fenceplane (spans UE5 X/Z -> Engine X/Y after +pi/2 - yaw_ue)
            for wi, wxf in enumerate(props.get("walls") or []):
                if not isinstance(wxf, dict): continue
                wt = wxf.get("Translation") or [0, 0, 0]
                wq = wxf.get("Rotation") or [0.0, 0.0, 0.0, 1.0]
                ws = wxf.get("Scale3D") or [10, 2, 10]
                wall_yaw_ue = 2.0 * math.atan2(float(wq[2]), float(wq[3]))
                wall_rot_y = rot[1] + (math.pi * 0.5) - wall_yaw_ue
                # Transform wall local offset into world UE coords
                w_ue = (wm[:3, :3] @ np.array(wt, dtype=np.float64)) + wm[:3, 3]
                wpos = list(ue_to_engine_pos(*w_ue))
                wext = (max(1.0, abs(float(ws[0])) * 0.5), max(1.5, abs(float(ws[2])) * 0.5), 0.35)
                wpos[1] += wext[1]  # fenceplane spans UE5 Z=[0, 1] upward from its base
                if zone_name == "ZONE_Dungeon" and enc_id == 1 and wi == 0 and wt == [0.0, 0.0, 0.0]:
                    wpos[0] -= 0.5  # Sit cleanly on the west balcony lip behind (57.0, 28.0, -7.5)
                actors.append(make_actor_rec(16, 0, 0, PROP_IDS["force_wall"], pos=tuple(wpos), rot=(0.0, wall_rot_y, 0.0), scale=(wext[0]*2, wext[1]*2, 1.0), extent=wext, iparam=(enc_id, 0), tag="ForceWall"))
            if zone_name == "ZONE_Dungeon" and enc_id == 1:
                # Place Strong Eyes on the unobstructed sunken boss arena floor facing west toward the player
                actors.append(make_actor_rec(11, 10, 0, -1, pos=(65.0, 25.0, -7.5), rot=(0.0, -math.pi * 0.5, 0.0), extent=(1.2, 2.5, 1.2), iparam=(enc_id, 0), tag="StrongEyes"))
                # Trigger covers x=56.77..71.77 (matches BP_EncounterTrigger_C_3 & triggers from balcony approach)
                actors.append(make_actor_rec(16, 1, 0, -1, pos=(64.27, 26.0, -7.5), rot=rot, extent=(7.5, 5.0, 12.0), iparam=(enc_id, 0), tag="EncTrigger"))
        elif "BP_SafeZones" in cn:
            pos, rot, _, wm = get_actor_pos_rot_scl(props)
            b_ref = props.get("Box", {})
            b_idx = b_ref.get("ref", 0) if isinstance(b_ref, dict) else 0
            b_pr = exp_props.get(b_idx, {})
            b_ext = b_pr.get("BoxExtent") or [200.0, 200.0, 100.0]
            b_scl = b_pr.get("RelativeScale3D") or [1.0, 1.0, 1.0]
            ex_x, ex_y, ex_z = world_box_extent(wm, b_ext, b_scl, min_xz=1.5, min_y=1.0)
            actors.append(make_actor_rec(17, 0, 0, -1, pos=pos, rot=rot, extent=(ex_x, ex_y, ex_z), tag="SafeZone"))
        elif "BP_BounceHitter" in cn:
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            actors.append(make_actor_rec(18, 0, 0, PROP_IDS["bounce_hitter"], pos=pos, rot=rot, extent=(0.8, 0.8, 0.8), tag="BounceHitter"))
        elif "BP_CutAndDropPlatform" in cn:
            pos, rot, scl, _ = get_actor_pos_rot_scl(props)
            cscl = (2.4 * scl[0], 0.4 * scl[1], 2.4 * scl[2])
            cext = (1.2 * scl[0], 0.3 * scl[1], 1.2 * scl[2])
            actors.append(make_actor_rec(19, 0, 0, PROP_IDS["breakable_block"], pos=pos, rot=rot, scale=cscl, extent=cext, delta=(0.0, -5.0, 0.0), tag="CutDrop"))
        elif "BP_HpHitable" in cn:
            outer_n = umap.resolve_index(ex["outer_index"])
            # BP_HpHitable is an ActorComponent attached to other BPs (BounceHitter, BreakableWall, etc.),
            # not a standalone world actor unless its outer is PersistentLevel.
            if "PersistentLevel" not in outer_n:
                continue
            pos, rot, _, _ = get_actor_pos_rot_scl(props)
            actors.append(make_actor_rec(20, 0, 0, PROP_IDS["hp_hitable"], pos=pos, rot=rot, extent=(0.6, 0.6, 0.6), tag="HpHitable"))

    # Resolve switch -> mover links
    for sw_idx, refs in pending_switch_links:
        lids = [-1, -1, -1, -1]
        k = 0
        for r in refs:
            if r in ue_ref_to_actor_idx and k < 4:
                lids[k] = ue_ref_to_actor_idx[r]
                k += 1
        actors[sw_idx]["links"] = lids

    # Resolve Time Trial links
    for tt_actor_idx, t_idx, rw_ref, g_refs, p_refs in pending_trials:
        actors[tt_actor_idx]["iparam"][1] = ue_ref_to_actor_idx.get(rw_ref, -1)
        for order_i, gr in enumerate(g_refs):
            if gr in ue_ref_to_actor_idx:
                actors[ue_ref_to_actor_idx[gr]]["iparam"] = [t_idx, order_i]
        for pr in p_refs:
            if pr in ue_ref_to_actor_idx:
                actors[ue_ref_to_actor_idx[pr]]["iparam"] = [t_idx, 0]

    # Inject Dungeon Intro Mirror near firstMirror StaticMeshActor if present
    if zone_name == "ZONE_Dungeon":
        for ex in umap.exports:
            if umap.export_class_name(ex) == "StaticMeshComponent":
                pr = exp_props.get(ex["index"], {})
                sr = pr.get("StaticMesh", {}).get("ref", 0) if isinstance(pr.get("StaticMesh"), dict) else 0
                if sr < 0 and (-sr - 1) < len(umap.imports) and "firstMirror" in umap.imports[-sr - 1]["object_name"]:
                    wm = get_world_transform(ex["index"])
                    mpos = ue_to_engine_pos(*wm[:3, 3])
                    actors.append(make_actor_rec(21, 0, 0, PROP_IDS["first_mirror"], pos=mpos, extent=(1.8, 2.5, 1.8), tag="IntroMirror"))
                    break

    # The port does not reproduce the size of switch and cut-down platforms, so a pit that needs one to be
    # crossed must stay walkable. Collect the space each platform takes in the original, in all its states.
    platform_boxes = []
    for ex in umap.exports:
        if not umap.export_class_name(ex).startswith(("BP_SwA_StaticMesh", "BP_CutAndDropPlatform")):
            continue
        props = exp_props.get(ex["index"], {})
        root_wm = get_actor_pos_rot_scl(props)[3]
        states = [st.get("Translation") or [0, 0, 0] for st in props.get("statePositions") or [] if isinstance(st, dict)]
        pts = []
        for comp in umap.exports:
            if comp["outer_index"] != ex["index"] or umap.export_class_name(comp) != "StaticMeshComponent":
                continue
            lo, hi = np.array([-150.0, -50.0, -150.0]), np.array([150.0, 50.0, 150.0])  # the Blueprint's own block
            sm = exp_props.get(comp["index"], {}).get("StaticMesh")
            path = resolve_material_ref(sm.get("ref", 0)) if isinstance(sm, dict) else None
            if path and path.startswith("/Game/") and (CONTENT_ROOT / f"{path[6:]}.uasset").exists():
                sm_pos = np.array(load_static_mesh(CONTENT_ROOT / f"{path[6:]}.uasset")["positions"], dtype=np.float64)
                lo, hi = sm_pos.min(axis=0), sm_pos.max(axis=0)
            cm = get_world_transform(comp["index"])
            for t in states or [[0, 0, 0]]:
                shift = root_wm[:3, :3] @ np.array(t, dtype=np.float64)
                for k in range(8):
                    c = [hi[a] if k >> a & 1 else lo[a] for a in range(3)]
                    pts.append(ue_to_engine_pos(*((cm @ np.array([*c, 1.0]))[:3] + shift)))
        if pts:
            platform_boxes.append((np.min(pts, axis=0), np.max(pts, axis=0)))

    # Hazard zones (pits, spikes): the game expects them after every other actor
    hazard_cards = []  # corners of the dark sheet that covers a pit
    for ex in umap.exports:
        props = exp_props.get(ex["index"], {})
        if not umap.export_class_name(ex).startswith("BP_HazardZone") or "Box" not in props:
            continue
        # Time trial hazards only exist while their trial runs
        if any("TrialObject" in str(c.get("name", "")) for c in props.get("InstanceComponents") or []):
            continue
        _, rot, _, wm = get_actor_pos_rot_scl(props)
        # The map only stores what differs from the Blueprint's own box
        b_pr = exp_props.get(props["Box"].get("ref", 0), {})
        b_ext = b_pr.get("BoxExtent") or [50.0, 50.0, 50.0]
        b_scl = b_pr.get("RelativeScale3D") or [5.0, 5.0, 1.0]
        b_loc = b_pr.get("RelativeLocation") or [0.0, 0.0, 50.0]
        pos = ue_to_engine_pos(*(wm @ np.array([*b_loc, 1.0]))[:3])
        yaw = 0.0
        if abs(rot[0]) < 1e-3 and abs(rot[2]) < 1e-3:
            yaw = rot[1]
            c, s = math.cos(-yaw), math.sin(-yaw)
            unyaw = np.eye(4)
            unyaw[:2, :2] = [[c, s], [-s, c]]
            wm = unyaw @ wm
        ext = world_box_extent(wm, b_ext, b_scl, min_xz=0.02, min_y=0.02)
        ca, sa = abs(math.cos(yaw)), abs(math.sin(yaw))
        reach = np.array([ca * ext[0] + sa * ext[2] + 2.0, 0.0, sa * ext[0] + ca * ext[2] + 2.0])
        if max(ext[0], ext[2]) <= 60.0 and any(
            (lo < np.array(pos) + reach + [0, 12.0, 0]).all() and (hi > np.array(pos) - reach - [0, 2.0, 0]).all()
            for lo, hi in platform_boxes
        ):
            print(f"  {ex['object_name']}: left out, a moving platform crosses it")
            continue
        actors.append(make_actor_rec(23, 0, 0, -1, pos=pos, rot=(0.0, yaw, 0.0), extent=ext, tag="Hazard"))
        # Zone-wide kill planes and wall-shaped hazards get no sheet
        if not props.get("bHidden") and "Child" not in umap.export_class_name(ex) and max(ext[0], ext[2]) <= 60.0:
            c, s = math.cos(yaw), math.sin(yaw)
            hazard_cards.append([
                (pos[0] + c * x * ext[0] + s * z * ext[2], pos[1] + ext[1], pos[2] - s * x * ext[0] + c * z * ext[2])
                for x, z in ((-1, -1), (-1, 1), (1, 1), (1, -1))
            ])

    # --- 4. Build Static World Chunks with Linear Vertex Lighting + Light Shafts ---
    mesh_cache: dict[str, dict | None] = {}

    def get_mesh(game_path: str) -> dict | None:
        if game_path in mesh_cache:
            return mesh_cache[game_path]
        if game_path.startswith("/Game/"):
            p = CONTENT_ROOT / (game_path[6:] + ".uasset")
            if p.exists():
                mesh_cache[game_path] = load_static_mesh(p)
                return mesh_cache[game_path]
        mesh_cache[game_path] = None
        return None

    CHUNK_SIZE = 28.0
    chunk_verts: dict[tuple[int, int, int, int], list] = defaultdict(list)
    chunk_vmap: dict[tuple[int, int, int, int], dict] = defaultdict(dict)
    chunk_idxs: dict[tuple[int, int, int, int], list] = defaultdict(list)
    col_tris = []
    seen_tris: set[tuple] = set()
    static_tris: list = []
    plane_tris: dict[tuple, list[tuple[int, tuple[int, int], tuple[float, float, float, float]]]] = defaultdict(list)

    sun_dir = np.array([0.35, 0.80, 0.48], dtype=np.float32)
    sun_dir /= np.linalg.norm(sun_dir)

    svl_pos = np.array([s[0] for s in svls], dtype=np.float32) if svls else np.zeros((0, 3), dtype=np.float32)
    svl_col = np.array([s[1] for s in svls], dtype=np.float32) if svls else np.zeros((0, 3), dtype=np.float32)
    svl_int = np.array([s[2] for s in svls], dtype=np.float32) if svls else np.zeros(0, dtype=np.float32)
    svl_rad = np.array([s[3] for s in svls], dtype=np.float32) if svls else np.zeros(0, dtype=np.float32)
    has_svl = len(svls) > 0

    def bake_vert_rgb(p: np.ndarray, n: np.ndarray, mat_info: dict) -> tuple[int, int, int, int]:
        tl = mat_info["tint_lin"]
        if mat_info["unlit"]:
            return (
                lin_to_srgb_byte(tl[0]),
                lin_to_srgb_byte(tl[1]),
                lin_to_srgb_byte(tl[2]),
                255 if mat_info["blend"] != 2 else (mat_info["tint_a"] if mat_info["tint_a"] > 0 else 110),
            )
        ndotl = max(0.0, float(np.dot(n, sun_dir)))
        hemi = max(0.0, min(1.0, 0.5 + 0.5 * float(n[1])))
        blend_t = max(0.0, min(1.0, vni * ndotl + (1.0 - vni) * hemi))
        lr = float(shade_lin[0]) + (float(key_lin[0]) * amb_int - float(shade_lin[0])) * blend_t
        lg = float(shade_lin[1]) + (float(key_lin[1]) * amb_int - float(shade_lin[1])) * blend_t
        lb = float(shade_lin[2]) + (float(key_lin[2]) * amb_int - float(shade_lin[2])) * blend_t
        # Gentle readable shadow floor (prevents crushed pure black in caves/tower)
        lr = max(0.032, lr)
        lg = max(0.028, lg)
        lb = max(0.042, lb)
        if has_svl:
            diff = svl_pos - p
            dists = np.linalg.norm(diff, axis=1)
            mask = dists < svl_rad
            if np.any(mask):
                md = dists[mask]
                mr = svl_rad[mask]
                att = (1.0 - md / mr) ** 2
                to_l = diff[mask] / np.maximum(md[:, None], 1e-4)
                nd = np.maximum(0.25, to_l @ n)
                w = (svl_int[mask] * 0.55 * att * nd)[:, None]
                add_rgb = (svl_col[mask] * w).sum(axis=0)
                lr += float(add_rgb[0])
                lg += float(add_rgb[1])
                lb += float(add_rgb[2])
        cr = lin_to_srgb_byte(tl[0] * lr)
        cg = lin_to_srgb_byte(tl[1] * lg)
        cb = lin_to_srgb_byte(tl[2] * lb)
        ca = 255 if mat_info["blend"] != 2 else (mat_info["tint_a"] if mat_info["tint_a"] > 0 else 96)
        return (cr, cg, cb, ca)

    subdiv_budget = 65000  # max extra vertices from vertex-light subdivision per zone
    subdiv_used = 0
    used_instances = 0

    for ex in umap.exports:
        if umap.export_class_name(ex) != "StaticMeshComponent":
            continue
        props = exp_props.get(ex["index"], {})
        if props.get("bHiddenInGame", False) or props.get("bVisible", True) is False or props.get("bIsEditorOnly", False):
            continue
        sm_ref = props.get("StaticMesh", {})
        ref_idx = sm_ref.get("ref", 0) if isinstance(sm_ref, dict) else 0
        is_seat = ex["index"] in changed_seats
        if is_seat and "StaticMesh" not in props:
            mesh_name, sm_game = REST_CHAIR_MESH.rsplit("/", 1)[-1], REST_CHAIR_MESH
        elif ref_idx >= 0 or (-ref_idx - 1) >= len(umap.imports):
            continue
        else:
            imp = umap.imports[-ref_idx - 1]
            mesh_name, sm_game = imp["object_name"], umap.resolve_index(imp["outer_index"])
        if mesh_name in SKIP_MESH_NAMES:
            continue
        if sm_game.startswith("/Engine/"):
            continue
        outer_name = umap.resolve_index(ex["outer_index"]).split(".")[-1]
        if outer_name.startswith(DYNAMIC_OWNER_PREFIXES) and not is_seat:
            continue
        if any(tok in mesh_name or tok in outer_name for tok in ("Blocking", "Collision", "Trigger", "Debug", "LensFlare")):
            continue

        mesh = get_mesh(sm_game)
        if mesh is None:
            continue
        used_instances += 1

        wm = get_world_transform(ex["index"])
        rot_scale = wm[:3, :3]
        det = float(np.linalg.det(rot_scale))
        inv_t = np.linalg.inv(rot_scale).T if abs(det) > 1e-8 else np.eye(3)

        ov_mats = props.get("OverrideMaterials") or []
        inst_mats = list(mesh["materials"])
        map_instances: set[str] = set()  # animated instances stored in the map, e.g. the Tower light bridge
        if isinstance(ov_mats, list):
            # A component may override more slots than the mesh declares, and sections can use them
            inst_mats += ["None"] * (len(ov_mats) - len(inst_mats))
            for mi, ov in enumerate(ov_mats):
                ov_key = resolve_material_ref(ov.get("ref", 0)) if isinstance(ov, dict) else None
                if ov_key:
                    inst_mats[mi] = ov_key
                    if ov["ref"] > 0:
                        map_instances.add(ov_key)
        # Slots left empty in the original would show the engine's default grid: use a neighbouring material
        neighbour = next((m for m in inst_mats if int((mat_db.get(m) or {}).get("tex_id", -1)) >= 0), EMPTY_MESH_MATERIAL)

        p_ue = mesh["positions"].astype(np.float64)
        p_world_ue = (p_ue @ rot_scale.T) + wm[:3, 3]
        p_eng = np.empty_like(p_world_ue, dtype=np.float32)
        p_eng[:, 0] = p_world_ue[:, 1] * 0.01
        p_eng[:, 1] = p_world_ue[:, 2] * 0.01
        p_eng[:, 2] = -p_world_ue[:, 0] * 0.01
        p_eng = np.round(p_eng, 4).astype(np.float32)

        n_ue = mesh["normals"].astype(np.float64) @ inv_t.T
        n_eng = np.empty_like(n_ue, dtype=np.float32)
        n_eng[:, 0] = n_ue[:, 1]
        n_eng[:, 1] = n_ue[:, 2]
        n_eng[:, 2] = -n_ue[:, 0]
        n_lens = np.linalg.norm(n_eng, axis=1, keepdims=True)
        n_eng = np.where(n_lens > 1e-5, n_eng / np.maximum(n_lens, 1e-5), np.array([0.0, 1.0, 0.0], dtype=np.float32))

        uvs = mesh["uvs"]
        indices = mesh["indices"]
        body = props.get("BodyInstance", {})
        col_enabled = not (isinstance(body, dict) and "NoCollision" in str(body.get("CollisionEnabled", "")))
        flip_winding = det < 0

        for mat_idx, first_idx, ntris, sec_col in mesh["sections"]:
            mkey = inst_mats[mat_idx] if mat_idx < len(inst_mats) else "Default"
            if mkey not in mat_db and ntris > 0:
                print(f"  {zone_name}: empty material slot on {actor_label(ex)} ({ntris} tris) -> {neighbour.rsplit('/', 1)[-1]}")
                mkey = neighbour
            if "/FogCards/" in mkey or "TransDebug" in mkey:
                continue
            mid = get_mat_id(mkey)
            mat_info = mat_list[mid]
            is_solid = col_enabled and sec_col and not is_seat and (mat_info["blend"] in (0, 1) or mkey in map_instances)

            for t in range(ntris):
                i0 = int(indices[first_idx + t * 3 + 0])
                i1 = int(indices[first_idx + t * 3 + 1])
                i2 = int(indices[first_idx + t * 3 + 2])
                if flip_winding:
                    i1, i2 = i2, i1
                v0, v1, v2 = p_eng[i0], p_eng[i1], p_eng[i2]
                fn = np.cross(v1 - v0, v2 - v0)
                flen = float(np.linalg.norm(fn))
                if flen <= 1e-5:
                    continue
                fn_unit = (fn / flen).astype(np.float32)

                # Deduplicate identical triangles
                qpts = tuple(sorted((
                    (int(round(float(v0[0]) * 200)), int(round(float(v0[1]) * 200)), int(round(float(v0[2]) * 200))),
                    (int(round(float(v1[0]) * 200)), int(round(float(v1[1]) * 200)), int(round(float(v1[2]) * 200))),
                    (int(round(float(v2[0]) * 200)), int(round(float(v2[1]) * 200)), int(round(float(v2[2]) * 200))),
                )))
                if qpts in seen_tris:
                    continue
                seen_tris.add(qpts)

                dom = int(np.argmax(np.abs(fn_unit)))
                p_key = None
                if mat_info["blend"] != 2 and abs(float(fn_unit[dom])) >= 0.999:
                    nsign = 1 if fn_unit[dom] >= 0.0 else -1
                    plane_d = float(np.dot(fn_unit, v0))
                    p_key = (dom, nsign, int(round(plane_d / 0.02)))
                    a0, a1 = (1, 2) if dom == 0 else ((0, 2) if dom == 1 else (0, 1))
                    bb = (
                        min(float(v0[a0]), float(v1[a0]), float(v2[a0])),
                        max(float(v0[a0]), float(v1[a0]), float(v2[a0])),
                        min(float(v0[a1]), float(v1[a1]), float(v2[a1])),
                        max(float(v0[a1]), float(v1[a1]), float(v2[a1])),
                    )
                    plane_tris[p_key].append((len(static_tris), (mat_info["blend"], mid), bb))

                static_tris.append((v0, v1, v2, n_eng[i0], n_eng[i1], n_eng[i2], uvs[i0], uvs[i1], uvs[i2], mid, dom, fn_unit, p_key))
                if is_solid and flen > 0.02:
                    col_tris.append((v0.copy(), v1.copy(), v2.copy(), fn_unit, 1))

    # Resolve strictly axis-aligned, 2D-overlapping cross-material triangles only (never shift sloped or non-overlapping faces)
    tri_bias: dict[int, float] = {}
    for p_key, plist in plane_tris.items():
        b_mids = sorted({bm for _ti, bm, _bb in plist})
        if len(b_mids) <= 1:
            continue
        by_bm: dict[tuple[int, int], list[tuple[int, tuple[float, float, float, float]]]] = defaultdict(list)
        for ti, bm, bb in plist:
            by_bm[bm].append((ti, bb))
        ranks = {bm: rank for rank, bm in enumerate(b_mids)}
        for i_hi in range(1, len(b_mids)):
            bm_hi = b_mids[i_hi]
            rank_hi = ranks[bm_hi]
            lower_bbs = [bb for i_lo in range(i_hi) for _tlo, bb in by_bm[b_mids[i_lo]]]
            if not lower_bbs:
                continue
            for ti, b1 in by_bm[bm_hi]:
                for b2 in lower_bbs:
                    if b1[0] < b2[1] - 0.01 and b1[1] > b2[0] + 0.01 and b1[2] < b2[3] - 0.01 and b1[3] > b2[2] + 0.01:
                        tri_bias[ti] = 0.002 * rank_hi
                        break

    def emit_tri(p0, p1, p2, n0, n1, n2, uv0, uv1, uv2, mid, mat_info, dom, depth=0):
        nonlocal subdiv_used
        world_aligned = mat_info["world_aligned"]
        sx_m, sy_m, sz_m = mat_info["xyz_size_m"]
        if has_svl and not mat_info["unlit"] and depth < 1 and subdiv_used < subdiv_budget:
            fn_chk = np.cross(p1 - p0, p2 - p0)
            fn_len = float(np.linalg.norm(fn_chk))
            is_flat_floor = (fn_len > 1e-4 and abs(fn_chk[1] / fn_len) > 0.60)
            if not is_flat_floor:
                e01 = float(np.linalg.norm(p1 - p0)) > 5.0 and bool(np.any(np.linalg.norm(svl_pos - (p0 + p1) * 0.5, axis=1) < svl_rad))
                e12 = float(np.linalg.norm(p2 - p1)) > 5.0 and bool(np.any(np.linalg.norm(svl_pos - (p1 + p2) * 0.5, axis=1) < svl_rad))
                e20 = float(np.linalg.norm(p0 - p2)) > 5.0 and bool(np.any(np.linalg.norm(svl_pos - (p2 + p0) * 0.5, axis=1) < svl_rad))
                mask_e = (1 if e01 else 0) | (2 if e12 else 0) | (4 if e20 else 0)
                if mask_e != 0:
                    def mid_v(pa, pb, na, nb, uva, uvb):
                        nm = na + nb
                        nm /= max(1e-5, float(np.linalg.norm(nm)))
                        return (pa + pb) * 0.5, nm, (uva + uvb) * 0.5
                    if mask_e == 7:
                        pm01, nm01, um01 = mid_v(p0, p1, n0, n1, uv0, uv1)
                        pm12, nm12, um12 = mid_v(p1, p2, n1, n2, uv1, uv2)
                        pm20, nm20, um20 = mid_v(p2, p0, n2, n0, uv2, uv0)
                        subdiv_used += 3
                        emit_tri(p0, pm01, pm20, n0, nm01, nm20, uv0, um01, um20, mid, mat_info, dom, depth + 1)
                        emit_tri(pm01, p1, pm12, nm01, n1, nm12, um01, uv1, um12, mid, mat_info, dom, depth + 1)
                        emit_tri(pm20, pm12, p2, nm20, nm12, n2, um20, um12, uv2, mid, mat_info, dom, depth + 1)
                        emit_tri(pm01, pm12, pm20, nm01, nm12, nm20, um01, um12, um20, mid, mat_info, dom, depth + 1)
                        return
                    if mask_e in (1, 2, 4):
                        if mask_e == 2:
                            p0, p1, p2 = p1, p2, p0; n0, n1, n2 = n1, n2, n0; uv0, uv1, uv2 = uv1, uv2, uv0
                        elif mask_e == 4:
                            p0, p1, p2 = p2, p0, p1; n0, n1, n2 = n2, n0, n1; uv0, uv1, uv2 = uv2, uv0, uv1
                        pm01, nm01, um01 = mid_v(p0, p1, n0, n1, uv0, uv1)
                        subdiv_used += 1
                        emit_tri(p0, pm01, p2, n0, nm01, n2, uv0, um01, uv2, mid, mat_info, dom, depth + 1)
                        emit_tri(pm01, p1, p2, nm01, n1, n2, um01, uv1, uv2, mid, mat_info, dom, depth + 1)
                        return
                    else:
                        if mask_e == 6:
                            p0, p1, p2 = p1, p2, p0; n0, n1, n2 = n1, n2, n0; uv0, uv1, uv2 = uv1, uv2, uv0
                        elif mask_e == 5:
                            p0, p1, p2 = p2, p0, p1; n0, n1, n2 = n2, n0, n1; uv0, uv1, uv2 = uv2, uv0, uv1
                        pm01, nm01, um01 = mid_v(p0, p1, n0, n1, uv0, uv1)
                        pm12, nm12, um12 = mid_v(p1, p2, n1, n2, uv1, uv2)
                        subdiv_used += 2
                        emit_tri(p0, pm01, p2, n0, nm01, n2, uv0, um01, uv2, mid, mat_info, dom, depth + 1)
                        emit_tri(pm01, p1, pm12, nm01, n1, nm12, um01, uv1, um12, mid, mat_info, dom, depth + 1)
                        emit_tri(pm01, pm12, p2, nm01, nm12, n2, um01, um12, uv2, mid, mat_info, dom, depth + 1)
                        return

        center = (p0 + p1 + p2) * (1.0 / 3.0)
        cx = int(math.floor(center[0] / CHUNK_SIZE))
        cy = int(math.floor(center[1] / CHUNK_SIZE))
        cz = int(math.floor(center[2] / CHUNK_SIZE))
        key = (cx, cy, cz, mid)
        cv = chunk_verts[key]
        cvm = chunk_vmap[key]
        ci = chunk_idxs[key]
        if len(cv) + 3 > 48000 or len(ci) + 3 > 65532:
            key = (cx, cy, cz, mid + 100000 + len(chunk_verts))
            cv = chunk_verts[key]; cvm = chunk_vmap[key]; ci = chunk_idxs[key]

        for pv, nv, uvv in ((p0, n0, uv0), (p1, n1, uv1), (p2, n2, uv2)):
            cr, cg, cb, ca = bake_vert_rgb(pv, nv, mat_info)
            if world_aligned:
                px, py, pz = float(pv[0]), float(pv[1]), float(pv[2])
                if dom == 1: u_out, v_out = px / sx_m, pz / sy_m
                elif dom == 0: u_out, v_out = pz / sx_m, py / sz_m
                else: u_out, v_out = px / sx_m, py / sz_m
            else:
                u_out, v_out = float(uvv[0]), 1.0 - float(uvv[1])
            vtuple = (
                round(float(pv[0]), 4), round(float(pv[1]), 4), round(float(pv[2]), 4),
                max(-127, min(127, int(nv[0] * 127.0))),
                max(-127, min(127, int(nv[1] * 127.0))),
                max(-127, min(127, int(nv[2] * 127.0))), 0,
                cr, cg, cb, ca,
                round(u_out, 4), round(v_out, 4),
            )
            idx_out = cvm.get(vtuple)
            if idx_out is None:
                idx_out = len(cv)
                cvm[vtuple] = idx_out
                cv.append(vtuple)
            ci.append(idx_out)

    for ti, (v0, v1, v2, n0, n1, n2, uv0, uv1, uv2, mid, dom, fn_unit, _p_key) in enumerate(static_tris):
        v0_vis, v1_vis, v2_vis = v0, v1, v2
        bias = tri_bias.get(ti, 0.0)
        if bias > 0.0:
            off_n = fn_unit * bias
            v0_vis = v0 + off_n; v1_vis = v1 + off_n; v2_vis = v2 + off_n
        emit_tri(v0_vis, v1_vis, v2_vis, n0, n1, n2, uv0, uv1, uv2, mid, mat_list[mid], dom, 0)

    # --- 5. Add BP_LightShaft_C Additive Prism Cones ---
    if light_shaft_exports:
        shaft_mid = len(mat_list)
        mat_list.append({
            "tex_id": -1, "blend": 2, "two_sided": 1,
            "tint_lin": [1.0, 1.0, 1.0], "tint_a": 48,
            "tint_srgb": [key_srgb[0], key_srgb[1], key_srgb[2], 48],
            "flags": 1 | 2, "uv_scroll_u": 0, "uv_scroll_v": 0,
            "unlit": True, "world_aligned": False, "xyz_size_m": [1.0, 1.0, 1.0],
        })
        for _sex, spr in light_shaft_exports:
            verts_top = spr.get("Vertices") or []
            if len(verts_top) < 4:
                continue
            rc_idx = spr.get("RootComponent", {}).get("ref", 0) if isinstance(spr.get("RootComponent"), dict) else 0
            wm = get_world_transform(rc_idx)
            bt = spr.get("BottomTransform") or {}
            b_trans = bt.get("Translation") or [0.0, 0.0, -800.0]
            top_pts = []
            bot_pts = []
            for vt in verts_top[:4]:
                tw = (wm[:3, :3] @ np.array(vt, dtype=np.float64)) + wm[:3, 3]
                bw = (wm[:3, :3] @ (np.array(vt, dtype=np.float64) + np.array(b_trans, dtype=np.float64))) + wm[:3, 3]
                top_pts.append(np.array(ue_to_engine_pos(*tw), dtype=np.float32))
                bot_pts.append(np.array(ue_to_engine_pos(*bw), dtype=np.float32))
            mid_pts = [p + (bot_pts[i] - p) * 0.65 for i, p in enumerate(top_pts)]
            end_pts = [p + (bot_pts[i] - p) * 0.88 for i, p in enumerate(top_pts)]
            ctr = (sum(top_pts) + sum(end_pts)) * 0.125
            key = (int(math.floor(ctr[0] / CHUNK_SIZE)), int(math.floor(ctr[1] / CHUNK_SIZE)), int(math.floor(ctr[2] / CHUNK_SIZE)), shaft_mid)
            cv = chunk_verts[key]; ci = chunk_idxs[key]
            base_v = len(cv)
            for p in top_pts:
                cv.append((float(p[0]), float(p[1]), float(p[2]), 0, 127, 0, 0, key_srgb[0], key_srgb[1], key_srgb[2], 42, 0.0, 0.0))
            for p in mid_pts:
                cv.append((float(p[0]), float(p[1]), float(p[2]), 0, 127, 0, 0, key_srgb[0], key_srgb[1], key_srgb[2], 10, 0.0, 0.65))
            for p in end_pts:
                cv.append((float(p[0]), float(p[1]), float(p[2]), 0, 127, 0, 0, key_srgb[0], key_srgb[1], key_srgb[2], 0, 0.0, 0.88))
            for s in range(4):
                ns = (s + 1) % 4
                ci.extend([base_v + s, base_v + ns, base_v + 4 + ns, base_v + s, base_v + 4 + ns, base_v + 4 + s])
                ci.extend([base_v + 4 + s, base_v + 4 + ns, base_v + 8 + ns, base_v + 4 + s, base_v + 8 + ns, base_v + 8 + s])

    if hazard_cards:
        card_info = mat_db.get("M_FogCard_HazardBase") or {}
        card_rgb = [lin_to_srgb_byte(x) for x in (card_info.get("color") or [0.0087, 0.0003, 0.0156])[:3]]
        card_a = 216  # the material's fogStrength, 0.85
        card_mid = len(mat_list)
        mat_list.append({
            "tex_id": -1, "blend": 2, "two_sided": 1,
            "tint_lin": [1.0, 1.0, 1.0], "tint_a": card_a,
            "tint_srgb": [*card_rgb, card_a],
            "flags": 1, "uv_scroll_u": 0, "uv_scroll_v": 0,
            "unlit": True, "world_aligned": False, "xyz_size_m": [1.0, 1.0, 1.0],
        })
        for card in hazard_cards:
            mx, my, mz = (sum(p[k] for p in card) * 0.25 for k in range(3))
            key = (int(math.floor(mx / CHUNK_SIZE)), int(math.floor(my / CHUNK_SIZE)), int(math.floor(mz / CHUNK_SIZE)), card_mid)
            base_v = len(chunk_verts[key])
            for p in card:
                chunk_verts[key].append((*(float(x) for x in p), 0, 127, 0, 0, *card_rgb, card_a, 0.0, 0.0))
            chunk_idxs[key].extend([base_v, base_v + 1, base_v + 2, base_v, base_v + 2, base_v + 3])

    # Merge tiny (< 16 tris) chunks into nearest same-material chunk within 24m
    by_mid_keys: dict[int, list] = defaultdict(list)
    chunk_centers: dict[tuple, np.ndarray] = {}
    for k, cv in chunk_verts.items():
        if not chunk_idxs[k]:
            continue
        pts = np.array([[v[0], v[1], v[2]] for v in cv], dtype=np.float32)
        chunk_centers[k] = (pts.min(axis=0) + pts.max(axis=0)) * 0.5
        by_mid_keys[k[3] % 100000].append(k)

    merged_away: set[tuple] = set()
    for mid_val, keys in by_mid_keys.items():
        if len(keys) <= 1:
            continue
        tiny_keys = [k for k in keys if len(chunk_idxs[k]) // 3 < 16]
        for tk in tiny_keys:
            if tk in merged_away:
                continue
            tc = chunk_centers[tk]
            best_target = None
            best_d = 24.0
            for ok in keys:
                if ok == tk or ok in merged_away:
                    continue
                if len(chunk_verts[ok]) + len(chunk_verts[tk]) > 48000:
                    continue
                if len(chunk_idxs[ok]) + len(chunk_idxs[tk]) > 65532:
                    continue
                d = float(np.linalg.norm(chunk_centers[ok] - tc))
                if d < best_d:
                    best_d = d
                    best_target = ok
            if best_target is not None:
                base_v = len(chunk_verts[best_target])
                chunk_verts[best_target].extend(chunk_verts[tk])
                chunk_idxs[best_target].extend(idx + base_v for idx in chunk_idxs[tk])
                merged_away.add(tk)

    for tk in merged_away:
        chunk_verts.pop(tk, None)
        chunk_idxs.pop(tk, None)

    # Re-center world_aligned UVs symmetrically around 0 per chunk
    for k, cv in chunk_verts.items():
        mid_val = k[3] % 100000
        if mat_list[mid_val]["world_aligned"] and cv:
            us = [v[11] for v in cv]
            vs = [v[12] for v in cv]
            off_u = round((min(us) + max(us)) * 0.5)
            off_v = round((min(vs) + max(vs)) * 0.5)
            if off_u != 0 or off_v != 0:
                chunk_verts[k] = [
                    (v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10],
                     round(v[11] - off_u, 4), round(v[12] - off_v, 4))
                    for v in cv
                ]

    col_tris_ordered, bvh_nodes = build_bvh(col_tris)

    # --- 6. Pack P3Z1 v2 Binary (sorted by materialIndex for state batching) ---
    chunk_keys = sorted(chunk_verts.keys(), key=lambda k: (k[3] % 100000, k[0], k[1], k[2]))
    out = bytearray()
    out += struct.pack(
        "<4sI3ff5I3B3B3B3B5f2I",
        b"P3Z1", 2,
        spawn_pos[0], spawn_pos[1], spawn_pos[2], spawn_yaw,
        len(mat_list), len(chunk_keys), len(col_tris_ordered), len(bvh_nodes), len(actors),
        *fog_srgb, *fog_srgb, *key_srgb, *shade_srgb,
        fog_start, fog_end, fog_density, amb_int, far_z,
        zone_flags, len(light_transitions),
    )

    for m in mat_list:
        out += struct.pack(
            "<hBB4BBBhhH",
            m["tex_id"], m["blend"], m["two_sided"], *m["tint_srgb"],
            m["flags"], 0, m["uv_scroll_u"], m["uv_scroll_v"], 0,
        )

    total_verts = 0
    total_tris = 0
    for key in chunk_keys:
        cv = chunk_verts[key]
        ci = chunk_idxs[key]
        mid = key[3] % 100000
        pts = np.array([[v[0], v[1], v[2]] for v in cv], dtype=np.float32)
        bmin = pts.min(axis=0); bmax = pts.max(axis=0)
        center = (bmin + bmax) * 0.5
        radius = float(np.linalg.norm(pts - center, axis=1).max())
        out += struct.pack(
            "<3f3f3ffHHII",
            float(bmin[0]), float(bmin[1]), float(bmin[2]),
            float(bmax[0]), float(bmax[1]), float(bmax[2]),
            float(center[0]), float(center[1]), float(center[2]),
            radius, mid, 0, len(cv), len(ci),
        )
        for v in cv:
            out += struct.pack("<3f4b4B2f", *v)
        out += np.array(ci, dtype=np.uint16).tobytes()
        if (len(ci) * 2) % 4 != 0:
            out += b"\x00\x00"
        total_verts += len(cv)
        total_tris += len(ci) // 3

    for v0, v1, v2, fn, fl in col_tris_ordered:
        out += struct.pack(
            "<3f3f3f3fI",
            float(v0[0]), float(v0[1]), float(v0[2]),
            float(v1[0]), float(v1[1]), float(v1[2]),
            float(v2[0]), float(v2[1]), float(v2[2]),
            float(fn[0]), float(fn[1]), float(fn[2]), fl,
        )

    for bmin, bmax, left_or_first, tri_count, right_off in bvh_nodes:
        out += struct.pack(
            "<3f3fiHH",
            float(bmin[0]), float(bmin[1]), float(bmin[2]),
            float(bmax[0]), float(bmax[1]), float(bmax[2]),
            left_or_first, tri_count, right_off,
        )

    for a in actors:
        tag_b = a["tag"].encode("ascii", "ignore")[:31].ljust(32, b"\x00")
        par_b = a["param"].encode("ascii", "ignore")[:31].ljust(32, b"\x00")
        out += struct.pack(
            "<BBHh4h3f3f3f3f3f4f2i32s32s",
            a["type"], a["sub"], a["flags"], a["prop_id"],
            *a["links"],
            *a["pos"], *a["rot"], *a["scale"], *a["extent"], *a["delta"],
            *a["fparam"], *a["iparam"],
            tag_b, par_b,
        )

    for lt_pos, lt_ext, lt_tgt in light_transitions:
        out += struct.pack("<3f3ffI", *lt_pos, *lt_ext, float(lt_tgt), 0)

    out_path = ROMFS_ZONES / f"{zone_name}.p3z"
    out_path.write_bytes(bytes(out))
    print(
        f"Compiled {zone_name}.p3z v2: {len(out)/1024:.1f} KB | "
        f"chunks={len(chunk_keys)} verts={total_verts:,} (sub+{subdiv_used}) tris={total_tris:,} "
        f"col={len(col_tris_ordered):,} act={len(actors)} svl={len(svls)} lt={len(light_transitions)} "
        f"sky={int(has_sky_sphere)} fog=#{fog_srgb[0]:02X}{fog_srgb[1]:02X}{fog_srgb[2]:02X} ({fog_start:.0f}->{fog_end:.0f}m)"
    )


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


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
    zones: list[str] | None = None,
    all_zones: bool = True,
) -> dict:
    global CONTENT_ROOT, BUILD_DIR, ROMFS_ZONES, ROMFS_DATA
    del bin_dir
    CONTENT_ROOT = Path(content_root)
    BUILD_DIR = Path(work_dir)
    ROMFS_ZONES = Path(out_dir) / "zones"
    ROMFS_DATA = Path(out_dir) / "data"

    targets = ALL_PLAYABLE_ZONES if (all_zones or not zones) else zones
    mat_db = json.loads((BUILD_DIR / "material_map.json").read_text()) if (BUILD_DIR / "material_map.json").exists() else {}
    dialogues: list[tuple[str, str]] = []
    for z in targets:
        convert_zone(z, mat_db, dialogues)

    if all_zones or len(targets) == len(ALL_PLAYABLE_ZONES):
        ROMFS_DATA.mkdir(parents=True, exist_ok=True)
        dbuf = bytearray(struct.pack("<4sI", b"P3DL", len(dialogues)))
        for key, txt in dialogues:
            kb = key.encode("ascii", "ignore")[:23].ljust(24, b"\x00")
            tb = txt.encode("ascii", "replace")[:359].ljust(360, b"\x00")
            dbuf += struct.pack("<24s360s", kb, tb)
        (ROMFS_DATA / "dialogues.bin").write_bytes(bytes(dbuf))
        print(f"Exported {len(dialogues)} dialogues -> dialogues.bin ({len(dbuf)/1024:.1f} KB)")
    return {"zones": len(targets), "dialogues": len(dialogues)}


def main():
    ap = argparse.ArgumentParser(description="Convert UE5 .umap to .p3z v2")
    ap.add_argument("zones", nargs="*", default=["ZONE_Dungeon"])
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=BUILD_DIR)
    ap.add_argument("--out-dir", type=Path, default=BUILD_DIR / "romfs")
    args = ap.parse_args()
    run(
        content_root=args.content_root,
        work_dir=args.work_dir,
        out_dir=args.out_dir,
        zones=args.zones,
        all_zones=args.all,
    )


if __name__ == "__main__":
    main()
