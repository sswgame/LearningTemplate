"""
Scripts/verify/golden_review.py

사람이 눈으로 보는 시나리오 도구 — 진 골든 견주기(`golden-review`), 골든 다시 뜨기(`regen-goldens`), RenderDoc 캡처 읽기(`render-doc-inspect`), 창을 띄워 돌리기(`watch-scenarios`).
"""

from __future__ import annotations

import argparse
import json
import numpy as np
import os
import re
import shutil
import tempfile
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Sequence

from common.command_output import Problem, output
from common import app_run
from common.content_layout import (GOLDEN_ROOT, GoldenMetaError, IMAGE_SUFFIX, find_editor_stage_id, find_golden_scenario, is_golden_path, make_golden_path,
                                   parse_golden_image, parse_mismatched_goldens, parse_mismatched_shots, parse_recorded_goldens, read_scenario_name_text)
from common.host_platform import is_windows_host
from common.image_files import write_rgb_png
from common.key_tables import ReportKey
from common.project_constants import DIR_AUTOMATION, RELEASE_PRESET
from common.project_paths import get_build_dir
from common.run_process import ExitCode, run_process
from common.script_command import Command, CommandError, ScriptContext, require_preset_build
from common.tool_download import load_search_paths
from verify.verify_record import FAILURES_TABLE, read_reports


# ------------------------------------------------------------------------------
# 골든 어긋남을 사람이 판정하도록 옛 그림 · 새 그림 · 차이를 나란히 그린 PNG 를 만든다(`GoldenReviewCommand`)
# ------------------------------------------------------------------------------
# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다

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


def find_shot_path(root: Path, list_report: Sequence[dict], golden_path: str, shot: str) -> Path:
    """
    골든 @p golden_path(저장소 경로)를 견준 가장 최근 실행이 찍은 그림 @p shot(시나리오의 `file`, 실행 폴더 기준). 없으면 멈춘다.
    실행은 단계 보고의 `goldenSamples[].golden` 으로 찾고 폴더는 그 보고의 `outputFolder` 다. 골든 이름이 백엔드를 담으므로 그 백엔드가 찍은 그림이다 —
    시나리오 폴더에서 같은 이름의 가장 새 파일을 고르면 백엔드마다의 줄이 모두 마지막에 돈 백엔드의 그림이 된다.
    """
    list_found = [report for report in list_report if report.get(ReportKey.outputFolder)
                  and any(to_golden_path(root, sample[ReportKey.golden]) == golden_path for sample in report.get(ReportKey.goldenSamples, []))]
    if not list_found:
        raise CommandError(f"{golden_path} 를 견준 실행의 단계 보고가 없다(`{ReportKey.outputFolder}` · `{ReportKey.goldenSamples}` 칸) — 기록 모드가 아닌 실행을 지금 앱으로 다시 돌린다")
    path = Path(max(list_found, key=lambda report: report.get(ReportKey.startedAtUnixMs, 0))[ReportKey.outputFolder]) / shot
    if not path.is_file():
        raise CommandError(f"찍은 그림이 없다: {path}")
    return path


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

    name = "golden-review"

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
            output.add_summary("볼 골든이 없다")
            return ExitCode.PASSED
        list_report = [] if args.old is not None else read_reports([get_build_dir(args.preset, context.main_root) / "Bin" / DIR_AUTOMATION])

        list_row: list[tuple[str, np.ndarray]] = []
        list_error: list[str] = []
        for golden_id in list_golden:
            try:
                golden = read_ppm(root / golden_id)
                if args.old is not None:
                    list_row.append((golden_id, make_row(read_ppm(args.old / Path(golden_id).name), golden)))
                    continue
                source = read_golden_source(root, golden_id)
                shot = read_ppm(find_shot_path(root, list_report, golden_id, map_shot.get(golden_id) or source.expect.get("file", "")))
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
            output.data(str(sheet))
            for number, (golden_id, _) in enumerate(chunk, 1):
                output.data(f"  {number}: {golden_id}")
        for error in list_error:
            output.problem(Problem(f"건너뜀 — {error}"))
        output.add_summary(f"{len(list_row)} 줄 — 칸은 {'옮겨 둔 옛 골든' if args.old else '지금 골든'} · "
                           f"{'지금 골든' if args.old else '찍은 그림(영역 · 골든 크기)'} · 차이 ×{DIFF_GAIN}")
        return ExitCode.FAILURE if list_error else ExitCode.PASSED


