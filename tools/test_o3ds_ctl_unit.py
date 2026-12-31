#!/usr/bin/env python3
"""Offline unit and mock integration tests for tools/o3ds_ctl.py."""

from __future__ import annotations

import json
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time
import urllib.request
from pathlib import Path

from o3ds_ctl import (
    BOT_BYTES,
    BTN_BITS,
    LUMA_CPAD_NEUTRAL,
    LUMA_CPP_NEUTRAL,
    LUMA_HID_NEUTRAL,
    LUMA_IFACE_HOME,
    LUMA_IFACE_POWER_LONG,
    LUMA_TOUCH_RELEASED,
    O3dsRemoteClient,
    ROOT,
    TOP_BYTES,
    compose_3ds_screenshot,
    decode_rgb565_framebuffer,
    deploy_cia_fbi,
    encode_luma_packet,
    lz4_decompress_block,
    parse_buttons,
    run_script_file,
    stream_logs_loop,
)


def make_raw_rgb565(width: int, height: int, pixels: dict[tuple[int, int], int]) -> bytes:
    buf = [0] * (240 * width)
    for (x, y), rgb565 in pixels.items():
        buf[x * 240 + (239 - y)] = rgb565
    return struct.pack(f"<{len(buf)}H", *buf)


def test_luma_packets() -> None:
    pkt = encode_luma_packet()
    assert struct.unpack("<IIIII", pkt) == (
        LUMA_HID_NEUTRAL,
        LUMA_TOUCH_RELEASED,
        LUMA_CPAD_NEUTRAL,
        LUMA_CPP_NEUTRAL,
        0,
    )

    mask = parse_buttons("START+SELECT")
    assert mask == (BTN_BITS["START"] | BTN_BITS["SELECT"])
    pkt_btn = encode_luma_packet(buttons=mask)
    hid, ts, cp, cpp, iface = struct.unpack("<IIIII", pkt_btn)
    assert hid == (0x00000FFF ^ mask)
    assert ts == LUMA_TOUCH_RELEASED
    assert cp == LUMA_CPAD_NEUTRAL

    pkt_touch = encode_luma_packet(touch=(319, 239))
    _, ts_max, _, _, _ = struct.unpack("<IIIII", pkt_touch)
    assert ts_max == (0xFFF | (0xFFF << 12) | 0x01000000)

    pkt_touch0 = encode_luma_packet(touch=(0, 0))
    _, ts_zero, _, _, _ = struct.unpack("<IIIII", pkt_touch0)
    assert ts_zero == 0x01000000

    pkt_cpad = encode_luma_packet(cpad_x=1.0, cpad_y=-1.0)
    _, _, cp_val, _, _ = struct.unpack("<IIIII", pkt_cpad)
    rx = cp_val & 0xFFF
    ry = (cp_val >> 12) & 0xFFF
    assert rx == (0x800 + 0x5D0)
    assert ry == (0x800 - 0x5D0)

    pkt_home = encode_luma_packet(iface_buttons=LUMA_IFACE_HOME)
    assert struct.unpack("<IIIII", pkt_home)[4] == 1
    pkt_pwl = encode_luma_packet(iface_buttons=LUMA_IFACE_POWER_LONG)
    assert struct.unpack("<IIIII", pkt_pwl)[4] == 4


def _lz4_emit_len(out: bytearray, extra: int) -> None:
    while extra >= 255:
        out.append(255)
        extra -= 255
    out.append(extra)


