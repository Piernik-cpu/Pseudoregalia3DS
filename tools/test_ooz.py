#!/usr/bin/env python3
"""Check the ooz library just built: decompress ooz's public test files and compare SHA-256.

A miscompiled ooz returns success with wrong bytes, so its return value alone proves nothing.
Usage: test_ooz.py [library] [testdata dir]
"""

from __future__ import annotations

import ctypes
import hashlib
import struct
import sys
from pathlib import Path

import pak_extract

# Each file is stored once per codec; all must give the same original.
CODECS = ("kraken", "mermaid", "selkie")
SHA256 = {
    "dickens": "b24c37886142e11d0ee687db6ab06f936207aa7f2ea1fd1d9a36763c7a507e6a",
    "mozilla": "657fc3764b0c75ac9de9623125705831ebbfbe08fed248df73bc2dc66e2a963b",
    "mr": "68637ed52e3e4860174ed2dc0840ac77d5f1a60abbcb13770d5754e3774d53e6",
    "nci": "fc63a31770947b8c2062d3b19ca94c00485a232bb91b502021948fee983e1635",
    "ooffice": "e7ee013880d34dd5208283d0d3d91b07f442e067454276095ded14f322a656eb",
    "osdb": "60f027179302ca3ad87c58ac90b6be72ec23588aaa7a3b7fe8ecc0f11def3fa3",
    "reymont": "0eac0114a3dfe6e2ee1f345a0f79d653cb26c3bc9f0ed79238af4933422b7578",
    "samba": "93ba07bc44d8267789c1d911992f40b089ffa2140b4a160fac11ccae9a40e7b2",
    "sao": "c2d0ea2cc59d4c21b7fe43a71499342a00cbe530a1d5548770e91ecd6214adcc",
    "webster": "6a68f69b26daf09f9dd84f7470368553194a0b294fcfa80f1604efb11143a383",
    "x-ray": "7de9fce1405dc44ae5e6813ed21cd5751e761bd4265655a005d39b9685d1c9ad",
    "xml": "0e82e54e695c1938e4193448022543845b33020c8be6bf3bf3ead2224903e08c",
}


def main() -> int:
    lib = Path(sys.argv[1]) if len(sys.argv) > 1 else pak_extract.find_libooz()
    data = Path(sys.argv[2]) if len(sys.argv) > 2 else pak_extract.REPO_ROOT / "build/third_party/ooz/testdata"
    ooz = pak_extract.load_ooz(lib)
    failed = 0
    files = [(f"{base}.{codec}", sha) for base, sha in SHA256.items() for codec in CODECS]
    for name, want in files:
        raw = (data / name).read_bytes()
        size = struct.unpack_from("<I", raw)[0]
        for fill in (0x00, 0xFF):  # bytes left over from the buffer must not reach the output
            dst = ctypes.create_string_buffer(size + 64)
            ctypes.memset(dst, fill, size + 64)
            got = ooz.ooz_decompress(raw[4:], len(raw) - 4, dst, size)
            sha = hashlib.sha256(ctypes.string_at(dst, size)).hexdigest()
            if got != size or sha != want:
                print(f"FAIL {name} fill=0x{fill:02X}: returned {got}/{size}, sha256 {sha}")
                failed += 1
    print(f"ooz: {len(files)} files, {failed} failures")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
