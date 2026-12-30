#!/usr/bin/env python3
"""Offline UE5 SkeletalMesh + Skeleton + AnimSequence converter -> .p3sk (v2) + .p3an (v2)."""

from __future__ import annotations

import json
import math
import struct
import sys
from pathlib import Path
import numpy as np

sys.path.insert(0, str(Path(__file__).parent))
from ue5_parser import BinaryReader, UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
BUILD_DIR = Path("build")
ROMFS_SKEL = BUILD_DIR / "romfs/skel"
ROMFS_ANIM = BUILD_DIR / "romfs/anim"
TEX_MANIFEST = BUILD_DIR / "romfs/tex/tex_manifest.bin"

# M = R_y(-90 deg) @ M_old = [[1, 0, 0], [0, 0, 1], [0, 1, 0]] (det = -1, preserves CCW winding)
# Maps UE5 (X=right, Y=forward, Z=up) -> Engine (X=right, Y=up, Z=forward) so yaw=0 faces +Z.
COORD_M = np.array([[1, 0, 0], [0, 0, 1], [0, 1, 0]], dtype=np.float64)


def ue_pos_to_eng(x: float, y: float, z: float) -> np.ndarray:
    return np.array([x * 0.01, z * 0.01, y * 0.01], dtype=np.float32)


def ue_quat_to_eng(qx: float, qy: float, qz: float, qw: float) -> np.ndarray:
    xx, yy, zz = qx * qx, qy * qy, qz * qz
    xy, xz, yz = qx * qy, qx * qz, qy * qz
    wx, wy, wz = qw * qx, qw * qy, qw * qz
    R = np.array([
        [1 - 2 * (yy + zz), 2 * (xy - wz),     2 * (xz + wy)],
        [2 * (xy + wz),     1 - 2 * (xx + zz), 2 * (yz - wx)],
        [2 * (xz - wy),     2 * (yz + wx),     1 - 2 * (xx + yy)],
    ], dtype=np.float64)
    Rp = COORD_M @ R @ COORD_M.T
    tr = Rp[0, 0] + Rp[1, 1] + Rp[2, 2]
    if tr > 0:
        s = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * s
        x = (Rp[2, 1] - Rp[1, 2]) / s
        y = (Rp[0, 2] - Rp[2, 0]) / s
        z = (Rp[1, 0] - Rp[0, 1]) / s
    elif Rp[0, 0] > Rp[1, 1] and Rp[0, 0] > Rp[2, 2]:
        s = math.sqrt(1.0 + Rp[0, 0] - Rp[1, 1] - Rp[2, 2]) * 2.0
        w = (Rp[2, 1] - Rp[1, 2]) / s
        x = 0.25 * s
        y = (Rp[0, 1] + Rp[1, 0]) / s
        z = (Rp[0, 2] + Rp[2, 0]) / s
    elif Rp[1, 1] > Rp[2, 2]:
        s = math.sqrt(1.0 + Rp[1, 1] - Rp[0, 0] - Rp[2, 2]) * 2.0
        w = (Rp[0, 2] - Rp[2, 0]) / s
        x = (Rp[0, 1] + Rp[1, 0]) / s
        y = 0.25 * s
        z = (Rp[1, 2] + Rp[2, 1]) / s
    else:
        s = math.sqrt(1.0 + Rp[2, 2] - Rp[0, 0] - Rp[1, 1]) * 2.0
        w = (Rp[1, 0] - Rp[0, 1]) / s
        x = (Rp[0, 2] + Rp[2, 0]) / s
        y = (Rp[1, 2] + Rp[2, 1]) / s
        z = 0.25 * s
    q = np.array([x, y, z, w], dtype=np.float32)
    n = float(np.linalg.norm(q))
    return q / n if n > 1e-6 else np.array([0, 0, 0, 1], dtype=np.float32)


def trs_to_mat4(t: np.ndarray, q: np.ndarray, s: np.ndarray | None = None) -> np.ndarray:
    x, y, z, w = float(q[0]), float(q[1]), float(q[2]), float(q[3])
    xx, yy, zz = x * x, y * y, z * z
    xy, xz, yz = x * y, x * z, y * z
    wx, wy, wz = w * x, w * y, w * z
    m = np.eye(4, dtype=np.float64)
    m[0, 0] = 1 - 2 * (yy + zz); m[0, 1] = 2 * (xy - wz);     m[0, 2] = 2 * (xz + wy)
    m[1, 0] = 2 * (xy + wz);     m[1, 1] = 1 - 2 * (xx + zz); m[1, 2] = 2 * (yz - wx)
    m[2, 0] = 2 * (xz - wy);     m[2, 1] = 2 * (yz + wx);     m[2, 2] = 1 - 2 * (xx + yy)
    if s is not None:
        m[:3, 0] *= float(s[0])
        m[:3, 1] *= float(s[1])
        m[:3, 2] *= float(s[2])
    m[:3, 3] = t
    return m


def load_tex_has_alpha() -> dict[int, bool]:
    out: dict[int, bool] = {}
    if TEX_MANIFEST.exists():
        mbuf = TEX_MANIFEST.read_bytes()
        if mbuf[:4] == b"P3TX":
            mcount = struct.unpack_from("<I", mbuf, 4)[0]
            for i in range(mcount):
                tid, _tw, _th, _fmt, has_a = struct.unpack_from("<HHHBB", mbuf, 8 + i * 8)
                out[int(tid)] = bool(has_a)
    return out


def parse_ref_skeleton(pkg: UEPackage, br: BinaryReader) -> dict:
    nb = br.i32()
    bones = []
    name_to_idx = {}
    for i in range(nb):
        name = pkg.fname(br)
        parent = br.i32()
        bones.append({"name": name, "parent": parent})
        name_to_idx[name] = i
    nb_pose = br.i32()
    assert nb_pose == nb
    ref_local = []
    for _ in range(nb):
        qx, qy, qz, qw = br.f64(), br.f64(), br.f64(), br.f64()
        tx, ty, tz = br.f64(), br.f64(), br.f64()
        sx, sy, sz = br.f64(), br.f64(), br.f64()
        ref_local.append((
            ue_pos_to_eng(tx, ty, tz),
            ue_quat_to_eng(qx, qy, qz, qw),
            np.array([sx, sz, sy], dtype=np.float32),
        ))
    nmap = br.i32()
    for _ in range(nmap):
        pkg.fname(br)
        br.i32()

    global_bind = []
    inv_bind = []
    for i in range(nb):
        t, q, s = ref_local[i]
        local_m = trs_to_mat4(t, q, s)
        p = bones[i]["parent"]
        gm = (global_bind[p] @ local_m) if p >= 0 else local_m
        global_bind.append(gm)
        inv_bind.append(np.linalg.inv(gm).astype(np.float32))

    return {
        "bones": bones,
        "name_to_idx": name_to_idx,
        "ref_local": ref_local,
        "inv_bind": inv_bind,
        "retarget_modes": ["Animation"] * nb,
    }


def load_skeleton(uasset_path: Path) -> dict:
    pkg = UEPackage(uasset_path)
    ex = next(e for e in pkg.exports if pkg.export_class_name(e) == "Skeleton")
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    r.u32()
    sk = parse_ref_skeleton(pkg, r)
    bt = props.get("BoneTree") or []
    retarget_modes = []
    for i in range(len(sk["bones"])):
        if i < len(bt) and isinstance(bt[i], dict):
            m = str(bt[i].get("TranslationRetargetingMode", "EBoneTranslationRetargetingMode::Animation"))
            retarget_modes.append("Skeleton" if "Skeleton" in m else "Animation")
        else:
            retarget_modes.append("Animation")
    sk["retarget_modes"] = retarget_modes
    return sk


