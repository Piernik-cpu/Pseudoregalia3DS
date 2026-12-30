#!/usr/bin/env python3
"""Offline UE5 BinkAudio 2.0 (ABEU/UEBA) -> Nintendo DSP-ADPCM (.p3adpcm) converter.

Decodes all 11 BGM tracks and all 75 SFX cues via tools/bin/vgmstream-cli,
conditions levels with -1.0 dB peak headroom (zero digital clipping), encodes
with tools/bin/dspadpcm_enc (per-file LPC Q11 predictor bank), and enforces
strict RMS / clip / round-trip DSP-ADPCM SNR quality gates.
"""

from __future__ import annotations

import argparse
import math
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).parent))
from ue5_parser import UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
BUILD_DIR = Path("build")
ROMFS_AUDIO = BUILD_DIR / "romfs/audio"
TMP_AUDIO = BUILD_DIR / "tmp_audio"
ENC_BIN = Path("tools/bin/dspadpcm_enc")

# Static UE5 SoundCue / SoundWave path mapping (paths & sample rates only — no audio bytes).
BGM_CATALOG = [
    ("bgm_title", "Audio/Music/BGM_Title.uasset"),
    ("bgm_dungeon", "Audio/Music/BGM_Dungeon.uasset"),
    ("bgm_lowercastle", "Audio/Music/BGM_LowerCastle.uasset"),
    ("bgm_upper", "Audio/Music/BGM_UpperCastle.uasset"),
    ("bgm_exterior", "Audio/Music/BGM_Exterior.uasset"),
    ("bgm_boss_keeper", "Audio/Music/BGM_Boss1.uasset"),
    ("bgm_tower", "Audio/Music/BGM_Tower.uasset"),
    ("bgm_caves", "Audio/Music/BGM_Caves.uasset"),
    ("bgm_library", "Audio/Music/BGM_Library.uasset"),
    ("bgm_theatre", "Audio/Music/BGM_Theatre.uasset"),
    ("bgm_boss_princess", "Audio/Music/BGM_BossPrincess.uasset"),
]

