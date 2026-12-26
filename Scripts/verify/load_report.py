"""
Scripts/verify/load_report.py

부하 측정의 선언과 보고 읽기 — 시나리오 파일의 `<Load>`(프레임 수 · 규모 · 스코프)와, 실행이 `Bin/Saved/Automation/<이름>/<pid>/` 에 남긴 보고. 판정은 `load_budget.py` 가 한다.

  profile.report.json   App 의 측정 창 하나(C++ `FrameProfileReport`). 폴더 이름은 `<Scenario name>` 이고 규모는 보고 안의 `_scale` 이다
  <이름>.json           그 실행의 구간 기록(`<EndFrameStats file="…"/>`). `p50Ms` 칸이 있는 것만 구간으로 본다
  loadbot.report.json   온라인 부하 봇의 실행 하나(C++ `LoadBotReport`). 폴더 이름은 `online.<시나리오>` 이고 규모는 봇 수(`_botCount`)다

보고의 칸 이름은 `Config/Dev/ScriptReadKeys.json`(`common/key_tables.py`)이다.
"""

from __future__ import annotations

import itertools
import json
import statistics
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Mapping, Sequence

from common.content_layout import AUTOMATION, DEVELOPMENT, SCENARIO_SUFFIX, get_content_layout, load_domain_roles
from common.script_command import CommandError
from common.key_tables import ScriptMember

REPORT_NAME = "profile.report.json"
ONLINE_REPORT_NAME = "loadbot.report.json"
ONLINE_PREFIX = "online."                       # 온라인 보고 폴더 · 예산 줄의 앞머리
ONLINE_TEST_PREFIX = "OnlineLoadBot.load."      # 온라인 부하 ctest 항목의 앞머리(`OnlineLoadBot.load.<시나리오>.x<봇 수>`)
SEGMENT_KEY = "p50Ms"                           # `AutomationFrameStats::toJSON` 의 중앙값 칸
ReportField = ScriptMember.FrameProfileReport   # 보고의 칸 이름
TagField = ScriptMember.FrameProfileMemoryTag
ScopeField = ScriptMember.FrameProfileScopeSummary
OnlineField = ScriptMember.LoadBotReport
ConnectionField = ScriptMember.LoadBotConnectionReport
ActionField = ScriptMember.LoadBotActionSummary
# 부하 시나리오 자리(자동화 폴더 기준) — Test/Integration/Scenario/CMakeLists.txt 의 `sw_add_load_scenario_internal` 가 줍는 폴더와 같다.
LOAD_SCENARIO_GLOBS = (f"*/load/*{SCENARIO_SUFFIX}", f"engine/editor/load/*{SCENARIO_SUFFIX}")
BYTES_PER_MEGABYTE = 1024 * 1024
MICROSECONDS_PER_MILLISECOND = 1000


@dataclass(frozen=True)
class LoadScenario:
    """시나리오 파일이 선언한 부하 하나(C++ `AutomationLoad` 와 같은 칸)."""

    name: str                  # `<Scenario name>` — 보고 폴더와 예산 표의 키
    test: str                  # ctest 항목 이름에서 `.x<규모>` 를 뺀 앞(`Scenario.testbed.load.townsfolk`)
    scales: tuple[int, ...]    # 오름차순. 하나면 증가율을 보지 않는다
    scopes: tuple[str, ...]    # 재려는 스코프 — 보고에 없으면 측정 경로를 타지 않은 것이다
    steady_memory: bool = True

    def make_test_name(self, scale: int) -> str:
        return f"{self.test}.x{scale}"


@dataclass(frozen=True)
class ScopeSample:
    p50_ms: float
    calls_per_frame: float


@dataclass(frozen=True)
class MemorySample:
    peak_megabytes: float
    budget_megabytes: float = 0.0    # 엔진 설정 예산(0 이면 없음)
    slope_bytes: float = 0.0         # 회차마다 늘어난 바이트
    slope_blocks: float = 0.0


