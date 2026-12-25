"""면광원 LTC 표를 맞춘다. GGX 반사 엽(분포 · 스미스 가시성 · N·L)에 가장 가까운 선형 변환 코사인(LTC)을 거칠기 × 시선 각 64 × 64 칸마다 찾아
C++ 표(Source/Engine/Rendering/Renderer/Lighting/LTCTableData.generated.inl)로 쓴다. 엔진은 이 표를 프로브 버퍼(t13)에 붙이고 셰이더(lighting.hlsli RectLight)가 읽는다.

출처: Heitz · Dupuy · Hill · Neubelt 2016 "Real-Time Polygonal-Light Shading with Linearly Transformed Cosines" 의 식만 보고 새로 짰다(클린룸).
저자 공개 피팅 데이터(selfshadow/ltc_code)는 BSD 계열 조건(논문 인용 · 저작권 고지 유지)이 붙어 쓰지 않는다.

칸 (열 = 지각 거칠기 r, 행 = sqrt(1 - cos θv)) 하나는 float4 둘이다.
  [0] 역행렬 M⁻¹ 의 (m00, m02, m20, m22). m11 로 나눈 값이고, 시선 틀(x = 시선을 면에 내린 방향, z = 노멀)에서 M⁻¹ = [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]] 이다.
  [1] (n, f, 0, 0). n = ∫ρ cos dω(프레넬 1), f = ∫ρ cos (1 - V·H)⁵ dω 이고 슐릭 프레넬의 반사율은 F0 · n + (1 - F0) · f 다.
맞추기: 엽의 평균 방향을 z 로 둔 틀에서 대각 둘과 기울임 하나를 넬더-미드로 찾는다. 오차는 두 분포의 혼합 표본으로 잰 L³ 차이다(논문 4 절).
한 행 안에서 거친 칸부터 매끈한 칸으로 가며 앞 칸의 답을 첫 값으로 쓴다. 가장 매끈한 칸의 α 는 엔진 하한(lighting.hlsli kMinRoughness 0.045 의 제곱)이다.

  py -3 -m Scripts make-ltc-table            # 표를 다시 맞춰 쓴다(16 코어에서 몇 분)
  py -3 -m Scripts make-ltc-table --rows 2   # 앞 두 행만 맞추고 검사한다(쓰지 않는다)
"""

from __future__ import annotations

import argparse
import math
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
from typing import Callable

from common.script_command import Command, CommandError, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402

# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다
import numpy as np  # noqa: E402

TABLE_SIZE = 64                      # C++ LTCTable::kSize · 셰이더 SW_LTC_TABLE_SIZE 와 같다
MIN_ALPHA = 0.045 * 0.045            # lighting.hlsli kMinRoughness 의 제곱. 더 매끈한 표면은 셰이더가 만들지 않는다
MAX_THETA = 1.5707                   # 시선이 면과 나란하면 틀이 무너지므로 그 바로 앞에서 멈춘다
SAMPLE_SIDE = 40                     # 분포마다 SAMPLE_SIDE² 개의 층화 표본
OUTPUT = "Source/Engine/Rendering/Renderer/Lighting/LTCTableData.generated.inl"


