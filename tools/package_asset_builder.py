#!/usr/bin/env python3
"""Package standalone PyInstaller Asset Builder bundles for Linux (.tar.gz) & Windows (.zip)."""

from __future__ import annotations

import argparse
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
DEFAULT_DIST = REPO_ROOT / "dist"
DEFAULT_BUILD = REPO_ROOT / "build/asset_builder_pkg"

HIDDEN_IMPORTS = [
    "asset_manifest",
    "audit_assets",
    "convert_audio",
    "convert_maps",
    "convert_notes",
    "convert_props",
    "convert_skel",
    "convert_textures",
    "convert_ui",
    "convert_zone",
    "pak_extract",
    "ue5_parser",
    "verify_budgets",
    "numpy",
    "PIL",
    "PIL.Image",
    "PIL.ImageDraw",
    "PIL.ImageFont",
    "tkinter",
    "tkinter.filedialog",
]

README_TEXT = """Pseudoregalia 3DS — Standalone Asset Builder
============================================

NO game files are included with Pseudoregalia 3DS. You must own a legal Steam copy
of Pseudoregalia by rittzler.

NO devkitPro, Docker, FFmpeg, or Python installation is required to run this tool.

How to use (3 steps):
1. Run BUILD_ASSETS.bat (Windows) or ./build_assets.sh (Linux).
   - It tries to auto-detect your Steam install, or you can drag-and-drop your
     `pseudoregalia-Windows.pak` file (or `Pseudoregalia` game folder) onto it.
2. Copy the generated `output/3ds/Pseudoregalia3DS/assets` folder to your 3DS SD card at:
   sdmc:/3ds/Pseudoregalia3DS/assets/
3. Make sure your 3DS has DSP firmware dumped at:
   sdmc:/3ds/dspfirm.cdc
   (Luma3DS: L + D-Pad Down + SELECT -> Miscellaneous options -> Dump DSP firmware)

GitHub: https://github.com/Piernik-cpu/Pseudoregalia3DS
"""

LINUX_LAUNCHER = """#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${SCRIPT_DIR}/app/Pseudoregalia3DS-AssetBuilder" "$@"
"""

WINDOWS_LAUNCHER = """@echo off
setlocal
set "SCRIPT_DIR=%~dp0"
if "%~1"=="" (
    "%SCRIPT_DIR%app\\Pseudoregalia3DS-AssetBuilder.exe"
) else (
    "%SCRIPT_DIR%app\\Pseudoregalia3DS-AssetBuilder.exe" "%~1" %2 %3 %4 %5 %6 %7 %8 %9
)
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo Asset build exited with error code %RC%.
)
pause
exit /b %RC%
"""


def find_pyinstaller() -> list[str]:
    venv_py = REPO_ROOT / "build/venv/bin/pyinstaller"
    if venv_py.is_file():
        return [str(venv_py)]
    if shutil.which("pyinstaller"):
        return [shutil.which("pyinstaller")]  # type: ignore[list-item]
    return [sys.executable, "-m", "PyInstaller"]


def copy_licenses(lic_dir: Path, extra_licenses_dir: Path | None) -> None:
    lic_dir.mkdir(parents=True, exist_ok=True)
    mit = REPO_ROOT / "LICENSE"
    if mit.is_file():
        shutil.copy2(mit, lic_dir / "LICENSE-Pseudoregalia3DS-MIT.txt")

    ooz_readme = REPO_ROOT / "build/third_party/ooz/README.md"
    ooz_kraken = REPO_ROOT / "build/third_party/ooz/kraken.cpp"
    if ooz_kraken.is_file():
        hdr = ooz_kraken.read_text(encoding="utf-8", errors="ignore").splitlines()[:22]
        notice = "\n".join(hdr)
        if ooz_readme.is_file():
            notice += "\n\n---\n" + ooz_readme.read_text(encoding="utf-8", errors="ignore")
        (lic_dir / "LICENSE-ooz-GPLv3.txt").write_text(notice, encoding="utf-8")

    # Search for vgmstream COPYING / license files
    if extra_licenses_dir and extra_licenses_dir.is_dir():
        for p in extra_licenses_dir.iterdir():
            if p.is_file() and any(k in p.name.upper() for k in ("COPYING", "LICENSE", "README")):
                shutil.copy2(p, lic_dir / f"vgmstream-{p.name}")