# ------------------------------------------------------------------------------
# 허용치를 넘어 진 골든만 다시 뜬다(`RegenGoldensCommand`)
# ------------------------------------------------------------------------------
class RegenGoldensCommand(Command):
    """
    허용치를 넘어 진 골든만 다시 뜬다(py -3 -m Scripts regen-goldens <체인> [--backend X] [--preset Ninja-Release]).

      1. 체인을 기록 없이 돌려 `differs from its golden: <찍은 것> vs <골든>.ppm:` 줄의 골든을 모은다.
      2. 그 골든의 `.ppm` 만 지운다. `.golden.json`(시나리오가 덮은 허용치 · 기록 정보)은 남긴다.
      3. `-scenario-record-missing-golden` 으로 다시 돌려 지운 것만 새로 뜬다. 원래 없던 골든을 이 실행이 썼으면 지우고 알린다(뜨려던 것이 아니다).
      4. 1 로 돌아가 어긋남이 없으면 끝(최대 --rounds 번). 새로 뜬 그림은 사람이 보고 커밋한다.

    `-scenario-update-golden`(모든 골든을 다시 씀)은 쓰지 않는다. 지지 않은 골든까지 흔들림만큼 바뀌어 리뷰할 diff 가 커진다.
    보고 · 로그는 `build/<프리셋>/Bin/Automation/RegenGoldens/<체인>/round<N>.<check|record>/` 에 남는다.
    """

    name = "regen-goldens"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('chain', help='ctest 체인 이름에서 `Scenario.` 뒤(예: hub.shooter3d)')
        parser.add_argument('--backend', help='이 백엔드 하나에서만 돈다(나누기를 빼고 모든 단계를). 없으면 체인 명령 그대로')
        parser.add_argument('--preset', default=RELEASE_PRESET)
        parser.add_argument('--rounds', type=int, default=3, help='확인 · 다시 뜨기를 되풀이할 최대 횟수')

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        build_dir = get_build_dir(args.preset)
        chain_command = app_run.find_chain_command(build_dir, args.chain)
        output_root = build_dir / 'Bin' / DIR_AUTOMATION / 'RegenGoldens' / args.chain

        def run_chain(round_number: int, record: bool) -> tuple[int, str]:
            folder = output_root / f'round{round_number}.{"record" if record else "check"}'
            shutil.rmtree(folder, ignore_errors=True)
            command = make_regen_command(chain_command, args.backend, folder, record)
            result = run_process(app_run.pack_response_file(command, folder), cwd=build_dir / 'Bin', log=folder / 'console.out')
            return result.return_code, _read_folder_text(folder)

        return record_mismatched_goldens(run_chain, context.root, args.rounds)


def make_regen_command(chain_command: list[str], backend: str | None, folder: Path, record: bool) -> list[str]:
    """체인 명령에 보고 · 로그를 @p folder 로 돌리고 이어 가기(뒤 단계의 골든도 한 번에 모은다)를 붙인다. @p backend 를 주면 그 백엔드 하나에서 모든 단계를 돈다."""
    stages = app_run.read_chain_stages(chain_command)
    if backend is not None:
        command = app_run.make_stage_run_command(chain_command, stages, backend, report=folder / 'report.json', log_file=folder / 'chain.log')
    else:
        command = app_run.without(chain_command, 'scenario-keep-going', 'scenario-report', 'log-file')
        command += [app_run.flag('scenario-keep-going'), app_run.option('scenario-report', folder / 'report.json'),
                    app_run.option('log-file', folder / 'chain.log')]
    return [*command, app_run.flag('scenario-record-missing-golden')] if record else command