@dataclass(frozen=True)
class LoadSample:
    """측정 창 하나, 또는 여럿의 칸마다 중앙값(`make_median_sample`)."""

    # (빌드, 플랫폼, RHI) — 예산을 잰 조건과 다르면 견주지 않는다.
    # shortcut: 기계 · CPU 는 키에 없어 다른 기계도 같은 조건으로 본다, 두 번째 기계에서 묶음 검증을 돌리게 되면 호스트를 더한다
    condition: tuple[str, str, str]
    frame_p50_ms: float
    p95_frame_ms: float
    frame_mean_ms: float
    worst_frame_ms: tuple[float, ...]   # 가장 긴 프레임(큰 순, C++ `kWorstFrameCount` 개)
    peak_resident_megabytes: float      # 프로세스가 뜬 뒤 물리 메모리 최고치(태그 밖의 드라이버 · 코드 이미지도 든다)
    allocations_per_frame: float
    memory_baseline: bool            # 거짓이면 할당 추적이 창에서야 켜졌다 — 태그 값을 예산과 견줄 수 없다
    scopes: Mapping[str, ScopeSample]
    memory: Mapping[str, MemorySample]
    segments: Mapping[str, float] = field(default_factory=dict)   # 구간 이름 → 프레임 중앙값(ms)


@dataclass(frozen=True)
class OnlineSample:
    error_count: float
    dropped_arrival_count: float
    p95_ms: Mapping[str, float]      # 동작 이름 → 지연 p95
    failed_connection_count: float = 0


def read_load_scenario(path: Path, automation_folder: str) -> LoadScenario:
    """시나리오 파일 하나의 선언. @automation_folder 는 도메인마다 개발 전용 폴더 아래의 시나리오 폴더 이름이다. 칸이 없거나 규모가 오름차순이 아니면 ValueError 다(파일의 나머지는 C++ 읽기 `AutomationScenario::parseLoad` 가 본다)."""
    root = ElementTree.parse(path).getroot()
    name = root.get("name")
    load = root.find("Load")
    if not name or load is None:
        raise ValueError("<Scenario name=\"…\"> 이나 <Load/> 가 없다")
    missing = [attribute for attribute in ("frames", "scales", "scope") if not load.get(attribute)]
    if missing:
        raise ValueError(f"<Load> 에 {' · '.join(missing)} 가 없다")
    scales = tuple(int(text) for text in load.get("scales", "").split(","))
    if min(scales) < 1 or list(scales) != sorted(set(scales)):
        raise ValueError(f"<Load scales=\"{load.get('scales')}\"> 는 1 이상 오름차순이어야 한다")
    scopes = tuple(text.strip() for text in load.get("scope", "").split(","))
    relative = path.as_posix().rpartition(f"/{automation_folder}/")[2].removesuffix(SCENARIO_SUFFIX)
    return LoadScenario(name, f"Scenario.{relative.replace('/', '.')}", scales, scopes, load.get("steadyMemory", "true") != "false")


def list_load_scenarios(project_root: Path) -> list[LoadScenario]:
    """개발 전용 콘텐츠의 부하 시나리오 전부(이름 차례). 읽지 못한 파일을 모두 모아 멈추고, 이름이 겹쳐도 멈춘다."""
    list_scenario: list[LoadScenario] = []
    list_error: list[str] = []
    automation_folder = load_domain_roles(project_root)[AUTOMATION]
    for folder, pattern in itertools.product(get_content_layout(project_root).list_kind_folders(project_root, DEVELOPMENT), LOAD_SCENARIO_GLOBS):
        for path in sorted((project_root / folder / automation_folder).glob(pattern)):
            try:
                list_scenario.append(read_load_scenario(path, automation_folder))
            except (ValueError, ElementTree.ParseError) as error:
                list_error.append(f"{path.relative_to(project_root).as_posix()}: {error}")
    names = [scenario.name for scenario in list_scenario]
    list_error += [f"부하 시나리오 이름이 겹친다: {name}" for name in sorted({name for name in names if names.count(name) > 1})]
    if list_error:
        raise CommandError(f"부하 시나리오 {len(list_error)} 개를 읽지 못했다:\n  " + "\n  ".join(list_error))
    return sorted(list_scenario, key=lambda scenario: scenario.name)


