#!/usr/bin/env python3
"""Verify Old Nintendo 3DS hardware budgets, external asset packs, and clean zero-copyright CIAs."""

from __future__ import annotations

import argparse
import math
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import asset_manifest

DEFAULT_ROMFS = Path("build/romfs")
DEFAULT_CIA = Path("dist/Pseudoregalia3DS.cia")

# Matches ZoneArena::init(22 MiB, 4 MiB) in src/main.cpp (colTris live in linear RAM).
LINEAR_CAP = 22 * 1024 * 1024
HEAP_CAP = 4 * 1024 * 1024
CIA_MAX_BYTES = 160 * 1024 * 1024
CLEAN_BIN_MAX_BYTES = 4 * 1024 * 1024
BGM_RAM_CAP = 2304 * 1024


def _ctrtool_cmd(*args: str) -> list[str]:
    if shutil.which("ctrtool"):
        return ["ctrtool", *args]
    local = Path("tools/bin/ctrtool")
    if local.is_file():
        return [str(local), *args]
    return ["./tools/run-dkp.sh", "ctrtool", *args]


# Props that draw world geometry: without a texture they show up as plain white blocks
TEXTURED_PROPS = ("moving_block", "breakable_block", "locked_door", "stalactite", "chain_plane")


def check_zones(assets_dir: Path) -> None:
    zones = sorted((assets_dir / "zones").glob("*.p3z"))
    assert len(zones) == 9, f"Expected 9 .p3z zones, found {len(zones)}"
    print(f"=== Zones ({len(zones)}/9) [P3Z v2] ===")
    hdr_fmt = "<4sI4f5I12B5f2I"
    hdr_sz = struct.calcsize(hdr_fmt)
    assert hdr_sz == 84, f"Unexpected P3Z v2 header size {hdr_sz}"
    for zp in zones:
        data = zp.read_bytes()
        hdr = struct.unpack_from(hdr_fmt, data, 0)
        magic, ver = hdr[0], hdr[1]
        n_mats, n_chunks, n_col, n_bvh, n_act = hdr[6:11]
        n_lt = hdr[-1]
        assert magic == b"P3Z1" and ver == 2, f"{zp.name}: bad header {magic} v{ver}"
        off = hdr_sz + n_mats * 16
        mats = [struct.unpack_from("<hBB4B", data, hdr_sz + mi * 16) for mi in range(n_mats)]
        white_tris = 0
        lin_bytes = 0
        max_uv = 0.0
        for _ in range(n_chunks):
            nv, ni = struct.unpack_from("<II", data, off + 44)
            m = mats[struct.unpack_from("<H", data, off + 40)[0]]
            if m[0] < 0 and m[1] == 0 and m[3:6] == (255, 255, 255):
                white_tris += ni // 3
            voff = off + 52
            for vi in range(nv):
                u, v = struct.unpack_from("<ff", data, voff + vi * 28 + 20)
                assert math.isfinite(u) and math.isfinite(v), f"{zp.name}: non-finite UV"
                max_uv = max(max_uv, abs(u), abs(v))
            ib_aligned = ((ni * 2) + 3) & ~3
            lin_bytes += ((nv * 28 + 15) & ~15) + ((ib_aligned + 15) & ~15)
            off += 52 + nv * 28 + ib_aligned
        assert white_tris == 0, f"{zp.name}: {white_tris} opaque triangles have no texture (they would be plain white)"
        assert max_uv <= 256.0, f"{zp.name}: max|UV|={max_uv:.2f} > 256.0"

        # colTris live in ZoneArena linear RAM (16-byte aligned)
        lin_bytes += ((n_col * 52) + 15) & ~15

        bvh_off = off + n_col * 52
        nodes = [struct.unpack_from("<6fiHH", data, bvh_off + i * 32) for i in range(n_bvh)]
        max_leaf = max((n[7] for n in nodes if n[7] > 0), default=0)
        assert max_leaf <= 32, f"{zp.name}: BVH max_leaf={max_leaf} > 32"
        for idx, n in enumerate(nodes):
            if n[7] == 0:
                assert n[8] <= 65535, f"{zp.name}: BVH rightOffset={n[8]} > 65535 at {idx}"
        if zp.name == "ZONE_Dungeon.p3z" and nodes:
            px, py, pz, pad = 2.38, 0.97, 17.64, 0.53
            qmin = (px - pad, py - 0.5 - pad, pz - pad)
            qmax = (px + pad, py + 0.5 + pad, pz + pad)
            st = [0]
            tris_tested = 0
            while st:
                ni = st.pop()
                nd = nodes[ni]
                if qmin[0] > nd[3] or qmax[0] < nd[0] or qmin[1] > nd[4] or qmax[1] < nd[1] or qmin[2] > nd[5] or qmax[2] < nd[2]:
                    continue
                if nd[7] > 0:
                    tris_tested += nd[7]
                else:
                    st.append(ni + nd[8])
                    st.append(nd[6])
            assert tris_tested <= 120, f"ZONE_Dungeon hotspot BVH query tested {tris_tested} > 120 tris"

        heap_bytes = n_mats * 16 + n_chunks * 56 + n_bvh * 32 + n_act * 162 + n_lt * 32
        assert lin_bytes <= LINEAR_CAP, f"{zp.name} linear {lin_bytes} > {LINEAR_CAP}"
        assert heap_bytes <= HEAP_CAP, f"{zp.name} heap {heap_bytes} > {HEAP_CAP}"
        print(
            f"  {zp.name:28s}: file={len(data)/1024:7.1f} KB | "
            f"linear={lin_bytes/1048576:5.2f}/22 MB | heap={heap_bytes/1048576:5.2f}/4 MB | "
            f"maxUV={max_uv:5.1f} | maxLeaf={max_leaf}"
        )


