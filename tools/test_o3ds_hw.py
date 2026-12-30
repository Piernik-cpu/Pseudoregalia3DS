#!/usr/bin/env python3
"""Automated real-hardware regression suite for Pseudoregalia3DS on Old 3DS + Luma3DS."""

from __future__ import annotations

import argparse
import subprocess
import sys
import threading
import time
from pathlib import Path

from o3ds_ctl import (
    BTN_BITS,
    DEFAULT_HOST,
    InputDriver,
    O3dsRemoteClient,
    ROOT,
    save_shot_outputs,
    stream_logs_loop,
)


def capture(cli: O3dsRemoteClient, out_dir: Path, name: str, screen: str = "both") -> dict:
    shot = cli.shot(screen)
    save_shot_outputs(shot, screen, out_dir / name, False)
    print(f"  [Shot] {name} (f={shot['frame']} fps={shot['fps']:.1f} z={shot['zoneIdx']} rm={shot['roomId']})")
    return shot


def run_suite_smoke(cli: O3dsRemoteClient, _drv: InputDriver, caps: Path) -> None:
    print("\n=== Suite: smoke ===")
    t0, f0 = cli.ping()
    st0 = cli.status()
    capture(cli, caps, "00_smoke.png")
    time.sleep(0.8)
    t1, f1 = cli.ping()
    st1 = cli.status()
    print(f"  [Smoke] dt={t1 - t0}ms df={f1 - f0} state={st1['appStateName']} fps={st1['fps']:.1f}")
    if f1 <= f0:
        raise AssertionError(f"Frame counter did not advance: {f0} -> {f1}")
    if st1["linFreeKB"] < 1024:
        raise AssertionError(f"Critically low Linear RAM: {st1['linFreeKB']} KB")


def run_suite_menus(cli: O3dsRemoteClient, drv: InputDriver, caps: Path) -> None:
    print("\n=== Suite: menus ===")
    st = cli.status()
    if st["appState"] == 0:
        capture(cli, caps, "m01_title.png")
        drv.tap(BTN_BITS["A"], 0.14, 0.8)  # FileSelect
        capture(cli, caps, "m02_fileselect.png")
        drv.tap(BTN_BITS["A"], 0.14, 2.2)  # Load slot 0 -> Dungeon
    capture(cli, caps, "m03_dungeon_hud.png")
    drv.tap(BTN_BITS["START"], 0.14, 0.5)  # Pause (Upgrades)
    capture(cli, caps, "m04_pause_upgrades.png")
    drv.tap(BTN_BITS["R"], 0.14, 0.6)      # Attire
    drv.tap(BTN_BITS["X"], 0.14, 0.8)      # Toggle Pants ON
    capture(cli, caps, "m05_attire_pants.png")
    drv.tap(BTN_BITS["X"], 0.14, 0.5)      # Toggle Pants OFF
    drv.tap(BTN_BITS["L"], 0.14, 0.4)      # Back to Upgrades
    drv.tap(BTN_BITS["L"], 0.14, 0.4)      # Options
    capture(cli, caps, "m06_options.png")
    drv.tap(BTN_BITS["START"], 0.14, 0.5)  # Resume


def run_suite_gameplay(cli: O3dsRemoteClient, drv: InputDriver, caps: Path) -> None:
    print("\n=== Suite: gameplay ===")
    cli.warp(0, "gameStart")
    time.sleep(1.8)
    cli.bottom_mode(0)  # FullMap
    time.sleep(0.3)
    capture(cli, caps, "g01_fullmap.png")
    cli.bottom_mode(2)  # Diagnostics
    drv.hold(1.2, cpad_x=0.7, cpad_y=0.7)
    capture(cli, caps, "g02_run.png")
    drv.hold(0.45, buttons=BTN_BITS["B"])
    capture(cli, caps, "g03_jump.png")
    time.sleep(0.5)
    drv.hold(0.8, buttons=BTN_BITS["R"])
    capture(cli, caps, "g04_crouch.png")
    drv.hold(1.0, buttons=BTN_BITS["DRIGHT"])
    capture(cli, caps, "g05_orbit.png")


def run_suite_zones(cli: O3dsRemoteClient, drv: InputDriver, caps: Path) -> None:
    print("\n=== Suite: zones (All 9 Zones + Leak Check) ===")
    lin_samples: list[int] = []
    vram_samples: list[int] = []
    for zi in range(9):
        cli.warp(zi)
        time.sleep(1.6)
        drv.hold(1.0, buttons=BTN_BITS["DRIGHT"])
        st = cli.status()
        capture(cli, caps, f"z{zi:02d}_{st['zoneName']}.png")
        lin_samples.append(st["linFreeKB"])
        vram_samples.append(st["vramFreeKB"])

    # Second pass to check repeated zone-load memory stability
    cli.warp(0)
    time.sleep(1.6)
    st_end = cli.status()
    lin_delta = lin_samples[0] - st_end["linFreeKB"]
    vram_delta = vram_samples[0] - st_end["vramFreeKB"]
    print(f"  [Zones] Dungeon Linear delta={lin_delta}K, VRAM delta={vram_delta}K")
    if lin_delta > 64:
        raise AssertionError(f"Possible Linear RAM leak across 9-zone sweep: {lin_delta} KB")


