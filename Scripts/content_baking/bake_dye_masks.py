"""옷 아틀라스의 염색 마스크(`_dyeMask`, RGBA8 선형)를 원본(색 · ORM PNG, 부품 glTF 의 UV)에서 DDS 로 굽는다. 원본이 CC0 라 결과도 CC0 다.

R 천 · G 가죽 · B 금속의 덮임이고, A 는 그 재질 평균에 견준 밝기의 제곱근 × 0.5 다. 셰이더는 염색 색에 A × 2 를 곱해 원래 색이 어두운 천에도 고른 색이 나오고
주름 · 두 톤은 남는다(제곱근은 검은 튜닉과 밝은 망토의 차이를 좁힌다).

금속은 ORM B(금속성), 가죽은 ORM G(거칠기)가 1.0 보다 낮은 곳이다. 농부 바지는 거칠기가 가죽과 같게 칠해져 있어 다리 부품의 UV 를 천으로 둔다.

  py -3 -m Scripts bake-dye-masks
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from types import ModuleType
from typing import TYPE_CHECKING, Iterator

from common.dds import DXGI_R8G8B8A8_UNORM, make_dds  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.png import read_png, write_rgb_png  # noqa: E402
from common.script_command import Command, ScriptContext  # noqa: E402

if TYPE_CHECKING:
    import numpy as np   # 형식 주석만 — 굽는 명령만 numpy 를 들인다(`BakeDyeMasksCommand.run`)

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
    document = json.loads(gltf.read_text(encoding="utf-8"))
    data = (gltf.parent / document["buffers"][0]["uri"]).read_bytes()

    def read(index: int) -> np.ndarray:
        accessor = document["accessors"][index]
        view = document["bufferViews"][accessor["bufferView"]]
        kind = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}[accessor["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2}[accessor["type"]] * kind().itemsize
        start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        stride = view.get("byteStride") or width
        rows = b"".join(data[start + i * stride:start + i * stride + width] for i in range(accessor["count"]))
        return np.frombuffer(rows, kind).reshape(accessor["count"], -1)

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
    name = "bake-dye-masks"
    help = "옷 아틀라스의 천 · 가죽 · 금속 염색 마스크를 DDS 로 굽는다(--preview 로 눈 확인용 PNG)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--preview", type=Path, help="원본 | 재질 색 | 염색 결과를 나란히 놓은 PNG 를 쓸 폴더")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        import numpy as np  # 굽는 명령만 numpy 를 쓴다

        output = context.root / _OUTPUT_FOLDER
        output.mkdir(parents=True, exist_ok=True)
        for outfit, cloth_parts in _CLOTH_PARTS_BY_OUTFIT.items():
            images = []
            for suffix in ("base_color", "orm"):
                width, height, channels, texels = read_png(context.root / _TEXTURE_FOLDER / f"t_{outfit}_{suffix}.png")
                images.append(np.frombuffer(bytes(texels), dtype=np.uint8).reshape(height, width, channels)[..., :3])
            size = images[0].shape[0]
            forced = _cover_parts(np, context.root / _MODEL_FOLDER, outfit, cloth_parts, size) if cloth_parts else np.zeros((size, size), bool)
            mask = bake_mask(np, images[0], images[1], forced)
            (output / f"t_{outfit}_dye_mask.dds").write_bytes(make_dds(_SIZE, _make_mips(np, mask), DXGI_R8G8B8A8_UNORM))
            share = " · ".join(f"{name} {mask[..., index].mean() / 255:.0%}" for index, name in enumerate(("천", "가죽", "금속")))
            print(f"t_{outfit}_dye_mask.dds ({_SIZE}x{_SIZE}): {share}")
            if args.preview is not None:
                args.preview.mkdir(parents=True, exist_ok=True)
                base = images[0][::size // _SIZE, ::size // _SIZE].astype(np.float32)
                tint = mask[..., :3].astype(np.float32)  # 천 빨강 · 가죽 초록 · 금속 파랑
                picture = np.concatenate((base, tint, _preview_dyed(np, base, mask)), axis=1).astype(np.uint8)
                write_rgb_png(args.preview / f"{outfit}_dye_preview.png", picture.shape[1], (row.tobytes() for row in picture))
        return ExitCode.PASSED