def _read_folder_text(folder: Path) -> str:
    """실행 폴더의 콘솔 출력과 로그(부모 · 백엔드별 `chain.<백엔드>.log`)를 합친다."""
    return ''.join(path.read_text(encoding='utf-8', errors='replace') for path in sorted(folder.glob('*')) if path.is_file() and path.suffix in ('.log', '.out'))


def resolve_golden(root: Path, golden_id: str) -> Path:
    """로그에서 읽은 골든 id 를 저장소 골든 뿌리 아래 그림 파일로. 골든 폴더의 `.ppm` 이 아니거나 그 뿌리 밖이면 멈춘다(로그 글로 다른 파일을 지우지 않게)."""
    relative = make_golden_path(root, golden_id)
    path = (root / relative).resolve() if relative is not None else None
    if path is None or not golden_id.endswith(IMAGE_SUFFIX) or not path.is_relative_to((root / GOLDEN_ROOT).resolve()):
        raise CommandError(f'골든 그림이 아니다: {golden_id}')
    return path


def record_mismatched_goldens(run_chain: Callable[[int, bool], tuple[int, str]], root: Path, rounds: int) -> int:
    """
    확인 → 진 골든 지우기 → 없는 것만 기록을 어긋남이 없을 때까지(최대 @p rounds 번)되풀이하고 다시 뜬 골든 목록을 낸다.
    @p run_chain 은 (회차, 기록 여부) → (종료 코드, 출력 · 로그 글)이다. 어긋남이 없어도 체인이 졌으면(크래시 · 골든 밖 실패) 끝이 아니다.
    """
    regenerated: set[str] = set()
    for round_number in range(1, rounds + 1):
        exit_code, text = run_chain(round_number, False)
        mismatched = parse_mismatched_goldens(text)
        output.step(f'{round_number} 회: 허용치를 넘은 골든 {len(mismatched)} 개 (종료 코드 {exit_code})')
        if not mismatched:
            for golden in sorted(regenerated):
                output.data(f'  다시 뜸: {golden}')
            if exit_code != 0:
                output.problem(Problem(f'골든 어긋남은 없지만 체인이 졌다(종료 코드 {exit_code}) — 보고 폴더의 다른 실패를 본다'))
                return 1
            output.add_summary(f'다시 뜬 골든 {len(regenerated)} 개. 그림을 보고 커밋한다')
            return 0
        for golden in sorted(mismatched):
            resolve_golden(root, golden).unlink(missing_ok=True)
        _, text = run_chain(round_number, True)
        recorded = parse_recorded_goldens(text)
        for golden in sorted(recorded - mismatched):
            resolve_golden(root, golden).unlink(missing_ok=True)
            output.data(f'  원래 없던 골든이라 지움(이 명령은 진 것만 뜬다): {golden}')
        for golden in sorted(mismatched - recorded):
            output.problem(Problem(f'지웠지만 다시 뜨지 않음(그 단계가 돌지 않았다): {golden}', fix=f'git checkout -- {make_golden_path(root, golden)}'))
        regenerated |= mismatched & recorded
    output.problem(Problem(f'{rounds} 회 뒤에도 어긋남이 남았다 — 흔들리는 골든이면 scenario-bisect --golden-margins 로 여유를 본다'))
    return 1


# ------------------------------------------------------------------------------
# RenderDoc 캡처(`RenderDocInspectCommand`)
# ------------------------------------------------------------------------------
REQUEST_VARIABLE = "SW_RENDERDOC_REQUEST"   # 요청 JSON 경로. qrenderdoc 이 위치 인자를 캡처 파일로 먹어 스크립트 인자를 넘길 자리가 없다
CAPTURE_GLOB = "capture_frame*.rdc"       # RenderDocCapture::makeCaptureFilePathTemplate 의 `capture` 뒤에 RenderDoc 이 `_frame<N>.rdc` 를 붙인다

