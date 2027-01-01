"""
Scripts/verify/preflight_run.py

묶음 검증의 실행기 — 차례 · 겹침 · 통과 기록 · 실패 처리만 안다. 무엇을 도는지는 `preflight_stages.py` 의 단계 클래스가 적는다(언리얼 BuildGraph 의 노드,
Buildkite 의 step 과 같은 자리).

- `StageContext`(`stage_context.py`) : 명령 하나를 돌리는 자리(`--dry-run` 은 찍기만) — 빌드 · ctest · 로그 요약처럼 단계가 함께 쓰는 모양.
- `Stage` · `BackgroundStage` · `Job` · `Prerequisite` : 단계의 형식. 단계 하나 = 클래스 하나, 차례는 파일에 적은 차례다.
- `PreflightRun` : 단계를 차례로 돌고, 갈래를 겹치고 합류하고, 뒤쪽 단계를 떼어 띄우고, 통과 · 시간을 적는다. 하나가 져도 입력(`inputs`)이 마련된 나머지는 끝까지 돌고 끝 줄을 모아 찍는다
  (BuildGraph 도 진 노드에 기대는 노드만 건너뛴다). 처음 진 데서 멈추던 때는 한 번에 실패 하나만 드러나 묶음 하나에 다섯 번을 돌렸다(2026-12-28).
"""

from __future__ import annotations

import abc
import contextlib
import threading
import time
import traceback
from concurrent.futures import Future, ThreadPoolExecutor
from pathlib import Path
from typing import Callable, Sequence

from common.command_output import Problem, Severity, format_duration
from common.run_process import ExitCode, wait_until
from verify.verify_record import DEFAULT_DATABASE, compute_stage_p50, open_database
from verify.stage_context import StageContext, StageFailedError, TimeLimit, make_windows_failure, read_lines
from verify.verify_record import FAILURES_TABLE, read_failures, reset_failures

STOP_POLL_SECONDS = 1.0   # 물러나라는 표지와 그 뒤 잠금이 풀렸는지를 다시 보는 간격
STALE_RESULT = "stale"    # 떼어 낸 단계가 도는 동안 읽는 것이 바뀌어 버린 결과(결과 줄에는 대문자로)


class RunStop(Exception):
    """검증을 멈춘다 — 글은 찍을 끝 줄이다."""


class Prerequisite(abc.ABC):
    """단계가 도는 데 있어야 하는 것 — 이것을 만드는 단계를 건너뛰면 실행기가 뒤 단계에 필요한 것만 다시 마련한다."""

    record: str | None = None   # 단계 차례(`Stage.steps`)에서 따로 적는 하위 통과 기록(`<단계 기록>.<이것>`). 없으면 단계 기록만 따른다
    inputs: tuple[Prerequisite, ...] = ()   # 이것을 마련하기 전에 있어야 하는 것. 마련되지 못했으면 돌지 않는다
    is_gate: bool = False                   # 참이면 졌을 때 `inputs` 도 뒤에서 쓰지 못한다(뜨지 않는 App 으로 시나리오를 돌지 않는다)

    @abc.abstractmethod
    def prepare(self, shell: StageContext) -> None:
        """마련한다 — 지면 `StageFailedError`."""

    def is_ready(self, shell: StageContext) -> bool:
        """이것을 함께 마련하는 갈래(`Job.provides`)가 져도 이것은 됐나."""
        return False


class Job(abc.ABC):
    """한 단계 안에서 겹쳐 도는 갈래."""

    name: str
    record: str | None = None                 # Prerequisite.record 와 같다
    inputs: tuple[Prerequisite, ...] = ()     # Prerequisite.inputs 와 같다
    provides: tuple[Prerequisite, ...] = ()   # 통과하면 함께 마련된 것 — 뒤 단계의 입력이 된다(배포 빌드 갈래가 사이에 짓는 서버 개발 빌드)

    @abc.abstractmethod
    def run(self, shell: StageContext) -> bool:
        """통과했나."""