def lz4_compress_raw_ref(data: bytes) -> bytes:
    """Minimal reference LZ4 raw block compressor for tests (handles literal runs + RLE matches)."""
    n = len(data)
    out = bytearray()
    i = 0
    while i < n:
        # Check for repeated 1-byte run (offset=1 overlapping match)
        j = i + 1
        while j < n and data[j] == data[i]:
            j += 1
        run = j - i
        if run >= 10 and j + 5 <= n:
            # Emit 1 literal byte, then match (run-1) bytes at offset 1
            ml = (run - 1) - 4
            token = (1 << 4) | min(ml, 15)
            out.append(token)
            out.append(data[i])
            out.extend((1, 0))
            if ml >= 15:
                _lz4_emit_len(out, ml - 15)
            i = j
        else:
            lit_end = min(n, i + 300)
            lit = data[i:lit_end]
            # Wait for end-of-block literals cleanly
            if lit_end == n:
                ll = len(lit)
                out.append(min(ll, 15) << 4)
                if ll >= 15:
                    _lz4_emit_len(out, ll - 15)
                out.extend(lit)
                i = lit_end
            else:
                # Copy literals with 0-match is not valid in LZ4; just emit a 4-byte match if possible
                out.clear()
                out.append(min(n, 15) << 4)
                if n >= 15:
                    _lz4_emit_len(out, n - 15)
                out.extend(data)
                break
    return bytes(out)


def test_lz4_decompress_and_delta() -> None:
    # 1. Pure literals (length >= 270 to exercise >=255 extension loop)
    lit_data = bytes((i * 37 + 13) & 0xFF for i in range(400))
    lit_comp = lz4_compress_raw_ref(lit_data)
    assert lz4_decompress_block(lit_comp, len(lit_data)) == lit_data

    # 2. Overlapping RLE match + trailing 5+ literals
    rle_data = b"\x00" * 5000 + b"\xAB\xCD\xEF\x12\x34\x56\x78\x90"
    rle_comp = lz4_compress_raw_ref(rle_data)
    assert len(rle_comp) < 64
    assert lz4_decompress_block(rle_comp, len(rle_data)) == rle_data

    # 3. Full 400x240 RGB565 keyframe + XOR delta reconstruction
    frame0 = make_raw_rgb565(400, 240, {(0, 0): 0xF800, (100, 100): 0x07E0})
    frame1 = make_raw_rgb565(400, 240, {(0, 0): 0xF800, (100, 100): 0x001F})
    xor_buf = bytes(a ^ b for a, b in zip(frame0, frame1))
    assert len(frame0) == TOP_BYTES
    dec0 = lz4_decompress_block(lz4_compress_raw_ref(frame0), TOP_BYTES)
    assert dec0 == frame0
    dec_xor = lz4_decompress_block(lz4_compress_raw_ref(xor_buf), TOP_BYTES)
    recon1 = bytes(a ^ b for a, b in zip(dec0, dec_xor))
    assert recon1 == frame1


def test_rgb565_decode_and_compose() -> None:
    raw_top = make_raw_rgb565(400, 240, {(0, 0): 0xF800, (399, 0): 0x07E0, (0, 239): 0x001F})
    top = decode_rgb565_framebuffer(raw_top, 400)
    assert top.size == (400, 240)
    assert top.getpixel((0, 0)) == (255, 0, 0)
    assert top.getpixel((399, 0)) == (0, 255, 0)
    assert top.getpixel((0, 239)) == (0, 0, 255)

    raw_bot = make_raw_rgb565(320, 240, {(0, 0): 0x001F, (319, 239): 0xF800})
    bot = decode_rgb565_framebuffer(raw_bot, 320)
    assert bot.size == (320, 240)
    assert bot.getpixel((0, 0)) == (0, 0, 255)
    assert bot.getpixel((319, 239)) == (255, 0, 0)

    comp = compose_3ds_screenshot(top, bot)
    assert comp.size == (400, 480)
    assert comp.getpixel((0, 0)) == (255, 0, 0)
    assert comp.getpixel((40, 240)) == (0, 0, 255)

    comp3d = compose_3ds_screenshot(top, bot, top)
    assert comp3d.size == (800, 480)
    assert comp3d.getpixel((400, 0)) == (255, 0, 0)


