#!/usr/bin/env python3
"""Delegate cleanly to the 100% clean-room 3D banner/icon/jingle generator."""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_3d_banner

if __name__ == "__main__":
    raise SystemExit(make_3d_banner.main())