def package(bin_dir: Path, dist_dir: Path, work_dir: Path, extra_licenses_dir: Path | None) -> Path:
    if work_dir.exists():
        shutil.rmtree(work_dir)
    pyi_dist = work_dir / "pyi_dist"
    pyi_work = work_dir / "pyi_work"
    pyi_spec = work_dir / "pyi_spec"
    work_dir.mkdir(parents=True, exist_ok=True)
    dist_dir.mkdir(parents=True, exist_ok=True)

    cmd = [
        *find_pyinstaller(),
        "--onedir",
        "--noconfirm",
        "--clean",
        "--name", "Pseudoregalia3DS-AssetBuilder",
        "--distpath", str(pyi_dist),
        "--workpath", str(pyi_work),
        "--specpath", str(pyi_spec),
        "--paths", str(TOOLS_DIR),
    ]
    for mod in HIDDEN_IMPORTS:
        cmd.extend(["--hidden-import", mod])
    cmd.append(str(TOOLS_DIR / "asset_builder.py"))

    print("Running PyInstaller:", " ".join(cmd))
    subprocess.run(cmd, check=True)

    is_win = sys.platform == "win32"
    pkg_name = "Pseudoregalia3DS-AssetBuilder-win64" if is_win else "Pseudoregalia3DS-AssetBuilder-linux-x64"
    stage_root = work_dir / pkg_name
    app_dir = stage_root / "app"
    shutil.copytree(pyi_dist / "Pseudoregalia3DS-AssetBuilder", app_dir)

    app_bin = app_dir / "bin"
    app_bin.mkdir(parents=True, exist_ok=True)
    required = (
        ["ooz.dll", "t3x_enc.exe", "dspadpcm_enc.exe", "vgmstream-cli.exe"]
        if is_win
        else ["libooz.so", "t3x_enc", "dspadpcm_enc", "vgmstream-cli"]
    )
    for fname in required:
        src = bin_dir / fname
        if not src.is_file():
            raise FileNotFoundError(f"Missing required native binary: {src}")
        dst = app_bin / fname
        shutil.copy2(src, dst)
        if not is_win and fname != "libooz.so":
            dst.chmod(dst.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    # Copy any companion DLLs (vgmstream codecs on Windows) or .so files
    for p in bin_dir.iterdir():
        if p.is_file() and p.suffix.lower() == (".dll" if is_win else ".so") and not (app_bin / p.name).exists():
            shutil.copy2(p, app_bin / p.name)

    copy_licenses(stage_root / "THIRD_PARTY_LICENSES", extra_licenses_dir or bin_dir)
    (stage_root / "README.txt").write_text(README_TEXT, encoding="utf-8")

    if is_win:
        bat = stage_root / "BUILD_ASSETS.bat"
        bat.write_text(WINDOWS_LAUNCHER.replace("\n", "\r\n"), encoding="utf-8")
        out_archive = dist_dir / f"{pkg_name}.zip"
        if out_archive.exists():
            out_archive.unlink()
        with zipfile.ZipFile(out_archive, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for p in sorted(stage_root.rglob("*")):
                if p.is_file():
                    zf.write(p, p.relative_to(stage_root).as_posix())
    else:
        sh = stage_root / "build_assets.sh"
        sh.write_text(LINUX_LAUNCHER, encoding="utf-8")
        sh.chmod(sh.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        out_archive = dist_dir / f"{pkg_name}.tar.gz"
        if out_archive.exists():
            out_archive.unlink()
        with tarfile.open(out_archive, "w:gz") as tf:
            for p in sorted(stage_root.rglob("*")):
                arcname = p.relative_to(stage_root).as_posix()
                tf.add(p, arcname=arcname, recursive=False)

    print(f"Created standalone bundle: {out_archive} ({out_archive.stat().st_size / (1024*1024):.2f} MiB)")
    return out_archive


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin-dir", type=Path, default=TOOLS_DIR / "bin")
    ap.add_argument("--dist-dir", type=Path, default=DEFAULT_DIST)
    ap.add_argument("--work-dir", type=Path, default=DEFAULT_BUILD)
    ap.add_argument("--licenses-dir", type=Path, default=None)
    args = ap.parse_args()
    package(args.bin_dir.resolve(), args.dist_dir.resolve(), args.work_dir.resolve(), args.licenses_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