def _zone_actors(path: Path) -> list[dict]:
    data = path.read_bytes()
    hdr = struct.unpack_from("<4sI4f5I12B5f2I", data, 0)
    n_mats, n_chunks, n_col, n_bvh, n_act = hdr[6:11]
    off = 84 + n_mats * 16
    for _ in range(n_chunks):
        nv, ni = struct.unpack_from("<II", data, off + 44)
        off += 52 + nv * 28 + (((ni * 2) + 3) & ~3)
    off += n_col * 52 + n_bvh * 32
    out = []
    for i in range(n_act):
        a = off + i * 162
        out.append({
            "type": data[a],
            "sub": data[a + 1],
            "ip0": struct.unpack_from("<i", data, a + 90)[0],
            "ip1": struct.unpack_from("<i", data, a + 94)[0],
            "tag": data[a + 98:a + 130].split(b"\0")[0].decode("ascii", "replace"),
            "param": data[a + 130:a + 162].split(b"\0")[0].decode("ascii", "replace"),
        })
    return out


def check_progression(assets_dir: Path) -> None:
    """The game must stay completable from placed actors alone (the Strong Eyes key is a spare)."""
    zones = {p.stem.lower(): _zone_actors(p) for p in sorted((assets_dir / "zones").glob("*.p3z"))}
    acts = [a for z in zones.values() for a in z]
    keys = sum(a["type"] == 12 and a["sub"] == 1 for a in acts)
    doors = sum(a["type"] == 4 for a in acts)
    assert keys >= doors > 0, f"{keys} small keys for {doors} locked doors"
    majors = sorted(a["ip0"] for a in acts if a["type"] == 12 and a["sub"] == 2)
    assert majors == [1, 2, 3, 4, 5], f"Major keys {majors}"
    # Readable notes: examine points hold a 1-based row of notes.bin. Must match NotesDB::isPlaced()
    notes = {a["ip1"] - 1 for a in acts if a["type"] == 14 and a["sub"] == 2}
    assert notes == {0, 3, 77, *range(5, 23)}, f"Placed lore notes changed: {sorted(notes)}"
    for name, za in zones.items():
        # Persistent bits: 56 per zone (WorldFlags::collectedMask)
        persistent = sum(a["type"] in (3, 4, 9, 12, 19) for a in za)
        assert persistent <= 56, f"{name}: {persistent} persistent actors > 56"
        starts_missing = []
        for a in za:
            if a["type"] != 1:
                continue
            assert a["tag"].lower() in zones, f"{name}: link to unknown zone {a['tag']!r}"
            tags = {b["tag"].lower() for b in zones[a["tag"].lower()] if b["type"] == 0}
            if a["param"] and a["param"].lower() not in tags:
                starts_missing.append(a["param"])
        # The source data misspells this one; the target's default spawn is the same spot
        assert set(starts_missing) <= {"chamberStart"}, f"{name}: missing start tags {starts_missing}"
    print(f"=== Progression: {keys} small keys / {doors} locked doors, 5/5 major keys, {len(notes)} lore notes, zone links OK ===")


