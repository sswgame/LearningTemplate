"""
Scripts/verify/preflight/load_budget.py

부하 시나리오(`<Load>`, ctest 라벨 load)의 측정 보고(`profile.report.json`)를 예산 표(`Config/Verify/LoadBudgets.json`)와 견준다. 묶음 검증의 load 단계가 부른다.

예산은 통합이 이 기계에서 `fill` 로 여러 번 돌린 중앙값이다. 유니티 Performance Testing 이 기준선을 따로 두고 견주는 것, 언리얼 Gauntlet 성능 보고의
예산 문턱과 같은 자리다. 판정은 예산 대비 비율이다. p95 프레임 시간과 메모리 태그 최고치(엔진 설정 `_memoryBudget` 의 태그 모두)가
예산의 (1 + `_regressionRatio`) 배를 넘으면 퇴행이고, 작은 값의 흔들림은 절대 여유(`_minFrameMilliseconds` · `_minMegabytes`)로 덮는다.
한 번 넘은 시나리오는 load 단계가 두 번 더 돌리고 세 보고의 중앙값으로 다시 본다(한 번의 흔들림으로 지지 않게, docs/agents/Testing.md).
태그 최고치가 엔진 예산(보고의 `_budgetBytes`)을 넘으면 기준선과 무관하게 진다.
보고의 칸 이름은 `Config/Dev/ScriptReadKeys.json`(`common/script_read_keys.py`)이다.

  py -3 -m Scripts load-budget check --since <표지 파일> [--preset Ninja-Release]   # 표지 뒤에 쓴 보고만 본다. 퇴행이면 끝 줄 LOAD_OVER_BUDGET=<파일 줄기 …>
  py -3 -m Scripts load-budget fill [--preset Ninja-Release] [--runs N]             # ctest -L ^load$ 를 N 번 돌려 중앙값을 표에 쓴다(통합만, 결과를 커밋한다)
"""

from __future__ import annotations

import argparse
import itertools
import json
import statistics
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Mapping, Sequence

from common.config_file import ConfigError, require_config, require_table, require_value
from common.content_roots import AUTOMATION, DEVELOPMENT, get_content_layout, load_domain_roles
from common.exit_code import ExitCode
from common.golden_names import read_scenario_name_text
from common.project_constants import DIR_AUTOMATION, RELEASE_PRESET
from common.project_paths import get_bin_dir, get_build_dir
from common.run_process import run_process
from common.script_command import Command, CommandError, ScriptContext
from common.script_read_keys import ScriptMember
from common.verify_lines import OVER_BUDGET_LINE

BUDGETS_PATH = Path("Config/Verify/LoadBudgets.json")
ENGINE_CONFIG_PATH = Path("Config/Engine/EngineConfig.json")
REPORT_NAME = "profile.report.json"
ReportField = ScriptMember.FrameProfileReport     # 보고의 칸 이름
TagField = ScriptMember.FrameProfileMemoryTag
# 부하 시나리오 자리(자동화 폴더 기준) — Test/Integration/Scenario/CMakeLists.txt 의 `sw_add_load_scenario_internal` 가 줍는 폴더와 같다.
LOAD_SCENARIO_GLOBS = ("*/load/*.scenario.xml", "engine/editor/load/*.scenario.xml")
BYTES_PER_MEGABYTE = 1024 * 1024
MICROSECONDS_PER_MILLISECOND = 1000


@dataclass(frozen=True)
class LoadScenario:
    name: str   # `<Scenario name>` — 보고 폴더(`Automation/<이름>/<pid>/`)와 예산 표의 키
    stem: str   # 파일 줄기 — ctest 이름의 끝(`….load.<줄기>`)


@dataclass(frozen=True)
class LoadSample:
    # (빌드, 플랫폼, RHI) — 예산을 잰 조건과 다르면 견주지 않는다.
    # shortcut: 기계 · CPU 는 키에 없어 다른 기계도 같은 조건으로 본다, 두 번째 기계에서 묶음 검증을 돌리게 되면 호스트를 더한다
    condition: tuple[str, str, str]
    p95_frame_ms: float
    peak_megabytes: dict[str, float]     # 태그 → 측정 창 최고치
    budget_megabytes: dict[str, float]   # 태그 → 엔진 설정 예산(0 이면 없음)


@dataclass(frozen=True)
class Problem:
    scenario: str
    text: str
    regressed: bool   # 다시 돌려 중앙값으로 볼 퇴행인가(거짓이면 표 · 보고 결함이라 다시 돌려도 같다)


