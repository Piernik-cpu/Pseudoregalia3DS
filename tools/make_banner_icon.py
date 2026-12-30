#!/usr/bin/env python3
"""Generate authentic SMDH icon.bin and Home Menu banner.bin for Pseudoregalia3DS.

Uses real extracted Pseudoregalia UI artwork (heart/key/bg), CoventryGarden.ufont,
and the extracted 2.8s Pseudoregalia_TitleScreen jingle.
"""

from __future__ import annotations

import math
import struct
import subprocess
import sys
import wave
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).parent))
from ue5_parser import UEPackage
from convert_textures import decode_texture2d
from convert_audio import decode_abeu_to_wav
import numpy as np

BUILD_DIR = Path("build")
CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
TITLE_SW = CONTENT_ROOT / "Audio/Music/Pseudoregalia_TitleScreen.uasset"
FONT_DISPLAY = CONTENT_ROOT / "UI/Fonts/CoventryGarden.ufont"
FONT_BODY = CONTENT_ROOT / "UI/Fonts/semplicita_medium.ufont"
ICON_SRC = CONTENT_ROOT / "MatTex/Textures/UI/icons/icon_indignationEye.uasset"
BIG_KEY_SRC = CONTENT_ROOT / "MatTex/Textures/UI/ui_BigKey.uasset"
UI_BG_SRC = CONTENT_ROOT / "MatTex/Textures/UI/ui_bg.uasset"


def make_icon_png(path: Path) -> None:
    img = Image.new("RGBA", (48, 48), (22, 14, 34, 255))
    if UI_BG_SRC.exists():
        res = decode_texture2d(UI_BG_SRC)
        if res:
            bg = res[0].convert("RGBA").resize((48, 48), Image.LANCZOS)
            img = Image.alpha_composite(img, bg)
    d = ImageDraw.Draw(img)
    d.rectangle([1, 1, 46, 46], outline=(230, 192, 98, 255), width=2)
    if BIG_KEY_SRC.exists():
        res = decode_texture2d(BIG_KEY_SRC)
        if res:
            key = res[0].convert("RGBA").resize((36, 36), Image.LANCZOS)
            img.alpha_composite(key, (6, 6))
    elif ICON_SRC.exists():
        res = decode_texture2d(ICON_SRC)
        if res:
            ic = res[0].convert("RGBA").resize((36, 36), Image.LANCZOS)
            img.alpha_composite(ic, (6, 6))
    img.convert("RGB").save(path)


def make_banner_png(path: Path) -> None:
    img = Image.new("RGBA", (256, 128), (16, 10, 28, 255))
    d = ImageDraw.Draw(img)
    for y in range(128):
        t = y / 127.0
        r = int(20 + t * 44)
        g = int(12 + t * 24)
        b = int(38 + t * 54)
        d.line([(0, y), (255, y)], fill=(r, g, b, 255))

    if UI_BG_SRC.exists():
        res = decode_texture2d(UI_BG_SRC)
        if res:
            bg = res[0].convert("RGBA").resize((256, 128), Image.LANCZOS)
            r_c, g_c, b_c, a_c = bg.split()
            a_c = a_c.point(lambda v: int(v * 0.45))
            img = Image.alpha_composite(img, Image.merge("RGBA", (r_c, g_c, b_c, a_c)))

    d = ImageDraw.Draw(img)
    d.rectangle([4, 4, 251, 123], outline=(228, 190, 96, 255), width=2)
    d.rectangle([8, 8, 247, 119], outline=(138, 96, 178, 180), width=1)

    if BIG_KEY_SRC.exists():
        res = decode_texture2d(BIG_KEY_SRC)
        if res:
            key = res[0].convert("RGBA").resize((46, 46), Image.LANCZOS)
            img.alpha_composite(key, (105, 16))
    if ICON_SRC.exists():
        res = decode_texture2d(ICON_SRC)
        if res:
            eye = res[0].convert("RGBA").resize((28, 28), Image.LANCZOS)
            img.alpha_composite(eye, (30, 26))
            img.alpha_composite(eye, (198, 26))

    d = ImageDraw.Draw(img)
    if FONT_DISPLAY.exists():
        f_title = ImageFont.truetype(str(FONT_DISPLAY), 32)
    else:
        f_title = ImageFont.load_default()
    if FONT_BODY.exists():
        f_sub = ImageFont.truetype(str(FONT_BODY), 13)
    else:
        f_sub = ImageFont.load_default()

    t1 = "Pseudoregalia"
    bb = d.textbbox((0, 0), t1, font=f_title)
    tw = bb[2] - bb[0]
    tx = (256 - tw) // 2 - bb[0]
    d.text((tx + 2, 66), t1, font=f_title, fill=(10, 6, 18, 220))
    d.text((tx, 64), t1, font=f_title, fill=(252, 228, 152, 255))

    t2 = "by rittzler"
    bb2 = d.textbbox((0, 0), t2, font=f_sub)
    tw2 = bb2[2] - bb2[0]
    tx2 = (256 - tw2) // 2 - bb2[0]
    d.text((tx2, 100), t2, font=f_sub, fill=(214, 198, 240, 255))
    img.convert("RGB").save(path)


