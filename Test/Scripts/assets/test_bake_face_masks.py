"""
bake-face-masks 회귀 검사. DDS 머리 크기와, 마스크의 볼 자리가 실제 UBC 메시의 얼굴 앞면에 놓이는지 본다.

실행: python -X utf8 Test/Scripts/assets/test_bake_face_masks.py
"""

from __future__ import annotations

import json
import struct
import sys
import unittest
import xml.etree.ElementTree as ElementTree
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))

from common.image_files import DXGI_R8_UNORM, make_dds  # noqa: E402
from assets.bake_face_masks import FEMALE_CHEEKS, FEMALE_EYES, FEMALE_LIPS, MALE_CHEEKS, SIZE, bake_blush, bake_flush_mask, bake_freckles, bake_spots  # noqa: E402

_COMMON = Path(__file__).resolve().parents[3] / "Content" / "common"
_CHARACTERS = Path("models") / "quaternius" / "bodies"
_BODY_PROFILES = _COMMON / "resource" / "definitions" / "appearance" / "appearance.bodyprofiles.xml"
_FEMALE, _MALE = "superhero_female_full_body", "superhero_male_full_body"


def _value(texels: bytes, u: float, v: float) -> int:
    return texels[int(v * SIZE) * SIZE + int(u * SIZE)]


def _read_vertices(name: str) -> list[tuple[tuple[float, ...], tuple[float, ...]]]:
    """SWMS 압축 정점(32 B)의 위치와 UV(16 비트 정규화)다. 첫 정점은 파일 44 바이트 자리다."""
    data = (_COMMON / "resource" / _CHARACTERS / f"{name}.mesh").read_bytes()
    count, stride = struct.unpack_from("<I", data, 8)[0], struct.unpack_from("<I", data, 16)[0]
    if data[:4] != b"SWMS" or stride != 32:
        raise AssertionError(f"{name}.mesh 의 형식이 바뀌었다(git lfs pull 도 확인한다)")
    vertices = []
    for index in range(count):
        start = 44 + stride * index
        uv = tuple(value / 65535 for value in struct.unpack_from("<2H", data, start + 20))
        vertices.append((struct.unpack_from("<3f", data, start), uv))
    return vertices


def _read_front_depth(name: str) -> float:
    """원본 glTF 에서 눈 조각의 가운데 z 다. 얼굴 앞면의 부호를 축 가정이 아니라 눈의 자리로 정한다."""
    document = json.loads((_COMMON / "raw" / _CHARACTERS / f"{name}.gltf").read_text(encoding="utf-8"))
    for mesh in document["meshes"]:
        for primitive in mesh["primitives"]:
            if document["materials"][primitive["material"]]["name"] == "MI_Eyes":
                accessor = document["accessors"][primitive["attributes"]["POSITION"]]
                return (accessor["min"][2] + accessor["max"][2]) / 2
    raise AssertionError(f"{name}.gltf 에 눈 조각(MI_Eyes)이 없다")


def _read_flow_paths(profile_id: str) -> dict[str, list[tuple[float, float]]]:
    root = ElementTree.parse(_BODY_PROFILES).getroot()
    fluids = root.find(f"BodyProfile[@id='{profile_id}']").findall("Fluid")
    return {fluid.get("name"): [tuple(map(float, point.split())) for point in fluid.get("path").split(";")] for fluid in fluids}


class BakeFaceMasksTest(unittest.TestCase):
    def _expect_on_face(self, name: str, vertices: list, u: float, v: float) -> tuple[float, ...]:
        """그 UV 의 정점이 눈과 같은 쪽 얼굴 표면에 있는지 보고 자리를 낸다."""
        position, uv = min(vertices, key=lambda vertex: (vertex[1][0] - u) ** 2 + (vertex[1][1] - v) ** 2)
        front = _read_front_depth(name)
        self.assertLess((uv[0] - u) ** 2 + (uv[1] - v) ** 2, 0.02**2)
        self.assertGreater(position[2] * (1.0 if front > 0.0 else -1.0), 0.04, position)
        return position

    def test_dds_has_148_byte_header(self) -> None:
        self.assertEqual(len(make_dds(4, [bytes(16)], DXGI_R8_UNORM)), 148 + 16)

    def test_flush_mask_keeps_weight_in_alpha(self) -> None:
        self.assertEqual(bake_flush_mask(bytes((0, 200))), bytes((255, 255, 255, 0, 255, 255, 255, 200)))

    def test_cheeks_are_on_the_face_of_the_body_mesh(self) -> None:
        for name, cheeks in ((_FEMALE, FEMALE_CHEEKS), (_MALE, MALE_CHEEKS)):
            vertices = _read_vertices(name)
            top = max(position[1] for position, _ in vertices)
            for side, (u, v) in zip((1.0, -1.0), cheeks):
                with self.subTest(mesh=name, side=side):
                    position = self._expect_on_face(name, vertices, u, v)
                    self.assertTrue(top - 0.18 < position[1] < top - 0.12, position)  # 눈과 입 사이 높이
                    self.assertTrue(0.02 < position[0] * side < 0.08, position)  # 코 옆

    def test_masks_peak_at_the_cheeks(self) -> None:
        for cheeks in (FEMALE_CHEEKS, MALE_CHEEKS):
            texels = bake_blush(cheeks)
            for u, v in cheeks:
                self.assertGreater(_value(texels, u, v), 200)

    def test_lips_and_eyes_are_on_the_female_face(self) -> None:
        vertices = _read_vertices(_FEMALE)
        top = max(position[1] for position, _ in vertices)
        for spots, low, high in ((FEMALE_LIPS, 0.20, 0.16), (FEMALE_EYES, 0.13, 0.09)):
            texels = bake_spots(spots)
            for u, v, _, _ in spots:
                with self.subTest(u=u, v=v):
                    position = self._expect_on_face(_FEMALE, vertices, u, v)
                    self.assertTrue(top - low < position[1] < top - high, position)
                    self.assertGreater(_value(texels, u, v), 100)

    def test_fluid_paths_run_down_the_face(self) -> None:
        for name, profile_id in ((_FEMALE, "HumanoidFluids"), (_MALE, "HumanoidFluidsMale")):
            vertices = _read_vertices(name)
            for fluid, path in _read_flow_paths(profile_id).items():
                with self.subTest(mesh=name, fluid=fluid):
                    heights = [self._expect_on_face(name, vertices, u, v)[1] for u, v in path]
                    self.assertEqual(heights, sorted(heights, reverse=True))

    def test_freckles_are_deterministic_and_stay_on_the_female_cheeks(self) -> None:
        texels = bake_freckles()
        self.assertEqual(texels, bake_freckles())
        painted = [((index % SIZE) / SIZE, (index // SIZE) / SIZE) for index, value in enumerate(texels) if value > 0]
        self.assertGreater(len(painted), 100)
        for u, v in painted:
            self.assertLess(min((u - cheek_u) ** 2 + (v - cheek_v) ** 2 for cheek_u, cheek_v in FEMALE_CHEEKS), 0.05**2)


if __name__ == "__main__":
    unittest.main()