SFX_CATALOG = [
    ("sfx_jump", "Audio/Sounds/cue_Jump.uasset", 22050),
    ("sfx_land", "Audio/Sounds/cue_Land.uasset", 22050),
    ("sfx_slide", "Audio/Sounds/Actions/woosh/Cue_Slide.uasset", 22050),
    ("sfx_longjump", "Audio/Sounds/Actions/woosh/Cue_longJump.uasset", 22050),
    ("sfx_highjump", "Audio/Sounds/Actions/Cue_HighJump.uasset", 22050),
    ("sfx_backflip", "Audio/Sounds/cue_plungeBackflip.uasset", 22050),
    ("sfx_plunge_whoosh", "Audio/Sounds/Actions/woosh/cue_plungeWoosh.uasset", 22050),
    ("sfx_plunge_land", "Audio/Sounds/Actions/Cue_PlungeLand.uasset", 22050),
    ("sfx_wallkick", "Audio/Sounds/Actions/woosh/Cue_KickWoosh.uasset", 22050),
    ("sfx_walljump", "Audio/Sounds/Cue_wallJump.uasset", 22050),
    ("sfx_wallride", "Audio/Sounds/cue_wallride.uasset", 22050),
    ("sfx_wall_bad", "Audio/Sounds/Cue_WallBadHit.uasset", 16000),
    ("sfx_ledgegrab", "Audio/Sounds/Actions/Cue_LedgeGrab.uasset", 22050),
    ("sfx_bunnyhop", "Audio/Sounds/Actions/woosh/cue_Bunnyhop.uasset", 22050),
    ("sfx_skid", "Audio/Sounds/Footsteps/Cue_Skid.uasset", 16000),
    ("sfx_step_stone1", "Audio/Sounds/Footsteps/Cement/foot_cement_walk_v1.uasset", 16000),
    ("sfx_step_stone2", "Audio/Sounds/Footsteps/Cement/foot_cement_walk_v2.uasset", 16000),
    ("sfx_step_stone3", "Audio/Sounds/Footsteps/Cement/foot_cement_walk_v3.uasset", 16000),
    ("sfx_step_water", "Audio/Sounds/Footsteps/Water/Cue_FootstepWet.uasset", 16000),
    ("sfx_climb1", "Audio/Sounds/Footsteps/Climb/Cue_Climb1.uasset", 16000),
    ("sfx_climb2", "Audio/Sounds/Footsteps/Climb/Cue_Climb2.uasset", 16000),
    ("sfx_atk_swish1", "Audio/Sounds/Actions/Cue_AttackSwish1.uasset", 22050),
    ("sfx_atk_swish2", "Audio/Sounds/Actions/Cue_AttackSwish1_2.uasset", 22050),
    ("sfx_atk_swish3", "Audio/Sounds/Actions/Cue_AttackSwish1_3.uasset", 22050),
    ("sfx_hit_enemy", "Audio/Sounds/Actions/hits/Cue_HitEnemy.uasset", 22050),
    ("sfx_charge_ready", "Audio/Sounds/cue_ChargeComplete.uasset", 22050),
    ("sfx_proj_fire", "Audio/Sounds/cue_firePlayerProjectile.uasset", 22050),
    ("sfx_reflect", "Audio/Sounds/Cue_reflectProjectile.uasset", 22050),
    ("sfx_guard", "Audio/Sounds/Cue_Guard.uasset", 22050),
    ("sfx_no_weapon", "Audio/Sounds/cue_noweapon.uasset", 16000),
    ("sfx_heal_step", "Audio/Sounds/Actions/cue_healStep.uasset", 22050),
    ("sfx_heal_done", "Audio/Sounds/Actions/cue_Healharp.uasset", 22050),
    ("sfx_hit_player", "Audio/Sounds/Actions/hits/cue_hitplayer.uasset", 22050),
    ("sfx_player_die", "Audio/Sounds/cue_playerDeathPop.uasset", 22050),
    ("sfx_player_rez", "Audio/Sounds/cue_playerRezz.uasset", 22050),
    ("sfx_enemy_die", "Audio/Sounds/Cue-EnemyDie.uasset", 22050),
    ("sfx_horn_blow", "Audio/Sounds/Enemy-ish/Cue_hornBlow.uasset", 16000),
    ("sfx_maid_cast", "Audio/Sounds/Cue_MaidProjectielSummon.uasset", 16000),
    ("sfx_statue_step", "Audio/Sounds/Environment/statueStep_Cue.uasset", 16000),
    ("sfx_statue_swing", "Audio/Sounds/Actions/woosh/Cue_Statue_Swing.uasset", 16000),
    ("sfx_ward_charge", "Audio/Sounds/Enemy-ish/Ward/cue_WardCharge.uasset", 16000),
    ("sfx_ward_fire", "Audio/Sounds/Enemy-ish/Ward/Cue_WardFire.uasset", 16000),
    ("sfx_keeper_howl", "Audio/Sounds/Enemy-ish/howl_Cue.uasset", 16000),
    ("sfx_keeper_slam", "Audio/Sounds/Enemy-ish/sword_land_Cue.uasset", 16000),
    ("sfx_keeper_embed", "Audio/Sounds/Enemy-ish/weapon_embed_cue.uasset", 16000),
    ("sfx_keeper_fall", "Audio/Sounds/Actions/woosh/keeperFall_cue.uasset", 16000),
    ("sfx_princess_shot", "Audio/Sounds/Actions/Cue_PrincesBasicShot.uasset", 22050),
    ("sfx_princess_rapid", "Audio/Sounds/Enemy-ish/princess/cue_RapidShot.uasset", 22050),
    ("sfx_princess_hurt", "Audio/Sounds/Enemy-ish/princess/Cue_PrincessHurt.uasset", 22050),
    ("sfx_princess_charge", "Audio/Sounds/Enemy-ish/princess/Cue_PrincessCharge.uasset", 22050),
    ("sfx_princess_spin", "Audio/Sounds/Enemy-ish/princess/Cue_princessBigSpinWoosh.uasset", 22050),
    ("sfx_princess_clap", "Audio/Sounds/Cue_Clap.uasset", 22050),
    ("sfx_vortex_open", "Audio/Sounds/Enemy-ish/vortexopen_cue.uasset", 16000),
    ("sfx_save", "Audio/Sounds/cue_Save.uasset", 22050),
    ("sfx_upgrade_get", "Audio/Sounds/cue_UpgradeGet.uasset", 22050),
    ("sfx_key_get", "Audio/Sounds/cue_keyGet.uasset", 22050),
    ("sfx_switch_hit", "Audio/Sounds/Actions/Cue_SwitchHit.uasset", 22050),
    ("sfx_door_slide", "Audio/Sounds/Environment/heavyObjectSlide_Cue.uasset", 16000),
    ("sfx_door_stop", "Audio/Sounds/Environment/moverStop_Cue1.uasset", 16000),
    ("sfx_bubble_pop", "Audio/Sounds/cue_BubblePop.uasset", 22050),
    ("sfx_bubble_break", "Audio/Sounds/cue_bubbleBreak.uasset", 22050),
    ("sfx_rock_break", "Audio/Sounds/Environment/rockBreak_Cue.uasset", 16000),
    ("sfx_glass_break", "Audio/Sounds/glass_break_Cue.uasset", 16000),
    ("sfx_axe_whoosh", "Audio/Sounds/Enemy-ish/Cue_HazardAxeWoosh.uasset", 16000),
    ("sfx_stalactite", "Audio/Sounds/Environment/Cue_StalactiteReady.uasset", 16000),
    ("sfx_trial_gate", "Audio/Sounds/cue_GatePass.uasset", 22050),
    ("sfx_mirror_first", "Audio/Cue_mirrorFirst.uasset", 22050),
    ("sfx_ui_nav", "Audio/Sounds/cue_MenuNavigate.uasset", 22050),
    ("sfx_ui_select", "Audio/Sounds/Actions/woosh/select_Cue.uasset", 22050),
    ("sfx_ui_cancel", "Audio/Sounds/sfxMenuCancel1.uasset", 22050),
    ("sfx_lock_on", "Audio/Sounds/system/Cue_lockON.uasset", 22050),
    ("sfx_lock_off", "Audio/Sounds/system/Cue_Lockoff.uasset", 22050),
    ("sfx_delete_save", "Audio/Sounds/system/Cue_DeleteSave.uasset", 16000),
    ("sfx_dialogue_end", "Audio/Sounds/Cue_DialolgueEnd.uasset", 22050),
    ("sfx_start_game", "Audio/PseudostartNewGame_Cue.uasset", 22050),
]


