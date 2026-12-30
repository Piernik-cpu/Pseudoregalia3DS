#!/usr/bin/env python3
"""Parity and self-test suite for clean-room tools/t3x_enc against devkitPro tex3ds."""

from __future__ import annotations

import argparse
import math
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parent.parent
ENC_BIN = REPO_ROOT / "tools/bin" / ("t3x_enc.exe" if sys.platform == "win32" else "t3x_enc")

ETC1_MOD = (
    (2, 8, -2, -8),
    (5, 17, -5, -17),
    (9, 29, -9, -29),
    (13, 42, -13, -42),
    (18, 60, -18, -60),
    (24, 80, -24, -80),
    (33, 106, -33, -106),
    (47, 183, -47, -183),
)

FMT_ID = {
    "rgba5551": 2,
    "rgb565": 3,
    "rgba4444": 4,
    "etc1": 12,
    "etc1a4": 13,
}


def decompress_t3x_payload(raw: bytes) -> tuple[tuple, bytes]:
    n, dim, gfmt, mip = struct.unpack_from("<HBBB", raw, 0)
    sub = struct.unpack_from("<6H", raw, 5)
    hdr = struct.unpack_from("<I", raw, 17)[0]
    ctype = hdr & 0xFF
    unc_sz = hdr >> 8
    pos = 21
    if unc_sz == 0:
        unc_sz = struct.unpack_from("<I", raw, 21)[0]
        pos = 25
    if ctype == 0x00:
        return (n, dim, gfmt, mip, sub), raw[pos : pos + unc_sz]
    out = bytearray()
    if ctype == 0x10:
        while len(out) < unc_sz:
            flags = raw[pos]; pos += 1
            for bit in range(8):
                if len(out) >= unc_sz:
                    break
                if flags & (0x80 >> bit):
                    b1, b2 = raw[pos], raw[pos + 1]; pos += 2
                    length = (b1 >> 4) + 3
                    disp = (((b1 & 0xF) << 8) | b2) + 1
                    for _ in range(length):
                        out.append(out[-disp])
                else:
                    out.append(raw[pos]); pos += 1
    elif ctype == 0x11:
        while len(out) < unc_sz:
            flags = raw[pos]; pos += 1
            for bit in range(8):
                if len(out) >= unc_sz:
                    break
                if flags & (0x80 >> bit):
                    b1 = raw[pos]; pos += 1
                    ind = b1 >> 4
                    if ind == 0:
                        b2, b3 = raw[pos], raw[pos + 1]; pos += 2
                        length = (((b1 & 0xF) << 4) | (b2 >> 4)) + 0x11
                        disp = (((b2 & 0xF) << 8) | b3) + 1
                    elif ind == 1:
                        b2, b3, b4 = raw[pos], raw[pos + 1], raw[pos + 2]; pos += 3
                        length = (((b1 & 0xF) << 12) | (b2 << 4) | (b3 >> 4)) + 0x111
                        disp = (((b3 & 0xF) << 8) | b4) + 1
                    else:
                        b2 = raw[pos]; pos += 1
                        length = ind + 1
                        disp = (((b1 & 0xF) << 8) | b2) + 1
                    for _ in range(length):
                        out.append(out[-disp])
                else:
                    out.append(raw[pos]); pos += 1
    elif ctype == 0x28:
        # Nintendo 8-bit Huffman: root is tree[1], addr starts at 1, data follows tree_sz = (tree[0]+1)*2
        tree = raw[pos:]
        tree_sz = (tree[0] + 1) * 2
        dp = tree_sz
        addr = 1
        while len(out) < unc_sz and dp + 4 <= len(tree):
            word = struct.unpack_from("<I", tree, dp)[0]; dp += 4
            for bit in range(31, -1, -1):
                node = tree[addr]
                b = (word >> bit) & 1
                next_addr = (addr & ~1) + ((node & 0x3F) + 1) * 2 + b
                if node & (0x40 if b else 0x80):
                    out.append(tree[next_addr])
                    if len(out) >= unc_sz:
                        break
                    addr = 1
                else:
                    addr = next_addr
    else:
        raise ValueError(f"Unsupported compression type 0x{ctype:02x}")
    return (n, dim, gfmt, mip, sub), bytes(out)


