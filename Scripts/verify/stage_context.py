"""
묶음 검증의 단계가 명령을 돌리는 자리(`StageContext`) — 자식 띄우기와 시한, 빌드 · ctest · 로그 요약, 실패 요약 적기, 통과 기록 · 범위 기준 읽기.
단계의 형식과 실행기는 `preflight_run.py`, 단계는 `preflight_stages.py` 다. ctest 로그에서 끝난 항목 · 진 이름 · 걸린 초를 읽는 함수도 여기 있다.
"""

from __future__ import annotations

import os
import re
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Callable, Iterable, Mapping, Sequence, TypeVar

from common.key_tables import ReportKey, ReportType, read_script_time_limit, read_test_report
from common.script_command import COMMANDS, run_command
from common.run_process import CancellationToken, ExitCode, run_process, spawn_process
from common.git import get_main_working_tree
from common.command_output import OUTPUT_FULL, OUTPUT_VARIABLE, Problem, Severity, format_remaining, output, read_log_problems
from common.include_graph import list_compile_inputs
from common.host_platform import create_named_semaphore, is_windows_host
from common.app_run import PASSED_RESULTS, find_result_lines, is_passed_result, read_last_result_line, read_stage_report
from common.project_constants import DIR_AUTOMATION, DIR_BUILD, KEY_NINJA_PATH, PUSHED_BASE
from common.tool_download import load_toolchain_config
from common.verify_config import OUT_OF_MEMORY_PATTERN, count_memory_jobs
from assets.asset_guid import CONTENT_FOLDER
from verify.pinned_tree import find_head_drift, prepare_pinned_tree
from verify.separate_compile import SEPARATE_BUILD_FILE, write_separate_build
from verify.stage_scope import GpuPlan, read_failed_chain_stages, read_gpu_plan
from verify.verify_record import make_ctest_name_regex
from verify.verify_record import (VERIFY_FOLDER, VerifyFailure, append_failures, find_resume_point, find_scope_base, format_progress_line, list_resume_records, make_one_line,
                                            read_stages)


_Item = TypeVar("_Item")
_Result = TypeVar("_Result")
SCRIPTS = ("py", "-3", "-m", "Scripts")
NINJA_DENIED_TEXT = "failed recompaction: Permission denied"
PER_BACKEND_FAILURE = re.compile(r"per-backend failure: .*")
# ctest 의 끝난 항목 줄 `  3/183 Test  #14: UnitTests.Editor .....***Failed   13.02 sec` — 통과는 `   Passed`, 진 것은 `***<종류>`(Failed · Timeout · Exception: … · Not Run)
CTEST_DONE_LINE = re.compile(r"^\s*(\d+)/(\d+) Test\s+#\d+: (\S+) [ .]*(?:\*\*\*(.+?)|Passed)\s+([\d.]+) sec\s*$")
NINJA_STEP_LINE = re.compile(r"^\[(\d+)/(\d+)\] ")
MAX_SHOWN_LINES = 30
MAX_RESULT_LINES = 40
CTEST_FAILED_HEADER = "The following tests FAILED:"
CTEST_FAILED_LINE = re.compile(r"^\s*\d+\s+-\s+(\S+)\s+\(")
# 체인에서 뺄 단계 표(빌드 폴더 기준)와 App 이 읽는 환경 변수(`kScenarioSkipFileVariable`, AutomationScenarioChain.h 와 같은 철자)
SKIP_SCENARIOS_FILE = Path("Testing") / "verify.skip_scenarios.txt"
SKIP_SCENARIOS_VARIABLE = "SW_SCENARIO_SKIP_FILE"
SHOW_WINDOWS_VARIABLE = "SW_SHOW_WINDOWS"   # "1" 이면 무인 실행도 창을 띄운다(App 의 `MainWindowSubsystem::shouldRenderOffScreen`)
BUILD_RECORD = "build"   # build 단계의 통과 기록 — 묶음 검증의 `BuildStage` 가 이 상수를 제 기록 이름으로 쓴다. 묶음 밖에서 볼 소스의 기준(`StageContext.compile_separate_sources`)을 이 기록에서 고른다


class StageFailedError(Exception):
    """단계가 졌다 — 글은 끝 줄의 괄호 안 까닭이다."""


def make_windows_failure(reason: str, sha: str) -> str:
    return f"WINDOWS_FAILED ({reason}) - Linux 를 돌리지 않는다 sha={sha}"


def read_lines(path: Path) -> list[str]:
    return path.read_bytes().decode("utf-8", "replace").splitlines() if path.is_file() else []


def collect_results(list_path: Iterable[Path]) -> list[str]:
    """
    판정 요약 — 실행기가 판정 값 하나에서 찍은 끝 줄만 모은다: 단위 실행의 TEST_RESULT=, 시나리오 부모의 SCENARIO_RESULT=, 진 단계를 (단계 · 종류 · 까닭)으로 접어
    백엔드를 붙인 per-backend failure: 줄. 통과 · 건너뜀 끝 줄은 뺀다. 로그 문구를 해석하지 않는다.
    """
    set_line = {found for path in list_path for line in read_lines(path) for found in (*find_result_lines(line), *PER_BACKEND_FAILURE.findall(line))}
    return sorted(line for line in set_line if not is_passed_result(line))[:MAX_RESULT_LINES]


def count_out_of_memory(list_path: Iterable[Path]) -> int:
    """메모리가 바닥나 진 자식의 줄 수(`OUT_OF_MEMORY_PATTERN`)."""
    return sum(bool(OUT_OF_MEMORY_PATTERN.search(line)) for path in list_path for line in read_lines(path))


def read_ctest_seconds(list_line: Iterable[str]) -> dict[str, float]:
    """ctest 로그의 통과한 항목 → 걸린 초. 진 항목의 초(기동 크래시는 몇 초, 멈춤은 시한)는 다음 실행의 어림이 되지 못해 뺀다."""
    return {match.group(3): float(match.group(5)) for line in list_line if (match := CTEST_DONE_LINE.match(line)) and match.group(4) is None}