def load_skeletal_mesh(uasset_path: Path) -> dict:
    pkg = UEPackage(uasset_path)
    ex = next(e for e in pkg.exports if pkg.export_class_name(e) == "SkeletalMesh")
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    pkg.read_property_list(r, end)
    blob = pkg.full_bytes[r.pos : end]

    mat_db = json.loads((BUILD_DIR / "material_map.json").read_text()) if (BUILD_DIR / "material_map.json").exists() else {}

    br = BinaryReader(blob, 62)
    nmats = br.i32()
    mat_tex_ids = []
    for i in range(nmats):
        entry_off = 66 + i * 40
        mref = struct.unpack_from("<i", blob, entry_off)[0]
        tid = -1
        if -len(pkg.imports) <= mref < 0:
            imp = pkg.imports[-mref - 1]
            mg = pkg.resolve_index(imp["outer_index"])
            tid = int(mat_db.get(mg, {}).get("tex_id", -1))
        mat_tex_ids.append(tid)

    br.pos = 66 + nmats * 40
    # Accept 1..256 bones (supports rigid skeletal props like mainWeapon / keeper_Sword!)
    while br.pos < min(4096, len(blob) - 16):
        cand = struct.unpack_from("<i", blob, br.pos)[0]
        if 1 <= cand <= 256:
            p0 = struct.unpack_from("<i", blob, br.pos + 4 + 8)[0]
            if p0 == -1:
                break
        br.pos += 4
    mesh_skel = parse_ref_skeleton(pkg, br)

    pos_off = -1
    nverts = 0
    for i in range(br.pos, len(blob) - 16):
        s1, n1, s2, n2 = struct.unpack_from("<IIII", blob, i)
        if s1 == 12 and s2 == 12 and 8 <= n1 <= 50000 and n1 == n2:
            pos_off = i
            nverts = n1
            break
    assert pos_off > 0, f"No PosBuf found in {uasset_path.name}"

    positions_ue = np.frombuffer(blob, dtype=np.float32, count=nverts * 3, offset=pos_off + 16).reshape((nverts, 3))
    after_pos = pos_off + 16 + nverts * 12
    _sf, num_uvs, nv2, full_uv, high_tan = struct.unpack_from("<HIIII", blob, after_pos)
    assert nv2 == nverts
    tan_off = after_pos + 18
    tan_es, tan_ne = struct.unpack_from("<II", blob, tan_off)
    if high_tan == 0 and tan_es == 8:
        tan_data = np.frombuffer(blob, dtype=np.int8, count=nverts * 8, offset=tan_off + 8).reshape((nverts, 8))
        normals_ue = np.stack([tan_data[:, 4] / 127.0, tan_data[:, 5] / 127.0, tan_data[:, 6] / 127.0], axis=1).astype(np.float32)
    else:
        normals_ue = np.zeros((nverts, 3), dtype=np.float32)
        normals_ue[:, 2] = 1.0

    uv_off = tan_off + 8 + tan_es * tan_ne
    uv_es, uv_ne = struct.unpack_from("<II", blob, uv_off)
    if full_uv == 0:
        uv_raw = np.frombuffer(blob, dtype=np.float16, count=nverts * 2 * num_uvs, offset=uv_off + 8).reshape((nverts, 2 * num_uvs))
        uvs = uv_raw[:, :2].astype(np.float32)
    else:
        uv_raw = np.frombuffer(blob, dtype=np.float32, count=nverts * 2 * num_uvs, offset=uv_off + 8).reshape((nverts, 2 * num_uvs))
        uvs = uv_raw[:, :2].astype(np.float32)

    after_uv = uv_off + 8 + uv_es * uv_ne
    _sw_sf, _extra_inf, _sw_stride, _sw_tot, sw_nv, _sw_16bit, _sw_es, sw_nb = struct.unpack_from("<HIIIIIII", blob, after_uv)
    if sw_nv == nverts and sw_nb > 0:
        sw_off = after_uv + 30
        bytes_per_vert = sw_nb // nverts
        sw_raw = np.frombuffer(blob, dtype=np.uint8, count=sw_nb, offset=sw_off).reshape((nverts, bytes_per_vert))
        half = bytes_per_vert // 2
        idx_all = sw_raw[:, :half].astype(np.uint16)
        wgt_all = sw_raw[:, half : bytes_per_vert].astype(np.uint16)
        if half > 4:
            # Sort all 8 influences descending by weight per vertex, keep top 4
            order = np.argsort(-wgt_all.astype(np.int32), axis=1, kind="stable")[:, :4]
            bone_idx_raw = np.take_along_axis(idx_all, order, axis=1)
            bone_wgt_raw = np.take_along_axis(wgt_all, order, axis=1)
        elif half < 4:
            bone_idx_raw = np.zeros((nverts, 4), dtype=np.uint16)
            bone_wgt_raw = np.zeros((nverts, 4), dtype=np.uint16)
            bone_idx_raw[:, :half] = idx_all
            bone_wgt_raw[:, :half] = wgt_all
        else:
            bone_idx_raw = idx_all.copy()
            bone_wgt_raw = wgt_all.copy()

        w_sums = bone_wgt_raw.sum(axis=1, keepdims=True)
        bone_wgt = np.where(
            w_sums > 0,
            (bone_wgt_raw.astype(np.uint32) * 255) // np.maximum(w_sums.astype(np.uint32), 1),
            np.array([255, 0, 0, 0], dtype=np.uint32),
        ).astype(np.uint16)
        rem = 255 - bone_wgt.sum(axis=1).astype(np.int32)
        bone_wgt[:, 0] = np.clip(bone_wgt[:, 0].astype(np.int32) + rem, 0, 255).astype(np.uint16)
        assert np.all(bone_wgt.sum(axis=1) == 255), f"Weight sum != 255 in {uasset_path.name}"
    else:
        bone_idx_raw = np.zeros((nverts, 4), dtype=np.uint16)
        bone_wgt = np.zeros((nverts, 4), dtype=np.uint16)
        bone_wgt[:, 0] = 255

    ib_off = -1
    for i in range(pos_off - 8, br.pos, -1):
        ds = blob[i]
        es, ne = struct.unpack_from("<II", blob, i + 1)
        if ds == 2 and es == 2 and 12 <= ne <= 150000 and ne % 3 == 0 and i + 9 + ne * 2 == pos_off:
            ib_off = i
            break
    assert ib_off > 0, f"No IndexBuffer found in {uasset_path.name}"
    nidx = struct.unpack_from("<I", blob, ib_off + 5)[0]
    indices = np.frombuffer(blob, dtype=np.uint16, count=nidx, offset=ib_off + 9)
    total_tris = nidx // 3

    sec0 = -1
    pos = br.pos
    for i in range(br.pos, ib_off - 24):
        nsec = struct.unpack_from("<I", blob, i)[0]
        if 1 <= nsec <= 16:
            sf, mat0, base0, ntri0 = struct.unpack_from("<HHII", blob, i + 4)
            if sf in (0, 1) and mat0 < 8 and base0 == 0 and 1 <= ntri0 <= total_tris:
                bmc = struct.unpack_from("<I", blob, i + 4 + 12 + 21)[0]
                if 1 <= bmc <= len(mesh_skel["bones"]):
                    sec0 = i + 4
                    pos = sec0
                    break
    assert sec0 > 0, f"No FSkelMeshRenderSection found in {uasset_path.name}"

    sections = []
    covered = 0
    while covered < total_tris:
        sf, mat, base, tris = struct.unpack_from("<HHII", blob, pos)
        pos += 12 + 21
        bmap_cnt = struct.unpack_from("<I", blob, pos)[0]; pos += 4
        bmap = list(struct.unpack_from(f"<{bmap_cnt}H", blob, pos)); pos += bmap_cnt * 2
        sections.append((mat, base, tris, bmap))
        covered += tris
        if covered < total_tris:
            nb = base + tris * 3
            found = False
            for nx in range(pos, ib_off - 12):
                nsf, nmat, nbase, ntris = struct.unpack_from("<HHII", blob, nx)
                if nsf in (0, 1) and nmat < 8 and nbase == nb and 1 <= ntris <= total_tris:
                    pos = nx
                    found = True
                    break
            assert found, f"Could not find next section at base={nb} in {uasset_path.name}"

    return {
        "skel": mesh_skel,
        "positions": positions_ue,
        "normals": normals_ue,
        "uvs": uvs,
        "bone_idx": bone_idx_raw,
        "bone_wgt": bone_wgt,
        "indices": indices,
        "sections": sections,
        "mat_tex_ids": mat_tex_ids,
    }