def _clamp8(v: int) -> int:
    return 0 if v < 0 else (255 if v > 255 else v)


def decode_etc1_block(word64: int) -> list[tuple[int, int, int]]:
    hi = (word64 >> 32) & 0xFFFFFFFF
    lo = word64 & 0xFFFFFFFF
    diff = (hi >> 1) & 1
    flip = hi & 1
    tbl1 = (hi >> 5) & 7
    tbl2 = (hi >> 2) & 7
    if diff:
        r1 = (hi >> 27) & 0x1F
        dr = (hi >> 24) & 0x7
        dr = dr - 8 if dr >= 4 else dr
        g1 = (hi >> 19) & 0x1F
        dg = (hi >> 16) & 0x7
        dg = dg - 8 if dg >= 4 else dg
        b1 = (hi >> 11) & 0x1F
        db = (hi >> 8) & 0x7
        db = db - 8 if db >= 4 else db
        r2, g2, b2 = r1 + dr, g1 + dg, b1 + db
        c1 = ((r1 << 3) | (r1 >> 2), (g1 << 3) | (g1 >> 2), (b1 << 3) | (b1 >> 2))
        c2 = ((r2 << 3) | (r2 >> 2), (g2 << 3) | (g2 >> 2), (b2 << 3) | (b2 >> 2))
    else:
        r1 = (hi >> 28) & 0xF; r2 = (hi >> 24) & 0xF
        g1 = (hi >> 20) & 0xF; g2 = (hi >> 16) & 0xF
        b1 = (hi >> 12) & 0xF; b2 = (hi >> 8) & 0xF
        c1 = ((r1 << 4) | r1, (g1 << 4) | g1, (b1 << 4) | b1)
        c2 = ((r2 << 4) | r2, (g2 << 4) | g2, (b2 << 4) | b2)
    out = [(0, 0, 0)] * 16
    for x in range(4):
        for y in range(4):
            pi = x * 4 + y
            idx = (((lo >> (pi + 16)) & 1) << 1) | ((lo >> pi) & 1)
            sub = (y >= 2) if flip else (x >= 2)
            base = c2 if sub else c1
            mod = ETC1_MOD[tbl2 if sub else tbl1][idx]
            out[pi] = (_clamp8(base[0] + mod), _clamp8(base[1] + mod), _clamp8(base[2] + mod))
    return out