class MockO3dsServer:
    def __init__(self) -> None:
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        self.stop_ev = threading.Event()
        self.commands: list[str] = []
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def close(self) -> None:
        self.stop_ev.set()
        self.srv.close()
        self.thread.join(timeout=2.0)

    def _run(self) -> None:
        self.srv.settimeout(0.1)
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self._handle, args=(conn,), daemon=True).start()

    def _handle(self, conn: socket.socket) -> None:
        raw_top = make_raw_rgb565(400, 240, {(0, 0): 0xF800})
        raw_bot = make_raw_rgb565(320, 240, {(0, 0): 0x07E0})
        with conn:
            buf = b""
            close_conn = False
            while not self.stop_ev.is_set() and not close_conn:
                try:
                    data = conn.recv(4096)
                except OSError:
                    break
                if not data:
                    break
                buf += data
                while b"\n" in buf and not close_conn:
                    line_b, buf = buf.split(b"\n", 1)
                    line = line_b.decode("utf-8").strip()
                    if not line:
                        continue
                    self.commands.append(line)
                    parts = line.split()
                    cmd = parts[0]
                    if cmd == "PING":
                        conn.sendall(b"OK PONG 1234 567\n")
                    elif cmd == "STATUS":
                        js = json.dumps({
                            "session": "20261230_120000",
                            "relMs": 1234,
                            "frame": 567,
                            "appState": 2,
                            "appStateName": "Playing",
                            "zoneIdx": 0,
                            "zoneName": "ZONE_Dungeon",
                            "roomId": 10,
                            "pos": [-5.0, 25.5, -145.0],
                            "vel": [0.0, 0.0, 0.0],
                            "yaw": 1.57,
                            "grounded": True,
                            "anim": 1,
                            "hp": 8,
                            "maxHp": 8,
                            "power": 20.0,
                            "abilities": 5,
                            "fps": 60.0,
                            "c3dCpuMs": 3.5,
                            "c3dGpuMs": 6.2,
                            "cmdBufPct": 4.1,
                            "slider3d": 0.0,
                            "visChunks": 12,
                            "totChunks": 307,
                            "tris": 4500,
                            "linFreeKB": 10808,
                            "vramFreeKB": 4936,
                            "appFreeKB": 0,
                            "arenaLinKB": 3053,
                            "arenaHeapKB": 4987,
                            "bottomMode": 2,
                            "debugMode": 0,
                            "ip": "127.0.0.1",
                            "clients": 1,
                        }).encode("utf-8") + b"\n"
                        conn.sendall(f"OK JSON {len(js)}\n".encode("ascii") + js)
                    elif cmd == "SHOT":
                        mode = parts[1] if len(parts) > 1 else "both"
                        tl = raw_top if mode in ("top", "both", "3d") else b""
                        bt = raw_bot if mode in ("bot", "both", "3d") else b""
                        tr = raw_top if mode == "3d" else b""
                        flags = (1 if tl else 0) | (2 if bt else 0) | (4 if tr else 0)
                        hdr = struct.pack(
                            "<4sHHIIBBHhHIII",
                            b"P3SC", 1, flags, 567, 1234, 0, 2, 10, 0, 600, len(tl), len(bt), len(tr)
                        )
                        payload = hdr + tl + bt + tr
                        conn.sendall(f"OK SHOT {len(payload)}\n".encode("ascii") + payload)
                    elif cmd == "STREAM":
                        conn.sendall(b"OK STREAM both 20261230_120000\n")
                        ev_hdr = b"=== Pseudoregalia3DS Mock ===\n[00001.000] ZONE_LOAD Dungeon -> Dungeon tr=1 ok=1 linFree=10808K vramFree=4936K arena=(3053K,4987K)\n"
                        fr_hdr = (
                            b"frame,t_ms,state,zone,room,dt_us,fps,ticks,"
                            b"us_input,us_sim,us_aud_anim_vfx,us_cull_tex,us_frame_wait,us_submit_l,us_submit_r,us_bottom_end,"
                            b"c3d_cpu_ms,c3d_gpu_ms,cmdbuf_pct,slider_pct,"
                            b"vis_chunks,vis_trans,tot_chunks,tris,tex_loaded,tex_vram_kb,tex_evicts,tex_flushed,tex_lin_fb,"
                            b"vfx_parts,enemies,dyn_cols,bvh_q,bvh_tris,"
                            b"px_m,py_m,pz_m,vx_ms,vy_ms,vz_ms,yaw_deg,fov_deg,flags_hex,anim,hp,max_hp,pwr,"
                            b"app_free_kb,lin_free_kb,vram_free_kb,arena_lin_kb,arena_heap_kb,bgm_refills,sfx_voices\n"
                        )
                        fr_row = (
                            b"1,16,2,0,10,16667,60.0,1,10,1000,500,200,9000,3000,0,1000,"
                            b"3.50,6.20,4.1,0,12,0,307,4500,35,1200,0,0,0,0,2,0,4,64,"
                            b"-5.00,25.50,-145.00,0.00,0.00,0.00,90.0,60.0,0401,1,8,8,20.0,"
                            b"0,10808,4936,3053,4987,0,0\n"
                        )
                        conn.sendall(b"EVNT" + struct.pack("<I", len(ev_hdr)) + ev_hdr)
                        conn.sendall(b"FRAM" + struct.pack("<I", len(fr_hdr) + len(fr_row)) + fr_hdr + fr_row)
                        conn.sendall(b"PING" + struct.pack("<I", 0))
                        time.sleep(0.15)
                        close_conn = True
                        break
                    elif cmd == "INPUT":
                        conn.sendall(b"OK INPUT\n")
                    elif cmd == "WARP":
                        conn.sendall(f"OK WARP {parts[1]}\n".encode("ascii"))
                    elif cmd == "TELEPORT":
                        conn.sendall(b"OK TELEPORT\n")
                    elif cmd == "SET_PROG":
                        conn.sendall(b"OK PROG\n")
                    elif cmd == "BOTTOM_MODE":
                        conn.sendall(f"OK BOTTOM {parts[1]}\n".encode("ascii"))
                    elif cmd == "TITLE":
                        conn.sendall(b"OK TITLE\n")
                    elif cmd == "OUTFIT":
                        conn.sendall(b"OK OUTFIT\n")
                    elif cmd == "REC_START":
                        fps = int(parts[1]) if len(parts) > 1 else 30
                        mask = int(parts[2]) if len(parts) > 2 else 3
                        conn.sendall(f"OK REC_START {fps} {mask}\n".encode("ascii"))
                        rec_seq = 0
                        prev_top = b""
                        prev_bot = b""
                        while not self.stop_ev.is_set():
                            while b"\n" not in buf:
                                more = conn.recv(4096)
                                if not more:
                                    close_conn = True
                                    break
                                buf += more
                            if close_conn:
                                break
                            rl_b, buf = buf.split(b"\n", 1)
                            rl = rl_b.decode("utf-8").strip()
                            if not rl:
                                continue
                            self.commands.append(rl)
                            rparts = rl.split()
                            rc = rparts[0]
                            if rc == "REC_END":
                                conn.sendall(b"OK REC_END\n")
                                break
                            if rc == "PING":
                                conn.sendall(b"OK PONG 1234 567\n")
                                continue
                            if rc in ("WARP", "TELEPORT", "SET_PROG", "BOTTOM_MODE", "TITLE", "OUTFIT"):
                                prev_top = b""
                                prev_bot = b""
                                if rc == "WARP":
                                    conn.sendall(f"OK WARP {rparts[1]}\n".encode("ascii"))
                                elif rc == "BOTTOM_MODE":
                                    conn.sendall(f"OK BOTTOM {rparts[1]}\n".encode("ascii"))
                                else:
                                    conn.sendall(f"OK {rc}\n".encode("ascii"))
                                continue
                            if rc == "STEP":
                                cnt = int(rparts[1])
                                for k in range(cnt):
                                    cur_top = make_raw_rgb565(400, 240, {(0, 0): 0xF800 if (rec_seq % 2 == 0) else 0x07E0})
                                    cur_bot = make_raw_rgb565(320, 240, {(0, 0): 0x001F})
                                    flags = 0x03
                                    if prev_top:
                                        top_in = bytes(a ^ b for a, b in zip(cur_top, prev_top))
                                        flags |= 0x08
                                    else:
                                        top_in = cur_top
                                    if prev_bot:
                                        bot_in = bytes(a ^ b for a, b in zip(cur_bot, prev_bot))
                                        flags |= 0x10
                                    else:
                                        bot_in = cur_bot
                                    top_c = lz4_compress_raw_ref(top_in)
                                    bot_c = lz4_compress_raw_ref(bot_in)
                                    if len(top_c) >= len(top_in):
                                        top_c = cur_top
                                        flags = (flags & ~0x08) | 0x20
                                    if len(bot_c) >= len(bot_in):
                                        bot_c = cur_bot
                                        flags = (flags & ~0x10) | 0x40
                                    prev_top = cur_top
                                    prev_bot = cur_bot
                                    sfx_mask = (1 << 5) if k == 0 else 0
                                    hdr = struct.pack(
                                        "<4sHHIIBBhHHIIII",
                                        b"P3VF", 1, flags, 100 + rec_seq, rec_seq,
                                        0, 2, 10, 0, 598, sfx_mask,
                                        len(top_c), len(bot_c), 0,
                                    )
                                    conn.sendall(hdr + top_c + bot_c)
                                    rec_seq += 1
                    elif cmd == "FLUSH":
                        conn.sendall(b"OK FLUSH\n")
                    elif cmd == "QUIT":
                        conn.sendall(b"OK QUIT\n")
                        close_conn = True
                        break
                    else:
                        conn.sendall(b"ERR UNKNOWN\n")


