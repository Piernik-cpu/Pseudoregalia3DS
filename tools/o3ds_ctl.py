#!/usr/bin/env python3
"""Real-hardware control, screenshot, and real-time log streaming CLI for Pseudoregalia3DS on o3DS + Luma3DS."""

from __future__ import annotations

import argparse
import ftplib
import functools
import http.server
import json
import os
import select
import socket
import struct
import subprocess
import sys
import termios
import threading
import time
import tty
from pathlib import Path
from typing import Any, Callable

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_HOST = os.environ.get("O3DS_HOST", "")
LUMA_INPUT_PORT = 4950
APP_REMOTE_PORT = 5678
FBI_PORT = 5000
FTP_PORT = 5000

BTN_BITS: dict[str, int] = {
    "A":      1 << 0,
    "B":      1 << 1,
    "SELECT": 1 << 2,
    "START":  1 << 3,
    "DRIGHT": 1 << 4,
    "DLEFT":  1 << 5,
    "DUP":    1 << 6,
    "DDOWN":  1 << 7,
    "R":      1 << 8,
    "L":      1 << 9,
    "X":      1 << 10,
    "Y":      1 << 11,
}

# Luma3DS InputRedirection neutral constants
LUMA_HID_NEUTRAL = 0x00000FFF
LUMA_TOUCH_RELEASED = 0x02000000
LUMA_CPAD_NEUTRAL = 0x007FF7FF
LUMA_CPP_NEUTRAL = 0x80800081
LUMA_IFACE_NONE = 0x00000000
LUMA_IFACE_HOME = 1 << 0
LUMA_IFACE_POWER = 1 << 1
LUMA_IFACE_POWER_LONG = 1 << 2

CPAD_BOUND = 0x5D0  # 1488
TOP_BYTES = 240 * 400 * 2
BOT_BYTES = 240 * 320 * 2


def parse_buttons(spec: str | int | list[str]) -> int:
    if isinstance(spec, int):
        return spec & 0x0FFF
    if isinstance(spec, list):
        mask = 0
        for item in spec:
            mask |= parse_buttons(item)
        return mask
    s = spec.strip().upper()
    if not s or s == "NONE":
        return 0
    if s.startswith("0X"):
        return int(s, 16) & 0x0FFF
    mask = 0
    for part in s.replace(",", "+").split("+"):
        p = part.strip()
        if not p:
            continue
        if p not in BTN_BITS:
            raise ValueError(f"Unknown 3DS button '{p}'. Valid: {', '.join(BTN_BITS)}")
        mask |= BTN_BITS[p]
    return mask


def encode_luma_packet(
    buttons: int = 0,
    cpad_x: float = 0.0,
    cpad_y: float = 0.0,
    touch: tuple[int, int] | None = None,
    iface_buttons: int = 0,
) -> bytes:
    """Encode a 20-byte Luma3DS Rosalina InputRedirection UDP packet."""
    hid_pad = LUMA_HID_NEUTRAL ^ (buttons & 0x0FFF)

    if touch is None:
        touch_state = LUMA_TOUCH_RELEASED
    else:
        px = max(0, min(319, int(touch[0])))
        py = max(0, min(239, int(touch[1])))
        tx = int(round((px / 319.0) * 4095.0)) & 0xFFF
        ty = int(round((py / 239.0) * 4095.0)) & 0xFFF
        touch_state = tx | (ty << 12) | 0x01000000

    cx = max(-1.0, min(1.0, float(cpad_x)))
    cy = max(-1.0, min(1.0, float(cpad_y)))
    if cx == 0.0 and cy == 0.0:
        cpad_state = LUMA_CPAD_NEUTRAL
    else:
        raw_x = (int(round(cx * CPAD_BOUND)) + 0x800) & 0xFFF
        raw_y = (int(round(cy * CPAD_BOUND)) + 0x800) & 0xFFF
        cpad_state = raw_x | (raw_y << 12)

    return struct.pack(
        "<IIIII",
        hid_pad,
        touch_state,
        cpad_state,
        LUMA_CPP_NEUTRAL,
        iface_buttons & 0xFFFFFFFF,
    )


class LumaInputClient:
    """UDP client for Luma3DS Rosalina InputRedirection (port 4950)."""

    def __init__(self, host: str, port: int | None = None):
        self.host = host
        self.port = LUMA_INPUT_PORT if port is None else port
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def close(self) -> None:
        self.sock.close()

    def send_state(
        self,
        buttons: int = 0,
        cpad_x: float = 0.0,
        cpad_y: float = 0.0,
        touch: tuple[int, int] | None = None,
        iface_buttons: int = 0,
    ) -> None:
        pkt = encode_luma_packet(buttons, cpad_x, cpad_y, touch, iface_buttons)
        self.sock.sendto(pkt, (self.host, self.port))

    def release(self) -> None:
        self.send_state(0, 0.0, 0.0, None, 0)

    def hold(
        self,
        duration: float,
        buttons: int = 0,
        cpad_x: float = 0.0,
        cpad_y: float = 0.0,
        touch: tuple[int, int] | None = None,
        iface_buttons: int = 0,
        release_after: bool = True,
    ) -> None:
        end_t = time.monotonic() + max(0.0, duration)
        try:
            while True:
                self.send_state(buttons, cpad_x, cpad_y, touch, iface_buttons)
                rem = end_t - time.monotonic()
                if rem <= 0:
                    break
                time.sleep(min(1.0 / 30.0, rem))
        finally:
            if release_after:
                self.release()

    def tap(self, buttons: int, hold_sec: float = 0.14, wait_sec: float = 0.10) -> None:
        self.hold(hold_sec, buttons=buttons, release_after=True)
        if wait_sec > 0:
            time.sleep(wait_sec)

    def drag(
        self,
        x0: int,
        y0: int,
        x1: int,
        y1: int,
        duration: float = 0.4,
        steps: int = 20,
    ) -> None:
        steps = max(2, steps)
        dt = max(0.01, duration / steps)
        try:
            for i in range(steps + 1):
                t = i / steps
                px = int(round(x0 + (x1 - x0) * t))
                py = int(round(y0 + (y1 - y0) * t))
                self.send_state(touch=(px, py))
                time.sleep(dt)
        finally:
            self.release()


def decode_rgb565_framebuffer(raw: bytes, landscape_width: int) -> Image.Image:
    """Decode raw 3DS sideways (240 x landscape_width) RGB565 framebuffer into upright RGB Image."""
    expected = 240 * landscape_width * 2
    if len(raw) != expected:
        raise ValueError(f"Expected {expected} bytes for 240x{landscape_width} RGB565, got {len(raw)}")
    return Image.frombytes("RGB", (240, landscape_width), raw, "raw", "BGR;16").transpose(
        Image.Transpose.ROTATE_90
    )