def find_vgmstream() -> str:
    env_bin = os.environ.get("VGMSTREAM_CLI", "").strip()
    if env_bin:
        return env_bin
    local_bin = Path("tools/bin/vgmstream-cli")
    if local_bin.exists():
        return str(local_bin)
    path_bin = shutil.which("vgmstream-cli")
    if path_bin:
        return path_bin
    raise RuntimeError("Missing vgmstream-cli; place it in tools/bin/, add it to PATH, or set VGMSTREAM_CLI")

PEAK_CEIL = 10.0 ** (-1.0 / 20.0)  # -1.0 dB = 0.8912509


def resolve_soundwave(uasset_path: Path) -> Path:
    pkg = UEPackage(uasset_path)
    if any(pkg.export_class_name(e) == "SoundWave" for e in pkg.exports):
        return uasset_path
    for imp in pkg.imports:
        if imp["class_name"] == "SoundWave":
            gp = pkg.resolve_index(imp["outer_index"])
            if gp.startswith("/Game/"):
                cand = CONTENT_ROOT / (gp[6:] + ".uasset")
                if cand.exists():
                    return cand
    raise RuntimeError(f"No SoundWave found in {uasset_path}")


def decode_abeu_to_wav(uasset_path: Path, wav_path: Path) -> tuple[int, int, int]:
    """Reconstruct UE5 ABEU/UEBA stream and decode via vgmstream-cli to WAV.

    Returns (sample_rate, channels, total_samples).
    """
    vgmstream_bin = find_vgmstream()

    sw_path = resolve_soundwave(uasset_path)
    pkg = UEPackage(sw_path)
    ex = next(e for e in pkg.exports if pkg.export_class_name(e) == "SoundWave")
    blob = pkg.full_bytes[ex["serial_offset"] : ex["serial_offset"] + ex["serial_size"]]
    idx = blob.find(b"ABEU")
    if idx < 0:
        raise RuntimeError(f"No ABEU header in {sw_path.name}")

    _magic, _ver, ch, _pad, sr, nsamples, _max_frame, _flags, data_sz, nseek, _seek_stride = struct.unpack_from(
        "<4sBBHIIHHIHH", blob, idx
    )
    hdr_len = 28 + nseek * 2
    if idx + hdr_len > len(blob):
        raise RuntimeError(f"Truncated ABEU header/seek table in {sw_path.name}")
    hdr_and_seek = blob[idx : idx + hdr_len]

    if data_sz < hdr_len:
        raise RuntimeError(f"Invalid ABEU data_sz={data_sz} < hdr_len={hdr_len} in {sw_path.name}")
    payload_sz = data_sz - hdr_len
    if len(pkg.ubulk_bytes) < payload_sz:
        raise RuntimeError(
            f"Truncated ubulk in {sw_path.name}: got {len(pkg.ubulk_bytes)} B, need {payload_sz} B"
        )
    # Some SFX assets duplicate chunks in .ubulk (2 * payload_sz); take exact first payload_sz bytes.
    payload = pkg.ubulk_bytes[:payload_sz]
    if payload[:2] != b"\x99\x99":
        raise RuntimeError(f"Unexpected ABEU payload frame sync {payload[:4].hex()} in {sw_path.name}")

    wav_path.parent.mkdir(parents=True, exist_ok=True)
    ueba_path = wav_path.with_suffix(".ueba")
    ueba_path.write_bytes(hdr_and_seek + payload)

    p = subprocess.run(
        [vgmstream_bin, "-i", "-o", str(wav_path), str(ueba_path)],
        capture_output=True,
        text=True,
    )
    if p.returncode != 0 or not wav_path.exists() or wav_path.stat().st_size <= 44:
        raise RuntimeError(
            f"vgmstream-cli decode failed for {sw_path.name} (rc={p.returncode}): "
            f"{p.stdout.strip()} | {p.stderr.strip()}"
        )
    if "error" in p.stderr.lower() or "warning" in p.stderr.lower():
        raise RuntimeError(f"vgmstream-cli warning/error for {sw_path.name}: {p.stderr.strip()}")
    return int(sr), int(ch), int(nsamples)


