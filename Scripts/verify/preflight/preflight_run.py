"""
Scripts/verify/preflight/preflight_run.py

묶음 검증의 실행기 — 차례 · 겹침 · 통과 기록 · 실패 처리만 안다. 무엇을 도는지는 `preflight_stages.py` 의 단계 클래스가 적는다(언리얼 BuildGraph 의 노드,
Buildkite 의 step 과 같은 자리).

- `StageContext` : 명령 하나를 돌리는 자리(`--dry-run` 은 찍기만) — 빌드 · ctest · 로그 요약처럼 단계가 함께 쓰는 모양.
- `Stage` · `BackgroundStage` · `Job` · `Prerequisite` : 단계의 형식. 단계 하나 = 클래스 하나, 차례는 파일에 적은 차례다.
- `PreflightRun` : 단계를 차례로 돌고, 갈래를 겹치고 합류하고, 뒤쪽 단계를 떼어 띄우고, 통과 · 시간을 적고, 지면 끝 줄을 찍고 멈춘다.
"""

from __future__ import annotations

import abc
import contextlib
import math
import os
import re
import sys
import threading
import time
import traceback
from concurrent.futures import Future, ThreadPoolExecutor
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Callable, Iterable, Iterator, Mapping, Sequence

from common.automation_report_keys import ReportKey
from common.script_command import find_command
from common.exit_code import ExitCode
from common.git import get_main_working_tree, run_git_or_raise
from common.log_lines import find_result_lines, is_passed_result, read_last_result_line
from common.project_constants import DIR_AUTOMATION, PUSHED_BASE
from common.run_process import CancellationToken, run_process, spawn_process
from common.stage_report import PASSED_RESULTS, read_stage_report
from common.time_limits import read_script_time_limit
from verify.preflight.gpu_scope import GpuPlan, read_gpu_plan
from verify.preflight.load_scope import LoadPlan, read_load_plan
from verify.preflight.history_store import DEFAULT_DATABASE, compute_stage_p50, make_ctest_name_regex, open_database
from verify.preflight.verify_record import (FAILURES_TABLE, VerifyFailure, append_failures, find_scope_base, format_duration, format_progress_line, format_remaining, make_one_line,
                                  find_resume_point, list_resume_records, read_failures, read_stages, reset_failures)
from common.verify_config import OUT_OF_MEMORY_PATTERN, count_memory_jobs

SCRIPTS = ("py", "-3", "-m", "Scripts")
NINJA_DENIED_TEXT = "failed recompaction: Permission denied"
PER_BACKEND_FAILURE = re.compile(r"per-backend failure: .*")
# ctest 의 끝난 항목 줄 `  3/183 Test  #14: UnitTests.Editor .....***Failed   13.02 sec` — 통과는 `   Passed`, 진 것은 `***<종류>`(Failed · Timeout · Exception: … · Not Run)
CTEST_DONE_LINE = re.compile(r"^\s*(\d+)/(\d+) Test\s+#\d+: (\S+) [ .]*(?:\*\*\*(.+?)|Passed)\s+([\d.]+) sec\s*$")
MAX_SHOWN_LINES = 30
MAX_RESULT_LINES = 40
CTEST_FAILED_HEADER = "The following tests FAILED:"
CTEST_FAILED_LINE = re.compile(r"^\s*\d+\s+-\s+(\S+)\s+\(")
# 체인에서 뺄 단계 표(빌드 폴더 기준)와 App 이 읽는 환경 변수(`kScenarioSkipFileVariable`, AutomationScenarioChain.h 와 같은 철자)
SKIP_SCENARIOS_FILE = Path("Testing") / "verify.skip_scenarios.txt"
SKIP_SCENARIOS_VARIABLE = "SW_SCENARIO_SKIP_FILE"


class StageFailedError(Exception):
    """단계가 졌다 — 글은 끝 줄의 괄호 안 까닭이다."""


class RunStop(Exception):
    """검증을 멈춘다 — 글은 찍을 끝 줄이다."""


def make_windows_failure(reason: str, sha: str) -> str:
    return f"WINDOWS_FAILED ({reason}) - Linux 를 돌리지 않는다 sha={sha}"


def list_tree_changes(root: Path) -> list[str]:
    """추적 파일의 고친 것 · 무시되지 않은 새 파일 — 있으면 sha 가 아닌 트리를 검증하는 것이다."""
    return run_git_or_raise(["status", "--porcelain", "--untracked-files=normal"], cwd=root).splitlines()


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
    """ctest 로그의 끝난 항목 → 걸린 초. 되풀이(`--repeat`)한 항목은 마지막 것."""
    return {match.group(3): float(match.group(5)) for line in list_line if (match := CTEST_DONE_LINE.match(line))}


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
    full: bool = False     # --full: 앞 실행의 진 기록을 잇지 않고 gpu-release 도 바뀐 것만 대신 Release ctest 전부를 돈다


