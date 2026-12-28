"""
Scripts/common/image_files.py

그림 파일 쓰기와 읽기 — DDS, PNG.
"""

from __future__ import annotations

import struct
import zlib
from pathlib import Path
from typing import Iterable


# ------------------------------------------------------------------------------
# DX10 머리 2D DDS(비압축) 쓰기 한 곳. 얼굴 마스크 · 염색 마스크 굽기가 함께 쓴다.
# ------------------------------------------------------------------------------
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


# ------------------------------------------------------------------------------
# 8 비트 PNG 읽기 · 쓰기 한 곳. 톤 LUT 굽기 · 골든 비교 그림 · 염색 마스크 굽기가 함께 쓴다(쓰기는 RGB · 필터 없음).
# ------------------------------------------------------------------------------
def read_png(path: Path) -> tuple[int, int, int, bytearray]:
    """8 비트 RGB · RGBA(비월 없음) PNG 를 (너비, 높이, 채널 수, 줄 순서 텍셀)로 읽는다. 다른 형식은 `ValueError` 다."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: PNG 가 아니다(LFS 포인터면 `git lfs pull`)")
    at, header, compressed = 8, b"", bytearray()
    while at < len(data):
        length = struct.unpack_from(">I", data, at)[0]
        category = data[at + 4:at + 8]
        if category == b"IHDR":
            header = data[at + 8:at + 8 + length]
        elif category == b"IDAT":
            compressed += data[at + 8:at + 8 + length]
        at += 12 + length
    width, height, depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", header)
    if depth != 8 or color_type not in (2, 6) or interlace != 0:
        raise ValueError(f"{path}: 8 비트 RGB · RGBA(비월 없음)만 읽는다(깊이 {depth}, 색 형식 {color_type}, 비월 {interlace})")
    channels = 3 if color_type == 2 else 4
    stride = width * channels
    raw = zlib.decompress(bytes(compressed))
    texels = bytearray(stride * height)
    above = bytearray(stride)
    for row in range(height):
        start = row * (stride + 1)
        line = bytearray(raw[start + 1:start + 1 + stride])
        _decode_filter(raw[start], line, above, channels)
        texels[row * stride:(row + 1) * stride] = line
        above = line
    return width, height, channels, texels


def _decode_filter(category: int, line: bytearray, above: bytearray, channels: int) -> None:
    """PNG 줄 필터(0 None · 1 Sub · 2 Up · 3 Average · 4 Paeth)를 제자리에서 되돌린다."""
    if category == 1:
        for index in range(channels, len(line)):
            line[index] = (line[index] + line[index - channels]) & 0xFF
    elif category == 2:
        for index in range(len(line)):
            line[index] = (line[index] + above[index]) & 0xFF
    elif category == 3:
        for index in range(len(line)):
            left = line[index - channels] if index >= channels else 0
            line[index] = (line[index] + ((left + above[index]) >> 1)) & 0xFF
    elif category == 4:
        for index in range(len(line)):
            left = line[index - channels] if index >= channels else 0
            corner = above[index - channels] if index >= channels else 0
            up = above[index]
            estimate = left + up - corner
            from_left, from_up, from_corner = abs(estimate - left), abs(estimate - up), abs(estimate - corner)
            predicted = left if from_left <= from_up and from_left <= from_corner else up if from_up <= from_corner else corner
            line[index] = (line[index] + predicted) & 0xFF
    elif category != 0:
        raise ValueError(f"모르는 PNG 줄 필터 {category}")


def write_rgb_png(path: Path, width: int, rows: Iterable[bytes]) -> None:
    """@p rows 는 줄마다 `width * 3` 바이트(RGB)다."""
    row_list = list(rows)

    def chunk(category: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + category + data + struct.pack(">I", zlib.crc32(category + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, len(row_list), 8, 2, 0, 0, 0)
    raw = b"".join(b"\x00" + bytes(row) for row in row_list)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
