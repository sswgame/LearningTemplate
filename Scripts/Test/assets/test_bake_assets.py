"""
Scripts/Test/assets/test_bake_assets.py

에셋 굽는 명령(`bake_assets.py`) 검사 — 염색 마스크, 얼굴 마스크, 톤 곡선 LUT, HDRI 하늘 프리팹 글.

실행: python -X utf8 Scripts/Test/assets/test_bake_assets.py (CTest `Scripts.BakeAssets`).
"""

from __future__ import annotations

import json
import numpy as np
import re
import struct
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.image_files import DXGI_R8_UNORM, make_dds, read_png  # noqa: E402
from common.key_tables import ScriptMember  # noqa: E402
from assets import bake_assets as sky  # noqa: E402
from assets.asset_guid import make_meta_text, make_output_guid, parse_meta  # noqa: E402
from assets.bake_assets import (FEMALE_CHEEKS, FEMALE_EYES, FEMALE_LIPS, MALE_CHEEKS, SIZE, bake_blush, bake_flush_mask, bake_freckles, bake_mask, bake_spots, bake_strip,
                                convert_volume_strip, make_tone_lut_meta, rasterize, read_rgb9e5_volume)  # noqa: E402


# ------------------------------------------------------------------------------
# bake-dye-masks 회귀 검사. 금속 · 가죽 · 천 분류, 부품 UV 로 천을 정하는 덮어쓰기, 밝기 정규화와 PNG 줄 필터를 본다.
# ------------------------------------------------------------------------------
# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다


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

        def chunk(category: bytes, data: bytes) -> bytes:
            return struct.pack(">I", len(data)) + category + data + bytes(4)

        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.png"
            path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 3, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)))
            width, height, channels, texels = read_png(path)
        self.assertEqual((width, height, channels), (2, 3, 3))
        self.assertEqual(bytes(texels), bytes((10, 20, 30, 11, 21, 31, 11, 21, 31, 13, 23, 33, 12, 22, 32, 14, 24, 34)))


# ------------------------------------------------------------------------------
# bake-face-masks 회귀 검사. DDS 머리 크기와, 마스크의 볼 자리가 실제 UBC 메시의 얼굴 앞면에 놓이는지 본다.
# ------------------------------------------------------------------------------
_COMMON = Path(__file__).resolve().parents[3] / "Content" / "common"
_CHARACTERS = Path("models") / "quaternius" / "bodies"
_BODY_PROFILES = _COMMON / "resource" / "definitions" / "appearance" / "appearance.bodyprofiles.xml"
_FEMALE, _MALE = "superhero_female_full_body", "superhero_male_full_body"


def _value(texels: bytes, u: float, v: float) -> int:
    return texels[int(v * SIZE) * SIZE + int(u * SIZE)]


def _read_vertices(name: str) -> list[tuple[tuple[float, ...], tuple[float, ...]]]:
    """SWMS 압축 정점(32 B)의 위치와 UV(16 비트 정규화)다. 첫 정점은 파일 40 바이트 자리다(`MeshAssetFormat::kHeaderSize`)."""
    data = (_COMMON / "resource" / _CHARACTERS / f"{name}.mesh").read_bytes()
    count, stride = struct.unpack_from("<I", data, 8)[0], struct.unpack_from("<I", data, 16)[0]
    if data[:4] != b"SWMS" or stride != 32:
        raise AssertionError(f"{name}.mesh 의 형식이 바뀌었다(git lfs pull 도 확인한다)")
    vertices = []
    for index in range(count):
        start = 40 + stride * index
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


