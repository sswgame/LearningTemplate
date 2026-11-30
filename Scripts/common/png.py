"""
Scripts/common/png.py

RGB 8 비트 PNG 쓰기 한 곳(필터 없음). 톤 LUT 굽기와 골든 비교 그림이 함께 쓴다.
"""

from __future__ import annotations

import struct
import zlib
from pathlib import Path
from typing import Iterable


def write_rgb_png(path: Path, width: int, rows: Iterable[bytes]) -> None:
    """@p rows 는 줄마다 `width * 3` 바이트(RGB)다."""
    list_row = list(rows)

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, len(list_row), 8, 2, 0, 0, 0)
    raw = b"".join(b"\x00" + bytes(row) for row in list_row)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
