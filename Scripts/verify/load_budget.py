"""
Scripts/verify/load_budget.py

부하 측정의 선언과 보고 읽기 — 시나리오 파일의 `<Load>`(프레임 수 · 규모 · 스코프)와, 실행이 `Bin/Saved/Automation/<이름>/<pid>/` 에 남긴 보고. 판정은 아래 예산 구획이 한다.

  profile.report.json   App 의 측정 창 하나(C++ `FrameProfileReport`). 폴더 이름은 `<Scenario name>` 이고 규모는 보고 안의 `_scale` 이다
  <이름>.json           그 실행의 구간 기록(`<BeginFrameStats/>` ~ `<EndFrameStats file="…"/>`). `p50Ms` 칸이 있는 것만 구간으로 보고 가장 긴 프레임들(`worstMs`)과 그 프레임의 스코프 표(`worstFrameScopes`)를 함께 읽는다
  loadbot.report.json   온라인 부하 봇의 실행 하나(C++ `LoadBotReport`). 폴더 이름은 `online.<시나리오>` 이고 규모는 봇 수(`_botCount`)다

보고의 칸 이름은 `Config/Dev/ScriptReadKeys.json`(`common/key_tables.py`)이다.

부하 측정(ctest 라벨 load)의 보고를 예산 표(`Scripts/verify/LoadBudgets.json`)와 견준다. 묶음 검증의 load 단계(성능 최적화 때 골라 돈다)가 부른다.

문턱은 모두 예산 표의 머리 칸이고 여기에는 식만 있다. 예산은 `fill` 이 이 기계에서 여러 번 돌린 중앙값이다. 언리얼 CSV Profiler · PerfReportTool 의 스탯별 예산,
유니티 Performance Testing 의 중앙값 · 기준선과 같은 자리다. 증가율은 그 둘이 주지 않지만, 제곱 비용이 작은 규모의 예산 안에 숨으므로 본다.
  예산        규모마다 프레임 중앙값 · p95 · 선언한 스코프 · 구간의 시간, 프레임당 할당 수, 메모리 태그 최고치
  증가율      이웃한 두 규모의 지수 k = ln(값 비) / ln(규모 비). 모든 스코프의 시간 · 호출 수와 할당 수
  메모리      창 안에서 회차마다 늘어난 양(태그마다), 엔진 설정 예산(`_memoryBudget`), CPU 태그 합에서 태그 없는 몫(`Unknown`)의 비율
  사양 층     층(최소 · 권장 · 기준)마다의 최소 fps · 끊김(비정상적으로 긴 프레임) · 프로세스 메모리 상한. 가장 작은 규모(실제 게임 규모)만 본다.
              구간 기록을 둔 시나리오의 끊김은 구간 안의 프레임만 세고, 진 줄에 그 프레임에서 창 중앙값보다 오래 걸린 스코프를 적는다. 창 안에서 씬 · 문서를 여는 프레임은 로드 시간이라 판정하지 않고 표로 찍는다
  온라인      `online.<시나리오>` 줄. 오류 · 버린 도착 0, 동작별 지연
예산 줄은 이 기계의 앞 값과 견주는 퇴행이고, 층은 앞 값과 상관없는 절대 상한이다. check 는 잰 층(`_measuredDeviceProfile`)만 보고 나머지 층은 `profile` 이 돈다.
시간은 흔들리므로 넘은 항목을 load 단계가 두 번 더 돌려 세 보고의 중앙값으로 다시 본다. 할당 수 · 호출 수 · 메모리는 다시 돌려도 같아 바로 진다.
판정과 별개로 규모 하나가 늘 때 드는 시간, 가장 작은 규모에서 `_slowScopeMilliseconds` 를 넘는 스코프, 구간을 둔 시나리오의 창 전체에서 긴 프레임을 표로 찍는다(다음에 고칠 것을 고르는 자리).

  py -3 -m Scripts load-budget check --since <표지 파일>                               # 표지 뒤에 쓴 보고만 본다. 시간만 넘었으면 끝 줄 LOAD_OVER_BUDGET=<ctest 이름 …>
  py -3 -m Scripts load-budget fill [--all] [--runs N]                                  # 예산이 빈 항목만(--all 이면 모두) N 번 돌려 중앙값을 쓴다(통합만, 결과를 커밋한다)
  py -3 -m Scripts load-budget profile --profile minimum                                # 그 층의 품질 프리셋과 메모리 상한을 걸고 가장 작은 규모를 모두 돈다(묶음 검증에 없다. 빌드 · 임포트가 끝난 Release)
  py -3 -m Scripts load-budget report [--measured <측정 폴더>] [--against <측정 폴더>]  # 판정 없이 프레임 · 스코프 · 구간 · 온라인 표를 쓴다. --against 가 있으면 차이를 붙이고 예산의 허용 폭을 넘은 것만 화면에 찍는다
                                                                                        # 측정 폴더에는 Automation/ 이 있거나 실행마다의 하위 폴더에 있다(run1/Automation …, 모두 모아 중앙값). 없으면 프리셋의 Bin 이다
  py -3 -m Scripts load-budget soak                                                     # ctest -L ^soak$ 를 돌리고 메모리만 본다(묶음 검증에 없다)
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field, replace
import itertools
import json
import math
from pathlib import Path
import re
import statistics
import tempfile
import time
from typing import Iterable, Mapping, Sequence, Any, Callable, TypeVar
import xml.etree.ElementTree as ElementTree

from common.content_layout import AUTOMATION, DEVELOPMENT, SCENARIO_SUFFIX, get_content_layout, load_domain_roles
from common.script_command import CommandError, Command, ScriptContext
from common.key_tables import ScriptMember
from common.config_file import ConfigError, require_config, require_table, require_value
from common.run_process import ExitCode, run_process
from common.project_constants import DIR_AUTOMATION, DIR_BUILD, RELEASE_PRESET
from common.project_paths import get_bin_dir, get_build_dir
from common.command_output import Problem as OutputProblem, output
from common.app_run import OVER_BUDGET_LINE, replace_value, variable
from common.host_platform import limit_process_memory
from common.verify_config import get_machine_slots
from verify.ctest_items import LOAD_LABEL_REGEX, SOAK_LABEL_REGEX, CtestItem, read_ctest_items
from verify.verify_record import make_ctest_name_regex, read_marker_time


# ------------------------------------------------------------------------------
# 부하 측정의 선언과 보고 읽기
# ------------------------------------------------------------------------------
REPORT_NAME = "profile.report.json"
ONLINE_REPORT_NAME = "loadbot.report.json"
ONLINE_PREFIX = "online."                       # 온라인 보고 폴더 · 예산 줄의 앞머리
ONLINE_TEST_PREFIX = "OnlineLoadBot.load."      # 온라인 부하 ctest 항목의 앞머리(`OnlineLoadBot.load.<시나리오>.x<봇 수>`)
SEGMENT_KEY = "p50Ms"                           # `AutomationFrameStats::toJSON` 의 중앙값 칸
SEGMENT_FRAMES_KEY = "frames"                    # 같은 기록의 프레임 수
SEGMENT_WORST_KEY = "worstMs"                   # 같은 기록의 가장 긴 프레임들(큰 순, C++ `FrameProfileReport::kWorstFrameCount` 개 — 모자란 칸은 0)
SEGMENT_SCOPES_KEY = "worstFrameScopes"         # 가장 긴 프레임의 스코프 표. 줄은 보고의 스코프 줄(`ScopeField`)과 같은 칸이다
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
    test: str                  # ctest 항목 이름(`Scenario.testbed.load.townsfolk`). 항목 하나가 규모를 모두 잰다
    scales: tuple[int, ...]    # 오름차순. 하나면 증가율을 보지 않는다
    scopes: tuple[str, ...]    # 재려는 스코프 — 보고에 없으면 측정 경로를 타지 않은 것이다
    steady_memory: bool = True
    segments: tuple[str, ...] = ()   # 구간 기록의 이름(`<EndFrameStats file>` 의 파일 줄기). 있으면 끊김은 구간 안의 프레임만 센다


@dataclass(frozen=True)
class SegmentSample:
    """구간 기록 하나(`<BeginFrameStats/>` ~ `<EndFrameStats file>`)."""

    p50_ms: float
    worst_frame_ms: tuple[float, ...]   # 가장 긴 프레임(큰 순, 측정 창의 `LoadSample.worst_frame_ms` 와 같은 수)
    worst_frame_scopes: Mapping[str, ScopeSample] = field(default_factory=dict)   # 가장 긴 프레임(`worst_frame_ms[0]`)에서 불린 스코프(그 프레임의 시간 · 호출 수). 그 프레임에 프로파일러가 꺼져 있었으면 빈다


@dataclass(frozen=True)
class ScopeSample:
    p50_ms: float                # 창의 프레임 중앙값. 구간의 가장 긴 프레임 표에서는 그 프레임의 시간이다
    calls_per_frame: float


@dataclass(frozen=True)
class MemorySample:
    peak_megabytes: float
    budget_megabytes: float = 0.0    # 엔진 설정 예산(0 이면 없음)
    slope_bytes: float = 0.0         # 회차마다 늘어난 바이트
    slope_blocks: float = 0.0


@dataclass(frozen=True)
class LoadSample:
    """측정 창 하나, 또는 여럿의 칸마다 중앙값(`_make_median_sample`)."""

    # (빌드, 플랫폼, RHI, 계측 판 `FrameProfileReport::kInstrumentationVersion`) — 예산을 잰 조건과 다르면 견주지 않는다.
    # shortcut: 기계 · CPU 는 키에 없어 다른 기계도 같은 조건으로 본다, 두 번째 기계에서 묶음 검증을 돌리게 되면 호스트를 더한다
    condition: tuple[str, str, str, str]
    frame_p50_ms: float
    p95_frame_ms: float
    frame_mean_ms: float
    worst_frame_ms: tuple[float, ...]   # 가장 긴 프레임(큰 순, C++ `kWorstFrameCount` 개)
    peak_resident_megabytes: float      # 프로세스가 뜬 뒤 물리 메모리 최고치(태그 밖의 드라이버 · 코드 이미지도 든다)
    allocations_per_frame: float
    memory_baseline: bool            # 거짓이면 할당 추적이 창에서야 켜졌다 — 태그 값을 예산과 견줄 수 없다
    scopes: Mapping[str, ScopeSample]
    memory: Mapping[str, MemorySample]
    segments: Mapping[str, SegmentSample] = field(default_factory=dict)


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
    segments = tuple(Path(step.get("file", "")).stem for step in root.iter("EndFrameStats"))
    return LoadScenario(name, f"Scenario.{relative.replace('/', '.')}", scales, scopes, load.get("steadyMemory", "true") != "false", segments)


def _list_load_scenarios(project_root: Path) -> list[LoadScenario]:
    """개발 전용 콘텐츠의 부하 시나리오 전부(이름 차례). 읽지 못한 파일을 모두 모아 멈추고, 이름이 겹쳐도 멈춘다."""
    list_scenario: list[LoadScenario] = []
    list_error: list[str] = []
    automation_folder = load_domain_roles(project_root)[AUTOMATION]
    for folder, pattern in itertools.product(get_content_layout(project_root).list_type_folders(project_root, DEVELOPMENT), LOAD_SCENARIO_GLOBS):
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


def _read_segments(folder: Path) -> dict[str, SegmentSample]:
    """실행 폴더의 구간 기록(파일 줄기 → 값). 가장 긴 프레임이나 그 스코프 표의 칸이 없으면(이 칸이 생기기 전의 App 이 쓴 기록) KeyError, 프레임이 하나도 없는 구간이면 ValueError 다."""
    segments: dict[str, SegmentSample] = {}
    for path in sorted(folder.glob("*.json")):
        if path.name == REPORT_NAME:
            continue
        document = json.loads(path.read_text(encoding="utf-8"))
        if isinstance(document, dict) and SEGMENT_KEY in document:
            if int(document[SEGMENT_FRAMES_KEY]) <= 0:   # 모든 칸이 0 이라 "끊김 없음" 으로 읽힌다
                raise ValueError(f"{path}: 구간에 프레임이 없다 - `<BeginFrameStats/>` 와 `<EndFrameStats>` 사이에 프레임이 지나지 않았다")
            segments[path.stem] = SegmentSample(float(document[SEGMENT_KEY]), tuple(float(frame) for frame in document[SEGMENT_WORST_KEY]), _read_scopes(document[SEGMENT_SCOPES_KEY]))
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


def _read_load_sample(path: Path) -> tuple[int, LoadSample]:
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
        condition=(str(report[ReportField._build]), str(report[ReportField._platform]), str(report[ReportField._rhiBackend]), str(report[ReportField._instrumentationVersion])),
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


def _read_online_sample(path: Path) -> tuple[int, OnlineSample]:
    """(봇 수, 온라인 부하 봇의 보고 하나)."""
    report = json.loads(path.read_text(encoding="utf-8"))
    rows = report[OnlineField._listAction]
    return int(report[OnlineField._botCount]), OnlineSample(
        error_count=sum(int(row[ActionField._errorCount]) for row in rows),
        dropped_arrival_count=int(report[OnlineField._droppedArrivalCount]),
        p95_ms={str(row[ActionField._actionName]): int(row[ActionField._p95Us]) / MICROSECONDS_PER_MILLISECOND for row in rows},
        failed_connection_count=int(report[OnlineField._connection][ConnectionField._failed]))


def _list_new_reports(automation_dir: Path, pattern: str, since: float) -> list[Path]:
    """@p since(초, mtime) 뒤에 쓴 보고(오래된 차례)."""
    list_path = [path for path in automation_dir.glob(pattern) if path.stat().st_mtime >= since]
    return sorted(list_path, key=lambda path: path.stat().st_mtime)


def _median_by_name(list_table: Sequence[Mapping[str, float]]) -> dict[str, float]:
    """이름마다 중앙값. 어느 실행에 없는 이름은 빠진다."""
    names = set.intersection(*(set(table) for table in list_table))
    return {name: statistics.median(table[name] for table in list_table) for name in sorted(names)}


def _median_by_rank(list_worst: Sequence[Sequence[float]]) -> tuple[float, ...]:
    """가장 긴 프레임 목록들의 순위마다 중앙값 — 한 실행에만 튄 프레임은 빠지고 실행마다 튀는 프레임은 남는다."""
    return tuple(statistics.median(ranked) for ranked in zip(*list_worst))


def _make_median_sample(list_sample: Sequence[LoadSample]) -> LoadSample:
    """
    칸마다 중앙값. 조건은 첫 보고의 것이다(조건이 섞이면 부르는 쪽이 먼저 거른다). 기준선은 하나라도 없으면 없다.
    구간의 스코프 표는 가장 긴 프레임이 중앙인 실행의 것을 그대로 쓴다(짝수면 긴 쪽) — 프레임 하나의 표라 칸마다 중앙값을 내면 어느 프레임의 것도 아니다.
    """
    def median_rows(table: str, read: str) -> dict[str, float]:
        return _median_by_name([{name: getattr(row, read) for name, row in getattr(sample, table).items()} for sample in list_sample])

    def pick_worst_frame(name: str) -> Mapping[str, ScopeSample]:
        return sorted((sample.segments[name] for sample in list_sample), key=lambda segment: segment.worst_frame_ms[0])[len(list_sample) // 2].worst_frame_scopes

    p50, calls = median_rows("scopes", "p50_ms"), median_rows("scopes", "calls_per_frame")
    peak, budget, slope_bytes, slope_blocks = (median_rows("memory", read) for read in ("peak_megabytes", "budget_megabytes", "slope_bytes", "slope_blocks"))
    segment_p50 = median_rows("segments", "p50_ms")
    return LoadSample(condition=list_sample[0].condition,
                      frame_p50_ms=statistics.median(sample.frame_p50_ms for sample in list_sample),
                      p95_frame_ms=statistics.median(sample.p95_frame_ms for sample in list_sample),
                      frame_mean_ms=statistics.median(sample.frame_mean_ms for sample in list_sample),
                      worst_frame_ms=_median_by_rank([sample.worst_frame_ms for sample in list_sample]),
                      peak_resident_megabytes=statistics.median(sample.peak_resident_megabytes for sample in list_sample),
                      allocations_per_frame=statistics.median(sample.allocations_per_frame for sample in list_sample),
                      memory_baseline=all(sample.memory_baseline for sample in list_sample),
                      scopes={name: ScopeSample(p50[name], calls[name]) for name in p50},
                      memory={name: MemorySample(peak[name], budget[name], slope_bytes[name], slope_blocks[name]) for name in peak},
                      segments={name: SegmentSample(median, _median_by_rank([sample.segments[name].worst_frame_ms for sample in list_sample]), pick_worst_frame(name)) for name, median in segment_p50.items()})


def _make_median_online_sample(list_sample: Sequence[OnlineSample]) -> OnlineSample:
    """지연은 중앙값, 오류 · 버린 도착 · 접속 실패는 가장 많은 실행의 것(한 번이라도 나면 결함이다)."""
    return OnlineSample(max(sample.error_count for sample in list_sample), max(sample.dropped_arrival_count for sample in list_sample),
                        _median_by_name([sample.p95_ms for sample in list_sample]), max(sample.failed_connection_count for sample in list_sample))


# ------------------------------------------------------------------------------
# 예산 판정과 load-budget 명령
# ------------------------------------------------------------------------------
BUDGETS_PATH = Path("Scripts/verify/LoadBudgets.json")
ENGINE_CONFIG_PATH = Path("Config/Engine/EngineConfig.json")
SETTINGS_SCHEMA_PATH = Path("Content/engine/resource/settings/engine.settings.xml")
QUALITY_SETTING = "graphics.quality"    # 품질 프리셋을 고르는 설정 id
GPU_TAG = "GPU"                         # `RHIMemoryTracker` 의 줄(엔진 설정에 없는 이름, C++ `kGPUMemoryTagName`)
UNKNOWN_TAG = "Unknown"                 # 태그를 걸지 않은 할당의 줄(C++ `MemoryTag::Unknown`)
LAST_FAILED_LOG = Path("Testing/Temporary/LastTestsFailed.log")   # ctest 가 진 항목을 `번호:이름` 으로 적는 파일
ONLINE_TEST = re.compile(rf"^{re.escape(ONLINE_TEST_PREFIX)}(.+)\.x(\d+)$")
MIN_GROWTH_COUNT = 1.0                  # 증가율에서 작은 규모의 수가 0 에 가까울 때 쓰는 값(지수를 작게 잡는 쪽이다)
# 카운터 이름 끝의 단위. 합이 호출 수가 아니므로 수의 증가율로 보지 않는다 — 시간 합은 스레드가 겹칠수록 부풀어 벽시계 스코프가 대신 보고, 바이트는 제 하한(`_minLargeBytes`)으로 본다.
TIME_COUNTER_SUFFIXES = ("Nanos", "Micros")
BYTE_COUNTER_SUFFIX = "Bytes"
# `parallelFor` 한 번의 청크를 부른 스레드와 워커가 나눠 가진 수(C++ `FrameProfilerSubsystem::addParallelForCounts`). 병렬 문턱을 넘는 순간 1 에서 수십으로 뛰고
# 둘의 몫은 어느 스레드가 먼저 깼는지로 갈린다 — 일의 양이 아니라 나뉜 모양이라 증가율로 보지 않는다. 일의 양은 그 자리의 시간 스코프와 바깥 카운터가 본다.
SPLIT_COUNTER_PREFIXES = ("Task.CallerChunks.", "Task.WorkerChunks.")
MAX_SHOWN_ROWS = 10
MILLISECONDS_PER_SECOND = 1000.0
Sample = TypeVar("Sample")
Measured = Mapping[str, Mapping[int, Sequence[Sample]]]   # 이름 → 규모 → 보고(오래된 차례)


@dataclass(frozen=True)
class Problem:
    subject: str                        # `<시나리오>` · `<시나리오> x<규모>`
    text: str
    rerun_tests: tuple[str, ...] = ()   # 다시 돌려 중앙값으로 볼 ctest 항목. 비면 다시 돌려도 같은 결함이라 바로 진다


@dataclass(frozen=True)
class DeviceProfile:
    """사양 층 하나의 절대 상한(표의 `_deviceProfiles`)."""

    name: str
    quality_preset: str
    max_mean_ms: float
    hitch_ms: float
    hitch_median_ratio: float
    max_hitch_count: int
    max_process_megabytes: float

    def compute_hitch_threshold(self, p50_ms: float) -> float:
        """이보다 긴 프레임이 끊김이다 — 절대 시간과 중앙값 비율 가운데 큰 쪽."""
        return max(self.hitch_ms, p50_ms * self.hitch_median_ratio)


def read_device_profile(table: Mapping[str, Any], name: str) -> DeviceProfile:
    """@p name 층. 모르는 이름이거나 칸이 없으면 멈춘다."""
    profiles = require_value(table, "_deviceProfiles", dict, BUDGETS_PATH)
    row = require_value(profiles, name, dict, BUDGETS_PATH)
    number = (int, float)
    return DeviceProfile(name, require_value(row, "_qualityPreset", str, BUDGETS_PATH), MILLISECONDS_PER_SECOND / require_value(row, "_minFramesPerSecond", number, BUDGETS_PATH),
                         require_value(row, "_hitchMilliseconds", number, BUDGETS_PATH), require_value(row, "_hitchMedianRatio", number, BUDGETS_PATH),
                         require_value(row, "_maxHitchCount", int, BUDGETS_PATH),
                         require_value(row, "_deviceMegabytes", number, BUDGETS_PATH) - require_value(table, "_systemReserveMegabytes", number, BUDGETS_PATH))


@dataclass(frozen=True)
class Limits:
    """예산 표의 머리 칸 — 이름이 틀리면 KeyError 로 멈춘다(기본값을 두지 않는다)."""

    table: Mapping[str, Any]

    def compute_allowed(self, metric: str, budget: float) -> float:
        """넘으면 지는 값 — 비율과 절대 여유 가운데 큰 쪽(작은 값의 흔들림은 여유가 덮는다)."""
        row = self.table["_allowed"][metric]
        return max(budget * float(row["_ratio"]), budget + float(row["_margin"]))

    def get_growth(self, name: str) -> float:
        return float(self.table["_growth"][name])

    def get_slope(self, name: str) -> float:
        return float(self.table["_memorySlope"][name])


def _compute_exponent(small: float, large: float, small_scale: int, large_scale: int) -> float:
    """규모가 r 배일 때 값이 r^k 배인 k. 두 값은 0 보다 커야 한다."""
    return math.log(large / small) / math.log(large_scale / small_scale)


def _read_engine_tags(root: Path) -> list[str]:
    """예산을 볼 메모리 태그 — 엔진 설정 `_memoryBudget._mapBudget` 의 이름과 `GPU`. 정본이 엔진 설정이라 여기에 사본을 두지 않는다."""
    path = root / ENGINE_CONFIG_PATH
    budget = require_value(require_config(path), ScriptMember.EngineConfig._memoryBudget, dict, path)
    tags = require_value(budget, ScriptMember.MemoryBudgetSettings._mapBudget, dict, path)
    if not tags:
        raise ConfigError(path, f"`{ScriptMember.EngineConfig._memoryBudget}.{ScriptMember.MemoryBudgetSettings._mapBudget}` 이 비었다")
    return sorted([*tags, GPU_TAG])


# ------------------------------------------------------------------------------
# 보고 모으기
# ------------------------------------------------------------------------------
def _collect(automation_dir: Path, pattern: str, since: float, read: Callable[[Path], tuple[int, Sample]]) -> tuple[dict[str, dict[int, list[Sample]]], list[Problem]]:
    """@p since 뒤 보고를 폴더 이름 · 규모마다 모은다. 읽지 못한 보고는 문제다."""
    measured: dict[str, dict[int, list[Sample]]] = {}
    list_problem: list[Problem] = []
    for path in _list_new_reports(automation_dir, pattern, since):
        name = path.parents[1].name
        try:
            scale, sample = read(path)
        except (OSError, ValueError, KeyError, TypeError) as error:
            list_problem.append(Problem(name, f"보고를 읽지 못했다({error!r})"))
            continue
        measured.setdefault(name, {}).setdefault(scale, []).append(sample)
    return measured, list_problem


def collect_load_samples(automation_dir: Path, list_scenario: Sequence[LoadScenario], since: float) -> tuple[dict[str, dict[int, list[LoadSample]]], list[Problem]]:
    """부하 시나리오의 보고. 부하가 아닌 실행의 보고(손으로 연 프로파일)는 뺀다."""
    measured, list_problem = _collect(automation_dir, f"*/*/{REPORT_NAME}", since, _read_load_sample)
    names = {scenario.name for scenario in list_scenario}
    return {name: by_scale for name, by_scale in measured.items() if name in names}, [problem for problem in list_problem if problem.subject in names]


def collect_online_samples(automation_dir: Path, since: float) -> tuple[dict[str, dict[int, list[OnlineSample]]], list[Problem]]:
    return _collect(automation_dir, f"{ONLINE_PREFIX}*/*/{ONLINE_REPORT_NAME}", since, _read_online_sample)


# ------------------------------------------------------------------------------
# 판정 — 예산이 없어도 보는 것
# ------------------------------------------------------------------------------
def _find_memory_problems(subject: str, scenario: LoadScenario, sample: LoadSample, tags: Sequence[str], limits: Limits) -> list[Problem]:
    """기준선 · 태그 줄 · 태그 없는 몫의 비율 · 엔진 예산 · 창 안의 기울기. 기준선이 없으면 나머지 메모리 값은 뜻이 없어 보지 않는다."""
    if not sample.memory_baseline:
        return [Problem(subject, "할당 추적이 측정 창에서야 켜져 메모리를 견줄 수 없다 - `-memory-tracking` 으로 띄운다")]
    list_problem: list[Problem] = []
    missing = [tag for tag in (*tags, UNKNOWN_TAG) if tag not in sample.memory]
    if missing:
        list_problem.append(Problem(subject, f"보고에 메모리 태그 {', '.join(missing)} 가 없다"))
    if (unknown := sample.memory.get(UNKNOWN_TAG)) is not None:
        total = sum(memory.peak_megabytes for tag, memory in sample.memory.items() if tag != GPU_TAG)
        max_ratio = float(limits.table["_maxUnknownMemoryRatio"])
        if unknown.peak_megabytes > total * max_ratio:
            list_problem.append(Problem(subject, f"{UNKNOWN_TAG} 최고치 {unknown.peak_megabytes:.2f} MB 는 CPU 태그 합 {total:.1f} MB 의 {unknown.peak_megabytes / total:.2%} > {max_ratio:.2%}"
                                                 " - 메모리 태그를 걸지 않은 진입점이 있다"))
    max_bytes, max_blocks = limits.get_slope("_maxBytesPerRound"), limits.get_slope("_maxBlocksPerRound")
    for tag, memory in sample.memory.items():
        if 0 < memory.budget_megabytes < memory.peak_megabytes:
            list_problem.append(Problem(subject, f"{tag} 최고치 {memory.peak_megabytes:.1f} MB > 엔진 예산({ScriptMember.EngineConfig._memoryBudget}) {memory.budget_megabytes:.1f} MB"))
        if scenario.steady_memory and (memory.slope_bytes > max_bytes or memory.slope_blocks > max_blocks):
            list_problem.append(Problem(subject, f"{tag} 메모리가 창 안에서 계속 는다: 회차마다 {memory.slope_bytes / 1024:.1f} KB · {memory.slope_blocks:.0f} 블록"
                                                 f" (허용 {max_bytes / 1024:.0f} KB · {max_blocks:.0f} 블록)"))
    return list_problem


def _describe_worst_frame(worst_frame_scopes: Mapping[str, ScopeSample], scopes: Mapping[str, ScopeSample]) -> str:
    """
    구간의 가장 긴 프레임에서 창 중앙값(@p scopes)보다 오래 걸린 스코프를 더 걸린 시간이 큰 것부터 적는다 — 늘 무거운 스코프는 빠지고 그 프레임에서 튄 스코프만 남는다.
    바깥 스코프는 안쪽의 시간을 품으니 앞 줄에서 뒤로 가며 가장 안쪽을 찾는다. 창에서 한 번도 불리지 않은 스코프의 중앙값은 0 이다.
    """
    if not worst_frame_scopes:
        return "그 프레임의 스코프 표가 비었다(프로파일러가 꺼진 프레임 - 측정 창 밖이거나 창이 열리는 프레임이다)"
    rows = sorted(((scope.p50_ms - (scopes[name].p50_ms if name in scopes else 0.0), name, scope.p50_ms) for name, scope in worst_frame_scopes.items()), reverse=True)
    list_text = [f"{name} {frame_ms:.1f}({frame_ms - added_ms:.1f})" for added_ms, name, frame_ms in rows[:MAX_SHOWN_ROWS] if added_ms > 0]
    if not list_text:
        return "그 프레임에 창 중앙값보다 긴 스코프가 없다(스코프 밖에서 걸린 시간이다)"
    return f"그 프레임에서 창 중앙값(괄호)보다 긴 스코프: {' · '.join(list_text)} ms"


def find_profile_problems(scenario: LoadScenario, sample: LoadSample, profile: DeviceProfile) -> list[Problem]:
    """
    가장 작은 규모의 보고를 층의 상한과 견준다. 평균 · 끊김은 다시 돌려 보고 메모리는 바로 진다. 끊김은 두 문턱을 모두 넘는 프레임이다 — 비율만 보면 짧은 프레임의 흔들림이, 절대 시간만 보면 고르게 느린 장면이 걸린다.
    구간 기록이 있으면 구간마다 그 구간의 중앙값으로 보고 구간 밖의 프레임은 세지 않는다. 창 안에서 씬 · 문서를 여는 프레임은 로드 시간이다(언리얼 CSV 프로파일러의 캡처 구간, 유니티 Performance Testing 의 측정 프레임과 같은 자리).
    구간 안의 끊김에는 가장 긴 프레임의 스코프를 함께 적는다(`_describe_worst_frame`). 창 전체 보고의 스코프 표는 모든 구간의 프레임을 섞어 어느 구간의 끊김인지 가르지 못한다.
    """
    subject, tests = f"{scenario.name} x{scenario.scales[0]}", (scenario.test,)
    list_problem: list[Problem] = []
    if sample.frame_mean_ms > profile.max_mean_ms:
        list_problem.append(Problem(subject, f"평균 {MILLISECONDS_PER_SECOND / sample.frame_mean_ms:.1f} fps < {profile.name} 층의 최소 {MILLISECONDS_PER_SECOND / profile.max_mean_ms:.0f} fps", tests))
    list_span = [(f"구간 {name}", segment.p50_ms, segment.worst_frame_ms, f" · {_describe_worst_frame(segment.worst_frame_scopes, sample.scopes)}") for name, segment in sample.segments.items()] \
        or [("측정 창", sample.frame_p50_ms, sample.worst_frame_ms, "")]
    for span, p50_ms, worst_frame_ms, cause in list_span:
        if profile.max_hitch_count >= len(worst_frame_ms):
            raise ConfigError(BUDGETS_PATH, f"`_deviceProfiles.{profile.name}._maxHitchCount` {profile.max_hitch_count} 은 보고가 싣는 가장 긴 프레임 {len(worst_frame_ms)} 개({span})보다 작아야 한다")
        threshold = profile.compute_hitch_threshold(p50_ms)
        list_hitch = [frame for frame in worst_frame_ms if frame > threshold]
        if len(list_hitch) > profile.max_hitch_count:
            list_problem.append(Problem(subject, f"끊김 {len(list_hitch)} 번({' · '.join(f'{frame:.1f}' for frame in list_hitch)} ms) > {profile.name} 층의 허용 {profile.max_hitch_count} 번"
                                                 f" - {threshold:.1f} ms 를 넘는 프레임({span}, 중앙값 {p50_ms:.2f} ms){cause}", tests))
    if sample.peak_resident_megabytes > profile.max_process_megabytes:
        list_problem.append(Problem(subject, f"프로세스 메모리 최고치 {sample.peak_resident_megabytes:.0f} MB > {profile.name} 층의 상한 {profile.max_process_megabytes:.0f} MB"))
    return list_problem


def _find_growth_problems(scenario: LoadScenario, medians: Mapping[int, LoadSample], limits: Limits) -> list[Problem]:
    """이웃한 두 규모의 증가율. 시간은 항목을 다시 돌려 보고, 호출 수 · 할당 수는 바로 진다."""
    list_problem: list[Problem] = []
    for small_scale, large_scale in itertools.pairwise(scenario.scales):
        if small_scale not in medians or large_scale not in medians:
            continue
        small, large = medians[small_scale], medians[large_scale]
        subject = f"{scenario.name} x{small_scale}→x{large_scale}"
        tests = (scenario.test,)
        max_time, max_count, min_count = (limits.get_growth(name) for name in ("_maxTimeExponent", "_maxCountExponent", "_minLargeCount"))
        list_count = [("프레임당 할당", small.allocations_per_frame, large.allocations_per_frame, min_count)]
        for name, scope in large.scopes.items():
            before = small.scopes.get(name)
            if before is None:
                continue
            if name.endswith(BYTE_COUNTER_SUFFIX):
                list_count.append((f"{name} 바이트", before.calls_per_frame, scope.calls_per_frame, limits.get_growth("_minLargeBytes")))
            elif not name.endswith(TIME_COUNTER_SUFFIXES) and not name.startswith(SPLIT_COUNTER_PREFIXES):
                list_count.append((f"{name} 호출", before.calls_per_frame, scope.calls_per_frame, min_count))
            if name in limits.table["_growth"]["_listWaitScope"] or scope.p50_ms < limits.get_growth("_minLargeMilliseconds") or before.p50_ms < limits.get_growth("_minSmallMilliseconds"):
                continue
            exponent = _compute_exponent(before.p50_ms, scope.p50_ms, small_scale, large_scale)
            if exponent > max_time:
                list_problem.append(Problem(subject, f"{name} 시간이 규모의 {exponent:.2f} 제곱으로 는다({before.p50_ms:.2f} → {scope.p50_ms:.2f} ms, 허용 {max_time:g})", tests))
        for label, before_count, count, least in list_count:
            if count < least:
                continue
            exponent = _compute_exponent(max(before_count, MIN_GROWTH_COUNT), count, small_scale, large_scale)
            if exponent > max_count:
                list_problem.append(Problem(subject, f"{label} 수가 규모의 {exponent:.2f} 제곱으로 는다({before_count:.1f} → {count:.1f}, 허용 {max_count:g})"))
    return list_problem


def _find_sample_problems(scenario: LoadScenario, medians: Mapping[int, LoadSample], tags: Sequence[str], limits: Limits) -> list[Problem]:
    """예산 없이 보는 결함 전부. `fill` 은 이것이 있는 시나리오의 값을 예산으로 쓰지 않는다."""
    list_problem: list[Problem] = []
    for scale, sample in medians.items():
        subject = f"{scenario.name} x{scale}"
        missing = [scope for scope in scenario.scopes if scope not in sample.scopes]
        if missing:
            list_problem.append(Problem(subject, f"선언한 스코프 {', '.join(missing)} 가 보고에 없다 - 재려는 코드를 지나지 않았다"))
        if differing := sorted(set(scenario.segments) ^ set(sample.segments)):
            list_problem.append(Problem(subject, f"구간 기록이 시나리오의 `<EndFrameStats file>` 과 다르다({', '.join(differing)}) - 그 단계까지 돌지 못했다"))
        list_problem += _find_memory_problems(subject, scenario, sample, tags, limits)
    if (smallest := medians.get(scenario.scales[0])) is not None:
        list_problem += find_profile_problems(scenario, smallest, read_device_profile(limits.table, limits.table["_measuredDeviceProfile"]))
    return list_problem + _find_growth_problems(scenario, medians, limits)


def _find_online_growth_problems(name: str, medians: Mapping[int, OnlineSample], limits: Limits) -> list[Problem]:
    """오류 · 버린 도착 · 접속 실패는 바로 지고, 지연이 규모를 따라 뛰면 두 규모를 다시 돌린다. 첫 접속에 진 봇은 동작을 하나도 하지 않아 오류로 세어지지 않는다."""
    list_problem = [Problem(f"{name} x{scale}", f"오류 {sample.error_count:.0f} 건 · 버린 도착 {sample.dropped_arrival_count:.0f} 건 · 접속 실패 {sample.failed_connection_count:.0f} 건(모두 0 이어야 한다)")
                    for scale, sample in medians.items() if sample.error_count > 0 or sample.dropped_arrival_count > 0 or sample.failed_connection_count > 0]
    for small_scale, large_scale in itertools.pairwise(sorted(medians)):
        for action, p95 in medians[large_scale].p95_ms.items():
            before = medians[small_scale].p95_ms.get(action)
            if before is None:
                continue
            allowed = max(before * limits.get_growth("_maxOnlineP95Ratio"), limits.get_growth("_minOnlineP95Milliseconds"))
            if p95 > allowed:
                list_problem.append(Problem(f"{name} x{small_scale}→x{large_scale}", f"{action} p95 {before:.1f} → {p95:.1f} ms > 허용 {allowed:.1f} ms",
                                            (_make_online_test_name(name, small_scale), _make_online_test_name(name, large_scale))))
    return list_problem


def _make_online_test_name(name: str, scale: int) -> str:
    """예산 줄 이름(`online.<시나리오>`)의 ctest 항목."""
    return f"{ONLINE_TEST_PREFIX}{name.removeprefix(ONLINE_PREFIX)}.x{scale}"


# ------------------------------------------------------------------------------
# 판정 — 예산 줄
# ------------------------------------------------------------------------------
def make_budget_row(scenario: LoadScenario, sample: LoadSample, tags: Sequence[str]) -> dict[str, Any]:
    """규모 하나의 예산 줄. 구간은 기록이 있는 시나리오만 둔다."""
    row: dict[str, Any] = {"_frameP50Milliseconds": round(sample.frame_p50_ms, 3), "_p95FrameMilliseconds": round(sample.p95_frame_ms, 3),
                           "_allocationsPerFrame": round(sample.allocations_per_frame, 1),
                           "_scopes": {name: round(sample.scopes[name].p50_ms, 3) for name in scenario.scopes},
                           "_peakMegabytes": {tag: round(sample.memory[tag].peak_megabytes, 1) for tag in tags}}
    if scenario.segments:
        row["_segments"] = {name: round(sample.segments[name].p50_ms, 3) for name in sorted(scenario.segments)}
    return row


def _is_budget_row(row: object, scenario: LoadScenario, tags: Sequence[str]) -> bool:
    """@p row 가 이 시나리오의 채워진 줄인가. 스코프 · 구간 · 태그 선언이 바뀌었으면 아니다(다시 채운다)."""
    if not isinstance(row, dict):
        return False
    numbers = all(isinstance(row.get(name), (int, float)) for name in ("_frameP50Milliseconds", "_p95FrameMilliseconds", "_allocationsPerFrame"))
    scopes, peaks = row.get("_scopes"), row.get("_peakMegabytes")
    return numbers and isinstance(scopes, dict) and sorted(scopes) == sorted(scenario.scopes) and isinstance(peaks, dict) and sorted(peaks) == sorted(tags) \
        and sorted(row.get("_segments", ())) == sorted(scenario.segments)


def _find_row_problems(scenario: LoadScenario, scale: int, sample: LoadSample, row: Mapping[str, Any], limits: Limits) -> list[Problem]:
    """규모 하나를 채워진 예산 줄과 견준다. 시간은 다시 돌려 보고, 할당 수 · 태그 최고치는 바로 진다."""
    subject, tests = f"{scenario.name} x{scale}", (scenario.test,)
    list_problem: list[Problem] = []
    list_time = [("프레임 중앙값", "_frameP50Milliseconds", sample.frame_p50_ms, row["_frameP50Milliseconds"]),
                 ("p95 프레임", "_p95FrameMilliseconds", sample.p95_frame_ms, row["_p95FrameMilliseconds"]),
                 *((f"스코프 {name}", "_scopeP50Milliseconds", sample.scopes[name].p50_ms, budget) for name, budget in row["_scopes"].items() if name in sample.scopes),
                 *((f"구간 {name}", "_frameP50Milliseconds", sample.segments[name].p50_ms, budget) for name, budget in row.get("_segments", {}).items() if name in sample.segments)]
    for label, metric, value, budget in list_time:
        allowed = limits.compute_allowed(metric, budget)
        if value > allowed:
            list_problem.append(Problem(subject, f"{label} {value:.2f} ms > 예산 {budget:.2f} ms 의 허용 {allowed:.2f} ms", tests))
    list_count = [("프레임당 할당", "_allocationsPerFrame", "회", sample.allocations_per_frame, row["_allocationsPerFrame"])]
    if sample.memory_baseline:
        list_count += [(f"{tag} 최고치", "_peakMegabytes", "MB", sample.memory[tag].peak_megabytes, budget) for tag, budget in row["_peakMegabytes"].items() if tag in sample.memory]
    for label, metric, unit, value, budget in list_count:
        allowed = limits.compute_allowed(metric, budget)
        if value > allowed:
            list_problem.append(Problem(subject, f"{label} {value:.1f} {unit} > 예산 {budget:.1f} {unit} 의 허용 {allowed:.1f} {unit}"))
    return list_problem


def _find_scenario_problems(table: Mapping[str, Any], scenario: LoadScenario, by_scale: Mapping[int, Sequence[LoadSample]], tags: Sequence[str]) -> list[Problem]:
    """시나리오 하나의 모든 판정. 보고 없음 · 조건 다름 · 빈 예산은 다시 돌려도 같은 결함이다."""
    limits, measured_on = Limits(table), table["_measuredOn"]
    rows = table["_scenarios"].get(scenario.name) or {}
    list_problem: list[Problem] = []
    for scale in sorted(set(by_scale) - set(scenario.scales)):
        list_problem.append(Problem(f"{scenario.name} x{scale}", "선언하지 않은 규모의 보고다"))
    medians: dict[int, LoadSample] = {}
    for scale in scenario.scales:
        subject = f"{scenario.name} x{scale}"
        list_sample = by_scale.get(scale, ())
        if not list_sample:
            list_problem.append(Problem(subject, f"이번 실행의 {REPORT_NAME} 이 없다(ctest 항목이 돌지 않았거나 측정 창 전에 끝났다)"))
            continue
        conditions = {sample.condition for sample in list_sample}
        if len(conditions) != 1:
            list_problem.append(Problem(subject, f"잰 조건이 섞였다: {sorted(conditions)}"))
            continue
        medians[scale] = _make_median_sample(list_sample)
        row = rows.get(str(scale))
        if not _is_budget_row(row, scenario, tags):
            list_problem.append(Problem(subject, "예산이 비었거나 시나리오의 `scope` · 구간 · 엔진 설정의 태그와 다르다 - `load-budget fill` 로 채운다"))
        elif list(medians[scale].condition) != measured_on:
            # 시나리오 · 규모를 적지 않는다 — 조건(계측 판)이 바뀌면 모든 줄이 한 까닭이라 `find_budget_problems` 가 한 줄로 합친다.
            list_problem.append(Problem("예산 조건", f"잰 조건(빌드 · 플랫폼 · RHI · 계측 판) {medians[scale].condition} 이 예산의 조건 {tuple(measured_on)} 과 다르다 - 예산 줄과 견주지 않았다. "
                                                 "`load-budget fill --all` 로 다시 채운다"))
        else:
            list_problem += _find_row_problems(scenario, scale, medians[scale], row, limits)
    return list_problem + _find_sample_problems(scenario, medians, tags, limits)


def find_online_problems(table: Mapping[str, Any], measured: Measured[OnlineSample], list_test: Iterable[str] = ()) -> list[Problem]:
    """온라인 부하 — 줄이나 ctest 항목(@p list_test)이 있는데 보고가 없거나, 보고가 있는데 줄이 없어도 진다."""
    limits = Limits(table)
    map_rows = {name: rows for name, rows in table["_scenarios"].items() if name.startswith(ONLINE_PREFIX)}
    map_test_scale: dict[str, set[int]] = {}
    for test in list_test:
        if match := ONLINE_TEST.match(test):
            map_test_scale.setdefault(ONLINE_PREFIX + match.group(1), set()).add(int(match.group(2)))
    list_problem: list[Problem] = []
    for name in sorted({*map_rows, *measured, *map_test_scale}):
        rows, medians = map_rows.get(name, {}), {scale: _make_median_online_sample(samples) for scale, samples in measured.get(name, {}).items()}
        for scale in sorted({int(text) for text in rows} | set(medians) | map_test_scale.get(name, set())):
            subject, row, sample = f"{name} x{scale}", rows.get(str(scale)), medians.get(scale)
            test = _make_online_test_name(name, scale)
            if sample is None:
                list_problem.append(Problem(subject, f"이번 실행의 {ONLINE_REPORT_NAME} 이 없다"))
            elif row is None or set(row["_p95Milliseconds"]) != set(sample.p95_ms):
                list_problem.append(Problem(subject, "예산이 비었거나 잰 동작과 다르다 - 줄을 지우고 `load-budget fill` 로 채운다"))
            else:
                for action, budget in row["_p95Milliseconds"].items():
                    allowed = limits.compute_allowed("_onlineP95Milliseconds", budget)
                    if sample.p95_ms[action] > allowed:
                        list_problem.append(Problem(subject, f"{action} p95 {sample.p95_ms[action]:.1f} ms > 예산 {budget:.1f} ms 의 허용 {allowed:.1f} ms", (test,)))
        list_problem += _find_online_growth_problems(name, medians, limits)
    return list_problem


def find_budget_problems(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], measured: Measured[LoadSample], tags: Sequence[str]) -> list[Problem]:
    """부하 시나리오 전부의 판정."""
    names = {scenario.name for scenario in list_scenario}
    list_problem = [Problem(name, "예산 표에 있는데 부하 시나리오가 없다 - 표에서 지운다") for name in sorted(table["_scenarios"]) if name not in names and not name.startswith(ONLINE_PREFIX)]
    for scenario in list_scenario:
        list_problem += _find_scenario_problems(table, scenario, measured.get(scenario.name, {}), tags)
    return list(dict.fromkeys(list_problem))


# ------------------------------------------------------------------------------
# 표 — 판정이 아니다
# ------------------------------------------------------------------------------
def make_report_lines(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], measured: Measured[LoadSample], profile: DeviceProfile | None = None) -> list[str]:
    """개체 하나가 늘 때 드는 시간, 가장 작은 규모(실제 게임 규모)에서 느린 스코프, 구간을 둔 시나리오의 창 전체에서 긴 프레임(끊김 판정이 세지 않는 구간 밖 포함)을 큰 것부터. 긴 프레임의 문턱은 @p profile 층(없으면 잰 층)의 것이다."""
    limits, slow = Limits(table), float(table["_slowScopeMilliseconds"])
    profile = profile or read_device_profile(table, table["_measuredDeviceProfile"])
    list_growth: list[tuple[float, str]] = []
    list_slow: list[tuple[float, str]] = []
    list_long: list[tuple[float, str]] = []
    for scenario in list_scenario:
        medians = {scale: _make_median_sample(samples) for scale, samples in measured.get(scenario.name, {}).items()}
        first = medians.get(scenario.scales[0])
        list_slow += [(scope.p50_ms, f"{name} {scope.p50_ms:.2f} ms · {scenario.name} x{scenario.scales[0]}") for name, scope in (first.scopes.items() if first else ()) if scope.p50_ms > slow]
        if first is not None and first.segments:
            frames = [frame for frame in first.worst_frame_ms if frame > profile.compute_hitch_threshold(first.frame_p50_ms)]
            longest, segment = max(first.segments.items(), key=lambda item: item[1].worst_frame_ms[0])
            list_long += [(frames[0], f"{' · '.join(f'{frame:.1f}' for frame in frames)} ms(구간 안은 {longest} 의 {segment.worst_frame_ms[0]:.1f} ms 까지) · {scenario.name} x{scenario.scales[0]}")] if frames else []
        for small_scale, large_scale in itertools.pairwise(scenario.scales):
            if small_scale not in medians or large_scale not in medians:
                continue
            for name, scope in medians[large_scale].scopes.items():
                before = medians[small_scale].scopes.get(name)
                if before is not None and scope.p50_ms >= limits.get_growth("_minLargeMilliseconds"):
                    added_us = (scope.p50_ms - before.p50_ms) * MICROSECONDS_PER_MILLISECOND / (large_scale - small_scale)
                    list_growth.append((added_us, f"{name} 하나에 {added_us:.2f} us · {scenario.name} x{small_scale}→x{large_scale}"))
    lines: list[str] = []
    for title, rows in (("개체 하나가 늘 때", list_growth), (f"가장 작은 규모에서 {slow:g} ms 를 넘는 스코프", list_slow),
                        ("구간을 둔 시나리오의 창 전체에서 긴 프레임 - 구간 밖은 판정하지 않는다", list_long)):
        lines.append(f"{title}({len(rows)} 줄 가운데 큰 것부터 {min(len(rows), MAX_SHOWN_ROWS)})")
        lines += [f"  {text}" for _, text in sorted(rows, reverse=True)[:MAX_SHOWN_ROWS]]
    return lines


# ------------------------------------------------------------------------------
# 측정 표와 두 측정의 비교(report)
# ------------------------------------------------------------------------------
REPORT_FOLDER = Path(DIR_BUILD) / "load-report"
REPORT_TABLE_NAME = "load_report.md"
MAX_SHOWN_SCOPES = 5        # 시나리오 줄에 적는 상위 스코프 수
ANY_CHANGE = ""             # 견줄 허용 폭이 없는 칸(오류 수) — 조금이라도 다르면 차이다


@dataclass(frozen=True)
class MeasureColumn:
    title: str
    digits: int = 0
    metric: str | None = None   # 차이를 가를 예산 표 `_allowed` 줄(`ANY_CHANGE` 는 모든 차이). None 이면 견주지 않는다


@dataclass(frozen=True)
class MeasureTable:
    title: str
    keys: tuple[str, ...]
    columns: tuple[MeasureColumn, ...]
    rows: dict[tuple[str, ...], tuple[float | str, ...]]


@dataclass(frozen=True)
class MeasureChange:
    """두 측정에서 허용 폭을 넘게 달라진 값 하나."""

    text: str
    excess: float    # 큰 값 / 작은 값의 허용 상한 — 1 을 넘는다
    worse: bool


def make_measure_tables(list_scenario: Sequence[LoadScenario], measured: Measured[LoadSample], online: Measured[OnlineSample], budgets: Mapping[str, Any]) -> list[MeasureTable]:
    """측정 하나의 표(같은 규모의 보고가 여럿이면 칸마다 중앙값). 보고가 없는 시나리오 · 규모는 줄이 없다. @p budgets 는 예산 표의 `_scenarios` 다."""
    frame, scope, segment = {}, {}, {}
    for scenario, scale in ((scenario, scale) for scenario in list_scenario for scale in scenario.scales):
        if not (samples := measured.get(scenario.name, {}).get(scale)):
            continue
        sample, key = _make_median_sample(samples), (scenario.name, str(scale))
        top = sorted(sample.scopes.items(), key=lambda item: -item[1].p50_ms)[:MAX_SHOWN_SCOPES]
        frame[key] = (len(samples), sample.frame_p50_ms, budgets.get(scenario.name, {}).get(str(scale), {}).get("_frameP50Milliseconds", "없음"), sample.p95_frame_ms, sample.frame_mean_ms, sample.worst_frame_ms[0],
                      sample.allocations_per_frame, sum(memory.peak_megabytes for memory in sample.memory.values()), sample.peak_resident_megabytes, " · ".join(f"{name} {row.p50_ms:.2f}" for name, row in top))
        scope.update({(*key, name): (sample.scopes[name].p50_ms, sample.scopes[name].calls_per_frame) for name in scenario.scopes if name in sample.scopes})
        segment.update({(*key, name): (row.p50_ms, row.worst_frame_ms[0]) for name, row in sample.segments.items()})
    counts, latency = {}, {}
    for name, scale in ((name, scale) for name in sorted(online) for scale in sorted(online[name])):
        sample = _make_median_online_sample(online[name][scale])
        counts[name, str(scale)] = (len(online[name][scale]), sample.error_count, sample.dropped_arrival_count, sample.failed_connection_count)
        latency.update({(name, str(scale), action): (value,) for action, value in sample.p95_ms.items()})
    p50, p95, megabytes = "_frameP50Milliseconds", "_p95FrameMilliseconds", "_peakMegabytes"
    columns = (MeasureColumn("횟수"), MeasureColumn("프레임 p50", 2, p50), MeasureColumn("예산", 2), MeasureColumn("p95", 2, p95), MeasureColumn("평균", 2, p50), MeasureColumn("최대", 1, p95),
               MeasureColumn("할당", 1, "_allocationsPerFrame"), MeasureColumn("태그 합", 0, megabytes), MeasureColumn("상주", 0, megabytes), MeasureColumn(f"상위 스코프 {MAX_SHOWN_SCOPES} 개(p50)"))
    return [MeasureTable("프레임 · 할당 · 메모리", ("시나리오", "규모"), columns, frame),
            MeasureTable("선언한 스코프", ("시나리오", "규모", "스코프"), (MeasureColumn("p50", 3, "_scopeP50Milliseconds"), MeasureColumn("호출", 1)), scope),
            MeasureTable("구간", ("시나리오", "규모", "구간"), (MeasureColumn("p50", 2, p50), MeasureColumn("최대", 1, p95)), segment),
            MeasureTable("온라인 부하 봇", ("시나리오", "봇"), (MeasureColumn("횟수"), *(MeasureColumn(title, 0, ANY_CHANGE) for title in ("오류", "버린 도착", "접속 실패"))), counts),
            MeasureTable("온라인 동작 지연", ("시나리오", "봇", "동작"), (MeasureColumn("p95", 1, "_onlineP95Milliseconds"),), latency)]


def format_measure_table(table: MeasureTable, before: MeasureTable | None = None) -> list[str]:
    """markdown 표. @p before 가 있으면 견주는 칸마다 차이를 붙이고, 그쪽에만 있는 줄은 표 아래에 적는다."""
    def make_cell(column: MeasureColumn, value: float | str, old: float | str | None) -> str:
        if isinstance(value, str):
            return value.replace("|", "\\|")
        return f"{value:.{column.digits}f}" + (f" ({value - old:+.{column.digits}f})" if column.metric is not None and isinstance(old, (int, float)) else "")

    list_line = [f"| {' | '.join([*table.keys, *(column.title for column in table.columns)])} |", f"| {' | '.join(['---'] * len(table.keys) + ['---:'] * len(table.columns))} |"]
    for key, row in table.rows.items():
        old_row = before.rows.get(key) if before else None
        cells = [make_cell(column, value, old_row[index] if old_row else None) for index, (column, value) in enumerate(zip(table.columns, row))]
        list_line.append(f"| {' | '.join([*key, *cells])} |")
    if before:
        for label, only in (("새 측정에만", [key for key in table.rows if key not in before.rows]), ("앞 측정에만", [key for key in before.rows if key not in table.rows])):
            list_line += ["", f"{label} 있는 줄 {len(only)}: {', '.join(' '.join(key) for key in only)}"] if only else []
    return list_line


def find_measure_changes(limits: Limits, list_table: Sequence[MeasureTable], list_before: Sequence[MeasureTable]) -> list[MeasureChange]:
    """예산 판정과 같은 허용 폭(`_allowed`)을 앞 측정에 대고 넘은 값, 많이 넘은 것부터. 나아진 쪽은 거꾸로 댄다. 한 값이 흔들린 것을 차이로 세지 않는다."""
    list_change: list[MeasureChange] = []
    for table, before in zip(list_table, list_before):
        for key, row in table.rows.items():
            for column, value, old in zip(table.columns, row, before.rows.get(key, ())):
                if column.metric is None or value == old:
                    continue
                small, large = sorted((old, value))
                excess = math.inf if column.metric == ANY_CHANGE else large / limits.compute_allowed(column.metric, small)
                if excess > 1:
                    change = f"{(value - old) / old:+.0%}" if old else "앞은 0"
                    list_change.append(MeasureChange(f"{' '.join(key)} {column.title} {old:.{column.digits}f} → {value:.{column.digits}f} ({change})", excess, value > old))
    return sorted(list_change, key=lambda change: (-change.excess, change.text))


def _format_changes(list_change: Sequence[MeasureChange], limit: int | None = None) -> list[str]:
    """나빠진 것과 나아진 것을 갈라 @p limit 개까지(없으면 전부)."""
    list_line: list[str] = []
    for title, rows in (("나빠진 것", [change for change in list_change if change.worse]), ("나아진 것", [change for change in list_change if not change.worse])):
        list_line += [f"{title} {len(rows)}{f'(큰 것부터 {limit})' if limit is not None and len(rows) > limit else ''}", *(f"  {change.text}" for change in rows[:limit])]
    return list_line


# ------------------------------------------------------------------------------
# 채우기
# ------------------------------------------------------------------------------
def list_empty_budget_tests(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], list_test: Iterable[str], tags: Sequence[str]) -> list[str]:
    """예산이 빈 부하 ctest 항목. 한 규모라도 비었으면 고른다(항목 하나가 규모를 모두 잰다)."""
    rows = table["_scenarios"]
    set_test: set[str] = set()
    for scenario in list_scenario:
        if not all(_is_budget_row((rows.get(scenario.name) or {}).get(str(scale)), scenario, tags) for scale in scenario.scales):
            set_test.add(scenario.test)
    map_online: dict[str, list[tuple[str, str]]] = {}
    for test in list_test:
        if match := ONLINE_TEST.match(test):
            map_online.setdefault(ONLINE_PREFIX + match.group(1), []).append((match.group(2), test))
    for name, entries in map_online.items():
        if any(scale not in (rows.get(name) or {}) for scale, _ in entries):
            set_test.update(test for _, test in entries)
    return sorted(set_test)


def make_filled_table(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], measured: Measured[LoadSample], online: Measured[OnlineSample], tags: Sequence[str],
                      runs: int, set_failed: frozenset[str] = frozenset(), *, remeasure: bool = False) -> tuple[dict[str, Any], list[Problem]]:
    """
    (새 표, 채우지 못한 것). 잰 시나리오의 줄을 중앙값으로 바꾸고 나머지 줄은 그대로 둔다 — 시나리오 하나를 더할 때 다른 예산이 함께 움직여 퇴행을 덮지 않게.
    ctest 가 졌거나(@p set_failed) 보고가 @p runs 개보다 적거나 예산 없이도 보이는 결함(증가율 · 기울기 · 스코프 없음)이 있으면 채우지 않는다. 느린 값이 기준이 된다.
    @p remeasure 면 앞 줄 없이 새로 쓴다(잰 조건이 바뀌어도 된다). 아니면 남는 줄과 잰 조건이 같아야 한다.
    """
    limits, names = Limits(table), {scenario.name for scenario in list_scenario}
    map_row = {} if remeasure else {name: rows for name, rows in table["_scenarios"].items() if name in names or name.startswith(ONLINE_PREFIX)}
    list_problem: list[Problem] = []
    keeps_row = any(name not in measured and not name.startswith(ONLINE_PREFIX) for name in map_row)
    conditions = {tuple(table["_measuredOn"])} if keeps_row else set()
    for scenario in list_scenario:
        by_scale = measured.get(scenario.name, {})
        failed = scenario.test in set_failed
        if not by_scale and not failed:
            continue   # 이번에 고르지 않았다
        map_row.pop(scenario.name, None)
        if failed or any(len(by_scale.get(scale, ())) < runs for scale in scenario.scales):
            list_problem.append(Problem(scenario.name, f"ctest 가 졌거나({scenario.test if failed else '없음'}) 규모마다 보고 {runs} 개가 없다 - 고친 뒤 다시 채운다"))
            continue
        list_found = _find_sample_problems(scenario, medians := {scale: _make_median_sample(by_scale[scale]) for scale in scenario.scales}, tags, limits)
        if list_found:
            list_problem += list_found
            continue
        conditions.update(sample.condition for samples in by_scale.values() for sample in samples)
        map_row[scenario.name] = {str(scale): make_budget_row(scenario, sample, tags) for scale, sample in medians.items()}
    for name, by_scale in online.items():
        medians_online = {scale: _make_median_online_sample(samples) for scale, samples in sorted(by_scale.items())}
        map_row.pop(name, None)
        list_found = _find_online_growth_problems(name, medians_online, limits)
        if list_found or set_failed & {_make_online_test_name(name, scale) for scale in medians_online}:
            list_problem += list_found or [Problem(name, "ctest 가 졌다 - 고친 뒤 다시 채운다")]
            continue
        map_row[name] = {str(scale): {"_p95Milliseconds": {action: round(value, 1) for action, value in sample.p95_ms.items()}} for scale, sample in medians_online.items()}
    if len(conditions) > 1:
        raise CommandError(f"잰 조건이 섞였다: {sorted(conditions)} - 조건이 바뀌었으면 `load-budget fill --all` 로 모두 다시 잰다")
    measured_on = list(next(iter(conditions))) if conditions else table["_measuredOn"]
    return {**table, "_measuredOn": measured_on, "_scenarios": dict(sorted(map_row.items()))}, list_problem


# ------------------------------------------------------------------------------
# 사양 층으로 돌리기
# ------------------------------------------------------------------------------
def make_preset_user_settings(schema: ElementTree.Element, preset: str) -> dict[str, Any]:
    """품질 프리셋 @p preset 을 고른 사용자 설정 파일의 내용. 설정이 어느 엔진 변수로 가는지는 엔진이 이 파일을 읽으며 정하므로 여기에 옮겨 적지 않는다. 판을 적지 않은 주인은 지금 판으로 읽힌다."""
    list_value = schema.findall(f"./Scalability[@setting='{QUALITY_SETTING}']/Preset[@name='{preset}']/Value")
    if not list_value:
        raise ConfigError(SETTINGS_SCHEMA_PATH, f"`{QUALITY_SETTING}` 에 프리셋 {preset} 이 없다")
    map_type = {setting.get("id"): setting.get("type") for setting in schema.iter("Setting")}
    values: dict[str, Any] = {QUALITY_SETTING: preset}
    for value in list_value:
        name, text = value.attrib["setting"], value.attrib["value"]
        category = map_type.get(name)
        if category not in ("Enum", "Float", "Int"):
            raise ConfigError(SETTINGS_SCHEMA_PATH, f"프리셋 {preset} 의 {name} 은 형식 {category} 라 사용자 설정 파일에 적을 줄 모른다")
        values[name] = text if category == "Enum" else float(text)
    return {"versions": {}, "values": values}


def list_profile_items(list_scenario: Sequence[LoadScenario], list_item: Iterable[CtestItem]) -> list[CtestItem]:
    """층이 볼 ctest 항목 — 시나리오마다 가장 작은 규모만 잰다(`-scenario-scale`). 빌드 폴더에 없는 항목이 있으면 멈춘다."""
    map_item = {item.name: item for item in list_item}
    if missing := [scenario.test for scenario in list_scenario if scenario.test not in map_item]:
        raise CommandError(f"빌드 폴더에 부하 항목 {', '.join(missing)} 가 없다 - 다시 구성 · 빌드한다")
    return [replace(item := map_item[scenario.test], command=tuple(replace_value(item.command, "scenario-scale", scenario.scales[0]))) for scenario in list_scenario]


def _run_profile_items(list_item: Iterable[CtestItem], settings: Mapping[str, Any], scratch_root: Path) -> list[str]:
    """항목을 하나씩 돌고 진 이름을 돌려준다. 앞 실행이 설정 파일과 그 옆에 남긴 것이 다음 실행에 닿지 않게 폴더를 실행마다 새로 만든다."""
    list_failed: list[str] = []
    for item in list_item:
        with tempfile.TemporaryDirectory(prefix="load-profile.", dir=scratch_root) as folder:
            settings_path = Path(folder) / "usersettings.json"
            settings_path.write_text(json.dumps(settings), encoding="utf-8")
            result = run_process([*item.command, variable("gv_userSettingsFile", settings_path.as_posix())], cwd=Path(item.working_directory), timeout_seconds=item.timeout_seconds)
        output.detail(f"{item.name}: {'통과' if result.succeeded else f'짐(종료 코드 {result.return_code})'}")
        if not result.succeeded:
            list_failed.append(item.name)
    return list_failed


def _read_failed_tests(build_dir: Path) -> frozenset[str]:
    path = build_dir / LAST_FAILED_LOG
    return frozenset(line.partition(":")[2].strip() for line in path.read_text(encoding="utf-8").splitlines() if ":" in line) if path.is_file() else frozenset()


def _report_problems(list_problem: Iterable[Problem]) -> None:
    for problem in list_problem:
        output.problem(OutputProblem(f"{problem.subject}: {problem.text}", BUDGETS_PATH.as_posix()))


def _read_measured_folder(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], folder: Path, since: float) -> tuple[list[MeasureTable], set[tuple[str, str, str, str]], list[Problem]]:
    """측정 폴더의 (표, 잰 조건, 읽지 못한 보고). `Automation/` 이 바로 있거나 실행마다의 하위 폴더에 있다(여럿이면 모은다). 보고가 하나도 없으면 멈춘다."""
    list_folder = [folder / DIR_AUTOMATION] if (folder / DIR_AUTOMATION).is_dir() else sorted(folder.glob(f"*/{DIR_AUTOMATION}"))
    measured: dict[str, dict[int, list[LoadSample]]] = {}
    online: dict[str, dict[int, list[OnlineSample]]] = {}
    list_problem: list[Problem] = []
    for automation_dir in list_folder:
        for total, (found, problems) in ((measured, collect_load_samples(automation_dir, list_scenario, since)), (online, collect_online_samples(automation_dir, since))):
            list_problem += problems
            for name, scale, samples in ((name, scale, samples) for name, by_scale in found.items() for scale, samples in by_scale.items()):
                total.setdefault(name, {}).setdefault(scale, []).extend(samples)
    if not measured and not online:
        raise CommandError(f"{folder} 에서 읽은 부하 보고가 없다({DIR_AUTOMATION}/<시나리오>/<pid>/{REPORT_NAME} · {ONLINE_REPORT_NAME}, 읽지 못한 것 {len(list_problem)} 건)")
    return (make_measure_tables(list_scenario, measured, online, table["_scenarios"]), {sample.condition for by_scale in measured.values() for samples in by_scale.values() for sample in samples}, list_problem)


class LoadBudgetCommand(Command):
    name = "load-budget"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("action", choices=("check", "fill", "profile", "report", "soak"))
        parser.add_argument("--preset", default=RELEASE_PRESET, help="보고를 읽을 빌드 프리셋")
        parser.add_argument("--since", help="check · report: 이 파일(ctest 시작 표지)의 수정 시각 뒤에 쓴 보고만 본다(report 의 --against 폴더에는 걸지 않는다)")
        parser.add_argument("--measured", type=Path, help="report: 볼 측정 폴더(없으면 프리셋의 Bin — 지난 실행의 보고가 남아 있으니 --since 를 함께 준다)")
        parser.add_argument("--against", type=Path, help="report: 견줄 앞 측정 폴더")
        parser.add_argument("--out", type=Path, help=f"report: 전체 표({REPORT_TABLE_NAME})를 쓸 폴더(없으면 이 작업 폴더의 {REPORT_FOLDER.as_posix()})")
        parser.add_argument("--profile", help="profile: 돌릴 사양 층(표의 _deviceProfiles 이름)")
        parser.add_argument("--all", action="store_true", help="fill: 채워진 예산도 모두 다시 잰다(기계 · 백엔드가 바뀌었을 때)")
        parser.add_argument("--runs", type=int, help="fill: 항목마다 돌릴 횟수(없으면 표의 _fillRuns)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        table = require_table(context.root / BUDGETS_PATH)
        tags = _read_engine_tags(context.root)
        list_scenario = _list_load_scenarios(context.root)
        automation_dir = get_bin_dir(args.preset, context.main_root) / DIR_AUTOMATION
        build_dir = get_build_dir(args.preset, context.main_root)
        if args.action == "soak":
            return self._run_soak(table, tags, list_scenario, automation_dir, build_dir)
        if args.action == "profile":
            if args.profile is None:
                self.parser.error("profile 은 --profile 이 필요하다")
            settings = make_preset_user_settings(ElementTree.parse(context.root / SETTINGS_SCHEMA_PATH).getroot(), (profile := read_device_profile(table, args.profile)).quality_preset)
            return self._run_profile(table, profile, settings, list_scenario, automation_dir, build_dir)
        if args.action == "fill":
            runs = args.runs or int(require_value(table, "_fillRuns", int, context.root / BUDGETS_PATH))
            return self._fill_budgets(table, tags, list_scenario, automation_dir, build_dir, context.root / BUDGETS_PATH, runs, args.all)
        if args.action == "report":
            since = read_marker_time(context.main_root / args.since) if args.since else 0.0
            return self._write_report(table, list_scenario, args.measured or automation_dir.parent, since, args.against, (args.out or context.root / REPORT_FOLDER).resolve())
        if args.since is None:
            self.parser.error("check 는 --since 가 필요하다")
        return self._validate_budgets(table, tags, list_scenario, automation_dir, [item.name for item in read_ctest_items(build_dir, LOAD_LABEL_REGEX)], read_marker_time(context.main_root / args.since))

    @staticmethod
    def _write_report(table: Mapping[str, Any], list_scenario: Sequence[LoadScenario], folder: Path, since: float, against: Path | None, out: Path) -> int:
        """측정 하나의 표, 또는 두 측정의 차이. 전부는 @p out 에 쓰고 화면에는 가장 긴 줄이나 허용 폭을 넘은 차이만 찍는다. 판정하지 않는다(늘 통과)."""
        list_table, conditions, list_problem = _read_measured_folder(table, list_scenario, folder, since)
        list_line = [f"# 부하 측정 {folder.as_posix()}", "", "시간은 ms, 할당 · 호출은 프레임당 수, 메모리는 MB(태그 합은 CPU · GPU 태그 최고치의 합, 상주는 프로세스 물리 메모리 최고치). 보고가 여럿이면 칸마다 중앙값이다."]
        list_before: list[MeasureTable] | None = None
        if against is None:
            longest = sorted(list_table[0].rows.items(), key=lambda item: -item[1][1])[:MAX_SHOWN_ROWS]
            list_shown = [f"프레임 p50 이 긴 줄 {len(longest)} / {len(list_table[0].rows)}", *format_measure_table(replace(list_table[0], columns=list_table[0].columns[:-1], rows=dict(longest)))]   # 상위 스코프 칸은 파일에만
        else:
            list_before, before_conditions, list_before_problem = _read_measured_folder(table, list_scenario, against, 0.0)
            list_problem += list_before_problem
            list_change = find_measure_changes(Limits(table), list_table, list_before)
            list_line += ["", f"괄호는 {against.as_posix()} 와의 차이다. 아래 목록은 예산의 허용 폭(`_allowed`)을 넘은 것이다.", "", "```text", *_format_changes(list_change), "```"]
            list_shown = [f"{against.as_posix()} → {folder.as_posix()}, 예산의 허용 폭을 넘은 차이", *_format_changes(list_change, MAX_SHOWN_ROWS)]
            if conditions != before_conditions:   # 계측 판이 다르면 스코프 · 카운터의 뜻이 다를 수 있다
                list_shown.append(f"경고: 잰 조건(빌드 · 플랫폼 · RHI · 계측 판)이 다르다: {sorted(before_conditions)} → {sorted(conditions)}")
        missing = [f"{scenario.name} x{scale}" for scenario in list_scenario for scale in scenario.scales if (scenario.name, str(scale)) not in list_table[0].rows]
        if missing:
            list_shown.append(f"보고가 없는 줄 {len(missing)} 개")
            list_line += ["", f"보고가 없는 줄 {len(missing)}: {', '.join(missing)}"]
        for index, measure in enumerate(list_table):
            list_line += ["", f"## {measure.title}", "", *format_measure_table(measure, list_before[index] if list_before else None)]
        if list_problem:
            list_shown.append(f"읽지 못한 보고 {len(list_problem)} 건")
            list_line += ["", "## 읽지 못한 보고", "", *(f"- {problem.subject}: {problem.text}" for problem in list_problem)]
        out.mkdir(parents=True, exist_ok=True)
        (out / REPORT_TABLE_NAME).write_text("\n".join(list_line) + "\n", encoding="utf-8")
        output.data("\n".join(list_shown))
        output.add_summary(f"전체 {(out / REPORT_TABLE_NAME).as_posix()}")
        return ExitCode.PASSED

    @staticmethod
    def _fill_budgets(table: Mapping[str, Any], tags: Sequence[str], list_scenario: Sequence[LoadScenario], automation_dir: Path, build_dir: Path, table_path: Path,
                      runs: int, remeasure: bool) -> int:
        list_all = [item.name for item in read_ctest_items(build_dir, LOAD_LABEL_REGEX)]
        list_test = list_all if remeasure else list_empty_budget_tests(table, list_scenario, list_all, tags)
        if not list_test:
            output.add_summary("빈 예산이 없다 - 모두 다시 재려면 --all")
            return ExitCode.PASSED
        started = time.time()
        command = ["ctest", "--test-dir", str(build_dir), "-L", LOAD_LABEL_REGEX, "-R", make_ctest_name_regex(list_test), "--repeat", f"until-fail:{runs}", "--output-on-failure"]
        succeeded = output.run_child(command).succeeded
        measured, list_problem = collect_load_samples(automation_dir, list_scenario, started)
        online, list_online_problem = collect_online_samples(automation_dir, started)
        filled, list_unfilled = make_filled_table(table, list_scenario, measured, online, tags, runs, frozenset() if succeeded else _read_failed_tests(build_dir), remeasure=remeasure)
        list_problem += [*list_online_problem, *list_unfilled]
        table_path.write_text(json.dumps(filled, ensure_ascii=False, indent=4) + "\n", encoding="utf-8", newline="\n")
        _report_problems(list_problem)
        output.add_summary(f"{BUDGETS_PATH.as_posix()} 에 항목 {len(list_test)} 개를 {runs} 번 잰 중앙값을 썼다 · 채우지 못한 까닭 {len(list_problem)} 건")
        return ExitCode.PASSED if succeeded and not list_problem else ExitCode.FAILURE

    @staticmethod
    def _run_profile(table: Mapping[str, Any], profile: DeviceProfile, settings: Mapping[str, Any], list_scenario: Sequence[LoadScenario], automation_dir: Path, build_dir: Path) -> int:
        """
        층의 품질 프리셋 · 메모리 상한으로 돌고 층의 상한만 본다. 예산 줄은 기준 층에서 잰 값이라 견주지 않는다. 시간을 넘은 항목은 `_fillRuns` 번이 되게 더 돌려 중앙값으로 본다.
        shortcut: CPU · GPU 를 늦추지 않아 이 기계에서 통과한 fps 는 그 사양의 필요조건일 뿐이다, 그 사양의 기기가 생기면 거기서 돌린다
        """
        scratch_root = build_dir / "Testing"
        list_item = list_profile_items(list_scenario, read_ctest_items(build_dir, LOAD_LABEL_REGEX))
        limit_process_memory(int(profile.max_process_megabytes * BYTES_PER_MEGABYTE))
        started = time.time()

        def find_problems(list_failed: Sequence[str]) -> tuple[dict[str, dict[int, list[LoadSample]]], list[Problem]]:
            measured, list_problem = collect_load_samples(automation_dir, list_scenario, started)
            for scenario in list_scenario:
                scale = scenario.scales[0]
                samples = measured.get(scenario.name, {}).get(scale)
                if scenario.test in list_failed:
                    list_problem.append(Problem(f"{scenario.name} x{scale}", f"실행이 졌다 - 메모리 상한 {profile.max_process_megabytes:.0f} MB 를 넘는 할당은 실패한다. 실행 로그(Testing/Logs)를 본다"))
                elif samples:
                    list_problem += find_profile_problems(scenario, _make_median_sample(samples), profile)
                else:
                    list_problem.append(Problem(f"{scenario.name} x{scale}", f"이번 실행의 {REPORT_NAME} 이 없다"))
            return measured, list_problem

        with get_machine_slots().hold_all():   # load 단계와 같은 까닭 — 컴파일러가 코어를 쓰는 동안 잰 시간은 믿을 수 없다
            list_failed = _run_profile_items(list_item, settings, scratch_root)
            measured, list_problem = find_problems(list_failed)
            set_rerun = {test for problem in list_problem for test in problem.rerun_tests}
            for _ in range(int(require_value(table, "_fillRuns", int, BUDGETS_PATH)) - 1 if set_rerun else 0):
                list_failed += _run_profile_items([item for item in list_item if item.name in set_rerun], settings, scratch_root)
            if set_rerun:
                measured, list_problem = find_problems(list_failed)
        for line in make_report_lines(table, list_scenario, measured, profile):   # 구간 밖의 긴 프레임은 이 층의 문턱으로도 판정이 아니라 표다
            output.detail(line)
        _report_problems(list_problem)
        output.add_summary(f"{profile.name} 층(프리셋 {profile.quality_preset} · 메모리 상한 {profile.max_process_megabytes:.0f} MB) 시나리오 {len(list_item)} 개 · 문제 {len(list_problem)} 건")
        return ExitCode.FAILURE if list_problem else ExitCode.PASSED

    @staticmethod
    def _run_soak(table: Mapping[str, Any], tags: Sequence[str], list_scenario: Sequence[LoadScenario], automation_dir: Path, build_dir: Path) -> int:
        """긴 실행 — 예산을 잰 프레임 수가 아니라 시간은 보지 않고, 메모리만 본다."""
        started = time.time()
        succeeded = output.run_child(["ctest", "--test-dir", str(build_dir), "-L", SOAK_LABEL_REGEX, "--output-on-failure"]).succeeded
        measured, list_problem = collect_load_samples(automation_dir, list_scenario, started)
        if not measured:
            list_problem.append(Problem("soak", f"이번 실행의 {REPORT_NAME} 이 없다 - Config/Verify/ScenarioChains.json 의 `_soak` 에 시나리오가 있나 본다"))
        for scenario in list_scenario:
            for scale, samples in measured.get(scenario.name, {}).items():
                list_problem += _find_memory_problems(f"{scenario.name} x{scale}", scenario, _make_median_sample(samples), tags, Limits(table))
        _report_problems(list_problem)
        output.add_summary(f"긴 실행 {len(measured)} 개 · 문제 {len(list_problem)} 건")
        return ExitCode.PASSED if succeeded and not list_problem else ExitCode.FAILURE

    @staticmethod
    def _validate_budgets(table: Mapping[str, Any], tags: Sequence[str], list_scenario: Sequence[LoadScenario], automation_dir: Path, list_test: Sequence[str], since: float) -> int:
        """표와 문제를 한 줄씩 찍는다. 시간만 넘었으면 끝 줄 `LOAD_OVER_BUDGET=` 에 다시 돌릴 ctest 항목을 적는다(load 단계가 그것만 다시 돈다)."""
        measured, list_problem = collect_load_samples(automation_dir, list_scenario, since)
        online, list_online_problem = collect_online_samples(automation_dir, since)
        list_problem += [*list_online_problem, *find_budget_problems(table, list_scenario, measured, tags), *find_online_problems(table, online, list_test)]
        for line in make_report_lines(table, list_scenario, measured):
            output.detail(line)
        _report_problems(list_problem)
        output.add_summary(f"시나리오 {len(list_scenario)} 개 · 온라인 {len(online)} 개 · 메모리 태그 {len(tags)} 개 · 문제 {len(list_problem)} 건")
        if not list_problem:
            return ExitCode.PASSED
        if all(problem.rerun_tests for problem in list_problem):   # 다시 돌려도 같은 결함이 하나라도 있으면 줄을 쓰지 않는다
            output.result(f"{OVER_BUDGET_LINE}{' '.join(sorted({test for problem in list_problem for test in problem.rerun_tests}))}")
        return ExitCode.FAILURE