def make_title_jingle_wav(path: Path) -> None:
    if not TITLE_SW.exists():
        raise RuntimeError(f"Missing title SoundWave: {TITLE_SW}")

    tmp_wav = BUILD_DIR / "tmp_audio/banner_src.wav"
    decode_abeu_to_wav(TITLE_SW, tmp_wav)
    res = subprocess.run(
        [
            "ffmpeg", "-y", "-hide_banner", "-loglevel", "warning",
            "-i", str(tmp_wav),
            "-t", "2.8", "-af", "afade=t=out:st=2.3:d=0.5,volume=0.85",
            "-ac", "1", "-ar", "22050", "-c:a", "pcm_s16le", str(path),
        ],
        capture_output=True,
        text=True,
    )
    if res.returncode != 0 or not path.exists() or path.stat().st_size <= 1000:
        raise RuntimeError(f"ffmpeg banner wav conversion failed: {res.stderr.strip()}")
    err_lines = [
        ln for ln in res.stderr.splitlines()
        if ln.strip() and "Guessed Channel Layout:" not in ln
    ]
    if err_lines:
        raise RuntimeError(f"ffmpeg banner wav warning/error: {' | '.join(err_lines)}")
    with wave.open(str(path), "rb") as wf:
        raw = wf.readframes(wf.getnframes())
    arr = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    rms = float(np.sqrt(np.mean(arr * arr)))
    clip_pct = float(np.mean(np.abs(arr) >= 32767.0)) * 100.0
    if not (50.0 <= rms <= 20000.0) or clip_pct > 0.5:
        raise RuntimeError(f"banner.wav failed audio check: rms={rms:.1f}, clip={clip_pct:.3f}%")
    print(f"banner.wav: {len(arr)} samples, rms={rms:.1f}, clip={clip_pct:.3f}%")


def main():
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    icon_png = BUILD_DIR / "icon.png"
    banner_png = BUILD_DIR / "banner.png"
    banner_wav = BUILD_DIR / "banner.wav"
    make_icon_png(icon_png)
    make_banner_png(banner_png)
    make_title_jingle_wav(banner_wav)

    if "--no-bannertool" in sys.argv:
        print("Generated build/icon.png, build/banner.png, build/banner.wav")
        return

    subprocess.run(
        [
            "./tools/run-dkp.sh",
            "bannertool",
            "makesmdh",
            "-s", "Pseudoregalia",
            "-l", "Pseudoregalia 3DS",
            "-p", "rittzler / o3DS Clean-Room Port",
            "-i", "build/icon.png",
            "-o", "build/icon.bin",
        ],
        check=True,
    )
    subprocess.run(
        [
            "./tools/run-dkp.sh",
            "bannertool",
            "makebanner",
            "-i", "build/banner.png",
            "-a", "build/banner.wav",
            "-o", "build/banner.bin",
        ],
        check=True,
    )
    print("Generated build/icon.bin and build/banner.bin")


if __name__ == "__main__":
    main()
