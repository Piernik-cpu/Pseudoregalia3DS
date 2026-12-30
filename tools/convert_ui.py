#!/usr/bin/env python3
"""Offline UI Sprite Atlas & Bitmap Font baker for Pseudoregalia3DS.

Packs all 34 UE5 UI textures (including 17 upgrade icons) + procedural lock-on reticle
into build/romfs/ui/ui_atlas.t3x (512x512 RGBA4444) + ui_atlas.bin (P3UI), and bakes
ASCII 32..126 from CoventryGarden.ufont and sempliciita_medium.ufont into
font_display.t3x/.bin and font_body.t3x/.bin (P3FN).
"""

from __future__ import annotations

import argparse
import math
import struct
import subprocess
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).parent))
from convert_textures import decode_texture2d

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
UI_TEX_ROOT = CONTENT_ROOT / "MatTex/Textures/UI"
FONT_DISPLAY_PATH = CONTENT_ROOT / "UI/Fonts/CoventryGarden.ufont"
FONT_BODY_PATH = CONTENT_ROOT / "UI/Fonts/semplicita_medium.ufont"

BUILD_DIR = Path("build")
ROMFS_UI = BUILD_DIR / "romfs/ui"
TMP_UI = BUILD_DIR / "tmp_ui"

# Exact ordered list matching UiSpriteId enum in src/ui_atlas.h
UI_SPRITES: list[tuple[str, str | None, int, int]] = [
    # HUD chrome & hearts (0..13)
    ("hudBackground",       "hudBackground.uasset",       128, 64),
    ("hudBase",             "hudBase.uasset",             128, 64),
    ("heartOuter",          "heartOuter.uasset",           32, 32),
    ("heartfill",           "heartfill.uasset",            32, 32),
    ("powerBar",            "powerBar.uasset",            128, 24),
    ("tex_key",             "tex_key.uasset",              32, 32),
    ("ui_BigKey",           "ui_BigKey.uasset",            40, 40),
    ("heartpieceBack",      "heartpieceBack.uasset",       48, 48),
    ("heartpiece1",         "heartpiece1.uasset",          48, 48),
    ("heartpiece2",         "heartpiece2.uasset",          48, 48),
    ("heartpiece3",         "heartpiece3.uasset",          48, 48),
    ("heartpieceFull",      "heartpiece-Full.uasset",      48, 48),
    ("heartpiecePartial",   "heartpiece-partial.uasset",   48, 48),
    ("heartpiecebgFull",    "heartpiecebgFull.uasset",     48, 48),
    # Panel & button styling (14..17)
    ("ui_bg",               "ui_bg.uasset",               128, 128),
    ("ui_pauseTop",         "ui_pauseTop.uasset",         160, 40),
    ("tabButtonHover",      "tabButtonHover.uasset",       96, 32),
    ("lockon_icon",         None,                          48, 48),
    # All 17 upgrade icons (18..34)
    ("icon_attack",         "icons/icon_attack.uasset",         48, 48),
    ("icon_greaves",        "icons/icon_greaves.uasset",        48, 48),
    ("icon_slide",          "icons/icon_slide.uasset",          48, 48),
    ("icon_plunge",         "icons/icon_plunge.uasset",         48, 48),
    ("icon_clingGem",       "icons/icon_clingGem.uasset",       48, 48),
    ("icon_Light",          "icons/icon_Light.uasset",          48, 48),
    ("icon_Projectile",     "icons/icon_Projectile.uasset",     48, 48),
    ("icon_indignationEye", "icons/icon_indignationEye.uasset", 48, 48),
    ("icon_slideJump",      "icons/icon_slideJump.uasset",      48, 48),
    ("icon_chargeAttack",   "icons/icon_chargeAttack.uasset",   48, 48),
    ("icon_recovery",       "icons/icon_recovery.uasset",       48, 48),
    ("icon_HeliacalPower",  "icons/icon_HeliacalPower.uasset",  48, 48),
    ("icon_pilgrimage",     "icons/icon_pilgrimage.uasset",     48, 48),
    ("icon_graces",         "icons/icon_graces.uasset",         48, 48),
    ("icon_clearMind",      "icons/icon_clearMind.uasset",      48, 48),
    ("icon_Empathy",        "icons/icon_Empathy.uasset",        48, 48),
    ("icon_martialProwress","icons/icon_martialProwress.uasset",48, 48),
    ("icon_memento",        None,                               48, 48),
]