def is_failed_ctest_type(category: str | None, has_skipped_stages: bool) -> bool:
    """
    ctest 의 끝난 항목 줄(`CTEST_DONE_LINE`)의 종류 @p type 가 진 것인가. 통과 줄은 종류가 없다(None).
    범위가 체인의 단계를 뺀 실행(@p has_skipped_stages)에서 `Skipped`(App 종료 13)는 그 항목에 돌 단계가 남지 않았다는 뜻이라 진 것이 아니다 —
    진 체인의 진 단계를 같은 커밋의 changed 가 통과시키면 그 체인은 돌 것 없이 끝난다. 진 것으로 적으면 다음 실행도 같은 항목을 돌 것 없이 다시 띄워 끝나지 않는다.
    범위 없이 도는 실행의 `Skipped` 는 그대로 진 것이다(전제를 못 맞춰 아무 단계도 돌지 못했다).
    """
    return category is not None and not (has_skipped_stages and category.strip() == "Skipped")


def list_failed_ctest(list_line: Iterable[str]) -> list[str]:
    """ctest 끝 요약(`The following tests FAILED:` 아래 `<번호> - <이름> (<까닭>)` 줄)의 이름. 시한 · Not Run 도 든다. 요약이 여럿이면 마지막 것."""
    list_name: list[str] = []
    inside = False
    for line in list_line:
        if line.strip() == CTEST_FAILED_HEADER:
            list_name, inside = [], True
            continue
        match = CTEST_FAILED_LINE.match(line) if inside else None
        if match:
            list_name.append(match.group(1))
        else:
            inside = False
    return list_name


def list_failed_cases(report: Path) -> list[str]:
    """단위 테스트 보고의 진 케이스 이름. 보고가 없거나 읽지 못하면(크래시 · 새니타이저 중단) 빈 것이다."""
    try:
        list_item = read_test_report(report, ReportType.UnitTest)[ReportKey.items]
    except (OSError, ValueError, KeyError):
        return []
    return [str(item[ReportKey.name]) for item in list_item if item.get(ReportKey.result) == "Failed" and item.get(ReportKey.name)]


def list_pending_ctest(list_line: Sequence[str], list_planned: Sequence[str] | None) -> list[str]:
    """
    진 ctest 실행의 로그에서 다음 실행이 다시 돌 항목. 끝 요약이 있으면 그 진 이름이다(`list_failed_ctest`). 요약 없이 끊겼으면(단계 시한) 돈 범위 @p list_planned 가운데
    통과한 줄이 없는 것 — 진 것 · 돌던 것 · 시작하지 못한 것이다. 범위를 모르는 전체 실행(None)이 끊기면 빈 것이라, 부른 쪽이 칸을 지워 다음 실행이 범위 전체를 돈다.
    """
    if list_planned is None or any(line.strip() == CTEST_FAILED_HEADER for line in list_line):
        return list_failed_ctest(list_line)
    map_passed = read_ctest_seconds(list_line)
    return [name for name in list_planned if name not in map_passed]


@dataclass(frozen=True)
class TimeLimit:
    """단계 하나가 자식 프로세스에 쓸 수 있는 시간. 갈래 스레드는 띄운 단계의 것을 함께 쓴다."""

    key: str          # Config/Dev/TimeLimits.json `_scripts` 의 칸
    seconds: float
    deadline: float   # time.monotonic() 기준

    @staticmethod
    def start(key: str) -> TimeLimit:
        seconds = read_script_time_limit(key)
        return TimeLimit(key, seconds, time.monotonic() + seconds)


@dataclass(frozen=True)
class PreflightParams:
    start: str           # --from
    ctest_jobs: int
    dry_run: bool = False
    no_linux: bool = False
    record: bool = False   # --record
    full: bool = False     # --full: 앞 실행의 진 기록을 잇지 않고 gpu-release 는 Release ctest 전부, changed 는 모두 네 백엔드에서 돈다
    until: str | None = None   # --until: 이 단계까지만 돌고 멈춘다. push 표지(build/Verify/ok) · WINDOWS_OK 를 남기지 않는다


