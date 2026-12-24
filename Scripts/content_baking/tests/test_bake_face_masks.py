"""
bake-face-masks 회귀 검사. DDS 머리 크기와, 두 마스크가 볼 · 코 띠에만 값이 있고 눈 · 입 자리를 덮지 않는지 본다.

실행: python -X utf8 Scripts/content_baking/tests/test_bake_face_masks.py
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from common.dds import DXGI_R8_UNORM, make_dds  # noqa: E402
from content_baking.bake_face_masks import SIZE, bake_blush, bake_flush_mask, bake_freckles  # noqa: E402


def _value(texels: bytes, u: float, v: float) -> int:
    return texels[int(v * SIZE) * SIZE + int(u * SIZE)]


class BakeFaceMasksTest(unittest.TestCase):
    def test_dds_has_148_byte_header(self) -> None:
        self.assertEqual(len(make_dds(4, [bytes(16)], DXGI_R8_UNORM)), 148 + 16)

    def test_flush_mask_keeps_weight_in_alpha(self) -> None:
        self.assertEqual(bake_flush_mask(bytes((0, 200))), bytes((255, 255, 255, 0, 255, 255, 255, 200)))

    def test_blush_covers_cheeks(self) -> None:
        texels = bake_blush()
        self.assertGreater(_value(texels, 0.40, 0.54), 200)
        self.assertEqual(_value(texels, 0.5, 0.37), 0)   # 눈
        self.assertEqual(_value(texels, 0.5, 0.72), 0)   # 입

    def test_freckles_are_deterministic_and_leave_mouth_clear(self) -> None:
        texels = bake_freckles()
        self.assertEqual(texels, bake_freckles())
        self.assertGreater(sum(1 for value in texels if value > 0), 200)
        self.assertEqual(max(texels[int(0.65 * SIZE) * SIZE:]), 0)


if __name__ == "__main__":
    unittest.main()
