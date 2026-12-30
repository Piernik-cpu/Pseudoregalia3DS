#!/usr/bin/env python3
"""Audit Old 3DS / Azahar O3dsLogger session logs (*_events.log + *_frames.csv) against hard regression gates."""

from __future__ import annotations

import argparse
import collections
import csv
import re
import sys
from pathlib import Path

ZONE_NAMES = [
    "ZONE_Dungeon",
    "ZONE_LowerCastle",
    "ZONE_Exterior",
    "Zone_Library",
    "Zone_Caves",
    "Zone_Theatre",
    "Zone_Tower",
    "Zone_Upper",
    "Zone_PrincessChambers",
]


def pct(vals: list[float], p: float) -> float:
    if not vals:
        return 0.0
    s = sorted(vals)
    return s[min(len(s) - 1, int(len(s) * p))]


def find_pairs(target: Path) -> list[tuple[Path, Path]]:
    if target.is_dir():
        pairs = []
        for ev in sorted(target.glob("*_events.log")):
            csvp = ev.with_name(ev.name.replace("_events.log", "_frames.csv"))
            if csvp.exists() and ev.stat().st_size > 0 and csvp.stat().st_size > 0:
                pairs.append((ev, csvp))
        return pairs
    s = str(target)
    if s.endswith("_events.log"):
        ev = target
        csvp = Path(s.replace("_events.log", "_frames.csv"))
    elif s.endswith("_frames.csv"):
        csvp = target
        ev = Path(s.replace("_frames.csv", "_events.log"))
    else:
        ev = Path(f"{s}_events.log")
        csvp = Path(f"{s}_frames.csv")
    return [(ev, csvp)] if ev.exists() and csvp.exists() else []


