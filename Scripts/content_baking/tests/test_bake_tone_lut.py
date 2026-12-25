"""
bake-tone-lut 회귀 검사. 3D DDS(RGB9E5)를 읽어 띠로 옮기는 차례(가로 = 파랑 조각 × N + 빨강, 세로 = 초록)와 sRGB 부호화, 틀린 DDS 거절을 본다.

실행: python -X utf8 Scripts/content_baking/tests/test_bake_tone_lut.py (CTest 가 Scripts/*/tests/test_*.py 를 모두 돈다). 받은 파일을 읽지 않는다.
"""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from assets.asset_guid import make_meta_text, parse_meta  # noqa: E402
from content_baking.bake_tone_lut import bake_strip, convert_volume_strip, make_tone_lut_meta, read_rgb9e5_volume  # noqa: E402


def _pack_rgb9e5(red: int, green: int, blue: int, exponent: int) -> int:
    return red | (green << 9) | (blue << 18) | (exponent << 27)


def _make_dds(size: int, list_packed: list[int], dxgi_format: int = 67, dimension: int = 4) -> bytes:
    header = bytearray(124)
    struct.pack_into("<7I", header, 0, 124, 0, size, size, 0, size, 1)   # 크기 · 플래그 · 높이 · 너비 · 피치 · 깊이 · 밉
    header[80:84] = b"DX10"   # DDS_PIXELFORMAT.dwFourCC(머리 안 72 + 8)
    dx10 = struct.pack("<5I", dxgi_format, dimension, 0, 1, 0)
    return b"DDS " + bytes(header) + dx10 + struct.pack(f"<{len(list_packed)}I", *list_packed)


# 가수 256 · 지수 15 는 256 × 2^(15 - 24) = 0.5, 가수 511 · 지수 16 은 511/256 ≈ 2 다(자르면 1).
HALF = 256
EXPONENT_HALF = 15


class BakeToneLutTest(unittest.TestCase):
    def test_volume_maps_to_strip_order(self) -> None:
        # x(빨강) → y(초록) → z(파랑) 차례. 텍셀 (r=1, g=0, b=1) 만 빨강 0.5 이고 나머지는 0 이다.
        list_packed = [0] * 8
        list_packed[(1 * 2 + 0) * 2 + 1] = _pack_rgb9e5(HALF, 0, 0, EXPONENT_HALF)
        size, list_texel = read_rgb9e5_volume(_make_dds(2, list_packed))
        self.assertEqual(size, 2)
        self.assertEqual(list_texel[5], (0.5, 0.0, 0.0))
        list_row = convert_volume_strip(size, list_texel)
        self.assertEqual(len(list_row), 2)
        self.assertEqual(len(list_row[0]), 4 * 3)
        # 띠 가로 번호 = 파랑 1 × 2 + 빨강 1 = 3, 세로 = 초록 0. 0.5 의 sRGB 부호화는 0.7354 → 188.
        self.assertEqual(bytes(list_row[0][9:12]), bytes((188, 0, 0)))
        self.assertEqual(sum(list_row[0][:9]) + sum(list_row[1]), 0)

    def test_values_above_one_are_clamped(self) -> None:
        list_packed = [_pack_rgb9e5(511, 511, 511, 16)] * 8
        _, list_texel = read_rgb9e5_volume(_make_dds(2, list_packed))
        self.assertEqual(set(convert_volume_strip(2, list_texel)[1]), {255})

    def test_rejects_wrong_dds(self) -> None:
        with self.assertRaises(ValueError):
            read_rgb9e5_volume(_make_dds(2, [0] * 8, dxgi_format=28))
        with self.assertRaises(ValueError):
            read_rgb9e5_volume(_make_dds(2, [0] * 8, dimension=3))
        with self.assertRaises(ValueError):
            read_rgb9e5_volume(_make_dds(2, [0] * 7))
        with self.assertRaises(ValueError):
            read_rgb9e5_volume(b"PNG")

    def test_meta_declares_srgb_lut(self) -> None:
        # 새 서술은 쓰임 LUT 와 sRGB 를 든다 — 손으로 선언하지 않아도 톤 LUT 가 선형으로 구워지지 않는다.
        created = parse_meta(make_tone_lut_meta("lut_tone_x.png", None))
        self.assertIsNotNone(created)
        self.assertEqual(created[2], (("kind", '""LUT""'), ("sRGB", "true")))
        # 있던 서술은 GUID · 산출물 표 · 다른 예외를 지키고, 틀린 쓰임 · sRGB 를 고친다.
        guid = "0123456789abcdef0123456789abcdef"
        existing = make_meta_text("lut_tone_x.png", guid, (("kind", '""Color""'), ("generateMips", "false"), ("sRGB", "false")),
                                  outputs=((".dds", "fedcba9876543210fedcba9876543210"),))
        kept = parse_meta(make_tone_lut_meta("lut_tone_x.png", existing))
        self.assertEqual(kept[0], guid)
        self.assertEqual(kept[2], (("kind", '""LUT""'), ("sRGB", "true"), ("generateMips", "false")))
        self.assertEqual(kept[3], ((".dds", "fedcba9876543210fedcba9876543210"),))
        with self.assertRaises(ValueError):
            make_tone_lut_meta("lut_tone_x.png", "<NotMeta/>")

    def test_curve_strip_shape(self) -> None:
        list_row = bake_strip("aces", 4)
        self.assertEqual(len(list_row), 4)
        self.assertTrue(all(len(row) == 16 * 3 for row in list_row))


if __name__ == "__main__":
    unittest.main()