def build_p3sk(
    mesh: dict,
    out_path: Path,
    socket_bone_name: str | None = None,
    target_skel: dict | None = None,
    tex_has_alpha: dict[int, bool] | None = None,
):
    skel = mesh["skel"]
    out_skel = target_skel if target_skel is not None else skel
    if tex_has_alpha is None:
        tex_has_alpha = load_tex_has_alpha()

    # Map mesh bone index -> out_skel bone index by bone name
    mesh_to_out = []
    for i, b in enumerate(skel["bones"]):
        mesh_to_out.append(out_skel["name_to_idx"].get(b["name"], 0))

    # Keep mesh's own ref_local AND inv_bind for every bone present in the mesh (zero bind-pose distortion!)
    out_ref_local = list(out_skel["ref_local"])
    out_inv_bind = list(out_skel["inv_bind"])
    for i, b in enumerate(skel["bones"]):
        oi = out_skel["name_to_idx"].get(b["name"])
        if oi is not None:
            out_ref_local[oi] = skel["ref_local"][i]
            out_inv_bind[oi] = skel["inv_bind"][i]

    pos_ue = mesh["positions"]
    nrm_ue = mesh["normals"]
    uvs = mesh["uvs"]
    b_idx = mesh["bone_idx"]
    b_wgt = mesh["bone_wgt"]
    indices = mesh["indices"]
    mat_tex_ids = mesh["mat_tex_ids"]

    final_batches = []
    for mat_idx, base_idx, ntris, bmap in mesh["sections"]:
        tex_id = mat_tex_ids[mat_idx] if mat_idx < len(mat_tex_ids) else -1
        tris = []
        for t in range(ntris):
            i0 = int(indices[base_idx + t * 3 + 0])
            i1 = int(indices[base_idx + t * 3 + 1])
            i2 = int(indices[base_idx + t * 3 + 2])
            tv = (i0, i1, i2)
            ub = set()
            for vi in tv:
                for k in range(4):
                    if b_wgt[vi, k] > 0:
                        lb = int(b_idx[vi, k])
                        sb = bmap[lb] if lb < len(bmap) else 0
                        ub.add(mesh_to_out[sb] if sb < len(mesh_to_out) else 0)
            assert len(ub) <= 20
            tris.append((tv, ub))

        groups = []
        cur_tris, cur_bones = [], set()
        rem = tris
        while rem:
            if not cur_tris:
                tv, ub = rem.pop(0)
                cur_tris.append(tv)
                cur_bones = set(ub)
                continue
            best_i, best_c = -1, 999
            for j, (_tv, ub) in enumerate(rem):
                usz = len(cur_bones | ub)
                if usz <= 20:
                    c = usz - len(cur_bones)
                    if c < best_c:
                        best_c = c
                        best_i = j
                        if c == 0:
                            break
            if best_i >= 0:
                tv, ub = rem.pop(best_i)
                cur_tris.append(tv)
                cur_bones |= ub
            else:
                groups.append((sorted(cur_bones), cur_tris))
                cur_tris, cur_bones = [], set()
        if cur_tris:
            groups.append((sorted(cur_bones), cur_tris))

        for palette, tri_list in groups:
            assert len(palette) <= 20
            g2l = {sb: li for li, sb in enumerate(palette)}
            vmap = {}
            bverts = []
            bindices = []
            for tv in tri_list:
                for vi in tv:
                    out_vi = vmap.get(vi)
                    if out_vi is None:
                        out_vi = len(bverts)
                        vmap[vi] = out_vi
                        p = ue_pos_to_eng(pos_ue[vi, 0], pos_ue[vi, 1], pos_ue[vi, 2])
                        n = np.array([nrm_ue[vi, 0], nrm_ue[vi, 2], nrm_ue[vi, 1]], dtype=np.float32)
                        nl = float(np.linalg.norm(n))
                        if nl > 1e-5:
                            n /= nl
                        else:
                            n = np.array([0.0, 1.0, 0.0], dtype=np.float32)
                        nx_i = max(-127, min(127, int(n[0] * 127.0)))
                        ny_i = max(-127, min(127, int(n[1] * 127.0)))
                        nz_i = max(-127, min(127, int(n[2] * 127.0)))
                        bi_out = [0, 0, 0, 0]
                        bw_out = [int(b_wgt[vi, k]) for k in range(4)]
                        for k in range(4):
                            if bw_out[k] > 0:
                                lb = int(b_idx[vi, k])
                                sb = bmap[lb] if lb < len(bmap) else 0
                                ob = mesh_to_out[sb] if sb < len(mesh_to_out) else 0
                                bi_out[k] = g2l[ob] * 3
                        bverts.append((
                            float(p[0]), float(p[1]), float(p[2]),
                            nx_i, ny_i, nz_i, 0,
                            float(uvs[vi, 0]), 1.0 - float(uvs[vi, 1]),
                            bi_out[0], bi_out[1], bi_out[2], bi_out[3],
                            bw_out[0], bw_out[1], bw_out[2], bw_out[3],
                        ))
                    bindices.append(out_vi)
            final_batches.append((tex_id, palette, bverts, bindices))

    # Sort batches: opaque body batches first, cutout/alpha-tested batches last, grouped by tex_id
    final_batches.sort(key=lambda b: (1 if tex_has_alpha.get(int(b[0]), False) else 0, int(b[0])))

    # Inline ref-pose FK + skinning verification (must match bind pose within 1 mm!)
    nbones = len(out_skel["bones"])
    gpose = []
    skin_mats = []
    for i, b in enumerate(out_skel["bones"]):
        t, q, s = out_ref_local[i]
        lm = trs_to_mat4(t, q, s)
        p = b["parent"]
        gm = (gpose[p] @ lm) if (0 <= p < i) else lm
        gpose.append(gm)
        ib4 = np.eye(4, dtype=np.float64)
        ib4[:3, :] = out_inv_bind[i][:3, :]
        skin_mats.append(gm @ ib4)

    max_vert_err = 0.0
    for _tid, palette, bverts, _bindices in final_batches:
        for v in bverts:
            p0 = np.array([v[0], v[1], v[2], 1.0], dtype=np.float64)
            ps = np.zeros(3, dtype=np.float64)
            for k in range(4):
                w = v[13 + k] / 255.0
                if w > 0.0:
                    ob = palette[v[9 + k] // 3]
                    ps += w * (skin_mats[ob] @ p0)[:3]
            err = float(np.linalg.norm(ps - p0[:3]))
            if err > max_vert_err:
                max_vert_err = err
    assert max_vert_err < 0.001, f"{out_path.name}: ref-pose maxVertErrFromBind={max_vert_err:.6f} m >= 0.001 m!"

    socket_idx = -1
    if socket_bone_name and socket_bone_name in out_skel["name_to_idx"]:
        socket_idx = out_skel["name_to_idx"][socket_bone_name]

    out = bytearray(struct.pack("<4sIIIhH", b"P3SK", 2, nbones, len(final_batches), socket_idx, 0))
    for i, b in enumerate(out_skel["bones"]):
        t, q, s = out_ref_local[i]
        out += struct.pack(
            "<i3f4f3f",
            b["parent"],
            float(t[0]), float(t[1]), float(t[2]),
            float(q[0]), float(q[1]), float(q[2]), float(q[3]),
            float(s[0]), float(s[1]), float(s[2]),
        )
        ib = out_inv_bind[i][:3, :]
        out += ib.astype(np.float32).tobytes()

    for tex_id, palette, bverts, bindices in final_batches:
        pal_padded = palette + [0] * (20 - len(palette))
        out += struct.pack("<hBB20BII", tex_id, len(palette), 0, *pal_padded, len(bverts), len(bindices))
        for v in bverts:
            out += struct.pack("<3f4b2f4B4B", *v)
        out += np.array(bindices, dtype=np.uint16).tobytes()
        if (len(bindices) * 2) % 4 != 0:
            out += b"\x00\x00"

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))
    max_b = max(len(b[1]) for b in final_batches)
    tex_seq = [b[0] for b in final_batches]
    print(
        f"Compiled {out_path.name:24s}: {len(out)/1024:5.1f} KB | bones={nbones:2d} "
        f"| batches={len(final_batches):2d} tex={tex_seq} | max_pal={max_b:2d} | err={max_vert_err:.5f}m"
    )


