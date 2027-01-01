"""
Scripts/assets/bake_assets.py

원본 · 식에서 에셋을 굽는 명령 — 염색 마스크, 얼굴 마스크, 톤 곡선 LUT, HDRI 하늘 프리팹. numpy 는 굽는 함수 안에서만 들인다(글만 보는 테스트는 numpy 없이 돈다).
면광원 LTC 표(`make_ltc_table.py`)는 모듈을 읽을 때 numpy 가 있어야 하고 작업 프로세스가 그 모듈을 다시 읽으므로 따로 둔다.
"""

from __future__ import annotations

import argparse
import json
import math
import random
import re
import struct
from pathlib import Path
from types import ModuleType
from typing import Callable, Iterator, Sequence, TYPE_CHECKING

from common.command_output import output
from common.image_files import DXGI_R8G8B8A8_UNORM, DXGI_R8_UNORM, make_dds, read_png, write_rgb_png
from common.key_tables import SchemaKey, ScriptMember
from common.project_paths import get_project_root
from common.run_process import ExitCode
from common.script_command import Command, CommandError, ScriptContext
from assets.asset_guid import GUID_REFERENCE_PREFIX, META_EXTENSION, create_guid, make_meta_text, make_output_guid, parse_meta, read_source_bytes, write_with_identity

if TYPE_CHECKING:
    import numpy as np   # 형식 주석만 — 굽는 함수만 numpy 를 들인다. 글만 보는 테스트(프리팹 글 · 인자)는 numpy 없이 돈다


# ------------------------------------------------------------------------------
# 옷 아틀라스의 염색 마스크(`BakeDyeMasksCommand`)
# ------------------------------------------------------------------------------
_TEXTURE_FOLDER = "Content/common/raw/textures/quaternius/outfits"
_MODEL_FOLDER = "Content/common/raw/models/quaternius/outfits"
_OUTPUT_FOLDER = "Content/common/resource/textures/dye"
# 옷 → ORM 과 상관없이 천인 부품
_CLOTH_PARTS_BY_OUTFIT: dict[str, tuple[str, ...]] = {"ranger": (), "peasant": ("legs",)}
_SIZE = 1024
_METAL_ABOVE = 0.5
_LEATHER_ROUGHNESS_BELOW = 0.98
_PADDING_TEXELS = 8


def rasterize(np: ModuleType, mask: np.ndarray, uv: np.ndarray, triangles: np.ndarray) -> None:
    """UV(0..1) 삼각형을 @p mask(HxW bool)에 칠한다(텍셀 중심이 안이면)."""
    size = mask.shape[0]
    for triangle in triangles:
        p = uv[triangle] * size
        lo = np.clip(np.floor(p.min(0)).astype(int), 0, size - 1)
        hi = np.clip(np.ceil(p.max(0)).astype(int), 0, size - 1)
        ys, xs = np.mgrid[lo[1]:hi[1] + 1, lo[0]:hi[0] + 1]
        edges = [(p[(i + 1) % 3][0] - p[i][0]) * (ys + 0.5 - p[i][1]) - (p[(i + 1) % 3][1] - p[i][1]) * (xs + 0.5 - p[i][0]) for i in range(3)]
        inside = ((edges[0] >= 0) & (edges[1] >= 0) & (edges[2] >= 0)) | ((edges[0] <= 0) & (edges[1] <= 0) & (edges[2] <= 0))
        mask[ys[inside], xs[inside]] = True