def lz4_decompress_block(src: bytes, expected_len: int) -> bytes:
    """Decompress a standard LZ4 raw block (no frame header) into exactly expected_len bytes."""
    out = bytearray(expected_len)
    sp = 0
    dp = 0
    n = len(src)
    while sp < n:
        token = src[sp]
        sp += 1
        lit_len = token >> 4
        if lit_len == 15:
            while sp < n:
                b = src[sp]
                sp += 1
                lit_len += b
                if b != 255:
                    break
        if sp + lit_len > n or dp + lit_len > expected_len:
            raise ValueError(f"LZ4 literal overflow (sp={sp} lit={lit_len} n={n} dp={dp} exp={expected_len})")
        out[dp : dp + lit_len] = src[sp : sp + lit_len]
        sp += lit_len
        dp += lit_len
        if sp >= n:
            break
        if sp + 2 > n:
            raise ValueError("LZ4 truncated match offset")
        offset = src[sp] | (src[sp + 1] << 8)
        sp += 2
        if offset == 0 or offset > dp:
            raise ValueError(f"LZ4 invalid match offset={offset} at dp={dp}")
        match_len = (token & 0x0F) + 4
        if (token & 0x0F) == 15:
            while sp < n:
                b = src[sp]
                sp += 1
                match_len += b
                if b != 255:
                    break
        if dp + match_len > expected_len:
            raise ValueError(f"LZ4 match overflow (dp={dp} match={match_len} exp={expected_len})")
        if offset >= match_len:
            out[dp : dp + match_len] = out[dp - offset : dp - offset + match_len]
        else:
            # Overlapping RLE-style copy
            for i in range(match_len):
                out[dp + i] = out[dp - offset + i]
        dp += match_len
    if dp != expected_len:
        raise ValueError(f"LZ4 output length mismatch: got {dp}, expected {expected_len}")
    return bytes(out)


def compose_3ds_screenshot(
    top_left: Image.Image | None,
    bottom: Image.Image | None,
    top_right: Image.Image | None = None,
) -> Image.Image:
    """Compose top-left, bottom, and optional top-right images into a clean PNG canvas."""
    bg = (10, 7, 18)
    if top_right is not None and top_left is not None:
        if bottom is not None:
            canvas = Image.new("RGB", (800, 480), bg)
            canvas.paste(top_left, (0, 0))
            canvas.paste(top_right, (400, 0))
            canvas.paste(bottom, (240, 240))
        else:
            canvas = Image.new("RGB", (800, 240), bg)
            canvas.paste(top_left, (0, 0))
            canvas.paste(top_right, (400, 0))
        return canvas
    if top_left is not None and bottom is not None:
        canvas = Image.new("RGB", (400, 480), bg)
        canvas.paste(top_left, (0, 0))
        canvas.paste(bottom, (40, 240))
        return canvas
    if top_left is not None:
        return top_left
    if bottom is not None:
        return bottom
    raise ValueError("No screen planes in screenshot payload")


