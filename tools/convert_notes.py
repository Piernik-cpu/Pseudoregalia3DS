#!/usr/bin/env python3
"""Extract DT_NoteData into build/extracted_logic/DT_NoteData.json and build/romfs/data/notes.bin."""

from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from audit_assets import extract_datatable, json_safe

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
OUT_JSON = Path("build/extracted_logic/DT_NoteData.json")
OUT_BIN = Path("build/romfs/data/notes.bin")


def run(
    content_root: Path = CONTENT_ROOT,
    work_dir: Path = Path("build"),
    out_dir: Path = Path("build/romfs"),
    bin_dir: Path | None = None,
) -> Path:
    del bin_dir
    dt_path = Path(content_root) / "Data/DataTables/DT_NoteData.uasset"
    out_json = Path(work_dir) / "extracted_logic/DT_NoteData.json"
    out_bin = Path(out_dir) / "data/notes.bin"
    data = extract_datatable(dt_path)
    out_json.parent.mkdir(parents=True, exist_ok=True)
    out_json.write_text(json.dumps(json_safe(data), indent=2))

    rows = data.get("rows", {})
    entries = []
    for key, props in rows.items():
        text_arr = []
        prompt = "EXAMINE"
        for pk, pv in props.items():
            if pk.startswith("readingText") and isinstance(pv, list):
                text_arr = [str(x).replace("\r\n", "\n").strip() for x in pv if str(x).strip()]
            elif pk.startswith("Prompt") and isinstance(pv, str):
                prompt = pv
        full_text = "\n\n".join(text_arr) if text_arr else "(No text)"
        entries.append((key, prompt, full_text))

    out_bin.parent.mkdir(parents=True, exist_ok=True)
    buf = bytearray(struct.pack("<4sI", b"P3NT", len(entries)))
    for key, prompt, full_text in entries:
        kb = key.encode("ascii", "ignore")[:23].ljust(24, b"\x00")
        pb = prompt.encode("ascii", "ignore")[:15].ljust(16, b"\x00")
        tb = full_text.encode("ascii", "replace")[:219].ljust(220, b"\x00")
        buf += struct.pack("<24s16s220s", kb, pb, tb)

    out_bin.write_bytes(bytes(buf))
    print(f"Exported {len(entries)} lore notes -> {out_bin} ({len(buf)/1024:.1f} KB)")
    return out_bin


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--content-root", type=Path, default=CONTENT_ROOT)
    ap.add_argument("--work-dir", type=Path, default=Path("build"))
    ap.add_argument("--out-dir", type=Path, default=Path("build/romfs"))
    args = ap.parse_args()
    run(args.content_root, args.work_dir, args.out_dir)


if __name__ == "__main__":
    main()
