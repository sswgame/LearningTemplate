"""톤 곡선 LUT 를 굽는다. 톤 곡선 `ToneCurve::LUT`(PostProcessSettings.h)이 컬러 그레이딩 LUT 로 읽는 띠(가로 N² × 세로 N, 8 비트 PNG)를 쓴다.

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

from __future__ import annotations

import argparse
import math
import struct
from pathlib import Path
from typing import Callable

from common.script_command import Command, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.png import write_rgb_png  # noqa: E402

# e = 1 은 무한대 장면 값이다 — 마지막 텍셀은 이 값으로 풀어 곡선의 어깨 끝을 담는다(두 곡선 모두 이미 1 에 닿았다).
_MAX_STIMULUS = 1.0e4

# 톤 LUT 원본이 .meta 에 선언하는 임포트 예외 — 쓰임 LUT(Config/Editor/TextureImportConfig.json 의 kinds)에 sRGB 를 켠다.
# 값은 서술에 적히는 글 그대로다(JSON 글 값은 C++ 글 칸 쓰기처럼 따옴표를 한 겹 더 두른다).
_TONE_LUT_OVERRIDES = (("kind", '""LUT""'), ("sRGB", "true"))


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
    name = "bake-tone-lut"
    help = "톤 곡선(ACES 근사 · AgX · 받은 3D LUT)을 ToneCurve::LUT 이 읽는 LUT 띠 PNG 로 굽는다(--curve · --size 또는 --dds, --out)"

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
        print(f"{args.out} ({size * size}x{size}, {label}) · {meta_path.name}(kind LUT, sRGB)")
        return ExitCode.PASSED

