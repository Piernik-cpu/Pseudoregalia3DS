#!/usr/bin/env python3
"""Binary asset pack manifest (manifest.bin, magic P3AM v1) writer and verifier."""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

ASSET_PACK_VERSION = "0.1.0-alpha.2"
MANIFEST_MAGIC = b"P3AM"
MANIFEST_FORMAT_VERSION = 1
HEADER_FMT = "<4sIIIQ16sI"
HEADER_SIZE = struct.calcsize(HEADER_FMT)  # 44 bytes
ENTRY_FMT = "<64sII"
ENTRY_SIZE = struct.calcsize(ENTRY_FMT)    # 72 bytes

assert HEADER_SIZE == 44, f"Unexpected P3AM header size {HEADER_SIZE}"
assert ENTRY_SIZE == 72, f"Unexpected P3AM entry size {ENTRY_SIZE}"

CRITICAL_SENTINELS = (
    "zones/ZONE_Dungeon.p3z",
    "zones/Zone_PrincessChambers.p3z",
    "tex/tex_manifest.bin",
    "ui/ui_atlas.t3x",
    "ui/ui_atlas.bin",
    "ui/font_display.t3x",
    "ui/font_body.t3x",
    "skel/outfit_0.p3sk",
    "anim/sybil_idle.p3an",
    "props/sky_sphere.p3sm",
    "maps/ZONE_Dungeon_full.t3x",
    "audio/bgm_title.p3adpcm",
    "data/notes.bin",
    "data/dialogues.bin",
)


def _file_crc32(path: Path) -> int:
    crc = 0
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            crc = zlib.crc32(chunk, crc)
    return crc & 0xFFFFFFFF


def write_manifest(assets_dir: Path, app_ver: str = ASSET_PACK_VERSION) -> Path:
    assets_dir = Path(assets_dir)
    if not assets_dir.is_dir():
        raise FileNotFoundError(f"Assets directory does not exist: {assets_dir}")

    ver_bytes = app_ver.encode("ascii")
    if len(ver_bytes) >= 16:
        raise ValueError(f"app_ver too long (max 15 ASCII bytes): {app_ver!r}")
    ver_padded = ver_bytes.ljust(16, b"\x00")

    entries: list[tuple[str, int, int]] = []
    total_bytes = 0
    for p in sorted(assets_dir.rglob("*"), key=lambda x: x.relative_to(assets_dir).as_posix()):
        if not p.is_file():
            continue
        rel = p.relative_to(assets_dir).as_posix()
        if rel == "manifest.bin":
            continue
        rel_b = rel.encode("utf-8")
        if len(rel_b) >= 64:
            raise ValueError(f"Asset relative path too long (>=64 bytes): {rel!r}")
        sz = p.stat().st_size
        if sz > 0xFFFFFFFF:
            raise ValueError(f"Asset file exceeds uint32 size: {rel!r} ({sz})")
        entries.append((rel, sz, _file_crc32(p)))
        total_bytes += sz

    buf = bytearray()
    buf += struct.pack(
        HEADER_FMT,
        MANIFEST_MAGIC,
        MANIFEST_FORMAT_VERSION,
        len(entries),
        0,
        total_bytes,
        ver_padded,
        0,
    )
    for rel, sz, crc in entries:
        rel_padded = rel.encode("utf-8").ljust(64, b"\x00")
        buf += struct.pack(ENTRY_FMT, rel_padded, sz, crc)

    manifest_crc = zlib.crc32(buf) & 0xFFFFFFFF
    struct.pack_into("<I", buf, HEADER_SIZE - 4, manifest_crc)

    out_path = assets_dir / "manifest.bin"
    out_path.write_bytes(bytes(buf))
    return out_path