def _norm_quat(q: np.ndarray) -> np.ndarray:
    n = float(np.linalg.norm(q))
    return (q / n).astype(np.float32) if n > 1e-6 else np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float32)


def _read_time_markers(bs: bytes, p: int, nkeys: int, nframes: int) -> tuple[list[int], int]:
    p = (p + 3) & ~3
    if nframes <= 255:
        times = list(struct.unpack_from(f"<{nkeys}B", bs, p))
        p += nkeys
    else:
        times = list(struct.unpack_from(f"<{nkeys}H", bs, p))
        p += nkeys * 2
    return times, p


def decode_per_track_pos(bs: bytes, offset: int, nframes: int) -> tuple[list[np.ndarray], list[int] | None]:
    if offset < 0:
        return [], None
    packed = struct.unpack_from("<I", bs, offset)[0]
    nkeys = packed & 0xFFFFFF
    flags = (packed >> 24) & 0xF
    fmt = (packed >> 28) & 0xF
    has_times = (flags & 8) != 0
    p = offset + 4
    vals: list[np.ndarray] = []

    if fmt == 1:  # ACF_Float96NoW
        for _ in range(nkeys):
            x = struct.unpack_from("<f", bs, p)[0] if (flags & 1) else 0.0
            if flags & 1: p += 4
            y = struct.unpack_from("<f", bs, p)[0] if (flags & 2) else 0.0
            if flags & 2: p += 4
            z = struct.unpack_from("<f", bs, p)[0] if (flags & 4) else 0.0
            if flags & 4: p += 4
            vals.append(np.array([x, y, z], dtype=np.float32))
    elif fmt == 2:  # ACF_Fixed48NoW (FVectorFixed48: uint16 biased by 255)
        for _ in range(nkeys):
            x = float(struct.unpack_from("<H", bs, p)[0] - 255) if (flags & 1) else 0.0
            if flags & 1: p += 2
            y = float(struct.unpack_from("<H", bs, p)[0] - 255) if (flags & 2) else 0.0
            if flags & 2: p += 2
            z = float(struct.unpack_from("<H", bs, p)[0] - 255) if (flags & 4) else 0.0
            if flags & 4: p += 2
            vals.append(np.array([x, y, z], dtype=np.float32))
    elif fmt == 3:  # ACF_IntervalFixed32NoW (FVectorIntervalFixed32NoW)
        mins = [0.0, 0.0, 0.0]
        rngs = [0.0, 0.0, 0.0]
        for c in range(3):
            if flags & (1 << c):
                mins[c], rngs[c] = struct.unpack_from("<ff", bs, p)
                p += 8
        for _ in range(nkeys):
            w = struct.unpack_from("<I", bs, p)[0]
            p += 4
            x = mins[0] + (((w & 0x3FF) - 511) / 511.0) * rngs[0] if (flags & 1) else 0.0
            y = mins[1] + ((((w >> 10) & 0x7FF) - 1023) / 1023.0) * rngs[1] if (flags & 2) else 0.0
            z = mins[2] + ((((w >> 21) & 0x7FF) - 1023) / 1023.0) * rngs[2] if (flags & 4) else 0.0
            vals.append(np.array([x, y, z], dtype=np.float32))
    elif fmt == 6:  # ACF_Identity
        return [np.zeros(3, dtype=np.float32)], None
    else:
        raise ValueError(f"Unsupported PerTrack pos fmt={fmt}")

    times = None
    if has_times and nkeys > 1:
        times, _ = _read_time_markers(bs, p, nkeys, nframes)
    return vals, times


def decode_per_track_rot(bs: bytes, offset: int, nframes: int) -> tuple[list[np.ndarray], list[int] | None]:
    if offset < 0:
        return [], None
    packed = struct.unpack_from("<I", bs, offset)[0]
    nkeys = packed & 0xFFFFFF
    flags = (packed >> 24) & 0xF
    fmt = (packed >> 28) & 0xF
    has_times = (flags & 8) != 0
    p = offset + 4
    vals: list[np.ndarray] = []

    if fmt == 1:  # ACF_Float96NoW
        for _ in range(nkeys):
            x = struct.unpack_from("<f", bs, p)[0] if (flags & 1) else 0.0
            if flags & 1: p += 4
            y = struct.unpack_from("<f", bs, p)[0] if (flags & 2) else 0.0
            if flags & 2: p += 4
            z = struct.unpack_from("<f", bs, p)[0] if (flags & 4) else 0.0
            if flags & 4: p += 4
            w2 = max(0.0, 1.0 - (x * x + y * y + z * z))
            vals.append(_norm_quat(np.array([x, y, z, math.sqrt(w2)], dtype=np.float32)))
    elif fmt == 2:  # ACF_Fixed48NoW (FQuatFixed48NoW)
        for _ in range(nkeys):
            x = (struct.unpack_from("<H", bs, p)[0] - 32767) / 32767.0 if (flags & 1) else 0.0
            if flags & 1: p += 2
            y = (struct.unpack_from("<H", bs, p)[0] - 32767) / 32767.0 if (flags & 2) else 0.0
            if flags & 2: p += 2
            z = (struct.unpack_from("<H", bs, p)[0] - 32767) / 32767.0 if (flags & 4) else 0.0
            if flags & 4: p += 2
            w2 = max(0.0, 1.0 - (x * x + y * y + z * z))
            vals.append(_norm_quat(np.array([x, y, z, math.sqrt(w2)], dtype=np.float32)))
    elif fmt == 3:  # ACF_IntervalFixed32NoW (FQuatIntervalFixed32NoW)
        mins = [0.0, 0.0, 0.0]
        rngs = [0.0, 0.0, 0.0]
        for c in range(3):
            if flags & (1 << c):
                mins[c], rngs[c] = struct.unpack_from("<ff", bs, p)
                p += 8
        for _ in range(nkeys):
            w = struct.unpack_from("<I", bs, p)[0]
            p += 4
            x = mins[0] + ((((w >> 21) & 0x7FF) - 1023) / 1023.0) * rngs[0] if (flags & 1) else 0.0
            y = mins[1] + ((((w >> 10) & 0x7FF) - 1023) / 1023.0) * rngs[1] if (flags & 2) else 0.0
            z = mins[2] + (((w & 0x3FF) - 511) / 511.0) * rngs[2] if (flags & 4) else 0.0
            w2 = max(0.0, 1.0 - (x * x + y * y + z * z))
            vals.append(_norm_quat(np.array([x, y, z, math.sqrt(w2)], dtype=np.float32)))
    elif fmt == 6:  # ACF_Identity
        return [np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float32)], None
    else:
        raise ValueError(f"Unsupported PerTrack rot fmt={fmt}")

    times = None
    if has_times and nkeys > 1:
        times, _ = _read_time_markers(bs, p, nkeys, nframes)
    return vals, times