def run_suite_dungeon(cli: O3dsRemoteClient, drv: InputDriver, caps: Path) -> None:
    print("\n=== Suite: dungeon (Room 10 Slide Gap & Room 6 Climb Pole) ===")
    cli.warp(0)
    time.sleep(1.6)

    # Room 10 slide gap
    cli.set_prog(0x05, 8, 8)  # DreamBreaker | Slide
    cli.teleport(-12.5, 25.5, -145.0, 1.5707963)
    time.sleep(0.3)
    capture(cli, caps, "d01_rm10_start.png")
    drv.hold(0.45, cpad_y=1.0, release_after=False)
    drv.hold(0.20, buttons=BTN_BITS["R"], cpad_y=1.0, release_after=False)
    drv.hold(1.50, cpad_y=1.0, release_after=True)
    st10 = cli.status()
    capture(cli, caps, "d02_rm10_after_slide.png")
    print(f"  [Rm10] pos.x={st10['pos'][0]:.2f} (requires > -6.50)")
    if st10["pos"][0] <= -6.5:
        raise AssertionError(f"Room 10 slide gap failed: pos.x={st10['pos'][0]:.2f}")

    # Room 6 climb pole
    cli.set_prog(0x01, 8, 8)
    cli.teleport(-16.8, 20.0, -122.5, 1.5707963)
    time.sleep(0.3)
    capture(cli, caps, "d03_rm6_pole.png")
    drv.hold(0.50, cpad_y=1.0, release_after=False)
    drv.hold(0.25, buttons=BTN_BITS["B"], cpad_y=1.0, release_after=False)
    drv.hold(1.80, cpad_y=1.0, release_after=True)
    st6 = cli.status()
    capture(cli, caps, "d04_rm6_climbed.png")
    print(f"  [Rm6] pos.y={st6['pos'][1]:.2f} (requires > 20.50)")
    if st6["pos"][1] <= 20.5:
        raise AssertionError(f"Room 6 pole climb failed: pos.y={st6['pos'][1]:.2f}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Automated real-hardware test suite for Pseudoregalia3DS.")
    ap.add_argument("--host", default=DEFAULT_HOST, help="3DS IP (or set $O3DS_HOST)")
    ap.add_argument("--suite", choices=["smoke", "menus", "gameplay", "zones", "dungeon", "all"], default="all")
    ap.add_argument("--backend", choices=["luma", "app"], default="luma", help="Input backend")
    ap.add_argument("--no-audit", action="store_true", help="Skip strict audit_o3ds_logs.py check")
    args = ap.parse_args()
    if not args.host:
        ap.error("3DS host IP required: pass --host <IP> or set O3DS_HOST")

    ts = time.strftime("%Y%m%d_%H%M%S")
    log_dir = ROOT / "logs/hw_suite" / ts
    caps_dir = ROOT / "build/caps_o3ds_hw" / ts
    caps_dir.mkdir(parents=True, exist_ok=True)

    stop_ev = threading.Event()
    sessions: list[tuple[Path, Path]] = []

    def stream_worker() -> None:
        sessions.extend(
            stream_logs_loop(args.host, mode="both", save_dir=log_dir, replay=True, reconnect=False, quiet=True, stop_event=stop_ev)
        )

    th = threading.Thread(target=stream_worker, daemon=True)
    th.start()
    time.sleep(0.4)

    try:
        with O3dsRemoteClient(args.host) as cli, InputDriver(args.host, backend=args.backend) as drv:
            if args.suite in ("smoke", "all"):
                run_suite_smoke(cli, drv, caps_dir)
            if args.suite in ("menus", "all"):
                run_suite_menus(cli, drv, caps_dir)
            if args.suite in ("gameplay", "all"):
                run_suite_gameplay(cli, drv, caps_dir)
            if args.suite in ("zones", "all"):
                run_suite_zones(cli, drv, caps_dir)
            if args.suite in ("dungeon", "all"):
                run_suite_dungeon(cli, drv, caps_dir)
            cli.flush()
            time.sleep(0.4)
    finally:
        stop_ev.set()
        th.join(timeout=2.0)

    print(f"\nScreenshots saved to: {caps_dir}")
    print(f"Live logs saved to:   {log_dir}")

    if not args.no_audit and sessions:
        res = subprocess.run(
            ["python3", str(ROOT / "tools/audit_o3ds_logs.py"), "--strict-perf", str(sessions[-1][0])],
            check=False,
        )
        if res.returncode != 0:
            print("[FAIL] Real-hardware log audit failed!", file=sys.stderr)
            return res.returncode

    print("\n=== REAL HARDWARE SUITE PASSED! ===")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