# qrenderdoc 의 내장 파이썬 3.8 에서 돈다. 3.9 뒤 문법(`X | Y` 형식 · removeprefix · match)을 쓰지 않는다.
# 리플레이는 qrenderdoc 이 이미 초기화했으므로 InitialiseReplay · ShutdownReplay 를 부르지 않는다(다시 초기화할 수 없다).
# SystemExit 아닌 예외가 밖으로 나가면 qrenderdoc 이 UI 를 띄워 기다리므로, 몸통은 모든 예외를 결과 JSON 의 error 로 옮기고 늘 sys.exit 한다.
REPLAY_SCRIPT = r'''
import json
import os
import sys
import traceback

rd = None   # main 이 try 안에서 import 한다 — import 실패도 결과 JSON 의 error 로 남긴다


def find_vertex_invocations(controller):
    """드로우 이벤트마다 정점 셰이더 호출 수. 이 GPU · API 가 세지 못하면 멈춘다."""
    counter = rd.GPUCounter.VSInvocations
    if counter not in controller.EnumerateCounters():
        raise RuntimeError("이 GPU · API 의 리플레이는 정점 셰이더 호출 수를 세지 못한다")
    return {entry.eventId: entry.value.u64 for entry in controller.FetchCounters([counter])}


def measure_vertex_read(controller, action, state):
    """드로우 하나의 [정점 셰이더 호출 수, 읽은 정점 바이트]. 카운터가 값을 주지 않은 드로우는 세지 않고 그 수를 남긴다."""
    invocations = state["invocations"].get(action.eventId)
    if invocations is None:
        state["uncounted_draw"] += 1
        return 0, 0
    if invocations == 0:
        return 0, 0
    controller.SetFrameEvent(action.eventId, False)
    pipeline = controller.GetPipelineState()
    slots = {entry.vertexBuffer for entry in pipeline.GetVertexInputs() if entry.used and not entry.perInstance}
    buffers = pipeline.GetVBuffers()
    return invocations, invocations * sum(buffers[slot].byteStride for slot in slots)


def collect_actions(controller, list_action, depth, structured, state):
    """액션 트리를 차례로 돌며 액션 · 마커를 모으고 이 줄 아래 [드로우 수, 정점 수, 정점 바이트] 를 돌려준다."""
    total = [0, 0, 0]
    for action in list_action:
        name = action.GetName(structured)
        state["list_action"].append([action.eventId, depth, name])
        state["event_count"] = max(state["event_count"], action.eventId)
        marker = None
        if action.flags & rd.ActionFlags.PushMarker:
            marker = [action.eventId, depth, name, 0, 0, 0]
            state["list_marker"].append(marker)
        if action.flags & rd.ActionFlags.Drawcall:
            total[0] += 1
            state["last_draw"] = action
            if state["invocations"] is not None:
                vertices, vertex_bytes = measure_vertex_read(controller, action, state)
                total[1] += vertices
                total[2] += vertex_bytes
        child_total = collect_actions(controller, action.children, depth + 1, structured, state)
        if marker is not None:
            marker[3:] = child_total
        total = [mine + below for mine, below in zip(total, child_total)]
    return total


def save_png(controller, action, path, result):
    """action 직후의 첫 색 출력을 PNG 로 쓴다. 못 쓰면 png_error 에 까닭을 남긴다."""
    if action is None:
        result["png_error"] = "캡처에 드로우가 없다"
        return
    resource = action.outputs[0]
    if resource == rd.ResourceId.Null():
        result["png_error"] = "마지막 드로우에 색 출력이 없다"
        return
    controller.SetFrameEvent(action.eventId, True)
    save = rd.TextureSave()
    save.resourceId = resource
    save.mip = 0
    save.slice.sliceIndex = 0
    save.alpha = rd.AlphaMapping.Preserve
    save.destType = rd.FileType.PNG
    saved = controller.SaveTexture(save, path)
    if saved != rd.ResultCode.Succeeded:
        result["png_error"] = str(saved)
        return
    result["png"] = path


def read_capture(request, result):
    capture = rd.OpenCaptureFile()
    controller = None
    try:
        opened = capture.OpenFile(request["capture"], "", None)
        if opened != rd.ResultCode.Succeeded:
            raise RuntimeError("캡처를 열지 못했다: " + str(opened))
        if capture.LocalReplaySupport() == rd.ReplaySupport.Unsupported:
            raise RuntimeError("이 기계에서 리플레이할 수 없는 캡처다(그래픽 API · GPU 를 본다)")
        replayed, controller = capture.OpenCapture(rd.ReplayOptions(), None)
        if replayed != rd.ResultCode.Succeeded:
            raise RuntimeError("리플레이를 시작하지 못했다: " + str(replayed))
        structured = controller.GetStructuredFile()
        state = {"list_action": [], "list_marker": [], "event_count": 0, "last_draw": None, "uncounted_draw": 0,
                 "invocations": find_vertex_invocations(controller) if request["vertices"] else None}
        result["draw_count"] = collect_actions(controller, controller.GetRootActions(), 0, structured, state)[0]
        result["api"] = str(controller.GetAPIProperties().pipelineType)
        for key in ("list_action", "list_marker", "event_count", "uncounted_draw"):
            result[key] = state[key]
        last = state["last_draw"]
        result["last_draw"] = None if last is None else [last.eventId, last.GetName(structured)]
        if request["png"]:
            save_png(controller, last, request["png"], result)
    finally:
        if controller is not None:
            controller.Shutdown()
        capture.Shutdown()


def main():
    global rd
    with open(os.environ["SW_RENDERDOC_REQUEST"], encoding="utf-8") as stream:
        request = json.load(stream)
    result = {"error": None, "png": None, "png_error": None}
    try:
        import renderdoc as rd
        read_capture(request, result)
    except Exception:
        result["error"] = traceback.format_exc()
    with open(request["result"], "w", encoding="utf-8") as stream:
        json.dump(result, stream, ensure_ascii=False)


try:
    main()
finally:
    sys.exit(0)
'''


