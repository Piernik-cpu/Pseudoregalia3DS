#!/usr/bin/env python3
"""Offline UE5 BinkAudio 2.0 (ABEU/UEBA) -> Nintendo DSP-ADPCM (.p3adpcm) converter.

Decodes all 11 BGM tracks and all 75 SFX cues via vgmstream-cli, reads & resamples
WAV audio purely in Python + NumPy (zero ffmpeg dependency!), conditions levels with
-1.0 dB peak headroom, encodes with dspadpcm_enc (per-file LPC Q11 predictor bank),
and enforces strict RMS / clip / round-trip DSP-ADPCM SNR quality gates.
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

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ue5_parser import UEPackage

REPO_ROOT = Path(__file__).resolve().parent.parent
CONTENT_ROOT = REPO_ROOT / "extracted/pseudoregalia/Content"
BUILD_DIR = REPO_ROOT / "build"
ROMFS_AUDIO = BUILD_DIR / "romfs/audio"
TMP_AUDIO = BUILD_DIR / "tmp_audio"
BIN_DIR = REPO_ROOT / "tools/bin"

PEAK_CEIL = 10.0 ** (-1.0 / 20.0)  # -1.0 dB = 0.8912509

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


def _exe_name(stem: str) -> str:
    return f"{stem}.exe" if sys.platform == "win32" else stem


def find_vgmstream(bin_dir: Path | None = None) -> Path:
    env_bin = os.environ.get("VGMSTREAM_CLI", "").strip()
    if env_bin and Path(env_bin).is_file():
        return Path(env_bin)
    if bin_dir is not None:
        cand = bin_dir / _exe_name("vgmstream-cli")
        if cand.is_file():
            return cand
    local = BIN_DIR / _exe_name("vgmstream-cli")
    if local.is_file():
        return local
    path_bin = shutil.which("vgmstream-cli")
    if path_bin:
        return Path(path_bin)
    raise RuntimeError("Missing vgmstream-cli; place it in bin_dir / tools/bin, PATH, or set VGMSTREAM_CLI")


def find_dspadpcm_enc(bin_dir: Path | None = None) -> Path:
    if bin_dir is not None:
        cand = bin_dir / _exe_name("dspadpcm_enc")
        if cand.is_file():
            return cand
    local = BIN_DIR / _exe_name("dspadpcm_enc")
    if local.is_file():
        return local
    raise RuntimeError("Missing dspadpcm_enc binary")


# ---------------------------------------------------------------------------
# Pure-Python + NumPy WAV reader & anti-aliased Kaiser-sinc resampler
# ---------------------------------------------------------------------------

def read_wav_mono_f64(wav_path: Path) -> tuple[int, np.ndarray]:
    """Read PCM (8/16/24/32-bit), IEEE float (32/64-bit), or WAVE_FORMAT_EXTENSIBLE to mono float64."""
    raw = wav_path.read_bytes()
    if len(raw) < 12 or raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise RuntimeError(f"Invalid RIFF/WAVE file: {wav_path}")

    pos = 12
    fmt_tag = None
    channels = 0
    sample_rate = 0
    bits_per_sample = 0
    data_bytes = None

    while pos + 8 <= len(raw):
        cid = raw[pos : pos + 4]
        csz = struct.unpack_from("<I", raw, pos + 4)[0]
        cstart = pos + 8
        cend = min(len(raw), cstart + csz)
        if cid == b"fmt ":
            if csz < 16:
                raise RuntimeError(f"Truncated fmt chunk in {wav_path}")
            fmt_tag, channels, sample_rate, _byte_rate, _block_align, bits_per_sample = struct.unpack_from(
                "<HHIIHH", raw, cstart
            )
            if fmt_tag == 0xFFFE:
                if csz < 40:
                    raise RuntimeError(f"Truncated WAVE_FORMAT_EXTENSIBLE chunk in {wav_path}")
                # SubFormat GUID first 2 bytes LE: 0x0001 = PCM, 0x0003 = IEEE_FLOAT
                fmt_tag = struct.unpack_from("<H", raw, cstart + 24)[0]
        elif cid == b"data":
            data_bytes = raw[cstart:cend]
        pos = cstart + ((csz + 1) & ~1)

    if fmt_tag is None or data_bytes is None or channels <= 0 or sample_rate <= 0:
        raise RuntimeError(f"Missing fmt/data chunk in WAV: {wav_path}")

    if fmt_tag == 1:  # Integer PCM
        if bits_per_sample == 8:
            arr = (np.frombuffer(data_bytes, dtype=np.uint8).astype(np.float64) - 128.0) / 128.0
        elif bits_per_sample == 16:
            usable = (len(data_bytes) // 2) * 2
            arr = np.frombuffer(data_bytes[:usable], dtype="<i2").astype(np.float64) / 32768.0
        elif bits_per_sample == 24:
            n_samp = len(data_bytes) // 3
            b = np.frombuffer(data_bytes[: n_samp * 3], dtype=np.uint8).reshape(n_samp, 3)
            vals = (b[:, 0].astype(np.int32)) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16)
            vals = np.where(vals >= 0x800000, vals - 0x1000000, vals)
            arr = vals.astype(np.float64) / 8388608.0
        elif bits_per_sample == 32:
            usable = (len(data_bytes) // 4) * 4
            arr = np.frombuffer(data_bytes[:usable], dtype="<i4").astype(np.float64) / 2147483648.0
        else:
            raise RuntimeError(f"Unsupported PCM bit depth {bits_per_sample} in {wav_path}")
    elif fmt_tag == 3:  # IEEE Float
        if bits_per_sample == 32:
            usable = (len(data_bytes) // 4) * 4
            arr = np.frombuffer(data_bytes[:usable], dtype="<f4").astype(np.float64)
        elif bits_per_sample == 64:
            usable = (len(data_bytes) // 8) * 8
            arr = np.frombuffer(data_bytes[:usable], dtype="<f8").astype(np.float64)
        else:
            raise RuntimeError(f"Unsupported float bit depth {bits_per_sample} in {wav_path}")
    else:
        raise RuntimeError(f"Unsupported WAV format tag 0x{fmt_tag:04x} in {wav_path}")

    n_frames = len(arr) // channels
    if n_frames == 0:
        return int(sample_rate), np.zeros(0, dtype=np.float64)
    arr = arr[: n_frames * channels].reshape(n_frames, channels)
    mono = arr[:, 0] if channels == 1 else np.mean(arr, axis=1)
    return int(sample_rate), mono


def resample_audio(samples: np.ndarray, in_sr: int, out_sr: int) -> np.ndarray:
    """Fast vectorized chunked anti-aliased Kaiser-windowed sinc resampler (pure NumPy)."""
    if samples.size == 0 or in_sr == out_sr:
        return samples.astype(np.float64, copy=False)

    ratio = out_sr / float(in_sr)
    out_len = max(1, int(round(samples.size * ratio)))
    # Anti-alias low-pass cutoff strictly below Nyquist when downsampling
    cutoff = 0.92 * min(1.0, ratio)
    half_width = 16  # 32-tap windowed sinc kernel
    taps = np.arange(-half_width + 1, half_width + 1, dtype=np.int64)
    taps_f = taps.astype(np.float64)
    beta = 6.0
    i0_beta = float(np.i0(beta))

    # Polyphase lookup table (256 fractional phases) avoids calling np.i0/np.sinc per sample (20x faster!)
    n_phases = 256
    frac_grid = (np.arange(n_phases, dtype=np.float64) / float(n_phases))[:, None]
    dist_lut = taps_f[None, :] - frac_grid
    u_lut = dist_lut / float(half_width)
    valid_win = np.abs(u_lut) < 1.0
    win_lut = np.zeros_like(u_lut)
    win_lut[valid_win] = np.i0(beta * np.sqrt(1.0 - u_lut[valid_win] * u_lut[valid_win])) / i0_beta
    lut = cutoff * np.sinc(cutoff * dist_lut) * win_lut
    lut_sum = np.sum(lut, axis=1, keepdims=True)
    lut /= np.where(np.abs(lut_sum) > 1e-12, lut_sum, 1.0)

    src = samples.astype(np.float64, copy=False)
    # Pad edges with zeros so indexing needs no per-sample boundary mask
    padded = np.pad(src, (half_width, half_width + 2), mode="constant")
    pad_off = half_width

    out = np.empty(out_len, dtype=np.float64)
    step = in_sr / float(out_sr)
    chunk_sz = 32768

    for start in range(0, out_len, chunk_sz):
        end = min(out_len, start + chunk_sz)
        pos = np.arange(start, end, dtype=np.float64) * step
        center = np.floor(pos).astype(np.int64)
        phase = np.minimum(n_phases - 1, np.floor((pos - center) * n_phases).astype(np.int64))
        idx = (center + pad_off)[:, None] + taps[None, :]
        out[start:end] = np.sum(padded[idx] * lut[phase], axis=1)

    return out


def resolve_soundwave(uasset_path: Path, content_root: Path) -> Path:
    pkg = UEPackage(uasset_path)
    if any(pkg.export_class_name(e) == "SoundWave" for e in pkg.exports):
        return uasset_path
    for imp in pkg.imports:
        if imp["class_name"] == "SoundWave":
            gp = pkg.resolve_index(imp["outer_index"])
            if gp.startswith("/Game/"):
                cand = content_root / (gp[6:] + ".uasset")
                if cand.exists():
                    return cand
    raise RuntimeError(f"No SoundWave found in {uasset_path}")


def decode_abeu_to_wav(
    uasset_path: Path,
    wav_path: Path,
    content_root: Path = CONTENT_ROOT,
    bin_dir: Path | None = None,
) -> tuple[int, int, int]:
    """Reconstruct UE5 ABEU/UEBA stream and decode via vgmstream-cli to WAV."""
    vgmstream_bin = find_vgmstream(bin_dir)

    sw_path = resolve_soundwave(uasset_path, content_root)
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
    payload = pkg.ubulk_bytes[:payload_sz]
    if payload[:2] != b"\x99\x99":
        raise RuntimeError(f"Unexpected ABEU payload frame sync {payload[:4].hex()} in {sw_path.name}")

    wav_path.parent.mkdir(parents=True, exist_ok=True)
    ueba_path = wav_path.with_suffix(".ueba")
    ueba_path.write_bytes(hdr_and_seek + payload)

    env = os.environ.copy()
    vbin_dir = str(vgmstream_bin.resolve().parent)
    env["PATH"] = vbin_dir + os.pathsep + env.get("PATH", "")

    p = subprocess.run(
        [str(vgmstream_bin.resolve()), "-i", "-o", str(wav_path.resolve()), str(ueba_path.resolve())],
        cwd=vbin_dir,
        env=env,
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
    content_root: Path = CONTENT_ROOT,
    tmp_audio_dir: Path = TMP_AUDIO,
    out_audio_dir: Path = ROMFS_AUDIO,
    bin_dir: Path | None = None,
) -> tuple[int, dict]:
    tmp_audio_dir.mkdir(parents=True, exist_ok=True)
    out_audio_dir.mkdir(parents=True, exist_ok=True)
    wav_path = tmp_audio_dir / f"{out_name}.wav"
    pcm_path = tmp_audio_dir / f"{out_name}.pcm"
    out_path = out_audio_dir / f"{out_name}.p3adpcm"
    enc_bin = find_dspadpcm_enc(bin_dir)

    decode_abeu_to_wav(uasset_path, wav_path, content_root=content_root, bin_dir=bin_dir)
    in_sr, mono = read_wav_mono_f64(wav_path)
    if max_sec is not None:
        max_in = int(round(max_sec * in_sr))
        if mono.size > max_in:
            mono = mono[:max_in]

    samples = resample_audio(mono, in_sr, sample_rate)
    if samples.size == 0 or not np.all(np.isfinite(samples)):
        raise RuntimeError(f"{out_name}: empty or non-finite samples after resample")

    peak = float(np.max(np.abs(samples)))
    if peak > PEAK_CEIL:
        samples *= PEAK_CEIL / peak
        peak = PEAK_CEIL

    rms_i16 = float(np.sqrt(np.mean((samples * 32767.0) ** 2)))
    if not is_bgm and 10.0 < rms_i16 < 600.0 and peak > 1e-6:
        gain = min(1200.0 / rms_i16, PEAK_CEIL / peak)
        samples *= gain

    pcm_s16 = np.clip(np.round(samples * 32767.0), -32768, 32767).astype("<i2")
    pcm_path.write_bytes(pcm_s16.tobytes())

    subprocess.run([str(enc_bin.resolve()), str(sample_rate), str(pcm_path.resolve()), str(out_path.resolve()), "0"], check=True)
    stats = check_audio_quality(out_name, pcm_s16, out_path, is_bgm=is_bgm)
    sz = out_path.stat().st_size
    print(
        f"Compiled {out_path.name:28s}: {sz / 1024:7.1f} KB | sr={sample_rate:5d} "
        f"| n={stats['samples']:7d} | rms={stats['rms']:7.1f} | clip={stats['clip_pct']:.3f}% "
        f"| SNR={stats['snr_db']:5.2f} dB (4b={stats['snr_4bit_ideal']:4.1f}, g={stats['lpc_gain_db']:4.1f})"
    )
    return sz, stats


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = BUILD_DIR,
    out_dir: Path = BUILD_DIR / "romfs",
    bin_dir: Path | None = None,
    only_missing: bool = False,
    bgm_only: bool = False,
    sfx_only: bool = False,
) -> dict:
    tmp_audio_dir = Path(work_dir) / "tmp_audio"
    out_audio_dir = Path(out_dir) / "audio"
    bdir = Path(bin_dir) if bin_dir is not None else BIN_DIR

    total_bgm = 0
    total_sfx = 0
    errors = []
    bgm_snrs = []
    sfx_tonal_snrs = []
    sfx_noise_snrs = []

    if not sfx_only:
        for out_name, cue_rel in BGM_CATALOG:
            out_path = out_audio_dir / f"{out_name}.p3adpcm"
            if only_missing and out_path.exists() and out_path.stat().st_size > 1000:
                total_bgm += out_path.stat().st_size
                continue
            sw = Path(content_root) / cue_rel
            try:
                sz, st = convert_soundwave(
                    sw, out_name, sample_rate=22050, is_bgm=True,
                    content_root=Path(content_root), tmp_audio_dir=tmp_audio_dir,
                    out_audio_dir=out_audio_dir, bin_dir=bdir,
                )
                total_bgm += sz
                bgm_snrs.append(st["snr_db"])
            except Exception as exc:
                errors.append((out_name, str(exc)))
                print(f"ERROR BGM {out_name}: {exc}", file=sys.stderr)

    if not bgm_only:
        for out_name, cue_rel, sr in SFX_CATALOG:
            out_path = out_audio_dir / f"{out_name}.p3adpcm"
            if only_missing and out_path.exists() and out_path.stat().st_size > 64:
                total_sfx += out_path.stat().st_size
                continue
            sw = Path(content_root) / cue_rel
            try:
                sz, st = convert_soundwave(
                    sw, out_name, sample_rate=sr, max_sec=6.0, is_bgm=False,
                    content_root=Path(content_root), tmp_audio_dir=tmp_audio_dir,
                    out_audio_dir=out_audio_dir, bin_dir=bdir,
                )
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
        f"Audio summary: BGM={len(BGM_CATALOG)} ({total_bgm / 1048576:.2f} MB, {fmt_stats(bgm_snrs)}) | "
        f"SFX={len(SFX_CATALOG)} ({total_sfx / 1048576:.2f} MB, {fmt_stats(all_sfx)}; "
        f"tonal: {fmt_stats(sfx_tonal_snrs)}; broadband: {fmt_stats(sfx_noise_snrs)}) | errors={len(errors)}"
    )
    if errors:
        raise RuntimeError(f"Audio conversion had {len(errors)} error(s): {errors[0]}")
    return {"bgm_bytes": total_bgm, "sfx_bytes": total_sfx, "bgm_snrs": bgm_snrs, "sfx_snrs": all_sfx}


def main():
    ap = argparse.ArgumentParser(description="Convert all 11 BGM + 75 SFX UE5 SoundWaves to .p3adpcm")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--only-missing", action="store_true")
    ap.add_argument("--bgm-only", action="store_true")
    ap.add_argument("--sfx-only", action="store_true")
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=BUILD_DIR)
    ap.add_argument("--out-dir", type=Path, default=BUILD_DIR / "romfs")
    ap.add_argument("--bin-dir", type=Path, default=BIN_DIR)
    args = ap.parse_args()

    try:
        run(
            content_root=args.content_root,
            work_dir=args.work_dir,
            out_dir=args.out_dir,
            bin_dir=args.bin_dir,
            only_missing=args.only_missing,
            bgm_only=args.bgm_only,
            sfx_only=args.sfx_only,
        )
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