# ------------------------------------------------------------------------------
# bake-tone-lut 회귀 검사. 3D DDS(RGB9E5)를 읽어 띠로 옮기는 차례(가로 = 파랑 조각 × N + 빨강, 세로 = 초록)와 sRGB 부호화, 틀린 DDS 거절을 본다.
# ------------------------------------------------------------------------------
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
        self.assertEqual(created[2], (("type", '""LUT""'), ("sRGB", "true")))
        # 있던 서술은 GUID · 산출물 표 · 다른 예외를 지키고, 틀린 쓰임 · sRGB 를 고친다.
        guid = "0123456789abcdef0123456789abcdef"
        existing = make_meta_text("lut_tone_x.png", guid, (("type", '""Color""'), ("generateMips", "false"), ("sRGB", "false")),
                                  outputs=((".dds", "fedcba9876543210fedcba9876543210"),))
        kept = parse_meta(make_tone_lut_meta("lut_tone_x.png", existing))
        self.assertEqual(kept[0], guid)
        self.assertEqual(kept[2], (("type", '""LUT""'), ("sRGB", "true"), ("generateMips", "false")))
        self.assertEqual(kept[3], ((".dds", "fedcba9876543210fedcba9876543210"),))
        with self.assertRaises(ValueError):
            make_tone_lut_meta("lut_tone_x.png", "<NotMeta/>")

    def test_curve_strip_shape(self) -> None:
        list_row = bake_strip("aces", 4)
        self.assertEqual(len(list_row), 4)
        self.assertTrue(all(len(row) == 16 * 3 for row in list_row))


# ------------------------------------------------------------------------------
# make-sky-hdri-prefabs 회귀 검사. 다시 지은 프리팹이 커밋된 프리팹과 바이트까지 같다(에셋 칸은 `guid:` 참조, `_localID` 는 그대로).
# 처음 짓는 하늘은 .radiancemap 곁 .meta 를 새로 쓰고, 표에 줄이 없는 텍스처는 임포터가 줄 GUID 를 쓴다.
# ------------------------------------------------------------------------------
class SkyPrefabTest(unittest.TestCase):
    def test_rebuilt_prefabs_match_the_committed_bytes(self) -> None:
        list_prefab = sorted(sky._OUTPUT.glob("*.prefab.xml"))
        self.assertTrue(list_prefab)
        for prefab in list_prefab:
            with self.subTest(prefab=prefab.name):
                name = prefab.name[:-len(".prefab.xml")]
                committed = prefab.read_bytes().decode("utf-8")
                list_coefficient = [float(value) for value in re.findall(r"<item>([-0-9.]+)</item>", committed)]
                self.assertEqual(len(list_coefficient), 27)
                text = sky.make_prefab_text(name, list_coefficient, sky.read_texture_guid(sky._SOURCE / f"{name}.hdr.meta"),
                                            sky.ensure_radiance_map_guid(sky._OUTPUT / f"{name}.radiancemap"), sky.read_local_id(prefab))
                self.assertEqual(text, committed)

    def test_first_build_writes_the_radiance_map_meta_and_derives_the_texture_guid(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source_guid = "0123456789abcdef0123456789abcdef"
            source_meta = root / "new.hdr.meta"
            source_meta.write_text(make_meta_text("new.hdr", source_guid), encoding="utf-8")
            self.assertEqual(sky.read_texture_guid(source_meta), make_output_guid(source_guid, ".dds"))
            radiance_map = root / "new.radiancemap"
            guid = sky.ensure_radiance_map_guid(radiance_map)
            meta = parse_meta((root / "new.radiancemap.meta").read_text(encoding="utf-8"))
            self.assertEqual((meta[0], meta[1]), (guid, "new.radiancemap"))
            self.assertEqual(sky.ensure_radiance_map_guid(radiance_map), guid, "있던 .meta 의 GUID 를 지킨다")
            self.assertIsNone(sky.read_local_id(root / "new.prefab.xml"))
            self.assertNotIn(ScriptMember.Component._localID, sky.make_prefab_text("new", [0.0] * 27, "a" * 32, guid, None))
            with self.assertRaises(sky.CommandError):
                sky.read_texture_guid(root / "missing.hdr.meta")


if __name__ == "__main__":
    unittest.main()