class Stage(abc.ABC):
    """단계 하나. 앞 단계는 파일에서 위에 적은 클래스다."""

    name: str
    last_start: str                                 # `--from` 이 이 이름까지면 돈다(제 이름이면 `--from` 으로 고를 수 있는 단계)
    record: str | None = None                       # 통과 기록 · 단계 시간의 이름(없으면 적지 않는다)
    needs_linux: bool = False                       # 참이면 --no-linux 가 뺀다
    is_on_request: bool = False                     # 참이면 기본 실행에 없고 `--from` · `--until` 이 이 이름을 고를 때만 돈다(성능 최적화 때만 재는 load)
    time_limit: str | None                          # 단계와 그 갈래가 띄우는 자식의 시한 칸(TimeLimits.json `_scripts`). None 은 자식을 띄우지 않는 단계뿐이다(`StageContext.run` 이 막는다)
    log: str = ""                                   # 진 단계의 로그(실패 요약에 적는다)
    inputs: tuple[Prerequisite, ...] = ()           # 앞 단계가 만든 것 가운데 있어야 하는 것. 마련되지 못했으면 이 단계를 돌지 않는다. 만드는 앞 단계가 없으면 실행기가 시작에서 멈춘다
    steps: tuple[Prerequisite | Job, ...] = ()      # 차례 — 입력은 앞에서 마련하고 갈래는 뒤에서 띄운다(단계 끝에서 모두 합류). 여기 적은 것이 이 단계가 만드는 것이다
    standing_jobs: tuple[Job, ...] = ()             # 통과 기록으로 건너뛰는 단계여도 도는 갈래
    # 이 단계가 코드 밖에서 실행하는 검증 스크립트(경로 줄 — `/` 로 끝나면 폴더). 코드가 이름 · 명령으로 부르는 것은 적지 않는다(`verify_record._read_stage_scripts` 가 읽는다)
    script_inputs: tuple[str, ...] = ()

    def run(self, shell: StageContext) -> None:
        """갈래를 띄운 뒤 앞에서 도는 일 — 지면 `StageFailedError`."""

    def list_products(self) -> list[Prerequisite]:
        """이 단계가 만드는 것(차례대로) — `steps` 의 입력과 갈래가 함께 마련하는 것(`Job.provides`). 이 단계를 건너뛰면 뒤 단계의 입력(과 그 입력의 입력)만 실행기가 다시 마련한다."""
        return [item for step in self.steps for item in (step.provides if isinstance(step, Job) else (step,))]

    def make_failure(self, reason: str, sha: str) -> str:
        """졌을 때의 끝 줄."""
        return make_windows_failure(reason, sha)

    def is_blocking_push(self, shell: StageContext) -> bool:
        """거짓이면 build/Verify/ok · WINDOWS_OK 뒤에 돌고, 져도 다음 단계를 돈다(끝에서 진다). 실행기가 시작에서 한 번 묻는다."""
        return True

    def is_pass_recorded(self, shell: StageContext) -> bool:
        """통과하면 단계 기록을 이 커밋으로 옮기나."""
        return True

    def make_rerun(self) -> str:
        """이 단계를 다시 돌리는 명령 — 실패 요약에서 더 좁은 명령(ctest -R · 시나리오 재현 줄)을 모르는 줄에 적는다."""
        return f"bash Scripts/verify/preflight.sh --from {self.last_start}{'' if self.needs_linux else ' --no-linux'}"