class O3dsRemoteClient:
    """TCP client for in-app O3dsRemote server (port 5678)."""

    def __init__(self, host: str, port: int | None = None, timeout: float = 5.0):
        self.host = host
        self.port = APP_REMOTE_PORT if port is None else port
        self.timeout = timeout
        self.sock: socket.socket | None = None
        self._rx = bytearray()
        self._rec_prev_top: np.ndarray | None = None
        self._rec_prev_bot: np.ndarray | None = None
        self._rec_prev_topr: np.ndarray | None = None

    def connect(self) -> "O3dsRemoteClient":
        s = socket.create_connection((self.host, self.port), timeout=self.timeout)
        s.settimeout(self.timeout)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock = s
        self._rx.clear()
        return self

    def close(self) -> None:
        if self.sock is not None:
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None

    def __enter__(self) -> "O3dsRemoteClient":
        return self.connect()

    def __exit__(self, *_: Any) -> None:
        self.close()

    def _readline(self) -> str:
        assert self.sock is not None
        while True:
            nl = self._rx.find(b"\n")
            if nl >= 0:
                line = bytes(self._rx[:nl]).decode("utf-8", errors="replace").rstrip("\r")
                del self._rx[: nl + 1]
                return line
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("Connection closed by 3DS")
            self._rx.extend(chunk)

    def _readexact(self, n: int) -> bytes:
        assert self.sock is not None
        while len(self._rx) < n:
            chunk = self.sock.recv(max(4096, n - len(self._rx)))
            if not chunk:
                raise ConnectionError("Connection closed by 3DS during binary read")
            self._rx.extend(chunk)
        out = bytes(self._rx[:n])
        del self._rx[:n]
        return out

    def _send_cmd(self, line: str) -> str:
        assert self.sock is not None
        self.sock.sendall((line.rstrip("\n") + "\n").encode("ascii"))
        resp = self._readline()
        if resp.startswith("ERR "):
            raise RuntimeError(f"3DS error for '{line}': {resp}")
        return resp

    def ping(self) -> tuple[int, int]:
        resp = self._send_cmd("PING")
        parts = resp.split()
        return int(parts[2]), int(parts[3])

    def status(self) -> dict[str, Any]:
        resp = self._send_cmd("STATUS")
        parts = resp.split()
        if len(parts) < 3 or parts[1] != "JSON":
            raise RuntimeError(f"Unexpected STATUS response: {resp}")
        n = int(parts[2])
        raw = self._readexact(n).decode("utf-8", errors="replace")
        return json.loads(raw)

    def shot(self, screen: str = "both") -> dict[str, Any]:
        resp = self._send_cmd(f"SHOT {screen}")
        parts = resp.split()
        if len(parts) < 3 or parts[1] != "SHOT":
            raise RuntimeError(f"Unexpected SHOT response: {resp}")
        total = int(parts[2])
        payload = self._readexact(total)
        if len(payload) < 36 or payload[:4] != b"P3SC":
            raise RuntimeError("Invalid P3SC screenshot header")
        magic, ver, flags, frame_idx, rel_ms, zone_idx, app_state, room_id, slider_x100, fps_x10, top_sz, bot_sz, topr_sz = struct.unpack(
            "<4sHHIIBBhHHIII", payload[:36]
        )
        off = 36
        top_img = None
        bot_img = None
        topr_img = None
        if top_sz > 0:
            top_img = decode_rgb565_framebuffer(payload[off : off + top_sz], 400)
            off += top_sz
        if bot_sz > 0:
            bot_img = decode_rgb565_framebuffer(payload[off : off + bot_sz], 320)
            off += bot_sz
        if topr_sz > 0:
            topr_img = decode_rgb565_framebuffer(payload[off : off + topr_sz], 400)
            off += topr_sz
        return {
            "ver": ver,
            "flags": flags,
            "frame": frame_idx,
            "relMs": rel_ms,
            "zoneIdx": zone_idx,
            "appState": app_state,
            "roomId": room_id,
            "slider3d": slider_x100 / 100.0,
            "fps": fps_x10 / 10.0,
            "top": top_img,
            "bot": bot_img,
            "top_right": topr_img,
        }

    def send_input(
        self,
        buttons: int = 0,
        cpad_x: float = 0.0,
        cpad_y: float = 0.0,
        touch: tuple[int, int] | None = None,
        ttl_ms: int = 200,
    ) -> None:
        cx = max(-156, min(156, int(round(cpad_x * 156))))
        cy = max(-156, min(156, int(round(cpad_y * 156))))
        touching = 1 if touch is not None else 0
        tx = max(0, min(319, int(touch[0]))) if touch is not None else 0
        ty = max(0, min(239, int(touch[1]))) if touch is not None else 0
        self._send_cmd(f"INPUT {buttons & 0x0FFF:X} {cx} {cy} {touching} {tx} {ty} {max(0, int(ttl_ms))}")

    def warp(self, zone: str | int, start_tag: str = "") -> int:
        cmd = f"WARP {zone}" + (f" {start_tag}" if start_tag else "")
        resp = self._send_cmd(cmd)
        self._reset_rec_prev()
        return int(resp.split()[2])

    def teleport(self, x: float, y: float, z: float, yaw: float | None = None) -> None:
        cmd = f"TELEPORT {x:.3f} {y:.3f} {z:.3f}" + (f" {yaw:.4f}" if yaw is not None else "")
        self._send_cmd(cmd)
        self._reset_rec_prev()

    def set_prog(
        self,
        abilities: int,
        hp: int | None = None,
        max_hp: int | None = None,
        outfits_mask: int | None = None,
    ) -> None:
        cmd = f"SET_PROG {abilities:X}"
        if hp is not None:
            cmd += f" {hp}"
            if max_hp is not None:
                cmd += f" {max_hp}"
                if outfits_mask is not None:
                    cmd += f" {outfits_mask:X}"
        self._send_cmd(cmd)
        self._reset_rec_prev()

    def bottom_mode(self, mode: int) -> None:
        self._send_cmd(f"BOTTOM_MODE {mode}")
        self._reset_rec_prev()

    def return_title(self) -> None:
        self._send_cmd("TITLE")
        self._reset_rec_prev()

    def set_outfit(self, outfit_idx: int, pants: bool = False) -> None:
        self._send_cmd(f"OUTFIT {int(outfit_idx)} {1 if pants else 0}")
        self._reset_rec_prev()

    def _reset_rec_prev(self) -> None:
        self._rec_prev_top = None
        self._rec_prev_bot = None
        self._rec_prev_topr = None

    def _decode_rec_plane(
        self,
        comp: bytes,
        expected_len: int,
        landscape_width: int,
        is_delta: bool,
        is_raw: bool,
        prev_arr: np.ndarray | None,
    ) -> tuple[Image.Image, np.ndarray]:
        if is_raw:
            if len(comp) != expected_len:
                raise RuntimeError(f"REC raw plane length mismatch: {len(comp)} != {expected_len}")
            buf = np.frombuffer(comp, dtype=np.uint8).copy()
        else:
            dec = lz4_decompress_block(comp, expected_len)
            arr = np.frombuffer(dec, dtype=np.uint8)
            if is_delta:
                if prev_arr is None:
                    raise RuntimeError("REC delta frame received without reference keyframe")
                buf = np.bitwise_xor(arr, prev_arr)
            else:
                buf = arr.copy()
        img = decode_rgb565_framebuffer(buf.tobytes(), landscape_width)
        return img, buf

    def rec_start(self, fps: int = 30, mask: int = 3) -> tuple[int, int]:
        resp = self._send_cmd(f"REC_START {int(fps)} {int(mask)}")
        parts = resp.split()
        if len(parts) < 4 or parts[1] != "REC_START":
            raise RuntimeError(f"Unexpected REC_START response: {resp}")
        self._reset_rec_prev()
        # Flush any stale REC_START carryover line buffered by older firmware builds,
        # synchronizing cleanly on OK PONG (works on both current and fixed builds).
        assert self.sock is not None
        self.sock.sendall(b"\nPING\n")
        for _ in range(4):
            ln = self._readline()
            if ln.startswith("OK PONG"):
                break
            if ln == "ERR UNKNOWN_CMD":
                continue
            raise RuntimeError(f"Unexpected REC_START sync reply: {ln}")
        else:
            raise RuntimeError("Timed out waiting for OK PONG after REC_START")
        return int(parts[2]), int(parts[3])

    def rec_step(
        self,
        count: int,
        buttons: int = 0,
        cpad_x: float = 0.0,
        cpad_y: float = 0.0,
        touch: tuple[int, int] | None = None,
        mask: int | None = None,
        keyframe: bool = False,
    ) -> list[dict[str, Any]]:
        assert self.sock is not None
        cx = max(-156, min(156, int(round(cpad_x * 156))))
        cy = max(-156, min(156, int(round(cpad_y * 156))))
        touching = 1 if touch is not None else 0
        tx = max(0, min(319, int(touch[0]))) if touch is not None else 0
        ty = max(0, min(239, int(touch[1]))) if touch is not None else 0
        ov = -1 if mask is None else int(mask)
        kf = 1 if keyframe else 0
        cmd = f"STEP {int(count)} {buttons & 0x0FFF:X} {cx} {cy} {touching} {tx} {ty} {ov} {kf}\n"
        self.sock.sendall(cmd.encode("ascii"))

        frames: list[dict[str, Any]] = []
        for _ in range(int(count)):
            hdr = self._readexact(40)
            if hdr[:4] != b"P3VF":
                raise RuntimeError(f"Invalid P3VF frame magic: {hdr[:4]!r}")
            (
                _magic,
                ver,
                flags,
                frame_idx,
                seq,
                zone_idx,
                app_state,
                room_id,
                slider_x100,
                fps_x10,
                sfx_mask,
                top_sz,
                bot_sz,
                topr_sz,
            ) = struct.unpack("<4sHHIIBBhHHIIII", hdr)
            top_img = None
            bot_img = None
            topr_img = None
            if top_sz > 0:
                raw = self._readexact(top_sz)
                top_img, self._rec_prev_top = self._decode_rec_plane(
                    raw,
                    TOP_BYTES,
                    400,
                    bool(flags & 0x08),
                    bool(flags & 0x20),
                    self._rec_prev_top,
                )
            if bot_sz > 0:
                raw = self._readexact(bot_sz)
                bot_img, self._rec_prev_bot = self._decode_rec_plane(
                    raw,
                    BOT_BYTES,
                    320,
                    bool(flags & 0x10),
                    bool(flags & 0x40),
                    self._rec_prev_bot,
                )
            if topr_sz > 0:
                raw = self._readexact(topr_sz)
                topr_img, self._rec_prev_topr = self._decode_rec_plane(
                    raw,
                    TOP_BYTES,
                    400,
                    False,
                    bool(flags & 0x80),
                    self._rec_prev_topr,
                )
            frames.append({
                "ver": ver,
                "flags": flags,
                "frame": frame_idx,
                "seq": seq,
                "zoneIdx": zone_idx,
                "appState": app_state,
                "roomId": room_id,
                "slider3d": slider_x100 / 100.0,
                "fps": fps_x10 / 10.0,
                "sfxMask": sfx_mask,
                "compBytes": 40 + top_sz + bot_sz + topr_sz,
                "top": top_img,
                "bot": bot_img,
                "top_right": topr_img,
            })
        return frames

    def rec_end(self) -> None:
        resp = self._send_cmd("REC_END")
        if not resp.startswith("OK REC_END"):
            raise RuntimeError(f"Unexpected REC_END response: {resp}")
        self._reset_rec_prev()

    def flush(self) -> None:
        self._send_cmd("FLUSH")

    def quit(self) -> None:
        self._send_cmd("QUIT")

    def start_stream(self, mode: str = "both", replay: bool = True) -> str:
        resp = self._send_cmd(f"STREAM {mode} replay={1 if replay else 0}")
        parts = resp.split()
        return parts[3] if len(parts) >= 4 else "session"

    def read_stream_chunk(self) -> tuple[str, bytes]:
        hdr = self._readexact(8)
        tag = hdr[:4].decode("ascii", errors="replace")
        (length,) = struct.unpack("<I", hdr[4:8])
        payload = self._readexact(length) if length > 0 else b""
        return tag, payload