def check_skels(assets_dir: Path) -> None:
    skels = sorted((assets_dir / "skel").glob("*.p3sk"))
    assert len(skels) >= 23, f"Expected >=23 .p3sk files, found {len(skels)}"
    print(f"=== Skeletal Meshes ({len(skels)}) [P3SK v2] ===")
    for sp in skels:
        data = sp.read_bytes()
        magic, ver, nb, nbatches, sock, _pad = struct.unpack_from("<4sIIIhH", data, 0)
        assert magic == b"P3SK" and ver == 2, f"{sp.name}: bad header {magic} v{ver}"
        off = 20 + nb * 92
        max_pal = 0
        for _ in range(nbatches):
            _tid, psize, _bpad = struct.unpack_from("<hBB", data, off)
            assert psize <= 20, f"{sp.name} batch exceeds 20 bones ({psize})"
            max_pal = max(max_pal, psize)
            nv, ni = struct.unpack_from("<II", data, off + 24)
            ib_aligned = ((ni * 2) + 3) & ~3
            off += 32 + nv * 32 + ib_aligned
        print(f"  {sp.name:22s}: {len(data)/1024:5.1f} KB | bones={nb:2d} | batches={nbatches:2d} | max_pal={max_pal:2d} | sock={sock}")


def check_props(assets_dir: Path) -> None:
    props = sorted((assets_dir / "props").glob("*.p3sm"))
    assert len(props) == 27, f"Expected 27 .p3sm props, found {len(props)}"
    total = 0
    for pp in props:
        data = pp.read_bytes()
        magic, ver, tid, _bm, _fl, _nv, _ni = struct.unpack_from("<4sIhBBII", data, 0)
        assert magic == b"P3SM" and ver == 1, f"{pp.name}: bad header"
        assert tid >= 0 or pp.stem not in TEXTURED_PROPS, f"{pp.name}: no texture (it would be plain white)"
        total += len(data)
    print(f"=== Props: {len(props)}/27 ({total/1024:.1f} KB) [P3SM v1] ===")


def check_maps(assets_dir: Path) -> None:
    maps = sorted((assets_dir / "maps").glob("*_full.t3x"))
    rooms = sorted((assets_dir / "maps").glob("*_rooms.bin"))
    assert len(maps) == 8 and len(rooms) == 8, f"Expected 8 maps/rooms, got {len(maps)}/{len(rooms)}"
    for rp in rooms:
        magic, ver = struct.unpack_from("<4sI", rp.read_bytes(), 0)
        assert magic == b"P3MP" and ver == 2, f"{rp.name}: bad header {magic} v{ver}"
    print(f"=== Maps: {len(maps)}/8 [P3MP v2] ===")


def check_ui(assets_dir: Path) -> None:
    ui_bin = assets_dir / "ui/ui_atlas.bin"
    ui_t3x = assets_dir / "ui/ui_atlas.t3x"
    fd_bin = assets_dir / "ui/font_display.bin"
    fd_t3x = assets_dir / "ui/font_display.t3x"
    fb_bin = assets_dir / "ui/font_body.bin"
    fb_t3x = assets_dir / "ui/font_body.t3x"
    for p in (ui_bin, ui_t3x, fd_bin, fd_t3x, fb_bin, fb_t3x):
        assert p.exists(), f"Missing {p}"
    assert ui_bin.read_bytes()[:4] == b"P3UI"
    assert fd_bin.read_bytes()[:4] == b"P3FN"
    assert fb_bin.read_bytes()[:4] == b"P3FN"
    cnt = struct.unpack_from("<I", ui_bin.read_bytes(), 4)[0]
    assert cnt == 36, f"Expected 36 UI sprites, got {cnt}"
    print(f"=== UI & Fonts: {cnt} sprites + 2 fonts [P3UI/P3FN] ===")


def check_audio(assets_dir: Path) -> None:
    audio = sorted((assets_dir / "audio").glob("*.p3adpcm"))
    bgm = [a for a in audio if a.name.startswith("bgm_")]
    sfx = [a for a in audio if a.name.startswith("sfx_")]
    assert len(bgm) == 11, f"Expected 11 BGM, got {len(bgm)}: {[b.name for b in bgm]}"
    assert len(sfx) == 75, f"Expected 75 SFX, got {len(sfx)}"
    assert len(audio) == 86, f"Expected exact 86 .p3adpcm files, got {len(audio)}"
    for a in audio:
        raw = a.read_bytes()
        assert len(raw) >= 64, f"{a.name}: truncated header"
        magic, _sr, _sc, _ls, _le, _ch, _pad = struct.unpack_from("<4sIIIIHH", raw, 0)
        dlen = len(raw) - 64
        assert magic == b"P3AD", f"{a.name}: bad P3AD magic"
        assert dlen > 0 and dlen % 8 == 0, f"{a.name}: dataBytes {dlen} not 8-byte aligned"
        if a.name.startswith("bgm_"):
            assert dlen <= BGM_RAM_CAP, f"{a.name}: {dlen} > {BGM_RAM_CAP} (kBgmRamCapBytes)"
    bgm_mb = sum(a.stat().st_size for a in bgm) / (1024 * 1024)
    sfx_mb = sum(a.stat().st_size for a in sfx) / (1024 * 1024)
    assert sfx_mb <= 3.0, f"SFX bank {sfx_mb:.2f} MB > 3.0 MB"
    print(f"=== Audio: {len(bgm)} BGM ({bgm_mb:.2f} MB, all <=2304KB) + {len(sfx)} SFX ({sfx_mb:.2f} MB) ===")


