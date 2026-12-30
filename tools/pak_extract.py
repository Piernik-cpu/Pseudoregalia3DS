#!/usr/bin/env python3
"""Pak v11 extractor for Pseudoregalia (Steam) using libooz.so for Oodle Kraken."""

import argparse
import ctypes
import hashlib
import os
import struct
import sys
import time
from pathlib import Path

PAK_MAGIC = 0x5A6F12E1


def find_default_pak() -> str:
    env_pak = os.environ.get("PSEUDOREGALIA_PAK", "").strip()
    if env_pak:
        return env_pak
    candidates = [
        Path.home() / ".local/share/Steam/steamapps/common/Pseudoregalia/pseudoregalia/Content/Paks/pseudoregalia-Windows.pak",
        Path.home() / ".steam/steam/steamapps/common/Pseudoregalia/pseudoregalia/Content/Paks/pseudoregalia-Windows.pak",
        Path.home() / ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/Pseudoregalia/pseudoregalia/Content/Paks/pseudoregalia-Windows.pak",
    ]
    for cand in candidates:
        if cand.is_file():
            return str(cand)
    return ""


def load_ooz(lib_path: str):
    lib = ctypes.CDLL(lib_path)
    lib.ooz_decompress.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
    ]
    lib.ooz_decompress.restype = ctypes.c_int
    return lib


def read_fstring(buf: bytes, off: int) -> tuple[str, int]:
    length = struct.unpack_from("<i", buf, off)[0]
    off += 4
    if length == 0:
        return "", off
    if length < 0:
        byte_len = (-length) * 2
        s = buf[off : off + byte_len].decode("utf-16-le").rstrip("\x00")
        return s, off + byte_len
    s = buf[off : off + length].decode("utf-8", errors="replace").rstrip("\x00")
    return s, off + length


def parse_pak_footer(f) -> dict:
    f.seek(0, os.SEEK_END)
    file_size = f.tell()
    tail_size = min(256, file_size)
    f.seek(file_size - tail_size)
    tail = f.read(tail_size)
    magic_bytes = struct.pack("<I", PAK_MAGIC)
    idx = tail.rfind(magic_bytes)
    if idx < 17:
        raise RuntimeError("Could not locate Pak footer magic")
    start = idx - 17
    encrypted_index = tail[start + 16]
    magic, version, index_offset, index_size = struct.unpack_from(
        "<IIQQ", tail, start + 17
    )
    if magic != PAK_MAGIC or version != 11:
        raise RuntimeError(f"Unsupported Pak magic=0x{magic:08x} version={version}")
    if encrypted_index:
        raise RuntimeError("Encrypted Pak index is not supported")
    index_sha1 = tail[start + 41 : start + 61]
    comp_raw = tail[start + 61 : start + 221]
    methods = ["None"]
    for i in range(5):
        m = comp_raw[i * 32 : (i + 1) * 32].split(b"\x00", 1)[0].decode("ascii", "ignore")
        if m:
            methods.append(m)
    return {
        "version": version,
        "index_offset": index_offset,
        "index_size": index_size,
        "index_sha1": index_sha1,
        "compression_methods": methods,
    }


def read_inline_entry_header(f, offset: int, version: int) -> tuple[list[tuple[int, int]], int]:
    """Read inline FPakEntry header at `offset` and return (blocks, payload_start)."""
    f.seek(offset)
    # Offset(8), Size(8), UncompressedSize(8), CompressionMethod(4), Hash(20)
    base = f.read(48)
    _off, _sz, _unc, comp_method = struct.unpack_from("<QQQI", base, 0)
    blocks = []
    if comp_method != 0:
        num_blocks = struct.unpack("<I", f.read(4))[0]
        raw_blocks = f.read(16 * num_blocks)
        for i in range(num_blocks):
            b_start, b_end = struct.unpack_from("<QQ", raw_blocks, i * 16)
            blocks.append((b_start, b_end))
    # Flags(1), CompressionBlockSize(4)
    _flags, _blk_sz = struct.unpack("<BI", f.read(5))
    payload_start = f.tell()
    return blocks, payload_start