class InputDriver:
    """Unified input driver supporting Luma InputRedirection (UDP 4950) or in-app TCP 5678."""

    def __init__(self, host: str, backend: str = "luma"):
        self.host = host
        self.backend = backend
        self._luma = LumaInputClient(host) if backend == "luma" else None
        self._app: O3dsRemoteClient | None = None
        if backend == "app":
            self._app = O3dsRemoteClient(host).connect()

    def close(self) -> None:
        if self._luma is not None:
            self._luma.close()
        if self._app is not None:
            self._app.close()

    def __enter__(self) -> "InputDriver":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def release(self) -> None:
        if self._luma is not None:
            self._luma.release()
        elif self._app is not None:
            self._app.send_input(0, 0.0, 0.0, None, 0)

    def hold(
        self,
        duration: float,
        buttons: int = 0,
        cpad_x: float = 0.0,
        cpad_y: float = 0.0,
        touch: tuple[int, int] | None = None,
        release_after: bool = True,
    ) -> None:
        if self._luma is not None:
            self._luma.hold(duration, buttons, cpad_x, cpad_y, touch, 0, release_after)
            return
        assert self._app is not None
        ttl_ms = max(100, min(5000, int(round(duration * 1000)) + 150))
        end_t = time.monotonic() + max(0.0, duration)
        try:
            while True:
                self._app.send_input(buttons, cpad_x, cpad_y, touch, ttl_ms)
                rem = end_t - time.monotonic()
                if rem <= 0:
                    break
                time.sleep(min(1.0, rem))
        finally:
            if release_after:
                self.release()

    def tap(self, buttons: int, hold_sec: float = 0.14, wait_sec: float = 0.12) -> None:
        self.hold(hold_sec, buttons=buttons, release_after=True)
        if wait_sec > 0:
            time.sleep(wait_sec)

    def drag(self, x0: int, y0: int, x1: int, y1: int, duration: float = 0.4, steps: int = 20) -> None:
        if self._luma is not None:
            self._luma.drag(x0, y0, x1, y1, duration, steps)
            return
        assert self._app is not None
        steps = max(2, steps)
        dt = max(0.01, duration / steps)
        try:
            for i in range(steps + 1):
                t = i / steps
                px = int(round(x0 + (x1 - x0) * t))
                py = int(round(y0 + (y1 - y0) * t))
                self._app.send_input(0, 0.0, 0.0, (px, py), 300)
                time.sleep(dt)
        finally:
            self.release()


def colorize_event_line(line: str, use_color: bool = True) -> str:
    if not use_color:
        return line
    if any(k in line for k in ("PANIC", "EXCEPTION", "ABORT", "ASSET_ERR", "FAIL")):
        return f"\033[1;31m{line}\033[0m"
    if "WARN " in line or "HITCH " in line:
        return f"\033[33m{line}\033[0m"
    if "ZONE_LOAD" in line or "STATE " in line or "BOSS_" in line:
        return f"\033[36m{line}\033[0m"
    if "STAT " in line:
        return f"\033[32m{line}\033[0m"
    return line