def test_mock_remote_client_and_stream() -> None:
    srv = MockO3dsServer()
    try:
        with O3dsRemoteClient("127.0.0.1", srv.port) as cli:
            assert cli.ping() == (1234, 567)
            st = cli.status()
            assert st["zoneName"] == "ZONE_Dungeon" and st["roomId"] == 10

            for mode in ("top", "bot", "both", "3d"):
                sh = cli.shot(mode)
                if mode in ("top", "both", "3d"):
                    assert sh["top"] is not None and sh["top"].getpixel((0, 0)) == (255, 0, 0)
                if mode in ("bot", "both", "3d"):
                    assert sh["bot"] is not None and sh["bot"].getpixel((0, 0)) == (0, 255, 0)
                if mode == "3d":
                    assert sh["top_right"] is not None

            cli.send_input(BTN_BITS["A"], 0.5, -0.5, (160, 120), 200)
            assert cli.warp("0") == 0
            cli.teleport(-12.5, 25.5, -145.0, 1.57)
            cli.set_prog(0x05, 8, 8, 0x1)
            cli.bottom_mode(2)
            cli.return_title()
            cli.set_outfit(4, True)
            assert cli.rec_start(30, 3) == (30, 3)
            rec_frames = cli.rec_step(3, buttons=BTN_BITS["Y"])
            assert len(rec_frames) == 3
            assert rec_frames[0]["top"].getpixel((0, 0)) == (255, 0, 0)
            assert rec_frames[1]["top"].getpixel((0, 0)) == (0, 255, 0)
            assert rec_frames[2]["top"].getpixel((0, 0)) == (255, 0, 0)
            assert rec_frames[0]["bot"].getpixel((0, 0)) == (0, 0, 255)
            assert rec_frames[0]["sfxMask"] == (1 << 5)
            assert rec_frames[1]["sfxMask"] == 0
            cli.warp("2")
            rec_frames2 = cli.rec_step(1)
            assert len(rec_frames2) == 1
            cli.rec_end()
            cli.flush()
            cli.quit()

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            import o3ds_ctl
            orig_port = o3ds_ctl.APP_REMOTE_PORT
            o3ds_ctl.APP_REMOTE_PORT = srv.port
            try:
                sessions = stream_logs_loop("127.0.0.1", mode="both", save_dir=td_path, replay=True, quiet=True)
                assert len(sessions) == 1
                ev_p, fr_p = sessions[0]
                assert ev_p.exists() and fr_p.exists()
                res = subprocess.run(
                    ["python3", str(ROOT / "tools/audit_o3ds_logs.py"), "--strict-perf", str(ev_p)],
                    capture_output=True, text=True, check=False,
                )
                assert res.returncode == 0, f"audit failed:\n{res.stdout}\n{res.stderr}"

                script_p = td_path / "script.json"
                script_p.write_text(json.dumps({
                    "log_dir": str(td_path / "logs"),
                    "shot_dir": str(td_path / "shots"),
                    "actions": [
                        {"op": "warp", "zone": 0, "wait": 0.05},
                        {"op": "teleport", "x": -12.5, "y": 25.5, "z": -145.0, "wait": 0.05},
                        {"op": "shot", "name": "s1.png"},
                        {"op": "assert", "zoneIdx": 0, "minX": -10.0},
                        {"op": "flush"},
                    ],
                }))
                rc = run_script_file("127.0.0.1", script_p, backend="app")
                assert rc == 0
                assert (td_path / "shots/s1.png").exists()
            finally:
                o3ds_ctl.APP_REMOTE_PORT = orig_port
    finally:
        srv.close()


