"""
Scripts/common/dds.py

DX10 머리 2D DDS(비압축) 쓰기 한 곳. 얼굴 마스크 · 염색 마스크 굽기가 함께 쓴다.
"""

from __future__ import annotations

import struct

DXGI_R8G8B8A8_UNORM = 28
DXGI_R8_UNORM = 61


def make_dds(size: int, levels: list[bytes], dxgi_format: int) -> bytes:
    """@p levels 는 밉 0 부터의 텍셀(줄 순서)이다. 한 칸이면 밉 사슬 없는 DDS 다."""
    mipped = len(levels) > 1
    # 플래그 CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT(| MIPMAPCOUNT), 크기, 줄 바이트, 깊이, 밉 수, 예약 11 칸
    header = struct.pack("<7I44x", 124, 0x2100F if mipped else 0x100F, size, size, len(levels[0]) // size, 0, len(levels))
    pixel_format = struct.pack("<2I4s5I", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)
    caps = struct.pack("<5I", 0x401008 if mipped else 0x1000, 0, 0, 0, 0)   # (COMPLEX | MIPMAP |) TEXTURE
    extension = struct.pack("<5I", dxgi_format, 3, 0, 1, 0)   # TEXTURE2D, 배열 1
    return b"DDS " + header + pixel_format + caps + extension + b"".join(levels)