def _read_segments(folder: Path) -> dict[str, float]:
    """실행 폴더의 구간 기록(파일 줄기 → 중앙값)."""
    segments: dict[str, float] = {}
    for path in sorted(folder.glob("*.json")):
        if path.name == REPORT_NAME:
            continue
        document = json.loads(path.read_text(encoding="utf-8"))
        if isinstance(document, dict) and SEGMENT_KEY in document:
            segments[path.stem] = float(document[SEGMENT_KEY])
    return segments


def _read_scopes(rows: Iterable[Mapping[str, object]]) -> dict[str, ScopeSample]:
    """스코프 줄. 같은 이름이 두 줄이면(그룹이 다르거나 두 스레드가 함께 등록했다) 호출은 더하고 시간은 긴 쪽을 쓴다."""
    scopes: dict[str, ScopeSample] = {}
    for row in rows:
        name = str(row[ScopeField._name])
        previous = scopes.get(name, ScopeSample(0.0, 0.0))
        scopes[name] = ScopeSample(max(previous.p50_ms, int(row[ScopeField._p50Micro]) / MICROSECONDS_PER_MILLISECOND),
                                   previous.calls_per_frame + int(row[ScopeField._callsPerFrameX10]) / 10)
    return scopes


def read_load_sample(path: Path) -> tuple[int, LoadSample]:
    """(규모, 보고 하나). 칸이 없거나 할당을 세지 않은 실행(메모리 프로파일러 없음) · 프로세스 메모리를 모르는 실행이면 ValueError · KeyError."""
    report = json.loads(path.read_text(encoding="utf-8"))
    if report.get(ReportField._allocationTracked) != 1:
        raise ValueError(f"{path}: 메모리 태그를 세지 않은 실행이다({ReportField._allocationTracked} != 1)")
    peak_resident_bytes = int(report[ReportField._peakResidentBytes])
    if peak_resident_bytes <= 0:
        raise ValueError(f"{path}: 프로세스 메모리 최고치를 재지 못했다({ReportField._peakResidentBytes} = {peak_resident_bytes})")
    memory = {str(row[TagField._name]): MemorySample(int(row[TagField._peakBytes]) / BYTES_PER_MEGABYTE, int(row[TagField._budgetBytes]) / BYTES_PER_MEGABYTE,
                                                     int(row[TagField._slopeBytesPerRound]), int(row[TagField._slopeBlocksPerRound]))
              for row in report[ReportField._listMemoryTag]}
    return int(report[ReportField._scale]), LoadSample(
        condition=(str(report[ReportField._build]), str(report[ReportField._platform]), str(report[ReportField._rhiBackend])),
        frame_p50_ms=int(report[ReportField._pacingMedianMicro]) / MICROSECONDS_PER_MILLISECOND,
        p95_frame_ms=int(report[ReportField._p95FrameMicro]) / MICROSECONDS_PER_MILLISECOND,
        frame_mean_ms=int(report[ReportField._microPerFrame]) / MICROSECONDS_PER_MILLISECOND,
        worst_frame_ms=tuple(int(micro) / MICROSECONDS_PER_MILLISECOND for micro in report[ReportField._listWorstFrameMicro]),
        peak_resident_megabytes=peak_resident_bytes / BYTES_PER_MEGABYTE,
        allocations_per_frame=int(report[ReportField._allocationsPerFrameX10]) / 10,
        memory_baseline=report[ReportField._bMemoryBaseline] is True,
        scopes=_read_scopes(report[ReportField._listScope]),
        memory=memory,
        segments=_read_segments(path.parent))