def sample_pos_at(vals: list[np.ndarray], times: list[int] | None, fi: int, nframes: int) -> np.ndarray:
    n = len(vals)
    if n == 1:
        return vals[0]
    if times is None:
        fp = fi * (n - 1) / max(1, nframes - 1)
        k0 = min(int(fp), n - 1)
        k1 = min(k0 + 1, n - 1)
        alpha = fp - k0
        return vals[k0] * (1.0 - alpha) + vals[k1] * alpha
    if fi <= times[0]:
        return vals[0]
    if fi >= times[-1]:
        return vals[-1]
    for k in range(n - 1):
        if times[k] <= fi <= times[k + 1]:
            span = times[k + 1] - times[k]
            alpha = (fi - times[k]) / span if span > 0 else 0.0
            return vals[k] * (1.0 - alpha) + vals[k + 1] * alpha
    return vals[-1]


def _nlerp(a: np.ndarray, b: np.ndarray, t: float) -> np.ndarray:
    d = float(np.dot(a, b))
    s = -1.0 if d < 0.0 else 1.0
    r = a * (1.0 - t) + (b * s) * t
    return _norm_quat(r)


def sample_rot_at(vals: list[np.ndarray], times: list[int] | None, fi: int, nframes: int) -> np.ndarray:
    n = len(vals)
    if n == 1:
        return vals[0]
    if times is None:
        fp = fi * (n - 1) / max(1, nframes - 1)
        k0 = min(int(fp), n - 1)
        k1 = min(k0 + 1, n - 1)
        alpha = fp - k0
        return _nlerp(vals[k0], vals[k1], alpha)
    if fi <= times[0]:
        return vals[0]
    if fi >= times[-1]:
        return vals[-1]
    for k in range(n - 1):
        if times[k] <= fi <= times[k + 1]:
            span = times[k + 1] - times[k]
            alpha = (fi - times[k]) / span if span > 0 else 0.0
            return _nlerp(vals[k], vals[k + 1], alpha)
    return vals[-1]


def decode_track_table(ablob: bytes, off_base: int, ntracks: int, nb_ref: int) -> list[int]:
    track_to_ref = list(range(min(ntracks, nb_ref)))
    for pos in range(0, max(0, off_base - ntracks * 4)):
        if struct.unpack_from("<I", ablob, pos)[0] == ntracks:
            cand = struct.unpack_from(f"<{ntracks}i", ablob, pos + 4)
            if all(0 <= x < nb_ref for x in cand) and len(set(cand)) == ntracks:
                track_to_ref = list(cand)
                break
    return track_to_ref


def decode_remove_linear_keys(
    ablob: bytes,
    fpos: int,
    codec_pos: int,
    nb_ref: int,
) -> tuple[int, list[int], dict[int, tuple[list[np.ndarray], list[int] | None]], dict[int, tuple[list[np.ndarray], list[int] | None]]]:
    nframes, _fmt_word, bs_sz_hdr, n_offsets, scale_cnt, _scale_stride = struct.unpack_from("<iiiiii", ablob, fpos + 4)
    _key_fmt, trans_fmt, rot_fmt, _scale_fmt = struct.unpack_from("<BBBB", ablob, fpos + 8)
    assert trans_fmt == 0, f"Unsupported RemoveLinearKeys trans_fmt={trans_fmt}"
    assert rot_fmt == 1, f"Unsupported RemoveLinearKeys rot_fmt={rot_fmt}"
    ntracks = n_offsets // 4
    bs_end = codec_pos - 4
    bs_start = bs_end - bs_sz_hdr
    assert bs_start > 0, "no CompressedByteStream (RemoveLinearKeys)"
    bs = ablob[bs_start:bs_end]
    off_base = bs_start - scale_cnt * 4 - n_offsets * 4
    track_offs = struct.unpack_from(f"<{n_offsets}i", ablob, off_base)
    track_to_ref = decode_track_table(ablob, off_base, ntracks, nb_ref)

    pos_tracks = {}
    rot_tracks = {}
    for ti in range(ntracks):
        t_off, t_num, r_off, r_num = track_offs[ti * 4 : (ti + 1) * 4]
        if t_num > 0 and t_off >= 0:
            assert 0 <= t_off < bs_sz_hdr, f"Invalid RLK t_off={t_off}"
            p = t_off
            vals = []
            for _ in range(t_num):
                x, y, z = struct.unpack_from("<3f", bs, p)
                p += 12
                vals.append(np.array([x, y, z], dtype=np.float32))
            times = None
            if t_num > 1:
                times, _ = _read_time_markers(bs, p, t_num, nframes)
            pos_tracks[ti] = (vals, times)
        if r_num > 0 and r_off >= 0:
            assert 0 <= r_off < bs_sz_hdr, f"Invalid RLK r_off={r_off}"
            p = r_off
            vals = []
            for _ in range(r_num):
                x, y, z = struct.unpack_from("<3f", bs, p)
                p += 12
                w2 = max(0.0, 1.0 - (x * x + y * y + z * z))
                vals.append(_norm_quat(np.array([x, y, z, math.sqrt(w2)], dtype=np.float32)))
            times = None
            if r_num > 1:
                times, _ = _read_time_markers(bs, p, r_num, nframes)
            rot_tracks[ti] = (vals, times)
    return nframes, track_to_ref, pos_tracks, rot_tracks