def decode_t3x_rgba(t3x_path: Path) -> tuple[tuple, np.ndarray]:
    hdr, dec = decompress_t3x_payload(t3x_path.read_bytes())
    _n, dim, gfmt, _mip, _sub = hdr
    w = 8 << (dim & 7)
    h = 8 << ((dim >> 3) & 7)
    out = np.zeros((h, w, 4), dtype=np.uint8)
    if gfmt in (2, 3, 4):
        for ty in range(0, h, 8):
            for tx in range(0, w, 8):
                tile_idx = (ty // 8) * (w // 8) + (tx // 8)
                for dy in range(8):
                    for dx in range(8):
                        m = (dx & 1) | ((dy & 1) << 1) | ((dx & 2) << 1) | ((dy & 2) << 2) | ((dx & 4) << 2) | ((dy & 4) << 3)
                        v = struct.unpack_from("<H", dec, (tile_idx * 64 + m) * 2)[0]
                        if gfmt == 3:
                            r = ((v >> 11) & 0x1F) << 3
                            g = ((v >> 5) & 0x3F) << 2
                            b = (v & 0x1F) << 3
                            a = 255
                        elif gfmt == 2:
                            r = ((v >> 11) & 0x1F) << 3
                            g = ((v >> 6) & 0x1F) << 3
                            b = ((v >> 1) & 0x1F) << 3
                            a = 255 if (v & 1) else 0
                        else:
                            r = ((v >> 12) & 0xF) << 4
                            g = ((v >> 8) & 0xF) << 4
                            b = ((v >> 4) & 0xF) << 4
                            a = (v & 0xF) << 4
                        out[ty + dy, tx + dx] = (r, g, b, a)
    elif gfmt in (12, 13):
        has_a = gfmt == 13
        pos = 0
        for ty in range(0, h, 8):
            for tx in range(0, w, 8):
                for sx_off, sy_off in ((0, 0), (4, 0), (0, 4), (4, 4)):
                    aword = 0
                    if has_a:
                        aword = struct.unpack_from("<Q", dec, pos)[0]; pos += 8
                    cword = struct.unpack_from("<Q", dec, pos)[0]; pos += 8
                    blk = decode_etc1_block(cword)
                    for dx in range(4):
                        for dy in range(4):
                            pi = dx * 4 + dy
                            r, g, b = blk[pi]
                            a = (((aword >> (pi * 4)) & 0xF) * 17) if has_a else 255
                            out[ty + sy_off + dy, tx + sx_off + dx] = (r, g, b, a)
    else:
        raise ValueError(f"Unsupported gfmt {gfmt}")
    return hdr, out


def psnr_db(a: np.ndarray, b: np.ndarray, mask: np.ndarray | None = None) -> float:
    af = a.astype(np.float64)
    bf = b.astype(np.float64)
    if mask is not None:
        if not np.any(mask):
            return 99.9
        diff = af[mask] - bf[mask]
    else:
        diff = af - bf
    mse = float(np.mean(diff * diff))
    if mse <= 1e-12:
        return 99.9
    return 10.0 * math.log10((255.0 ** 2) / mse)


def run_encoder(enc_bin: Path, fmt: str, img: Image.Image, out_t3x: Path, tmp_dir: Path) -> None:
    rgba_path = tmp_dir / f"in_{fmt}_{img.width}x{img.height}.rgba"
    rgba_path.write_bytes(img.convert("RGBA").tobytes())
    res = subprocess.run(
        [str(enc_bin), fmt, str(img.width), str(img.height), str(rgba_path), str(out_t3x)],
        capture_output=True, text=True, check=False,
    )
    if res.returncode != 0:
        raise RuntimeError(f"t3x_enc failed ({fmt}): {res.stderr.strip()}")


def self_test(enc_bin: Path) -> None:
    print(f"=== t3x_enc self-test ({enc_bin}) ===")
    with tempfile.TemporaryDirectory(prefix="t3x_self_") as td:
        tmp = Path(td)
        w, h = 64, 64
        yy, xx = np.mgrid[0:h, 0:w]
        r = np.clip((xx * 255) // (w - 1), 0, 255).astype(np.uint8)
        g = np.clip((yy * 255) // (h - 1), 0, 255).astype(np.uint8)
        b = np.clip(((xx + yy) * 127) // (w - 1), 0, 255).astype(np.uint8)
        a = np.where((xx - 32) ** 2 + (yy - 32) ** 2 <= 20 ** 2, 255, np.where((xx + yy) % 2 == 0, 0, 128)).astype(np.uint8)
        arr = np.stack([r, g, b, a], axis=-1)
        im_alpha = Image.fromarray(arr, mode="RGBA")
        im_opaque = Image.fromarray(np.stack([r, g, b, np.full_like(a, 255)], axis=-1), mode="RGBA")

        for fmt in ("rgba4444", "rgba5551", "rgb565", "etc1", "etc1a4"):
            src = im_opaque if fmt in ("rgb565", "etc1") else im_alpha
            out = tmp / f"out_{fmt}.t3x"
            run_encoder(enc_bin, fmt, src, out, tmp)
            hdr, dec = decode_t3x_rgba(out)
            assert hdr[0] == 1 and hdr[2] == FMT_ID[fmt] and hdr[4][:2] == (w, h), f"Bad header for {fmt}: {hdr}"
            src_arr = np.array(src, dtype=np.uint8)
            if fmt == "etc1":
                p = psnr_db(src_arr[:, :, :3], dec[:, :, :3])
                assert p >= 30.0, f"etc1 self-test PSNR too low: {p:.2f} dB"
                print(f"  [PASS] {fmt:8s}: size={out.stat().st_size:5d} B | PSNR_RGB={p:.2f} dB")
            elif fmt == "etc1a4":
                vis = src_arr[:, :, 3] > 0
                p = psnr_db(src_arr[:, :, :3], dec[:, :, :3], vis)
                exp_a = (src_arr[:, :, 3] >> 4) * 17
                adiff = int(np.count_nonzero(dec[:, :, 3] != exp_a))
                assert p >= 30.0 and adiff == 0, f"etc1a4 self-test fail: PSNR={p:.2f} dB, adiff={adiff}"
                print(f"  [PASS] {fmt:8s}: size={out.stat().st_size:5d} B | PSNR_RGB(vis)={p:.2f} dB | alpha_diff=0")
            else:
                # Exact check against quantized expected values
                if fmt == "rgb565":
                    exp = np.stack([(src_arr[:,:,0]>>3)<<3, (src_arr[:,:,1]>>2)<<2, (src_arr[:,:,2]>>3)<<3, np.full((h,w),255,np.uint8)], axis=-1)
                elif fmt == "rgba5551":
                    az = src_arr[:,:,3] == 0
                    exp = np.stack([(src_arr[:,:,0]>>3)<<3, (src_arr[:,:,1]>>3)<<3, (src_arr[:,:,2]>>3)<<3, np.where(src_arr[:,:,3]>=128,255,0).astype(np.uint8)], axis=-1)
                    exp[az] = 0
                else:
                    az = src_arr[:,:,3] == 0
                    exp = np.stack([(src_arr[:,:,0]>>4)<<4, (src_arr[:,:,1]>>4)<<4, (src_arr[:,:,2]>>4)<<4, (src_arr[:,:,3]>>4)<<4], axis=-1)
                    exp[az] = 0
                diffs = int(np.count_nonzero(dec != exp))
                assert diffs == 0, f"{fmt} self-test had {diffs} channel mismatches"
                print(f"  [PASS] {fmt:8s}: size={out.stat().st_size:5d} B | EXACT (0 mismatches)")


def parity_test(enc_bin: Path) -> None:
    print(f"=== t3x_enc vs devkitPro tex3ds A/B Parity Test ===")
    cases: list[tuple[str, Path, Path]] = []
    # Gather real game tex3ds jobs from build/tmp_tex, build/tmp_ui, build/tmp_maps
    for sh_rel in ("build/tmp_tex/run_tex3ds.sh", "build/tmp_ui/run_ui_tex3ds.sh", "build/tmp_maps/run_maps_tex3ds.sh"):
        sh = REPO_ROOT / sh_rel
        if not sh.exists():
            continue
        for ln in sh.read_text().splitlines():
            if ln.startswith("tex3ds "):
                parts = ln.split()
                fmt = parts[2]
                t3x = REPO_ROOT / parts[4]
                png = REPO_ROOT / parts[5]
                if t3x.exists() and png.exists():
                    cases.append((fmt, png, t3x))

    if not cases:
        raise RuntimeError("No existing build/romfs tex3ds artifacts found for A/B parity test")

    by_fmt: dict[str, list[tuple[Path, Path]]] = {}
    for fmt, png, t3x in cases:
        by_fmt.setdefault(fmt, []).append((png, t3x))

    with tempfile.TemporaryDirectory(prefix="t3x_ab_") as td:
        tmp = Path(td)
        for fmt in ("rgba4444", "rgba5551", "rgb565", "etc1", "etc1a4"):
            items = by_fmt.get(fmt, [])
            assert items, f"No test fixtures for format {fmt}"
            if fmt in ("rgba4444", "rgba5551", "rgb565"):
                for png, ref_t3x in items:
                    im = Image.open(png).convert("RGBA")
                    out = tmp / f"{ref_t3x.stem}_{fmt}.t3x"
                    run_encoder(enc_bin, fmt, im, out, tmp)
                    hdr_ref, dec_ref = decode_t3x_rgba(ref_t3x)
                    hdr_new, dec_new = decode_t3x_rgba(out)
                    assert hdr_ref == hdr_new, f"{ref_t3x.name}: header mismatch {hdr_ref} vs {hdr_new}"
                    diffs = int(np.count_nonzero(dec_ref != dec_new))
                    assert diffs == 0, f"{ref_t3x.name} ({fmt}): {diffs} pixel channel mismatches vs tex3ds"
                print(f"  [PASS] {fmt:8s}: {len(items):2d}/{len(items):2d} EXACT header + 0 pixel mismatches")
            else:
                psnrs_rn = []
                psnrs_ns = []
                psnrs_rs = []
                min_rn = None
                for png, ref_t3x in items:
                    im = Image.open(png).convert("RGBA")
                    src = np.array(im, dtype=np.uint8)
                    out = tmp / f"{ref_t3x.stem}_{fmt}.t3x"
                    run_encoder(enc_bin, fmt, im, out, tmp)
                    hdr_ref, dec_ref = decode_t3x_rgba(ref_t3x)
                    hdr_new, dec_new = decode_t3x_rgba(out)
                    assert hdr_ref == hdr_new, f"{ref_t3x.name}: header mismatch {hdr_ref} vs {hdr_new}"
                    adiff = int(np.count_nonzero(dec_ref[:, :, 3] != dec_new[:, :, 3]))
                    assert adiff == 0, f"{ref_t3x.name} ({fmt}): {adiff} alpha mismatches vs tex3ds"
                    if fmt == "etc1a4":
                        vis = src[:, :, 3] > 0
                        p_rn = psnr_db(dec_ref[:, :, :3], dec_new[:, :, :3], vis)
                        p_ns = psnr_db(src[:, :, :3], dec_new[:, :, :3], vis)
                        p_rs = psnr_db(src[:, :, :3], dec_ref[:, :, :3], vis)
                        min_rn_req = 24.0
                    else:
                        p_rn = psnr_db(dec_ref[:, :, :3], dec_new[:, :, :3])
                        p_ns = psnr_db(src[:, :, :3], dec_new[:, :, :3])
                        p_rs = psnr_db(src[:, :, :3], dec_ref[:, :, :3])
                        min_rn_req = 22.0
                    assert p_ns >= p_rs - 1.5, (
                        f"{ref_t3x.name} ({fmt}): t3x_enc vs src {p_ns:.2f} dB < tex3ds vs src {p_rs:.2f} dB - 1.5"
                    )
                    assert p_rn >= min_rn_req, (
                        f"{ref_t3x.name} ({fmt}): PSNR(t3x_enc, tex3ds) {p_rn:.2f} dB < {min_rn_req:.1f} dB"
                    )
                    psnrs_rn.append(p_rn)
                    psnrs_ns.append(p_ns)
                    psnrs_rs.append(p_rs)
                    if min_rn is None or p_rn < min_rn[0]:
                        min_rn = (p_rn, ref_t3x.name)
                avg_rn = sum(psnrs_rn) / len(psnrs_rn)
                avg_ns = sum(psnrs_ns) / len(psnrs_ns)
                avg_rs = sum(psnrs_rs) / len(psnrs_rs)
                if fmt == "etc1":
                    assert avg_rn >= 35.0, f"etc1 mean PSNR(t3x_enc, tex3ds) {avg_rn:.2f} dB < 35.0 dB"
                    assert avg_ns >= 35.0, f"etc1 mean PSNR(t3x_enc, src) {avg_ns:.2f} dB < 35.0 dB"
                else:
                    assert avg_ns >= 35.0, f"etc1a4 mean PSNR_vis(t3x_enc, src) {avg_ns:.2f} dB < 35.0 dB"
                    assert avg_ns >= avg_rs, f"etc1a4 mean PSNR_vis(t3x_enc, src) {avg_ns:.2f} < tex3ds {avg_rs:.2f}"
                print(
                    f"  [PASS] {fmt:8s}: {len(items):2d}/{len(items):2d} header exact, 0 alpha diff | "
                    f"ref_new avg={avg_rn:.2f} min={min_rn[0]:.2f} ({min_rn[1]}) | "
                    f"new_src avg={avg_ns:.2f} vs tex3ds={avg_rs:.2f} dB"
                )


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", type=Path, default=ENC_BIN)
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()

    self_test(args.bin)
    if not args.self_test:
        parity_test(args.bin)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