def decode_p3adpcm_exact(p3ad_path: Path) -> tuple[dict, np.ndarray]:
    """Software-decode .p3adpcm using the exact Nintendo 3DS DSP-ADPCM hardware formula."""
    data = p3ad_path.read_bytes()
    if len(data) < 64:
        raise RuntimeError(f"{p3ad_path.name}: file smaller than 64-byte P3AD header")
    magic, sr, sample_count, loop_start, loop_end, ch, _pad = struct.unpack_from("<4sIIIIHH", data, 0)
    if magic != b"P3AD":
        raise RuntimeError(f"{p3ad_path.name}: bad magic {magic!r}")
    coefs = struct.unpack_from("<16h", data, 24)
    init_ps, init_yn1, init_yn2, _pad2 = struct.unpack_from("<HhhH", data, 56)

    payload = data[64:]
    nframes = len(payload) // 8
    out = np.empty(min(sample_count, nframes * 14), dtype=np.int16)

    y1 = int(init_yn1)
    y2 = int(init_yn2)
    oi = 0
    total = len(out)
    mv = memoryview(payload)

    for f in range(nframes):
        off = f * 8
        ps = mv[off]
        if f == 0 and ps != (init_ps & 0xFF):
            raise RuntimeError(f"{p3ad_path.name}: init_ps mismatch ({init_ps:#x} vs {ps:#x})")
        pred = (ps >> 4) & 0x7
        scale = ps & 0xF
        if scale > 12:
            raise RuntimeError(f"{p3ad_path.name}: invalid scale={scale} at frame {f}")
        step_shifted = 1 << (scale + 11)
        c0 = coefs[pred * 2]
        c1 = coefs[pred * 2 + 1]

        for b in range(1, 8):
            byte = mv[off + b]
            # High nibble
            if oi < total:
                nib = byte >> 4
                if nib >= 8:
                    nib -= 16
                v = (nib * step_shifted + y1 * c0 + y2 * c1 + 1024) >> 11
                if v > 32767:
                    v = 32767
                elif v < -32768:
                    v = -32768
                out[oi] = v
                y2 = y1
                y1 = v
                oi += 1
            # Low nibble
            if oi < total:
                nib = byte & 0xF
                if nib >= 8:
                    nib -= 16
                v = (nib * step_shifted + y1 * c0 + y2 * c1 + 1024) >> 11
                if v > 32767:
                    v = 32767
                elif v < -32768:
                    v = -32768
                out[oi] = v
                y2 = y1
                y1 = v
                oi += 1

    hdr = {
        "sample_rate": sr,
        "sample_count": sample_count,
        "loop_start": loop_start,
        "loop_end": loop_end,
        "channels": ch,
        "coefs": coefs,
        "init_ps": init_ps,
        "init_yn1": init_yn1,
        "init_yn2": init_yn2,
    }
    return hdr, out