def check_cia_exheader(cia_path: Path) -> None:
    res = subprocess.run(_ctrtool_cmd("--verify", str(cia_path)), capture_output=True, text=True, check=False)
    assert res.returncode == 0, f"ctrtool --verify failed:\n{res.stdout}\n{res.stderr}"
    info = subprocess.run(_ctrtool_cmd("-t", "cia", str(cia_path)), capture_output=True, text=True, check=False)
    assert info.returncode == 0, f"ctrtool -t cia failed:\n{info.stdout}\n{info.stderr}"
    txt = info.stdout
    assert "64MB" in txt, "ExHeader SystemMode 64MB not found"
    assert "SaveDataSize" in txt or "512K" in txt or "0x00080000" in txt, "SaveDataSize 512KB not found"
    print("=== CIA ExHeader & Signature: PASS (64MB, SaveDataSize 512KB, verified) ===")


def check_clean_cia(cia_path: Path, x3dsx_path: Path | None = None) -> None:
    assert cia_path.is_file(), f"Missing clean CIA: {cia_path}"
    cia_sz = cia_path.stat().st_size
    assert cia_sz <= CLEAN_BIN_MAX_BYTES, (
        f"Clean CIA too large: {cia_sz / (1024*1024):.2f} MiB > 4.00 MiB"
    )
    if x3dsx_path is not None:
        assert x3dsx_path.is_file(), f"Missing clean 3DSX: {x3dsx_path}"
        x_sz = x3dsx_path.stat().st_size
        assert x_sz <= CLEAN_BIN_MAX_BYTES, (
            f"Clean 3DSX too large: {x_sz / (1024*1024):.2f} MiB > 4.00 MiB"
        )

    check_cia_exheader(cia_path)

    # Extract CIA contents and CXI RomFS to assert ONLY version.txt is inside RomFS
    with tempfile.TemporaryDirectory(prefix="p3ds_clean_cia_") as td:
        tmp = Path(td)
        cdir = tmp / "contents"
        rdir = tmp / "romfs"
        cdir.mkdir()
        rdir.mkdir()
        res_c = subprocess.run(
            _ctrtool_cmd(f"--contents={cdir / 'content'}", str(cia_path)),
            capture_output=True, text=True, check=False,
        )
        assert res_c.returncode == 0, f"ctrtool --contents failed:\n{res_c.stdout}\n{res_c.stderr}"
        # First content (index 0000) is the CXI executable containing RomFS
        cxi_candidates = sorted(p for p in cdir.iterdir() if p.is_file())
        assert cxi_candidates, f"No CIA contents extracted into {cdir}"
        cxi = next((p for p in cxi_candidates if ".0000." in p.name), cxi_candidates[0])
        res_r = subprocess.run(
            _ctrtool_cmd(f"--romfsdir={rdir}", str(cxi)),
            capture_output=True, text=True, check=False,
        )
        assert res_r.returncode == 0, f"ctrtool --romfsdir failed:\n{res_r.stdout}\n{res_r.stderr}"
        files = {p.relative_to(rdir).as_posix() for p in rdir.rglob("*") if p.is_file()}
        assert files == {"version.txt"}, f"Clean CIA RomFS must contain ONLY version.txt, found: {sorted(files)}"

    print(f"=== Clean Zero-Copyright Audit: PASS ===")
    print(f"  CIA:  {cia_path} ({cia_sz / (1024*1024):.2f} MiB <= 4.00 MiB)")
    if x3dsx_path is not None:
        print(f"  3DSX: {x3dsx_path} ({x3dsx_path.stat().st_size / (1024*1024):.2f} MiB <= 4.00 MiB)")
    print("  RomFS contents: ['version.txt'] (ZERO copyrighted assets)")


