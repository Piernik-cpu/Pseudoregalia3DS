#!/usr/bin/env python3
"""Standalone cross-platform PC Asset Builder for Pseudoregalia3DS.

End users need ZERO devkitPro, ZERO Docker/Podman, ZERO ffmpeg, and ZERO Python.
Converts a legally owned Steam `pseudoregalia-Windows.pak` (or Pseudoregalia folder)
into an SD-ready `3ds/Pseudoregalia3DS/assets/` directory with a verified `manifest.bin`.
"""

from __future__ import annotations

import argparse
import ctypes
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

import numpy as np
from PIL import Image

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import asset_manifest
import convert_audio
import convert_maps
import convert_notes
import convert_props
import convert_skel
import convert_textures
import convert_ui
import convert_zone
import pak_extract
import verify_budgets


def app_base_dir() -> Path:
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent
    return SCRIPT_DIR.parent


def default_bin_dir() -> Path:
    candidates: list[Path] = []
    if getattr(sys, "frozen", False):
        exe_dir = Path(sys.executable).resolve().parent
        candidates.append(exe_dir / "bin")
        meipass = getattr(sys, "_MEIPASS", None)
        if meipass:
            candidates.append(Path(meipass) / "bin")
        candidates.append(exe_dir.parent / "bin")
    else:
        candidates.append(SCRIPT_DIR / "bin")
    for c in candidates:
        if c.is_dir():
            return c
    return candidates[0]


def pick_pak_interactive() -> str:
    try:
        import tkinter as tk
        from tkinter import filedialog

        root = tk.Tk()
        root.withdraw()
        try:
            root.attributes("-topmost", True)
        except Exception:
            pass
        picked = filedialog.askopenfilename(
            title="Select Pseudoregalia Steam pak (pseudoregalia-Windows.pak)",
            filetypes=[("Unreal Pak Files", "*.pak"), ("All Files", "*.*")],
        )
        root.destroy()
        if picked:
            return picked
    except Exception:
        pass

    print("\nCould not auto-detect your Steam copy of Pseudoregalia.")
    print("Paste the path to 'pseudoregalia-Windows.pak' or the 'Pseudoregalia' game folder:")
    try:
        return input("> ").strip()
    except EOFError:
        return ""


def find_3ds_sd_roots() -> list[Path]:
    candidates: list[Path] = []
    if sys.platform == "win32":
        for ch in "DEFGHIJKLMNOPQRSTUVWXYZ":
            root = Path(f"{ch}:\\")
            if root.exists():
                candidates.append(root)
    else:
        for base in (Path("/media"), Path("/run/media"), Path("/mnt")):
            if not base.is_dir():
                continue
            try:
                for entry in base.iterdir():
                    if entry.is_dir():
                        candidates.append(entry)
                        try:
                            for sub in entry.iterdir():
                                if sub.is_dir():
                                    candidates.append(sub)
                        except PermissionError:
                            continue
            except PermissionError:
                continue

    found: list[Path] = []
    seen: set[str] = set()
    for c in candidates:
        try:
            if (c / "Nintendo 3DS").is_dir() or (c / "3ds").is_dir():
                key = str(c.resolve())
                if key not in seen:
                    seen.add(key)
                    found.append(c)
        except OSError:
            continue
    return found


def safe_copy_to_sd(src_assets: Path, sd_root: Path) -> Path:
    """Copy generated assets/ into <sd_root>/3ds/Pseudoregalia3DS/assets/ without touching *.sav."""
    dst_parent = sd_root / "3ds/Pseudoregalia3DS"
    dst_assets = dst_parent / "assets"
    dst_parent.mkdir(parents=True, exist_ok=True)
    if dst_assets.exists():
        # Remove only old asset files inside assets/ (never parent *.sav files!)
        shutil.rmtree(dst_assets)
    shutil.copytree(src_assets, dst_assets)
    return dst_assets