def test_deploy_cia_fbi_mock() -> None:
    with tempfile.TemporaryDirectory() as td:
        cia = Path(td) / "test.cia"
        cia.write_bytes(b"CIA_DUMMY_PAYLOAD_12345")

        fbi_srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        fbi_srv.bind(("127.0.0.1", 0))
        fbi_srv.listen(1)
        fbi_port = fbi_srv.getsockname()[1]
        fetched: list[bytes] = []

        def fake_fbi() -> None:
            conn, _ = fbi_srv.accept()
            with conn:
                hdr = conn.recv(4)
                (ln,) = struct.unpack(">I", hdr)
                url = conn.recv(ln).decode("ascii").strip()
                opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
                with opener.open(url, timeout=5) as r:
                    fetched.append(r.read())

        th = threading.Thread(target=fake_fbi, daemon=True)
        th.start()
        try:
            deploy_cia_fbi("127.0.0.1", cia, fbi_port=fbi_port, http_port=0)
            th.join(timeout=5.0)
            assert fetched == [b"CIA_DUMMY_PAYLOAD_12345"]
        finally:
            fbi_srv.close()


FAKE_3DS_H = """#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
typedef uint32_t u32; typedef uint64_t u64; typedef int32_t Result; typedef uint32_t Handle; typedef int FS_Archive;
struct FakeArchive {
    std::map<std::string, std::string> committed, working;
    bool failWrites = false, failCommits = false;
    int writes = 0, formats = 0;
};
inline FakeArchive gArc; inline bool gHomebrew = false; inline std::string gOpen;
#define R_SUCCEEDED(r) ((r) >= 0)
#define R_FAILED(r) ((r) < 0)
enum { ARCHIVE_SAVEDATA, PATH_EMPTY, PATH_ASCII, FS_OPEN_READ = 1, FS_OPEN_WRITE = 2, FS_OPEN_CREATE = 4,
       FS_WRITE_FLUSH, ARCHIVE_ACTION_COMMIT_SAVE_DATA };
inline bool envIsHomebrew() { return gHomebrew; }
inline const char* fsMakePath(int, const char* p) { return p; }
inline Result FSUSER_OpenArchive(FS_Archive* a, int, const char*) { *a = 1; gArc.working = gArc.committed; return 0; }
inline Result FSUSER_CloseArchive(FS_Archive) { gArc.working = gArc.committed; return 0; }
inline Result FSUSER_FormatSaveData(int, const char*, u32, u32, u32, u32, u32, bool) { ++gArc.formats; return 0; }
inline Result FSUSER_OpenFile(Handle* h, FS_Archive, const char* p, int fl, int) {
    if (!(fl & FS_OPEN_CREATE) && !gArc.working.count(p)) return -1;
    gArc.working[p]; gOpen = p; *h = 1; return 0;
}
inline Result FSUSER_DeleteFile(FS_Archive, const char* p) { return gArc.working.erase(p) ? 0 : -1; }
inline Result FSUSER_ControlArchive(FS_Archive, int, void*, u32, void*, u32) {
    if (gArc.failCommits) return -1;
    gArc.committed = gArc.working; return 0;
}
inline Result FSFILE_Read(Handle, u32* n, u64, void* b, u32 len) {
    const std::string& d = gArc.working[gOpen];
    *n = d.size() < len ? (u32)d.size() : len; std::memcpy(b, d.data(), *n); return 0;
}
inline Result FSFILE_Write(Handle, u32* n, u64, const void* b, u32 len, int) {
    ++gArc.writes;
    if (gArc.failWrites) { *n = 0; return -1; }
    gArc.working[gOpen].assign((const char*)b, len); *n = len; return 0;
}
inline Result FSFILE_Close(Handle) { return 0; }
"""

