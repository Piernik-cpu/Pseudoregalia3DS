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


def main():
    dt_path = CONTENT_ROOT / "Data/DataTables/DT_NoteData.uasset"
    data = extract_datatable(dt_path)
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    OUT_JSON.write_text(json.dumps(json_safe(data), indent=2))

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

    OUT_BIN.parent.mkdir(parents=True, exist_ok=True)
    buf = bytearray(struct.pack("<4sI", b"P3NT", len(entries)))
    for key, prompt, full_text in entries:
        kb = key.encode("ascii", "ignore")[:23].ljust(24, b"\x00")
        pb = prompt.encode("ascii", "ignore")[:15].ljust(16, b"\x00")
        tb = full_text.encode("ascii", "replace")[:219].ljust(220, b"\x00")
        buf += struct.pack("<24s16s220s", kb, pb, tb)

    OUT_BIN.write_bytes(bytes(buf))
    print(f"Exported {len(entries)} lore notes -> {OUT_BIN} ({len(buf)/1024:.1f} KB)")


if __name__ == "__main__":
    main()