def find_replay_program(main_root: Path) -> Path:
    """
    qrenderdoc 실행 파일. Windows 는 `setup --install` 이 받는 `Tools/RenderDoc`(gitignore 라 워크트리에는 없어 메인 작업 폴더에서 찾는다),
    다른 OS 는 배포판 꾸러미가 PATH 에 둔 것. 없으면 멈춘다.
    """
    if is_windows_host():
        path = main_root / load_search_paths()["renderdoc_tools_subdir"] / "qrenderdoc.exe"
        if not path.is_file():
            raise CommandError(f"{path} 가 없다. `py -3 -m Scripts setup --install` 로 RenderDoc 을 받는다")
        return path
    found = shutil.which("qrenderdoc")
    if found is None:
        raise CommandError("PATH 에 qrenderdoc 이 없다. 배포판 꾸러미(renderdoc)를 깐다")
    return Path(found)


def find_latest_capture(main_root: Path, preset: str | None) -> Path:
    """
    메인 작업 폴더 `build/<프리셋>/Bin/RenderDoc/capture_frame*.rdc` 가운데 가장 최근 것. @p preset 이 없으면 모든 프리셋에서 고른다
    (단독 재현은 Debug, 체인은 Release 에서 돈다). 없으면 멈춘다.
    """
    pattern = f"{preset or '*'}/Bin/RenderDoc/{CAPTURE_GLOB}"   # get_build_dir 의 `build/<프리셋>` 자리
    list_found = [path for path in (main_root / "build").glob(pattern) if path.is_file()]
    if not list_found:
        raise CommandError(f"{main_root / 'build' / pattern} 가 없다. App 을 -renderdoc 로 띄워 renderdoc.capture 로 뜨거나 캡처 경로를 준다")
    return max(list_found, key=lambda path: path.stat().st_mtime)


