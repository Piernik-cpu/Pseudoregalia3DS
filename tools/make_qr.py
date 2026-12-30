#!/usr/bin/env python3
"""Generate and round-trip verify a high-contrast FBI install QR code PNG."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

import qrcode
from PIL import Image, ImageDraw, ImageFont

DEFAULT_VERSION = "0.1.0-alpha.1"
DEFAULT_URL = (
    "https://github.com/Piernik-cpu/Pseudoregalia3DS/releases/download/"
    f"v{DEFAULT_VERSION}/Pseudoregalia3DS.cia"
)

SERIF_FONT_CANDIDATES = [
    "/usr/share/fonts/google-crosextra-caladea-fonts/Caladea-Bold.ttf",
    "/usr/share/fonts/liberation-serif/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/liberation/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSerif-Bold.ttf",
    "/usr/share/fonts/dejavu-serif-fonts/DejaVuSerif-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf",
]

SANS_FONT_CANDIDATES = [
    "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
    "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
]


def load_font(candidates: list[str], size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for p in candidates:
        if Path(p).is_file():
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def build_qr_image(
    url: str,
    version: str,
    box_size: int = 10,
    border: int = 5,
) -> tuple[Image.Image, list[list[bool]], int, int]:
    if border < 5:
        raise ValueError(f"Quiet zone border must be >= 5 modules, got {border}")
    qr = qrcode.QRCode(
        version=None,
        error_correction=qrcode.constants.ERROR_CORRECT_M,
        box_size=box_size,
        border=border,
    )
    qr.add_data(url)
    qr.make(fit=True)
    matrix = qr.get_matrix()

    qr_img = qr.make_image(fill_color="#000000", back_color="#FFFFFF").convert("RGB")
    qr_w, qr_h = qr_img.size

    caption_h = 84
    canvas = Image.new("RGB", (qr_w, qr_h + caption_h), (20, 14, 34))  # #140E22
    canvas.paste(qr_img, (0, 0))

    draw = ImageDraw.Draw(canvas)
    # Gold accent bar strictly inside the caption area below the white quiet zone
    draw.rectangle((0, qr_h, qr_w - 1, qr_h + 3), fill=(215, 178, 92))  # #D7B25C

    title_font = load_font(SERIF_FONT_CANDIDATES, 26)
    sub_font = load_font(SANS_FONT_CANDIDATES, 18)

    title_text = f"Pseudoregalia 3DS v{version}"
    sub_text = "FBI -> Remote Install -> Scan QR Code"

    tb = draw.textbbox((0, 0), title_text, font=title_font)
    tw, th = tb[2] - tb[0], tb[3] - tb[1]
    draw.text(((qr_w - tw) // 2, qr_h + 15), title_text, font=title_font, fill=(215, 178, 92))

    sb = draw.textbbox((0, 0), sub_text, font=sub_font)
    sw = sb[2] - sb[0]
    draw.text(((qr_w - sw) // 2, qr_h + 24 + th), sub_text, font=sub_font, fill=(235, 228, 245))

    return canvas, matrix, box_size, border


def verify_qr_image(
    png_path: Path,
    expected_matrix: list[list[bool]],
    expected_url: str,
    box_size: int,
    border: int,
) -> str:
    img = Image.open(png_path).convert("RGB")
    n_mods = len(expected_matrix)
    qr_px = n_mods * box_size
    if img.width != qr_px or img.height < qr_px:
        raise RuntimeError(f"Unexpected QR image dimensions: {img.size} (expected width={qr_px}, height>={qr_px})")

    px = img.load()
    # 1. Verify entire quiet zone (border modules on all 4 sides of QR region) is pure white
    q_px = border * box_size
    for y in range(qr_px):
        for x in range(qr_px):
            in_quiet = x < q_px or x >= qr_px - q_px or y < q_px or y >= qr_px - q_px
            if in_quiet and px[x, y] != (255, 255, 255):
                raise RuntimeError(f"Quiet zone violation at ({x}, {y}): {px[x, y]} != (255, 255, 255)")

    # 2. Sample center pixel of every module and assert 100% bit-for-bit equality
    for r in range(n_mods):
        cy = r * box_size + box_size // 2
        for c in range(n_mods):
            cx = c * box_size + box_size // 2
            rgb = px[cx, cy]
            is_dark = rgb[0] < 128 and rgb[1] < 128 and rgb[2] < 128
            is_light = rgb[0] > 128 and rgb[1] > 128 and rgb[2] > 128
            if not (is_dark or is_light):
                raise RuntimeError(f"Ambiguous module color at ({r}, {c}): {rgb}")
            if is_dark != bool(expected_matrix[r][c]):
                raise RuntimeError(f"Matrix mismatch at ({r}, {c}): got {is_dark}, expected {expected_matrix[r][c]}")

    # 3. Optional external decoder round-trip via zbarimg
    zbar = shutil.which("zbarimg")
    if zbar:
        res = subprocess.run([zbar, "--raw", "-q", str(png_path)], capture_output=True, text=True, check=False)
        decoded = res.stdout.strip()
        if res.returncode != 0 or decoded != expected_url:
            raise RuntimeError(f"zbarimg decode mismatch: rc={res.returncode} got={decoded!r} expected={expected_url!r}")
        return f"quiet zone OK, {n_mods}x{n_mods} matrix exact, zbarimg exact match"

    return f"quiet zone OK, {n_mods}x{n_mods} matrix exact (zbarimg not installed)"


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate FBI QR code PNG for Pseudoregalia3DS .cia release")
    ap.add_argument("--url", default=DEFAULT_URL, help="Direct HTTPS URL to Pseudoregalia3DS.cia")
    ap.add_argument("--version", default=DEFAULT_VERSION, help="Version label shown in caption")
    ap.add_argument("--out", type=Path, default=Path("dist/Pseudoregalia3DS_FBI_QR.png"), help="Output PNG path")
    ap.add_argument("--box-size", type=int, default=10)
    ap.add_argument("--border", type=int, default=5)
    args = ap.parse_args()

    out_path = args.out.resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    img, matrix, box_size, border = build_qr_image(args.url, args.version, args.box_size, args.border)
    img.save(out_path, format="PNG")
    detail = verify_qr_image(out_path, matrix, args.url, box_size, border)
    print(f"Generated & verified {out_path} ({img.width}x{img.height}, {out_path.stat().st_size} B)")
    print(f"  URL: {args.url}")
    print(f"  Check: {detail}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