class BackgroundStage(Stage):
    """
    push 를 막는 단계가 모두 통과하면 따로 된 프로세스로 떼어 띄우고 손을 떼는 단계. 입력이 마련되지 못했으면 띄우지 않는다.
    먼저 띄우면 빌드 · 시나리오 · 부하 측정과 CPU · 컴파일 토큰을 다툰다. 진 실행은 곧 다시 돌리므로 띄우지 않는다(2026-12-27: 진 실행의 tidy 가 다음 실행과 2 시간 겹쳤다. 2026-12-27: tidy 1012 초가 build 단계 1135 초와 거의 다 겹쳤다). 합류하지 않으므로 끝 줄 · WINDOWS_OK · build/Verify/ok 어디에도 들지 않고, 이 실행이 끝나도 계속 돈다.
    결과는 그 프로세스가 제 로그 끝 줄과 단계 기록에만 남기고, 다음 실행이 시작에서 읽어 보고만 한다(사용자 결정 2026-11-30: tidy 를 기다리지 않는다).
    언리얼 Horde 의 정적 분석처럼 제출과 따로 도는 작업이다.
    도는 동안 메인 작업 폴더는 다음 묶음으로 옮겨 간다. 단계는 읽는 것을 이 커밋에 고정하거나(`StageContext.prepare_pinned_tree`), 끝에서 읽은 것이 바뀌었는지 보고(`watch_inputs`)
    바뀌었으면 결과를 버린다(STALE). 섞인 트리의 결과를 이 커밋의 실패로 알리면 이미 고친 것을 다시 고치게 된다(2026-12-28 tidy).
    """

    title: str
    log: str
    lock: str            # 떼어 낸 프로세스가 끝날 때까지 쥔다 — 둘이 같은 로그 · 캐시 · 빌드 폴더에 쓰지 않게
    result_prefix: str   # 로그 끝에 덧붙이는 결과 줄의 머리
    # 물러나기를 기다리는 시한 칸(TimeLimits.json `_scripts`). 있으면 App 을 띄우는 단계다. `Bin/` 의 실행 파일을 쥐어 다음 빌드의 링크를 막고 GPU 시간 판정을 흔들므로,
    # WINDOWS_OK 뒤 단계(linux)까지 끝난 뒤에 띄우고, 다음 묶음 검증 · merge-branch 가 시작에서 물러나게 한다(GitLab CI 의 interruptible, Horde 의 낮은 우선순위 작업과 같은 자리).
    stop_time_limit: str | None = None

    @property
    def stop_request(self) -> str:
        """
        물러나라는 표지 파일. 다음 묶음 검증 · merge-branch 가 만들고(`preflight.stop_interruptible_stages`), 떼어 낸 프로세스는 이것이 있으면 자식을 끊고 끝난다.
        지우는 것은 이 단계를 다시 띄우는 실행뿐이다(`PreflightRun._start_background`). 요청한 쪽이 지우면 방금 떠서 아직 잠금을 못 잡은 프로세스가 표지를 놓친다.
        """
        return f"{self.lock}.stop"

    def make_command(self, sha: str) -> list[str]:
        """떼어 띄울 명령 — `preflight <단계 이름> --sha <sha>`."""
        return ["py", "-3", "-m", "Scripts", "preflight", self.name, "--sha", sha]

    def is_blocking_push(self, shell: StageContext) -> bool:
        return False

    @abc.abstractmethod
    def run_body(self, shell: StageContext) -> tuple[int, str]:
        """떼어 낸 프로세스가 하는 일. (종료 코드, 결과 줄의 꼬리)를 돌려준다."""

    def list_failed_lines(self, root: Path) -> list[str]:
        """앞 실행의 로그에서 다음 실행이 시작에 결과 줄과 함께 찍을 진 줄. 버린 결과(STALE)의 것은 찍지 않는다(`preflight.report_last_background`)."""
        return []

    def watch_inputs(self, shell: StageContext) -> Callable[[], str]:
        """
        돌기 전에 부른다. 돌려준 함수를 끝난 뒤 부르면 도는 동안 이 단계가 읽는 것이 바뀐 까닭을 준다(그대로면 빈 글).
        기본은 메인 작업 폴더를 그대로 읽는 단계의 것이다 — HEAD 가 옮겨 가 이 단계의 입력이 바뀌었나. 읽는 것을 고정한 단계는 고정하지 못한 나머지를 보게 덮어쓴다.
        """
        return lambda: shell.find_head_drift(self.record)

    def run_detached(self, shell: StageContext) -> int:
        """
        떼어 낸 프로세스의 몸통 — 로그 끝에 결과 줄을 덧붙이고, 통과하면 기록을 이 커밋으로 옮기고, 단계 시간을 쌓는다.
        물러난 실행(`stop_request`)은 결과 줄만 INTERRUPTED 로, 도는 동안 읽는 것이 바뀐 실행(`watch_inputs`)은 STALE 로 남긴다. 둘 다 통과도 실패도 아니라 기록 · 단계 시간에 넣지 않는다.
        """
        started = time.monotonic()
        limit = TimeLimit.start(self.time_limit)
        shell.use_time_limit(limit)   # 실행기 밖에서 돌므로 여기서 잰다
        shell.writes_failure_summary = False   # 결과는 아래 끝 줄 · 기록에만 — 본 실행의 실패 요약에 섞지 않는다
        def watch_stop_request() -> None:
            if wait_until((shell.root / self.stop_request).exists, limit.seconds, poll_seconds=STOP_POLL_SECONDS):
                shell.interrupt()

        if self.stop_time_limit is not None:
            threading.Thread(target=watch_stop_request, daemon=True).start()
        find_moved = self.watch_inputs(shell)
        code, detail = self.run_body(shell)
        result = "interrupted" if code != 0 and shell.is_interrupted else "passed" if code == 0 else "failed"
        moved = "" if result == "interrupted" else find_moved()
        if moved:
            result, detail = STALE_RESULT, f"{moved} - 결과를 버린다 · {detail}"
        path = shell.root / self.log
        path.parent.mkdir(parents=True, exist_ok=True)
        with open(path, "a", encoding="utf-8", newline="\n") as stream:
            stream.write(f"{self.result_prefix}{result.upper()} sha={shell.sha} {detail}\n")
        if result == "passed":
            shell.run_record_command("verify-history", "pass", self.record, shell.sha)
        if result in ("passed", "failed"):
            shell.run_record_command("verify-history", "stage", self.record, "--commit", shell.sha, "--result", result, "--seconds", str(int(time.monotonic() - started)))
        return ExitCode.FAILURE if moved and code == 0 else code

    def is_stale(self, result_line: str) -> bool:
        """@p result_line(`read_last_result`)이 버린 결과인가."""
        return result_line.startswith(f"{self.result_prefix}{STALE_RESULT.upper()} ")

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
        self._failures: list[str] = []   # 진 단계의 끝 줄
        self._blocked: list[str] = []    # 입력이 마련되지 못해 돌지 않은 단계
        self._expected: dict[str, float] = {}   # 기록 이름 → 지난 통과 p50(초)
        self._times: list[tuple[str, str, float]] = []   # 끝의 단계 시간 표 — (기록 이름, 결과, 초)
        # WINDOWS_OK 뒤에 차례로 도는 단계. 떼어 띄우는 단계는 push 를 막지 않아도 여기 들지 않는다(기다리지 않는다)
        self._list_after_push = [stage for stage in stages if not isinstance(stage, BackgroundStage) and not stage.is_blocking_push(shell)]
        list_made: list[Prerequisite] = []
        for stage in stages:   # 시한 칸이 빠졌거나 입력을 만드는 앞 단계가 없으면 그 단계에 닿기 전에 시작에서 멈춘다(--dry-run 도)
            self._start_limit(stage)
            for user in (stage, *stage.steps):
                list_orphan = [type(item).__name__ for item in user.inputs if item not in list_made]
                if list_orphan:   # 입력으로 적기만 하고 아무도 마련하지 않으면 말없이 옛 산출물로 돈다(구운 팩이 그랬다)
                    raise ValueError(f"{stage.name} 단계의 입력 {' · '.join(list_orphan)} 을 만드는 앞 단계가 없다 - 그 단계의 steps(갈래면 provides)에 적는다")
                if user is not stage:
                    list_made += user.provides if isinstance(user, Job) else (user,)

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
                is_until = stage.name == self.shell.options.until   # push 를 막지 않는 단계도 --until 이 고르면 여기서 돌고 멈춘다
                if not isinstance(stage, BackgroundStage) and (stage not in self._list_after_push or is_until):
                    self._run_stage(stage)
                if is_until:
                    return self._write_failures() if self._has_failed else self._stop_after(stage)
            if self._has_failed:
                return self._write_failures()
            self._write_ok()
            return self._run_after_push()
        except RunStop as stopped:
            if self._current is not None:
                self._record_time(self._current[0], "failed", self._current[1])
            self.shell.record_failure("preflight", "Stop", str(stopped))   # 기록 쓰기처럼 단계 밖에서 멈췄다
            self._failures.append(str(stopped))
            return self._write_failures()
        finally:
            # 남은 갈래(배포 빌드 · 쿠킹 등 빌드 폴더에 쓰는 것)는 끝까지 기다린다. 두고 나가면 다음 실행과 같은 빌드 폴더를 다퉈 구성이
            # "failed recompaction: Permission denied" 로 진다(2026-11-17).
            self._executor.shutdown(wait=True)

    @property
    def _has_failed(self) -> bool:
        return bool(self._failures or self._blocked)

    def _write_failures(self) -> int:
        """진 실행의 끝 줄 — 돌지 않은 단계, 진 단계마다의 줄."""
        blocked = [f"돌지 않은 단계(입력이 마련되지 못했다): {' · '.join(self._blocked)}"] if self._blocked else []
        self._write_final("\n".join([*blocked, *self._failures]))
        return ExitCode.FAILURE

    # --- 고르기

    def _is_in_range(self, stage: Stage) -> bool:
        return self._start_names.index(self.shell.options.start) <= self._start_names.index(stage.last_start)

    def _select(self) -> None:
        """
        돌 단계 — 통과 기록이 이 sha 를 덮으면 건너뛰고 기록을 이 sha 로 옮긴다(같은 기록을 따르는 단계는 한 번만 묻는다).
        `--from` 이 건너뛴 앞 단계도 기록이 덮으면 옮긴다. 덮지 못하면 면제로 모아(`skipped_records`) 진 기록에 함께 적는다.
        """
        map_record: dict[str, bool] = {}
        for stage in self.stages:
            if self.shell.options.no_linux and stage.needs_linux:
                continue
            if stage.is_on_request and stage.name not in (self.shell.options.start, self.shell.options.until):
                continue
            in_range = self._is_in_range(stage)
            record = stage.record
            if record is None and not in_range:
                continue
            if record is not None and record not in map_record:
                map_record[record] = not self.shell.run_record_command("verify-history", "skip", record, self.shell.sha)
                if not map_record[record]:
                    self._pass(record, "skipped", time.monotonic())
                elif not in_range and not isinstance(stage, BackgroundStage):   # 떼어 띄우는 단계는 뒤 단계가 쓸 것을 만들지 않는다 — 띄우지 않을 뿐 면제가 아니다
                    self.shell.skipped_records.append(record)
                    self.shell.write_line(f"{stage.name}: --from 으로 건너뛴다 - 기록이 이 커밋을 덮지 않아 옮기지 않는다(진 기록에 면제로 적는다)")
            if in_range and (record is None or map_record[record]):
                self._selected.append(stage)
        list_name = [stage.name for stage in self.stages]
        list_reached = list_name[:list_name.index(self.shell.options.until) + 1] if self.shell.options.until else list_name
        self.shell.planned_stages = tuple(stage.name for stage in self._selected if stage.name in list_reached)

    # --- 단계

    def _start_limit(self, stage: Stage) -> None:
        """이 스레드의 시한을 @p stage 의 것으로 새로 잰다. 갈래는 띄울 때 이 시한을 물려받는다(`_start_job`)."""
        self.shell.use_time_limit(None if stage.time_limit is None else TimeLimit.start(stage.time_limit))

    def _run_stage(self, stage: Stage) -> None:
        """단계 하나. 입력이 마련되지 못했으면 돌지 않고, 지면 끝 줄을 모아 두고 돌아간다(뒤 단계는 제 입력으로 돌지 정한다)."""
        self._enter(stage)
        self._start_limit(stage)
        started = time.monotonic()
        is_selected = stage in self._selected
        if is_selected and (missing := self._describe_missing(stage)):
            self.shell.write_step(f"{self._format_position(stage)} {stage.name} 돌지 않음 - 입력 {missing} 이 마련되지 못했다")
            self._blocked.append(stage.name)
            return
        if self._is_in_range(stage):
            for job in stage.standing_jobs:
                self._start_job(job)
        if is_selected and stage.record is not None:
            self._current = (stage.record, time.monotonic())
        list_reason = self._run_steps(stage, is_selected)
        if is_selected and not list_reason:
            try:
                stage.run(self.shell)
            except StageFailedError as failed:
                self._record_stage_failure(stage, str(failed))
                list_reason.append(str(failed))
        list_reason += self._join_jobs()
        if list_reason:
            self._failures.append(stage.make_failure(" · ".join(list_reason), self.shell.sha))
            if self._current is not None:
                self._record_time(self._current[0], "failed", self._current[1])
                self._current = None
        elif self._current is not None:
            self._pass(self._current[0], "passed", self._current[1])
        if is_selected:
            self._write_stage_end(stage, not list_reason, started)

    def _describe_missing(self, user: Stage | Prerequisite | Job) -> str:
        """@p user 의 입력 가운데 마련되지 못한 것의 이름, 없으면 빈 글."""
        return " · ".join(type(item).__name__ for item in user.inputs if item not in self._prepared)

    def _run_steps(self, stage: Stage, is_selected: bool) -> list[str]:
        """
        단계의 차례를 돌고 진 까닭들을 돌려준다. 하나가 져도 그것에 기대지 않는 것은 끝까지 돈다. 건너뛴 단계(@p is_selected 거짓)는 뒤 단계의 입력에 든 것만 다시 마련한다.
        """
        list_reason: list[str] = []
        list_product = stage.list_products()
        set_needed = {item for other in self._selected for item in other.inputs}
        for item in reversed(list_product):   # 만드는 차례의 거꾸로 — 입력이 다시 기대는 것(굽기 → 임포트)까지 마련한다
            if item in set_needed:
                set_needed.update(item.inputs)
        list_needed = [item for item in list_product if item in set_needed]
        for step in stage.steps if is_selected else list_needed:
            before = self.shell.recorded_count
            try:
                self._run_step(stage, step, is_selected)
            except StageFailedError as failed:
                list_reason.append(str(failed))
                if self.shell.recorded_count == before:   # 명령이 제 줄을 적었으면 겹쳐 적지 않는다
                    self.shell.record_failure(stage.name, "Stage", str(failed), log=stage.log)
                if isinstance(step, Prerequisite) and step.is_gate:
                    self._prepared.difference_update(step.inputs)
        return list_reason

    def _run_step(self, stage: Stage, step: Prerequisite | Job, is_selected: bool) -> None:
        record = f"{stage.record}.{step.record}" if is_selected and stage.record and step.record else None
        if record is not None and self._is_step_covered(record):
            self._prepared.update(step.provides if isinstance(step, Job) else (step,))
        elif missing := self._describe_missing(step):
            self.shell.write_line(f"{type(step).__name__} 를 돌지 않는다 - 입력 {missing} 이 마련되지 못했다")
        elif not is_selected:
            self._prepare_as_input(stage, step)
        elif isinstance(step, Job):
            self._start_job(step, record)
        else:
            self._prepare(step)
            self._pass_step(record)

    def _format_position(self, stage: Stage) -> str:
        return f"[{self._selected.index(stage) + 1}/{len(self._selected)}]"

    def _write_stage_end(self, stage: Stage, is_passed: bool, started: float) -> None:
        """단계 하나가 끝난 줄 — `[3/6] cpu 통과 2분 10초 (지난 p50 2분 02초)`."""
        if self._dry:
            return
        note, time_record = self.shell.stage_notes.get(stage.record or "", ("", stage.record or ""))
        expected = self._expected.get(time_record)
        self.shell.write_step(f"{self._format_position(stage)} {stage.name} {'통과' if is_passed else '실패'} {format_duration(time.monotonic() - started)}"
                              f"{f' (지난 p50 {format_duration(expected)})' if expected else ''}{f' · {note}' if note else ''}")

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

    def _write_final(self, line: str = "") -> None:
        """끝 줄 — 로그에 단계 시간 표, 줄 뒤에 실패가 있으면 실패 요약 경로."""
        if not self._dry and self._times:
            self.shell.write_line("단계 시간:")
            for record, result, seconds in self._times:
                note, time_record = self.shell.stage_notes.get(record, ("", record))
                expected = self._expected.get(time_record)
                self.shell.write_line(f"  {record:<12} {result:<8} {format_duration(seconds):>10}{f'  (지난 p50 {format_duration(expected)})' if expected else ''}{f'  {note}' if note else ''}")
        count = 0 if self._dry else len(read_failures(self.shell.root))
        if line:
            self.shell.write_result(f"{line} · 실패 {count} 건 {FAILURES_TABLE.as_posix()}" if count else line)

    def _stop(self, reason: str) -> RunStop:
        return RunStop(make_windows_failure(reason, self.shell.sha))

    def _stop_after(self, stage: Stage) -> int:
        """
        `--until` 의 끝 — 그 단계까지의 통과 기록만 남기고 멈춘다. push 표지(build/Verify/ok) · WINDOWS_OK 는 쓰지 않고 떼어 띄우는 단계 · WINDOWS_OK 뒤 단계도 띄우지 않는다.
        병합 담당이 갈래 몇 개마다 "빌드부터 새 시나리오까지" 만 볼 때 쓴다. 남긴 단계 기록은 다음 전체 실행이 이 커밋을 덮는 만큼 건너뛴다.
        """
        self._write_final(f"[dry] {stage.name} 까지 돌고 멈춘다(--until)" if self._dry else
                          f"UNTIL_OK={self.shell.sha} ({stage.name} 까지 통과 - push 표지는 남기지 않는다. 전체 검증은 --until 없이 돌린다)")
        return ExitCode.PASSED

    def _write_ok(self) -> None:
        notes = "".join(f", {record} {note}" for record, (note, _) in self.shell.stage_notes.items())   # gpu-release 전체 / 범위(n 항목) · 뺀 항목 m
        if self._dry:
            self.shell.write_line(f"[dry] 통과 기록(build/Verify/ok)과 WINDOWS_OK 줄은 실제 실행만 남긴다{f' ({notes[2:]})' if notes else ''}")
            return
        if not self.shell.run_record_command("verify-history", "ok", self.shell.sha):
            raise self._stop("build/Verify/ok 쓰기")
        line = f"WINDOWS_OK={self.shell.sha} (시작 단계 {self.shell.options.start}{notes})"
        if any(stage in self._list_after_push for stage in self._selected):   # 뒤에 도는 단계(linux)를 기다리지 않고 push 할 수 있게 지금 낸다
            self.shell.write_step(line)
        else:
            self.shell.write_result(line)

    def _run_after_push(self) -> int:
        """WINDOWS_OK 뒤 단계. 져도 다음을 돌고, 끝 줄은 모아 마지막에 찍는다. 통과한 단계는 그 자리에서 기록을 옮긴다(뒤 단계가 져도 남는다). 떼어 띄운 단계는 기다리지 않는다."""
        options, sha = self.shell.options, self.shell.sha
        list_stage = [stage for stage in self._selected if stage in self._list_after_push]
        list_failure: list[str] = []
        for stage in list_stage:
            if stage.needs_linux:   # Linux 는 WSL 의 제 빌드 폴더에서 돌아 tidy 와 겹쳐도 된다. 그 앞의 Windows 단계는 CPU 를 다투므로 끝난 뒤에 띄운다
                self._start_background(interruptible=False)
            self._enter(stage)
            self._start_limit(stage)
            started = time.monotonic()
            try:
                # 앞 단계가 도는 동안 HEAD 가 옮겨 갔으면 이 단계가 보는 것은 검증한 커밋이 아니다 — 돌기 전에 묻는다(linux 는 띄울 때의 작업 폴더를 WSL 에 옮긴다).
                if not self._dry and stage.record is not None and (moved := self.shell.find_head_drift(stage.record)):
                    raise StageFailedError(moved)
                stage.run(self.shell)
            except StageFailedError as failed:
                self._record_stage_failure(stage, str(failed))
                list_failure.append(stage.make_failure(str(failed), sha))
                self._write_stage_end(stage, False, started)
                continue
            if stage.record is not None and stage.is_pass_recorded(self.shell):
                self._pass(stage.record, "passed", started)
            self._write_stage_end(stage, True, started)
        if list_stage:
            self.shell.announce("done")
        self._start_background(interruptible=False)
        self._start_background(interruptible=True)   # Linux 체인까지 끝난 뒤 — GPU 를 다투지 않는다. Linux 가 져도 Windows 는 통과했으니 띄운다
        if list_failure:
            self._write_final("\n".join(list_failure))
            return ExitCode.FAILURE
        if options.no_linux:
            self._write_final()
            return ExitCode.PASSED
        if not self._dry:
            skipped = "" if any(stage.needs_linux for stage in list_stage) else ", linux 는 단계 기록으로 건너뜀"
            self._write_final(f"VERIFIED={sha} (시작 단계 {options.start}{skipped})")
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
        for job in stage.steps:
            # 갈래가 함께 마련하는 것(배포 갈래의 서버 빌드)만 다시 지으면 그 폴더는 이 커밋 것이 된다. 다른 커밋의 갈래 기록이 남으면 그 커밋으로 돌아왔을 때 이 폴더를 그대로 쓴다.
            if isinstance(job, Job) and job.record and item in job.provides and not self._dry:
                job_record = f"{stage.record}.{job.record}"
                if not self.shell.run_record_command("verify-history", "skip", job_record, self.shell.sha) and not self.shell.run_record_command("verify-history", "clear", job_record):
                    raise StageFailedError(f"{job_record} 통과 기록 지우기")
        record = f"{stage.record}.{item.record}" if stage.record and item.record and item in stage.steps else None
        if record is not None and not self._dry and not self.shell.run_record_command("verify-history", "clear", record):
            raise StageFailedError(f"{record} 통과 기록 지우기")
        self._prepare(item)
        self._pass_step(record)

    def _prepare(self, item: Prerequisite) -> None:
        item.prepare(self.shell)
        self._prepared.add(item)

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

    def _join_jobs(self) -> list[str]:
        """띄운 갈래를 모두 기다리고 진 갈래의 이름을 돌려준다. 진 갈래가 마련한 것 가운데 됐다고 아는 것(`Prerequisite.is_ready`)은 뒤에서 쓴다."""
        list_failed: list[str] = []
        for job, future in self._jobs:
            if future.result():
                self._add_provided(job)
            else:
                list_failed.append(job.name)
                self._prepared.update(item for item in job.provides if item.is_ready(self.shell))
        self._jobs = []
        return list_failed

    def _add_provided(self, job: Job) -> None:
        self._prepared.update(job.provides)

    def _start_background(self, *, interruptible: bool) -> None:
        """
        고른 떼어 띄울 단계 가운데 입력이 마련되고 아직 띄우지 않은 것을 띄운다. 시작 줄은 그 단계의 머리로 찍고 부른 자리의 머리로 되돌린다.
        통과 기록 · 단계 시간은 떼어 낸 프로세스가 적는다. @p interruptible 은 이번에 띄울 갈래다(`BackgroundStage.stop_time_limit` 이 있는 단계인가).
        물러나는 단계는 이 실행이 시작에서 만든 물러나라는 표지를 지우고 띄운다.
        """
        scope = self.shell.stage_scope
        for stage in self._selected:
            if (isinstance(stage, BackgroundStage) and (stage.stop_time_limit is not None) == interruptible and stage.name not in self._background
                    and self._prepared.issuperset(stage.inputs)):
                self._enter(stage)
                if interruptible and not self._dry:
                    (self.shell.root / stage.stop_request).unlink(missing_ok=True)
                self.shell.launch_detached(stage.make_command(self.shell.sha))
                self._background.add(stage.name)
        self.shell.enter_stage(*scope)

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
        _, time_record = self.shell.stage_notes.get(record, ("", record))
        if not self.shell.run_record_command("verify-history", "stage", time_record, "--commit", self.shell.sha, "--result", result, "--seconds", str(int(seconds))):
            self.shell.write_problems([Problem(f"단계 시간을 쌓지 못했다({record})", severity=Severity.WARNING)])


def list_start_names(stages: Sequence[Stage]) -> list[str]:
    """`--from` 으로 고를 수 있는 이름 — 차례대로."""
    return [stage.name for stage in stages if stage.last_start == stage.name]
