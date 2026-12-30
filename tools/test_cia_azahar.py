#!/usr/bin/env python3
"""Automated CIA regression test suite for Pseudoregalia 3DS on Azahar (Old 3DS mode)."""

from __future__ import annotations

import argparse
import csv
import glob
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CIA_PATH = ROOT / "dist/Pseudoregalia3DS.cia"
OUT_CAPS = ROOT / "build/caps_cia_suite"

AZAHAR_DATA = Path.home() / ".var/app/org.azahar_emu.Azahar/data/azahar-emu"
AZAHAR_CFG = Path.home() / ".var/app/org.azahar_emu.Azahar/config/azahar-emu/qt-config.ini"
AZAHAR_LOG = AZAHAR_DATA / "log/azahar_log.txt"
CTM_DIR = AZAHAR_DATA / "test_out"
TMPL_CTM = CTM_DIR / "base_probe.ctm"
SDMC_BASE = AZAHAR_DATA / "sdmc/3ds/Pseudoregalia3DS"
SDMC_LOGS = SDMC_BASE / "logs"
TITLE_DIR = AZAHAR_DATA / "sdmc/Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/title/00040000/0f5e0d00"

BTN_A      = 1 << 0
BTN_B      = 1 << 1
BTN_SELECT = 1 << 2
BTN_START  = 1 << 3
BTN_DRIGHT = 1 << 4
BTN_DLEFT  = 1 << 5
BTN_DUP    = 1 << 6
BTN_DDOWN  = 1 << 7
BTN_R      = 1 << 8
BTN_L      = 1 << 9
BTN_X      = 1 << 10
BTN_Y      = 1 << 11

TPS = 234


def tick_bytes(buttons: int = 0, cx: int = 0, cy: int = 0) -> bytes:
    return struct.pack("<BHhhBHHBB", 0, buttons & 0xFFFF, cx, cy, 1, 0, 0, 0, 0)


def hold(buf: bytearray, sec: float, buttons: int = 0, cx: int = 0, cy: int = 0):
    n = max(1, int(round(sec * TPS)))
    buf.extend(tick_bytes(buttons, cx, cy) * n)


def tap(buf: bytearray, buttons: int, hold_sec: float = 0.14, wait_sec: float = 0.45, extra_held: int = 0):
    hold(buf, hold_sec, buttons | extra_held)
    if wait_sec > 0:
        hold(buf, wait_sec, extra_held)


def write_ctm(name: str, body: bytearray) -> Path:
    CTM_DIR.mkdir(parents=True, exist_ok=True)
    if TMPL_CTM.exists():
        hdr = bytearray(TMPL_CTM.read_bytes()[:0x100])
    else:
        hdr = bytearray(0x100)
        hdr[0:4] = b"CTM\x1b"
        struct.pack_into("<Q", hdr, 0x04, 0x000400000F5E0D00)
    count = len(body) // 14
    struct.pack_into("<I", hdr, 0x54, count)
    out = CTM_DIR / name
    out.write_bytes(bytes(hdr) + bytes(body))
    return out


def find_installed_app() -> Path:
    cdir = TITLE_DIR / "content"
    apps = sorted(cdir.glob("*.app"), key=lambda p: p.stat().st_mtime, reverse=True)
    if not apps:
        raise FileNotFoundError(f"No installed .app found in {cdir}")
    return apps[0]


