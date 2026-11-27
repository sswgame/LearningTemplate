"""톤 곡선 LUT 를 굽는다. 톤 곡선 `ToneCurve::LUT`(PostProcessValues.h)이 컬러 그레이딩 LUT 로 읽는 띠(가로 N² × 세로 N, 8 비트 PNG)를 공개 식으로 쓴다.

`LUT` 곡선은 노출을 건 색을 `x / (x + 1)` 로 [0,1) 에 담고(Tony McMapface 와 같은 입력 꼴) LUT 가 출력 신호를 준다. 그래서 텍셀 (r, g, b) 은
입력 e = 번호 / (N - 1) 을 장면 값 x = e / (1 - e) 로 풀어 곡선에 넣은 출력 신호다. 곡선 식은 display_encode.hlsli 의 DisplayEncode::applyACESFit · applyAgx 와 같다.
배치는 post_grade.hlsli CameraGrade::computeLUTUV 와 같다(가로 = 파랑 조각 × N + 빨강, 세로 = 초록).
남의 LUT 데이터(Tony McMapface 는 MIT · Apache-2.0)는 에셋 규칙(CC0 만 — Content/common/credits.md)에 맞지 않아 넣지 않는다. 이 도구로 구운 그림은 공개 식에서 나온 이 저장소의 데이터다.

  py -3 -m Scripts bake-tone-lut --curve agx --out Content/game/playground/textures_raw/postprocess/lut_tone_agx.png
"""

from __future__ import annotations

import argparse
import math
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))   # Scripts

from common.command import Command, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402

_SIGNAL_GAMMA = 2.2   # display_encode.hlsli kDisplaySignalGamma
# e = 1 은 무한대 장면 값이다 — 마지막 텍셀은 이 값으로 풀어 곡선의 어깨 끝을 담는다(두 곡선 모두 이미 1 에 닿았다).
_MAX_STIMULUS = 1.0e4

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


def _apply_aces_fit(color: tuple[float, float, float]) -> tuple[float, float, float]:
    """Narkowicz 2015 ACES 피팅 — 선형 결과에 출력 감마를 건 신호다."""
    def channel(x: float) -> float:
        linear = _saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14))
        return linear ** (1.0 / _SIGNAL_GAMMA)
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


def bake_strip(curve: str, size: int) -> list[bytearray]:
    """LUT 띠의 행(위에서 아래 — 초록 0 부터)을 RGB8 로 돌려준다."""
    apply = _CURVES[curve]
    list_row: list[bytearray] = []
    for green in range(size):
        row = bytearray()
        for blue in range(size):
            for red in range(size):
                stimulus = tuple(_decode_stimulus(index / (size - 1)) for index in (red, green, blue))
                row.extend(int(round(_saturate(value) * 255.0)) for value in apply(stimulus))   # type: ignore[arg-type]
        list_row.append(row)
    return list_row


def write_png(path: Path, width: int, list_row: list[bytearray]) -> None:
    """RGB8 PNG 한 장을 쓴다(필터 없음)."""
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    header = struct.pack(">IIBBBBB", width, len(list_row), 8, 2, 0, 0, 0)
    raw = b"".join(b"\x00" + bytes(row) for row in list_row)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


class BakeToneLutCommand(Command):
    name = "bake-tone-lut"
    help = "톤 곡선(ACES 근사 · AgX)을 ToneCurve::LUT 이 읽는 LUT 띠 PNG 로 굽는다(--curve · --size · --out)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--curve", choices=sorted(_CURVES), required=True, help="구울 곡선")
        parser.add_argument("--size", type=int, default=32, help="LUT 한 변 N(띠는 N² × N). 언리얼 CombineLUTs 와 같은 32 가 기본")
        parser.add_argument("--out", type=Path, required=True, help="쓸 PNG — 텍스처 가져오기 규칙의 LUT 자리(textures_raw/postprocess/lut_*)여야 선형으로 쿠킹된다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.size < 2:
            self.parser.error("--size 는 2 이상이어야 한다")
        if args.out.name.startswith("lut_") is False or args.out.parent.name != "postprocess":
            self.parser.error("--out 은 textures_raw/postprocess/lut_*.png 여야 한다(Config/Editor/TextureImportConfig.json 의 Color_Grading_Luts 규칙)")
        list_row = bake_strip(args.curve, args.size)
        write_png(args.out, args.size * args.size, list_row)
        print(f"{args.out} ({args.size * args.size}x{args.size}, {args.curve})")
        return ExitCode.PASSED


if __name__ == "__main__":
    sys.exit(BakeToneLutCommand.main())