def check_audio_quality(name: str, pcm_s16: np.ndarray, p3ad_path: Path, is_bgm: bool) -> dict:
    if pcm_s16.size == 0:
        raise RuntimeError(f"{name}: zero PCM samples")
    ref = pcm_s16.astype(np.float64)
    rms = float(np.sqrt(np.mean(ref * ref)))
    peak = float(np.max(np.abs(ref)))
    clip_pct = float(np.mean(np.abs(pcm_s16) >= 32767)) * 100.0

    if rms < 50.0 or rms > 20000.0:
        raise RuntimeError(f"{name}: RMS {rms:.1f} out of valid range [50, 20000]")
    if clip_pct > 0.5:
        raise RuntimeError(f"{name}: clipped samples {clip_pct:.3f}% > 0.5%")

    _hdr, dec_s16 = decode_p3adpcm_exact(p3ad_path)
    n = min(len(pcm_s16), len(dec_s16))
    if n == 0:
        raise RuntimeError(f"{name}: decoded .p3adpcm has zero samples")
    r_f = pcm_s16[:n].astype(np.float64)
    d_f = dec_s16[:n].astype(np.float64)
    sig_pow = float(np.sum(r_f * r_f))
    err_pow = float(np.sum((r_f - d_f) ** 2))
    snr_db = 99.9 if err_pow <= 0.0 else 10.0 * math.log10(sig_pow / err_pow)

    # Compute ideal continuous-step 4-bit block-PCM SNR ceiling (no LPC) and 2nd-order AR gain
    nf = (n + 13) // 14
    pad = np.zeros(nf * 14, dtype=np.float64)
    pad[:n] = r_f
    blk = pad.reshape(nf, 14)
    mx = np.max(np.abs(blk), axis=1, keepdims=True)
    step = np.maximum(1.0, mx / 7.0)
    q = np.clip(np.round(blk / step), -8, 7) * step
    err_ideal = float(np.sum((blk - q) ** 2))
    snr_4bit_ideal = 99.9 if err_ideal <= 0.0 else 10.0 * math.log10(sig_pow / err_ideal)

    lpc_gain_db = 0.0
    if n >= 3 and sig_pow > 0.0:
        r1 = float(np.dot(r_f[1:], r_f[:-1])) / sig_pow
        r2 = float(np.dot(r_f[2:], r_f[:-2])) / sig_pow
        det = 1.0 - r1 * r1
        if det > 1e-6:
            a1 = (r1 - r1 * r2) / det
            a2 = (r2 - r1 * r1) / det
            res_ratio = max(1e-6, 1.0 - a1 * r1 - a2 * r2)
        else:
            res_ratio = max(1e-6, 1.0 - r1 * r1)
        lpc_gain_db = -10.0 * math.log10(res_ratio)

    is_tonal = lpc_gain_db >= 9.0
    if is_bgm:
        if snr_db < 32.0:
            raise RuntimeError(f"{name}: BGM ADPCM SNR {snr_db:.2f} dB < 32.0 dB")
    elif is_tonal:
        if snr_db < 30.0:
            raise RuntimeError(
                f"{name}: tonal SFX (lpc_gain={lpc_gain_db:.2f} dB) ADPCM SNR {snr_db:.2f} dB < 30.0 dB"
            )
    else:
        if snr_db < 22.0 or snr_db < snr_4bit_ideal:
            raise RuntimeError(
                f"{name}: broadband SFX (lpc_gain={lpc_gain_db:.2f} dB) ADPCM SNR {snr_db:.2f} dB "
                f"(req >= 22.0 dB and >= ideal 4-bit PCM {snr_4bit_ideal:.2f} dB)"
            )

    return {
        "rms": rms,
        "peak": peak,
        "clip_pct": clip_pct,
        "snr_db": snr_db,
        "snr_4bit_ideal": snr_4bit_ideal,
        "lpc_gain_db": lpc_gain_db,
        "is_tonal": is_tonal,
        "samples": n,
    }