def list_load_scenarios(project_root: Path) -> list[LoadScenario]:
    """개발 전용 콘텐츠의 부하 시나리오 전부(이름 차례). 이름이 없거나 겹치면 멈춘다."""
    list_scenario: list[LoadScenario] = []
    layout = get_content_layout(project_root)
    automation_folder = load_domain_roles(project_root)[AUTOMATION]
    for folder, pattern in itertools.product(layout.list_kind_folders(project_root, DEVELOPMENT), LOAD_SCENARIO_GLOBS):
        for path in sorted((project_root / folder / automation_folder).glob(pattern)):
            name = read_scenario_name_text(path.read_text(encoding="utf-8"))
            if name is None:
                raise CommandError(f"{path.as_posix()}: <Scenario name=\"…\"> 이 없다")
            list_scenario.append(LoadScenario(name, path.name.removesuffix(".scenario.xml")))
    names = [scenario.name for scenario in list_scenario]
    duplicates = sorted({name for name in names if names.count(name) > 1})
    if duplicates:
        raise CommandError(f"부하 시나리오 이름이 겹친다: {', '.join(duplicates)}")
    return sorted(list_scenario, key=lambda scenario: scenario.name)


def read_engine_tags(root: Path) -> list[str]:
    """엔진 설정 `_memoryBudget._mapBudget` 의 태그 이름. 예산 표가 볼 메모리 범주의 정본이라 여기에 사본을 두지 않는다."""
    path = root / ENGINE_CONFIG_PATH
    budget = require_value(require_config(path), ScriptMember.EngineConfig._memoryBudget, dict, path)
    tags = require_value(budget, ScriptMember.MemoryBudgetSettings._mapBudget, dict, path)
    if not tags:
        raise ConfigError(path, f"`{ScriptMember.EngineConfig._memoryBudget}.{ScriptMember.MemoryBudgetSettings._mapBudget}` 이 비었다")
    return sorted(tags)


def _read_sample(path: Path) -> LoadSample:
    """보고 하나. 칸이 없거나 할당을 세지 않은 실행(메모리 프로파일러 없음)이면 ValueError · KeyError."""
    report = json.loads(path.read_text(encoding="utf-8"))
    if report.get(ReportField._allocationTracked) != 1:
        raise ValueError(f"{path}: 메모리 태그를 세지 않은 실행이다({ReportField._allocationTracked} != 1)")
    rows = report[ReportField._listMemoryTag]
    return LoadSample(condition=(str(report[ReportField._build]), str(report[ReportField._platform]), str(report[ReportField._rhiBackend])),
                      p95_frame_ms=int(report[ReportField._p95FrameMicro]) / MICROSECONDS_PER_MILLISECOND,
                      peak_megabytes={str(row[TagField._name]): int(row[TagField._peakBytes]) / BYTES_PER_MEGABYTE for row in rows},
                      budget_megabytes={str(row[TagField._name]): int(row[TagField._budgetBytes]) / BYTES_PER_MEGABYTE for row in rows})


def collect_samples(automation_dir: Path, list_scenario: Sequence[LoadScenario], since: float) -> tuple[dict[str, list[LoadSample]], list[Problem]]:
    """시나리오마다 @p since(초, mtime) 뒤에 쓴 보고(오래된 차례)와 읽지 못한 보고."""
    measured: dict[str, list[LoadSample]] = {}
    list_problem: list[Problem] = []
    for scenario in list_scenario:
        list_path = [path for path in (automation_dir / scenario.name).glob(f"*/{REPORT_NAME}") if path.stat().st_mtime >= since]
        for path in sorted(list_path, key=lambda item: item.stat().st_mtime):
            try:
                measured.setdefault(scenario.name, []).append(_read_sample(path))
            except (OSError, ValueError, KeyError, TypeError) as error:
                list_problem.append(Problem(scenario.name, f"보고를 읽지 못했다({error})", False))
    return measured, list_problem


def _median_sample(list_sample: Sequence[LoadSample]) -> LoadSample:
    """칸마다 중앙값. 조건 · 엔진 예산은 첫 보고의 것이다(조건이 섞이면 부르는 쪽이 먼저 거른다). 어느 보고에 없는 태그는 빠진다."""
    first = list_sample[0]
    tags = set.intersection(*(set(item.peak_megabytes) for item in list_sample))
    return LoadSample(condition=first.condition,
                      p95_frame_ms=statistics.median(item.p95_frame_ms for item in list_sample),
                      peak_megabytes={tag: statistics.median(item.peak_megabytes[tag] for item in list_sample) for tag in sorted(tags)},
                      budget_megabytes=dict(first.budget_megabytes))


