"""
bake-face-masks 회귀 검사. DDS 머리 크기와, 마스크의 볼 자리가 실제 UBC 메시의 얼굴 앞면에 놓이는지 본다.

실행: python -X utf8 Scripts/content_baking/tests/test_bake_face_masks.py
"""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from common.dds import DXGI_R8_UNORM, make_dds  # noqa: E402
from content_baking.bake_face_masks import FEMALE_CHEEKS, FEMALE_EYES, FEMALE_LIPS, MALE_CHEEKS, SIZE, bake_blush, bake_flush_mask, bake_freckles, bake_spots  # noqa: E402

_CHARACTERS = Path(__file__).resolve().parents[3] / "Content" / "common" / "resource" / "models" / "quaternius" / "characters"


def _value(texels: bytes, u: float, v: float) -> int:
    return texels[int(v * SIZE) * SIZE + int(u * SIZE)]


def _read_vertices(name: str) -> list[tuple[tuple[float, ...], tuple[float, ...]]]:
    """SWMS 압축 정점(32 B)의 위치와 UV(16 비트 정규화)다. 첫 정점은 파일 44 바이트 자리다."""
    data = (_CHARACTERS / f"{name}.mesh").read_bytes()
    count, stride = struct.unpack_from("<I", data, 8)[0], struct.unpack_from("<I", data, 16)[0]
    if data[:4] != b"SWMS" or stride != 32:
        raise AssertionError(f"{name}.mesh 의 형식이 바뀌었다(git lfs pull 도 확인한다)")
    vertices = []
    for index in range(count):
        start = 44 + stride * index
        uv = tuple(value / 65535 for value in struct.unpack_from("<2H", data, start + 20))
        vertices.append((struct.unpack_from("<3f", data, start), uv))
    return vertices


class BakeFaceMasksTest(unittest.TestCase):
    def test_dds_has_148_byte_header(self) -> None:
        self.assertEqual(len(make_dds(4, [bytes(16)], DXGI_R8_UNORM)), 148 + 16)

    def test_flush_mask_keeps_weight_in_alpha(self) -> None:
        self.assertEqual(bake_flush_mask(bytes((0, 200))), bytes((255, 255, 255, 0, 255, 255, 255, 200)))

    def test_cheeks_are_on_the_face_of_the_body_mesh(self) -> None:
        for name, cheeks in (("superhero_female_full_body", FEMALE_CHEEKS), ("superhero_male_full_body", MALE_CHEEKS)):
            vertices = _read_vertices(name)
            top = max(position[1] for position, _ in vertices)
            for side, (u, v) in zip((1.0, -1.0), cheeks):
                position, uv = min(vertices, key=lambda vertex: (vertex[1][0] - u) ** 2 + (vertex[1][1] - v) ** 2)
                with self.subTest(mesh=name, side=side):
                    self.assertLess((uv[0] - u) ** 2 + (uv[1] - v) ** 2, 0.02**2)
                    self.assertTrue(top - 0.16 < position[1] < top - 0.08, position)  # 눈과 입 사이 높이
                    self.assertTrue(0.02 < position[0] * side < 0.08, position)  # 코 옆
                    self.assertLess(position[2], -0.06)  # 앞면(메시는 -Z 를 본다)

    def test_masks_peak_at_the_cheeks(self) -> None:
        for cheeks in (FEMALE_CHEEKS, MALE_CHEEKS):
            texels = bake_blush(cheeks)
            for u, v in cheeks:
                self.assertGreater(_value(texels, u, v), 200)

    def test_lips_and_eyes_are_on_the_female_face(self) -> None:
        vertices = _read_vertices("superhero_female_full_body")
        top = max(position[1] for position, _ in vertices)
        for spots in (FEMALE_LIPS, FEMALE_EYES):
            texels = bake_spots(spots)
            for u, v, _, _ in spots:
                position, uv = min(vertices, key=lambda vertex: (vertex[1][0] - u) ** 2 + (vertex[1][1] - v) ** 2)
                with self.subTest(u=u, v=v):
                    self.assertLess((uv[0] - u) ** 2 + (uv[1] - v) ** 2, 0.02**2)
                    self.assertTrue(top - 0.22 < position[1] < top - 0.07, position)  # 눈에서 입까지 높이
                    self.assertLess(position[2], -0.06)  # 앞면
                    self.assertGreater(_value(texels, u, v), 100)

    def test_freckles_are_deterministic_and_stay_on_the_female_cheeks(self) -> None:
        texels = bake_freckles()
        self.assertEqual(texels, bake_freckles())
        painted = [((index % SIZE) / SIZE, (index // SIZE) / SIZE) for index, value in enumerate(texels) if value > 0]
        self.assertGreater(len(painted), 100)
        for u, v in painted:
            self.assertLess(min((u - cheek_u) ** 2 + (v - cheek_v) ** 2 for cheek_u, cheek_v in FEMALE_CHEEKS), 0.05**2)


if __name__ == "__main__":
    unittest.main()