def read_online_sample(path: Path) -> tuple[int, OnlineSample]:
    """(봇 수, 온라인 부하 봇의 보고 하나)."""
    report = json.loads(path.read_text(encoding="utf-8"))
    rows = report[OnlineField._listAction]
    return int(report[OnlineField._botCount]), OnlineSample(
        error_count=sum(int(row[ActionField._errorCount]) for row in rows),
        dropped_arrival_count=int(report[OnlineField._droppedArrivalCount]),
        p95_ms={str(row[ActionField._actionName]): int(row[ActionField._p95Us]) / MICROSECONDS_PER_MILLISECOND for row in rows},
        failed_connection_count=int(report[OnlineField._connection][ConnectionField._failed]))


def list_new_reports(automation_dir: Path, pattern: str, since: float) -> list[Path]:
    """@p since(초, mtime) 뒤에 쓴 보고(오래된 차례)."""
    list_path = [path for path in automation_dir.glob(pattern) if path.stat().st_mtime >= since]
    return sorted(list_path, key=lambda path: path.stat().st_mtime)


def _median_by_name(list_table: Sequence[Mapping[str, float]]) -> dict[str, float]:
    """이름마다 중앙값. 어느 실행에 없는 이름은 빠진다."""
    names = set.intersection(*(set(table) for table in list_table))
    return {name: statistics.median(table[name] for table in list_table) for name in sorted(names)}


def make_median_sample(list_sample: Sequence[LoadSample]) -> LoadSample:
    """칸마다 중앙값. 조건은 첫 보고의 것이다(조건이 섞이면 부르는 쪽이 먼저 거른다). 기준선은 하나라도 없으면 없다."""
    def median_scopes(read: str) -> dict[str, float]:
        return _median_by_name([{name: getattr(scope, read) for name, scope in sample.scopes.items()} for sample in list_sample])

    def median_memory(read: str) -> dict[str, float]:
        return _median_by_name([{name: getattr(tag, read) for name, tag in sample.memory.items()} for sample in list_sample])

    p50, calls = median_scopes("p50_ms"), median_scopes("calls_per_frame")
    peak, budget, slope_bytes, slope_blocks = (median_memory(read) for read in ("peak_megabytes", "budget_megabytes", "slope_bytes", "slope_blocks"))
    return LoadSample(condition=list_sample[0].condition,
                      frame_p50_ms=statistics.median(sample.frame_p50_ms for sample in list_sample),
                      p95_frame_ms=statistics.median(sample.p95_frame_ms for sample in list_sample),
                      frame_mean_ms=statistics.median(sample.frame_mean_ms for sample in list_sample),
                      worst_frame_ms=tuple(statistics.median(ranked) for ranked in zip(*(sample.worst_frame_ms for sample in list_sample))),
                      peak_resident_megabytes=statistics.median(sample.peak_resident_megabytes for sample in list_sample),
                      allocations_per_frame=statistics.median(sample.allocations_per_frame for sample in list_sample),
                      memory_baseline=all(sample.memory_baseline for sample in list_sample),
                      scopes={name: ScopeSample(p50[name], calls[name]) for name in p50},
                      memory={name: MemorySample(peak[name], budget[name], slope_bytes[name], slope_blocks[name]) for name in peak},
                      segments=_median_by_name([sample.segments for sample in list_sample]))


def make_median_online_sample(list_sample: Sequence[OnlineSample]) -> OnlineSample:
    """지연은 중앙값, 오류 · 버린 도착 · 접속 실패는 가장 많은 실행의 것(한 번이라도 나면 결함이다)."""
    return OnlineSample(max(sample.error_count for sample in list_sample), max(sample.dropped_arrival_count for sample in list_sample),
                        _median_by_name([sample.p95_ms for sample in list_sample]), max(sample.failed_connection_count for sample in list_sample))