def _compute_allowed(budget: float, ratio: float, minimum: float) -> float:
    """넘으면 퇴행인 값 — 비율 여유와 절대 여유 가운데 큰 쪽."""
    return max(budget * (1.0 + ratio), budget + minimum)


def find_budget_problems(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], measured: Mapping[str, Sequence[LoadSample]], tags: Sequence[str]) -> list[Problem]:
    """
    예산 표 @p table(`LoadBudgets.json` 내용)과 시나리오마다의 보고(@p measured, 여럿이면 중앙값)를 견준다.
    표에 없는 시나리오 · 빈 값 · 보고 없음 · 조건 다름은 다시 돌려도 같은 결함이고, 비율 · 엔진 예산 넘침만 퇴행이다.
    """
    ratio = float(table["_regressionRatio"])
    min_frame = float(table["_minFrameMilliseconds"])
    min_megabytes = float(table["_minMegabytes"])
    measured_on = table["_measuredOn"]
    map_budget: Mapping[str, Any] = table["_scenarios"]
    list_problem = [Problem(name, "예산 표에 있는데 부하 시나리오가 없다 - 표에서 지운다", False)
                    for name in sorted(set(map_budget) - {scenario.name for scenario in list_scenario})]
    for scenario in list_scenario:
        name = scenario.name
        budget = map_budget.get(name)
        if not isinstance(budget, dict):
            list_problem.append(Problem(name, "예산 표에 없다 - `load-budget fill` 로 채운다", False))
            continue
        p95_budget = budget.get("_p95FrameMilliseconds")
        peak_budget = budget.get("_peakMegabytes")
        if not isinstance(p95_budget, (int, float)) or not isinstance(peak_budget, dict) or sorted(peak_budget) != sorted(tags):
            list_problem.append(Problem(name, f"예산 값이 비었거나 태그가 엔진 설정({', '.join(tags)})과 다르다 - `load-budget fill` 로 채운다", False))
            continue
        list_sample = measured.get(name, ())
        if not list_sample:
            list_problem.append(Problem(name, "이번 실행의 profile.report.json 이 없다(ctest 항목이 돌지 않았거나 측정 창 전에 끝났다)", False))
            continue
        conditions = {item.condition for item in list_sample}
        if not isinstance(measured_on, list) or conditions != {tuple(measured_on)}:
            list_problem.append(Problem(name, f"잰 조건 {sorted(conditions)} 이 예산의 조건 {measured_on} 과 다르다 - 같은 조건에서 `load-budget fill` 로 다시 채운다", False))
            continue
        current = _median_sample(list_sample)
        missing = [tag for tag in tags if tag not in current.peak_megabytes]
        if missing:
            list_problem.append(Problem(name, f"보고에 메모리 태그 {', '.join(missing)} 가 없다(엔진 예산이 걸리지 않았다)", False))
            continue
        allowed = _compute_allowed(float(p95_budget), ratio, min_frame)
        if current.p95_frame_ms > allowed:
            list_problem.append(Problem(name, f"p95 프레임 {current.p95_frame_ms:.2f} ms > 예산 {float(p95_budget):.2f} ms 의 허용 {allowed:.2f} ms", True))
        for tag in tags:
            peak = current.peak_megabytes[tag]
            allowed = _compute_allowed(float(peak_budget[tag]), ratio, min_megabytes)
            if peak > allowed:
                list_problem.append(Problem(name, f"{tag} 최고치 {peak:.1f} MB > 예산 {float(peak_budget[tag]):.1f} MB 의 허용 {allowed:.1f} MB", True))
            engine_budget = current.budget_megabytes.get(tag, 0.0)
            if engine_budget > 0 and peak > engine_budget:
                list_problem.append(Problem(name, f"{tag} 최고치 {peak:.1f} MB > 엔진 예산({ScriptMember.EngineConfig._memoryBudget}) {engine_budget:.1f} MB", True))
    return list_problem