def convert_soundwave(
    uasset_path: Path,
    out_name: str,
    sample_rate: int = 22050,
    max_sec: float | None = None,
    is_bgm: bool = False,
) -> tuple[int, dict]:
    TMP_AUDIO.mkdir(parents=True, exist_ok=True)
    ROMFS_AUDIO.mkdir(parents=True, exist_ok=True)
    wav_path = TMP_AUDIO / f"{out_name}.wav"
    pcm_path = TMP_AUDIO / f"{out_name}.pcm"
    out_path = ROMFS_AUDIO / f"{out_name}.p3adpcm"

    decode_abeu_to_wav(uasset_path, wav_path)

    cmd = [
        "ffmpeg", "-y", "-hide_banner", "-loglevel", "warning",
        "-i", str(wav_path),
    ]
    if max_sec is not None:
        cmd += ["-t", f"{max_sec:.2f}"]
    cmd += ["-ac", "1", "-ar", str(sample_rate), "-f", "f32le", "-"]

    p = subprocess.run(cmd, capture_output=True)
    if p.returncode != 0 or len(p.stdout) == 0:
        raise RuntimeError(f"ffmpeg resample failed for {out_name}: {p.stderr.decode(errors='replace')}")
    stderr_lines = [
        ln for ln in p.stderr.decode(errors="replace").splitlines()
        if ln.strip() and "Guessed Channel Layout:" not in ln
    ]
    if stderr_lines:
        raise RuntimeError(f"ffmpeg warning/error for {out_name}: {' | '.join(stderr_lines)}")

    samples = np.frombuffer(p.stdout, dtype="<f4").astype(np.float64)
    if not np.all(np.isfinite(samples)):
        raise RuntimeError(f"{out_name}: non-finite samples after resample")

    peak = float(np.max(np.abs(samples)))
    if peak > PEAK_CEIL:
        samples *= PEAK_CEIL / peak
        peak = PEAK_CEIL

    # Ensure quiet SFX remain clearly audible on 3DS speakers while keeping -1.0 dB headroom.
    rms_i16 = float(np.sqrt(np.mean((samples * 32767.0) ** 2)))
    if not is_bgm and 10.0 < rms_i16 < 600.0 and peak > 1e-6:
        gain = min(1200.0 / rms_i16, PEAK_CEIL / peak)
        samples *= gain

    pcm_s16 = np.clip(np.round(samples * 32767.0), -32768, 32767).astype("<i2")
    pcm_path.write_bytes(pcm_s16.tobytes())

    subprocess.run([str(ENC_BIN), str(sample_rate), str(pcm_path), str(out_path), "0"], check=True)
    stats = check_audio_quality(out_name, pcm_s16, out_path, is_bgm=is_bgm)
    sz = out_path.stat().st_size
    print(
        f"Compiled {out_path.name:28s}: {sz / 1024:7.1f} KB | sr={sample_rate:5d} "
        f"| n={stats['samples']:7d} | rms={stats['rms']:7.1f} | clip={stats['clip_pct']:.3f}% "
        f"| SNR={stats['snr_db']:5.2f} dB (4b={stats['snr_4bit_ideal']:4.1f}, g={stats['lpc_gain_db']:4.1f})"
    )
    return sz, stats