class StageContext:
    """
    명령을 돌린다. 화면에는 진행률 · 진 까닭(문제 줄) · 단계의 끝 줄만 내고, 나머지 줄(`write_line`)은 묶음 검증의 로그에 둔다. 갈래(스레드)도 부르므로 상태는 스레드마다 둔다 — 줄 머리(`단계 n/전체 이름`), 실패 요약에 적을 단계, 그 스레드가 적은 실패 수.
    """

    def __init__(self, root: Path, sha: str, options: PreflightParams, quarantine_exclude: str) -> None:
        self.root = root
        self.sha = sha
        self.options = options
        self.quarantine_exclude = quarantine_exclude
        self._local = threading.local()
        self._build_lock = threading.Lock()
        self._has_build_tokens = False
        # 기록 이름 → (단계 시간 표 · 끝 줄에 붙일 한 칸, 단계 시간을 쌓을 이름). 범위로 돈 gpu-release 는 제 이름으로 쌓아 전체 실행의 p50 을 흐리지 않는다.
        self.stage_notes: dict[str, tuple[str, str]] = {}
        # --from 이 건너뛰었고 기록이 이 커밋을 덮지 못한 앞 단계 기록 이름(실행기가 고를 때 채운다). 그 단계가 짓는 것을 뒤 단계가 직접 짓는다.
        self.skipped_records: list[str] = []
        # 이 실행이 도는 단계 이름(실행기가 고를 때 채운다. 기록으로 건너뛰는 단계와 --until 뒤의 단계는 없다). changed 가 gpu-release 가 이어 도는지 본다.
        self.planned_stages: tuple[str, ...] = ()
        # 단계가 제 차례 앞에서 따로 돌려 이미 통과시킨 ctest 항목(구운 팩 — `preflight_stages.CookedPacks`). 같은 실행의 gpu-release 가 다시 돌지 않는다.
        self.passed_tests: list[str] = []
        # 이 실행이 지은 프리셋. 함께 돈 다른 일이 져도 뒤 단계가 이 산출물을 쓴다(`preflight_stages.PresetBuild.is_ready`).
        self.built_presets: set[str] = set()
        # 실패 요약(build/Verify/failures.*)에 적는가. 떼어 낸 단계(`BackgroundStage.run_detached`)는 끈다 — 결과는 제 로그 끝 줄에만 남고 요약에 섞이면 push 를 막지 않는 단계가 묶음의 실패로 읽힌다.
        self.writes_failure_summary = True
        # 물러나라는 요청(`interrupt`)과 지금 도는 자식들의 끊는 표 — 요청이 오면 모두 끊고 그 뒤로는 띄우지 않는다.
        self._run_lock = threading.Lock()
        self._set_running: set[CancellationToken] = set()
        self.is_interrupted = False
        self._set_shown: set[Problem] = set()   # 이미 낸 문제 — 여러 항목이 로그 하나를 가리키면 한 번만 낸다

    def interrupt(self) -> None:
        """도는 자식 트리를 모두 끝내고 새 자식을 띄우지 않게 한다 — 떼어 낸 단계가 다음 묶음 검증에 자리를 내줄 때 부른다(`BackgroundStage.stop_time_limit`). 시한 실패로 적지 않는다."""
        with self._run_lock:
            self.is_interrupted = True
            list_running = list(self._set_running)
        for cancellation in list_running:
            cancellation.cancel()

    def record_stage_note(self, record: str, note: str, time_record: str = "") -> None:
        self.stage_notes[record] = (note, time_record or record)
        self.write_line(f"[{record}] {note}")

    def enter_stage(self, stage: str, label: str, rerun: str = "") -> None:
        """이 스레드가 찍는 줄의 머리, 적는 실패의 단계, 다시 돌릴 명령을 모르는 실패에 적을 단계 재실행 명령(실행기가 단계 · 갈래를 띄울 때 부른다)."""
        self._local.stage, self._local.label, self._local.rerun, self._local.recorded = stage, label, rerun, 0

    def use_rerun(self, rerun: str) -> None:
        """이 스레드 단계의 재실행 명령을 단계가 실제로 돌린 명령으로 바꾼다(범위 기준을 `run` 이 고르는 단계 — `Stage.make_rerun` 은 그 기준을 모른다)."""
        self._local.rerun = rerun

    @property
    def stage_scope(self) -> tuple[str, str, str]:
        """(단계, 줄 머리, 단계 재실행 명령) — 갈래를 띄우는 쪽이 읽어 갈래 스레드에 넘긴다."""
        return getattr(self._local, "stage", ""), getattr(self._local, "label", ""), getattr(self._local, "rerun", "")

    @property
    def recorded_count(self) -> int:
        return getattr(self._local, "recorded", 0)

    @property
    def time_limit(self) -> TimeLimit | None:
        """이 스레드가 띄우는 자식의 시한 — 갈래를 띄우는 쪽이 읽어 갈래 스레드에 넘긴다."""
        return getattr(self._local, "time_limit", None)

    def use_time_limit(self, limit: TimeLimit | None) -> None:
        """이 스레드의 시한을 바꾼다(실행기가 단계 · 갈래를 띄울 때 부른다). None 이면 `run` 이 자식을 띄우지 않고 멈춘다."""
        self._local.time_limit = limit

    def spawn(self, command: Sequence[str], log: Path, cwd: Path, environment: dict[str, str] | None, on_line: Callable[[str], None] | None = None,
              cancellation: CancellationToken | None = None) -> int:
        """자식 하나 — 테스트는 이것만 갈아 끼운다. @p cancellation 이 끊기면 이 호출이 띄운 자식 트리만 끝난다(pid 로 — 이름으로 찾지 않는다)."""
        program = str(self.root / command[0]) if "/" in command[0] else command[0]   # Windows 는 상대 경로 실행 파일을 cwd 가 아니라 부모의 폴더에서 찾는다
        return run_process([program, *command[1:]], cwd=cwd, log=log, environment=environment, on_line=on_line, cancellation=cancellation).return_code

    def launch_detached(self, command: Sequence[str]) -> None:
        """기다리지 않을 자식(`BackgroundStage`). --dry-run 은 찍기만 한다. 띄우지 못해도 검증은 잇는다(그 단계는 push 를 막지 않는다)."""
        if self.options.dry_run:
            self.write_line(f"[dry] {' '.join(command)} (떼어 띄운다 - 기다리지 않고 push 를 막지 않는다)")
            return
        try:
            self.spawn_detached(command)
        except OSError as error:
            self.write_line(f"{' '.join(command)} 를 띄우지 못했다({error}) - 이번 커밋은 다음 실행이 돈다")

    def spawn_detached(self, command: Sequence[str]) -> None:
        """
        이 실행이 끝나도 사는 자식(`spawn_process(detached=True)`). 출력은 자식이 제 로그에 쓴다. 테스트는 이것만 갈아 끼운다.
        """
        spawn_process(command, cwd=self.root, environment={**os.environ, OUTPUT_VARIABLE: OUTPUT_FULL}, detached=True)

    def write_line(self, text: str) -> None:
        """로그에만 두는 줄. --dry-run 은 이 줄들이 산출물이라 화면에 찍는다."""
        (output.data if self.options.dry_run else output.detail)(format_progress_line(self.stage_scope[1], text))

    def write_step(self, text: str) -> None:
        """단계 하나가 끝난 줄 — 파이프에도 남는다."""
        output.step(text)

    def write_result(self, line: str) -> None:
        """끝 줄(`WINDOWS_OK=…`) — 모든 출력의 맨 뒤에 글자 그대로 나온다."""
        output.result(line)

    def write_progress(self, done: int, total: int, what: str) -> None:
        output.progress(done, total, what)

    def write_problems(self, list_problem: Iterable[Problem], fix: str = "") -> None:
        """진 까닭 · 경고를 화면의 문제 줄로 낸다. 이미 낸 것은 다시 내지 않는다. @p fix 는 고치는 명령이 없는 문제에 붙일 다시 돌릴 명령이다."""
        for problem in list_problem:
            if problem not in self._set_shown:
                self._set_shown.add(problem)
                output.problem(problem._replace(fix=problem.fix or fix))

    def announce(self, title: str) -> None:
        self.write_line(f"== {title}")

    def record_failure(self, item: str, category: str, reason: str, *, log: str = "", backend: str = "", dump: str = "", rerun: str = "") -> None:
        self.record_failures([VerifyFailure(self.stage_scope[0], item, category, reason, backend, log, dump, rerun=rerun)])

    def record_failures(self, list_failure: Sequence[VerifyFailure], list_problem: Sequence[Problem] = ()) -> None:
        """
        실패 요약(build/Verify/failures.*)에 곧바로 덧붙이고 진 까닭을 문제 줄로 낸다. @p list_problem 이 비면 실패마다 그 로그에서 찾는다(`_find_problems`).
        다시 돌릴 명령이 빈 줄은 단계 재실행 명령을 적는다. --dry-run 은 적지 않고, 떼어 낸 단계는 찍기만 한다.
        """
        if self.options.dry_run or not list_failure:
            return
        list_failure = [failure if failure.rerun else replace(failure, rerun=self.stage_scope[2]) for failure in list_failure]
        if self.writes_failure_summary:
            append_failures(self.root, list_failure)
            self._local.recorded = self.recorded_count + len(list_failure)
        for failure in list_failure:
            self.write_problems(list_problem or self._find_problems(failure), failure.rerun)

    def _find_problems(self, failure: VerifyFailure) -> list[Problem]:
        """
        실패 하나의 문제 줄 — 로그에 적힌 오류(소스 자리가 있다), 없으면 로그를 가리키는 한 줄. build/Verify 의 로그는 우리 명령의 것이라 오류 줄이 모두 진 까닭이다.
        App 의 로그에는 테스트가 일부러 낸 컴파일 오류 글이 섞이므로 코드가 붙은 줄(테스트 실행기의 `[케이스 이름]`)만 본다.
        """
        is_command_log = Path(failure.log).parent == VERIFY_FOLDER
        list_found = [problem for problem in read_log_problems(self.root / failure.log) if problem.severity == Severity.ERROR and (is_command_log or problem.code)]
        backend = f" [{failure.backend}]" if failure.backend else ""
        return list_found or [Problem(f"{failure.item}{backend} {failure.category} - {make_one_line(failure.reason)}", failure.log)]

    def run(self, command: Sequence[str], log: str, *, folder: str = "", utf8: bool = False, on_line: Callable[[str], None] | None = None,
            extra_environment: Mapping[str, str] | None = None) -> int:
        """
        명령 하나 — `log` 는 출력 파일(`folder` 기준), `on_line` 은 로그 줄마다, `extra_environment` 는 자식에게 더 걸 환경 변수다.
        --dry-run 이면 찍기만 하고 통과로 친다. 이 스레드의 시한(`use_time_limit`)을 넘기면 이 호출이 띄운 자식 트리를 끝내고 진 것으로 돌려준다.
        시한이 없는 스레드는 자식을 띄우지 못한다 — 멈춘 자식을 끝없이 기다리는 단계를 만들 수 없게.
        """
        if self.options.dry_run:
            prefix = "".join(f"{name}={value} " for name, value in (extra_environment or {}).items())
            self.write_line(f"[dry] {prefix}{' '.join(command)} > {log}")
            return 0
        limit = self.time_limit
        if limit is None:
            raise StageFailedError(f"시한 없는 단계는 자식을 띄우지 못한다: {' '.join(command)}")
        cwd = self.root / folder
        environment = {**os.environ, OUTPUT_VARIABLE: OUTPUT_FULL, **({"PYTHONUTF8": "1"} if utf8 else {}), **(extra_environment or {})}   # 자식 명령의 출력은 모두 `log` 로 온다
        cancellation = CancellationToken()
        with self._run_lock:
            if self.is_interrupted:
                return ExitCode.FAILURE
            self._set_running.add(cancellation)
        timer = threading.Timer(max(0.0, limit.deadline - time.monotonic()), cancellation.cancel)
        timer.daemon = True
        timer.start()
        try:
            code = self.spawn(command, cwd / log, cwd, environment, on_line, cancellation)
        finally:
            timer.cancel()
            with self._run_lock:
                self._set_running.discard(cancellation)
        if not cancellation.is_cancelled:
            return code
        if self.is_interrupted:
            return code or ExitCode.FAILURE
        reason = f"시한 {limit.seconds:g} 초({limit.key})를 넘겨 자식 프로세스 트리를 끝냈다"
        (cwd / log).parent.mkdir(parents=True, exist_ok=True)
        with open(cwd / log, "a", encoding="utf-8", newline="\n") as stream:
            stream.write(f"{reason}\n")
        self.write_line(f"{reason}: {' '.join(command)}")
        self.record_failure(" ".join(command[:4]), "Timeout", reason, log=(Path(folder) / log).as_posix() if folder else log, rerun=" ".join(command))
        return code or ExitCode.FAILURE

    def run_record_command(self, *arguments: str) -> bool:
        """기록 · 판정 명령(`py -3 -m Scripts …`) — --dry-run 도 돈다(적는 것은 부르는 쪽이 뺀다)."""
        return self.run_script(arguments) == 0

    def run_script(self, arguments: Sequence[str]) -> int:
        """
        `py -3 -m Scripts <명령 …>` 을 이 프로세스에서 돈다. 기록 · 판정 명령은 짧아 자식 파이썬을 띄우는 값(호출마다 0.3 초 남짓, 묶음마다 수십 번)이 일보다 크다.
        명령이 멈추면(`SystemExit` · `ConfigError`) 그 종료 코드를 돌려준다 — 갈래 스레드에서 불러도 프로세스를 끝내지 않는다. 테스트는 이것만 갈아 끼운다.
        """
        try:
            if arguments[0] not in COMMANDS:
                raise StageFailedError(f"없는 명령 {arguments[0]}")
            return run_command(arguments[0], list(arguments[1:]))
        except SystemExit as stopped:
            if isinstance(stopped.code, int) or stopped.code is None:
                return stopped.code or 0
            self.write_problems([Problem(str(stopped.code), code=arguments[0])])
            return ExitCode.FAILURE

    def show_tail(self, log: str, count: int) -> None:
        for line in ([] if self.options.dry_run else read_lines(self.root / log)[-count:]):
            self.write_line(line)

    def show_result_line(self, log: str) -> None:
        """로그의 마지막 끝 줄(`common.app_run`). 없으면 그렇다고 찍는다(끝 줄 없이 끝난 실행은 통과가 아니다)."""
        if not self.options.dry_run:
            self.write_line(read_last_result_line("\n".join(read_lines(self.root / log))) or f"끝 줄 없음 — {log}")

    def show_matches(self, log: str, pattern: str, limit: int | None = None) -> None:
        if not self.options.dry_run:
            for line in [line for line in read_lines(self.root / log) if re.search(pattern, line)][:limit]:
                self.write_line(line)

    def run_logged(self, title: str, command: Sequence[str], log: str, tail: int, *, exit_name: str = "") -> int:
        """머리 줄 → 명령 → 로그 끝 `tail` 줄 → (`exit_name` 이 있으면) 종료 코드 줄."""
        self.announce(title)
        code = self.run(command, log)
        self.show_tail(log, tail)
        if exit_name:
            self.write_line(f"{exit_name} exit={code}")
        if not self.options.dry_run:
            self.write_problems(problem for problem in read_log_problems(self.root / log) if problem.severity == Severity.WARNING)
        if code != 0:
            last = next((line for line in reversed(read_lines(self.root / log)) if line.strip()), "")
            self.record_failure(title, "Exit", f"exit={code}{f' · {last}' if last else ''}", log=log, rerun=" ".join(command))
        return code

    def _share_build_tokens(self) -> dict[str, str]:
        """
        이 실행의 모든 빌드(배포 굽기가 안에서 부르는 호스트 빌드도)가 논리 코어 수만큼의 토큰 하나를 나눠 쓰게 하는 환경 변수. ninja 1.13 의 GNU Make jobserver 다
        (https://ninja-build.org/manual.html "GNU Jobserver support" — Windows 는 `--jobserver-auth=<세마포어 이름>`, 명령줄에 `-j` 가 있으면 쓰지 않는다).
        예전에는 띄울 때의 빌드 수로 `-j` 를 나눠, 다른 갈래가 끝나도 Debug 가 끝까지 코어 절반만 썼다(2026-12-27, 링크 하나만 도는 325 초 동안에도).
        토큰은 공평하지 않다. 늦게 뜬 빌드는 앞 빌드의 띄울 일이 떨어질 때까지 하나씩만 돈다(ninja 1.13.2 로 잰 결과).
        그래도 띄울 일이 있는 한 토큰은 놀지 않아, 모두 끝나는 시각은 코어를 고정으로 나눌 때보다 이르다.
        부하 상한 `-l` 은 쓰지 않는다. Windows 의 ninja 부하는 우선순위를 가리지 않는 CPU 사용률이라 idle 우선순위 일이 코어를 채우면 빌드가 일을 하나씩만 띄운다.
        shortcut: Windows 만이다. Linux 는 fifo 방식이라 따로 만들어야 한다, 묶음 검증을 Linux 호스트에서 돌릴 때 더한다.
        """
        if not is_windows_host():
            return {}
        name = f"sw-preflight-{os.getpid()}"
        with self._build_lock:
            if not self._has_build_tokens and not self.options.dry_run:
                create_named_semaphore(name, os.cpu_count() or 1)
                self._has_build_tokens = True
        return {"MAKEFLAGS": f"--jobserver-auth={name}"}

    def build_chains(self, *list_chain: Sequence[str]) -> None:
        """
        프리셋 사슬들을 겹쳐 짓고 프리셋마다 바뀐 소스를 묶음 밖에서도 본다(`compile_separate_sources`). 사슬 안은 차례대로다(뒤 프리셋이 앞 프리셋의 산출물을 쓴다).
        하나가 져도 나머지는 끝까지 짓고, 진 까닭을 모아 `StageFailedError` 로 낸다. 묶음 밖 컴파일이 져도 그 프리셋의 산출물은 있으므로 사슬을 잇는다.
        """
        def build_chain(list_preset: Sequence[str]) -> str:
            list_reason: list[str] = []
            for preset in list_preset:
                try:
                    self.build(preset)
                except StageFailedError as failed:
                    list_reason.append(str(failed))
                    break
                try:
                    self.compile_separate_sources(preset)
                except StageFailedError as failed:
                    list_reason.append(str(failed))
            return " · ".join(list_reason)

        if reasons := [reason for reason in self.run_together(build_chain, list_chain, len(list_chain)) if reason]:
            raise StageFailedError(" · ".join(reasons))

    def run_together(self, work: Callable[[_Item], _Result], list_item: Sequence[_Item], job_count: int) -> list[_Result]:
        """
        @p list_item 의 것마다 @p work 를 @p job_count 개까지 겹쳐 돌고 결과를 적은 차례로 돌려준다. 줄 머리 · 시한은 부른 스레드의 것이고, 적은 실패 수도 부른 스레드에 더한다.
        --dry-run 은 차례로 찍는다.
        """
        scope, limit, recorded = self.stage_scope, self.time_limit, self.recorded_count

        def run_one(item: _Item) -> tuple[_Result, int]:
            self.enter_stage(*scope)
            self.use_time_limit(limit)
            return work(item), self.recorded_count

        with ThreadPoolExecutor(max_workers=1 if self.options.dry_run else job_count) as executor:
            list_result = list(executor.map(run_one, list_item))
        self._local.recorded = recorded + sum(count for _, count in list_result)
        return [result for result, _ in list_result]

    def build(self, preset: str) -> None:
        """구성 → 빌드. 겹쳐 도는 빌드와 코어를 나눈다(`_share_build_tokens`). 바뀐 소스를 유니티 묶음 밖에서 보는 일은 `compile_separate_sources` 다."""
        self.announce(f"{preset} build")
        configure_log = f"build/{preset}/Testing/Logs/verify.configure.log"
        configure = ["cmake", "--preset", preset]
        # 재압축이 바깥 프로세스(백신 검사)에 막혀 지면 — 이 문구일 때만 한 번 더 구성한다. 구성 시작이 기록을 제자리에 돌린다(cmake/Modules/Build/NinjaBuildLogs.cmake).
        if self.run(configure, configure_log) != 0 and not (
                any(NINJA_DENIED_TEXT in line for line in read_lines(self.root / configure_log)) and self.run(configure, configure_log) == 0):
            self.record_failure(f"{preset} configure", "Build", "구성이 졌다", log=configure_log, rerun=" ".join(configure))
            raise StageFailedError(f"{preset} configure")
        self._run_compile(f"{preset} build", ["cmake", "--build", "--preset", preset, "--", "-k", "0"], f"build/{preset}/Testing/Logs/verify.build.log")
        self.built_presets.add(preset)

    def compile_separate_sources(self, preset: str) -> None:
        """
        build 단계가 마지막으로 통과한 커밋 뒤 바뀐 소스를 유니티 묶음 밖에서 하나씩 컴파일해 본다 — 묶음이 가리는 빠진 include 가 여기서 멈춘다(`separate_compile.py`).
        PCH · 생성 헤더를 쓰므로 @p preset 을 지은 뒤에 부른다.
        """
        count = self.write_separate_build(preset, self.find_scope_base(BUILD_RECORD))
        self.announce(f"{preset} 묶음 밖 컴파일 - 바뀐 소스 {'?' if count is None else count} 개")
        if count != 0:
            ninja = "ninja" if self.options.dry_run else load_toolchain_config()[KEY_NINJA_PATH]
            self._run_compile(f"{preset} 묶음 밖 컴파일", [ninja, "-C", f"build/{preset}", "-f", SEPARATE_BUILD_FILE, "-k", "0"], f"build/{preset}/Testing/Logs/verify.separate.log")

    def write_separate_build(self, preset: str, base: str) -> int | None:
        """`separate_compile.write_separate_build` — 볼 소스 수. --dry-run 은 쓰지 않고 None(모른다)이다. 테스트는 이것만 갈아 끼운다."""
        return None if self.options.dry_run else write_separate_build(self.root, preset, base)

    def _run_compile(self, title: str, command: Sequence[str], log: str) -> None:
        """ninja 빌드 하나 — 코어 토큰을 나눠 쓰고, 컴파일러의 경고 · 오류를 문제 줄로 낸다. 지면 `StageFailedError`."""
        def read_line(line: str) -> None:
            if match := NINJA_STEP_LINE.match(line):
                self.write_progress(int(match[1]), int(match[2]), title)

        code = self.run(command, log, on_line=read_line, extra_environment=self._share_build_tokens())
        list_problem = [] if self.options.dry_run else read_log_problems(self.root / log)
        self.write_problems(problem for problem in list_problem if problem.severity == Severity.WARNING)   # 진 빌드의 것도 — 다음 실행은 컴파일된 TU 를 다시 컴파일하지 않아 그 경고가 여기에만 나온다
        if code != 0:
            list_error = [problem for problem in list_problem if problem.severity == Severity.ERROR]
            first = list_error[0].format() if list_error else next((line for line in read_lines(self.root / log) if "FAILED" in line), "빌드가 졌다")
            self.record_failures([VerifyFailure(self.stage_scope[0], title, "Build", first, log=log, rerun=" ".join(command))], list_error)
            raise StageFailedError(title)

    def run_tests(self, preset: str, name: str, *filters: str, exclude: Sequence[str] = (), skip_scenarios: Sequence[str] = (),
                  on_passed: Callable[[str], None] | None = None, hides_windows: bool = False) -> bool:
        """
        ctest 를 돌리고 이력에 쌓는다(진 실행도 — 흔들림 · p95 추세는 여러 묶음을 모아야 보인다, verify-history report). 갈래도 부르므로 여기서 끝내지 않는다.
        @p exclude 는 격리 표와 함께 `-E` 로 뺄 ctest 이름이다(ctest 는 `-E` 를 하나만 받는다).
        @p skip_scenarios 는 체인 안에서 뺄 단계다. 파일(`SKIP_SCENARIOS_FILE`)에 적어 환경 변수 SW_SCENARIO_SKIP_FILE 로 App 에 건다.
        @p on_passed 는 통과한 항목의 이름을 그 줄이 온 때 받는다.
        @p hides_windows 면 창을 보이는 검증에서도 이 실행의 창은 숨긴다.
        """
        log = f"Testing/Logs/verify.ctest.{name}.log"
        folder = f"build/{preset}"
        marker = f"{folder}/{log}.start"   # 이번 실행이 쓴 로그 · 보고를 가르는 시각 표지 — 앞에 시작한 보고는 손 실행이라 sha 없이 manual 로 들어간다(흔들림 판정은 verify 만 본다)
        skip_file = self.root / folder / SKIP_SCENARIOS_FILE
        extra_environment = {**({SKIP_SCENARIOS_VARIABLE: str(skip_file)} if skip_scenarios else {}), **({SHOW_WINDOWS_VARIABLE: "0"} if hides_windows else {})}
        self.announce(f"{preset} ctest {name}")
        if not self.options.dry_run:
            (self.root / marker).parent.mkdir(parents=True, exist_ok=True)
            (self.root / marker).touch()
            skip_file.unlink(missing_ok=True)   # 앞 실행의 표를 남기지 않는다 — 환경 변수를 걸지 않은 손 실행은 어차피 읽지 않는다
            if skip_scenarios:
                skip_file.parent.mkdir(parents=True, exist_ok=True)
                skip_file.write_text("".join(f"{scenario}\n" for scenario in skip_scenarios), encoding="utf-8")
        exclude_regex = "|".join(regex for regex in (self.quarantine_exclude, make_ctest_name_regex(exclude)) if regex)
        exclude_option = ["-E", exclude_regex] if exclude_regex else []
        before = self.recorded_count
        set_seen: set[Path] = set()
        started_at = time.monotonic()

        def read_line(line: str) -> None:
            """진 ctest 항목 줄이 오면 곧바로 — 그 항목과 그 사이 진 시나리오 보고를 실패 요약에 적는다(gpu-release 는 한 시간 넘게 돈다)."""
            match = CTEST_DONE_LINE.match(line)
            if match is None:
                return
            done, total = int(match.group(1)), int(match.group(2))
            remaining = format_remaining(done, total, time.monotonic() - started_at)
            self.write_progress(done, total, f"{preset} ctest {name}{f' · 남은 {remaining}' if remaining else ''}")
            if not is_failed_ctest_type(match.group(4), bool(skip_scenarios)):
                if on_passed is not None:
                    on_passed(match.group(3))
                return
            test, category = match.group(3), match.group(4).strip()
            item_log = f"{folder}/Testing/Logs/{test}.log"
            report = self.root / folder / "Testing/Reports" / f"{test}.json"   # 크래시면 앞 실행의 것이 남아 있다 — 표지 뒤에 쓴 것만 읽는다
            is_fresh = report.is_file() and report.stat().st_mtime >= (self.root / marker).stat().st_mtime
            reason = " · ".join([f"ctest {category}", *(list_failed_cases(report) if is_fresh else ())])
            self.record_failures([*self._read_failed_reports(folder, marker, set_seen),
                                  VerifyFailure(self.stage_scope[0], test, category, reason, log=item_log if (self.root / item_log).is_file() else f"{folder}/{log}",
                                                rerun=f'ctest --test-dir {folder} -R "^{re.escape(test)}$" --output-on-failure')])

        code = self.run(["ctest", f"-j{self.count_ctest_jobs(preset)}", "--output-on-failure", *exclude_option, *filters], log, folder=folder, on_line=read_line,
                        extra_environment=extra_environment)
        self.write_line(f"{preset} ctest {name} exit={code}")
        self.show_matches(f"{folder}/{log}", r"tests passed|tests failed|\*\*\*Failed|Timeout|Not Run", MAX_SHOWN_LINES)
        if code != 0:
            started = (self.root / marker).stat().st_mtime
            list_log = [self.root / folder / log, *(path for path in (self.root / folder / "Testing/Logs").glob("Scenario.*.log") if path.stat().st_mtime > started)]
            for line in collect_results(list_log):
                self.write_line(line)
            self.record_failures(self._read_failed_reports(folder, marker, set_seen))
            if self.recorded_count == before:   # 항목 줄을 못 읽은 실패(ctest 자체가 졌다)
                self.record_failure(f"{preset} ctest {name}", "ctest", f"exit={code}", log=f"{folder}/{log}")
            if out_of_memory := count_out_of_memory(list_log):
                self.write_line(f"{preset} ctest {name}: 메모리 부족 {out_of_memory} 줄 - 코드 결함이 아니라 겹친 일 탓일 수 있다(진 테스트만 혼자 다시 돌려 가른다)")
        ingest = ["verify-history", "ingest", f"{folder}/Bin/{DIR_AUTOMATION}", "--commit", self.sha, "--type", "verify", "--since", marker]
        if self.options.dry_run:
            self.write_line(f"[dry] {' '.join([*SCRIPTS, *ingest])}")
        elif self.run_script(ingest) != 0:
            self.write_problems([Problem(f"{preset} 테스트 이력을 쌓지 못했다")])
            return False
        return code == 0

    def _read_failed_reports(self, folder: str, marker: str, set_seen: set[Path]) -> list[VerifyFailure]:
        """표지 뒤에 쓰인 시나리오 보고 가운데 진 것(@p set_seen 에 든 것은 뺀다 — 적은 것을 더한다)."""
        root = self.root / folder / "Bin" / DIR_AUTOMATION
        try:
            started = (self.root / marker).stat().st_mtime
            list_path = [path for path in root.rglob("*.json") if path not in set_seen and path.stat().st_mtime >= started] if root.is_dir() else []
        except OSError:   # 도는 ctest 가 보고를 바꿔 쓰는 중 — 다음 줄 · 끝에서 다시 읽는다
            return []
        list_failure: list[VerifyFailure] = []
        for path in list_path:
            report = read_stage_report(path)
            if report is None:
                continue
            set_seen.add(path)
            if report[ReportKey.result] not in PASSED_RESULTS:
                list_failure.append(VerifyFailure.from_report(self.stage_scope[0], report))
        return list_failure

    def find_rerun_tests(self, record: str) -> tuple[str, ...]:
        """앞 실행이 @p record 칸에 남긴 진 이름(이어 돌 수 있을 때), 아니면 빈 것(일 전체를 돈다). 범위 기준은 그 칸이 속한 단계(`cpu.server` 는 cpu)의 통과 기록이다."""
        if self.options.full or self.options.dry_run:
            return ()
        resume = self.find_resume(record, self.find_scope_base(record.partition(".")[0]))
        return () if resume is None else resume[1]

    def record_failed_tests(self, record: str, list_failed: Sequence[str], list_passed_stage: Sequence[str] = ()) -> None:
        """
        진 테스트 이름을 @p record 칸에 이 커밋으로 적는다(비면 칸을 지운다). 다음 실행이 이 칸을 이어 돈다(`find_resume`). 진 이름을 적는 일
        (changed · server unit · gpu-release · linux)이 모두 이 기록 하나를 쓴다. @p list_passed_stage 는 통과가 유효한 체인 단계다(`verify_record.write_failed_tests`).
        """
        if self.options.dry_run:
            return
        if not self.run_record_command("verify-history", "failed", record, self.sha, *list_failed, *(["--passed-stages", *list_passed_stage] if list_passed_stage else [])):
            raise StageFailedError("진 테스트 기록")

    def record_failed_ctest(self, record: str, preset: str, name: str, passed: bool, list_planned: Sequence[str] | None = None, list_skipped_stage: Sequence[str] = ()) -> None:
        """
        `run_tests(preset, name)` 이 못 끝낸 ctest 이름(`list_pending_ctest`, @p list_planned 는 돈 범위)과 통과가 유효한 체인 단계를 `record_failed_tests` 로 적는다.
        통과가 유효한 단계는 이번 실행의 진 체인 보고(`stage_scope.read_failed_chain_stages`)가 참이라 한 것과, 앞선 통과가 덮어 이번에 체인에서 뺀 것(@p list_skipped_stage)이다.
        뺀 단계를 적지 않으면 진 체인을 잇는 실행이 범위 밖이던 단계까지 돈다. 뺐어도 돌아서(체인의 첫 단계) 진 단계는 적지 않는다.
        """
        if self.options.dry_run:
            return
        if passed:
            self.record_failed_tests(record, [])
            return
        log = self.root / f"build/{preset}/Testing/Logs/verify.ctest.{name}.log"
        map_stage = read_failed_chain_stages(self.root / f"build/{preset}/Bin" / DIR_AUTOMATION, log.with_name(f"{log.name}.start").stat().st_mtime)
        list_passed_stage = sorted({*(stage for stage in list_skipped_stage if stage not in map_stage), *(stage for stage, is_passed in map_stage.items() if is_passed)})
        self.record_failed_tests(record, list_pending_ctest(read_lines(log), list_planned), list_passed_stage)

    def read_stage_record(self, record: str) -> str:
        """통과 기록(build/Verify/stages.json)의 sha, 없으면 빈 글. 테스트는 이것만 갈아 끼운다."""
        return read_stages(get_main_working_tree(self.root)).get(record, "")

    def find_scope_base(self, *records: str, gates_push: bool = True) -> str:
        """바뀐 파일만 보는 갈래의 기준 커밋(`verify_record.find_scope_base`, 없으면 `PUSHED_BASE`) — 고른 까닭을 한 줄 찍는다. 테스트는 이것만 갈아 끼운다."""
        base, reason = find_scope_base(self.root, self.sha, records, PUSHED_BASE, gates_push)
        self.write_line(f"[범위] {reason}")
        return base

    def find_resume(self, record: str, scope_base: str) -> tuple[str, tuple[str, ...]] | None:
        """앞 실행이 @p record 칸에 남긴 (진 커밋, 진 이름)을 이어 돌 수 있으면 그것(`verify_record.find_resume_point`). 테스트는 이것만 갈아 끼운다."""
        return find_resume_point(self.root, self.sha, record, scope_base)

    def prepare_pinned_tree(self, preset: str) -> Path:
        """
        이 실행의 커밋에 고정한 소스 트리(`pinned_tree.prepare_pinned_tree`). Content(에셋 1.4 GB)는 @p preset 의 컴파일이 포함 폴더로 읽는 곳만 풀고,
        빌드 폴더(`build/<preset>`)의 포함 폴더 · 강제 포함은 사본을 둔다. 테스트는 이것만 갈아 끼운다.
        """
        list_input = list_compile_inputs(self.root, preset)
        list_kept = [f"/{folder}/" for folder in list_input if folder.startswith(f"{CONTENT_FOLDER}/")]
        list_copy = [path for path in list_input if path.startswith(f"{DIR_BUILD}/{preset}/")]
        return prepare_pinned_tree(self.root, self.sha, ["/*", f"!/{CONTENT_FOLDER}/", *list_kept], list_copy)

    def find_head_drift(self, record: str) -> str:
        """메인 작업 폴더의 HEAD 가 이 실행의 커밋에서 옮겨 가 @p record 단계의 입력이 바뀐 까닭, 그대로면 빈 글(`pinned_tree.find_head_drift`). 테스트는 이것만 갈아 끼운다."""
        return find_head_drift(self.root, record, self.sha)

    def list_resume_commits(self, stage: str) -> frozenset[str]:
        """@p stage 의 칸들이 이어 돌 진 커밋들 — 이 커밋에서 통과한 하위 일은 다시 돌지 않는다. 테스트는 이것만 갈아 끼운다."""
        if self.options.full or self.options.dry_run:
            return frozenset()
        return frozenset(sha for sha, _ in list_resume_records(self.root, self.sha, stage, self.find_scope_base(stage)).values())

    def plan_gpu_release(self, preset: str, base: str | None, list_pending: Sequence[str] = ()) -> GpuPlan:
        """gpu-release 가 돌 항목(`stage_scope.read_gpu_plan`, @p base 가 None 이면 전체). 테스트는 이것만 갈아 끼운다."""
        return read_gpu_plan(self.root, preset, self.sha, base, list_pending)

    def count_ctest_jobs(self, preset: str) -> int:
        """ctest -j: Verify.json 의 슬롯 수 안에서 지금 남은 커밋 메모리에 들어가는 만큼. --dry-run 은 슬롯 수 그대로 찍는다. 테스트는 이것만 갈아 끼운다."""
        return self.options.ctest_jobs if self.options.dry_run else count_memory_jobs(preset, self.options.ctest_jobs, self.root)