def make_lockon_icon(w: int, h: int) -> Image.Image:
    # Procedural rotating diamond reticle matching UE5 M_LockonIcon aesthetic
    ss = 4
    img = Image.new("RGBA", (w * ss, h * ss), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    cx, cy = (w * ss) / 2.0, (h * ss) / 2.0
    r_out = w * ss * 0.42
    r_in = w * ss * 0.30
    # Soft outer glow diamond
    pts_glow = [(cx, cy - r_out - 6), (cx + r_out + 6, cy), (cx, cy + r_out + 6), (cx - r_out - 6, cy)]
    d.polygon(pts_glow, outline=(255, 90, 145, 110), width=10)
    # Crisp main diamond
    pts_out = [(cx, cy - r_out), (cx + r_out, cy), (cx, cy + r_out), (cx - r_out, cy)]
    d.polygon(pts_out, outline=(255, 224, 130, 255), width=8)
    # Inner magenta ring/diamond
    pts_in = [(cx, cy - r_in), (cx + r_in, cy), (cx, cy + r_in), (cx - r_in, cy)]
    d.polygon(pts_in, outline=(255, 76, 138, 255), width=6)
    # Corner ticks
    for a in (0, 90, 180, 270):
        rad = math.radians(a)
        x0 = cx + math.cos(rad) * (r_out * 0.52)
        y0 = cy + math.sin(rad) * (r_out * 0.52)
        x1 = cx + math.cos(rad) * (r_out * 1.12)
        y1 = cy + math.sin(rad) * (r_out * 1.12)
        d.line([(x0, y0), (x1, y1)], fill=(255, 240, 190, 255), width=6)
    # Center dot
    dr = ss * 2.2
    d.ellipse([cx - dr, cy - dr, cx + dr, cy + dr], fill=(255, 245, 210, 255))
    return img.resize((w, h), Image.LANCZOS)


def make_memento_icon(w: int, h: int) -> Image.Image:
    # Crisp monochrome folded castle map + 4-point compass star matching UE5 upgrade icon style
    ss = 4
    S = w * ss
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    white = (255, 255, 255, 255)
    clear = (0, 0, 0, 0)

    # 3-panel folded map silhouette (zig-zag top & bottom edges)
    left_panel = [(int(S * 0.10), int(S * 0.28)), (int(S * 0.36), int(S * 0.18)), (int(S * 0.36), int(S * 0.76)), (int(S * 0.10), int(S * 0.86))]
    mid_panel = [(int(S * 0.39), int(S * 0.18)), (int(S * 0.61), int(S * 0.26)), (int(S * 0.61), int(S * 0.84)), (int(S * 0.39), int(S * 0.76))]
    right_panel = [(int(S * 0.64), int(S * 0.26)), (int(S * 0.90), int(S * 0.16)), (int(S * 0.90), int(S * 0.74)), (int(S * 0.64), int(S * 0.84))]
    d.polygon(left_panel, fill=white)
    d.polygon(mid_panel, fill=white)
    d.polygon(right_panel, fill=white)

    # Etch simple room/path lines on left and right panels
    d.rectangle([int(S * 0.16), int(S * 0.36), int(S * 0.29), int(S * 0.48)], fill=clear)
    d.line([(int(S * 0.22), int(S * 0.48)), (int(S * 0.22), int(S * 0.66))], fill=clear, width=int(S * 0.035))
    d.ellipse([int(S * 0.70), int(S * 0.44), int(S * 0.82), int(S * 0.56)], fill=clear)

    # Cut out central 4-point compass star + outer diamond ring in middle panel
    cx, cy = int(S * 0.50), int(S * 0.51)
    r_outer = int(S * 0.145)
    r_inner = int(S * 0.042)
    star = [
        (cx, cy - r_outer), (cx + r_inner, cy - r_inner),
        (cx + r_outer, cy), (cx + r_inner, cy + r_inner),
        (cx, cy + r_outer), (cx - r_inner, cy + r_inner),
        (cx - r_outer, cy), (cx - r_inner, cy - r_inner),
    ]
    d.polygon(star, fill=clear)
    return img.resize((w, h), Image.LANCZOS)


def build_ui_atlas() -> tuple[Path, Path]:
    aw, ah = 512, 512
    atlas = Image.new("RGBA", (aw, ah), (0, 0, 0, 0))
    pad = 2
    cur_x, cur_y, row_h = pad, pad, 0
    entries: list[tuple[float, float, float, float, int, int]] = []

    loaded = 0
    for name, rel, tw, th in UI_SPRITES:
        if rel is None:
            if name == "icon_memento":
                im = make_memento_icon(tw, th)
            else:
                im = make_lockon_icon(tw, th)
        else:
            p = UI_TEX_ROOT / rel
            res = decode_texture2d(p)
            if res is None:
                raise RuntimeError(f"Failed to decode UI texture: {p}")
            src, _pf = res
            # Preserve aspect fit inside (tw, th) while keeping crisp UI pixels
            src = src.convert("RGBA")
            if src.size != (tw, th):
                im = src.resize((tw, th), Image.LANCZOS)
            else:
                im = src
            loaded += 1

        if cur_x + tw + pad > aw:
            cur_x = pad
            cur_y += row_h + pad
            row_h = 0
        if cur_y + th + pad > ah:
            raise RuntimeError(f"UI atlas overflow packing {name} at y={cur_y}")

        atlas.paste(im, (cur_x, cur_y))
        u0 = cur_x / float(aw)
        v0 = cur_y / float(ah)
        u1 = (cur_x + tw) / float(aw)
        v1 = (cur_y + th) / float(ah)
        entries.append((u0, v0, u1, v1, tw, th))
        cur_x += tw + pad
        row_h = max(row_h, th)

    TMP_UI.mkdir(parents=True, exist_ok=True)
    ROMFS_UI.mkdir(parents=True, exist_ok=True)
    png_p = TMP_UI / "ui_atlas.png"
    bin_p = ROMFS_UI / "ui_atlas.bin"
    atlas.save(png_p)

    # P3UI binary format:
    # magic[4]="P3UI", u32 count, count * (f32 u0, f32 v0, f32 u1, f32 v1, u16 w, u16 h)
    with bin_p.open("wb") as f:
        f.write(struct.pack("<4sI", b"P3UI", len(entries)))
        for u0, v0, u1, v1, w, h in entries:
            f.write(struct.pack("<4f2H", u0, v0, u1, v1, w, h))

    print(f"Packed UI atlas: {len(entries)} sprites ({loaded} UE5 textures + lockon_icon) -> {png_p.name} (used y={cur_y + row_h}/{ah})")
    return png_p, ROMFS_UI / "ui_atlas.t3x"


def bake_bitmap_font(font_path: Path, px_size: int, aw: int, ah: int, out_stem: str) -> tuple[Path, Path]:
    font = ImageFont.truetype(str(font_path), px_size)
    ascent, descent = font.getmetrics()
    line_h = ascent + descent + 2
    atlas = Image.new("RGBA", (aw, ah), (0, 0, 0, 0))
    draw = ImageDraw.Draw(atlas)

    pad = 2
    cur_x, cur_y = pad, pad
    glyphs: list[tuple[float, float, float, float, int, int, int, int, int]] = []
    # ASCII 32..126 (95 glyphs)
    for code in range(32, 127):
        ch = chr(code)
        bbox = draw.textbbox((0, 0), ch, font=font)
        adv = max(1, int(round(font.getlength(ch))))
        gw = max(1, bbox[2] - bbox[0])
        gh = max(1, bbox[3] - bbox[1])
        xoff = bbox[0]
        yoff = bbox[1]

        if cur_x + gw + pad > aw:
            cur_x = pad
            cur_y += line_h + pad
        if cur_y + gh + pad > ah:
            raise RuntimeError(f"Font atlas overflow for {out_stem} at char {ch!r} (y={cur_y})")

        if code != 32:
            draw.text((cur_x - bbox[0], cur_y - bbox[1]), ch, font=font, fill=(255, 255, 255, 255))

        u0 = cur_x / float(aw)
        v0 = cur_y / float(ah)
        u1 = (cur_x + gw) / float(aw)
        v1 = (cur_y + gh) / float(ah)
        glyphs.append((u0, v0, u1, v1, gw, gh, xoff, yoff, adv))
        cur_x += gw + pad

    png_p = TMP_UI / f"{out_stem}.png"
    bin_p = ROMFS_UI / f"{out_stem}.bin"
    atlas.save(png_p)

    # P3FN binary format:
    # magic[4]="P3FN", u16 lineHeight, u16 ascent, u16 firstChar(32), u16 count(95)
    # per glyph: f32 u0,v0,u1,v1, u16 w,h, i16 xoff,yoff,advance
    with bin_p.open("wb") as f:
        f.write(struct.pack("<4s4H", b"P3FN", line_h, ascent, 32, len(glyphs)))
        for g in glyphs:
            f.write(struct.pack("<4f2H3h", *g))

    print(f"Baked font {out_stem}: {font_path.name} @ {px_size}px ({aw}x{ah}, lineH={line_h}, used y={cur_y + line_h}/{ah})")
    return png_p, ROMFS_UI / f"{out_stem}.t3x"


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
    use_tex3ds: bool = False,
    no_encode: bool = False,
) -> dict:
    global CONTENT_ROOT, UI_TEX_ROOT, FONT_DISPLAY_PATH, FONT_BODY_PATH, BUILD_DIR, ROMFS_UI, TMP_UI
    import shutil
    CONTENT_ROOT = Path(content_root)
    UI_TEX_ROOT = CONTENT_ROOT / "MatTex/Textures/UI"
    FONT_DISPLAY_PATH = CONTENT_ROOT / "UI/Fonts/CoventryGarden.ufont"
    FONT_BODY_PATH = CONTENT_ROOT / "UI/Fonts/semplicita_medium.ufont"
    BUILD_DIR = Path(work_dir)
    ROMFS_UI = Path(out_dir) / "ui"
    TMP_UI = BUILD_DIR / "tmp_ui"
    bdir = Path(bin_dir) if bin_dir is not None else (Path(__file__).resolve().parent / "bin")

    jobs = [
        (*build_ui_atlas(), "rgba4444"),
        (*bake_bitmap_font(FONT_DISPLAY_PATH, 22, 256, 256, "font_display"), "rgba4444"),
        (*bake_bitmap_font(FONT_BODY_PATH, 13, 256, 128, "font_body"), "rgba4444"),
    ]
    if not no_encode:
        if use_tex3ds:
            cmds = [f"tex3ds -f {fmt} -o {t3x.as_posix()} {png.as_posix()}" for png, t3x, fmt in jobs]
            sh_p = TMP_UI / "run_ui_tex3ds.sh"
            sh_p.write_text("#!/usr/bin/env bash\nset -e\n" + "\n".join(cmds) + "\n")
            if shutil.which("tex3ds"):
                subprocess.run(["bash", str(sh_p)], check=True)
            else:
                subprocess.run(["./tools/run-dkp.sh", "bash", str(sh_p)], check=True)
        else:
            enc = bdir / ("t3x_enc.exe" if sys.platform == "win32" else "t3x_enc")
            for png, t3x, fmt in jobs:
                im = Image.open(png).convert("RGBA")
                rgba_p = png.with_suffix(".rgba")
                rgba_p.write_bytes(im.tobytes())
                subprocess.run(
                    [str(enc.resolve()), fmt, str(im.width), str(im.height), str(rgba_p), str(t3x)],
                    check=True,
                )
    return {"count": len(jobs)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--use-tex3ds", action="store_true")
    ap.add_argument("--no-tex3ds", action="store_true")
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=BUILD_DIR)
    ap.add_argument("--out-dir", type=Path, default=BUILD_DIR / "romfs")
    ap.add_argument("--bin-dir", type=Path, default=Path(__file__).resolve().parent / "bin")
    args = ap.parse_args()
    run(args.content_root, args.work_dir, args.out_dir, args.bin_dir, args.use_tex3ds, args.no_tex3ds)


if __name__ == "__main__":
    main()
