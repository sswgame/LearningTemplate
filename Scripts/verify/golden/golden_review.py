"""
골든 어긋남을 사람이 판정하도록 옛 그림 · 새 그림 · 차이를 나란히 그린 PNG 를 만든다. 검증 단계가 아니라 사람이 보는 도구다.

  py -3 -m Scripts golden-review                      # 실패 요약의 진 골든: 옛 = 지금 골든, 새 = 가장 최근 실행이 찍은 그림
  py -3 -m Scripts golden-review --golden <골든> ...  # 골든을 직접 고른다(엔진 id `fixture/golden/…` 나 Test/Integration/Scenario/Fixtures/golden 아래 경로)
  py -3 -m Scripts golden-review --old <폴더>         # 다시 뜬 뒤: 옛 = <폴더>/<골든 파일 이름>(옮겨 둔 옛 골든), 새 = 지금 골든

골든 목록은 --golden 이 없으면 메인 작업 폴더의 build/Verify/failures.md 에 있는 `differs from its golden: <그림> vs <골든>:` 줄에서 읽는다.
찍은 그림은 엔진 판정(`AutomationImage::reduce`)과 같은 식으로 시나리오 `<ExpectImage golden=… region=…>` 의 영역을 잘라 골든 크기로 상자 평균한다.
골든은 그 영역만 담은 그림이라 전체 화면을 줄여 견주면 다른 곳을 보게 된다. 영역이 없으면 전체 화면이다.
줄마다 옛 · 새 · 차이(×6) 세 칸, 5 줄마다 PNG 한 장을 --out(기본 build/golden-review)에 쓰고, 장마다 줄 이름을 표준 출력에 찍는다.
"""

from __future__ import annotations

import argparse
import re
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass
from pathlib import Path

from common.project_constants import DIR_AUTOMATION, RELEASE_PRESET
from common.script_command import Command, CommandError, ScriptContext
from common.exit_code import ExitCode
from common.png import write_rgb_png
from common.golden_names import (
    GOLDEN_ROOT, GoldenMetaError, find_golden_scenario, is_golden_path, make_golden_path, parse_golden_image, parse_mismatched_shots, read_scenario_name_text,
)
from common.project_paths import get_build_dir
from verify.preflight.verify_record import FAILURES_TABLE

# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다
import numpy as np

ROWS_PER_SHEET = 5
DIFF_GAIN = 6
CELL_SCALE = 3   # 골든은 가로 160 화소 이하라 그대로는 판정하기에 작다
GAP = 4
BACKGROUND = 48
PPM_HEAD = re.compile(rb"P6\s+(\d+)\s+(\d+)\s+255\s")


@dataclass(frozen=True)
class Region:
    """`AutomationImageRegion` — 그림 크기에 대한 비율(0..1)."""

    x0: float = 0.0
    y0: float = 0.0
    x1: float = 1.0
    y1: float = 1.0

    @staticmethod
    def parse(text: str) -> Region:
        """`x0,y0,x1,y1`(0..1, x0<x1, y0<y1). 엔진 `AutomationImage::tryParseRegion` 과 같은 규칙이고 어기면 멈춘다."""
        parts = [part.strip() for part in text.split(",") if part.strip()]
        try:
            values = [float(part) for part in parts]
        except ValueError:
            values = []
        if len(values) != 4 or not all(0.0 <= value <= 1.0 for value in values) or values[0] >= values[2] or values[1] >= values[3]:
            raise CommandError(f"region 은 0..1 의 x0,y0,x1,y1(x0<x1, y0<y1)이어야 한다: {text}")
        return Region(*values)

    def to_pixels(self, width: int, height: int) -> tuple[int, int, int, int]:
        """화소 사각형 [x0, x1) × [y0, y1). 엔진 `AutomationImage::reduce` 와 같은 float32 식(시작은 내림, 끝은 반올림)."""
        f32 = np.float32
        x0 = int(f32(self.x0) * f32(width))
        y0 = int(f32(self.y0) * f32(height))
        x1 = min(width, int(f32(self.x1) * f32(width) + f32(0.5)))
        y1 = min(height, int(f32(self.y1) * f32(height) + f32(0.5)))
        if x1 <= x0 or y1 <= y0:
            raise CommandError(f"영역이 {width}x{height} 그림의 화소를 하나도 덮지 않는다")
        return x0, y0, x1, y1


