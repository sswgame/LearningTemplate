"""
Scripts/common/run_process.py

프로세스를 띄우고 기다리는 자리 — 종료 코드, 조건 대기, 자식 프로세스 하나 돌리기, 여러 작업 나란히 돌리기.
"""

from __future__ import annotations

import contextlib
import os
import signal
import subprocess
import threading
import time
from dataclasses import dataclass
from enum import IntEnum
from pathlib import Path
from typing import IO, Callable, Iterable, Iterator, Mapping, Sequence, TypeVar

from common.host_platform import is_windows_host


# ------------------------------------------------------------------------------
# 스크립트 종료 코드 — `main` 이 숫자 리터럴 대신 이 값을 돌려준다.
# ------------------------------------------------------------------------------
class ExitCode(IntEnum):
    PASSED = 0
    FAILURE = 1  # 일이 실패했거나 위반이 있다
    USAGE_ERROR = 2  # 인자 · 전제가 틀려 일을 시작하지 못했다


# ------------------------------------------------------------------------------
# 조건 대기 하나 — 스크립트 · 도구 · 테스트가 프로세스 준비 줄 · 파일 · 소켓 · 잠금이 서기를 기다릴 때 쓴다(C++ 의 `Test/Framework/TestWait.h` 와 같은 자리).
#
# 고정 초를 자고 "이제 됐겠지" 로 넘어가지 않는다. 통과는 조건이 서는 것이고, 시한은 멈춘 실행을 잡는 안전판이다(넘으면 거짓 — 부르는 쪽이 오류로 멈춘다).
# ------------------------------------------------------------------------------
#: 조건을 다시 보는 간격(초). 조건을 내는 쪽이 사건(파이프 줄 · Event)을 주면 그것을 기다리고, 이 함수는 사건이 없는 상태(파일 · 소켓 · 로그 줄)에 쓴다.
POLL_SECONDS = 0.05


def wait_until(condition: Callable[[], bool], timeout_seconds: float, *, stop: Callable[[], bool] | None = None, poll_seconds: float = POLL_SECONDS,
               sleep: Callable[[float], None] = time.sleep) -> bool:
    """
    @p condition 이 참이 되면 참. @p stop 이 참이 되거나(기다리는 대상이 먼저 끝났다) @p timeout_seconds 를 넘기면 거짓.
    @p stop 은 조건보다 먼저 본다 — 대상이 끝난 뒤 마지막으로 남긴 것(로그 끝 줄)까지 조건으로 읽고 정한다.
    @p sleep 은 다시 보기까지 쉬는 법이다 — 기다리는 대상의 시계가 벽시계가 아니면(프레임 장벽) 그 시계를 나아가게 하는 함수를 준다.
    """
    deadline = time.monotonic() + timeout_seconds
    while True:
        stopped = stop is not None and stop()
        if condition():
            return True
        if stopped or time.monotonic() >= deadline:
            return False
        sleep(poll_seconds)


# ------------------------------------------------------------------------------
# 자식 프로세스 하나를 돌리는 자리 — git · clang-format · 빌드 도구를 띄우는 스크립트가 이것을 쓴다.
#
# 모양을 하나로 두는 이유 둘:
# - 디코딩 — `text=True` 만 주면 출력을 시스템 코드 페이지(cp949 · cp1252)로 읽는다. UTF-8 진단 · 한글 경로가 섞이면 도구가
#   `UnicodeDecodeError` 로 죽거나(진단 대신 트레이스백) 글자가 깨진다. 여기서는 늘 UTF-8 · `errors="replace"` 다.
# - 실패의 모양 — 실행 파일이 없으면(`FileNotFoundError`) · 시간이 넘으면(`TimeoutExpired`) 곳마다 다르게 죽었다. 여기서는 예외 대신
#   `ProcessResult` 의 칸으로 돌려준다(부르는 쪽이 "못 띄웠다" 와 "띄웠는데 졌다" 를 가른다).
# ------------------------------------------------------------------------------
def kill_process_tree(process: subprocess.Popen[bytes]) -> None:
    """자식과 그 자손을 강제로 끝낸다(기다리지 않는다). Windows 는 taskkill /T, POSIX 는 자식이 그룹 머리(`start_new_session`)면 그룹 전체다."""
    if process.poll() is not None:
        return
    if is_windows_host():
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], capture_output=True, check=False)
        return
    try:
        if os.getpgid(process.pid) == process.pid:
            os.killpg(process.pid, signal.SIGKILL)
        else:
            process.kill()
    except ProcessLookupError:   # 그 사이 끝났다
        pass