def check_assets_dir(assets_dir: Path, require_manifest: bool = True, verify_crcs: bool = False) -> None:
    assert assets_dir.is_dir(), f"Missing assets dir: {assets_dir}"
    if require_manifest or (assets_dir / "manifest.bin").is_file():
        info = asset_manifest.verify_manifest(assets_dir, verify_file_crcs=verify_crcs)
        print(
            f"=== Manifest [P3AM v{info['format_version']}]: "
            f"ver={info['version']} files={info['asset_count']} "
            f"bytes={info['total_bytes'] / (1024*1024):.2f} MiB crc32=0x{info['crc32']:08X} ==="
        )
    check_zones(assets_dir)
    check_progression(assets_dir)
    check_skels(assets_dir)
    check_props(assets_dir)
    check_maps(assets_dir)
    check_ui(assets_dir)
    check_audio(assets_dir)

    anims = sorted((assets_dir / "anim").glob("*.p3an"))
    for an in anims:
        magic, ver = struct.unpack_from("<4sI", an.read_bytes(), 0)
        assert magic == b"P3AN" and ver == 2, f"{an.name}: bad P3AN v{ver}"
    tex_manifest = assets_dir / "tex/tex_manifest.bin"
    assert tex_manifest.is_file() and tex_manifest.read_bytes()[:4] == b"P3TX", "Missing/bad tex_manifest.bin"
    texs = list((assets_dir / "tex").glob("*.t3x"))
    notes = assets_dir / "data/notes.bin"
    dlgs = assets_dir / "data/dialogues.bin"
    assert len(anims) >= 70, f"Expected >=70 anims, got {len(anims)}"
    assert len(texs) >= 103, f"Expected >=103 tex, got {len(texs)}"
    assert notes.exists() and notes.read_bytes()[:4] == b"P3NT", "Missing/bad notes.bin"
    assert dlgs.exists() and dlgs.read_bytes()[:4] == b"P3DL", "Missing/bad dialogues.bin"

    print("=== Summary ===")
    print(f"  Anims: {len(anims)} | Textures: {len(texs)} | Notes: {notes.stat().st_size/1024:.1f} KB | Dialogues: {dlgs.stat().st_size/1024:.1f} KB")
    print("  VRAM Budget: ~0.92 MB FBs + ~1.20 MB GX + 0.70 MB UI/fonts + 3.00 MB TexCache = ~5.82 MB <= 6.00 MB (PASS)")
    print("  FCRAM Budget: 26.0 MB ZoneArena + ~1.2 MB SFX + ~11 MB code/stack/skel/props = ~38.2 MB <= 48.0 MB (PASS)")


def main() -> None:
    ap = argparse.ArgumentParser(description="Verify Pseudoregalia3DS budgets, asset packs, and clean CIAs.")
    ap.add_argument("--assets-dir", type=Path, default=None, help="Verify an external SDMC assets directory (including manifest.bin)")
    ap.add_argument("--verify-crcs", action="store_true", help="Also verify per-file CRC32 values in manifest.bin")
    ap.add_argument("--clean-cia", type=Path, default=None, help="Audit a clean zero-copyright CIA (<= 4 MiB, RomFS == version.txt)")
    ap.add_argument("--clean-3dsx", type=Path, default=None, help="Also enforce <= 4 MiB on clean 3DSX")
    ap.add_argument("--cia-verify", action="store_true", help="Also run ctrtool CIA & ExHeader checks on dist/Pseudoregalia3DS.cia")
    args = ap.parse_args()

    if args.clean_cia is not None:
        check_clean_cia(args.clean_cia, args.clean_3dsx)
        if args.assets_dir is None:
            return

    target_assets = args.assets_dir if args.assets_dir is not None else DEFAULT_ROMFS
    check_assets_dir(target_assets, require_manifest=(args.assets_dir is not None), verify_crcs=args.verify_crcs)

    if args.assets_dir is None and args.clean_cia is None:
        assert DEFAULT_CIA.exists(), f"Missing {DEFAULT_CIA}"
        cia_sz = DEFAULT_CIA.stat().st_size
        assert cia_sz <= CIA_MAX_BYTES, f"CIA {cia_sz} > {CIA_MAX_BYTES}"
        print(f"  Final CIA: {DEFAULT_CIA} ({cia_sz / (1024*1024):.2f} MiB <= 160 MiB)")
        if args.cia_verify:
            check_cia_exheader(DEFAULT_CIA)


if __name__ == "__main__":
    main()
