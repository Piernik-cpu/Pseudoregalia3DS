#!/usr/bin/env python3
"""Pull Old 3DS hardware logs from ftpd into build/o3ds_logs/."""
import ftplib
import os
import sys
from pathlib import Path

DEFAULT_HOST = os.environ.get("O3DS_HOST", "")
DEFAULT_PORT = 5000
REMOTE_BASE = "/3ds/Pseudoregalia3DS"
REMOTE_LOGS = f"{REMOTE_BASE}/logs"
LOCAL_DIR = Path("build/o3ds_logs")


def pull_logs(host: str = DEFAULT_HOST, port: int = DEFAULT_PORT) -> None:
    LOCAL_DIR.mkdir(parents=True, exist_ok=True)
    ftp = ftplib.FTP()
    print(f"Connecting to ftp://{host}:{port} ...")
    ftp.connect(host, port, timeout=15)
    ftp.login()
    ftp.set_pasv(True)

    try:
        root_entries = ftp.nlst(REMOTE_BASE)
        print(f"Entries in {REMOTE_BASE}: {root_entries}")
    except Exception as e:
        print(f"Warning listing {REMOTE_BASE}: {e}")

    log_entries = ftp.nlst(REMOTE_LOGS)
    print(f"Found {len(log_entries)} entries in {REMOTE_LOGS}")

    downloaded = []
    for entry in sorted(log_entries):
        name = os.path.basename(entry.rstrip("/"))
        if not name or name in (".", ".."):
            continue
        remote_path = entry if entry.startswith("/") else f"{REMOTE_LOGS}/{name}"
        local_path = LOCAL_DIR / name
        try:
            with open(local_path, "wb") as fh:
                ftp.retrbinary(f"RETR {remote_path}", fh.write)
            size = local_path.stat().st_size
            downloaded.append((name, size))
            print(f"  Downloaded {name} ({size:,} bytes)")
        except Exception as e:
            print(f"  Failed {remote_path}: {e}")

    ftp.quit()
    print(f"Done: {len(downloaded)} files saved to {LOCAL_DIR}")


if __name__ == "__main__":
    host = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_HOST
    if not host:
        print("Usage: python3 tools/pull_3ds_logs.py <3ds-ip> [port] (or set O3DS_HOST)", file=sys.stderr)
        sys.exit(2)
    port = int(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_PORT
    pull_logs(host, port)