FAKE_LOGGER_H = """#pragma once
#include <cstdint>
enum class LogGameplayKind { LoadSlot, SaveSlot, EraseSlot };
struct O3dsLogger {
    static O3dsLogger& instance() { static O3dsLogger l; return l; }
    void logAssetError(const char*, int32_t, const char*) {}
    void logGameplay(LogGameplayKind, int32_t, int32_t, int32_t, const char*) {}
};
"""


def test_save_system_host():
    """Compile the real src/save_system.cpp for the host and exercise its failure paths."""
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build, prefix="save_test_") as td:
        d = Path(td)
        for name in ("save_system.cpp", "save_system.h", "progression.h"):
            (d / name).write_text((ROOT / "src" / name).read_text())
        (d / "test.cpp").write_text((ROOT / "tools/save_system_host_test.cpp").read_text())
        actors = (ROOT / "src/actors.h").read_text()
        flags = actors[actors.index("struct WorldFlags {"):]
        flags = flags[:flags.index("\n};") + 3]
        (d / "actors.h").write_text("#pragma once\n#include <cstddef>\n#include <cstdint>\nstruct Vec3 { float x, y, z; };\n" + flags + "\n")
        (d / "3ds.h").write_text(FAKE_3DS_H)
        (d / "o3ds_logger.h").write_text(FAKE_LOGGER_H)
        (d / "sdmc:").mkdir()
        script = "g++ -std=gnu++17 -Wall -I. test.cpp save_system.cpp -o t && ./t"
        if shutil.which("g++"):
            cmd = ["bash", "-c", f"cd '{d}' && {script}"]
        else:
            cmd = [str(ROOT / "tools/run-dkp.sh"), "bash", "-c", f"cd '{d.relative_to(ROOT)}' && {script}"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr


def test_player_init_resets_state():
    """Player::init() runs on respawn/teleport/zone change: a state flag it forgets survives into the next life."""
    hdr = (ROOT / "src/player.h").read_text()
    src = (ROOT / "src/player.cpp").read_text()
    body = src[src.index("void Player::init("):]
    body = body[:body.index("\n}")]
    flags = re.findall(r"^    bool (\w+_) = ", hdr, re.M)
    assert len(flags) > 15
    derived = {"wallRideRight_"}  # only read while wallRiding_, which sets it
    missing = [f for f in flags if f not in derived and f"{f} = " not in body]
    assert not missing, f"Player::init() does not reset {missing}"


def main() -> int:
    test_luma_packets()
    print("[PASS] test_luma_packets")
    test_lz4_decompress_and_delta()
    print("[PASS] test_lz4_decompress_and_delta")
    test_rgb565_decode_and_compose()
    print("[PASS] test_rgb565_decode_and_compose")
    test_mock_remote_client_and_stream()
    print("[PASS] test_mock_remote_client_and_stream")
    test_deploy_cia_fbi_mock()
    print("[PASS] test_deploy_cia_fbi_mock")
    test_player_init_resets_state()
    print("[PASS] test_player_init_resets_state")
    test_save_system_host()
    print("[PASS] test_save_system_host")
    print("\nALL UNIT & MOCK INTEGRATION TESTS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