def main():
    ap = argparse.ArgumentParser(description="Convert all 11 BGM + 75 SFX UE5 SoundWaves to .p3adpcm")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--only-missing", action="store_true")
    ap.add_argument("--bgm-only", action="store_true")
    ap.add_argument("--sfx-only", action="store_true")
    args = ap.parse_args()

    bgm_list = BGM_CATALOG
    sfx_list = SFX_CATALOG

    total_bgm = 0
    total_sfx = 0
    errors = []
    bgm_snrs = []
    sfx_tonal_snrs = []
    sfx_noise_snrs = []

    if not args.sfx_only:
        for out_name, cue_rel in bgm_list:
            out_path = ROMFS_AUDIO / f"{out_name}.p3adpcm"
            if args.only_missing and out_path.exists() and out_path.stat().st_size > 1000:
                total_bgm += out_path.stat().st_size
                continue
            sw = CONTENT_ROOT / cue_rel
            try:
                sz, st = convert_soundwave(sw, out_name, sample_rate=22050, is_bgm=True)
                total_bgm += sz
                bgm_snrs.append(st["snr_db"])
            except Exception as exc:
                errors.append((out_name, str(exc)))
                print(f"ERROR BGM {out_name}: {exc}", file=sys.stderr)

    if not args.bgm_only:
        for out_name, cue_rel, sr in sfx_list:
            out_path = ROMFS_AUDIO / f"{out_name}.p3adpcm"
            if args.only_missing and out_path.exists() and out_path.stat().st_size > 64:
                total_sfx += out_path.stat().st_size
                continue
            sw = CONTENT_ROOT / cue_rel
            try:
                sz, st = convert_soundwave(sw, out_name, sample_rate=sr, max_sec=6.0, is_bgm=False)
                total_sfx += sz
                if st["is_tonal"]:
                    sfx_tonal_snrs.append(st["snr_db"])
                else:
                    sfx_noise_snrs.append(st["snr_db"])
            except Exception as exc:
                errors.append((out_name, str(exc)))
                print(f"ERROR SFX {out_name}: {exc}", file=sys.stderr)

    def fmt_stats(vals: list[float]) -> str:
        if not vals:
            return "n=0"
        return f"n={len(vals)} min={min(vals):.2f} avg={sum(vals)/len(vals):.2f} max={max(vals):.2f} dB"

    all_sfx = sfx_tonal_snrs + sfx_noise_snrs
    print(
        f"Audio summary: BGM={len(bgm_list)} ({total_bgm / 1048576:.2f} MB, {fmt_stats(bgm_snrs)}) | "
        f"SFX={len(sfx_list)} ({total_sfx / 1048576:.2f} MB, {fmt_stats(all_sfx)}; "
        f"tonal: {fmt_stats(sfx_tonal_snrs)}; broadband: {fmt_stats(sfx_noise_snrs)}) | errors={len(errors)}"
    )
    if errors:
        sys.exit(1)


if __name__ == "__main__":
    main()