def make_filled_table(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], measured: Mapping[str, Sequence[LoadSample]], tags: Sequence[str], runs: int) -> dict[str, Any]:
    """@p measured 의 중앙값으로 채운 새 표. 시나리오마다 보고가 @p runs 개보다 적거나 · 조건이 섞이거나 · 태그가 빠지면 멈춘다(반쯤 채운 표를 남기지 않는다)."""
    conditions: set[tuple[str, str, str]] = set()
    map_budget: dict[str, Any] = {}
    for scenario in list_scenario:
        list_sample = measured.get(scenario.name, ())
        if len(list_sample) < runs:
            raise CommandError(f"{scenario.name}: 보고가 {len(list_sample)} 개다({runs} 개 필요) - 진 ctest 항목을 고친 뒤 다시 채운다")
        conditions.update(item.condition for item in list_sample)
        current = _median_sample(list_sample)
        missing = [tag for tag in tags if tag not in current.peak_megabytes]
        if missing:
            raise CommandError(f"{scenario.name}: 보고에 메모리 태그 {', '.join(missing)} 가 없다")
        map_budget[scenario.name] = {"_p95FrameMilliseconds": round(current.p95_frame_ms, 2),
                                     "_peakMegabytes": {tag: round(current.peak_megabytes[tag], 1) for tag in tags}}
    if len(conditions) != 1:
        raise CommandError(f"잰 조건이 섞였다: {sorted(conditions)}")
    return {**table, "_measuredOn": list(next(iter(conditions))), "_scenarios": map_budget}


class LoadBudgetCommand(Command):
    name = "load-budget"
    help = "부하 시나리오의 profile.report.json 을 예산(Config/Verify/LoadBudgets.json)과 견준다(check) · 여러 번 돌린 중앙값으로 예산을 채운다(fill)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("action", choices=("check", "fill"))
        parser.add_argument("--preset", default=RELEASE_PRESET, help="보고를 읽을 빌드 프리셋")
        parser.add_argument("--since", help="check: 이 파일(ctest 시작 표지)의 수정 시각 뒤에 쓴 보고만 본다")
        parser.add_argument("--runs", type=int, help="fill: ctest -L ^load$ 를 돌릴 횟수(없으면 표의 _fillRuns)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        table = require_table(context.root / BUDGETS_PATH)
        tags = read_engine_tags(context.root)
        list_scenario = list_load_scenarios(context.root)
        automation_dir = get_bin_dir(args.preset, context.main_root) / DIR_AUTOMATION
        if args.action == "check":
            if args.since is None:
                self.parser.error("check 는 --since 가 필요하다")
            return self._validate_budgets(table, tags, list_scenario, automation_dir, (context.main_root / args.since).stat().st_mtime)
        runs = args.runs or int(require_value(table, "_fillRuns", int, context.root / BUDGETS_PATH))
        started = time.time()
        command = ["ctest", "--test-dir", str(get_build_dir(args.preset, context.main_root)), "-L", "^load$", "--repeat", f"until-fail:{runs}", "--output-on-failure"]
        result = run_process(command, capture=False)   # 한 번에 몇 분이라 진행을 콘솔로 흘린다
        if not result.succeeded:
            raise CommandError(f"ctest -L ^load$ exit={result.return_code} - 진 항목을 고친 뒤 다시 채운다")
        measured, list_problem = collect_samples(automation_dir, list_scenario, started)
        if list_problem:
            raise CommandError("; ".join(f"{problem.scenario}: {problem.text}" for problem in list_problem))
        filled = make_filled_table(table, list_scenario, measured, tags, runs)
        (context.root / BUDGETS_PATH).write_text(json.dumps(filled, ensure_ascii=False, indent=4) + "\n", encoding="utf-8", newline="\n")
        print(f"[load-budget] {BUDGETS_PATH.as_posix()} 에 시나리오 {len(list_scenario)} 개의 중앙값({runs} 번)을 썼다 - 커밋한다")
        return ExitCode.PASSED

    @staticmethod
    def _validate_budgets(table: Mapping[str, Any], tags: Sequence[str], list_scenario: Sequence[LoadScenario], automation_dir: Path, since: float) -> int:
        """문제를 한 줄씩 찍는다. 퇴행만 있으면 끝 줄 `LOAD_OVER_BUDGET=` 에 파일 줄기를 적는다(load 단계가 그것만 다시 돈다)."""
        measured, list_problem = collect_samples(automation_dir, list_scenario, since)
        list_problem += find_budget_problems(table, list_scenario, measured, tags)
        for problem in list_problem:
            print(f"[load-budget] {problem.scenario}: {problem.text}")
        print(f"[load-budget] 시나리오 {len(list_scenario)} 개 · 메모리 태그 {len(tags)} 개 · 문제 {len(list_problem)} 건")
        if any(not problem.regressed for problem in list_problem):
            return ExitCode.FAILURE   # 표 · 보고 결함은 다시 돌려도 같다 — 줄기 줄을 쓰지 않는다
        map_stem = {scenario.name: scenario.stem for scenario in list_scenario}
        regressed = sorted({map_stem[problem.scenario] for problem in list_problem})
        if regressed:
            print(f"{OVER_BUDGET_LINE}{' '.join(regressed)}")
            return ExitCode.FAILURE
        return ExitCode.PASSED