def reduce_box(image: np.ndarray, rect: tuple[int, int, int, int], width: int, height: int) -> np.ndarray:
    """@p rect 를 width × height 로 상자 평균한다. 칸 나누기 · 반올림은 엔진 `AutomationImage::reduce` 와 같다."""
    x0, y0, x1, y1 = rect
    source_width, source_height = x1 - x0, y1 - y0
    sx0 = x0 + np.arange(width) * source_width // width
    sx1 = np.maximum(sx0 + 1, x0 + np.arange(1, width + 1) * source_width // width)
    sy0 = y0 + np.arange(height) * source_height // height
    sy1 = np.maximum(sy0 + 1, y0 + np.arange(1, height + 1) * source_height // height)
    total = np.zeros((image.shape[0] + 1, image.shape[1] + 1, 3), dtype=np.int64)
    total[1:, 1:] = image.astype(np.int64).cumsum(0).cumsum(1)
    block = (total[np.ix_(sy1, sx1)] - total[np.ix_(sy0, sx1)] - total[np.ix_(sy1, sx0)] + total[np.ix_(sy0, sx0)])
    count = ((sy1 - sy0)[:, None] * (sx1 - sx0)[None, :])[:, :, None]
    return ((block + count // 2) // count).astype(np.uint8)


def read_ppm(path: Path) -> np.ndarray:
    """엔진이 쓰는 PPM(P6, 최대값 255)을 높이 × 너비 × 3 으로. 머리말이 다르거나 화소가 모자라면 멈춘다."""
    data = path.read_bytes()
    match = PPM_HEAD.match(data)
    if match is None:
        raise CommandError(f"P6 PPM 이 아니다: {path}")
    width, height = int(match.group(1)), int(match.group(2))
    pixels = data[match.end():match.end() + width * height * 3]
    if len(pixels) != width * height * 3:
        raise CommandError(f"화소가 모자란다: {path}")
    return np.frombuffer(pixels, dtype=np.uint8).reshape(height, width, 3)


def write_png(path: Path, image: np.ndarray) -> None:
    """RGB 8 비트 PNG."""
    height, width, _ = image.shape
    write_rgb_png(path, width, (image[row].tobytes() for row in range(height)))


def find_expect_image(xml_text: str, golden_name: str) -> dict[str, str] | None:
    """시나리오 글에서 `golden` 이 @p golden_name 인 첫 `<ExpectImage>` 의 속성(이름은 소문자). 태그 · 속성 이름은 대소문자를 가리지 않는다."""
    for element in ElementTree.fromstring(xml_text).iter():
        if isinstance(element.tag, str) and element.tag.lower() == "expectimage":
            attributes = {key.lower(): value for key, value in element.attrib.items()}
            if attributes.get("golden") == golden_name:
                return attributes
    return None


@dataclass(frozen=True)
class GoldenSource:
    scenario_name: str
    expect: dict[str, str]   # `<ExpectImage>` 속성


def read_golden_source(root: Path, golden_path: str) -> GoldenSource:
    """골든(저장소 경로)의 시나리오 이름과 그 골든을 쓴 `<ExpectImage>`. 시나리오나 단언을 찾지 못하면 멈춘다."""
    name = parse_golden_image(golden_path)
    if name is None or not is_golden_path(golden_path):
        raise CommandError(f"골든 그림이 아니다: {golden_path}")
    try:
        scenario_path = find_golden_scenario(root, golden_path)   # 메타의 `scenario` 칸
    except GoldenMetaError as problem:
        raise CommandError(str(problem)) from problem
    scenario_text = (root / scenario_path).read_text(encoding="utf-8")
    scenario_name = read_scenario_name_text(scenario_text)
    file_key = name.key.rpartition("/")[2]
    if scenario_name is None or not file_key.startswith(scenario_name + "."):
        raise CommandError(f"{golden_path} 의 이름이 메타가 가리키는 시나리오 {scenario_path} 의 이름({scenario_name})으로 시작하지 않는다")
    golden_name = file_key[len(scenario_name) + 1:]
    expect = find_expect_image(scenario_text, golden_name)
    if expect is None:
        raise CommandError(f"{scenario_path} 에 <ExpectImage golden=\"{golden_name}\"> 가 없다")
    return GoldenSource(scenario_name, expect)


def _find_latest_shot(automation_root: Path, scenario_name: str, shot: str) -> Path:
    """`Automation/<시나리오>/<pid>/…/<그림>` 가운데 가장 최근 것. 없으면 멈춘다."""
    list_found = [path for path in (automation_root / scenario_name).rglob(Path(shot).name) if path.is_file()]
    if not list_found:
        raise CommandError(f"찍은 그림이 없다: {automation_root / scenario_name}/*/{Path(shot).name}")
    return max(list_found, key=lambda path: path.stat().st_mtime)


def to_golden_path(root: Path, text: str) -> str:
    """`--golden` 글(엔진 id · 저장소 경로 · 절대 경로)을 골든 저장소 경로로. 골든 뿌리 밖이면 멈춘다."""
    path = Path(text)
    if path.is_absolute() and not path.resolve().is_relative_to(root.resolve()):
        raise CommandError(f"저장소 밖 경로다(골든은 {GOLDEN_ROOT} 아래): {text}")
    relative = path.resolve().relative_to(root.resolve()).as_posix() if path.is_absolute() else text.replace("\\", "/")
    golden_path = relative if is_golden_path(relative) else make_golden_path(root, relative)
    if golden_path is None:
        raise CommandError(f"골든이 아니다(엔진 id 나 {GOLDEN_ROOT} 아래 경로): {text}")
    return golden_path


def make_row(old: np.ndarray, new: np.ndarray) -> np.ndarray:
    """옛 · 새 · 차이(×DIFF_GAIN) 세 칸을 CELL_SCALE 배로 키워 가로로 잇는다. 크기가 다르면 차이 칸은 비운다."""
    if old.shape == new.shape:
        diff = np.clip(np.abs(old.astype(np.int16) - new.astype(np.int16)) * DIFF_GAIN, 0, 255).astype(np.uint8)
    else:
        diff = np.zeros_like(old)
    cells = [cell.repeat(CELL_SCALE, 0).repeat(CELL_SCALE, 1) for cell in (old, new, diff)]
    height = max(cell.shape[0] for cell in cells)
    row = np.full((height, sum(cell.shape[1] for cell in cells) + GAP * 2, 3), BACKGROUND, dtype=np.uint8)
    x = 0
    for cell in cells:
        row[:cell.shape[0], x:x + cell.shape[1]] = cell
        x += cell.shape[1] + GAP
    return row


def _stack_rows(rows: list[np.ndarray]) -> np.ndarray:
    width = max(row.shape[1] for row in rows)
    sheet = np.full((sum(row.shape[0] for row in rows) + GAP * (len(rows) - 1), width, 3), BACKGROUND, dtype=np.uint8)
    y = 0
    for row in rows:
        sheet[y:y + row.shape[0], :row.shape[1]] = row
        y += row.shape[0] + GAP
    return sheet


class GoldenReviewCommand(Command):
    name = "golden-review"
    help = "진 골든의 옛 그림 · 새 그림 · 차이(×6)를 영역대로 잘라 5 줄씩 PNG 로 그린다(판정은 사람이, --old 는 다시 뜬 뒤 견주기)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--golden", nargs="+", help="볼 골든(엔진 id 나 골든 파일 경로). 없으면 build/Verify/failures.md 의 진 골든")
        parser.add_argument("--old", type=Path, help="옮겨 둔 옛 골든 폴더 — 주면 옛 = 이 폴더의 같은 파일 이름, 새 = 지금 골든")
        parser.add_argument("--preset", default=RELEASE_PRESET, help="찍은 그림을 찾을 빌드 프리셋")
        parser.add_argument("--out", type=Path, help="PNG 를 쓸 폴더(기본 메인 작업 폴더의 build/golden-review)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        map_shot: dict[str, str] = {}
        if args.golden:
            list_golden = [to_golden_path(root, text) for text in args.golden]
        else:
            failures = context.main_root / FAILURES_TABLE
            if not failures.is_file():
                raise CommandError(f"{failures} 가 없다 — --golden 으로 고른다")
            map_shot = {to_golden_path(root, golden_id): shot for golden_id, shot in parse_mismatched_shots(failures.read_text(encoding="utf-8")).items()}
            list_golden = sorted(map_shot)
        if not list_golden:
            print("[golden-review] 볼 골든이 없다")
            return ExitCode.PASSED
        automation_root = get_build_dir(args.preset, context.main_root) / "Bin" / DIR_AUTOMATION

        list_row: list[tuple[str, np.ndarray]] = []
        list_error: list[str] = []
        for golden_id in list_golden:
            try:
                golden = read_ppm(root / golden_id)
                if args.old is not None:
                    list_row.append((golden_id, make_row(read_ppm(args.old / Path(golden_id).name), golden)))
                    continue
                source = read_golden_source(root, golden_id)
                shot = read_ppm(_find_latest_shot(automation_root, source.scenario_name, map_shot.get(golden_id) or source.expect.get("file", "")))
                region = Region.parse(source.expect["region"]) if source.expect.get("region") else Region()
                rect = region.to_pixels(shot.shape[1], shot.shape[0])
                list_row.append((golden_id, make_row(golden, reduce_box(shot, rect, golden.shape[1], golden.shape[0]))))
            except (CommandError, OSError, ElementTree.ParseError) as error:
                list_error.append(f"{golden_id}: {error}")

        out = args.out or context.main_root / "build" / "golden-review"
        out.mkdir(parents=True, exist_ok=True)
        for stale in out.glob("golden-review-*.png"):
            stale.unlink()
        for index in range(0, len(list_row), ROWS_PER_SHEET):
            chunk = list_row[index:index + ROWS_PER_SHEET]
            sheet = out / f"golden-review-{index // ROWS_PER_SHEET + 1}.png"
            write_png(sheet, _stack_rows([row for _, row in chunk]))
            print(sheet)
            for number, (golden_id, _) in enumerate(chunk, 1):
                print(f"  {number}: {golden_id}")
        for error in list_error:
            print(f"[golden-review] 건너뜀 {error}")
        print(f"[golden-review] {len(list_row)} 줄 — 칸은 {'옮겨 둔 옛 골든' if args.old else '지금 골든'} · "
              f"{'지금 골든' if args.old else '찍은 그림(영역 · 골든 크기)'} · 차이 ×{DIFF_GAIN}")
        return ExitCode.FAILURE if list_error else ExitCode.PASSED