def extract_pak(pak_path: str, out_dir: str, libooz_path: str, verify_sha1: bool = True) -> dict:
    ooz = load_ooz(libooz_path)
    out_root = Path(out_dir)
    out_root.mkdir(parents=True, exist_ok=True)

    t0 = time.time()
    stats = {"total": 0, "compressed": 0, "uncompressed": 0, "bytes_written": 0}

    with open(pak_path, "rb") as f:
        footer = parse_pak_footer(f)
        methods = footer["compression_methods"]

        f.seek(footer["index_offset"])
        idx = f.read(footer["index_size"])
        if hashlib.sha1(idx).digest() != footer["index_sha1"]:
            raise RuntimeError("Pak primary index SHA-1 mismatch")

        off = 0
        mount_point, off = read_fstring(idx, off)
        num_entries, _path_hash_seed = struct.unpack_from("<IQ", idx, off)
        off += 12

        has_path_hash = struct.unpack_from("<I", idx, off)[0]
        off += 4
        if has_path_hash:
            off += 8 + 8 + 20

        has_full_dir = struct.unpack_from("<I", idx, off)[0]
        off += 4
        if not has_full_dir:
            raise RuntimeError("Pak does not contain a FullDirectoryIndex")
        fd_offset, fd_size = struct.unpack_from("<QQ", idx, off)
        fd_sha1 = idx[off + 16 : off + 36]
        off += 36

        enc_size = struct.unpack_from("<I", idx, off)[0]
        off += 4
        enc_buf = idx[off : off + enc_size]
        off += enc_size

        non_enc_count = struct.unpack_from("<I", idx, off)[0]
        off += 4
        if non_enc_count != 0:
            raise RuntimeError(f"Unexpected non-encoded entries: {non_enc_count}")

        f.seek(fd_offset)
        fd = f.read(fd_size)
        if hashlib.sha1(fd).digest() != fd_sha1:
            raise RuntimeError("Pak FullDirectoryIndex SHA-1 mismatch")

        # Parse FullDirectoryIndex
        fo = 0
        num_dirs = struct.unpack_from("<I", fd, fo)[0]
        fo += 4
        entries = []
        for _ in range(num_dirs):
            dir_name, fo = read_fstring(fd, fo)
            num_files = struct.unpack_from("<I", fd, fo)[0]
            fo += 4
            for _ in range(num_files):
                file_name, fo = read_fstring(fd, fo)
                entry_off = struct.unpack_from("<i", fd, fo)[0]
                fo += 4
                rel_path = (dir_name + file_name).lstrip("/")
                while rel_path.startswith("../"):
                    rel_path = rel_path[3:]
                entries.append((rel_path, entry_off))

        if len(entries) != num_entries:
            raise RuntimeError(f"Directory entry count {len(entries)} != {num_entries}")

        for rel_path, entry_off in entries:
            if entry_off < 0:
                raise RuntimeError(f"Negative entry offset for {rel_path}: {entry_off}")

            flags = struct.unpack_from("<I", enc_buf, entry_off)[0]
            eo = entry_off + 4
            is_off32 = (flags >> 31) & 1
            is_unc32 = (flags >> 30) & 1
            is_sz32 = (flags >> 29) & 1
            comp_method_idx = (flags >> 23) & 0x3F
            is_encrypted = (flags >> 22) & 1
            blocks_count = (flags >> 6) & 0xFFFF
            block_size_bits = flags & 0x3F
            block_size = block_size_bits << 11

            if is_encrypted:
                raise RuntimeError(f"Encrypted entry not supported: {rel_path}")

            pak_offset = struct.unpack_from("<I" if is_off32 else "<Q", enc_buf, eo)[0]
            eo += 4 if is_off32 else 8

            uncompressed_size = struct.unpack_from("<I" if is_unc32 else "<Q", enc_buf, eo)[0]
            eo += 4 if is_unc32 else 8

            compressed_size = uncompressed_size
            if comp_method_idx != 0:
                compressed_size = struct.unpack_from("<I" if is_sz32 else "<Q", enc_buf, eo)[0]
                eo += 4 if is_sz32 else 8

            blocks, payload_start = read_inline_entry_header(f, pak_offset, footer["version"])

            if comp_method_idx == 0:
                f.seek(payload_start)
                data = f.read(uncompressed_size)
                if len(data) != uncompressed_size:
                    raise RuntimeError(f"Short read on {rel_path}")
                stats["uncompressed"] += 1
            else:
                method_name = methods[comp_method_idx] if comp_method_idx < len(methods) else f"#{comp_method_idx}"
                if method_name != "Oodle":
                    raise RuntimeError(f"Unsupported compression {method_name} for {rel_path}")
                if not blocks:
                    raise RuntimeError(f"No compression blocks for {rel_path}")

                # In UE Pak v8+, block start/end are relative to pak_offset
                out_chunks = []
                remaining = uncompressed_size
                if block_size == 0 and len(blocks) == 1:
                    block_size = uncompressed_size
                for b_start, b_end in blocks:
                    f.seek(pak_offset + b_start)
                    comp_blk = f.read(b_end - b_start)
                    unc_blk_len = min(block_size, remaining) if block_size > 0 else remaining
                    # +64 bytes safe padding for ooz SIMD/tail writes
                    dst_buf = (ctypes.c_ubyte * (unc_blk_len + 64))()
                    src_buf = (ctypes.c_ubyte * len(comp_blk)).from_buffer_copy(comp_blk)
                    dec = ooz.ooz_decompress(src_buf, len(comp_blk), dst_buf, unc_blk_len)
                    if dec != unc_blk_len:
                        raise RuntimeError(
                            f"Oodle decompress failed for {rel_path}: got {dec}, expected {unc_blk_len}"
                        )
                    out_chunks.append(bytes(dst_buf[:unc_blk_len]))
                    remaining -= unc_blk_len
                data = b"".join(out_chunks)
                if len(data) != uncompressed_size:
                    raise RuntimeError(f"Size mismatch on {rel_path}: {len(data)} != {uncompressed_size}")
                stats["compressed"] += 1

            dest = out_root / rel_path
            dest.parent.mkdir(parents=True, exist_ok=True)
            with open(dest, "wb") as out_f:
                out_f.write(data)
            stats["total"] += 1
            stats["bytes_written"] += len(data)

    stats["elapsed_s"] = round(time.time() - t0, 2)
    return stats


def main():
    ap = argparse.ArgumentParser(description="Extract Pseudoregalia Pak v11 archive")
    ap.add_argument(
        "--pak",
        default=find_default_pak(),
        help="Path to pseudoregalia-Windows.pak (or set PSEUDOREGALIA_PAK)",
    )
    ap.add_argument("--out", default="extracted")
    ap.add_argument("--libooz", default="tools/bin/libooz.so")
    args = ap.parse_args()

    if not args.pak or not Path(args.pak).is_file():
        print(
            "Error: Could not find pseudoregalia-Windows.pak.\n"
            "Pass --pak /path/to/pseudoregalia-Windows.pak, "
            "run 'make extract PAK=/path/to/pseudoregalia-Windows.pak', "
            "or set PSEUDOREGALIA_PAK.",
            file=sys.stderr,
        )
        sys.exit(2)

    stats = extract_pak(args.pak, args.out, args.libooz)
    print(
        f"Extracted {stats['total']} files "
        f"({stats['compressed']} Oodle, {stats['uncompressed']} raw), "
        f"{stats['bytes_written'] / (1024*1024):.2f} MiB in {stats['elapsed_s']}s"
    )


if __name__ == "__main__":
    main()