def stream_logs_loop(
    host: str,
    mode: str = "both",
    save_dir: Path | None = None,
    replay: bool = True,
    reconnect: bool = False,
    quiet: bool = False,
    stop_event: threading.Event | None = None,
    on_session: Callable[[Path, Path], None] | None = None,
) -> list[tuple[Path, Path]]:
    """Connect to O3dsRemote STREAM, write events/frames locally, and optionally print events."""
    sessions: list[tuple[Path, Path]] = []
    use_color = sys.stdout.isatty()
    if save_dir is not None:
        save_dir.mkdir(parents=True, exist_ok=True)

    while stop_event is None or not stop_event.is_set():
        ev_fh = None
        fr_fh = None
        ev_buf = ""
        try:
            with O3dsRemoteClient(host, APP_REMOTE_PORT, timeout=6.0) as cli:
                sess = cli.start_stream(mode=mode, replay=replay)
                if not quiet:
                    print(f"[Stream] Connected to {host}:{APP_REMOTE_PORT} session={sess} mode={mode}")
                if save_dir is not None:
                    ev_path = save_dir / f"{sess}_events.log"
                    fr_path = save_dir / f"{sess}_frames.csv"
                    ev_fh = ev_path.open("ab")
                    fr_fh = fr_path.open("ab")
                    sessions.append((ev_path, fr_path))
                    if on_session is not None:
                        on_session(ev_path, fr_path)

                while stop_event is None or not stop_event.is_set():
                    try:
                        tag, payload = cli.read_stream_chunk()
                    except socket.timeout:
                        continue
                    if tag == "EVNT":
                        if ev_fh is not None:
                            ev_fh.write(payload)
                            ev_fh.flush()
                        if not quiet:
                            ev_buf += payload.decode("utf-8", errors="replace")
                            while "\n" in ev_buf:
                                ln, ev_buf = ev_buf.split("\n", 1)
                                print(colorize_event_line(ln, use_color))
                    elif tag == "FRAM":
                        if fr_fh is not None:
                            fr_fh.write(payload)
                            fr_fh.flush()
                    elif tag == "PING":
                        pass
        except (OSError, ConnectionError, RuntimeError) as e:
            if stop_event is not None and stop_event.is_set():
                break
            if not reconnect:
                if not quiet:
                    print(f"[Stream] Disconnected: {e}", file=sys.stderr)
                break
            if not quiet:
                print(f"[Stream] Waiting to reconnect ({e})...", file=sys.stderr)
            time.sleep(1.0)
        finally:
            if ev_fh is not None:
                ev_fh.close()
            if fr_fh is not None:
                fr_fh.close()
        if not reconnect:
            break
    return sessions


def save_shot_outputs(shot: dict[str, Any], screen: str, out_path: Path, split: bool) -> list[Path]:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    saved: list[Path] = []
    if split:
        stem = out_path.with_suffix("")
        if shot["top"] is not None:
            p = Path(f"{stem}_top.png")
            shot["top"].save(p)
            saved.append(p)
        if shot["bot"] is not None:
            p = Path(f"{stem}_bot.png")
            shot["bot"].save(p)
            saved.append(p)
        if shot["top_right"] is not None:
            p = Path(f"{stem}_right.png")
            shot["top_right"].save(p)
            saved.append(p)
    else:
        top_r = shot["top_right"] if screen == "3d" else None
        img = compose_3ds_screenshot(shot["top"], shot["bot"], top_r)
        img.save(out_path)
        saved.append(out_path)
    return saved


def run_script_file(host: str, script_path: Path, backend: str = "luma") -> int:
    spec = json.loads(script_path.read_text())
    actions = spec.get("actions", [])
    log_dir = Path(spec["log_dir"]) if "log_dir" in spec else (ROOT / "logs/scripts" / time.strftime("%Y%m%d_%H%M%S"))
    shot_dir = Path(spec["shot_dir"]) if "shot_dir" in spec else (ROOT / "build/caps_scripts" / time.strftime("%Y%m%d_%H%M%S"))
    shot_dir.mkdir(parents=True, exist_ok=True)

    stop_ev = threading.Event()
    sessions: list[tuple[Path, Path]] = []

    def stream_worker() -> None:
        sessions.extend(
            stream_logs_loop(host, mode="both", save_dir=log_dir, replay=True, reconnect=False, quiet=True, stop_event=stop_ev)
        )

    th = threading.Thread(target=stream_worker, daemon=True)
    th.start()
    time.sleep(0.35)

    try:
        with InputDriver(host, backend=backend) as drv, O3dsRemoteClient(host) as cli:
            for idx, act in enumerate(actions):
                op = act["op"]
                if op == "wait":
                    time.sleep(float(act.get("sec", 0.5)))
                elif op == "tap":
                    drv.tap(parse_buttons(act["buttons"]), float(act.get("hold", 0.14)), float(act.get("wait", 0.12)))
                elif op == "hold":
                    drv.hold(
                        float(act.get("sec", 0.5)),
                        buttons=parse_buttons(act.get("buttons", 0)),
                        cpad_x=float(act.get("cx", 0.0)),
                        cpad_y=float(act.get("cy", 0.0)),
                    )
                elif op == "touch":
                    drv.hold(float(act.get("sec", 0.15)), touch=(int(act["x"]), int(act["y"])))
                elif op == "drag":
                    drv.drag(int(act["x0"]), int(act["y0"]), int(act["x1"]), int(act["y1"]), float(act.get("sec", 0.4)))
                elif op == "warp":
                    cli.warp(act["zone"], act.get("tag", ""))
                    time.sleep(float(act.get("wait", 1.2)))
                elif op == "teleport":
                    cli.teleport(float(act["x"]), float(act["y"]), float(act["z"]), act.get("yaw"))
                    time.sleep(float(act.get("wait", 0.25)))
                elif op == "set_prog":
                    ab = int(act["abilities"], 16) if isinstance(act["abilities"], str) else int(act["abilities"])
                    cli.set_prog(ab, act.get("hp"), act.get("maxHp"), act.get("outfits"))
                elif op == "bottom":
                    cli.bottom_mode(int(act["mode"]))
                elif op == "shot":
                    screen = act.get("screen", "both")
                    fname = act.get("name", f"step_{idx:03d}.png")
                    shot = cli.shot(screen)
                    save_shot_outputs(shot, screen, shot_dir / fname, bool(act.get("split", False)))
                    print(f"[Script] Saved {shot_dir / fname} (f={shot['frame']} fps={shot['fps']:.1f})")
                elif op == "assert":
                    st = cli.status()
                    if "zoneIdx" in act and st["zoneIdx"] != int(act["zoneIdx"]):
                        raise AssertionError(f"Expected zoneIdx={act['zoneIdx']}, got {st['zoneIdx']}")
                    if "minX" in act and st["pos"][0] < float(act["minX"]):
                        raise AssertionError(f"Expected pos.x >= {act['minX']}, got {st['pos'][0]}")
                    if "maxX" in act and st["pos"][0] > float(act["maxX"]):
                        raise AssertionError(f"Expected pos.x <= {act['maxX']}, got {st['pos'][0]}")
                    if "minY" in act and st["pos"][1] < float(act["minY"]):
                        raise AssertionError(f"Expected pos.y >= {act['minY']}, got {st['pos'][1]}")
                    if "appState" in act and st["appState"] != int(act["appState"]):
                        raise AssertionError(f"Expected appState={act['appState']}, got {st['appState']}")
                elif op == "flush":
                    cli.flush()
                else:
                    raise ValueError(f"Unknown script op: {op}")
    finally:
        stop_ev.set()
        th.join(timeout=2.0)

    if spec.get("audit", False) and sessions:
        cmd = ["python3", str(ROOT / "tools/audit_o3ds_logs.py"), "--strict-perf", str(sessions[-1][0])]
        return subprocess.run(cmd, check=False).returncode
    return 0