def run_replay(qrenderdoc: Path, capture: Path, png: Path | None, vertices: bool, timeout_seconds: float) -> dict[str, Any]:
    """qrenderdoc 내장 파이썬으로 캡처를 읽은 결과. 스크립트가 결과를 남기지 못했거나 오류를 적었으면 멈춘다."""
    # qrenderdoc 이 남긴 자식이 작업 폴더를 아직 쥘 수 있다(Windows). 지우기에 져도 읽은 결과는 살린다.
    with tempfile.TemporaryDirectory(prefix="render-doc-inspect-", ignore_cleanup_errors=True) as folder:
        work = Path(folder)
        script = work / "replay.py"
        script.write_text(REPLAY_SCRIPT, encoding="utf-8")
        request = work / "request.json"
        result_path = work / "result.json"
        request.write_text(json.dumps({"capture": str(capture), "png": str(png) if png else "", "vertices": vertices, "result": str(result_path)}), encoding="utf-8")
        environment = {**os.environ, REQUEST_VARIABLE: str(request)}
        process = run_process([qrenderdoc, "--py", script], cwd=work, timeout_seconds=timeout_seconds, environment=environment)
        if process.timed_out:
            # shortcut: 분석 동의 창을 미리 알아내지 않는다(사용자 설정 폴더를 읽고 쓰지 않는다), 무인 체인에 넣을 때 설정을 넘기는 길을 찾는다
            raise CommandError(f"qrenderdoc 이 {timeout_seconds:g} 초 안에 끝나지 않았다. 처음 띄운 qrenderdoc 의 분석 동의 창 같은 UI 창이 기다리고 있을 수 있다. "
                               f"{qrenderdoc} 를 한 번 열어 창에 답한 뒤 다시 돌린다")
        if not process.launched:
            raise CommandError(process.stderr)
        if not result_path.is_file():
            raise CommandError(f"qrenderdoc 이 결과를 남기지 않았다(종료 코드 {process.return_code}). 스크립트가 돌기 전에 멈췄다")
        result = json.loads(result_path.read_text(encoding="utf-8"))
    if result["error"]:
        raise CommandError(f"캡처를 읽지 못했다: {capture}\n{result['error']}")
    return result


def format_report(capture: Path, result: dict[str, Any], show_events: bool, show_vertices: bool) -> list[str]:
    """찍을 줄. 마커는 깊이대로 들여 쓰고 그 아래 드로우 수(@p show_vertices 면 읽은 정점 바이트도)를 붙인다."""
    def format_vertices(vertices: int, vertex_bytes: int) -> str:
        return f" · 정점 {vertices} · {vertex_bytes} B · 정점당 {vertex_bytes / vertices:.1f} B" if show_vertices and vertices else ""
    list_line = [f"[render-doc-inspect] {capture}",
                 f"  API {result['api']} · 이벤트 {result['event_count']} · 액션 {len(result['list_action'])} · 드로우 {result['draw_count']}",
                 f"패스(마커) {len(result['list_marker'])}"]
    list_line.extend(f"  {'  ' * depth}{event_id}: {name} (드로우 {draws}{format_vertices(vertices, vertex_bytes)})"
                     for event_id, depth, name, draws, vertices, vertex_bytes in result["list_marker"])
    if show_vertices:
        list_line.append(f"정점 수를 세지 못한 드로우 {result['uncounted_draw']}")
    if show_events:
        list_line.append("액션")
        list_line.extend(f"  {'  ' * depth}{event_id}: {name}" for event_id, depth, name in result["list_action"])
    last = result["last_draw"]
    list_line.append(f"마지막 드로우 {last[0]}: {last[1]}" if last else "마지막 드로우 없음")
    if result["png"]:
        list_line.append(f"PNG {result['png']}")
    return list_line