def run_self_test(bin_dir: Path) -> int:
    print(f"=== Pseudoregalia3DS Asset Builder Self-Test (bin={bin_dir}) ===")
    exe_suf = ".exe" if sys.platform == "win32" else ""
    failures: list[str] = []

    def check(label: str, fn):
        try:
            detail = fn()
            print(f"  [PASS] {label}" + (f": {detail}" if detail else ""))
        except Exception as exc:
            failures.append(f"{label}: {exc}")
            print(f"  [FAIL] {label}: {exc}", file=sys.stderr)

    with tempfile.TemporaryDirectory(prefix="p3ds_selftest_") as td:
        tmp = Path(td)

        # 1. ooz shared library load & symbol check
        def test_ooz():
            lp = pak_extract.find_libooz(bin_dir)
            lib = pak_extract.load_ooz(lp)
            dst = (ctypes.c_ubyte * 128)()
            src = (ctypes.c_ubyte * 8)(0, 0, 0, 0, 0, 0, 0, 0)
            rc = lib.ooz_decompress(src, 8, dst, 64)
            return f"{lp.name} loaded, symbol OK (err_rc={rc})"

        check("ooz native library", test_ooz)

        # 2. t3x_enc across all 5 formats
        def test_t3x():
            enc = bin_dir / f"t3x_enc{exe_suf}"
            if not enc.is_file():
                raise FileNotFoundError(f"Missing {enc}")
            w, h = 64, 64
            yy, xx = np.mgrid[0:h, 0:w]
            rgba = np.stack([
                np.clip(xx * 4, 0, 255).astype(np.uint8),
                np.clip(yy * 4, 0, 255).astype(np.uint8),
                np.clip((xx + yy) * 2, 0, 255).astype(np.uint8),
                np.where((xx - 32) ** 2 + (yy - 32) ** 2 < 20 ** 2, 255, 0).astype(np.uint8),
            ], axis=-1)
            raw_p = tmp / "test.rgba"
            raw_p.write_bytes(rgba.tobytes())
            expected_gfmt = {"rgba5551": 2, "rgb565": 3, "rgba4444": 4, "etc1": 12, "etc1a4": 13}
            for fmt, gfmt in expected_gfmt.items():
                out_p = tmp / f"out_{fmt}.t3x"
                res = subprocess.run(
                    [str(enc.resolve()), fmt, str(w), str(h), str(raw_p), str(out_p)],
                    capture_output=True, text=True, check=False,
                )
                if res.returncode != 0:
                    raise RuntimeError(f"{fmt} failed: {res.stderr.strip()}")
                b = out_p.read_bytes()
                n, dim, gf, mip = struct.unpack_from("<HBBB", b, 0)
                if n != 1 or gf != gfmt or mip != 0 or dim != ((3) | (3 << 3)):
                    raise RuntimeError(f"{fmt} bad header: n={n} dim={hex(dim)} fmt={gf} mip={mip}")
            return "5/5 formats encoded with valid headers"

        check("t3x_enc (all 5 formats)", test_t3x)

        # 3. dspadpcm_enc synthetic sine wave -> P3AD + alignment + SNR
        def test_dspadpcm():
            enc = bin_dir / f"dspadpcm_enc{exe_suf}"
            if not enc.is_file():
                raise FileNotFoundError(f"Missing {enc}")
            sr = 22050
            t = np.arange(sr // 2, dtype=np.float64) / sr
            pcm = np.round(np.sin(2.0 * math.pi * 440.0 * t) * 16000.0).astype("<i2")
            pcm_p = tmp / "sine.pcm"
            out_p = tmp / "sine.p3adpcm"
            pcm_p.write_bytes(pcm.tobytes())
            res = subprocess.run(
                [str(enc.resolve()), str(sr), str(pcm_p), str(out_p), "0"],
                capture_output=True, text=True, check=False,
            )
            if res.returncode != 0:
                raise RuntimeError(f"dspadpcm_enc rc={res.returncode}: {res.stderr.strip()}")
            raw = out_p.read_bytes()
            if raw[:4] != b"P3AD" or (len(raw) - 64) % 8 != 0:
                raise RuntimeError("Bad P3AD magic or alignment")
            st = convert_audio.check_audio_quality("selftest_sine", pcm, out_p, is_bgm=False)
            return f"P3AD OK, SNR={st['snr_db']:.2f} dB"

        check("dspadpcm_enc + P3AD SNR", test_dspadpcm)

        # 4. vgmstream-cli execution on a tiny synthetic WAV
        def test_vgmstream():
            vgm = convert_audio.find_vgmstream(bin_dir)
            in_wav = tmp / "tiny_in.wav"
            out_wav = tmp / "tiny_out.wav"
            sr = 22050
            pcm = (np.sin(2.0 * math.pi * 440.0 * (np.arange(2048) / sr)) * 12000.0).astype("<i2")
            with wave.open(str(in_wav), "wb") as wf:
                wf.setnchannels(1)
                wf.setsampwidth(2)
                wf.setframerate(sr)
                wf.writeframes(pcm.tobytes())
            env = os.environ.copy()
            vdir = str(vgm.resolve().parent)
            env["PATH"] = vdir + os.pathsep + env.get("PATH", "")
            res = subprocess.run(
                [str(vgm.resolve()), "-i", "-o", str(out_wav), str(in_wav)],
                cwd=vdir, env=env, capture_output=True, text=True, check=False,
            )
            if res.returncode != 0 or not out_wav.is_file() or out_wav.stat().st_size <= 44:
                raise RuntimeError(f"vgmstream-cli failed rc={res.returncode}: {res.stdout} {res.stderr}")
            return f"{vgm.name} decoded {out_wav.stat().st_size} B"

        check("vgmstream-cli runtime", test_vgmstream)

        # 5. Pure-NumPy WAV reader (16/24/32-bit PCM + float32) & resampler
        def test_wav_resampler():
            sr_in = 48000
            t = np.arange(4800, dtype=np.float64) / sr_in
            sig = 0.5 * np.sin(2.0 * math.pi * 523.25 * t)

            def make_wav(path: Path, fmt_tag: int, bps: int, payload: bytes):
                byte_rate = sr_in * (bps // 8)
                block_align = bps // 8
                fmt_chunk = struct.pack("<HHIIHH", fmt_tag, 1, sr_in, byte_rate, block_align, bps)
                riff_sz = 4 + (8 + len(fmt_chunk)) + (8 + len(payload))
                path.write_bytes(b"RIFF" + struct.pack("<I", riff_sz) + b"WAVE" + b"fmt " + struct.pack("<I", len(fmt_chunk)) + fmt_chunk + b"data" + struct.pack("<I", len(payload)) + payload)

            p16 = tmp / "w16.wav"
            make_wav(p16, 1, 16, np.round(sig * 32767.0).astype("<i2").tobytes())
            p24_vals = np.round(sig * 8388607.0).astype("<i4")
            p24_b = bytearray()
            for v in p24_vals:
                p24_b += struct.pack("<i", int(v))[:3]
            p24 = tmp / "w24.wav"
            make_wav(p24, 1, 24, bytes(p24_b))
            p32 = tmp / "w32.wav"
            make_wav(p32, 1, 32, np.round(sig * 2147483647.0).astype("<i4").tobytes())
            pf32 = tmp / "wf32.wav"
            make_wav(pf32, 3, 32, sig.astype("<f4").tobytes())

            for wp in (p16, p24, p32, pf32):
                rsr, mono = convert_audio.read_wav_mono_f64(wp)
                if rsr != sr_in or mono.size != len(sig):
                    raise RuntimeError(f"Bad read for {wp.name}")
                out_22 = convert_audio.resample_audio(mono, rsr, 22050)
                if out_22.size < 2000 or not np.all(np.isfinite(out_22)):
                    raise RuntimeError(f"Bad resample for {wp.name}")
            return "PCM 16/24/32-bit + float32 -> 22050 Hz OK"

        check("NumPy WAV reader & resampler", test_wav_resampler)

        # 6. Steam libraryfolders.vdf parser
        def test_vdf():
            vdf = tmp / "libraryfolders.vdf"
            vdf.write_text(
                '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"C:\\\\Program Files (x86)\\\\Steam"\n\t}\n'
                '\t"1"\n\t{\n\t\t"path"\t\t"/mnt/games/SteamLibrary"\n\t}\n}\n'
            )
            libs = pak_extract.parse_steam_library_folders(vdf)
            if len(libs) != 2 or libs[1].as_posix() != "/mnt/games/SteamLibrary":
                raise RuntimeError(f"Unexpected VDF parse result: {libs}")
            return f"parsed {len(libs)} library roots"

        check("Steam libraryfolders.vdf parser", test_vdf)

        # 7. manifest.bin writer + verifier
        def test_manifest():
            adir = tmp / "assets"
            for rel in asset_manifest.CRITICAL_SENTINELS:
                p = adir / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(b"P3DS_TEST_" + rel.encode("ascii"))
            mp = asset_manifest.write_manifest(adir)
            info = asset_manifest.verify_manifest(adir, verify_file_crcs=True)
            if info["asset_count"] != len(asset_manifest.CRITICAL_SENTINELS):
                raise RuntimeError("Manifest count mismatch")
            return f"{mp.name} v{info['version']} crc32=0x{info['crc32']:08X}"

        check("manifest.bin write/verify", test_manifest)

    if failures:
        print(f"\nSELF-TEST FAILED ({len(failures)} error(s)):", file=sys.stderr)
        for f in failures:
            print(f"  - {f}", file=sys.stderr)
        return 1
    print("\nALL SELF-TESTS PASSED!")
    return 0


def choose_temp_parent(out_root: Path, temp_dir_arg: Path | None) -> Path:
    min_required = int(3.5 * 1024**3)
    prefer_out_threshold = 5 * 1024**3

    if temp_dir_arg is not None:
        temp_parent = temp_dir_arg.resolve()
        temp_parent.mkdir(parents=True, exist_ok=True)
    else:
        default_tmp = Path(tempfile.gettempdir())
        default_free = shutil.disk_usage(default_tmp).free
        out_free = shutil.disk_usage(out_root).free
        if default_free < prefer_out_threshold and out_free > default_free:
            temp_parent = out_root
        else:
            temp_parent = default_tmp

    chosen_free = shutil.disk_usage(temp_parent).free
    if chosen_free < min_required:
        free_gib = chosen_free / (1024**3)
        raise RuntimeError(
            f"Not enough free disk space at '{temp_parent}' ({free_gib:.2f} GiB free). "
            "At least 4 GiB of free space is required to extract and convert assets. "
            "Pass --temp-dir <path> or --out <path> on a drive with more free space."
        )
    return temp_parent


def build_assets(
    pak_path: Path,
    out_root: Path,
    bin_dir: Path,
    keep_temp: bool,
    non_interactive: bool,
    temp_dir_arg: Path | None = None,
) -> int:
    print(f"Using Steam pak: {pak_path}")
    print(f"Using helper bins: {bin_dir}")
    out_root.mkdir(parents=True, exist_ok=True)
    assets_out = out_root / "3ds/Pseudoregalia3DS/assets"
    assets_out.mkdir(parents=True, exist_ok=True)

    temp_parent = choose_temp_parent(out_root, temp_dir_arg)
    td_obj = tempfile.TemporaryDirectory(prefix=".p3ds_tmp_", dir=str(temp_parent))
    work_root = Path(td_obj.name)
    print(f"Using temporary staging directory: {work_root}")
    extracted_dir = work_root / "extracted"
    content_root = extracted_dir / "pseudoregalia/Content"
    stage_dir = work_root / "stage"

    try:
        libooz = pak_extract.find_libooz(bin_dir)

        print("\n[1/9] Extracting Steam .pak archive...")
        stats = pak_extract.extract_pak(pak_path, extracted_dir, libooz)
        print(
            f"      Extracted {stats['total']} files "
            f"({stats['bytes_written'] / (1024*1024):.1f} MiB in {stats['elapsed_s']}s)"
        )
        if not content_root.is_dir():
            raise RuntimeError(f"Expected UE5 content folder not found after extraction: {content_root}")

        print("\n[2/9] Converting textures...")
        convert_textures.run(content_root, stage_dir, assets_out, bin_dir, all_zones=True)

        print("\n[3/9] Converting dynamic props...")
        convert_props.run(content_root, stage_dir, assets_out, bin_dir)

        print("\n[4/9] Converting all 9 world zones & dialogue...")
        convert_zone.run(content_root, stage_dir, assets_out, bin_dir, all_zones=True)

        print("\n[5/9] Converting minimaps...")
        convert_maps.run(content_root, stage_dir, assets_out, bin_dir)

        print("\n[6/9] Converting skeletons & animations...")
        convert_skel.run(content_root, stage_dir, assets_out, bin_dir)

        print("\n[7/9] Converting UI atlas & bitmap fonts...")
        convert_ui.run(content_root, stage_dir, assets_out, bin_dir)

        print("\n[8/9] Converting lore notes & audio (11 BGM + 75 SFX)...")
        convert_notes.run(content_root, stage_dir, assets_out, bin_dir)
        convert_audio.run(content_root, stage_dir, assets_out, bin_dir)

        print("\n[9/9] Writing manifest.bin & verifying full asset pack...")
        mp = asset_manifest.write_manifest(assets_out)
        verify_budgets.check_assets_dir(assets_out, require_manifest=True, verify_crcs=True)
        print(f"\nSUCCESS! SD-ready asset pack written to:\n  {assets_out}")
        print(f"Manifest: {mp}")

        if not non_interactive:
            sd_roots = find_3ds_sd_roots()
            if sd_roots:
                print("\nDetected possible 3DS SD card(s):")
                for idx, r in enumerate(sd_roots, 1):
                    print(f"  [{idx}] {r}")
                try:
                    ans = input("Copy assets directly to a 3DS SD card? Enter number (or press Enter to skip): ").strip()
                except EOFError:
                    ans = ""
                if ans.isdigit() and 1 <= int(ans) <= len(sd_roots):
                    target_sd = sd_roots[int(ans) - 1]
                    dst = safe_copy_to_sd(assets_out, target_sd)
                    print(f"Copied safely to {dst} (existing *.sav files untouched).")
            else:
                print("\nNext step: Copy the folder '3ds/Pseudoregalia3DS/assets' to the root of your 3DS SD card.")
        return 0
    finally:
        if keep_temp:
            print(f"Keeping temporary files at: {work_root}")
        else:
            td_obj.cleanup()


def main() -> int:
    ap = argparse.ArgumentParser(description="Pseudoregalia3DS standalone PC Asset Builder")
    ap.add_argument("pak_pos", nargs="?", default=None, help="Path to pseudoregalia-Windows.pak or game folder")
    ap.add_argument("--pak", dest="pak_opt", default=None, help="Path to pseudoregalia-Windows.pak or game folder")
    ap.add_argument("--out", type=Path, default=None, help="Output root directory (default: ./output next to builder)")
    ap.add_argument("--temp-dir", type=Path, default=None, help="Directory for temporary extracted/staging files")
    ap.add_argument("--bin-dir", type=Path, default=None, help="Directory holding native helper binaries")
    ap.add_argument("--keep-temp", action="store_true", help="Keep intermediate extracted/temp files")
    ap.add_argument("--non-interactive", action="store_true", help="Disable GUI picker and prompts")
    ap.add_argument("--self-test", action="store_true", help="Verify bundled native helpers & pipeline without a Steam .pak")
    args = ap.parse_args()

    bin_dir = args.bin_dir.resolve() if args.bin_dir else default_bin_dir()

    if args.self_test:
        return run_self_test(bin_dir)

    raw_pak = args.pak_opt or args.pak_pos or pak_extract.find_default_pak()
    pak_path = pak_extract.resolve_pak_path(raw_pak)
    if pak_path is None and not args.non_interactive:
        picked = pick_pak_interactive()
        pak_path = pak_extract.resolve_pak_path(picked)

    if pak_path is None:
        print(
            "Error: Could not find pseudoregalia-Windows.pak.\n"
            "Drag-and-drop your Steam pseudoregalia-Windows.pak (or Pseudoregalia folder)\n"
            "onto this launcher, or pass --pak <path>.",
            file=sys.stderr,
        )
        return 2

    out_root = args.out.resolve() if args.out else (app_base_dir() / "output")
    try:
        return build_assets(pak_path, out_root, bin_dir, args.keep_temp, args.non_interactive, args.temp_dir)
    except Exception as exc:
        print(f"\nERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