def convert_anim(
    uasset_path: Path,
    ref_skel: dict,
    mesh_skel: dict,
    out_path: Path,
    max_frames: int = 45,
    strip_root_xz: bool = False,
    strip_root_xyz: bool = False,
    retarget_nonroot_rot_only: bool = False,
    trim_b1_above_y: float | None = None,
    fallback_bone_rots: dict[int, np.ndarray] | None = None,
) -> np.ndarray:
    assert uasset_path.exists(), f"Missing anim source: {uasset_path}"
    pkg = UEPackage(uasset_path)
    ex = next(e for e in pkg.exports if pkg.export_class_name(e) == "AnimSequence")
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    end = ex["serial_offset"] + ex["serial_size"]
    props = pkg.read_property_list(r, end)
    seq_len = float(props.get("SequenceLength", 1.0))
    ablob = pkg.full_bytes[r.pos : end]

    footer_m = ablob.rfind(b"CurveCompressionCodec")
    assert footer_m > 0, f"no CurveCompressionCodec in {uasset_path.name}"
    fpos = ablob.find(b"\x00", footer_m) + 1
    nb_ref = len(ref_skel["bones"])

    pt_pos = ablob.find(b"AnimCompress_PerTrackCompression")
    rlk_pos = ablob.find(b"AnimCompress_RemoveLinearKeys")

    pos_tracks: dict[int, tuple[list[np.ndarray], list[int] | None]] = {}
    rot_tracks: dict[int, tuple[list[np.ndarray], list[int] | None]] = {}

    if pt_pos > 0:
        codec_name = "PerTrack"
        nframes = struct.unpack_from("<i", ablob, fpos + 4)[0]
        bs_sz_hdr = struct.unpack_from("<i", ablob, fpos + 12)[0]
        n_offsets = struct.unpack_from("<i", ablob, fpos + 16)[0]
        scale_cnt, _scale_stride = struct.unpack_from("<ii", ablob, fpos + 20)
        ntracks = n_offsets // 2

        bs_end = pt_pos - 4
        bs_start = bs_end - bs_sz_hdr
        assert bs_start > 0, f"no CompressedByteStream in {uasset_path.name}"
        bs = ablob[bs_start:bs_end]

        off_base = bs_start - scale_cnt * 4 - n_offsets * 4
        track_offs = struct.unpack_from(f"<{n_offsets}i", ablob, off_base)
        scale_offs = struct.unpack_from(f"<{scale_cnt}i", ablob, bs_start - scale_cnt * 4) if scale_cnt > 0 else ()

        for o in track_offs:
            assert o == -1 or (0 <= o < bs_sz_hdr), f"Invalid track offset {o} (bs_sz={bs_sz_hdr}) in {uasset_path.name}"
        for o in scale_offs:
            assert o == -1 or (0 <= o < bs_sz_hdr), f"Invalid scale offset {o} (bs_sz={bs_sz_hdr}) in {uasset_path.name}"

        track_to_ref = decode_track_table(ablob, off_base, ntracks, nb_ref)
        for ti in range(ntracks):
            po = track_offs[ti * 2]
            ro = track_offs[ti * 2 + 1]
            if po >= 0:
                pv, pt = decode_per_track_pos(bs, po, nframes)
                if pv:
                    pos_tracks[ti] = (pv, pt)
            if ro >= 0:
                rv, rt = decode_per_track_rot(bs, ro, nframes)
                if rv:
                    rot_tracks[ti] = (rv, rt)
    elif rlk_pos > 0:
        codec_name = "RLK"
        nframes, track_to_ref, pos_tracks, rot_tracks = decode_remove_linear_keys(ablob, fpos, rlk_pos, nb_ref)
    else:
        raise RuntimeError(f"Unsupported compression codec in {uasset_path.name}")

    track_to_mesh_bone = {}
    track_retarget = {}
    for ti, ref_bi in enumerate(track_to_ref):
        bname = ref_skel["bones"][ref_bi]["name"]
        if bname in mesh_skel["name_to_idx"]:
            track_to_mesh_bone[ti] = mesh_skel["name_to_idx"][bname]
            rmodes = ref_skel.get("retarget_modes") or []
            track_retarget[ti] = rmodes[ref_bi] if ref_bi < len(rmodes) else "Animation"
    mesh_bone_to_track = {mb: ti for ti, mb in track_to_mesh_bone.items()}

    nbones = len(mesh_skel["bones"])
    src_frames = max(1, nframes)
    if src_frames > max_frames:
        sample_idxs = [int(round(i * (src_frames - 1) / (max_frames - 1))) for i in range(max_frames)]
    else:
        sample_idxs = list(range(src_frames))

    # Build per-bone track-presence & retargeting mask (P3AN v2)
    bone_flags = bytearray(nbones)
    for bi in range(nbones):
        ti = mesh_bone_to_track.get(bi, -1)
        if ti >= 0:
            flags = 0
            allow_trans = (not retarget_nonroot_rot_only) or (bi <= 1)
            if allow_trans and ti in pos_tracks and track_retarget.get(ti, "Animation") != "Skeleton":
                flags |= 1
            if ti in rot_tracks:
                flags |= 2
            bone_flags[bi] = flags

    # Evaluate all frames first so we can check/strip root motion or trim intro drops
    start_src_fi = 0
    if trim_b1_above_y is not None and nbones > 1:
        b1_ti = mesh_bone_to_track.get(1, -1)
        if b1_ti >= 0 and b1_ti in pos_tracks:
            pv, pt = pos_tracks[b1_ti]
            for fi_chk in range(src_frames):
                pk = sample_pos_at(pv, pt, fi_chk, src_frames)
                eng_p = ue_pos_to_eng(float(pk[0]), float(pk[1]), float(pk[2]))
                if float(eng_p[1]) <= trim_b1_above_y:
                    start_src_fi = fi_chk
                    break
            if start_src_fi > 0:
                kept = max(1, src_frames - start_src_fi)
                seq_len = seq_len * (kept / float(src_frames))
                if kept > max_frames:
                    sample_idxs = [start_src_fi + int(round(i * (kept - 1) / (max_frames - 1))) for i in range(max_frames)]
                else:
                    sample_idxs = list(range(start_src_fi, src_frames))

    poses = np.empty((len(sample_idxs), nbones, 7), dtype=np.float32)
    for s_idx, fi in enumerate(sample_idxs):
        for bi in range(nbones):
            ref_t, ref_q, _ = mesh_skel["ref_local"][bi]
            t_out = ref_t.copy()
            q_out = ref_q.copy()
            ti = mesh_bone_to_track.get(bi, -1)
            if ti >= 0:
                if (bone_flags[bi] & 1) and ti in pos_tracks:
                    pv, pt = pos_tracks[ti]
                    pk = sample_pos_at(pv, pt, fi, src_frames)
                    t_out = ue_pos_to_eng(float(pk[0]), float(pk[1]), float(pk[2]))
                if (bone_flags[bi] & 2) and ti in rot_tracks:
                    rv, rt = rot_tracks[ti]
                    rk = sample_rot_at(rv, rt, fi, src_frames)
                    q_out = ue_quat_to_eng(float(rk[0]), float(rk[1]), float(rk[2]), float(rk[3]))
            poses[s_idx, bi, :3] = t_out
            poses[s_idx, bi, 3:] = q_out

    if fallback_bone_rots:
        for bi, q_fb in fallback_bone_rots.items():
            if 0 <= bi < nbones and (bone_flags[bi] & 2) == 0:
                poses[:, bi, 3:] = _norm_quat(np.asarray(q_fb, dtype=np.float32))
                bone_flags[bi] |= 2

    stripped_note = ""
    if trim_b1_above_y is not None and nbones > 1:
        poses[:, 1, 0] = 0.0
        poses[:, 1, 2] = 0.0
        stripped_note += f" [trim_b1_y<={trim_b1_above_y:.2f}m start={start_src_fi}]"
    if strip_root_xyz and nbones > 0:
        poses[:, 0, :3] = 0.0
        stripped_note += " [strip_root_xyz]"
    elif strip_root_xz and nbones > 0:
        b0_ptp = float(max(np.ptp(poses[:, 0, 0]), np.ptp(poses[:, 0, 2])))
        b0_max = float(np.max(np.abs(poses[:, 0, [0, 2]])))
        if b0_ptp > 0.5 or b0_max > 0.5:
            poses[:, 0, 0] = 0.0
            poses[:, 0, 2] = 0.0
            stripped_note += f" [strip_root_xz b0={b0_max:.2f}m]"
        elif nbones > 1 and out_path.name.startswith("sword_"):
            b1_max = float(np.max(np.abs(poses[:, 1, [0, 2]])))
            if b1_max > 0.8:
                poses[:, 1, 0] = float(mesh_skel["ref_local"][1][0][0])
                poses[:, 1, 2] = float(mesh_skel["ref_local"][1][0][2])
                stripped_note += f" [strip_b1_xz={b1_max:.2f}m]"

    assert np.all(np.isfinite(poses)), f"Non-finite pose value in {out_path.name}"
    q_norms = np.linalg.norm(poses[:, :, 3:], axis=2)
    assert np.all((q_norms >= 0.999) & (q_norms <= 1.001)), (
        f"Non-unit quaternion in {out_path.name}: [{q_norms.min():.5f}, {q_norms.max():.5f}]"
    )

    out = bytearray(struct.pack("<4sIIfI", b"P3AN", 2, nbones, seq_len, len(sample_idxs)))
    pad_len = (4 - (nbones % 4)) % 4
    out += bytes(bone_flags) + (b"\x00" * pad_len)
    out += poses.tobytes()

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))
    print(
        f"Compiled {out_path.name:24s}: {len(out)/1024:5.1f} KB | {codec_name:8s} "
        f"| frames={len(sample_idxs):2d}/{src_frames:3d} | dur={seq_len:.2f}s{stripped_note}"
    )
    return poses


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
) -> dict:
    global CONTENT_ROOT, BUILD_DIR, ROMFS_SKEL, ROMFS_ANIM, TEX_MANIFEST
    del bin_dir
    CONTENT_ROOT = Path(content_root)
    BUILD_DIR = Path(work_dir)
    ROMFS_SKEL = Path(out_dir) / "skel"
    ROMFS_ANIM = Path(out_dir) / "anim"
    TEX_MANIFEST = Path(out_dir) / "tex/tex_manifest.bin"
    ROMFS_SKEL.mkdir(parents=True, exist_ok=True)
    ROMFS_ANIM.mkdir(parents=True, exist_ok=True)

    tex_has_alpha = load_tex_has_alpha()

    # --- 1. Sybil (12 outfits + spiritForm) ---
    sybil_skel = load_skeleton(CONTENT_ROOT / "Meshes/Characters/dreamLady_Skeleton.uasset")
    outfit_paths = [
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
    ]
    for idx, rel in enumerate(outfit_paths):
        p = CONTENT_ROOT / rel
        if p.exists():
            m = load_skeletal_mesh(p)
            build_p3sk(m, ROMFS_SKEL / f"outfit_{idx}.p3sk", socket_bone_name="handSlot_R", target_skel=sybil_skel, tex_has_alpha=tex_has_alpha)
            if idx == 1:
                build_p3sk(m, ROMFS_SKEL / "sybil.p3sk", socket_bone_name="handSlot_R", target_skel=sybil_skel, tex_has_alpha=tex_has_alpha)

    spirit_p = CONTENT_ROOT / "Meshes/Characters/sybil_spiritForm.uasset"
    if spirit_p.exists():
        sm = load_skeletal_mesh(spirit_p)
        build_p3sk(sm, ROMFS_SKEL / "sybil_spiritForm.p3sk", socket_bone_name="handSlot_R", target_skel=sybil_skel, tex_has_alpha=tex_has_alpha)

    sybil_anims = {
        "sybil_idle": "Animations/Player/dreamLady_Idle.uasset",
        "sybil_run": "Animations/Player/dreamLady_Run1.uasset",
        "sybil_jump": "Animations/Player/dreamLady_Jump.uasset",
        "sybil_fall": "Animations/Player/dreamLady_JumpLoop.uasset",
        "sybil_slide": "Animations/Player/dreamLady_Slide.uasset",
        "sybil_longjump": "Animations/Player/dreamLady_LongJump.uasset",
        "sybil_backflip": "Animations/Player/dreamLady_BackFlip.uasset",
        "sybil_highjump": "Animations/Player/dreamLady_HighJump.uasset",
        "sybil_crouch": "Animations/Player/dreamLady_Crouch.uasset",
        "sybil_plunge": "Animations/Player/dreamLady_Bounce.uasset",
        "sybil_wallkick": "Animations/Player/dreamLady_WallKickJump.uasset",
        "sybil_wallride_l": "Animations/Player/dreamLady_WallRide_Left.uasset",
        "sybil_wallride_r": "Animations/Player/dreamLady_WallRide_Right.uasset",
        "sybil_atk1": "Animations/Player/Attacks/dreamLady_Attack_GF1.uasset",
        "sybil_atk2": "Animations/Player/Attacks/dreamLady_Attack_GF2.uasset",
        "sybil_atk3": "Animations/Player/Attacks/dreamLady_Attack_GF3.uasset",
        "sybil_throw": "Animations/Player/dreamLady_WeaponThrow.uasset",
        "sybil_heal": "Animations/Player/dreamLady_ChannelLoop.uasset",
        "sybil_sit": "Animations/Player/dreamLady_SitIdle.uasset",
        "sybil_titlefloat": "Animations/Player/dreamLady_TitleFloat.uasset",
        "sybil_land": "Animations/Player/dreamLady_Landing.uasset",
        "sybil_hardland": "Animations/Player/dreamLady_HardLanding.uasset",
        "sybil_polegrab": "Animations/Player/dreamLady_PoleGrab.uasset",
        "sybil_poleclimb": "Animations/Player/dreamLady_PoleClimb.uasset",
        "sybil_poledescend": "Animations/Player/dreamLady_PoleDescend.uasset",
        "sybil_poleperch": "Animations/Player/dreamLady_PoleToPerch.uasset",
        "sybil_ledgegrab": "Animations/Player/dreamLady_LedgeGrab.uasset",
        "sybil_ledgejump": "Animations/Player/dreamLady_LedgeJump.uasset",
        "sybil_bunnyhop": "Animations/Player/dreamLady_BunnyhopJump.uasset",
        "sybil_dropatk": "Animations/Player/dreamLady_DropAttack.uasset",
        "sybil_atk_gl1": "Animations/Player/Attacks/dreamLady_Attack_GL1.uasset",
        "sybil_atk_gl2": "Animations/Player/Attacks/dreamLady_Attack_GL2.uasset",
        "sybil_guard": "Animations/Player/Attacks/dreamLady_Guard_Main.uasset",
        "sybil_flinch": "Animations/Player/dreamLady_Flinch.uasset",
        "sybil_knockback": "Animations/Player/dreamLady_KnockBack.uasset",
        "sybil_getup": "Animations/Player/dreamLady_Getup.uasset",
        "sybil_sit_enter": "Animations/Player/dreamLady_Sit.uasset",
        "sybil_sit_low": "Animations/Player/dreamLady_SitLowIdle.uasset",
    }
    inplace_strip = {
        "sybil_poleperch", "sybil_polegrab", "sybil_poleclimb",
        "sybil_poledescend", "sybil_ledgegrab", "sybil_ledgejump",
        "sybil_slide", "sybil_crouch",
    }
    for name, rel in sybil_anims.items():
        convert_anim(CONTENT_ROOT / rel, sybil_skel, sybil_skel, ROMFS_ANIM / f"{name}.p3an",
                     strip_root_xyz=(name in inplace_strip))

    # --- 2. Goatling NPC ---
    goat_p = CONTENT_ROOT / "Meshes/Characters/goatling.uasset"
    if goat_p.exists():
        gm = load_skeletal_mesh(goat_p)
        gskel = load_skeleton(CONTENT_ROOT / "Meshes/Characters/goatling_Skeleton.uasset")
        build_p3sk(gm, ROMFS_SKEL / "goatling.p3sk", tex_has_alpha=tex_has_alpha)
        convert_anim(CONTENT_ROOT / "Animations/NPC/goatling_Idle_Anim.uasset", gskel, gm["skel"], ROMFS_ANIM / "goatling_idle.p3an")
        convert_anim(CONTENT_ROOT / "Animations/NPC/goatling_Converse_OneHand.uasset", gskel, gm["skel"], ROMFS_ANIM / "goatling_talk.p3an")

    # --- 3. The Princess Boss + all 9 anims ---
    prin_p = CONTENT_ROOT / "Meshes/Skeletal/psuedoPrincess.uasset"
    if prin_p.exists():
        pm = load_skeletal_mesh(prin_p)
        pskel = load_skeleton(CONTENT_ROOT / "Meshes/Skeletal/psuedoPrincess_Skeleton.uasset")
        build_p3sk(pm, ROMFS_SKEL / "princess.p3sk", tex_has_alpha=tex_has_alpha)
        for out_n, fn in [
            ("princess_idle", "psuedoPrincess_Idle.uasset"),
            ("princess_clap", "psuedoPrincess_Clap.uasset"),
            ("princess_fire1", "psuedoPrincess_FireProjectile_1.uasset"),
            ("princess_firespin", "psuedoPrincess_FireProjectile_Spin.uasset"),
            ("princess_charge", "psuedoPrincess_HugeCharge.uasset"),
            ("princess_hurt", "psuedoPrincess_Hurt.uasset"),
            ("princess_melee1", "psuedoPrincess_MeleeCombo1.uasset"),
            ("princess_melee2", "psuedoPrincess_MeleeCombo2.uasset"),
            ("princess_spin", "psuedoPrincess_Spin1.uasset"),
        ]:
            convert_anim(CONTENT_ROOT / "Animations/Enemies/boss_Princess" / fn, pskel, pm["skel"], ROMFS_ANIM / f"{out_n}.p3an", max_frames=36, strip_root_xz=True)

    # --- 4. Strong Eyes (Keeper) & Statue (shared skeleton: 48 bones) ---
    statue_skel = load_skeleton(CONTENT_ROOT / "Meshes/Skeletal/enemy_Statue_Skeleton.uasset")
    keeper_tail_bandage_rest: dict[int, np.ndarray] = {}
    keeper_p = CONTENT_ROOT / "Meshes/Skeletal/enemy_Keeper.uasset"
    if keeper_p.exists():
        km = load_skeletal_mesh(keeper_p)
        build_p3sk(km, ROMFS_SKEL / "enemy_keeper.p3sk", socket_bone_name="handHold_R", target_skel=statue_skel, tex_has_alpha=tex_has_alpha)
        intro_poses = convert_anim(
            CONTENT_ROOT / "Animations/Enemies/statue-keeper/enemy_Keeper_Keeper_Intro.uasset",
            statue_skel, statue_skel, ROMFS_ANIM / "keeper_intro.p3an",
            max_frames=32, retarget_nonroot_rot_only=True, trim_b1_above_y=1.50,
        )
        for bi in range(40, 47):
            keeper_tail_bandage_rest[bi] = intro_poses[-1, bi, 3:].copy()
        for out_n, fn in [
            ("keeper_walk", "enemy_Keeper_Keeper_Walk.uasset"),
            ("keeper_idle", "enemy_Keeper_Keeper_Idle.uasset"),
            ("keeper_howl", "enemy_Keeper_Keeper_Howl.uasset"),
            ("keeper_stagger", "enemy_Keeper_Keeper_Stagger.uasset"),
            ("keeper_jumpattack", "enemy_Keeper_Keeper_JumpAttack.uasset"),
            ("keeper_atk_rev", "enemy_Keeper_Keeper_Attack_Reverse.uasset"),
            ("keeper_charge", "enemy_Keeper_Keeper_ChargeAttack.uasset"),
        ]:
            convert_anim(
                CONTENT_ROOT / "Animations/Enemies/statue-keeper" / fn,
                statue_skel, statue_skel, ROMFS_ANIM / f"{out_n}.p3an",
                max_frames=32, strip_root_xz=True,
                retarget_nonroot_rot_only=True, fallback_bone_rots=keeper_tail_bandage_rest,
            )

    statue_p = CONTENT_ROOT / "Meshes/Skeletal/enemy_Statue.uasset"
    if statue_p.exists():
        stm = load_skeletal_mesh(statue_p)
        build_p3sk(stm, ROMFS_SKEL / "enemy_statue.p3sk", target_skel=statue_skel, tex_has_alpha=tex_has_alpha)
        for out_n, fn in [
            ("statue_idle", "enemy_Statue_Idle.uasset"),
            ("statue_walk", "enemy_Statue_Walk.uasset"),
            ("statue_atk1", "enemy_Statue_Attack1.uasset"),
            ("statue_atk2", "enemy_Statue_Attack2.uasset"),
            ("statue_wake", "enemy_Statue_Wake.uasset"),
            ("statue_inactive", "enemy_Statue_Inactive.uasset"),
        ]:
            convert_anim(
                CONTENT_ROOT / "Animations/Enemies" / fn,
                statue_skel, statue_skel, ROMFS_ANIM / f"{out_n}.p3an",
                max_frames=30, strip_root_xz=True,
                retarget_nonroot_rot_only=True, fallback_bone_rots=keeper_tail_bandage_rest,
            )

    # --- 5. Remaining 7 Regular Enemies ---
    enemy_specs = [
        ("enemy_egg", "Meshes/Skeletal/enemy_egg.uasset", "Meshes/Skeletal/enemy_egg_Skeleton.uasset", [
            ("egg_idle", "Animations/Enemies/enemy_egg_Idle.uasset"),
            ("egg_walk", "Animations/Enemies/enemy_Egg_walk.uasset"),
        ]),
        ("enemy_horn", "Meshes/Skeletal/enemy_Horn.uasset", "Meshes/Skeletal/enemy_Horn_Skeleton.uasset", [
            ("horn_idle", "Animations/Enemies/enemy_Horn_Idle.uasset"),
            ("horn_atk", "Animations/Enemies/enemy_Horn_Attack.uasset"),
        ]),
        ("enemy_maid", "Meshes/Skeletal/enemy_dullahanMaid.uasset", "Meshes/Skeletal/enemy_dullahanMaid_Skeleton.uasset", [
            ("maid_cast", "Animations/Enemies/enemy_dullahanMaid_Maid_Cast.uasset"),
            ("maid_atk1", "Animations/Enemies/maid/enemy_dullahanMaid_Maid_Attack1.uasset"),
            ("maid_spin", "Animations/Enemies/maid/enemy_dullahanMaid_Maid_SpinAttack.uasset"),
        ]),
        ("enemy_sword", "Meshes/Skeletal/enemy_sword.uasset", "Meshes/Skeletal/enemy_sword_Skeleton.uasset", [
            ("sword_idle", "Animations/Enemies/enemy_sword_Idle.uasset"),
            ("sword_walk", "Animations/Enemies/enemy_Sword_Walk.uasset"),
            ("sword_windup", "Animations/Enemies/enemy_Sword_AttackWindup.uasset"),
            ("sword_spin", "Animations/Enemies/enemy_Sword_JumpSpinAttack.uasset"),
            ("sword_land", "Animations/Enemies/enemy_Sword_Land.uasset"),
        ]),
        ("enemy_trimask", "Meshes/Skeletal/enemy_triMask.uasset", "Meshes/Skeletal/enemy_triMask_Skeleton.uasset", [
            ("trimask_anim", "Meshes/Skeletal/enemy_triMask_Anim.uasset"),
        ]),
        ("enemy_ward", "Meshes/Skeletal/enemy_ward.uasset", "Meshes/Skeletal/enemy_ward_Skeleton.uasset", [
            ("ward_anim", "Animations/Enemies/enemy_ward_Anim.uasset"),
            ("ward_death", "Animations/Enemies/enemy_ward_Ward_Death.uasset"),
        ]),
        ("enemy_wheel", "Meshes/Skeletal/enemy_wheel.uasset", "Meshes/Skeletal/enemy_wheel_Skeleton.uasset", [
            ("wheel_anim", "Animations/Enemies/enemy_wheel_Anim.uasset"),
        ]),
    ]
    for ename, mrel, srel, alist in enemy_specs:
        mp = CONTENT_ROOT / mrel
        sp = CONTENT_ROOT / srel
        if not mp.exists() or not sp.exists():
            raise RuntimeError(f"Missing enemy {ename}")
        em = load_skeletal_mesh(mp)
        eskel = load_skeleton(sp)
        build_p3sk(em, ROMFS_SKEL / f"{ename}.p3sk", tex_has_alpha=tex_has_alpha)
        for aname, arel in alist:
            convert_anim(CONTENT_ROOT / arel, eskel, em["skel"], ROMFS_ANIM / f"{aname}.p3an", max_frames=28, strip_root_xz=True)
    return {"skels": len(list(ROMFS_SKEL.glob("*.p3sk"))), "anims": len(list(ROMFS_ANIM.glob("*.p3an")))}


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