class RenderDocInspectCommand(Command):
    """
    RenderDoc 캡처(.rdc)를 RenderDoc 파이썬 API 로 읽어 패스(마커) 이름 · 드로우 수 · 이벤트 목록을 찍고, 마지막 드로우의 첫 렌더 타깃을 PNG 로 낸다.
    `--vertices` 는 패스마다 읽은 정점 바이트를 잰다(정점 셰이더 호출 수 × 그 PSO 가 읽는 정점 버퍼의 보폭 합. 인스턴스 스트림은 빼고 센다).

      py -3 -m Scripts render-doc-inspect                     # 가장 최근 캡처(메인 작업 폴더 build/*/Bin/RenderDoc/capture_frame*.rdc, --preset 으로 좁힌다)
      py -3 -m Scripts render-doc-inspect <캡처.rdc>
      py -3 -m Scripts render-doc-inspect --events --png out.png
      py -3 -m Scripts render-doc-inspect --vertices          # 깊이 · 그림자 패스가 위치 스트림(정점당 12 B)만 읽는가

    캡처는 App 을 `-renderdoc` 로 띄워 `renderdoc.capture` 개발 명령으로 뜬다(`RenderDocCapture` 가 `<바이너리>/RenderDoc/capture` 를 경로 틀로 준다).
    RenderDoc 배포판에는 바깥 파이썬이 import 하는 renderdoc 모듈이 없다(모듈은 그것을 지은 파이썬 판에서만 읽힌다). 그래서 qrenderdoc 의 내장
    파이썬(3.8)에서 `qrenderdoc --py <스크립트>` 로 돈다. qrenderdoc 은 리플레이를 초기화한 뒤 UI 를 띄우기 전에 스크립트를 돌리고, 스크립트가
    sys.exit 하면 UI 없이 끝난다. renderdoccmd 에는 파이썬을 돌리는 하위 명령이 없다(capture · convert · replay · thumb 등).
    출처(RenderDoc v1.47):
      https://renderdoc.org/docs/python_api/python_module.html (모듈을 배포하지 않는다)
      https://renderdoc.org/docs/python_api/faq.html#can-i-run-python-scripts-from-the-command-line (--py)
      https://github.com/baldurk/renderdoc/blob/v1.47/qrenderdoc/Code/qrenderdoc.cpp (InitialiseReplay 뒤 --py, SystemExit 만 UI 를 건너뛴다)
      https://renderdoc.org/docs/python_api/renderdoc/counters.html (GPUCounter.VSInvocations · CounterResult)
      https://renderdoc.org/docs/python_api/renderdoc/pipelines/common.html (GetVertexInputs · GetVBuffers)
      https://github.com/baldurk/renderdoc/blob/v1.47/renderdoc/driver/d3d12/d3d12_counters.cpp (VSInvocations 는 8 바이트 정수)
    """

    name = "render-doc-inspect"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("capture", nargs="?", type=Path, help="읽을 .rdc. 없으면 메인 작업 폴더 build/*/Bin/RenderDoc 의 가장 최근 캡처")
        parser.add_argument("--preset", help="capture 를 주지 않았을 때 이 빌드 프리셋의 캡처만 본다")
        parser.add_argument("--events", action="store_true", help="모든 액션(이벤트 id · 이름)을 트리대로 찍는다")
        parser.add_argument("--vertices", action="store_true", help="마커마다 정점 셰이더 호출 수와 읽은 정점 바이트(호출 수 × 읽는 정점 버퍼의 보폭 합)를 붙인다. 드로우마다 리플레이해 느리다")
        parser.add_argument("--png", type=Path, help="마지막 드로우 직후의 첫 렌더 타깃을 쓸 PNG")
        parser.add_argument("--timeout", type=float, default=300.0, help="qrenderdoc 을 기다릴 초(큰 캡처는 리플레이를 여는 데 오래 걸린다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.timeout <= 0:
            self.parser.error("--timeout 은 0 보다 커야 한다")
        if args.png is not None and args.png.suffix.lower() != ".png":
            self.parser.error(f"--png 는 .png 파일이어야 한다: {args.png}")
        qrenderdoc = find_replay_program(context.main_root)
        if args.capture is None:
            capture = find_latest_capture(context.main_root, args.preset)
        elif args.capture.is_file():
            capture = args.capture.resolve()
        else:
            raise CommandError(f"캡처 파일이 없다: {args.capture}")
        png = args.png.resolve() if args.png is not None else None
        if png is not None:
            png.parent.mkdir(parents=True, exist_ok=True)
        result = run_replay(qrenderdoc, capture, png, args.vertices, args.timeout)
        for line in format_report(capture, result, args.events, args.vertices):
            output.data(line)
        if png is not None and not result["png"]:
            raise CommandError(f"PNG 를 쓰지 못했다: {result['png_error']}")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 사람이 보면서 시나리오를 돌린다(`WatchScenariosCommand`)
# ------------------------------------------------------------------------------
class WatchScenariosCommand(Command):
    """
    사람이 보면서 시나리오를 돌린다(py -3 -m Scripts watch-scenarios [--preset 프리셋] [--backend 백엔드] [--stages a,b] [--speed N] [체인…]).

    `Scenario.<체인>` 의 ctest 명령에서 -unattended 를 뺀다 — 창이 뜨고, 단계 판정은 무인 실행과 같다. 시나리오 실행은 VSync 를 끄고 돈다(`-vsync` 를 적지 않으면).
    --speed N 은 그린 프레임 N 개마다 하나만 화면에 내보낸다(`gv_scenarioPresentInterval` — 그리기 · 사진 · 판정은 매 프레임 그대로라 결과는 같고 내보내기 대기만 준다).
    숨긴 창은 검증(`preflight.sh`)이 맡고, 이 명령은 눈으로 볼 때 쓴다. 입력은 시나리오가 잡으므로(input="exclusive") 마우스를 움직여도 판정이 바뀌지 않는다.
    돌리기 전에 프리셋을 증분 빌드한다(고친 코드 대신 옛 바이너리가 뜨지 않게). 기본: Ninja-Release, dx12, editor. --stages 는 편집기 체인(automation/engine/editor)의 단계 이름 묶음이다.
    """

    name = "watch-scenarios"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('--preset', default=RELEASE_PRESET)
        parser.add_argument('--backend', default='dx12')
        parser.add_argument('--stages')
        parser.add_argument('--speed', type=int, default=1, help='그린 프레임 N 개마다 하나를 내보낸다(1 = 매 프레임)')
        parser.add_argument('chains', nargs='*', default=['editor'])

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.speed < 1:
            self.parser.error('--speed 는 1 이상이다')
        require_preset_build(args.preset, cwd=context.root)   # 옛 바이너리를 눈으로 보지 않게
        build_dir = get_build_dir(args.preset)
        code = 0
        for chain in args.chains if args.stages is None else ['editor']:
            chain_command = app_run.without(app_run.find_chain_command(build_dir, chain), 'unattended')
            stage_paths = (app_run.read_chain_stages(chain_command) if args.stages is None
                           else [find_editor_stage_id(context.root, n) for n in args.stages.split(',')])
            log = build_dir / 'Testing' / 'Logs' / f'Watch.{chain}.log'
            command = [*app_run.make_stage_run_command(chain_command, stage_paths, args.backend, log_file=log), app_run.variable('gv_scenarioPresentInterval', args.speed)]
            output.step(f'{chain}: {args.preset} {args.backend} x{args.speed}')
            rc = output.run_child(app_run.pack_response_file(command, log.parent / f'Watch.{chain}'), cwd=build_dir / 'Bin').return_code
            output.step(f'{chain} rc={rc} 로그 {log}')
            code = code or rc
        return code
