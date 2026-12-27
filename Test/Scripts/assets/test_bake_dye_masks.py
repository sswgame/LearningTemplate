"""
bake-dye-masks 회귀 검사. 금속 · 가죽 · 천 분류, 부품 UV 로 천을 정하는 덮어쓰기, 밝기 정규화와 PNG 줄 필터를 본다.

실행: python -X utf8 Test/Scripts/assets/test_bake_dye_masks.py
"""

from __future__ import annotations

import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))

from common.image_files import read_png  # noqa: E402
from assets.bake_dye_masks import bake_mask, rasterize  # noqa: E402

# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다
import numpy as np  # noqa: E402


class BakeDyeMasksTest(unittest.TestCase):
    def test_regions_come_from_metallic_and_roughness(self) -> None:
        base = np.full((2, 2, 3), 100, np.uint8)
        orm = np.array([[[255, 255, 0], [255, 200, 0]], [[255, 160, 255], [255, 200, 0]]], np.uint8)
        forced = np.array([[False, False], [False, True]])
        mask = bake_mask(np, base, orm, forced, size=2)
        self.assertEqual(mask[0, 0, :3].tolist(), [255, 0, 0])   # 천
        self.assertEqual(mask[0, 1, :3].tolist(), [0, 255, 0])   # 가죽
        self.assertEqual(mask[1, 0, :3].tolist(), [0, 0, 255])   # 금속
        self.assertEqual(mask[1, 1, :3].tolist(), [255, 0, 0])   # 거칠기는 가죽이지만 부품 덮어쓰기로 천
        self.assertEqual(mask[..., 3].tolist(), [[128, 128], [128, 128]])   # 재질 안에서 밝기가 같으면 1.0 × 0.5

    def test_raster_fills_texel_center_inside(self) -> None:
        mask = np.zeros((4, 4), bool)
        rasterize(np, mask, np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]]), [[0, 1, 2]])
        self.assertTrue(mask[0, 0])
        self.assertFalse(mask[3, 3])

    def test_png_filters_are_reversed(self) -> None:
        # 2x3 RGB, 줄 필터 Sub(1) · Up(2) · Paeth(4)
        raw = bytes((1, 10, 20, 30, 1, 1, 1, 2, 1, 1, 1, 2, 2, 2, 4, 1, 1, 1, 1, 1, 1))

        def chunk(kind: bytes, data: bytes) -> bytes:
            return struct.pack(">I", len(data)) + kind + data + bytes(4)

        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.png"
            path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 3, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)))
            width, height, channels, texels = read_png(path)
        self.assertEqual((width, height, channels), (2, 3, 3))
        self.assertEqual(bytes(texels), bytes((10, 20, 30, 11, 21, 31, 11, 21, 31, 13, 23, 33, 12, 22, 32, 14, 24, 34)))


if __name__ == "__main__":
    unittest.main()