def audit_session(ev_path: Path, csv_path: Path, strict_perf: bool, emulator: bool = False) -> list[str]:
    failures: list[str] = []
    ev_lines = ev_path.read_text(errors="ignore").splitlines()
    rows = list(csv.DictReader(csv_path.open()))

    print(f"=== Auditing {ev_path.name} ({len(ev_lines)} events, {len(rows)} frames) ===")

    # 1. Event log assertions
    asset_errs = [l for l in ev_lines if "ASSET_ERR" in l]
    cmdbuf_warns = [l for l in ev_lines if "WARN CMDBUF" in l]
    bvh_warns = [l for l in ev_lines if "WARN BVH_OVF" in l]
    sim_clamps = [l for l in ev_lines if "WARN SIM_CLAMP" in l]
    bgm_slow = [l for l in ev_lines if "BGM_REFILL_SLOW" in l]
    panics = [l for l in ev_lines if any(k in l for k in ("PANIC", "PREFETCH_ABORT", "svcBreak", "EXCEPTION"))]

    if panics:
        failures.append(f"CPU exceptions/panics found: {len(panics)} (e.g. {panics[0]})")
    if asset_errs:
        failures.append(f"ASSET_ERR count={len(asset_errs)} (e.g. {asset_errs[0]})")
    if cmdbuf_warns:
        failures.append(f"WARN CMDBUF count={len(cmdbuf_warns)} (e.g. {cmdbuf_warns[0]})")
    if bvh_warns:
        failures.append(f"WARN BVH_OVF count={len(bvh_warns)} (e.g. {bvh_warns[0]})")
    if bgm_slow:
        failures.append(f"BGM_REFILL_SLOW count={len(bgm_slow)} (e.g. {bgm_slow[0]})")
    if sim_clamps and not emulator:
        failures.append(f"WARN SIM_CLAMP count={len(sim_clamps)} (e.g. {sim_clamps[0]})")
    elif emulator and len(sim_clamps) > 3:
        failures.append(f"Excessive WARN SIM_CLAMP in emulator count={len(sim_clamps)} (e.g. {sim_clamps[0]})")

    # Check SESSION_END dropped / diskFull
    for l in ev_lines:
        if "SESSION_END" in l:
            m_dr = re.search(r"dropped=(\d+)", l)
            m_df = re.search(r"diskFull=(\d+)", l)
            if m_dr and int(m_dr.group(1)) != 0:
                failures.append(f"O3dsLogger dropped={m_dr.group(1)} != 0")
            if m_df and int(m_df.group(1)) != 0:
                failures.append(f"O3dsLogger diskFull={m_df.group(1)} != 0")

    # Check memory leak across repeated visits to the same zone (ZONE_LOAD events)
    zone_visits: dict[str, list[tuple[int, int, int]]] = collections.defaultdict(list)
    for l in ev_lines:
        if "ZONE_LOAD" in l and "ok=1" in l:
            m_z = re.search(r"to=([A-Za-z0-9_]+)", l)
            m_lin = re.search(r"linFree=(\d+)K", l)
            m_vram = re.search(r"vramFree=(\d+)K", l)
            m_arena = re.search(r"arena=\((\d+)K,(\d+)K\)", l)
            if m_z and m_lin and m_vram:
                zone_visits[m_z.group(1)].append((
                    int(m_lin.group(1)),
                    int(m_vram.group(1)),
                    int(m_arena.group(1)) if m_arena else 0,
                ))
    for zname, visits in sorted(zone_visits.items()):
        if len(visits) >= 2:
            lin0, vram0, _ = visits[0]
            lin_last, vram_last, _ = visits[-1]
            # Allow <= 4 KB tolerance for unrelated transient audio/save buffers, fail on sustained leak
            if lin0 - lin_last > 4:
                failures.append(f"Linear RAM leak in {zname}: first={lin0}K -> last={lin_last}K ({len(visits)} visits)")
            if vram0 - vram_last > 128:
                failures.append(f"VRAM leak in {zname}: first={vram0}K -> last={vram_last}K ({len(visits)} visits)")

    # 2. Frame CSV assertions & per-zone breakdown
    if not rows:
        failures.append("Empty frames CSV")
        return failures

    max_cmdbuf = max(float(r["cmdbuf_pct"]) for r in rows)
    max_lin_fb = max(int(r["tex_lin_fb"]) for r in rows)
    max_bvh_ovf = max(int(r["bvh_ovf"]) if "bvh_ovf" in r else 0 for r in rows)

    if max_cmdbuf > 65.0:
        failures.append(f"Peak cmdbuf_pct={max_cmdbuf:.1f}% > 65.0%")
    if max_lin_fb > 0:
        failures.append(f"tex_lin_fb={max_lin_fb} > 0 (VRAM fallback to Linear RAM)")
    if max_bvh_ovf > 0:
        failures.append(f"bvh_ovf={max_bvh_ovf} > 0")

    by_z = collections.defaultdict(list)
    for r in rows:
        if r["state"] in ("2", "Playing"):
            s3d = "3D" if float(r["slider_pct"]) > 0 else "2D"
            by_z[(int(r["zone"]), s3d)].append(r)

    for (zi, s3d), rs in sorted(by_z.items()):
        zname = ZONE_NAMES[zi] if 0 <= zi < len(ZONE_NAMES) else f"zone_{zi}"
        dts = [float(r["dt_us"]) / 1000.0 for r in rs]
        cpus = [float(r["c3d_cpu_ms"]) for r in rs]
        gpus = [float(r["c3d_gpu_ms"]) for r in rs]
        sims = [float(r["us_sim"]) / 1000.0 for r in rs]
        cmds = [float(r["cmdbuf_pct"]) for r in rs]
        chs = [int(r["vis_chunks"]) for r in rs]
        tris = [int(r["tris"]) for r in rs]
        bvht = [int(r["bvh_tris"]) for r in rs]
        lin_f = [int(r["lin_free_kb"]) for r in rs]
        vram_f = [int(r["vram_free_kb"]) for r in rs]
        ar_l = max(int(r["arena_lin_kb"]) for r in rs)
        ar_h = max(int(r["arena_heap_kb"]) for r in rs)

        dt_p50, dt_p95 = pct(dts, 0.50), pct(dts, 0.95)
        bvh_p95, bvh_max = pct([float(x) for x in bvht], 0.95), max(bvht)
        print(
            f"  {zname:22s} {s3d} n={len(rs):4d} "
            f"dt[p50={dt_p50:5.1f} p95={dt_p95:5.1f}]ms "
            f"cpu95={pct(cpus,0.95):5.1f} gpu95={pct(gpus,0.95):5.1f} sim95={pct(sims,0.95):4.1f}ms "
            f"cmdMax={max(cmds):5.1f}% chMax={max(chs):3d} triMax={max(tris):5d} "
            f"bvh95={bvh_p95:4.0f} Arena=({ar_l}K,{ar_h}K) Free(L={min(lin_f)}K,V={min(vram_f)}K)"
        )

        if bvh_p95 > 2500:
            failures.append(f"{zname} {s3d}: bvh_tris p95={bvh_p95:.0f} > 2500")
        if strict_perf and dt_p95 > 33.4:
            failures.append(f"{zname} {s3d}: dt_ms p95={dt_p95:.1f}ms > 33.4ms (<30 FPS)")

    return failures


def main() -> int:
    ap = argparse.ArgumentParser(description="Audit O3dsLogger logs against hard regression gates.")
    ap.add_argument("target", nargs="?", default="logs", help="Log prefix, *_events.log, or directory")
    ap.add_argument("--latest", action="store_true", help="Only audit the latest session in directory")
    ap.add_argument("--strict-perf", action="store_true", help="Enforce real o3DS 30 FPS (dt_ms p95 <= 33.4ms)")
    ap.add_argument("--emulator", action="store_true", help="Allow <=3 transient host-emulation SIM_CLAMP hitches")
    args = ap.parse_args()

    pairs = find_pairs(Path(args.target))
    if not pairs:
        print(f"No matching log pairs found in {args.target}", file=sys.stderr)
        return 2
    if args.latest:
        pairs = [pairs[-1]]

    all_failures: list[str] = []
    for ev, csvp in pairs:
        fails = audit_session(ev, csvp, args.strict_perf, args.emulator)
        if fails:
            print(f"  [FAIL] {ev.name}:")
            for f in fails:
                print(f"    - {f}")
            all_failures.extend(f"{ev.name}: {f}" for f in fails)
        else:
            print(f"  [PASS] {ev.name}")

    return 1 if all_failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
