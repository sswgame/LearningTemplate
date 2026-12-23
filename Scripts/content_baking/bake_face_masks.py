"""피부 층의 얼굴 마스크(주근깨 · 홍조, R8)와 피부 머티리얼의 `_maskMap`(실시간 홍조 자리, RGBA8)을 DDS 로 굽는다. 그림은 이 스크립트의 식만으로 만드는 자체 제작 CC0 다.

좌표는 UBC 몸의 피부 UV(appearance.skinlayers.xml 의 regionMin · regionMax 와 같은 좌표)다. 눈은 v 0.3~0.45, 입은 v 0.65~0.8 이라 볼은 그 사이에 둔다.
난수 씨앗이 고정이라 같은 바이트가 나온다.

  py -3 -m Scripts bake-face-masks --out Content/common/textures/makeup
"""

from __future__ import annotations

import argparse
import math
import random
import struct
from pathlib import Path

from common.exit_code import ExitCode  # noqa: E402
from common.script_command import Command, ScriptContext  # noqa: E402

SIZE = 256
CHEEKS = ((0.40, 0.54), (0.60, 0.54))   # 두 볼 가운데(UV)
_DXGI_R8_UNORM = 61
_DXGI_R8G8B8A8_UNORM = 28


def bake_blush(size: int = SIZE) -> bytes:
    """볼 가운데에서 부드럽게 옅어지는 타원 둘이다."""
    radius_u, radius_v = 0.09, 0.065
    texels = bytearray(size * size)
    for row in range(size):
        for column in range(size):
            u, v = (column + 0.5) / size, (row + 0.5) / size
            strength = 0.0
            for center_u, center_v in CHEEKS:
                distance = math.hypot((u - center_u) / radius_u, (v - center_v) / radius_v)
                strength = max(strength, max(0.0, 1.0 - distance * distance) ** 2)
            texels[row * size + column] = round(strength * 255)
    return bytes(texels)


def bake_freckles(size: int = SIZE, count: int = 140, seed: int = 7) -> bytes:
    """코와 두 볼을 잇는 띠에 크기 · 진하기가 다른 점을 뿌린다."""
    generator = random.Random(seed)
    texels = bytearray(size * size)
    for _ in range(count):
        center_u = generator.gauss(0.5, 0.075) * size
        center_v = generator.gauss(0.52, 0.03) * size
        radius = generator.uniform(0.8, 2.2) * size / SIZE
        value = generator.uniform(0.45, 1.0)
        for row in range(max(0, int(center_v - radius)), min(size, int(center_v + radius) + 2)):
            for column in range(max(0, int(center_u - radius)), min(size, int(center_u + radius) + 2)):
                coverage = max(0.0, min(1.0, radius - math.hypot(column + 0.5 - center_u, row + 0.5 - center_v) + 0.5))
                texels[row * size + column] = max(texels[row * size + column], round(coverage * value * 255))
    return bytes(texels)


def bake_flush_mask(weights: bytes) -> bytes:
    """`_maskMap` 이다. R(코트) · G(무늬) · B(두께)는 맵이 없을 때와 같은 흰색이고 A 가 홍조 자리다."""
    return b"".join(bytes((255, 255, 255, weight)) for weight in weights)


def make_dds(size: int, texels: bytes, dxgi_format: int = _DXGI_R8_UNORM) -> bytes:
    """밉 하나짜리 DX10 머리 DDS 다(텍셀당 1 또는 4 바이트)."""
    # 크기 · 플래그(CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT) · 높이 · 너비 · 줄 바이트 · 깊이 · 밉 수 · 예약 11 칸
    header = struct.pack("<7I44x", 124, 0x100F, size, size, len(texels) // size, 0, 1)
    pixel_format = struct.pack("<2I4s5I", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)
    caps = struct.pack("<5I", 0x1000, 0, 0, 0, 0)
    extension = struct.pack("<5I", dxgi_format, 3, 0, 1, 0)   # TEXTURE2D, 배열 1
    return b"DDS " + header + pixel_format + caps + extension + texels


class BakeFaceMasksCommand(Command):
    name = "bake-face-masks"
    help = "얼굴의 주근깨 · 홍조 마스크를 DDS 로 굽는다(--out 폴더, 자체 제작 CC0)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--out", type=Path, required=True, help="마스크 DDS 를 쓸 폴더")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        args.out.mkdir(parents=True, exist_ok=True)
        for name, texels in (("freckles", bake_freckles()), ("blush", bake_blush())):
            (args.out / f"{name}.dds").write_bytes(make_dds(SIZE, texels))
        # face_flush 는 볼의 홍조 자리, no_flush 는 얼굴이 아닌 살(팔 · 손)이다
        for name, weights in (("face_flush", bake_blush()), ("no_flush", bytes(SIZE * SIZE))):
            (args.out / f"{name}.dds").write_bytes(make_dds(SIZE, bake_flush_mask(weights), _DXGI_R8G8B8A8_UNORM))
        print(f"{args.out}: freckles · blush · face_flush · no_flush ({SIZE}x{SIZE})")
        return ExitCode.PASSED
