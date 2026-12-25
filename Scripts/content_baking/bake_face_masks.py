"""피부 층의 얼굴 마스크(주근깨 · 홍조 · 립스틱 · 마스카라, R8)와 피부 머티리얼의 `_maskMap`(실시간 홍조 자리, RGBA8)을 DDS 로 굽는다. 그림은 이 스크립트의 식만으로 만드는 자체 제작 CC0 다.

좌표는 UBC 전신 메시(superhero_{female,male}_full_body)의 정점에서 잰 피부 UV 다. 얼굴은 좌우 반쪽이 떨어진 섬 둘이고 v 는 아래로 갈수록 크며, 남녀의 섬 자리가 다르다.
그래서 `_maskMap` 은 남녀 따로 굽는다. 피부 층 마스크(주근깨 · 홍조 · 립스틱 · 마스카라)는 남녀가 한 장을 같이 써 여성 얼굴에 맞춘다.
난수 씨앗이 고정이라 같은 바이트가 나온다.

  py -3 -m Scripts bake-face-masks --out Content/common/resource/textures/makeup
"""

from __future__ import annotations

import argparse
import math
import random
from pathlib import Path

from common.dds import DXGI_R8_UNORM, DXGI_R8G8B8A8_UNORM, make_dds  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.script_command import Command, ScriptContext  # noqa: E402

SIZE = 256
# 두 볼 가운데(UV). 메시의 x+ 쪽 섬, x- 쪽 섬 차례다.
FEMALE_CHEEKS = ((0.287, 0.433), (0.430, 0.372))
MALE_CHEEKS = ((0.226, 0.458), (0.366, 0.411))
# 입술 · 속눈썹 타원 (u, v, 반지름 u, 반지름 v). 입술은 섬 경계에서 갈려 네 조각이다.
FEMALE_LIPS = ((0.277, 0.481, 0.012, 0.007), (0.446, 0.420, 0.012, 0.007), (0.966, 0.219, 0.012, 0.008), (0.737, 0.218, 0.012, 0.008))
FEMALE_EYES = ((0.280, 0.428, 0.013, 0.004), (0.437, 0.366, 0.013, 0.004))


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
    name = "bake-face-masks"
    help = "얼굴의 주근깨 · 홍조 · 입술 · 속눈썹 마스크를 DDS 로 굽는다(--out 폴더, 자체 제작 CC0)"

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
        print(f"{args.out}: {' · '.join(name for name, _ in layers + masks)} ({SIZE}x{SIZE})")
        return ExitCode.PASSED
