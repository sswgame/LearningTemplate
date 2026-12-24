"""
Scripts/common/png.py

8 비트 PNG 읽기 · 쓰기 한 곳. 톤 LUT 굽기 · 골든 비교 그림 · 염색 마스크 굽기가 함께 쓴다(쓰기는 RGB · 필터 없음).
"""

from __future__ import annotations

import struct
import zlib
from pathlib import Path
from typing import Iterable


def read_png(path: Path) -> tuple[int, int, int, bytearray]:
    """8 비트 RGB · RGBA(비월 없음) PNG 를 (너비, 높이, 채널 수, 줄 순서 텍셀)로 읽는다. 다른 형식은 `ValueError` 다."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: PNG 가 아니다(LFS 포인터면 `git lfs pull`)")
    at, header, compressed = 8, b"", bytearray()
    while at < len(data):
        length = struct.unpack_from(">I", data, at)[0]
        kind = data[at + 4:at + 8]
        if kind == b"IHDR":
            header = data[at + 8:at + 8 + length]
        elif kind == b"IDAT":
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


def _decode_filter(kind: int, line: bytearray, above: bytearray, channels: int) -> None:
    """PNG 줄 필터(0 None · 1 Sub · 2 Up · 3 Average · 4 Paeth)를 제자리에서 되돌린다."""
    if kind == 1:
        for index in range(channels, len(line)):
            line[index] = (line[index] + line[index - channels]) & 0xFF
    elif kind == 2:
        for index in range(len(line)):
            line[index] = (line[index] + above[index]) & 0xFF
    elif kind == 3:
        for index in range(len(line)):
            left = line[index - channels] if index >= channels else 0
            line[index] = (line[index] + ((left + above[index]) >> 1)) & 0xFF
    elif kind == 4:
        for index in range(len(line)):
            left = line[index - channels] if index >= channels else 0
            corner = above[index - channels] if index >= channels else 0
            up = above[index]
            estimate = left + up - corner
            from_left, from_up, from_corner = abs(estimate - left), abs(estimate - up), abs(estimate - corner)
            predicted = left if from_left <= from_up and from_left <= from_corner else up if from_up <= from_corner else corner
            line[index] = (line[index] + predicted) & 0xFF
    elif kind != 0:
        raise ValueError(f"모르는 PNG 줄 필터 {kind}")


def write_rgb_png(path: Path, width: int, rows: Iterable[bytes]) -> None:
    """@p rows 는 줄마다 `width * 3` 바이트(RGB)다."""
    list_row = list(rows)

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, len(list_row), 8, 2, 0, 0, 0)
    raw = b"".join(b"\x00" + bytes(row) for row in list_row)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