def _read_triangles(np: ModuleType, gltf: Path, material_word: str) -> Iterator[tuple[np.ndarray, np.ndarray]]:
    """glTF 에서 머티리얼 이름에 @p material_word 가 든 프리미티브의 (UV Nx2, 삼각형 번호 Mx3)를 차례로 낸다."""
    document = json.loads(read_source_bytes(gltf))
    data = read_source_bytes(gltf.parent / document["buffers"][0]["uri"])

    def read(index: int) -> np.ndarray:
        accessor = document["accessors"][index]
        view = document["bufferViews"][accessor["bufferView"]]
        category = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}[accessor["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2}[accessor["type"]] * category().itemsize
        start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        stride = view.get("byteStride") or width
        rows = b"".join(data[start + i * stride:start + i * stride + width] for i in range(accessor["count"]))
        return np.frombuffer(rows, category).reshape(accessor["count"], -1)

    for mesh in document["meshes"]:
        for primitive in mesh["primitives"]:
            if material_word in document["materials"][primitive["material"]]["name"].lower():
                yield read(primitive["attributes"]["TEXCOORD_0"]), read(primitive["indices"]).reshape(-1, 3)


def _cover_parts(np: ModuleType, models: Path, outfit: str, parts: tuple[str, ...], size: int) -> np.ndarray:
    """@p parts 가 쓰는 UV 와 그 여백(밉 · 필터가 번지는 자리)을 참으로 둔다. 다른 부품의 UV 는 넘지 않는다."""
    own, other = np.zeros((size, size), bool), np.zeros((size, size), bool)
    for sex in ("male", "female"):
        for part in ("body", "arms", "legs", "feet"):
            for uv, triangles in _read_triangles(np, models / sex / f"{sex}_{outfit}_{part}.gltf", outfit):
                rasterize(np, own if part in parts else other, uv, triangles)
    grown = own.copy()
    for _ in range(_PADDING_TEXELS):
        grown[1:] |= grown[:-1].copy()
        grown[:-1] |= grown[1:].copy()
        grown[:, 1:] |= grown[:, :-1].copy()
        grown[:, :-1] |= grown[:, 1:].copy()
    return own | (grown & ~other)


def bake_mask(np: ModuleType, base: np.ndarray, orm: np.ndarray, forced_cloth: np.ndarray, size: int = _SIZE) -> np.ndarray:
    """sRGB 색 · 선형 ORM(HxWx3 uint8)에서 `_dyeMask` 텍셀(size x size x 4)을 낸다. 분류는 원본 해상도에서 하고 상자 평균으로 줄여 경계가 덮임 값이 된다."""
    metal = orm[..., 2] > _METAL_ABOVE * 255
    leather = ~metal & ~forced_cloth & (orm[..., 1] < _LEATHER_ROUGHNESS_BELOW * 255)
    regions = (~metal & ~leather, leather, metal)
    value = base.astype(np.float32) / 255.0
    linear = np.where(value <= 0.04045, value / 12.92, ((value + 0.055) / 1.055) ** 2.4)
    luminance = linear @ np.array((0.2126, 0.7152, 0.0722), dtype=np.float32)
    shade = np.zeros_like(luminance)
    for region in regions:
        if region.any():
            shade[region] = np.sqrt(luminance[region] / max(float(luminance[region].mean()), 1e-6))
    planes = [region.astype(np.float32) for region in regions] + [np.minimum(shade * 0.5, 1.0)]
    factor = luminance.shape[0] // size
    averaged = np.stack(planes, axis=-1).reshape(size, factor, size, factor, 4).mean(axis=(1, 3))
    return np.rint(averaged * 255.0).astype(np.uint8)


def _make_mips(np: ModuleType, mask: np.ndarray) -> list[bytes]:
    levels = [mask]
    while levels[-1].shape[0] > 1:
        top = levels[-1].astype(np.uint32)
        half = top.shape[0] // 2
        levels.append(((top.reshape(half, 2, half, 2, 4).sum(axis=(1, 3)) + 2) // 4).astype(np.uint8))
    return [level.tobytes() for level in levels]


def _preview_dyed(np: ModuleType, base: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """셰이더의 식으로 천 파랑 · 가죽 빨강 · 금속 금색을 칠한 sRGB 그림(눈 확인용)."""
    value = base / 255.0
    linear = np.where(value <= 0.04045, value / 12.92, ((value + 0.055) / 1.055) ** 2.4)
    coverage = mask[..., :3] / 255.0
    dyes = np.array(((0.05, 0.12, 0.45), (0.45, 0.04, 0.04), (0.9, 0.6, 0.12)))
    linear = linear * (1.0 - np.minimum(coverage.sum(-1, keepdims=True), 1.0)) + (coverage @ dyes) * (mask[..., 3:] / 255.0 * 2.0)
    linear = np.clip(linear, 0.0, 1.0)
    return np.where(linear <= 0.0031308, linear * 12.92, 1.055 * linear ** (1 / 2.4) - 0.055) * 255.0


class BakeDyeMasksCommand(Command):
    """
    옷 아틀라스의 염색 마스크(`_dyeMask`, RGBA8 선형)를 원본(색 · ORM PNG, 부품 glTF 의 UV)에서 DDS 로 굽는다. 원본이 CC0 라 결과도 CC0 다.

    R 천 · G 가죽 · B 금속의 덮임이고, A 는 그 재질 평균에 견준 밝기의 제곱근 × 0.5 다. 셰이더는 염색 색에 A × 2 를 곱해 원래 색이 어두운 천에도 고른 색이 나오고
    주름 · 두 톤은 남는다(제곱근은 검은 튜닉과 밝은 망토의 차이를 좁힌다).

    금속은 ORM B(금속성), 가죽은 ORM G(거칠기)가 1.0 보다 낮은 곳이다. 농부 바지는 거칠기가 가죽과 같게 칠해져 있어 다리 부품의 UV 를 천으로 둔다.

      py -3 -m Scripts bake-dye-masks
    """

    name = "bake-dye-masks"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--preview", type=Path, help="원본 | 재질 색 | 염색 결과를 나란히 놓은 PNG 를 쓸 폴더")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        import numpy as np  # 굽는 명령만 numpy 를 쓴다

        out_folder = context.root / _OUTPUT_FOLDER
        out_folder.mkdir(parents=True, exist_ok=True)
        for outfit, cloth_parts in _CLOTH_PARTS_BY_OUTFIT.items():
            images = []
            for suffix in ("base_color", "orm"):
                width, height, channels, texels = read_png(context.root / _TEXTURE_FOLDER / f"t_{outfit}_{suffix}.png")
                images.append(np.frombuffer(bytes(texels), dtype=np.uint8).reshape(height, width, channels)[..., :3])
            size = images[0].shape[0]
            forced = _cover_parts(np, context.root / _MODEL_FOLDER, outfit, cloth_parts, size) if cloth_parts else np.zeros((size, size), bool)
            mask = bake_mask(np, images[0], images[1], forced)
            (out_folder / f"t_{outfit}_dye_mask.dds").write_bytes(make_dds(_SIZE, _make_mips(np, mask), DXGI_R8G8B8A8_UNORM))
            share = " · ".join(f"{name} {mask[..., index].mean() / 255:.0%}" for index, name in enumerate(("천", "가죽", "금속")))
            output.detail(f"t_{outfit}_dye_mask.dds ({_SIZE}x{_SIZE}): {share}")
            if args.preview is not None:
                args.preview.mkdir(parents=True, exist_ok=True)
                base = images[0][::size // _SIZE, ::size // _SIZE].astype(np.float32)
                tint = mask[..., :3].astype(np.float32)  # 천 빨강 · 가죽 초록 · 금속 파랑
                picture = np.concatenate((base, tint, _preview_dyed(np, base, mask)), axis=1).astype(np.uint8)
                write_rgb_png(args.preview / f"{outfit}_dye_preview.png", picture.shape[1], (row.tobytes() for row in picture))
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 피부 층의 얼굴 마스크(`BakeFaceMasksCommand`)
# ------------------------------------------------------------------------------
SIZE = 256
# 두 볼 가운데(UV). 메시의 x+ 쪽 섬, x- 쪽 섬 차례다.
FEMALE_CHEEKS = ((0.124, 0.232), (0.242, 0.232))
MALE_CHEEKS = ((0.103, 0.239), (0.202, 0.239))
# 입술 · 윗눈꺼풀 속눈썹 선의 타원 (u, v, 반지름 u, 반지름 v).
FEMALE_LIPS = ((0.183, 0.257, 0.028, 0.018),)
FEMALE_EYES = ((0.133, 0.166, 0.016, 0.006), (0.233, 0.166, 0.016, 0.006))


def bake_spots(spots: tuple[tuple[float, float, float, float], ...], size: int = SIZE) -> bytes:
    """타원 가운데에서 부드럽게 옅어진다."""
    texels = bytearray(size * size)
    for row in range(size):
        for column in range(size):
            u, v = (column + 0.5) / size, (row + 0.5) / size
            strength = 0.0
            for center_u, center_v, radius_u, radius_v in spots:
                distance = math.hypot((u - center_u) / radius_u, (v - center_v) / radius_v)
                strength = max(strength, max(0.0, 1.0 - distance * distance) ** 2)
            texels[row * size + column] = round(strength * 255)
    return bytes(texels)


def bake_blush(cheeks: tuple[tuple[float, float], ...] = FEMALE_CHEEKS, size: int = SIZE) -> bytes:
    """볼 가운데의 타원 둘이다."""
    return bake_spots(tuple((u, v, 0.034, 0.028) for u, v in cheeks), size)


def bake_freckles(size: int = SIZE, count: int = 140, seed: int = 7) -> bytes:
    """여성 얼굴의 두 볼 위쪽에 크기 · 진하기가 다른 점을 뿌린다."""
    generator = random.Random(seed)
    texels = bytearray(size * size)
    for index in range(count):
        cheek_u, cheek_v = FEMALE_CHEEKS[index % len(FEMALE_CHEEKS)]
        center_u = generator.gauss(cheek_u, 0.011) * size
        center_v = generator.gauss(cheek_v - 0.008, 0.007) * size
        radius = generator.uniform(0.5, 1.1) * size / SIZE
        value = generator.uniform(0.45, 1.0)
        for row in range(max(0, int(center_v - radius)), min(size, int(center_v + radius) + 2)):
            for column in range(max(0, int(center_u - radius)), min(size, int(center_u + radius) + 2)):
                coverage = max(0.0, min(1.0, radius - math.hypot(column + 0.5 - center_u, row + 0.5 - center_v) + 0.5))
                texels[row * size + column] = max(texels[row * size + column], round(coverage * value * 255))
    return bytes(texels)


def bake_flush_mask(weights: bytes) -> bytes:
    """`_maskMap` 이다. R(코트) · G(무늬) · B(두께)는 맵이 없을 때와 같은 흰색이고 A 가 홍조 자리다."""
    return b"".join(bytes((255, 255, 255, weight)) for weight in weights)


class BakeFaceMasksCommand(Command):
    """
    피부 층의 얼굴 마스크(주근깨 · 홍조 · 립스틱 · 마스카라)와 피부 머티리얼의 `_maskMap`(실시간 홍조 자리, RGBA8)을 DDS 로 굽는다. 그림은 이 스크립트의 식만으로 만드는 자체 제작 CC0 다.

    좌표는 UBC 전신 메시(superhero_{female,male}_full_body)의 정점에서 잰 피부 UV 다. 메시는 +Z 를 보고(눈 · 눈썹 조각이 +Z 에 있다), 얼굴은 u 가 좌우 대칭인 섬 하나다(가운데 u: 여성 0.183, 남성 0.153). v 는 아래로 갈수록 크다.
    남녀의 섬 자리가 달라 `_maskMap` 은 남녀 따로 굽는다. 피부 층 마스크(주근깨 · 홍조 · 립스틱 · 마스카라)는 남녀가 한 장을 같이 써 여성 얼굴에 맞춘다.
    난수 씨앗이 고정이라 같은 바이트가 나온다.

      py -3 -m Scripts bake-face-masks --out Content/common/resource/textures/makeup
    """

    name = "bake-face-masks"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--out", type=Path, required=True, help="마스크 DDS 를 쓸 폴더")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        args.out.mkdir(parents=True, exist_ok=True)
        layers = (("freckles", bake_freckles()), ("blush", bake_blush()), ("lipstick", bake_spots(FEMALE_LIPS)), ("mascara", bake_spots(FEMALE_EYES)))
        for name, texels in layers:
            (args.out / f"{name}.dds").write_bytes(make_dds(SIZE, [texels], DXGI_R8_UNORM))
        # face_flush 는 볼의 홍조 자리(여성), face_flush_male 은 남성, no_flush 는 얼굴이 아닌 살(팔 · 손)이다
        masks = (("face_flush", bake_blush()), ("face_flush_male", bake_blush(MALE_CHEEKS)), ("no_flush", bytes(SIZE * SIZE)))
        for name, weights in masks:
            (args.out / f"{name}.dds").write_bytes(make_dds(SIZE, [bake_flush_mask(weights)], DXGI_R8G8B8A8_UNORM))
        output.detail(f"{args.out}: {' · '.join(name for name, _ in layers + masks)} ({SIZE}x{SIZE})")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 톤 곡선 LUT 를 굽는다(`BakeToneLutCommand`)
# ------------------------------------------------------------------------------
# e = 1 은 무한대 장면 값이다 — 마지막 텍셀은 이 값으로 풀어 곡선의 어깨 끝을 담는다(두 곡선 모두 이미 1 에 닿았다).
_MAX_STIMULUS = 1.0e4

# 톤 LUT 원본이 .meta 에 선언하는 임포트 예외 — 쓰임 LUT(Config/Editor/TextureImportConfig.json 의 types)에 sRGB 를 켠다.
# 값은 서술에 적히는 글 그대로다(JSON 글 값은 C++ 글 칸 쓰기처럼 따옴표를 한 겹 더 두른다).
_TONE_LUT_OVERRIDES = (("type", '""LUT""'), ("sRGB", "true"))


def make_tone_lut_meta(file_name: str, existing_text: str | None) -> str:
    """톤 LUT 원본 @p file_name 의 .meta 글. 있던 서술은 GUID · 원본 자리 · 산출물 표 · 리맵 · 다른 예외를 지키고 쓰임 · sRGB 두 칸만 정한다.
    손으로 선언하지 않아도 톤 LUT 가 선형으로 구워지지 않게 굽는 도구가 적는다. 읽지 못하는 서술은 ValueError."""
    from assets.asset_guid import create_guid, make_meta_text, parse_meta   # 쓸 때만 — 콘텐츠 뿌리 표를 읽는다
    if existing_text is None:
        return make_meta_text(file_name, create_guid(), _TONE_LUT_OVERRIDES)
    meta = parse_meta(existing_text)
    if meta is None:
        raise ValueError(f"{file_name}.meta 를 읽지 못했다 — 손으로 고친 뒤 다시 굽는다")
    guid, source, overrides, outputs, remaps = meta
    set_declared = {key for key, _ in _TONE_LUT_OVERRIDES}
    kept = tuple((key, value) for key, value in overrides if key not in set_declared)
    return make_meta_text(file_name, guid, _TONE_LUT_OVERRIDES + kept, source, outputs, remaps)

# AgX 기본 행렬(GLSL 열 차례 그대로 — 결과 채널 i = sum_j value[j] * MATRIX[j][i]) · log2 범위 · 대비 다항식. display_encode.hlsli applyAgx 와 같다.
_AGX_INSET = ((0.842479062253094, 0.0423282422610123, 0.0423756549057051),
              (0.0784335999999992, 0.878468636469772, 0.0784336),
              (0.0792237451477643, 0.0791661274605434, 0.879142973793104))
_AGX_OUTSET = ((1.19687900512017, -0.0528968517574562, -0.0529716355144438),
               (-0.0980208811401368, 1.15190312990417, -0.0980434501171241),
               (-0.0990297440797205, -0.0989611768448433, 1.15107367264116))
_AGX_MIN_EV = -12.47393
_AGX_MAX_EV = 4.026069


def _saturate(value: float) -> float:
    return min(max(value, 0.0), 1.0)


def _multiply_row(value: tuple[float, float, float], matrix: tuple[tuple[float, float, float], ...]) -> tuple[float, float, float]:
    """HLSL `mul( 행벡터, 행렬 )` 이다."""
    return tuple(sum(value[row] * matrix[row][column] for row in range(3)) for column in range(3))   # type: ignore[return-value]


def _encode_srgb(linear: float) -> float:
    """sRGB 전달 함수(IEC 61966-2-1)다. common.hlsli CommonMath::encodeSRGB 와 같다."""
    value = _saturate(linear)
    return value * 12.92 if value <= 0.0031308 else 1.055 * value ** (1.0 / 2.4) - 0.055


def _apply_aces_fit(color: tuple[float, float, float]) -> tuple[float, float, float]:
    """Narkowicz 2015 ACES 피팅의 선형 결과를 sRGB 로 부호화한 신호다."""
    def channel(x: float) -> float:
        return _encode_srgb((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14))
    return tuple(channel(x) for x in color)   # type: ignore[return-value]


def _apply_agx(color: tuple[float, float, float]) -> tuple[float, float, float]:
    """AgX 기본 곡선 — 다항식 결과가 sRGB 꼴 신호라 역행렬만 건다."""
    inset = _multiply_row(tuple(max(x, 0.0) for x in color), _AGX_INSET)   # type: ignore[arg-type]

    def contrast(x: float) -> float:
        value = (min(max(math.log2(max(x, 1.0e-10)), _AGX_MIN_EV), _AGX_MAX_EV) - _AGX_MIN_EV) / (_AGX_MAX_EV - _AGX_MIN_EV)
        x2 = value * value
        x4 = x2 * x2
        return 15.5 * x4 * x2 - 40.14 * x4 * value + 31.96 * x4 - 6.868 * x2 * value + 0.4298 * x2 + 0.1191 * value - 0.00232
    return tuple(_saturate(x) for x in _multiply_row(tuple(contrast(x) for x in inset), _AGX_OUTSET))   # type: ignore[arg-type]


_CURVES = {"aces": _apply_aces_fit, "agx": _apply_agx}


def _decode_stimulus(encoded: float) -> float:
    """`x / (x + 1)` 의 역이다."""
    return _MAX_STIMULUS if encoded >= 1.0 else encoded / (1.0 - encoded)


def _to_strip(size: int, texel: Callable[[int, int, int], tuple[float, float, float]]) -> list[bytearray]:
    """LUT 띠의 행(위에서 아래, 초록 0 부터)을 RGB8 로 돌려준다. @p texel 은 (빨강, 초록, 파랑) 번호의 [0,1] sRGB 부호화 값이다."""
    list_row: list[bytearray] = []
    for green in range(size):
        row = bytearray()
        for blue in range(size):
            for red in range(size):
                row.extend(int(round(_saturate(value) * 255.0)) for value in texel(red, green, blue))
        list_row.append(row)
    return list_row


def bake_strip(curve: str, size: int) -> list[bytearray]:
    """공개 식 곡선 @p curve 의 띠다."""
    apply = _CURVES[curve]
    return _to_strip(size, lambda red, green, blue: apply(tuple(_decode_stimulus(index / (size - 1)) for index in (red, green, blue))))   # type: ignore[arg-type]


_DDS_HEADER_SIZE = 4 + 124 + 20   # 'DDS ' + DDS_HEADER + DDS_HEADER_DXT10
_DXGI_R9G9B9E5 = 67   # DXGI_FORMAT_R9G9B9E5_SHAREDEXP
_DDS_DIMENSION_TEXTURE3D = 4


def _decode_rgb9e5(packed: int) -> tuple[float, float, float]:
    """DXGI R9G9B9E5_SHAREDEXP 한 텍셀이다(가수 9 비트 셋, 공유 지수 5 비트, 바이어스 15)."""
    scale = 2.0 ** ((packed >> 27) - 15 - 9)
    return ((packed & 0x1FF) * scale, ((packed >> 9) & 0x1FF) * scale, ((packed >> 18) & 0x1FF) * scale)


def read_rgb9e5_volume(data: bytes) -> tuple[int, list[tuple[float, float, float]]]:
    """한 변 N 의 RGB9E5 3D DDS(Tony McMapface 의 `shader/tony_mc_mapface.dds`)를 (N, 선형 텍셀 목록) 으로 읽는다. 차례는 x(빨강) → y(초록) → z(파랑)."""
    if len(data) < _DDS_HEADER_SIZE or data[:4] != b"DDS " or data[84:88] != b"DX10":
        raise ValueError("DX10 머리가 있는 DDS 가 아니다")
    height, width = struct.unpack_from("<2I", data, 12)
    depth = struct.unpack_from("<I", data, 24)[0]
    dxgi_format, dimension = struct.unpack_from("<2I", data, 128)
    if dxgi_format != _DXGI_R9G9B9E5 or dimension != _DDS_DIMENSION_TEXTURE3D:
        raise ValueError(f"RGB9E5 3D 텍스처가 아니다(DXGI {dxgi_format}, 차원 {dimension})")
    if not width == height == depth or width < 2:
        raise ValueError(f"한 변이 같은 정육면체 LUT 가 아니다({width}x{height}x{depth})")
    count = width ** 3
    if len(data) < _DDS_HEADER_SIZE + count * 4:
        raise ValueError("텍셀이 모자란다")
    return width, [_decode_rgb9e5(packed) for packed in struct.unpack_from(f"<{count}I", data, _DDS_HEADER_SIZE)]


def convert_volume_strip(size: int, list_texel: list[tuple[float, float, float]]) -> list[bytearray]:
    """선형 출력 3D LUT 를 띠로 옮긴다. 입력 꼴(`x / (x + 1)`, 텍셀 중심 맞춤)이 같아 다시 표본하지 않는다."""
    return _to_strip(size, lambda red, green, blue: tuple(_encode_srgb(value) for value in list_texel[(blue * size + green) * size + red]))   # type: ignore[arg-type]


class BakeToneLutCommand(Command):
    """
    톤 곡선 LUT 를 굽는다. 톤 곡선 `ToneCurve::LUT`(PostProcessSettings.h)이 컬러 그레이딩 LUT 로 읽는 띠(가로 N² × 세로 N, 8 비트 PNG)를 쓴다.

    `LUT` 곡선은 노출을 건 색을 `x / (x + 1)` 로 [0,1) 에 담고(Tony McMapface 와 같은 입력 꼴) LUT 가 출력을 준다. 그래서 텍셀 (r, g, b) 은
    입력 e = 번호 / (N - 1) 을 장면 값 x = e / (1 - e) 로 풀어 곡선에 넣은 출력이다. 곡선 식은 display_encode.hlsli 의 DisplayEncode::applyACESFit · applyAgx 와 같다.
    배치는 post_grade.hlsli CameraGrade::computeLUTUV 와 같다(가로 = 파랑 조각 × N + 빨강, 세로 = 초록).

    텍셀은 sRGB 로 부호화한 8 비트이고, 이 도구가 곁 .meta 에 쓰임 LUT 와 sRGB 예외를 적어(`make_tone_lut_meta`) sRGB 텍스처가 된다. GPU 가 선형으로 풀고 나서 보간하고
    셰이더가 LUT 뒤에 다시 부호화한다(DisplayEncode::finishToneCurve). Tony McMapface 원본은 선형 출력을 선형으로 보간한다. 부호화한 값을 그대로 보간하면
    어두운 쪽에서 원본과 최대 7.8/255 갈라지고, sRGB 텍스처로 읽으면 8 비트 반올림(0.5/255)만 남는다.
    `--dds` 는 남의 LUT(Tony McMapface 의 48³ RGB9E5 3D DDS)를 같은 띠로 옮긴다. 그 결과물의 라이선스 고지는 Content/common/resource/credits.md 에 있다.

      py -3 -m Scripts bake-tone-lut --curve agx --out Content/engine/raw/dev/textures/post_process/lut_tone_agx.png
      py -3 -m Scripts bake-tone-lut --dds <받은 폴더>/tony_mc_mapface.dds --out Content/common/raw/textures/h3r2tic/tony_mc_mapface/lut_tone_tonymcmapface.png
    """

    name = "bake-tone-lut"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        source = parser.add_mutually_exclusive_group(required=True)
        source.add_argument("--curve", choices=sorted(_CURVES), help="구울 공개 식 곡선")
        source.add_argument("--dds", type=Path, help="옮길 RGB9E5 3D DDS(Tony McMapface). 데이터로만 읽는다")
        parser.add_argument("--size", type=int, default=32, help="--curve 의 LUT 한 변 N(띠는 N² × N). 언리얼 CombineLUTs 와 같은 32 가 기본")
        parser.add_argument("--out", type=Path, required=True, help="쓸 PNG. 곁 .meta 에 쓰임 LUT 와 sRGB 를 적어(있던 GUID 는 지킨다) sRGB 텍스처로 쿠킹되게 한다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.out.suffix != ".png":
            self.parser.error("--out 은 .png 여야 한다")
        if args.dds is not None:
            try:
                size, list_texel = read_rgb9e5_volume(args.dds.read_bytes())
            except ValueError as error:
                self.parser.error(f"--dds {args.dds}: {error}")
            list_row = convert_volume_strip(size, list_texel)
            label = args.dds.name
        else:
            if args.size < 2:
                self.parser.error("--size 는 2 이상이어야 한다")
            size = args.size
            list_row = bake_strip(args.curve, size)
            label = args.curve
        meta_path = args.out.with_name(args.out.name + ".meta")
        try:
            meta_text = make_tone_lut_meta(args.out.name, meta_path.read_text(encoding="utf-8") if meta_path.is_file() else None)
        except ValueError as error:
            self.parser.error(str(error))
        write_rgb_png(args.out, size * size, list_row)
        meta_path.write_bytes(meta_text.encode("utf-8"))
        output.detail(f"{args.out} ({size * size}x{size}, {label}) · {meta_path.name}(type LUT, sRGB)")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# HDRI 하늘 프리팹을 짓는다(`MakeSkyHdriPrefabsCommand`)
# ------------------------------------------------------------------------------
_ROOT = get_project_root()
_SOURCE = _ROOT / "Content/engine/raw/textures/sky"
_OUTPUT = _ROOT / "Content/engine/resource/prefabs/sky"
# .radiancemap 한 변 텍셀 수 — 2K 등장방형의 해 원반이 텍셀 몇 개에 남고 파일이 약 200 KB 다. 스카이 라이트는 이것을 밉 사슬로 줄여 거른다.
_RADIANCE_RESOLUTION = 128
# OctahedralRadianceMap 파일 머리말(매직 SWRM · 버전 · 한 변) — C++ kMagic(ByteOrderCodec::makeFourCC 는 첫 글자가 낮은 바이트) · kVersion 과 같다.
_RADIANCE_MAGIC = b"SWRM"
_RADIANCE_VERSION = 0
# 원본 .hdr 에서 임포트가 내는 텍스처 산출물의 이름(원본 .meta `_listOutput` 줄)
_TEXTURE_OUTPUT_NAME = ".dds"
# 프리팹에 쓰는 칸 이름(C++ 멤버)
_ObjectField = ScriptMember.GameObject
_ComponentField = ScriptMember.Component
_SkyField = ScriptMember.SkyComponent
_LOCAL_ID = re.compile(rf'<SkyComponent {_ComponentField._localID}="(\d+)"')


def _read_hdr(path: Path) -> np.ndarray:
    """Radiance RGBE(새 RLE 형식)를 (높이, 너비, 3) 선형 float 배열로 읽는다."""
    import numpy as np
    data = read_source_bytes(path)
    position = data.index(b"\n\n") + 2
    line_end = data.index(b"\n", position)
    parts = data[position:line_end].split()
    if parts[0] != b"-Y" or parts[2] != b"+X":
        raise ValueError(f"{path}: unsupported orientation {parts}")
    height, width = int(parts[1]), int(parts[3])
    position = line_end + 1
    rgbe = np.zeros((height, width, 4), dtype=np.uint8)
    for row in range(height):
        if data[position] != 2 or data[position + 1] != 2:
            raise ValueError(f"{path}: not new-style RLE")
        position += 4
        for channel in range(4):
            column = 0
            while column < width:
                count = data[position]
                position += 1
                if count > 128:
                    rgbe[row, column : column + count - 128, channel] = data[position]
                    position += 1
                    column += count - 128
                else:
                    rgbe[row, column : column + count, channel] = np.frombuffer(data, np.uint8, count, position)
                    position += count
                    column += count
    scale = np.where(rgbe[..., 3] > 0, np.ldexp(1.0, rgbe[..., 3].astype(int) - (128 + 8)), 0.0)
    return rgbe[..., :3].astype(np.float64) * scale[..., None]


def _make_pixel_direction(height: int, width: int) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """등장방형 픽셀 중심의 방향(x, y, z)과 입체각이다. 행 0 이 +Y, u 0.5 가 +Z 다(sky.hlsl evaluateHdri)."""
    import numpy as np
    theta = (np.arange(height) + 0.5) / height * math.pi
    phi = ((np.arange(width) + 0.5) / width - 0.5) * 2.0 * math.pi
    sin_theta = np.sin(theta)[:, None]
    x = sin_theta * np.sin(phi)[None, :]
    y = np.cos(theta)[:, None] * np.ones_like(x)
    z = sin_theta * np.cos(phi)[None, :]
    solid_angle = sin_theta * (2.0 * math.pi / width) * (math.pi / height) * np.ones_like(x)
    return x, y, z, solid_angle


def _project(image: np.ndarray) -> list[float]:
    """등장방형 그림의 SH9 계수(9 × 3, 기저마다 RGB 차례로 편 목록)다."""
    import numpy as np
    x, y, z, weight = _make_pixel_direction(*image.shape[:2])

    band0 = 0.5 / math.sqrt(math.pi)
    band1 = math.sqrt(3.0) * band0
    cross = math.sqrt(15.0) * band0
    zonal = math.sqrt(5.0) * band0 * 0.5
    square = cross * 0.5
    bases = [
        np.full_like(x, band0),
        band1 * y,
        band1 * z,
        band1 * x,
        cross * x * y,
        cross * y * z,
        zonal * (3.0 * z * z - 1.0),
        cross * x * z,
        square * (x * x - y * y),
    ]
    return [float(np.sum(image[..., channel] * basis * weight)) for basis in bases for channel in range(3)]


def _fold_octahedral(image: np.ndarray, resolution: int) -> np.ndarray:
    """등장방형 그림을 옥타헤드럴 사각형(행 → 열, +Y 가 가운데)으로 접는다. 텍셀은 그 안에 드는 픽셀의 입체각 가중 평균이라 해 원반의 빛이 줄지 않는다."""
    import numpy as np
    height, width = image.shape[:2]
    x, y, z, solid_angle = _make_pixel_direction(height, width)
    axis_sum = np.maximum(np.abs(x) + np.abs(y) + np.abs(z), 1e-8)
    px, py, pz = x / axis_sum, y / axis_sum, z / axis_sum
    sign_x = np.where(px >= 0.0, 1.0, -1.0)
    sign_z = np.where(pz >= 0.0, 1.0, -1.0)
    u = np.where(py >= 0.0, px, (1.0 - np.abs(pz)) * sign_x) * 0.5 + 0.5
    v = np.where(py >= 0.0, pz, (1.0 - np.abs(px)) * sign_z) * 0.5 + 0.5
    column = np.clip((u * resolution).astype(int), 0, resolution - 1)
    row = np.clip((v * resolution).astype(int), 0, resolution - 1)
    index = (row * resolution + column).ravel()
    weight = np.bincount(index, solid_angle.ravel(), resolution * resolution)
    if np.any(weight <= 0.0):
        raise ValueError(f"octahedral resolution {resolution} has texels no equirectangular pixel reaches - the source is too small")
    folded = np.stack([np.bincount(index, (image[..., channel] * solid_angle).ravel(), resolution * resolution) / weight for channel in range(3)], axis=-1)
    return folded


def _write_radiance_map(name: str, folded: np.ndarray, resolution: int) -> None:
    data = _RADIANCE_MAGIC + struct.pack("<II", _RADIANCE_VERSION, resolution) + folded.astype("<f4").tobytes()
    (_OUTPUT / f"{name}.radiancemap").write_bytes(data)


def read_texture_guid(source_meta: Path) -> str:
    """원본 .hdr .meta 의 텍스처 산출물 GUID. 표에 줄이 아직 없으면 임포터가 그 줄에 줄 GUID(`make_output_guid`)다. .meta 가 없거나 깨졌으면 멈춘다."""
    meta = parse_meta(source_meta.read_text(encoding="utf-8")) if source_meta.is_file() else None
    if meta is None:
        raise CommandError(f"{source_meta}: 원본 .meta 가 없거나 읽지 못했다(`asset-ids --fix` 로 만든다)")
    return next((guid for name, guid in meta[3] if name == _TEXTURE_OUTPUT_NAME), None) or make_output_guid(meta[0], _TEXTURE_OUTPUT_NAME)


def ensure_radiance_map_guid(radiance_map: Path) -> str:
    """.radiancemap 곁 .meta 의 GUID. 처음 짓는 하늘이면 새 GUID 로 .meta 를 쓴다. 있던 .meta 가 깨졌으면 멈춘다(새 GUID 로 덮으면 참조가 끊긴다)."""
    meta_path = radiance_map.with_name(radiance_map.name + META_EXTENSION)
    if not meta_path.is_file():
        guid = create_guid()
        meta_path.write_bytes(make_meta_text(radiance_map.name, guid).encode("utf-8"))
        return guid
    meta = parse_meta(meta_path.read_text(encoding="utf-8"))
    if meta is None:
        raise CommandError(f"{meta_path}: .meta 를 읽지 못했다 — 손으로 고친다")
    return meta[0]


def make_prefab_text(name: str, list_coefficient: Sequence[float], texture_guid: str, radiance_map_guid: str, local_id: str | None) -> str:
    """하늘 프리팹 글(`write_with_identity` 가 없는 .meta 를 함께 쓴다). @p local_id 는 있던 컴포넌트의 `_localID`(처음이면 None)."""
    items = "\n".join(f"\t\t\t\t\t<item>{value:.6f}</item>" for value in list_coefficient)
    local_id_attribute = f' {_ComponentField._localID}="{local_id}"' if local_id else ""
    return f"""<!-- Scripts/assets/bake_assets.py 가 지었다 — 손으로 고치지 않는다. 그림은 텍스처, 간접 조명은 원본을 투영한 SH9 계수, 반사는 곁의 .radiancemap 을 거른 것이다. -->
<Prefab formatVersion="0" name="Sky_{name}">
	<GameObject {SchemaKey._schemaVersion}="0" {_ObjectField._name}="Sky_{name}" {_ObjectField._bActive}="true">
		<{_ObjectField._listComponent}>
			<SkyComponent{local_id_attribute} {_SkyField._intensity}="1" {_SkyField._mode}="Hdri" {_SkyField._hdriTexture}="{GUID_REFERENCE_PREFIX}{texture_guid}" {_SkyField._hdriRotation}="0" {_SkyField._hdriRadianceMap}="{GUID_REFERENCE_PREFIX}{radiance_map_guid}">
				<{_SkyField._listHdriAmbient}>
{items}
				</{_SkyField._listHdriAmbient}>
			</SkyComponent>
		</{_ObjectField._listComponent}>
	</GameObject>
</Prefab>
"""


def read_local_id(prefab: Path) -> str | None:
    """있던 프리팹의 SkyComponent `_localID`. 지켜야 그 컴포넌트를 가리키는 덮어쓰기가 남는다."""
    match = _LOCAL_ID.search(prefab.read_text(encoding="utf-8")) if prefab.is_file() else None
    return match.group(1) if match else None


def _write_prefab(name: str, list_coefficient: list[float]) -> None:
    prefab = _OUTPUT / f"{name}.prefab.xml"
    texture_guid = read_texture_guid(_SOURCE / f"{name}.hdr{META_EXTENSION}")
    radiance_map_guid = ensure_radiance_map_guid(_OUTPUT / f"{name}.radiancemap")
    write_with_identity(prefab, make_prefab_text(name, list_coefficient, texture_guid, radiance_map_guid, read_local_id(prefab)))


class MakeSkyHdriPrefabsCommand(Command):
    """
    HDRI 하늘 프리팹을 짓는다 — Content/engine/raw/textures/sky/*.hdr 를 SH9 로 투영해 SkyComponent 프리팹(Content/engine/resource/prefabs/sky/<이름>.prefab.xml)에 적고,
    옥타헤드럴로 접은 원본(<이름>.radiancemap — C++ OctahedralRadianceMap)을 곁에 쓴다.

    런타임은 그림(BC6H)을 CPU 로 읽지 않는다. 간접 조명(프로브 베이크 · 실시간 프로브)이 쓰는 저주파 빛은 SH9 계수이고, 스카이 라이트의 반사는 .radiancemap 을
    거칠기 단계마다 거른 것이며(SkyLightData::make), 하늘 패스는 텍스처다.
    원본을 바꾸면 다시 돌린다: py -3 -m Scripts make-sky-hdri-prefabs
    방향 식은 sky.hlsl 의 evaluateHdri 와 같고, 기저 순서는 Core/Math/SH9Color.cpp 의 computeBasis 와,
    옥타헤드럴 접기는 ReflectionProbeAsset::encodeOctahedral 과 같다.
    프리팹의 에셋 칸은 `guid:` 참조다. 텍스처는 원본 .hdr .meta 의 산출물 표 줄, .radiancemap 은 곁 .meta 의 GUID 를 쓰고, 있던 프리팹의 GUID(`.meta`) · 컴포넌트 `_localID` 는 지킨다.
    """

    name = "make-sky-hdri-prefabs"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        for path in sorted(_SOURCE.glob("*.hdr")):
            image = _read_hdr(path)
            _write_radiance_map(path.stem, _fold_octahedral(image, _RADIANCE_RESOLUTION), _RADIANCE_RESOLUTION)
            _write_prefab(path.stem, _project(image))
            output.detail(path.stem)
        return ExitCode.PASSED