class StageContext:
    """
    명령을 돌리고 로그에서 볼 줄을 찍는다. 갈래(스레드)도 부르므로 상태는 스레드마다 둔다 — 줄 머리(`단계 n/전체 이름`), 실패 요약에 적을 단계, 그 스레드가 적은 실패 수.
    """

    def __init__(self, root: Path, sha: str, options: PreflightParams, quarantine_exclude: str) -> None:
        self.root = root
        self.sha = sha
        self.options = options
        self.quarantine_exclude = quarantine_exclude
        self._local = threading.local()
        self._build_lock = threading.Lock()
        self._running_builds = 0
        # 기록 이름 → (단계 시간 표 · 끝 줄에 붙일 한 칸, 단계 시간을 쌓을 이름). 범위로 돈 gpu-release 는 제 이름으로 쌓아 전체 실행의 p50 을 흐리지 않는다.
        self.stage_notes: dict[str, tuple[str, str]] = {}
        # --from 이 건너뛰었고 기록이 이 커밋을 덮지 못한 앞 단계 기록 이름(실행기가 고를 때 채운다). 그 단계가 짓는 것을 뒤 단계가 직접 짓는다.
        self.skipped_records: list[str] = []
        # 단계가 제 차례 앞에서 따로 돌려 이미 통과시킨 ctest 항목(구운 팩 — `preflight_stages.CookedPacks`). 같은 실행의 gpu-release 가 다시 돌지 않는다.
        self.passed_tests: list[str] = []
        # 실패 요약(build/Verify/failures.*)에 적는가. 떼어 낸 단계(`BackgroundStage.run_detached`)는 끈다 — 결과는 제 로그 끝 줄에만 남고 요약에 섞이면 push 를 막지 않는 단계가 묶음의 실패로 읽힌다.
        self.writes_failure_summary = True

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
        return run_process([program, *command[1:]], cwd=cwd, capture=False, log=log, environment=environment, on_line=on_line, cancellation=cancellation).return_code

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
        spawn_process(command, cwd=self.root, detached=True)

    def write_line(self, text: str) -> None:
        sys.stdout.write(format_progress_line(self.stage_scope[1], text) + "\n")   # 줄 하나를 한 번에 — 갈래끼리 줄 중간에서 섞이지 않게
        sys.stdout.flush()

    def announce(self, title: str) -> None:
        self.write_line(f"== {title}")

    def record_failure(self, item: str, kind: str, reason: str, *, log: str = "", backend: str = "", dump: str = "", rerun: str = "") -> None:
        self.record_failures([VerifyFailure(self.stage_scope[0], item, kind, reason, backend, log, dump, rerun=rerun)])

    def record_failures(self, list_failure: Sequence[VerifyFailure]) -> None:
        """실패 요약(build/Verify/failures.*)에 곧바로 덧붙이고 한 줄씩 찍는다. 다시 돌릴 명령이 빈 줄은 단계 재실행 명령을 적는다. --dry-run 은 적지 않고, 떼어 낸 단계는 찍기만 한다."""
        if self.options.dry_run or not list_failure:
            return
        list_failure = [failure if failure.rerun else replace(failure,rerun=self.stage_scope[2]) for failure in list_failure]
        if self.writes_failure_summary:
            append_failures(self.root, list_failure)
            self._local.recorded = self.recorded_count + len(list_failure)
        for failure in list_failure:
            self.write_line(f"실패: {failure.item}{f' [{failure.backend}]' if failure.backend else ''} {failure.kind} - {make_one_line(failure.reason)}"
                            f"{f' · 다시: {failure.rerun}' if failure.rerun else ''}")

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
        added = {**({"PYTHONUTF8": "1"} if utf8 else {}), **(extra_environment or {})}
        cancellation = CancellationToken()
        timer = threading.Timer(max(0.0, limit.deadline - time.monotonic()), cancellation.cancel)
        timer.daemon = True
        timer.start()
        try:
            code = self.spawn(command, cwd / log, cwd, {**os.environ, **added} if added else None, on_line, cancellation)
        finally:
            timer.cancel()
        if not cancellation.is_cancelled:
            return code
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
            entry = find_command(arguments[0])
            if entry is None:
                raise StageFailedError(f"없는 명령 {arguments[0]}")
            return entry.run(list(arguments[1:]))
        except SystemExit as stopped:
            if isinstance(stopped.code, int) or stopped.code is None:
                return stopped.code or 0
            self.write_line(str(stopped.code))
            return ExitCode.FAILURE

    def show_tail(self, log: str, count: int) -> None:
        for line in ([] if self.options.dry_run else read_lines(self.root / log)[-count:]):
            self.write_line(line)

    def show_result_line(self, log: str) -> None:
        """로그의 마지막 끝 줄(`common.log_lines`). 없으면 그렇다고 찍는다(끝 줄 없이 끝난 실행은 통과가 아니다)."""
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
        if code != 0:
            last = next((line for line in reversed(read_lines(self.root / log)) if line.strip()), "")
            self.record_failure(title, "Exit", f"exit={code}{f' · {last}' if last else ''}", log=log, rerun=" ".join(command))
        return code

    @contextlib.contextmanager
    def _count_build(self) -> Iterator[None]:
        """`build` 안에 있는 빌드를 센다(갈래 스레드끼리)."""
        with self._build_lock:
            self._running_builds += 1
        try:
            yield
        finally:
            with self._build_lock:
                self._running_builds -= 1

    def build(self, preset: str) -> None:
        """구성 → 빌드. 겹쳐 도는 빌드가 있으면 `-j` 를 나눠 받는다(`_build_counted`)."""
        with self._count_build():
            self._build_counted(preset)

    def _build_counted(self, preset: str) -> None:
        """
        `cmake --build` 를 띄울 때 함께 도는 빌드 수로 논리 코어를 나눠 `-j` 를 준다(혼자면 ninja 기본값).
        부하 상한 `-l` 은 쓰지 않는다. Windows 의 ninja 부하는 우선순위를 가리지 않는 CPU 사용률이라(ninja 1.12.1 util.cc GetLoadAverage), build 단계 중에 뜨는
        idle 우선순위 tidy 가 남는 코어를 채우면 빌드가 일을 하나씩만 띄운다.
        shortcut: -j 는 띄울 때 정해진다. 먼저 끝난 갈래의 코어는 다음에 띄우는 빌드부터 쓰고, 구성이 다른 갈래의 시작보다 먼저 끝나면 몫이 크게 잡힌다.
        jobserver 를 받는 ninja(1.13)로 올리면 토큰 나눔으로 바꾼다.
        """
        logs = f"build/{preset}/Testing/Logs"
        configure = ["cmake", "--preset", preset]
        self.announce(f"{preset} build")
        # 재압축이 바깥 프로세스(백신 검사)에 막혀 지면 — 이 문구일 때만 한 번 더 구성한다. 구성 시작이 기록을 제자리에 돌린다(cmake/Modules/Build/NinjaBuildLogs.cmake).
        if self.run(configure, f"{logs}/verify.configure.log") != 0 and not (
                any(NINJA_DENIED_TEXT in line for line in read_lines(self.root / logs / "verify.configure.log")) and self.run(configure, f"{logs}/verify.configure.log") == 0):
            self.record_failure(f"{preset} configure", "Build", "구성이 졌다", log=f"{logs}/verify.configure.log", rerun=" ".join(configure))
            raise StageFailedError(f"{preset} configure")
        with self._build_lock:
            running = self._running_builds
        share = ["-j", str(math.ceil((os.cpu_count() or 1) / running))] if running > 1 else []
        build = ["cmake", "--build", "--preset", preset, "--", "-k", "0", *share]
        if self.run(build, f"{logs}/verify.build.log") != 0:
            self.show_matches(f"{logs}/verify.build.log", "error|FAILED", MAX_SHOWN_LINES)
            first = next((line for line in read_lines(self.root / logs / "verify.build.log") if re.search("error|FAILED", line)), "빌드가 졌다")
            self.record_failure(f"{preset} build", "Build", first, log=f"{logs}/verify.build.log", rerun=" ".join(build))
            raise StageFailedError(f"{preset} build")
        if not self.options.dry_run:
            self.write_line(f"build warnings: {sum('warning:' in line for line in read_lines(self.root / logs / 'verify.build.log'))}")

    def run_tests(self, preset: str, name: str, *filters: str, exclude: Sequence[str] = (), skip_scenarios: Sequence[str] = ()) -> bool:
        """
        ctest 를 돌리고 이력에 쌓는다(진 실행도 — 흔들림 · p95 추세는 여러 묶음을 모아야 보인다, verify-history report). 갈래도 부르므로 여기서 끝내지 않는다.
        @p exclude 는 격리 표와 함께 `-E` 로 뺄 ctest 이름이다(ctest 는 `-E` 를 하나만 받는다).
        @p skip_scenarios 는 체인 안에서 뺄 단계다. 파일(`SKIP_SCENARIOS_FILE`)에 적어 환경 변수 SW_SCENARIO_SKIP_FILE 로 App 에 건다.
        """
        log = f"Testing/Logs/verify.ctest.{name}.log"
        folder = f"build/{preset}"
        marker = f"{folder}/{log}.start"   # 이번 실행이 쓴 로그 · 보고를 가르는 시각 표지 — 앞에 시작한 보고는 손 실행이라 sha 없이 manual 로 들어간다(흔들림 판정은 verify 만 본다)
        skip_file = self.root / folder / SKIP_SCENARIOS_FILE
        extra_environment = {SKIP_SCENARIOS_VARIABLE: str(skip_file)} if skip_scenarios else None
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
            if match is None or match.group(4) is None:
                return
            done, total, test, kind = int(match.group(1)), int(match.group(2)), match.group(3), match.group(4).strip()
            remaining = format_remaining(done, total, time.monotonic() - started_at)
            self.write_line(f"{preset} ctest {done}/{total} 졌다 {test} ({kind}){f' · 남은 {remaining}' if remaining else ''}")
            item_log = f"{folder}/Testing/Logs/{test}.log"
            self.record_failures([*self._read_failed_reports(folder, marker, set_seen),
                                  VerifyFailure(self.stage_scope[0], test, kind, f"ctest {kind}", log=item_log if (self.root / item_log).is_file() else f"{folder}/{log}",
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
        ingest = ["verify-history", "ingest", f"{folder}/Bin/{DIR_AUTOMATION}", "--commit", self.sha, "--kind", "verify", "--since", marker]
        if self.options.dry_run:
            self.write_line(f"[dry] {' '.join([*SCRIPTS, *ingest])}")
        elif self.run_script(ingest) != 0:
            self.write_line(f"{preset} test history ingest 실패")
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

    def record_failed_tests(self, record: str, list_failed: Sequence[str]) -> None:
        """
        진 테스트 이름을 @p record 칸에 이 커밋으로 적는다(비면 칸을 지운다). 다음 실행이 이 칸을 이어 돈다(`find_resume`). 진 이름을 적는 일
        (changed · server unit · gpu-release · linux)이 모두 이 기록 하나를 쓴다.
        """
        if self.options.dry_run:
            return
        if not self.run_record_command("verify-history", "failed", record, self.sha, *list_failed):
            raise StageFailedError("진 테스트 기록")

    def record_failed_ctest(self, record: str, preset: str, name: str, passed: bool) -> None:
        """`run_tests(preset, name)` 의 끝 요약에서 진 ctest 이름을 읽어 `record_failed_tests` 로 적는다."""
        if not self.options.dry_run:
            self.record_failed_tests(record, [] if passed else list_failed_ctest(read_lines(self.root / f"build/{preset}/Testing/Logs/verify.ctest.{name}.log")))

    def read_stage_record(self, record: str) -> str:
        """통과 기록(build/Verify/stages.json)의 sha, 없으면 빈 글. 테스트는 이것만 갈아 끼운다."""
        return read_stages(get_main_working_tree(self.root)).get(record, "")

    def find_scope_base(self, *records: str) -> str:
        """바뀐 파일만 보는 갈래의 기준 커밋(`verify_record.find_scope_base`, 없으면 `PUSHED_BASE`) — 고른 까닭을 한 줄 찍는다. 테스트는 이것만 갈아 끼운다."""
        base, reason = find_scope_base(self.root, self.sha, records, PUSHED_BASE)
        self.write_line(f"[범위] {reason}")
        return base

    def find_resume(self, record: str, scope_base: str) -> tuple[str, tuple[str, ...]] | None:
        """앞 실행이 @p record 칸에 남긴 (진 커밋, 진 이름)을 이어 돌 수 있으면 그것(`verify_record.find_resume_point`). 테스트는 이것만 갈아 끼운다."""
        return find_resume_point(self.root, self.sha, record, scope_base)

    def list_resume_commits(self, stage: str) -> frozenset[str]:
        """@p stage 의 칸들이 이어 돌 진 커밋들 — 이 커밋에서 통과한 하위 일은 다시 돌지 않는다. 테스트는 이것만 갈아 끼운다."""
        if self.options.full or self.options.dry_run:
            return frozenset()
        return frozenset(sha for sha, _ in list_resume_records(self.root, self.sha, stage, self.find_scope_base(stage)).values())

    def plan_gpu_release(self, preset: str, base: str | None, list_pending: Sequence[str] = ()) -> GpuPlan:
        """gpu-release 가 돌 항목(`gpu_scope.read_gpu_plan`, @p base 가 None 이면 전체). 테스트는 이것만 갈아 끼운다."""
        return read_gpu_plan(self.root, preset, self.sha, base, list_pending)

    def plan_load(self, preset: str, name: str, base: str | None, seconds: float) -> LoadPlan:
        """load 가 @p seconds 안에 돌 부하 항목(`load_scope.read_load_plan`). 항목마다 걸린 초는 지난 `run_tests(preset, name)` 의 로그에서 읽는다. 테스트는 이것만 갈아 끼운다."""
        map_seconds = read_ctest_seconds(read_lines(self.root / f"build/{preset}/Testing/Logs/verify.ctest.{name}.log"))
        return read_load_plan(self.root, preset, self.sha, base, seconds, map_seconds)

    def count_ctest_jobs(self, preset: str) -> int:
        """ctest -j: Verify.json 의 슬롯 수 안에서 지금 남은 커밋 메모리에 들어가는 만큼. --dry-run 은 슬롯 수 그대로 찍는다. 테스트는 이것만 갈아 끼운다."""
        return self.options.ctest_jobs if self.options.dry_run else count_memory_jobs(preset, self.options.ctest_jobs, self.root)


class Prerequisite(abc.ABC):
    """단계가 도는 데 있어야 하는 것 — 이것을 만드는 단계를 건너뛰면 실행기가 뒤 단계에 필요한 것만 다시 마련한다."""

    record: str | None = None   # 단계 차례(`Stage.steps`)에서 따로 적는 하위 통과 기록(`<단계 기록>.<이것>`). 없으면 단계 기록만 따른다

    @abc.abstractmethod
    def prepare(self, shell: StageContext) -> None:
        """마련한다 — 지면 `StageFailedError`."""


class Job(abc.ABC):
    """한 단계 안에서 겹쳐 도는 갈래."""

    name: str
    record: str | None = None                 # Prerequisite.record 와 같다
    provides: tuple[Prerequisite, ...] = ()   # 통과하면 함께 마련된 것 — 뒤 단계의 입력이 된다(배포 빌드 갈래가 사이에 짓는 서버 개발 빌드)

    @abc.abstractmethod
    def run(self, shell: StageContext) -> bool:
        """통과했나."""


class Stage(abc.ABC):
    """단계 하나. 앞 단계는 파일에서 위에 적은 클래스다."""

    name: str
    last_start: str                                 # `--from` 이 이 이름까지면 돈다(제 이름이면 `--from` 으로 고를 수 있는 단계)
    record: str | None = None                       # 통과 기록 · 단계 시간의 이름(없으면 적지 않는다)
    blocks_push: bool = True                        # 거짓이면 WINDOWS_OK 뒤에 돌고, 져도 다음 단계를 돈다(끝에서 진다)
    time_limit: str | None                          # 단계와 그 갈래가 띄우는 자식의 시한 칸(TimeLimits.json `_scripts`). None 은 자식을 띄우지 않는 단계뿐이다(`StageContext.run` 이 막는다)
    log: str = ""                                   # 진 단계의 로그(실패 요약에 적는다)
    inputs: tuple[Prerequisite, ...] = ()           # 앞 단계가 만든 것 가운데 있어야 하는 것. 만드는 앞 단계가 없으면 실행기가 시작에서 멈춘다
    steps: tuple[Prerequisite | Job, ...] = ()      # 차례 — 입력은 앞에서 마련하고 갈래는 뒤에서 띄운다(단계 끝에서 모두 합류). 여기 적은 것이 이 단계가 만드는 것이다
    standing_jobs: tuple[Job, ...] = ()             # 통과 기록으로 건너뛰는 단계여도 도는 갈래

    def run(self, shell: StageContext) -> None:
        """갈래를 띄운 뒤 앞에서 도는 일 — 지면 `StageFailedError`."""

    def list_products(self) -> list[Prerequisite]:
        """이 단계가 만드는 것(차례대로) — `steps` 의 입력과 갈래가 함께 마련하는 것(`Job.provides`). 이 단계를 건너뛰면 뒤 단계의 입력에 든 것만 실행기가 다시 마련한다."""
        return [item for step in self.steps for item in (step.provides if isinstance(step, Job) else (step,))]

    def make_failure(self, reason: str, sha: str) -> str:
        """졌을 때의 끝 줄."""
        return make_windows_failure(reason, sha)

    def make_rerun(self) -> str:
        """이 단계를 다시 돌리는 명령 — 실패 요약에서 더 좁은 명령(ctest -R · 시나리오 재현 줄)을 모르는 줄에 적는다."""
        return f"bash Scripts/verify/preflight/preflight.sh --from {self.last_start}{' --no-linux' if self.blocks_push else ''}"


class BackgroundStage(Stage):
    """
    입력이 마련되면 따로 된 프로세스로 떼어 띄우고 손을 떼는 단계. 합류하지 않으므로 끝 줄 · WINDOWS_OK · build/Verify/ok 어디에도 들지 않고, 이 실행이 끝나도 계속 돈다.
    결과는 그 프로세스가 제 로그 끝 줄과 단계 기록에만 남기고, 다음 실행이 시작에서 읽어 보고만 한다(사용자 결정 2026-11-30: tidy 를 기다리지 않는다).
    언리얼 Horde 의 정적 분석처럼 제출과 따로 도는 작업이다.
    """

    blocks_push = False
    title: str
    log: str
    lock: str            # 떼어 낸 프로세스가 끝날 때까지 쥔다 — 둘이 같은 로그 · 캐시 · 빌드 폴더에 쓰지 않게
    result_prefix: str   # 로그 끝에 덧붙이는 결과 줄의 머리

    def make_command(self, sha: str) -> list[str]:
        """떼어 띄울 명령 — `preflight <단계 이름> --sha <sha>`."""
        return ["py", "-3", "-m", "Scripts", "preflight", self.name, "--sha", sha]

    @abc.abstractmethod
    def run_body(self, shell: StageContext) -> tuple[int, str]:
        """떼어 낸 프로세스가 하는 일. (종료 코드, 결과 줄의 꼬리)를 돌려준다."""

    def run_detached(self, shell: StageContext) -> int:
        """떼어 낸 프로세스의 몸통 — 로그 끝에 결과 줄을 덧붙이고, 통과하면 기록을 이 커밋으로 옮기고, 단계 시간을 쌓는다."""
        started = time.monotonic()
        shell.use_time_limit(TimeLimit.start(self.time_limit))   # 실행기 밖에서 돌므로 여기서 잰다
        shell.writes_failure_summary = False   # 결과는 아래 끝 줄 · 기록에만 — 본 실행의 실패 요약에 섞지 않는다
        code, detail = self.run_body(shell)
        result = "passed" if code == 0 else "failed"
        path = shell.root / self.log
        path.parent.mkdir(parents=True, exist_ok=True)
        with open(path, "a", encoding="utf-8", newline="\n") as stream:
            stream.write(f"{self.result_prefix}{result.upper()} sha={shell.sha} {detail}\n")
        if code == 0:
            shell.run_record_command("verify-history", "pass", self.record, shell.sha)
        shell.run_record_command("verify-history", "stage", self.record, "--commit", shell.sha, "--result", result, "--seconds", str(int(time.monotonic() - started)))
        return code

    def read_last_result(self, root: Path) -> str:
        """앞 실행이 남긴 마지막 결과 줄(없으면 빈 글)."""
        return next((line for line in reversed(read_lines(root / self.log)) if line.startswith(self.result_prefix)), "")


class PreflightRun:
    def __init__(self, shell: StageContext, stages: Sequence[Stage]) -> None:
        self.shell = shell
        self.stages = stages
        self._start_names = list_start_names(stages)
        self._selected: list[Stage] = []
        self._executor = ThreadPoolExecutor(max_workers=16)   # 갈래는 자식을 기다리기만 한다 — 한 번에 도는 갈래 수보다 많으면 된다
        self._jobs: list[tuple[Job, Future[bool]]] = []
        self._prepared: set[Prerequisite] = set()
        self._background: set[str] = set()   # 떼어 띄운 단계
        self._current: tuple[str, float] | None = None
        self._expected: dict[str, float] = {}   # 기록 이름 → 지난 통과 p50(초)
        self._times: list[tuple[str, str, float]] = []   # 끝의 단계 시간 표 — (기록 이름, 결과, 초)
        list_made: list[Prerequisite] = []
        for stage in stages:   # 시한 칸이 빠졌거나 입력을 만드는 앞 단계가 없으면 그 단계에 닿기 전에 시작에서 멈춘다(--dry-run 도)
            self._start_limit(stage)
            list_orphan = [type(item).__name__ for item in stage.inputs if item not in list_made]
            if list_orphan:   # 입력으로 적기만 하고 아무도 마련하지 않으면 말없이 옛 산출물로 돈다(구운 팩이 그랬다)
                raise ValueError(f"{stage.name} 단계의 입력 {' · '.join(list_orphan)} 을 만드는 앞 단계가 없다 - 그 단계의 steps(갈래면 provides)에 적는다")
            list_made += stage.list_products()

    @property
    def _dry(self) -> bool:
        return self.shell.options.dry_run

    def run(self) -> int:
        if not self._dry:
            reset_failures(self.shell.root)
            with contextlib.closing(open_database(self.shell.root / DEFAULT_DATABASE)) as connection:
                self._expected = compute_stage_p50(connection)
        try:
            self._select()
            for stage in self.stages:
                if stage.blocks_push:
                    self._run_stage(stage)
            self._write_ok()
            return self._run_after_push()
        except RunStop as stopped:
            if self._current is not None:
                self._record_time(self._current[0], "failed", self._current[1])
            if not self._dry and not read_failures(self.shell.root):   # 기록 쓰기처럼 단계 밖에서 멈췄다
                self.shell.record_failure("preflight", "Stop", str(stopped))
            self._write_final(str(stopped))
            return ExitCode.FAILURE
        finally:
            # 남은 갈래(배포 빌드 · 쿠킹 등 빌드 폴더에 쓰는 것)는 끝까지 기다린다. 두고 나가면 다음 실행과 같은 빌드 폴더를 다퉈 구성이
            # "failed recompaction: Permission denied" 로 진다(2026-11-17).
            self._executor.shutdown(wait=True)

    # --- 고르기

    @staticmethod
    def _is_after_push(stage: Stage) -> bool:
        """WINDOWS_OK 뒤에 차례로 도는 단계(--no-linux 가 뺀다). 떼어 띄우는 단계는 push 를 막지 않아도 --no-linux 에서 뜬다."""
        return not stage.blocks_push and not isinstance(stage, BackgroundStage)

    def _is_in_range(self, stage: Stage) -> bool:
        return self._start_names.index(self.shell.options.start) <= self._start_names.index(stage.last_start)

    def _select(self) -> None:
        """
        돌 단계 — 통과 기록이 이 sha 를 덮으면 건너뛰고 기록을 이 sha 로 옮긴다(같은 기록을 따르는 단계는 한 번만 묻는다).
        `--from` 이 건너뛴 앞 단계도 기록이 덮으면 옮긴다. 덮지 못하면 면제로 모아(`skipped_records`) 진 기록에 함께 적는다.
        """
        map_record: dict[str, bool] = {}
        for stage in self.stages:
            if self.shell.options.no_linux and self._is_after_push(stage):
                continue
            in_range = self._is_in_range(stage)
            record = stage.record
            if record is None and not in_range:
                continue
            if record is not None and record not in map_record:
                map_record[record] = not self.shell.run_record_command("verify-history", "skip", record, self.shell.sha)
                if not map_record[record]:
                    self._pass(record, "skipped", time.monotonic())
                elif not in_range:
                    self.shell.skipped_records.append(record)
                    self.shell.write_line(f"{stage.name}: --from 으로 건너뛴다 - 기록이 이 커밋을 덮지 않아 옮기지 않는다(진 기록에 면제로 적는다)")
            if in_range and (record is None or map_record[record]):
                self._selected.append(stage)

    # --- 단계

    def _start_limit(self, stage: Stage) -> None:
        """이 스레드의 시한을 @p stage 의 것으로 새로 잰다. 갈래는 띄울 때 이 시한을 물려받는다(`_start_job`)."""
        self.shell.use_time_limit(None if stage.time_limit is None else TimeLimit.start(stage.time_limit))

    def _run_stage(self, stage: Stage) -> None:
        self._enter(stage)
        self._start_limit(stage)
        try:
            if self._is_in_range(stage):
                for job in stage.standing_jobs:
                    self._start_job(job)
            if stage not in self._selected:
                for item in stage.list_products():
                    if item not in self._prepared and any(item in other.inputs for other in self._selected):
                        self._prepare_as_input(stage, item)
                self._join_jobs()
                return
            if stage.record is not None:
                self._current = (stage.record, time.monotonic())
            for step in stage.steps:
                record = f"{stage.record}.{step.record}" if stage.record and step.record else None
                if record is not None and self._is_step_covered(record):
                    for item in (step.provides if isinstance(step, Job) else (step,)):
                        self._add_prepared(item)
                    continue
                if isinstance(step, Job):
                    self._start_job(step, record)
                else:
                    self._prepare(step)
                    self._pass_step(record)
            stage.run(self.shell)
            self._join_jobs()
        except StageFailedError as failed:
            self._record_stage_failure(stage, str(failed))
            raise RunStop(stage.make_failure(str(failed), self.shell.sha)) from failed
        if self._current is not None:
            self._pass(self._current[0], "passed", self._current[1])

    def _enter(self, stage: Stage) -> None:
        """이 스레드의 줄 머리를 `단계 n/전체 이름` 으로(돌지 않고 입력만 마련하는 단계는 `-`) 하고, 도는 단계면 시작 줄에 지난 p50 을 적는다."""
        index = next((position for position, other in enumerate(self._selected, 1) if other is stage), None)
        self.shell.enter_stage(stage.name, f"단계 {index or '-'}/{len(self._selected)} {stage.name}", stage.make_rerun())
        if index is not None:
            expected = self._expected.get(stage.record or "")
            self.shell.write_line(f"== {stage.name} 시작{f' - 지난 p50 {format_duration(expected)}' if expected else ''}")

    def _record_stage_failure(self, stage: Stage, reason: str) -> None:
        """단계 안에서 아무것도 적지 않았을 때만 단계를 한 줄로 적는다(진 갈래 · ctest 항목 · changed 표 줄이 이미 있으면 겹친다)."""
        if not self._dry and all(failure.stage != stage.name for failure in read_failures(self.shell.root)):
            self.shell.record_failure(stage.name, "Stage", reason, log=stage.log)

    def _write_final(self, line: str) -> None:
        """끝 줄 — 앞에 단계 시간 표, 뒤에 실패가 있으면 실패 요약 경로."""
        if not self._dry and self._times:
            self.shell.write_line("단계 시간:")
            for record, result, seconds in self._times:
                note, time_record = self.shell.stage_notes.get(record, ("", record))
                expected = self._expected.get(time_record)
                self.shell.write_line(f"  {record:<12} {result:<8} {format_duration(seconds):>10}{f'  (지난 p50 {format_duration(expected)})' if expected else ''}{f'  {note}' if note else ''}")
        count = 0 if self._dry else len(read_failures(self.shell.root))
        self.shell.write_line(f"{line} · 실패 {count} 건 {FAILURES_TABLE.as_posix()}" if count else line)

    def _stop(self, reason: str) -> RunStop:
        return RunStop(make_windows_failure(reason, self.shell.sha))

    def _write_ok(self) -> None:
        notes = "".join(f", {record} {note}" for record, (note, _) in self.shell.stage_notes.items())   # gpu-release 전체 / 범위(n 항목) · 뺀 항목 m
        if self._dry:
            self.shell.write_line(f"[dry] 통과 기록(build/Verify/ok)과 WINDOWS_OK 줄은 실제 실행만 남긴다{f' ({notes[2:]})' if notes else ''}")
            return
        if not self.shell.run_record_command("verify-history", "ok", self.shell.sha):
            raise self._stop("build/Verify/ok 쓰기")
        self.shell.write_line(f"WINDOWS_OK={self.shell.sha} (시작 단계 {self.shell.options.start}{notes})")

    def _run_after_push(self) -> int:
        """WINDOWS_OK 뒤 단계. 져도 다음을 돌고, 끝 줄은 모아 마지막에 찍는다. 떼어 띄운 단계는 기다리지 않는다."""
        options, sha = self.shell.options, self.shell.sha
        list_stage = [stage for stage in self._selected if self._is_after_push(stage)]
        list_failure: list[str] = []
        map_started: dict[str, float] = {}
        for stage in list_stage:
            self._enter(stage)
            self._start_limit(stage)
            if stage.record is not None:
                map_started.setdefault(stage.record, time.monotonic())
            started, result = time.monotonic(), "passed"
            try:
                stage.run(self.shell)
            except StageFailedError as failed:
                self._record_stage_failure(stage, str(failed))
                list_failure.append(stage.make_failure(str(failed), sha))
                result = "failed"
            if not self._dry:
                self.shell.write_line(f"== {stage.name} {result} - 걸린 {format_duration(time.monotonic() - started)}")
        if list_stage:
            self.shell.announce("done")
        if list_failure:
            self._write_final("\n".join(list_failure))
            return ExitCode.FAILURE
        if options.no_linux:
            self._write_final("Linux 를 돌리지 않았다(--no-linux)")
            return ExitCode.PASSED
        if not list_stage:
            if not self._dry:
                self._write_final(f"VERIFIED={sha} (시작 단계 {options.start}, linux 는 단계 기록으로 건너뜀)")
            return ExitCode.PASSED
        if not options.record:   # 기록 실행은 골든을 새로 뜬 것이라 Linux 통과가 아니다
            for record, started in map_started.items():
                self._pass(record, "passed", started)
        if not self._dry:
            self._write_final(f"VERIFIED={sha} (시작 단계 {options.start})")
        return ExitCode.PASSED

    # --- 겹침

    def _is_step_covered(self, record: str) -> bool:
        """
        하위 일의 통과 기록이 이 sha 를 덮나(`verify-history skip` 이 통과 sha 와 까닭을 찍는다). 단계 하나가 져도 통과한 하위 일은 다시 돌지 않는다
        (2026-11-30 lint 기준선 한 줄로 진 build 를 다시 부르자 통과한 빌드 여섯 · shipping-check 까지 45 분을 다시 돌았다). 덮지 않으면 돌기 전에 기록을 지운다 —
        지거나 끊긴 빌드가 폴더를 그 커밋으로 반쯤 바꿔 두므로, 옛 기록이 남으면 되돌린 커밋에서 그 폴더를 검증 없이 건너뛴다.
        """
        if self.shell.run_record_command("verify-history", "skip", record, self.shell.sha):
            self.shell.write_line(f"{record}: 건너뜀(통과 기록이 이 커밋을 덮는다)")
            return True
        # 같은 단계의 칸이 이어 돌 진 커밋에서 통과한 하위 일은 다시 돌지 않는다(진 것만 돈다).
        passed = self.shell.read_stage_record(record)
        if passed and passed in self.shell.list_resume_commits(record.partition(".")[0]):
            self.shell.write_line(f"{record}: 건너뜀(앞 실행이 진 커밋 {passed[:10]} 에서 통과했다 - 진 것만 돈다)")
            return True
        if not self._dry and not self.shell.run_record_command("verify-history", "clear", record):
            raise StageFailedError(f"{record} 통과 기록 지우기")
        return False

    def _pass_step(self, record: str | None) -> None:
        if record is not None and not self._dry and not self.shell.run_record_command("verify-history", "pass", record, self.shell.sha):
            raise StageFailedError(f"{record} 통과 기록")

    def _prepare_as_input(self, stage: Stage, item: Prerequisite) -> None:
        """
        건너뛴 단계의 것을 뒤 단계의 입력으로 다시 마련하고 그 하위 기록을 이 커밋으로 옮긴다. 기록이 지은 커밋을 가리켜야 다음 실행의 하위 일 건너뛰기
        (`_is_step_covered`)가 방금 지은 것을 다시 짓지 않는다. 돌기 전에 기록을 지우는 까닭도 `_is_step_covered` 와 같다.
        """
        record = f"{stage.record}.{item.record}" if stage.record and item.record and item in stage.steps else None   # 갈래가 함께 마련한 것은 하위 기록이 없다(읽는 곳이 없다)
        if record is not None and not self._dry and not self.shell.run_record_command("verify-history", "clear", record):
            raise StageFailedError(f"{record} 통과 기록 지우기")
        self._prepare(item)
        self._pass_step(record)

    def _prepare(self, item: Prerequisite) -> None:
        item.prepare(self.shell)
        self._add_prepared(item)

    def _add_prepared(self, item: Prerequisite) -> None:
        """마련된 것으로 친다 — 입력이 모두 마련된 떼어 띄울 단계를 띄운다."""
        self._prepared.add(item)
        for stage in self._selected:
            if isinstance(stage, BackgroundStage) and stage.name not in self._background and self._prepared.issuperset(stage.inputs):
                self._start_background(stage)

    def _start_job(self, job: Job, record: str | None = None) -> None:
        if self._dry:   # 차례로 찍는다(출력이 섞이지 않게)
            self.shell.write_line(f"[dry] -- 갈래 {job.name} (겹쳐 돈다)")
            job.run(self.shell)
            self._add_provided(job)
            return
        self._jobs.append((job, self._executor.submit(self._run_job, job, self.shell.stage_scope, record, self.shell.time_limit)))

    def _run_job(self, job: Job, scope: tuple[str, str, str], record: str | None, limit: TimeLimit | None) -> bool:
        """갈래 스레드 — 줄 머리 · 실패의 단계 · 시한은 띄운 단계의 것이다. 통과하면 하위 기록(@p record)을 적는다. 갈래가 아무것도 적지 않고 지면 갈래를 한 줄로 적는다."""
        self.shell.enter_stage(*scope)
        self.shell.use_time_limit(limit)
        reason = "갈래가 졌다 - 위 줄"
        try:
            if job.run(self.shell):
                self._pass_step(record)
                return True
        except StageFailedError as failed:
            reason = str(failed)
            self.shell.write_line(make_windows_failure(reason, self.shell.sha))   # 까닭을 그 자리에서 — 갈래 이름은 합류가 찍는다
        except Exception:   # 갈래의 예외가 합류 전까지 묻히지 않게
            self.shell.write_line(traceback.format_exc())
            reason = traceback.format_exc().strip().splitlines()[-1]
        if self.shell.recorded_count == 0:
            self.shell.record_failure(job.name, "Job", reason)
        return False

    def _join_jobs(self) -> None:
        list_failed: list[str] = []
        for job, future in self._jobs:
            if future.result():
                self._add_provided(job)
            else:
                list_failed.append(job.name)
        self._jobs = []
        if list_failed:
            raise StageFailedError(" ".join(list_failed))

    def _add_provided(self, job: Job) -> None:
        for item in job.provides:
            self._add_prepared(item)

    def _start_background(self, stage: BackgroundStage) -> None:
        """떼어 띄운다 — 시작 줄은 그 단계의 머리로 찍고 띄운 단계의 머리로 되돌린다. 통과 기록 · 단계 시간은 떼어 낸 프로세스가 적는다."""
        scope = self.shell.stage_scope
        self._enter(stage)
        self.shell.launch_detached(stage.make_command(self.shell.sha))
        self.shell.enter_stage(*scope)
        self._background.add(stage.name)

    # --- 기록

    def _pass(self, record: str, result: str, started: float) -> None:
        self._record_time(record, result, started)
        self._current = None
        if not self._dry and not self.shell.run_record_command("verify-history", "pass", record, self.shell.sha):
            raise self._stop(f"{record} 통과 기록")

    def _record_time(self, record: str, result: str, started: float) -> None:
        seconds = time.monotonic() - started
        if self._dry:
            return
        self._times.append((record, result, seconds))
        note, time_record = self.shell.stage_notes.get(record, ("", record))
        if result != "skipped":
            self.shell.write_line(f"== {record} {result} - 걸린 {format_duration(seconds)}{f' ({note})' if note else ''}")
        if not self.shell.run_record_command("verify-history", "stage", time_record, "--commit", self.shell.sha, "--result", result, "--seconds", str(int(seconds))):
            self.shell.write_line(f"단계 시간을 쌓지 못했다({record})")


def list_start_names(stages: Sequence[Stage]) -> list[str]:
    """`--from` 으로 고를 수 있는 이름 — 차례대로."""
    return [stage.name for stage in stages if stage.last_start == stage.name]