def install_cia() -> Path:
    assert CIA_PATH.exists(), f"Missing {CIA_PATH}"
    print(f"[Install] Installing {CIA_PATH} into Azahar...")
    proc = subprocess.Popen(
        ["flatpak", "run", "org.azahar_emu.Azahar", "-i", str(CIA_PATH)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    )
    try:
        out, err = proc.communicate(timeout=45)
        if proc.returncode != 0:
            print(f"[Install] Warning rc={proc.returncode}: {err.strip()}")
    except subprocess.TimeoutExpired:
        proc.terminate()
        subprocess.run(["flatpak", "kill", "org.azahar_emu.Azahar"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    app = find_installed_app()
    print(f"[Install] Using CIA app: {app} ({app.stat().st_size:,} B)")
    return app


def patch_azahar_cfg(cfg_text: str, is_new_3ds: bool, graphics_api: int, factor_3d: int, render_3d: int) -> str:
    def set_kv(text: str, key: str, val: str) -> str:
        pat = re.compile(rf"^{re.escape(key)}=.*$", re.MULTILINE)
        if pat.search(text):
            return pat.sub(lambda _m: f"{key}={val}", text)
        return text + f"\n{key}={val}\n"

    # Qt QVariant serialized values in Azahar qt-config.ini
    # graphics_api: 0=Software, 1=OpenGL, 2=Vulkan
    text = cfg_text
    text = set_kv(text, "is_new_3ds", "true" if is_new_3ds else "false")
    text = set_kv(text, r"is_new_3ds\default", "false")
    text = set_kv(text, "use_hw_shader", "true")
    text = set_kv(text, r"use_hw_shader\default", "false")
    text = set_kv(text, "resolution_factor", r"@Variant(\0\0\0\x84\0\0\0\0\0\0\0\x1)")
    text = set_kv(text, r"resolution_factor\default", "false")
    text = set_kv(text, "graphics_api", rf"@Variant(\0\0\0\x81\0\0\0\0\0\0\0\x{graphics_api:x})")
    text = set_kv(text, r"graphics_api\default", "false")
    f3d_hex = r"\0" if factor_3d == 0 else rf"\x{factor_3d:x}"
    r3d_hex = r"\0" if render_3d == 0 else rf"\x{render_3d:x}"
    text = set_kv(text, "factor_3d", rf"@Variant(\0\0\0\x84\0\0\0\0\0\0\0{f3d_hex})")
    text = set_kv(text, r"factor_3d\default", "false")
    text = set_kv(text, "render_3d", rf"@Variant(\0\0\0\x84\0\0\0\0\0\0\0{r3d_hex})")
    text = set_kv(text, r"render_3d\default", "false")
    return text


def clear_sdmc_logs():
    if SDMC_LOGS.exists():
        for p in SDMC_LOGS.glob("*"):
            p.unlink(missing_ok=True)


def run_azahar_ctm(app_path: Path, ctm_path: Path, shots: list[tuple[float, str]], max_wait: float) -> list[Path]:
    OUT_CAPS.mkdir(parents=True, exist_ok=True)
    start_ts = time.time()
    proc = subprocess.Popen(
        ["flatpak", "run", "org.azahar_emu.Azahar", "-p", str(ctm_path), str(app_path)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    captured: list[Path] = []
    try:
        t0 = None
        deadline = time.time() + 18.0
        while time.time() < deadline:
            if AZAHAR_LOG.exists() and AZAHAR_LOG.stat().st_mtime >= start_ts:
                txt = AZAHAR_LOG.read_text(errors="ignore")
                if "BootGame:" in txt:
                    t0 = time.time()
                    print(f"  [Boot] Azahar BootGame detected (+{t0 - start_ts:.2f}s)")
                    break
            time.sleep(0.10)
        if t0 is None:
            t0 = time.time()

        for target_t, fname in sorted(shots):
            rem = (t0 + target_t) - time.time()
            if rem > 0:
                time.sleep(rem)
            out = OUT_CAPS / fname
            subprocess.run(["spectacle", "-b", "-n", "-a", "-o", str(out)], check=False)
            sz = out.stat().st_size if out.exists() else 0
            print(f"  [Cap] {fname} @ +{time.time()-t0:.1f}s ({sz} B)")
            captured.append(out)

        rem_end = (t0 + max_wait) - time.time()
        if rem_end > 0:
            time.sleep(rem_end)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        subprocess.run(["flatpak", "kill", "org.azahar_emu.Azahar"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.8)
    return captured


def check_azahar_log(suite_name: str):
    if not AZAHAR_LOG.exists():
        return
    txt = AZAHAR_LOG.read_text(errors="ignore")
    bad = [l for l in txt.splitlines() if any(k in l for k in ("[Critical]", "Segmentation", "PREFETCH_ABORT", "svcBreak"))]
    if bad:
        raise RuntimeError(f"[{suite_name}] Critical Azahar log errors:\n" + "\n".join(bad[:10]))


def audit_sdmc_logs(suite_name: str):
    res = subprocess.run(
        ["python3", str(ROOT / "tools/audit_o3ds_logs.py"), "--emulator", str(SDMC_LOGS)],
        capture_output=True, text=True, check=False,
    )
    print(res.stdout)
    if res.returncode != 0:
        raise RuntimeError(f"[{suite_name}] O3dsLogger audit failed:\n{res.stderr}\n{res.stdout}")
    csvs = sorted(SDMC_LOGS.glob("*_frames.csv"))
    if csvs:
        rows = list(csv.DictReader(csvs[-1].open()))
        if rows:
            has_vt = "vis_trans" in rows[0]
            app_vals = [int(r["app_free_kb"]) for r in rows]
            print(f"  [Tel] vis_trans={has_vt} app_free_kb=[{min(app_vals)}..{max(app_vals)}]K")


def build_ctm_suite_a_part1() -> Path:
    # Title -> New Game -> Pause -> Options -> scrub 3D Depth & BGM Vol -> toggles -> Save Now -> Start+Select
    b = bytearray()
    hold(b, 8.5)                    # Capture a01_title.png @ 7.6s
    tap(b, BTN_A, 0.15, 1.2)        # File Select
    tap(b, BTN_A, 0.15, 5.5)        # Load Dungeon
    tap(b, BTN_START, 0.15, 0.6)    # Pause
    tap(b, BTN_L, 0.15, 0.5)        # Options tab (cursor=0: 3D Depth Scale)
    for _ in range(10):
        tap(b, BTN_DRIGHT, 0.06, 0.08)
    tap(b, BTN_DDOWN, 0.08, 0.12)   # BGM Volume
    for _ in range(10):
        tap(b, BTN_DLEFT, 0.06, 0.08)
    tap(b, BTN_DDOWN, 0.08, 0.12)   # SFX Vol
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Cam Sens
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Invert Y
    tap(b, BTN_A, 0.10, 0.15)
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Crisp Textures
    tap(b, BTN_A, 0.10, 0.25)
    tap(b, BTN_A, 0.10, 0.25)       # Restore Crisp NEAR
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Retro 15Hz Anim
    tap(b, BTN_A, 0.10, 0.15)
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Map Reveal
    tap(b, BTN_A, 0.10, 0.15)
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Control Preset
    tap(b, BTN_DRIGHT, 0.10, 0.15)
    tap(b, BTN_DLEFT, 0.10, 0.15)   # Restore Standard
    tap(b, BTN_DDOWN, 0.08, 0.12)   # Save Game Now
    tap(b, BTN_A, 0.15, 1.0)
    hold(b, 0.6, BTN_START | BTN_SELECT)  # Clean exit flushing O3dsLogger
    return write_ctm("cia_suite_a1.ctm", b)


def build_ctm_suite_a_part2() -> Path:
    # Cold restart -> File Select (saved slot visible) -> Erase Confirm cancel & confirm -> Start+Select
    b = bytearray()
    hold(b, 8.5)
    tap(b, BTN_A, 0.15, 2.2)        # File Select (cap a02_fileselect_saved.png @ 10.0s)
    tap(b, BTN_X, 0.15, 0.8)        # Erase prompt
    tap(b, BTN_B, 0.15, 0.6)        # Cancel erase
    tap(b, BTN_X, 0.15, 0.8)        # Erase prompt
    tap(b, BTN_A, 0.15, 1.8)        # Confirm erase (cap a03_fileselect_erased.png @ 9.2s)
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_a2.ctm", b)


def build_ctm_suite_b() -> Path:
    # Dungeon HUD -> Pause Upgrades/Attire+Pants/Notes -> FullMap -> Run/Jump/Crouch/CamOrbit -> Start+Select
    b = bytearray()
    hold(b, 8.5)
    tap(b, BTN_A, 0.15, 1.2)        # File Select
    tap(b, BTN_A, 0.15, 5.5)        # Start Dungeon (cap b01_dungeon_hud.png @ 16.5s)
    hold(b, 1.8)
    tap(b, BTN_START, 0.15, 1.6)    # Upgrades
    tap(b, BTN_R, 0.15, 0.8)        # Attire
    tap(b, BTN_X, 0.15, 2.2)        # Toggle Pants ON (cap b02_attire_pants.png @ 16.5s)
    tap(b, BTN_X, 0.15, 0.5)        # Toggle Pants OFF
    tap(b, BTN_START, 0.15, 0.6)    # Resume
    tap(b, BTN_SELECT, 0.14, 0.3)   # Split
    tap(b, BTN_SELECT, 0.14, 2.4)   # FullMap (cap b03_dungeon_fullmap.png @ 20.5s)
    hold(b, 2.0, 0, cx=120, cy=100) # Run (cap b04_dungeon_run.png @ 23.0s)
    hold(b, 0.6)
    hold(b, 0.50, BTN_B)            # Jump (cap b05_dungeon_jump.png @ 24.75s)
    hold(b, 0.8)
    hold(b, 1.8, BTN_R)             # Crouch (cap b06_dungeon_crouch.png @ 26.5s)
    hold(b, 1.5, BTN_DRIGHT)        # Camera orbit
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_b.ctm", b)


def build_ctm_suite_c() -> Path:
    # Stereo 3D SBS: cycle all 9 zones with 360 camera sweeps, then 28 rapid zone warps (4 full rounds)
    b = bytearray()
    hold(b, 8.5)
    tap(b, BTN_A, 0.15, 1.2)
    tap(b, BTN_A, 0.15, 5.5)
    tap(b, BTN_SELECT, 0.14, 0.6)   # Diagnostics
    # 8 initial warps across LowerCastle..PrincessChambers with camera sweep on each
    for i in range(8):
        tap(b, BTN_DRIGHT, 0.14, 1.8, extra_held=BTN_L | BTN_R)
        hold(b, 2.0, BTN_DRIGHT)    # camera sweep in each zone
        hold(b, 0.25, 0)            # release DRIGHT cleanly before next warp
    # 28 more warps (~3.1 more full cycles -> 36 total transitions!)
    for i in range(28):
        tap(b, BTN_DRIGHT, 0.12, 0.85, extra_held=BTN_L | BTN_R)
    hold(b, 1.5)
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_c.ctm", b)


def build_ctm_suite_d() -> Path:
    # Software renderer spot-check: Title -> Dungeon (~7 FPS on host SW renderer) -> camera orbit
    b = bytearray()
    hold(b, 9.0)                    # cap d01_sw_title.png @ 8.0s
    tap(b, BTN_A, 0.25, 3.0)        # File Select
    tap(b, BTN_A, 0.25, 52.0)       # Wait for Dungeon 3D load on SW renderer (cap d02_sw_dungeon.png @ 60.0s)
    hold(b, 4.0, BTN_DRIGHT)        # Camera sweep (cap d03_sw_dungeon_sweep.png @ 64.0s)
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_d.ctm", b)


def write_synthetic_save_slot(slot: int, pos: tuple[float, float, float], yaw: float, abilities: int):
    # Exact SaveSlotData (328 bytes on ARM EABI)
    buf = bytearray(328)
    struct.pack_into("<III5B3x", buf, 0, 0x56533350, 2, 0, 1, 0, 0, 0, 0)
    struct.pack_into("<3fff", buf, 20, pos[0], pos[1], pos[2], yaw, 10.0)
    # GameProgression at offset 40: abilities, health=8, maxHealth=8, healthPieces=0, power=20.0, maxPower=30.0, smallKeys=0
    struct.pack_into("<Iiiiffi", buf, 40, abilities, 8, 8, 0, 20.0, 30.0, 0)
    struct.pack_into("<H", buf, 80, 1)  # unlockedOutfitsMask = 1
    # WorldFlags at offset 168: respawnZone="ZONE_Dungeon" at +64=232
    buf[232:232 + 12] = b"ZONE_Dungeon"
    struct.pack_into("<3ffB", buf, 256, pos[0], pos[1], pos[2], yaw, 1)
    crc = zlib.crc32(buf) & 0xFFFFFFFF
    struct.pack_into("<I", buf, 8, crc)
    SDMC_BASE.mkdir(parents=True, exist_ok=True)
    (SDMC_BASE / f"slot{slot}.sav").write_bytes(bytes(buf))


def build_ctm_suite_e_rm10() -> Path:
    # Room 10: look at swinging axes (-X), recenter (+X), run & slide under 0.69m gap
    b = bytearray()
    hold(b, 8.5)
    tap(b, BTN_A, 0.15, 1.2)        # File Select
    tap(b, BTN_A, 0.15, 5.5)        # Load Dungeon at (-12.5, 25.5, -145.0) yaw=+pi/2
    hold(b, 1.4, BTN_DLEFT)         # Pan camera toward -X swinging axes (cap e01_rm10_axes.png @ 11.0s)
    tap(b, BTN_L, 0.15, 0.4)        # Recenter camera behind Sybil (+X toward gap)
    hold(b, 0.55, 0, cx=0, cy=156)  # Run forward (+X)
    hold(b, 0.20, BTN_R, cx=0, cy=156)  # Slide!
    hold(b, 1.60, 0, cx=0, cy=156)  # Keep moving forward through 0.69m tunnel (cap e02_rm10_slide_pass.png @ 13.4s)
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_e1.ctm", b)


def build_ctm_suite_e_rm6() -> Path:
    # Room 6: view 8m climb pole, jump & climb up
    b = bytearray()
    hold(b, 8.5)
    tap(b, BTN_A, 0.15, 1.2)
    tap(b, BTN_A, 0.15, 5.5)        # Load at (-16.8, 20.0, -122.5) (cap e03_rm6_pole.png @ 15.9s)
    hold(b, 0.55, 0, cx=0, cy=156)  # Run toward pole
    hold(b, 0.25, BTN_B, cx=0, cy=156)  # Jump onto pole
    hold(b, 2.0, 0, cx=0, cy=156)   # Climb up pole (cap e04_rm6_pole_climb.png @ 13.0s)
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_e2.ctm", b)


def build_ctm_suite_e_sweeps() -> Path:
    # Room 2 / Room 17 camera sweep
    b = bytearray()
    hold(b, 8.5)
    tap(b, BTN_A, 0.15, 1.2)
    tap(b, BTN_A, 0.15, 5.5)
    hold(b, 1.8, BTN_DRIGHT | BTN_DUP)
    hold(b, 0.6, BTN_START | BTN_SELECT)
    return write_ctm("cia_suite_e3.ctm", b)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-install", action="store_true", help="Skip reinstalling CIA")
    ap.add_argument("--only-axes", action="store_true", help="Run only Room 10 swinging axes capture")
    ap.add_argument("--only-de", action="store_true", help="Run only Suites D and E")
    args = ap.parse_args()

    orig_cfg = AZAHAR_CFG.read_text() if AZAHAR_CFG.exists() else None
    app_path = find_installed_app() if args.no_install else install_cia()
    SDMC_BASE.mkdir(parents=True, exist_ok=True)
    emu_sentinel = SDMC_BASE / "enable_emu_log"
    emu_sentinel.write_text("1\n")

    try:
        if args.only_axes:
            if orig_cfg:
                AZAHAR_CFG.write_text(patch_azahar_cfg(orig_cfg, False, 1, 0, 0))
            shutil.rmtree(TITLE_DIR / "data", ignore_errors=True)
            write_synthetic_save_slot(0, (-14.5, 25.5, -145.0), -1.5707963, 0x05)
            clear_sdmc_logs()
            # Minimal wait after loading so camera looks straight down -X at the 20 swinging axes
            b = bytearray()
            hold(b, 3.8); tap(b, BTN_A, 0.15, 1.2); tap(b, BTN_A, 0.15, 5.0); hold(b, 0.6, BTN_START | BTN_SELECT)
            run_azahar_ctm(app_path, write_ctm("cia_suite_axes.ctm", b), [(10.2, "e01_rm10_axes.png")], 11.2)
            check_azahar_log("Axes")
            audit_sdmc_logs("Axes")
            return 0

        if not args.only_de:
            # Suite A: Clean SaveData + Options + Cold Restart + Erase
            print("\n=== Suite A: Clean SaveData & Options Debounce ===")
            if orig_cfg:
                AZAHAR_CFG.write_text(patch_azahar_cfg(orig_cfg, False, 1, 0, 0))
            shutil.rmtree(TITLE_DIR / "data", ignore_errors=True)
            for sav in SDMC_BASE.glob("*.sav*"):
                sav.unlink(missing_ok=True)
            clear_sdmc_logs()
            ctm_a1 = build_ctm_suite_a_part1()
            run_azahar_ctm(app_path, ctm_a1, [(7.6, "a01_title.png"), (19.5, "a01b_options.png")], 26.5)
            check_azahar_log("Suite A1")
            audit_sdmc_logs("Suite A1")

            clear_sdmc_logs()
            ctm_a2 = build_ctm_suite_a_part2()
            run_azahar_ctm(app_path, ctm_a2, [(10.0, "a02_fileselect_saved.png"), (14.0, "a03_fileselect_erased.png")], 17.0)
            check_azahar_log("Suite A2")
            audit_sdmc_logs("Suite A2")

            # Suite B: Dungeon Moveset, Attire + Pants, FullMap
            print("\n=== Suite B: Dungeon Moveset, Attire+Pants & FullMap ===")
            clear_sdmc_logs()
            ctm_b = build_ctm_suite_b()
            run_azahar_ctm(app_path, ctm_b, [
                (16.5, "b01_dungeon_hud.png"),
                (18.3, "b01b_upgrades.png"),
                (22.0, "b02_attire_pants.png"),
                (26.0, "b03_dungeon_fullmap.png"),
                (28.5, "b04_dungeon_run.png"),
                (30.25, "b05_dungeon_jump.png"),
                (32.0, "b06_dungeon_crouch.png"),
            ], 36.0)
            check_azahar_log("Suite B")
            audit_sdmc_logs("Suite B")

            # Suite C: All 9 Zones + Stereo 3D SBS + 36-Transition Stress Loop
            print("\n=== Suite C: Stereo 3D SBS All 9 Zones & 36-Transition Stress ===")
            if orig_cfg:
                AZAHAR_CFG.write_text(patch_azahar_cfg(orig_cfg, False, 1, 50, 4))
            clear_sdmc_logs()
            ctm_c = build_ctm_suite_c()
            run_azahar_ctm(app_path, ctm_c, [
                (16.5, "c00_dungeon_3d.png"),
                (20.3, "c01_lowercastle_3d.png"),
                (24.5, "c02_exterior_3d.png"),
                (28.7, "c03_library_3d.png"),
                (33.0, "c04_caves_3d.png"),
                (38.3, "c05_theatre_3d.png"),
                (43.0, "c06_tower_3d.png"),
                (47.5, "c07_upper_3d.png"),
                (51.7, "c08_princess_3d.png"),
            ], 84.0)
            check_azahar_log("Suite C")
            audit_sdmc_logs("Suite C")
            ev_logs = sorted(SDMC_LOGS.glob("*_events.log"))
            assert ev_logs, "Missing events.log for Suite C"
            ev_txt = ev_logs[-1].read_text(errors="ignore")
            if "src=SDMC" not in ev_txt:
                raise RuntimeError("Suite C failed: expected src=SDMC in events.log header")
            zone_load_lines = [l for l in ev_txt.splitlines() if "ZONE_LOAD " in l]
            print(f"  [C] ZONE_LOAD count = {len(zone_load_lines)}")
            if len(zone_load_lines) < 12:
                raise RuntimeError(f"Suite C failed: expected >= 12 ZONE_LOAD events, got {len(zone_load_lines)}")
            required_zones = (
                "Dungeon", "LowerCastle", "Exterior", "Library",
                "Caves", "Theatre", "Tower", "Upper", "PrincessCh",
            )
            missing_zones = [z for z in required_zones if not any(f"-> {z} " in l for l in zone_load_lines)]
            if missing_zones:
                raise RuntimeError(f"Suite C failed: missing ZONE_LOAD for {missing_zones}")

        # Suite D: Software Renderer
        print("\n=== Suite D: Software Renderer Spot-Check ===")
        if orig_cfg:
            AZAHAR_CFG.write_text(patch_azahar_cfg(orig_cfg, False, 0, 0, 0))
        clear_sdmc_logs()
        ctm_d = build_ctm_suite_d()
        run_azahar_ctm(app_path, ctm_d, [
            (8.0, "d01_sw_title.png"),
            (60.0, "d02_sw_dungeon.png"),
            (64.0, "d03_sw_dungeon_sweep.png"),
        ], 67.0)
        check_azahar_log("Suite D")

        # Suite E: Dungeon First-Area Regression (Slide Gap, Axes, Climb Pole, Camera Sweeps)
        print("\n=== Suite E: Dungeon First-Area Regression ===")
        if orig_cfg:
            AZAHAR_CFG.write_text(patch_azahar_cfg(orig_cfg, False, 1, 0, 0))

        # E1: Room 10 Axes + Slide Gap
        shutil.rmtree(TITLE_DIR / "data", ignore_errors=True)
        write_synthetic_save_slot(0, (-12.5, 25.5, -145.0), 1.5707963, 0x05)  # DreamBreaker | Slide
        clear_sdmc_logs()
        run_azahar_ctm(app_path, build_ctm_suite_e_rm10(), [
            (16.7, "e01_rm10_axes.png"),
            (19.1, "e02_rm10_slide_pass.png"),
        ], 21.0)
        check_azahar_log("Suite E1")
        audit_sdmc_logs("Suite E1")
        csvs = sorted(SDMC_LOGS.glob("*_frames.csv"))
        assert csvs, "Missing frames.csv for Suite E1"
        e1_rows = list(csv.DictReader(csvs[-1].open()))
        in_game_px = [float(r["px_m"]) for r in e1_rows if float(r["px_m"]) != 0.0]
        if not in_game_px:
            raise RuntimeError("Suite E1 failed: player never spawned into Dungeon (all px_m == 0.0)")
        min_px, max_px = min(in_game_px), max(in_game_px)
        print(f"  [E1] Room 10 px_m range = [{min_px:.2f} .. {max_px:.2f}] (requires min < -10.0 and max > -6.50)")
        if min_px >= -10.0 or max_px <= -6.5:
            raise RuntimeError(f"Suite E1 failed: Sybil did not start/pass 0.69m slide gap (px_m=[{min_px:.2f}..{max_px:.2f}])")

        # E2: Room 6 Climb Pole
        shutil.rmtree(TITLE_DIR / "data", ignore_errors=True)
        write_synthetic_save_slot(0, (-16.8, 20.0, -122.5), 1.5707963, 0x01)
        clear_sdmc_logs()
        run_azahar_ctm(app_path, build_ctm_suite_e_rm6(), [
            (15.9, "e03_rm6_pole.png"),
            (18.7, "e04_rm6_pole_climb.png"),
        ], 20.5)
        check_azahar_log("Suite E2")
        audit_sdmc_logs("Suite E2")
        e2_csvs = sorted(SDMC_LOGS.glob("*_frames.csv"))
        assert e2_csvs, "Missing frames.csv for Suite E2"
        e2_rows = list(csv.DictReader(e2_csvs[-1].open()))
        max_py = max((float(r["py_m"]) for r in e2_rows), default=0.0)
        print(f"  [E2] Room 6 max py_m = {max_py:.2f} (requires > 20.50)")
        if max_py <= 20.5:
            raise RuntimeError(f"Suite E2 failed: Sybil did not climb 8m pole (max_py={max_py:.2f})")

        # E3: Room 2 & Room 17 Camera Sweeps
        shutil.rmtree(TITLE_DIR / "data", ignore_errors=True)
        write_synthetic_save_slot(0, (27.95, 6.0, -1.25), 0.0, 0x01)
        clear_sdmc_logs()
        run_azahar_ctm(app_path, build_ctm_suite_e_sweeps(), [(17.2, "e05_rm2_sweep.png")], 19.0)
        check_azahar_log("Suite E3a")

        shutil.rmtree(TITLE_DIR / "data", ignore_errors=True)
        write_synthetic_save_slot(0, (-58.65, 16.0, -104.39), 0.8, 0x01)
        clear_sdmc_logs()
        run_azahar_ctm(app_path, build_ctm_suite_e_sweeps(), [(17.2, "e06_rm17_corner.png")], 19.0)
        check_azahar_log("Suite E3b")

        print("\n=== ALL CIA AZAHAR SUITES PASSED! ===")
        return 0
    finally:
        emu_sentinel.unlink(missing_ok=True)
        if orig_cfg is not None:
            AZAHAR_CFG.write_text(orig_cfg)


if __name__ == "__main__":
    raise SystemExit(main())