def deploy_cia_fbi(host: str, cia_path: Path, fbi_port: int = FBI_PORT, http_port: int = 8089) -> None:
    if not cia_path.exists():
        raise FileNotFoundError(f"Missing CIA: {cia_path}")

    # Discover local outbound IP toward the 3DS
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect((host, fbi_port))
        local_ip = probe.getsockname()[0]
    finally:
        probe.close()

    class QuietHandler(http.server.SimpleHTTPRequestHandler):
        def log_message(self, format: str, *args: Any) -> None:
            pass

    handler = functools.partial(QuietHandler, directory=str(cia_path.parent))
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", http_port), handler)
    actual_port = srv.server_port
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    try:
        url = f"http://{local_ip}:{actual_port}/{cia_path.name}\n".encode("ascii")
        print(f"[FBI] Serving {cia_path.name} on http://{local_ip}:{actual_port}/")
        print(f"[FBI] Sending URL to {host}:{fbi_port} (open FBI -> Remote Install -> Receive URLs over the network)...")
        with socket.create_connection((host, fbi_port), timeout=10.0) as s:
            s.sendall(struct.pack(">I", len(url)) + url)
            # Wait for FBI to finish downloading (it closes or sends status byte when done)
            s.settimeout(3600.0)
            while True:
                data = s.recv(1024)
                if not data:
                    break
        print("[FBI] Transfer complete.")
    finally:
        srv.shutdown()
        srv.server_close()


def ftp_connect(host: str, port: int = FTP_PORT) -> ftplib.FTP:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=15)
    ftp.login()
    ftp.set_pasv(True)
    return ftp


