"""
자식 프로세스 하나를 돌리는 자리 — git · clang-format · 빌드 도구를 띄우는 스크립트가 이것을 쓴다.

모양을 하나로 두는 이유 둘:
- 디코딩 — `text=True` 만 주면 출력을 시스템 코드 페이지(cp949 · cp1252)로 읽는다. UTF-8 진단 · 한글 경로가 섞이면 도구가
  `UnicodeDecodeError` 로 죽거나(진단 대신 트레이스백) 글자가 깨진다. 여기서는 늘 UTF-8 · `errors="replace"` 다.
- 실패의 모양 — 실행 파일이 없으면(`FileNotFoundError`) · 시간이 넘으면(`TimeoutExpired`) 곳마다 다르게 죽었다. 여기서는 예외 대신
  `ProcessResult` 의 칸으로 돌려준다(부르는 쪽이 "못 띄웠다" 와 "띄웠는데 졌다" 를 가른다).

"""

from __future__ import annotations

import contextlib
import os
import signal
import subprocess
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import IO, Callable, Iterator, Mapping, Sequence

from common.host_platform import is_windows_host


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
    - `on_line` : `log` 와 함께만 — 로그에 쓰는 줄마다 부른다(긴 ctest 의 실패를 끝나기 전에 알린다). 제한 시간과 함께 쓸 수 없다.
    - `cancellation` : `log` 와 함께, 제한 시간 없이만. 끊기면 자식 트리를 끝내고 `cancelled` 를 참으로 돌려준다.
    - `environment` : 자식의 환경(없으면 이 프로세스의 것) — git 은 `git.run_git` 이 저장소 환경 변수를 뺀 것을 넘긴다.
    - `input_text` : 표준 입력에 UTF-8 로 넘길 글(`log` 없이만).
    """
    list_argument = [str(part) for part in command]
    if (on_line is not None or cancellation is not None) and (log is None or timeout_seconds is not None):
        raise ValueError("on_line · cancellation 은 log 와 함께, 제한 시간 없이만 쓴다")
    if input_text is not None and log is not None:
        raise ValueError("input_text 는 log 없이만 쓴다")
    if log is not None:
        log.parent.mkdir(parents=True, exist_ok=True)
        with open(log, "wb") as stream:
            try:
                if timeout_seconds is not None:
                    # 시한을 넘기면 자식 트리를 끝낸다 — 직계 자식만 끝내면 손자(시나리오 자식 App)가 남는다
                    with spawn_process(list_argument, cwd=cwd, environment=environment, stdout=stream, stderr=subprocess.STDOUT,
                                       start_new_session=not is_windows_host()) as process:
                        if _wait_or_kill_tree(process, timeout_seconds):
                            return ProcessResult(return_code=-1, timed_out=True)
                    return ProcessResult(return_code=process.returncode)
                if on_line is not None or cancellation is not None:
                    # POSIX 는 새 세션의 그룹 머리로 띄워 끊을 때 손자(clang-tidy 등)까지 그룹으로 끝낸다
                    with spawn_process(list_argument, cwd=cwd, environment=environment, stdout=subprocess.PIPE if on_line is not None else stream, stderr=subprocess.STDOUT,
                                       start_new_session=cancellation is not None and not is_windows_host()) as process, \
                            (cancellation.track(process) if cancellation is not None else contextlib.nullcontext()):
                        try:
                            for raw in process.stdout if on_line is not None else ():
                                stream.write(raw)
                                stream.flush()
                                on_line(raw.decode("utf-8", "replace").rstrip("\r\n"))
                            process.wait()
                        except BaseException:
                            kill_process_tree(process)   # on_line 의 예외 · Ctrl+C 로 나가면 Popen.__exit__ 가 살아 있는 자식을 끝없이 기다린다
                            raise
                    return ProcessResult(return_code=process.returncode, cancelled=cancellation is not None and cancellation.is_cancelled)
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