def verify_manifest(
    assets_dir: Path,
    expected_ver: str = ASSET_PACK_VERSION,
    verify_file_crcs: bool = False,
) -> dict:
    assets_dir = Path(assets_dir)
    manifest_path = assets_dir / "manifest.bin"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing manifest.bin in {assets_dir}")

    raw = manifest_path.read_bytes()
    if len(raw) < HEADER_SIZE:
        raise ValueError(f"manifest.bin truncated ({len(raw)} bytes)")

    magic, fmt_ver, count, flags, total_bytes, ver_raw, stored_crc = struct.unpack_from(HEADER_FMT, raw, 0)
    if magic != MANIFEST_MAGIC:
        raise ValueError(f"Bad manifest magic: {magic!r}")
    if fmt_ver != MANIFEST_FORMAT_VERSION:
        raise ValueError(f"Unsupported manifest formatVersion: {fmt_ver}")
    expected_len = HEADER_SIZE + count * ENTRY_SIZE
    if len(raw) != expected_len:
        raise ValueError(f"manifest.bin size mismatch: got {len(raw)}, expected {expected_len}")

    check_buf = bytearray(raw)
    struct.pack_into("<I", check_buf, HEADER_SIZE - 4, 0)
    calc_crc = zlib.crc32(check_buf) & 0xFFFFFFFF
    if calc_crc != stored_crc:
        raise ValueError(f"manifest.bin CRC32 mismatch: got 0x{calc_crc:08X}, stored 0x{stored_crc:08X}")

    found_ver = ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")
    if expected_ver and found_ver != expected_ver:
        raise ValueError(f"manifest.bin version mismatch: found {found_ver!r}, expected {expected_ver!r}")

    table: dict[str, tuple[int, int]] = {}
    sum_bytes = 0
    for i in range(count):
        rel_raw, sz, fcrc = struct.unpack_from(ENTRY_FMT, raw, HEADER_SIZE + i * ENTRY_SIZE)
        rel = rel_raw.split(b"\x00", 1)[0].decode("utf-8", errors="strict")
        if rel in table:
            raise ValueError(f"Duplicate entry in manifest.bin: {rel!r}")
        fp = assets_dir / rel
        if not fp.is_file():
            raise FileNotFoundError(f"Missing asset listed in manifest.bin: {rel}")
        actual_sz = fp.stat().st_size
        if actual_sz != sz:
            raise ValueError(f"Size mismatch for {rel}: disk={actual_sz}, manifest={sz}")
        if verify_file_crcs:
            actual_crc = _file_crc32(fp)
            if actual_crc != fcrc:
                raise ValueError(f"CRC32 mismatch for {rel}: disk=0x{actual_crc:08X}, manifest=0x{fcrc:08X}")
        table[rel] = (sz, fcrc)
        sum_bytes += sz

    if sum_bytes != total_bytes:
        raise ValueError(f"manifest.bin totalBytes mismatch: header={total_bytes}, sum={sum_bytes}")

    for s in CRITICAL_SENTINELS:
        if s not in table:
            raise FileNotFoundError(f"Critical sentinel missing from manifest.bin: {s}")
        if table[s][0] <= 0:
            raise ValueError(f"Critical sentinel is empty: {s}")

    return {
        "version": found_ver,
        "format_version": fmt_ver,
        "flags": flags,
        "asset_count": count,
        "total_bytes": total_bytes,
        "crc32": stored_crc,
        "entries": table,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Write or verify Pseudoregalia3DS asset manifest.bin")
    ap.add_argument("assets_dir", type=Path)
    ap.add_argument("--verify", action="store_true")
    ap.add_argument("--verify-crcs", action="store_true")
    ap.add_argument("--version", default=ASSET_PACK_VERSION)
    args = ap.parse_args()

    if args.verify or args.verify_crcs:
        info = verify_manifest(args.assets_dir, expected_ver=args.version, verify_file_crcs=args.verify_crcs)
        print(
            f"manifest.bin OK: v{info['version']} files={info['asset_count']} "
            f"bytes={info['total_bytes']} crc32=0x{info['crc32']:08X}"
        )
    else:
        mp = write_manifest(args.assets_dir, app_ver=args.version)
        info = verify_manifest(args.assets_dir, expected_ver=args.version, verify_file_crcs=False)
        print(
            f"Wrote {mp}: v{info['version']} files={info['asset_count']} "
            f"bytes={info['total_bytes']} crc32=0x{info['crc32']:08X}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