def ftp_pull_luma_shots(host: str, port: int, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    ftp = ftp_connect(host, port)
    try:
        entries = ftp.nlst("/luma/screenshots")
        names = sorted(os.path.basename(e.rstrip("/")) for e in entries if e.lower().endswith(".bmp"))
        pairs: dict[str, dict[str, Path]] = {}
        for name in names:
            local = out_dir / name
            with local.open("wb") as fh:
                ftp.retrbinary(f"RETR /luma/screenshots/{name}", fh.write)
            stem = name[:-4]
            if stem.endswith("_top"):
                pairs.setdefault(stem[:-4], {})["top"] = local
            elif stem.endswith("_bot"):
                pairs.setdefault(stem[:-4], {})["bot"] = local
            print(f"  Pulled {name}")
        for base, p in sorted(pairs.items()):
            if "top" in p and "bot" in p:
                top_im = Image.open(p["top"]).convert("RGB")
                bot_im = Image.open(p["bot"]).convert("RGB")
                comp = compose_3ds_screenshot(top_im, bot_im)
                comp_path = out_dir / f"{base}_combined.png"
                comp.save(comp_path)
                print(f"  Stitched {comp_path.name}")
    finally:
        ftp.quit()


def ftp_pull_dir(host: str, port: int, remote_dir: str, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    ftp = ftp_connect(host, port)
    try:
        entries = ftp.nlst(remote_dir)
        for e in sorted(entries):
            name = os.path.basename(e.rstrip("/"))
            if not name or name in (".", ".."):
                continue
            rpath = e if e.startswith("/") else f"{remote_dir}/{name}"
            lpath = out_dir / name
            try:
                with lpath.open("wb") as fh:
                    ftp.retrbinary(f"RETR {rpath}", fh.write)
                print(f"  Pulled {name} ({lpath.stat().st_size:,} B)")
            except Exception as exc:
                print(f"  Skip {rpath}: {exc}")
    finally:
        ftp.quit()


def ftp_toggle_remote(host: str, port: int, enable: bool) -> None:
    ftp = ftp_connect(host, port)
    try:
        enable_path = "/3ds/Pseudoregalia3DS/enable_remote_test"
        disable_path = "/3ds/Pseudoregalia3DS/disable_remote_test"
        if enable:
            from io import BytesIO
            try:
                ftp.delete(disable_path)
            except ftplib.error_perm:
                pass
            ftp.storbinary(f"STOR {enable_path}", BytesIO(b"1\n"))
            print("Created enable_remote_test (remote harness enabled).")
        else:
            try:
                ftp.delete(enable_path)
                print("Removed enable_remote_test (remote harness disabled).")
            except ftplib.error_perm:
                print("enable_remote_test not present (already disabled).")
    finally:
        ftp.quit()


def run_live_mode(host: str, backend: str) -> int:
    print(f"[Live] Connecting to {host} (backend={backend})...")
    print("Keys: WASD=CirclePad  Arrows=D-Pad  J=B(Jump) K=Y(Atk) L=A(Interact) U=X(Throw) Q=L E=R Enter=Start Space=Select")
    print("      P=Screenshot  F=FlushLogs  X=Quit live mode")

    stop_ev = threading.Event()
    th = threading.Thread(
        target=stream_logs_loop,
        args=(host, "events", ROOT / "logs/live", True, True, False, stop_ev),
        daemon=True,
    )
    th.start()

    fd = sys.stdin.fileno()
    old_tty = termios.tcgetattr(fd)
    try:
        tty.setcbreak(fd)
        with InputDriver(host, backend=backend) as drv:
            while True:
                r, _, _ = select.select([sys.stdin], [], [], 0.1)
                if not r:
                    continue
                ch = sys.stdin.read(1)
                if ch == "\x1b":
                    seq = sys.stdin.read(2)
                    if seq == "[A":
                        drv.tap(BTN_BITS["DUP"], 0.12, 0.0)
                    elif seq == "[B":
                        drv.tap(BTN_BITS["DDOWN"], 0.12, 0.0)
                    elif seq == "[C":
                        drv.tap(BTN_BITS["DRIGHT"], 0.12, 0.0)
                    elif seq == "[D":
                        drv.tap(BTN_BITS["DLEFT"], 0.12, 0.0)
                    continue
                c = ch.lower()
                if c == "x":
                    break
                elif c == "w":
                    drv.hold(0.18, cpad_y=1.0)
                elif c == "s":
                    drv.hold(0.18, cpad_y=-1.0)
                elif c == "a":
                    drv.hold(0.18, cpad_x=-1.0)
                elif c == "d":
                    drv.hold(0.18, cpad_x=1.0)
                elif c == "j":
                    drv.tap(BTN_BITS["B"], 0.16, 0.0)
                elif c == "k":
                    drv.tap(BTN_BITS["Y"], 0.12, 0.0)
                elif c == "l":
                    drv.tap(BTN_BITS["A"], 0.12, 0.0)
                elif c == "u":
                    drv.tap(BTN_BITS["X"], 0.12, 0.0)
                elif c == "q":
                    drv.tap(BTN_BITS["L"], 0.12, 0.0)
                elif c == "e":
                    drv.tap(BTN_BITS["R"], 0.18, 0.0)
                elif ch in ("\r", "\n"):
                    drv.tap(BTN_BITS["START"], 0.12, 0.0)
                elif ch == " ":
                    drv.tap(BTN_BITS["SELECT"], 0.12, 0.0)
                elif c == "p":
                    out = ROOT / "build/caps_o3ds_live" / f"live_{time.strftime('%Y%m%d_%H%M%S')}.png"
                    with O3dsRemoteClient(host) as cli:
                        shot = cli.shot("both")
                        save_shot_outputs(shot, "both", out, False)
                    print(f"\n[Shot] Saved {out}")
                elif c == "f":
                    with O3dsRemoteClient(host) as cli:
                        cli.flush()
                    print("\n[Flush] Requested SD log flush")
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old_tty)
        stop_ev.set()
        th.join(timeout=1.5)
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description="Pseudoregalia3DS real o3DS hardware control, screenshot & log tool.")
    ap.add_argument("--host", default=DEFAULT_HOST, help="3DS IP address (or set $O3DS_HOST)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_st = sub.add_parser("status", help="Query live telemetry snapshot from running game")
    p_st.add_argument("--json", action="store_true", help="Print raw JSON")

    p_lg = sub.add_parser("logs", help="Stream real-time O3dsLogger events/frames over TCP")
    p_lg.add_argument("--mode", choices=["events", "frames", "both"], default="both")
    p_lg.add_argument("--save-dir", default=str(ROOT / "logs/live"))
    p_lg.add_argument("--no-replay", action="store_true")
    p_lg.add_argument("--reconnect", action="store_true")
    p_lg.add_argument("--audit-on-exit", action="store_true")

    p_sh = sub.add_parser("screenshot", help="Capture tear-free RGB565 screenshot via TCP")
    p_sh.add_argument("--screen", choices=["both", "top", "bot", "3d"], default="both")
    p_sh.add_argument("--out", default="")
    p_sh.add_argument("--split", action="store_true")

    for cname in ("tap", "hold"):
        p = sub.add_parser(cname, help=f"{cname.capitalize()} 3DS button(s)")
        p.add_argument("buttons", help="Button or combo (e.g. A, START+SELECT, L+DRIGHT)")
        p.add_argument("--sec", type=float, default=0.14 if cname == "tap" else 0.5)
        p.add_argument("--wait", type=float, default=0.12)
        p.add_argument("--backend", choices=["luma", "app"], default="luma")

    p_cp = sub.add_parser("cpad", help="Hold Circle Pad vector")
    p_cp.add_argument("x", type=float, help="-1.0..1.0")
    p_cp.add_argument("y", type=float, help="-1.0..1.0")
    p_cp.add_argument("--sec", type=float, default=0.5)
    p_cp.add_argument("--buttons", default="NONE")
    p_cp.add_argument("--backend", choices=["luma", "app"], default="luma")

    p_tc = sub.add_parser("touch", help="Tap/hold bottom touchscreen (0..319, 0..239)")
    p_tc.add_argument("x", type=int)
    p_tc.add_argument("y", type=int)
    p_tc.add_argument("--sec", type=float, default=0.15)
    p_tc.add_argument("--backend", choices=["luma", "app"], default="luma")

    p_dr = sub.add_parser("drag", help="Drag bottom touchscreen")
    p_dr.add_argument("x0", type=int)
    p_dr.add_argument("y0", type=int)
    p_dr.add_argument("x1", type=int)
    p_dr.add_argument("y1", type=int)
    p_dr.add_argument("--sec", type=float, default=0.4)
    p_dr.add_argument("--backend", choices=["luma", "app"], default="luma")

    sub.add_parser("home", help="Press virtual HOME button via Luma InputRedirection")
    p_pw = sub.add_parser("power", help="Press virtual POWER button via Luma InputRedirection")
    p_pw.add_argument("--long", action="store_true")
    p_rl = sub.add_parser("release", help="Release all virtual inputs")
    p_rl.add_argument("--backend", choices=["luma", "app"], default="luma")

    p_sc = sub.add_parser("run-script", help="Run a deterministic JSON test script")
    p_sc.add_argument("script", help="Path to JSON script")
    p_sc.add_argument("--backend", choices=["luma", "app"], default="luma")

    p_lv = sub.add_parser("live", help="Interactive keyboard control + live logs")
    p_lv.add_argument("--backend", choices=["luma", "app"], default="luma")

    p_wp = sub.add_parser("warp", help="Warp to zone index or name")
    p_wp.add_argument("zone")
    p_wp.add_argument("tag", nargs="?", default="")

    p_tp = sub.add_parser("teleport", help="Teleport Sybil to (x, y, z[, yaw])")
    p_tp.add_argument("x", type=float)
    p_tp.add_argument("y", type=float)
    p_tp.add_argument("z", type=float)
    p_tp.add_argument("yaw", nargs="?", type=float, default=None)

    p_pr = sub.add_parser("prog", help="Set GameProgression abilities hex [hp] [maxHp] [outfitsHex]")
    p_pr.add_argument("abilities")
    p_pr.add_argument("hp", nargs="?", type=int, default=None)
    p_pr.add_argument("max_hp", nargs="?", type=int, default=None)
    p_pr.add_argument("outfits", nargs="?", default=None)

    p_bm = sub.add_parser("bottom", help="Set bottom screen mode (0=FullMap, 1=Split, 2=Diag)")
    p_bm.add_argument("mode", type=int, choices=[0, 1, 2])

    sub.add_parser("flush", help="Flush SD logger buffers")
    sub.add_parser("quit", help="Cleanly exit Pseudoregalia3DS")

    p_dp = sub.add_parser("deploy-cia", help="Serve and push CIA to FBI (port 5000)")
    p_dp.add_argument("--cia", default=str(ROOT / "dist/Pseudoregalia3DS.cia"))
    p_dp.add_argument("--fbi-port", type=int, default=FBI_PORT)
    p_dp.add_argument("--http-port", type=int, default=8089)

    p_fl = sub.add_parser("ftp-pull-logs", help="Pull SD logs via ftpd")
    p_fl.add_argument("--port", type=int, default=FTP_PORT)
    p_fl.add_argument("--out", default=str(ROOT / "build/o3ds_logs"))

    p_fs = sub.add_parser("ftp-pull-luma-shots", help="Pull & stitch /luma/screenshots/*.bmp via ftpd")
    p_fs.add_argument("--port", type=int, default=FTP_PORT)
    p_fs.add_argument("--out", default=str(ROOT / "build/luma_screenshots"))

    p_fd = sub.add_parser("ftp-pull-dumps", help="Pull /luma/dumps/arm11/* via ftpd")
    p_fd.add_argument("--port", type=int, default=FTP_PORT)
    p_fd.add_argument("--out", default=str(ROOT / "build/luma_dumps"))

    p_ft = sub.add_parser("ftp-toggle-remote", help="Enable/disable remote harness sentinel via ftpd")
    p_ft.add_argument("state", choices=["on", "off"])
    p_ft.add_argument("--port", type=int, default=FTP_PORT)

    return ap


def main(argv: list[str] | None = None) -> int:
    ap = build_parser()
    args = ap.parse_args(argv)
    host = args.host
    if not host:
        ap.error("3DS host IP required: pass --host <IP> or set O3DS_HOST")

    if args.cmd == "status":
        with O3dsRemoteClient(host) as cli:
            st = cli.status()
        if args.json:
            print(json.dumps(st, indent=2))
        else:
            p = st["pos"]
            print(
                f"[{st['appStateName']}] {st['zoneName']} (rm {st['roomId']}) "
                f"f={st['frame']} fps={st['fps']:.1f} "
                f"pos=({p[0]:.2f},{p[1]:.2f},{p[2]:.2f}) hp={st['hp']}/{st['maxHp']} "
                f"c3d={st['c3dCpuMs']:.2f}/{st['c3dGpuMs']:.2f}ms cmd={st['cmdBufPct']:.1f}% "
                f"free(Lin={st['linFreeKB']}K VRAM={st['vramFreeKB']}K)"
            )
        return 0

    if args.cmd == "logs":
        save_dir = Path(args.save_dir) if args.save_dir else None
        sessions = stream_logs_loop(
            host,
            mode=args.mode,
            save_dir=save_dir,
            replay=not args.no_replay,
            reconnect=args.reconnect,
            quiet=False,
        )
        if args.audit_on_exit and sessions:
            return subprocess.run(
                ["python3", str(ROOT / "tools/audit_o3ds_logs.py"), "--strict-perf", str(sessions[-1][0])],
                check=False,
            ).returncode
        return 0

    if args.cmd == "screenshot":
        out = Path(args.out) if args.out else (ROOT / "build/caps_o3ds" / f"shot_{time.strftime('%Y%m%d_%H%M%S')}.png")
        with O3dsRemoteClient(host) as cli:
            shot = cli.shot(args.screen)
        saved = save_shot_outputs(shot, args.screen, out, args.split)
        for p in saved:
            print(f"Saved {p} (f={shot['frame']} fps={shot['fps']:.1f})")
        return 0

    if args.cmd == "tap":
        with InputDriver(host, backend=args.backend) as drv:
            drv.tap(parse_buttons(args.buttons), args.sec, args.wait)
        return 0

    if args.cmd == "hold":
        with InputDriver(host, backend=args.backend) as drv:
            drv.hold(args.sec, buttons=parse_buttons(args.buttons))
        return 0

    if args.cmd == "cpad":
        with InputDriver(host, backend=args.backend) as drv:
            drv.hold(args.sec, buttons=parse_buttons(args.buttons), cpad_x=args.x, cpad_y=args.y)
        return 0

    if args.cmd == "touch":
        with InputDriver(host, backend=args.backend) as drv:
            drv.hold(args.sec, touch=(args.x, args.y))
        return 0

    if args.cmd == "drag":
        with InputDriver(host, backend=args.backend) as drv:
            drv.drag(args.x0, args.y0, args.x1, args.y1, args.sec)
        return 0

    if args.cmd == "home":
        c = LumaInputClient(host)
        try:
            c.hold(0.18, iface_buttons=LUMA_IFACE_HOME)
        finally:
            c.close()
        return 0

    if args.cmd == "power":
        c = LumaInputClient(host)
        try:
            c.hold(0.25 if not args.long else 1.5, iface_buttons=LUMA_IFACE_POWER_LONG if args.long else LUMA_IFACE_POWER)
        finally:
            c.close()
        return 0

    if args.cmd == "release":
        with InputDriver(host, backend=args.backend) as drv:
            drv.release()
        return 0

    if args.cmd == "run-script":
        return run_script_file(host, Path(args.script), backend=args.backend)

    if args.cmd == "live":
        return run_live_mode(host, backend=args.backend)

    if args.cmd == "warp":
        with O3dsRemoteClient(host) as cli:
            zi = cli.warp(args.zone, args.tag)
        print(f"Warped to zoneIdx={zi}")
        return 0

    if args.cmd == "teleport":
        with O3dsRemoteClient(host) as cli:
            cli.teleport(args.x, args.y, args.z, args.yaw)
        return 0

    if args.cmd == "prog":
        with O3dsRemoteClient(host) as cli:
            ab = int(args.abilities, 16)
            outfits = int(args.outfits, 16) if args.outfits is not None else None
            cli.set_prog(ab, args.hp, args.max_hp, outfits)
        return 0

    if args.cmd == "bottom":
        with O3dsRemoteClient(host) as cli:
            cli.bottom_mode(args.mode)
        return 0

    if args.cmd == "flush":
        with O3dsRemoteClient(host) as cli:
            cli.flush()
        return 0

    if args.cmd == "quit":
        with O3dsRemoteClient(host) as cli:
            cli.quit()
        return 0

    if args.cmd == "deploy-cia":
        deploy_cia_fbi(host, Path(args.cia), args.fbi_port, args.http_port)
        return 0

    if args.cmd == "ftp-pull-logs":
        ftp_pull_dir(host, args.port, "/3ds/Pseudoregalia3DS/logs", Path(args.out))
        return 0

    if args.cmd == "ftp-pull-luma-shots":
        ftp_pull_luma_shots(host, args.port, Path(args.out))
        return 0

    if args.cmd == "ftp-pull-dumps":
        ftp_pull_dir(host, args.port, "/luma/dumps/arm11", Path(args.out))
        return 0

    if args.cmd == "ftp-toggle-remote":
        ftp_toggle_remote(host, args.port, args.state == "on")
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