def spawn_process(command: Sequence[str | Path], *, cwd: Path | None = None, environment: Mapping[str, str] | None = None, stdin: int | IO | None = None,
                  stdout: int | IO | None = None, stderr: int | IO | None = None, creationflags: int = 0, start_new_session: bool = False,
                  detached: bool = False) -> subprocess.Popen[bytes]:
    """
    기다리지 않을 자식을 띄운다 — 이 저장소의 `subprocess.Popen` 입구(끝까지 기다리는 일은 `run_process`). `wait` · 끝내기는 부른 쪽이 맡는다.

    - `detached` : 이 실행이 끝나도 사는 자식. 입출력은 버리고(자식이 제 로그에 쓴다), Windows 는 새 프로세스 그룹 · 숨은 콘솔로(되면 부모의 작업 개체 밖으로),
      POSIX 는 새 세션으로 띄운다. 부모를 담은 작업 개체가 닫히며 자식을 끝내지 않게 하려는 것이다.
    """
    list_argument = [str(part) for part in command]
    options: dict = {"cwd": str(cwd) if cwd else None, "env": dict(environment) if environment is not None else None}
    if detached is False:
        return subprocess.Popen(list_argument, stdin=stdin, stdout=stdout, stderr=stderr, creationflags=creationflags, start_new_session=start_new_session, **options)
    options.update(stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not is_windows_host():
        return subprocess.Popen(list_argument, start_new_session=True, **options)
    # DETACHED_PROCESS 는 콘솔이 없어 그 자식(py 런처 → python.exe)마다 보이는 새 콘솔 창이 뜬다. CREATE_NO_WINDOW 는 숨은 콘솔을 손자까지 물려준다(둘을 함께 주면 이쪽이 무시된다).
    flags = subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP
    try:   # 작업 개체가 벗어나기를 막으면 그 안에서 띄운다
        return subprocess.Popen(list_argument, creationflags=flags | subprocess.CREATE_BREAKAWAY_FROM_JOB, **options)
    except OSError:
        return subprocess.Popen(list_argument, creationflags=flags, **options)


class CancellationToken:
    """
    밖에서 자식 프로세스 트리를 끊는 표(.NET CancellationToken · 언리얼 FPlatformProcess::TerminateProc(KillTree) 자리). `run_process(cancellation=…)` 가 띄운
    자식을 쥐고 있다가 `cancel()` 이 모두 끊는다. 끊은 뒤 띄우려는 자식은 뜨자마자 끊는다.
    """

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._event = threading.Event()
        self._set_process: set[subprocess.Popen[bytes]] = set()

    @property
    def is_cancelled(self) -> bool:
        return self._event.is_set()

    def wait(self, timeout: float | None = None) -> bool:
        """끊길 때까지(참) 또는 시한까지(거짓) 기다린다."""
        return self._event.wait(timeout)

    def cancel(self) -> None:
        with self._lock:
            self._event.set()
            list_process = list(self._set_process)
        for process in list_process:
            kill_process_tree(process)

    @contextlib.contextmanager
    def track(self, process: subprocess.Popen[bytes]) -> Iterator[None]:
        with self._lock:
            self._set_process.add(process)
            cancelled = self._event.is_set()
        if cancelled:
            kill_process_tree(process)
        try:
            yield
        finally:
            with self._lock:
                self._set_process.discard(process)


@dataclass(frozen=True)
class ProcessResult:
    """
    자식 프로세스 한 번의 결과.

    - `return_code` : 종료 코드(띄우지 못했거나 시간을 넘겼으면 -1).
    - `stdout` · `stderr` : 잡은 출력(`bCapture=False` 면 빈 문자열).
    - `bLaunched` : 실행 파일을 찾아 띄웠는가.
    - `bTimedOut` : 제한 시간을 넘겨 죽였는가.
    - `cancelled` : `CancellationToken` 이 끊었는가.
    """

    return_code: int
    stdout: str = ""
    stderr: str = ""
    launched: bool = True
    timed_out: bool = False
    cancelled: bool = False

    @property
    def succeeded(self) -> bool:
        """띄웠고, 제때 끝났고, 0 으로 끝났는가."""
        return self.launched and not self.timed_out and self.return_code == 0


def run_process(command: Sequence[str | Path],
               *,
               cwd: Path | None = None,
               timeout_seconds: float | None = None,
               capture: bool = True,
               environment: Mapping[str, str] | None = None,
               log: Path | None = None,
               on_line: Callable[[str], None] | None = None,
               cancellation: CancellationToken | None = None,
               input_text: str | None = None) -> ProcessResult:
    """
    `command` 를 돌리고 끝날 때까지 기다립니다.

    - `bCapture` : 출력을 잡는다(UTF-8, 깨진 바이트는 대체 글자). 거짓이면 부모 콘솔로 흘린다.
    - `log` : 출력과 오류를 함께 이 파일에 쓴다(폴더는 만든다 — 잡지 않는다).
    - `on_line` : 출력과 오류를 합친 줄마다 부른다(긴 ctest 의 실패를 끝나기 전에 알린다). `log` 를 함께 주면 그 줄을 파일에도 쓴다.
    - `cancellation` : `log` 나 `on_line` 과 함께, 제한 시간 없이만. 끊기면 자식 트리를 끝내고 `cancelled` 를 참으로 돌려준다.
    - `environment` : 자식의 환경(없으면 이 프로세스의 것) — git 은 `git.run_git` 이 저장소 환경 변수를 뺀 것을 넘긴다.
    - `input_text` : 표준 입력에 UTF-8 로 넘길 글(`log` 없이만).
    """
    list_argument = [str(part) for part in command]
    if cancellation is not None and ((log is None and on_line is None) or timeout_seconds is not None):
        raise ValueError("cancellation 은 log 나 on_line 과 함께, 제한 시간 없이만 쓴다")
    if input_text is not None and (log is not None or on_line is not None):
        raise ValueError("input_text 는 log · on_line 없이만 쓴다")
    if log is not None:
        log.parent.mkdir(parents=True, exist_ok=True)
    if on_line is not None:
        return _run_line_by_line(list_argument, cwd, environment, on_line, log, timeout_seconds, cancellation)
    if log is not None:
        with open(log, "wb") as stream:
            try:
                if timeout_seconds is not None:
                    # 시한을 넘기면 자식 트리를 끝낸다 — 직계 자식만 끝내면 손자(시나리오 자식 App)가 남는다
                    with spawn_process(list_argument, cwd=cwd, environment=environment, stdout=stream, stderr=subprocess.STDOUT,
                                       start_new_session=not is_windows_host()) as process:
                        if _wait_or_kill_tree(process, timeout_seconds):
                            return ProcessResult(return_code=-1, timed_out=True)
                    return ProcessResult(return_code=process.returncode)
                if cancellation is not None:
                    # POSIX 는 새 세션의 그룹 머리로 띄워 끊을 때 손자(clang-tidy 등)까지 그룹으로 끝낸다
                    with spawn_process(list_argument, cwd=cwd, environment=environment, stdout=stream, stderr=subprocess.STDOUT,
                                       start_new_session=not is_windows_host()) as process, cancellation.track(process):
                        try:
                            process.wait()
                        except BaseException:
                            kill_process_tree(process)   # Ctrl+C 로 나가면 Popen.__exit__ 가 살아 있는 자식을 끝없이 기다린다
                            raise
                    return ProcessResult(return_code=process.returncode, cancelled=cancellation.is_cancelled)
                completed = subprocess.run(list_argument, cwd=str(cwd) if cwd else None, stdout=stream, stderr=subprocess.STDOUT, check=False,
                                           env=dict(environment) if environment is not None else None)
                return ProcessResult(return_code=completed.returncode)
            except (FileNotFoundError, PermissionError) as error:
                stream.write(f"실행 파일을 띄우지 못했다: {list_argument[0]} ({error})\n".encode("utf-8"))
                return ProcessResult(return_code=-1, launched=False)
    try:
        if timeout_seconds is not None:
            return _run_captured_with_deadline(list_argument, cwd, environment, timeout_seconds, capture, input_text)
        completed = subprocess.run(list_argument, cwd=str(cwd) if cwd else None, capture_output=capture, input=input_text,
                                   encoding="utf-8", errors="replace", check=False, env=dict(environment) if environment is not None else None)
        return ProcessResult(return_code=completed.returncode, stdout=completed.stdout or "", stderr=completed.stderr or "")
    except (FileNotFoundError, PermissionError) as error:
        return ProcessResult(return_code=-1, stderr=f"실행 파일을 띄우지 못했다: {list_argument[0]} ({error})", launched=False)


def _run_line_by_line(list_argument: list[str], cwd: Path | None, environment: Mapping[str, str] | None, on_line: Callable[[str], None], log: Path | None,
                      timeout_seconds: float | None, cancellation: CancellationToken | None) -> ProcessResult:
    """출력을 줄마다 @p on_line 에 넘기는 `run_process`. 시한을 넘기면 자식 트리를 끝낸다."""
    has_timed_out = threading.Event()
    with (open(log, "wb") if log is not None else contextlib.nullcontext()) as stream:
        try:
            process = spawn_process(list_argument, cwd=cwd, environment=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    start_new_session=(cancellation is not None or timeout_seconds is not None) and not is_windows_host())
        except (FileNotFoundError, PermissionError) as error:
            reason = f"실행 파일을 띄우지 못했다: {list_argument[0]} ({error})"
            if stream is not None:
                stream.write(f"{reason}\n".encode("utf-8"))
            return ProcessResult(return_code=-1, stderr=reason, launched=False)
        timer = threading.Timer(timeout_seconds or 0.0, lambda: (has_timed_out.set(), kill_process_tree(process)))
        timer.daemon = True
        with process, (cancellation.track(process) if cancellation is not None else contextlib.nullcontext()):
            if timeout_seconds is not None:
                timer.start()
            try:
                for raw in process.stdout:
                    if stream is not None:
                        stream.write(raw)
                        stream.flush()
                    on_line(raw.decode("utf-8", "replace").rstrip("\r\n"))
                process.wait()
            except BaseException:
                kill_process_tree(process)   # on_line 의 예외 · Ctrl+C 로 나가면 Popen.__exit__ 가 살아 있는 자식을 끝없이 기다린다
                raise
            finally:
                timer.cancel()
    if has_timed_out.is_set():
        return ProcessResult(return_code=-1, stderr=f"{timeout_seconds} 초를 넘겼다", timed_out=True)
    return ProcessResult(return_code=process.returncode, cancelled=cancellation is not None and cancellation.is_cancelled)


KILL_GRACE_SECONDS = 10.0
"""트리를 끝낸 뒤 남은 출력을 거두는 시한. 트리 밖으로 벗어난 자손(작업 개체를 깨고 나간 손자)이 파이프를 쥐었으면 그 뒤로는 기다리지 않는다."""


def _wait_or_kill_tree(process: subprocess.Popen[bytes], timeout_seconds: float) -> bool:
    """@p timeout_seconds 안에 끝나면 거짓. 넘기면 자식 트리를 끝내고(`kill_process_tree`) 참이다. 출력을 파일로 보낸 자식에 쓴다(파이프는 `communicate` 가 비운다)."""
    try:
        process.wait(timeout=timeout_seconds)
        return False
    except subprocess.TimeoutExpired:
        kill_process_tree(process)
        process.wait()
        return True


def _decode_text(data: bytes | None) -> str:
    """`subprocess.run( encoding="utf-8", errors="replace" )` 과 같은 글 — 줄 끝은 `\\n` 하나로 접는다(텍스트 모드의 보편 줄바꿈)."""
    return data.decode("utf-8", "replace").replace("\r\n", "\n").replace("\r", "\n") if data else ""


def _run_captured_with_deadline(list_argument: list[str], cwd: Path | None, environment: Mapping[str, str] | None, timeout_seconds: float, capture: bool,
                                input_text: str | None) -> ProcessResult:
    """
    시한이 있는 `run_process`(로그 파일 없이). 시한을 넘기면 자식 트리를 끝낸다.
    `subprocess.run( timeout= )` 은 직계 자식만 끝내고 파이프를 끝까지 읽어, 출력을 물려받은 손자가 살아 있으면 시한이 지나도 돌아오지 않았다(Windows).
    """
    pipe = subprocess.PIPE if capture else None
    process = spawn_process(list_argument, cwd=cwd, environment=environment, stdin=subprocess.PIPE if input_text is not None else None, stdout=pipe, stderr=pipe,
                            start_new_session=not is_windows_host())
    data = input_text.encode("utf-8") if input_text is not None else None
    try:
        out, err = process.communicate(data, timeout=timeout_seconds)
    except subprocess.TimeoutExpired:
        kill_process_tree(process)
        try:
            out, _ = process.communicate(timeout=KILL_GRACE_SECONDS)
        except subprocess.TimeoutExpired:
            out = b""   # 파이프는 닫지 않고 둔다 — 아직 읽는 스레드와 닫기가 파일 잠금을 다투면 여기서 멈춘다
        process.wait()
        return ProcessResult(return_code=-1, stdout=_decode_text(out), stderr=f"{timeout_seconds} 초를 넘겼다", timed_out=True)
    return ProcessResult(return_code=process.returncode, stdout=_decode_text(out), stderr=_decode_text(err))


# ------------------------------------------------------------------------------
# 스크립트가 여러 파일 · 작업을 동시에 처리할 때 쓰는 한 자리. 워커 수 정책과 결과 차례가 스크립트마다 갈리지 않게 한다.
#
# 스레드(`map_in_threads`)가 기본이다. 자식 프로세스를 기다리는 일(clang-tidy · 구문 검사 · 셰이더 컴파일 · 테스트 실행)은 GIL 을 놓고 기다리고,
# 파일 읽기와 정규식이 대부분인 일은 프로세스 기동 · 피클 비용이 이득을 넘는다(린트 전체를 파일마다 `ProcessPoolExecutor` 로 넘기면 5.3 s 가 9.4 s).
# 예외는 파일마다 파이썬 정규식을 오래 돌리는 일이다. GIL 때문에 스레드로는 겹치지 않아 `flat_map_in_processes` 가 코어 수만큼의 덩어리로 넘긴다
# (7.5 s → 2.25 s, 6 코어). 프로세스로 바꾸자고 하기 전에 같은 작업으로 재 볼 것.
# ------------------------------------------------------------------------------
# concurrent.futures · multiprocessing 은 풀을 띄우는 함수 안에서만 import 한다. 이 모듈을 머리에서 부르는 린트는 커밋 훅마다 풀 없이 끝나는데
# 두 모듈 import 가 그 훅의 import 시간에서 가장 컸다(-X importtime).
TItem = TypeVar("TItem")
TResult = TypeVar("TResult")

# 자식 프로세스를 띄우는 작업의 워커 상한. 그쪽이 코어를 쓰므로 코어 수를 넘지 않는다.
MAX_PROCESS_WORKERS = 16


def _get_process_worker_count(item_count: int | None = None) -> int:
    """자식 프로세스를 띄우는 작업용 워커 수. 항목이 워커보다 적으면 그만큼만 띄운다."""
    workers = min(MAX_PROCESS_WORKERS, os.cpu_count() or 4)
    if item_count is not None:
        workers = max(1, min(workers, item_count))
    return workers


def map_in_threads(function: Callable[[TItem], TResult], list_item: Iterable[TItem], workers: int) -> Iterator[TResult]:
    """@p list_item 마다 @p function 을 스레드 @p workers 개로 돌려 결과를 입력 차례대로 내준다. 예외는 그 항목 차례에 그대로 올라온다.

    중간에 그만 받아도(생성기를 닫아도) 이미 넣은 항목은 끝까지 돈다. 자식 프로세스를 반만 죽이는 것보다 낫다."""
    import concurrent.futures
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        yield from pool.map(function, list_item)


#: 프로세스 하나가 맡을 최소 항목 수. 이보다 적으면 그만큼 적게 띄우고, 한 개면 띄우지 않는다. 윈도우에서 프로세스를 띄우고
#: 스크립트를 다시 import 하는 데 0.3 s 가량 들어, 셀프테스트처럼 파일 몇 개짜리 훑기가 그 값을 치르지 않게 한다.
MIN_ITEMS_PER_PROCESS = 64


def _run_chunk(worker: Callable[[TItem], Iterable[TResult]],
               list_indexed_item: list[tuple[int, TItem]]) -> list[tuple[int, list[TResult]]]:
    """자식 프로세스에서 덩어리 하나를 돈다. 순서를 되돌리려고 항목의 자리를 같이 돌려준다."""
    return [(index, list(worker(item) or ())) for index, item in list_indexed_item]


def _exit_with_parent() -> None:
    """부모가 강제로 끝나면 이 자식도 끝낸다. 풀의 자식은 부모의 죽음을 모르고 파이프를 쥔 채 남는다."""
    import multiprocessing
    parent = multiprocessing.parent_process()
    if parent is not None:
        threading.Thread(target=lambda: (parent.join(), os._exit(1)), daemon=True).start()


def flat_map_in_processes(
    worker: Callable[[TItem], Iterable[TResult]],
    items: Sequence[TItem],
    *,
    worker_count: int | None = None,
    items_per_process: int = MIN_ITEMS_PER_PROCESS,
) -> list[TResult]:
    """
    `items` 를 프로세스로 나눠 처리하고 각 결과(목록)를 항목 순서대로 이어 붙여 돌려준다.

    파일마다 파이썬 정규식을 오래 돌리는 일(CPU)에 쓴다. 항목을 코어 수만큼의 덩어리로 나눠 넘기므로 프로세스 기동 · 피클은 그만큼만 든다(모듈 머리말 참고).

    - `worker` 와 항목 · 결과는 피클할 수 있어야 한다: 모듈 최상위 함수(인자를 묶으려면 `functools.partial`)와 그 모듈의 타입.
      스크립트로 직접 돌리는 파일의 함수라면 그 스크립트가 `if __name__ == "__main__":` 으로 진입점을 막아 두어야 한다(자식이
      같은 파일을 다시 import 한다).
    - 항목이 @p items_per_process(기본 `MIN_ITEMS_PER_PROCESS`)의 두 배보다 적으면 프로세스를 띄우지 않고 이 프로세스에서 돈다. 항목 하나가 몇 초면 1 을 준다.
    """
    list_item = list(items)
    if worker_count is None:
        worker_count = _get_process_worker_count(max(1, len(list_item) // items_per_process))
    if worker_count <= 1 or len(list_item) < 2 * items_per_process:
        return [result for item in list_item for result in (worker(item) or ())]

    import concurrent.futures
    list_chunk = [[(index, list_item[index]) for index in range(start, len(list_item), worker_count)] for start in range(worker_count)]
    with concurrent.futures.ProcessPoolExecutor(max_workers=worker_count, initializer=_exit_with_parent) as pool:
        list_indexed = [pair for chunk_result in pool.map(_run_chunk, [worker] * worker_count, list_chunk) for pair in chunk_result]
    list_indexed.sort(key=lambda pair: pair[0])
    return [result for _, list_result in list_indexed for result in list_result]


def run_until_non_zero(worker: Callable[[TItem], int], items: Sequence[TItem], *, worker_count: int | None = None) -> int:
    """`items` 를 동시에 처리하다 입력 차례로 처음 나온 0 아닌 결과를 돌려준다(전부 0 이면 0). 자식 프로세스를 띄우는 배치용이라 워커 수 기본값이 `_get_process_worker_count` 다."""
    for result_code in map_in_threads(worker, items, worker_count if worker_count is not None else _get_process_worker_count(len(items))):
        if result_code != 0:
            return result_code
    return ExitCode.PASSED