def _ggx_cosine_lobe(alpha: float, view: np.ndarray, light: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """GGX 반사 엽 ρ · cos 과 (1 - V·H)⁵ 무게다. 가시성은 엔진과 같은 높이 상관 스미스 근사(shading_math.hlsli computeVisibilitySmithGGX)다."""
    normal_dot_light = light[:, 2]
    normal_dot_view = view[2]
    halfway = light + view
    halfway /= np.maximum(np.linalg.norm(halfway, axis=1, keepdims=True), 1e-12)
    normal_dot_half = np.clip(halfway[:, 2], 0.0, 1.0)
    alpha_squared = alpha * alpha
    denominator = normal_dot_half * normal_dot_half * (alpha_squared - 1.0) + 1.0
    distribution = alpha_squared / (math.pi * denominator * denominator)
    nl = np.maximum(normal_dot_light, 0.0)
    visibility = 0.5 / np.maximum(nl * (normal_dot_view * (1.0 - alpha) + alpha) + normal_dot_view * (nl * (1.0 - alpha) + alpha), 1e-12)
    value = np.where(normal_dot_light > 0.0, distribution * visibility * nl, 0.0)
    view_dot_half = np.clip(halfway @ view, 0.0, 1.0)
    return value, (1.0 - view_dot_half) ** 5


def _ggx_half_density(alpha: float, view: np.ndarray, light: np.ndarray) -> np.ndarray:
    """GGX 반선 표본(D(H) · N·H 로 H 를 뽑아 시선을 비춤)의 빛 방향 확률 밀도(입체각)다."""
    halfway = light + view
    halfway /= np.maximum(np.linalg.norm(halfway, axis=1, keepdims=True), 1e-12)
    cos_theta = np.clip(halfway[:, 2], 0.0, 1.0)
    alpha_squared = alpha * alpha
    denominator = cos_theta * cos_theta * (alpha_squared - 1.0) + 1.0
    distribution = alpha_squared / (math.pi * denominator * denominator)
    return distribution * cos_theta / np.maximum(4.0 * np.abs(halfway @ view), 1e-12)


def _sample_ggx(alpha: float, view: np.ndarray, u1: np.ndarray, u2: np.ndarray) -> np.ndarray:
    phi = 2.0 * math.pi * u1
    cos_theta = np.sqrt((1.0 - u2) / (1.0 + (alpha * alpha - 1.0) * u2))
    sin_theta = np.sqrt(np.maximum(1.0 - cos_theta * cos_theta, 0.0))
    halfway = np.stack([sin_theta * np.cos(phi), sin_theta * np.sin(phi), cos_theta], axis=1)
    return 2.0 * (halfway @ view)[:, None] * halfway - view


class _Lobe:
    """한 칸(α, θv)의 목표 엽. 정규화 상수 · 프레넬 몫 · 평균 방향과, 오차를 재는 고정 표본을 든다."""

    def __init__(self, alpha: float, theta: float, u1: np.ndarray, u2: np.ndarray) -> None:
        self.alpha = alpha
        self.view = np.array([math.sin(theta), 0.0, math.cos(theta)])
        light = _sample_ggx(alpha, self.view, u1, u2)
        pdf = _ggx_half_density(alpha, self.view, light)
        value, fresnel = _ggx_cosine_lobe(alpha, self.view, light)
        weight = np.where(pdf > 0.0, value / np.maximum(pdf, 1e-30), 0.0)
        self.norm = float(np.mean(weight))
        self.fresnel = float(np.mean(weight * fresnel))
        average = np.mean(light * weight[:, None], axis=0)
        average[1] = 0.0   # 엽은 시선 평면에 대칭이다
        self.average = average / np.linalg.norm(average)
        self.u1, self.u2 = u1, u2
        self.brdf_light = light

    def frame(self) -> np.ndarray:
        """열이 (X, Y, Z) 인 틀. Z 는 엽의 평균 방향, Y 는 시선 평면의 법선이다."""
        z_axis = self.average
        x_axis = np.array([z_axis[2], 0.0, -z_axis[0]])
        return np.stack([x_axis, np.array([0.0, 1.0, 0.0]), z_axis], axis=1)

    def target_density(self, light: np.ndarray) -> np.ndarray:
        value, _ = _ggx_cosine_lobe(self.alpha, self.view, light)
        return value / max(self.norm, 1e-30)


def _make_matrix(lobe: _Lobe, params: np.ndarray) -> np.ndarray:
    scale = np.array([[abs(params[0]), 0.0, params[2]], [0.0, abs(params[1]), 0.0], [0.0, 0.0, 1.0]])
    return lobe.frame() @ scale


def _ltc_density(inverse: np.ndarray, light: np.ndarray) -> np.ndarray:
    """LTC 분포 D(ω) = D₀(M⁻¹ω / |M⁻¹ω|) · |det M⁻¹| / |M⁻¹ω|³ 이고 D₀ 는 잘린 코사인 / π 다(논문 식 3)."""
    original = light @ inverse.T
    length = np.linalg.norm(original, axis=1)
    cosine = original[:, 2] / np.maximum(length, 1e-30)
    return np.maximum(cosine, 0.0) / math.pi * abs(np.linalg.det(inverse)) / np.maximum(length, 1e-30) ** 3


def _sample_ltc(matrix: np.ndarray, u1: np.ndarray, u2: np.ndarray) -> np.ndarray:
    radius = np.sqrt(u1)
    phi = 2.0 * math.pi * u2
    original = np.stack([radius * np.cos(phi), radius * np.sin(phi), np.sqrt(np.maximum(1.0 - u1, 0.0))], axis=1)
    light = original @ matrix.T
    return light / np.linalg.norm(light, axis=1, keepdims=True)


def _fit_error(lobe: _Lobe, params: np.ndarray) -> float:
    matrix = _make_matrix(lobe, params)
    if abs(np.linalg.det(matrix)) < 1e-12:
        return 1e30
    inverse = np.linalg.inv(matrix)
    total = 0.0
    for light in (_sample_ltc(matrix, lobe.u1, lobe.u2), lobe.brdf_light):
        ltc = _ltc_density(inverse, light)
        target = lobe.target_density(light)
        mixture = 0.5 * ltc + 0.5 * _ggx_half_density(lobe.alpha, lobe.view, light)
        total += float(np.mean(np.abs(ltc - target) ** 3 / np.maximum(mixture, 1e-30)))
    return total


def _minimize(function: Callable[[np.ndarray], float], start: np.ndarray, step: float, iterations: int = 300, tolerance: float = 1e-7) -> np.ndarray:
    """넬더-미드(Nelder-Mead) 단체법(반사 1 · 확장 2 · 수축 0.5 · 축소 0.5)."""
    simplex = [start.copy()]
    for axis in range(len(start)):
        point = start.copy()
        point[axis] += step
        simplex.append(point)
    values = [function(point) for point in simplex]
    for _ in range(iterations):
        order = np.argsort(values)
        simplex = [simplex[i] for i in order]
        values = [values[i] for i in order]
        if abs(values[-1] - values[0]) <= tolerance * (abs(values[0]) + 1e-12):
            break
        centroid = np.mean(simplex[:-1], axis=0)
        reflected = centroid + (centroid - simplex[-1])
        reflected_value = function(reflected)
        if reflected_value < values[0]:
            expanded = centroid + 2.0 * (centroid - simplex[-1])
            expanded_value = function(expanded)
            simplex[-1], values[-1] = (expanded, expanded_value) if expanded_value < reflected_value else (reflected, reflected_value)
            continue
        if reflected_value < values[-2]:
            simplex[-1], values[-1] = reflected, reflected_value
            continue
        contracted = centroid + 0.5 * (simplex[-1] - centroid)
        contracted_value = function(contracted)
        if contracted_value < values[-1]:
            simplex[-1], values[-1] = contracted, contracted_value
            continue
        for index in range(1, len(simplex)):
            simplex[index] = simplex[0] + 0.5 * (simplex[index] - simplex[0])
            values[index] = function(simplex[index])
    return simplex[int(np.argmin(values))]


def _make_stratified_samples() -> tuple[np.ndarray, np.ndarray]:
    grid = (np.arange(SAMPLE_SIDE) + 0.5) / SAMPLE_SIDE
    u1, u2 = np.meshgrid(grid, grid, indexing="ij")
    return u1.ravel(), u2.ravel()


def _cell_alpha(column: int) -> float:
    roughness = column / (TABLE_SIZE - 1)
    return max(roughness * roughness, MIN_ALPHA)


def _cell_theta(row: int) -> float:
    x = row / (TABLE_SIZE - 1)
    return min(math.acos(1.0 - x * x), MAX_THETA)


Cell = tuple[list[float], list[float]]


def _fit_row(row: int) -> list[Cell]:
    """시선 각 한 행의 칸들을 열(거칠기) 순서로 돌려준다."""
    u1, u2 = _make_stratified_samples()
    theta = _cell_theta(row)
    cells: list[Cell] = [([], [])] * TABLE_SIZE
    params = np.array([1.0, 1.0, 0.0])
    for column in reversed(range(TABLE_SIZE)):
        lobe = _Lobe(_cell_alpha(column), theta, u1, u2)
        params = _minimize(lambda candidate: _fit_error(lobe, candidate), params, step=0.05 * max(abs(params[0]), 0.01))
        inverse = np.linalg.inv(_make_matrix(lobe, params))
        inverse /= inverse[1, 1]
        cells[column] = ([float(inverse[0, 0]), float(inverse[0, 2]), float(inverse[2, 0]), float(inverse[2, 2])], [lobe.norm, lobe.fresnel, 0.0, 0.0])
    return cells


def _validate_table(rows: list[list[Cell]]) -> None:
    """맞춘 표의 자가 검사. 값은 모두 유한하고 반사율은 0 ≤ f ≤ n ≤ 1 근처이며, 수직 시선의 칸은 기울임이 없고 x · y 크기가 같다(엽이 노멀 둘레로 대칭)."""
    for row in rows:
        for matrix, amplitude in row:
            if not all(math.isfinite(value) for value in matrix + amplitude):
                raise CommandError("LTC table has a non-finite value")
            if not (0.0 <= amplitude[1] <= amplitude[0] <= 1.05):
                raise CommandError(f"LTC amplitude out of range: {amplitude}")
    for matrix, _ in rows[0]:
        if abs(matrix[0] - 1.0) > 0.02 or abs(matrix[1]) > 0.02 * abs(matrix[3]) or abs(matrix[2]) > 0.02 * abs(matrix[3]):
            raise CommandError(f"a normal-incidence cell is not symmetric about the normal: {matrix}")


def _format_float(value: float) -> str:
    """C++ float 리터럴. `1f` 는 C++ 가 받지 않으므로 소수점이나 지수가 없으면 `.0` 을 붙인다."""
    text = f"{value:.7g}"
    if "." not in text and "e" not in text:
        text += ".0"
    return text + "f"


def _write_table(path: Path, rows: list[list[Cell]]) -> None:
    lines = [
        "// Scripts/content_baking/make_ltc_table.py 가 지었다. 손으로 고치지 않는다(칸 배치는 LTCTable.h 머리 주석).",
        "// 출처: Heitz · Dupuy · Hill · Neubelt 2016 LTC 논문의 식으로 이 저장소가 새로 맞춘 값이다. 저자 공개 데이터는 쓰지 않았다.",
        "// clang-format off",
    ]
    for row_index, row in enumerate(rows):
        lines.append(f"// 행 {row_index}")
        for matrix, amplitude in row:
            lines.append("    " + ", ".join(_format_float(value) for value in matrix + amplitude) + ",")
    lines.append("// clang-format on")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


class MakeLtcTableCommand(Command):
    name = "make-ltc-table"
    help = "면광원 LTC 표(64 x 64)를 GGX 엽에 다시 맞춰 Source/Engine/Rendering/Renderer/Lighting/LTCTableData.generated.inl 에 쓴다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--rows", type=int, default=TABLE_SIZE, help="앞에서부터 맞출 행 수. 64 보다 작으면 검사만 하고 쓰지 않는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        row_count = max(1, min(args.rows, TABLE_SIZE))
        with ProcessPoolExecutor() as executor:
            rows = list(executor.map(_fit_row, range(row_count)))
        _validate_table(rows)
        if row_count < TABLE_SIZE:
            print(f"[make-ltc-table] fitted {row_count} rows - not written")
            return ExitCode.PASSED
        _write_table(context.root / OUTPUT, rows)
        print(f"[make-ltc-table] wrote {OUTPUT}")
        return ExitCode.PASSED

