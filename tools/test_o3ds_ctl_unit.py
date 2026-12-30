#!/usr/bin/env python3
"""Offline unit and mock integration tests for tools/o3ds_ctl.py."""

from __future__ import annotations

import json
import socket
import struct
import subprocess
import tempfile
import threading
import time
import urllib.request
from pathlib import Path

from o3ds_ctl import (
    BTN_BITS,
    LUMA_CPAD_NEUTRAL,
    LUMA_CPP_NEUTRAL,
    LUMA_HID_NEUTRAL,
    LUMA_IFACE_HOME,
    LUMA_IFACE_POWER_LONG,
    LUMA_TOUCH_RELEASED,
    O3dsRemoteClient,
    ROOT,
    compose_3ds_screenshot,
    decode_rgb565_framebuffer,
    deploy_cia_fbi,
    encode_luma_packet,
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


def main() -> int:
    test_luma_packets()
    print("[PASS] test_luma_packets")
    test_rgb565_decode_and_compose()
    print("[PASS] test_rgb565_decode_and_compose")
    test_mock_remote_client_and_stream()
    print("[PASS] test_mock_remote_client_and_stream")
    test_deploy_cia_fbi_mock()
    print("[PASS] test_deploy_cia_fbi_mock")
    print("\nALL UNIT & MOCK INTEGRATION TESTS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
