"""
Scripts/common/command_output.py

명령의 출력 하나 — 문제 줄의 꼴(`Problem`)과, 화면에 낼 것과 로그 파일에만 둘 것을 가르는 창구(`output`).

화면에는 진행률 · `error` 문제 · 끝 요약 한 줄만 나온다. 나머지는 모두 `build/Logs/<명령>.log` 다. 언리얼 AutomationTool 이 전체 로그를 파일에 두고 콘솔을 요약하는 것과 같다.

- `problem` : 고칠 것 하나. 화면에는 `error` 만 30 줄까지, `warning` 은 끝 요약에 수만 나온다.
- `progress` : 터미널이면 한 줄을 덮어쓴다. 파이프 · CI 에는 찍지 않는다(상태는 로그 끝에 있다).
- `step` : 단계가 여럿인 명령이 단계 하나를 끝낸 줄. 파이프에도 남는다.
- `detail` : 로그에만.
- `add_summary` : 끝 요약에 붙일 짧은 글(`규칙 40개`).
- `result` : 다른 프로그램이 읽는 약속한 줄(`WINDOWS_OK=…`). 글자 그대로 맨 끝, 요약 뒤에 나온다.
- `data` : 표준 출력 자체가 산출물인 글(`--list` · 표 · 에디터가 읽는 진행 줄). 곧바로 나온다.
- `run_child` : 자식의 출력을 로그로 보내고 문제 줄만 `problem` 으로 올린다.

로그 파일은 입구(`Scripts/__main__.py`)가 띄운 명령만 쓴다. 테스트처럼 클래스를 직접 부르거나, `--verbose` 나 환경 변수 `SW_SCRIPT_OUTPUT=full`(부모가 출력을 제 로그로 받을 때 건다)이면
모두 표준 출력에 쓰고 로그 파일을 만들지 않는다.

입구와 생성기가 모두 이 모듈을 읽으므로 import 를 가볍게 둔다(명령 하나가 느려지면 모든 빌드가 느려진다).
"""

from __future__ import annotations

import contextlib
import enum
import os
import re
import shutil
import sys
import threading
import time
import unicodedata
from pathlib import Path
from typing import IO, Iterable, Iterator, Mapping, NamedTuple, Sequence

from common.project_constants import DIR_BUILD
from common.project_paths import get_project_root
from common.run_process import ProcessResult, run_process, spawn_process

OUTPUT_VARIABLE = "SW_SCRIPT_OUTPUT"   # 이 값이 `full` 이면 로그 파일 없이 모두 표준 출력에 쓴다
OUTPUT_FULL = "full"
FIX_HEAD = "  고치기: "
DIR_LOGS = f"{DIR_BUILD}/Logs"
MAX_SHOWN_PROBLEMS = 30
MAX_SHOWN_LENGTH = 1000   # VS Code 터미널은 2,000 자를 넘는 줄에서 링크를 찾지 않는다(terminalLinkParsing.ts)

# 문제 줄을 읽는 정규식 둘 — `.vscode/tasks.json` 의 문제 찾기(problemMatcher)와 같은 글이다(테스트 `Scripts.CommandOutput` 이 견준다).
# 콜론 꼴은 우리 도구와 clang, 괄호 꼴은 clang-cl · FXC 다. 줄 번호의 묶음 번호가 달라 하나로 합칠 수 없다.
COLON_PATTERN = r'^((?:[A-Za-z]:)?[^\s\[\]:*?"<>|][^\[\]:*?"<>|]*):(\d+)(?::(\d+))?: (?:fatal )?(error|warning|note): (.*?)(?: \[([^\]]+)\])?$'
PAREN_PATTERN = r'^((?:[A-Za-z]:)?[^\s\[\]:*?"<>|][^\[\]:*?"<>|]*)\((\d+)(?:,(\d+))?[^)]*\): (?:fatal )?(error|warning|note)[^:]*: (.*?)(?: \[([^\]]+)\])?$'
_PROBLEM_LINES = (re.compile(COLON_PATTERN), re.compile(PAREN_PATTERN))
_NO_PATH_LINE = re.compile(r"^(?:[\w.+-]+: )?(?:fatal )?(error|warning): (.*?)(?: \[([^\]]+)\])?$")   # 파일이 없는 문제와 링커(`lld-link: error: …`)
STEP_LINE = re.compile(r"^\[(\d+)/(\d+)\] ")          # ninja 와 우리 명령의 단계 줄
_APP_ERROR_LINE = re.compile(r"\] \[Error\] (?:[^-]*- )?")           # App · 쿠커의 오류 로그 줄
_SUSPICIOUS_LINE = re.compile(r"\berror\b|FAILED", re.IGNORECASE)


class Severity(enum.StrEnum):
    """문제 줄의 심각도 — VS Code 의 문제 찾기가 이 낱말을 읽는다."""

    ERROR = "error"
    WARNING = "warning"
    NOTE = "note"


class Problem(NamedTuple):
    """
    고칠 것 하나 — 줄 꼴은 `<경로>:<줄>[:<칸>]: <심각도>: <글> [<코드>]` 다. 튜플이라 JSON 으로 기억한 판정(`repo_index.remember_result`)을 `Problem(*줄)` 로 되살린다.

    - `path` : 저장소 안이면 저장소 기준, 밖이면 절대. 가리킬 파일이 없으면 빈 글.
    - `line` : 1 부터. 파일 전체의 문제면 1.
    - `column` : 0 은 모름.
    - `code` : 린트 규칙 id · 경고 이름 · 테스트 이름.
    - `fix` : 고치는 명령이나 할 일. 다음 줄에 찍는다.
    """

    message: str
    path: str = ""
    line: int = 1
    column: int = 0
    severity: Severity = Severity.ERROR
    code: str = ""
    fix: str = ""

    def format(self) -> str:
        """문제 줄. 글이 여러 줄이면 둘째 줄부터 들여 쓴다(문제 찾기는 줄 처음의 경로만 읽는다)."""
        head, *list_rest = self.message.strip().splitlines() or [""]
        place = f"{self.path}:{self.line}{f':{self.column}' if self.column else ''}: " if self.path else ""
        return "\n".join([f"{place}{self.severity}: {head}{f' [{self.code}]' if self.code else ''}", *(f"  {line}" for line in list_rest)])

    def __str__(self) -> str:
        return self.format()

    @classmethod
    def parse(cls, line: str) -> Problem | None:
        """도구가 찍은 문제 줄 — 콜론 꼴(clang · 우리 도구), 괄호 꼴(clang-cl · FXC), 파일 없는 꼴(링커). 아니면 None."""
        for pattern in _PROBLEM_LINES:
            if match := pattern.match(line):
                path, number, column, severity, message, code = match.groups()
                return cls(message, path.replace("\\", "/"), int(number), int(column or 0), Severity(severity), code or "")
        if match := _NO_PATH_LINE.match(line):
            return cls(match[2], severity=Severity(match[1]), code=match[3] or "")
        return None


def format_duration(seconds: float) -> str:
    whole = int(round(seconds))
    hours, rest = divmod(whole, 3600)
    minutes, secs = divmod(rest, 60)
    return f"{hours}시간 {minutes:02d}분" if hours else f"{minutes}분 {secs:02d}초" if minutes else f"{secs}초"


def format_remaining(done: int, total: int, elapsed_seconds: float) -> str:
    """남은 시간 어림 — 끝난 것의 평균 × 남은 수. 끝난 것이 없거나 다 끝났으면 빈 글."""
    return format_duration(elapsed_seconds / done * (total - done)) if 0 < done < total else ""


def format_table_row(cells: Iterable[str]) -> str:
    """markdown 표의 한 줄. 칸이 표를 깨지 않게 줄 바꿈은 빈칸으로 잇고 `|` 는 벗어난다."""
    escaped = (" ".join(cell.splitlines()).replace("|", "\\|") for cell in cells)
    return f"| {' | '.join(escaped)} |"


def _measure_width(text: str) -> int:
    """터미널 칸 수 — 한글은 두 칸이다."""
    return sum(2 if unicodedata.east_asian_width(character) in "WF" else 1 for character in text)


def _clip_to_width(text: str, width: int) -> str:
    used = 0
    for index, character in enumerate(text):
        used += _measure_width(character)
        if used > width:
            return text[:index]
    return text


def read_log_problems(path: Path) -> list[Problem]:
    """명령이 쓴 로그 파일의 문제 줄 — 같은 줄은 한 번만(헤더의 경고는 TU 마다 나온다). 다음 줄이 `고치기:` 면 그 문제에 붙인다."""
    list_line = path.read_bytes().decode("utf-8", "replace").splitlines() if path.is_file() else []
    list_problem = (problem._replace(fix=following.removeprefix(FIX_HEAD) if following.startswith(FIX_HEAD) else "")
                    for line, following in zip(list_line, [*list_line[1:], ""]) if (problem := Problem.parse(line)) is not None)
    return list(dict.fromkeys(list_problem))


def describe_build_failure(log: Path) -> str:
    """진 빌드를 말하는 한 줄 — @p log 의 첫 `error` 문제 줄, 없으면 `FAILED` 가 든 첫 줄(ninja)."""
    if first := next((problem for problem in read_log_problems(log) if problem.severity == Severity.ERROR), None):
        return first.format()
    list_line = log.read_bytes().decode("utf-8", "replace").splitlines() if log.is_file() else []
    return next((line for line in list_line if "FAILED" in line), "빌드가 졌다")


class CommandOutput:
    """프로세스의 출력 창구 하나(`output`). 갈래 스레드와 안에서 부른 명령도 바깥 명령의 것을 함께 쓴다."""

    def __init__(self) -> None:
        self._lock = threading.RLock()
        self._local = threading.local()
        self._is_entry = False          # 입구가 띄운 프로세스인가
        self._screen: IO[str] | None = None   # 시작한 명령의 화면. 시작하지 않았으면 그때의 sys.stdout 이다
        self._reset("")

    def _reset(self, name: str) -> None:
        self._name = name
        self._is_quiet = False
        self._started_at = time.monotonic()
        self._log: IO[str] | None = None
        self._log_path = ""
        self._log_line_count = 0
        self._lock_file: IO[bytes] | None = None
        self._progress_width = 0
        self._progress_logged_at = 0.0
        self._path_prefix = ""
        self._has_detail = False
        self._is_relayed = False
        self._error_count = 0
        self._warning_count = 0
        self._set_fix: set[str] = set()
        self._list_summary: list[str] = []
        self._list_result: list[str] = []

    # --- 명령의 시작과 끝 (`Command.main` 만 부른다) ------------------------------------------------------------------------------

    def enable(self) -> None:
        """이 프로세스는 입구가 띄웠다 — 이것을 부르지 않은 프로세스(테스트)는 로그 파일을 만들지 않고 모두 표준 출력에 쓴다."""
        self._is_entry = True

    @property
    def is_started(self) -> bool:
        return self._screen is not None

    def start(self, name: str, verbose: bool) -> bool:
        """바깥 명령이면 시작하고 참. 안에서 부른 명령(`preflight` 의 기록 명령)은 바깥 것을 함께 쓰므로 거짓이다."""
        if not self._is_entry or self.is_started:
            return False
        if verbose:
            os.environ[OUTPUT_VARIABLE] = OUTPUT_FULL   # 자식 명령도 함께 펼친다
        self._reset(name)
        self._screen = sys.stdout
        self._is_quiet = os.environ.get(OUTPUT_VARIABLE) != OUTPUT_FULL
        if self._is_quiet and Path.cwd() != get_project_root():   # 터미널의 상대 경로 링크는 지금 폴더에서 찾는다
            self._path_prefix = f"{get_project_root().as_posix()}/"
        return True

    def finish(self, succeeded: bool) -> None:
        """끝 요약 한 줄과 약속한 결과 줄. 통과했고 남긴 것이 없으면 아무것도 찍지 않는다(빌드마다 도는 생성기가 줄을 쌓지 않는다)."""
        with self._lock:
            hidden = self._error_count - MAX_SHOWN_PROBLEMS
            if self._is_quiet and hidden > 0:
                self._write_screen(f"외 {hidden} 건")
            if not self._is_relayed and (not succeeded or self._has_detail or self._list_summary):
                list_part = [f"{self._name} {'통과' if succeeded else '실패'} {format_duration(time.monotonic() - self._started_at)}", *self._list_summary]
                list_part += [f"문제 {self._error_count}"] if self._error_count else []
                list_part += [f"경고 {self._warning_count}"] if self._warning_count else []
                list_part += [f"로그 {self._path_prefix}{self._log_path}"] if self._log_path else []
                self._write_both(" · ".join(list_part))
            for line in self._list_result:
                self._write_both(line)
            self._clear_progress()
            self._close_log()
            self._screen = None
            self._reset("")

    @contextlib.contextmanager
    def nest(self) -> Iterator[None]:
        """안에서 부른 명령이 도는 동안 — 그 명령의 요약 글(`add_summary`)과 단계 줄(`step`)은 바깥 명령의 것이 아니라 로그로 보낸다."""
        depth = self._nested_depth
        self._local.depth = depth + 1
        try:
            yield
        finally:
            self._local.depth = depth

    @property
    def _nested_depth(self) -> int:
        return getattr(self._local, "depth", 0)

    # --- 명령이 쓰는 것 ---------------------------------------------------------------------------------------------------------

    def problem(self, problem: Problem) -> None:
        with self._lock:
            problem = problem._replace(path=self._normalize_path(problem.path))
            has_new_fix = bool(problem.fix) and problem.fix not in self._set_fix
            self._set_fix.add(problem.fix)
            fix_line = f"\n{FIX_HEAD}{problem.fix}" if has_new_fix else ""
            self._error_count += problem.severity == Severity.ERROR
            self._warning_count += problem.severity == Severity.WARNING
            self._write_log(problem.format() + fix_line)
            if not self._is_quiet:
                self._write_screen(problem.format() + fix_line)
            elif problem.severity == Severity.ERROR and self._error_count <= MAX_SHOWN_PROBLEMS:
                shown = problem if not problem.path or Path(problem.path).is_absolute() else problem._replace(path=self._path_prefix + problem.path)
                self._write_screen("\n".join(line if len(line) <= MAX_SHOWN_LENGTH else f"{line[:MAX_SHOWN_LENGTH]}… (로그 참고)" for line in (shown.format() + fix_line).splitlines()))

    def progress(self, done: int, total: int, what: str) -> None:
        with self._lock:
            line = f"[{done}/{total}] {what}"
            now = time.monotonic()
            if done == total or now - self._progress_logged_at >= 1.0:   # 빌드는 줄이 수천 개다 — 로그에는 도는 중인 것만 알게 1 초에 한 줄
                self._progress_logged_at = now
                self._write_log(f"[{time.strftime('%H:%M:%S')}] {line}")
            if not self._is_quiet:
                self._write_screen(line)
            else:
                self._draw_progress(line)

    def step(self, text: str) -> None:
        if self._nested_depth:
            self.detail(text)
            return
        with self._lock:
            self._write_both(text)

    def detail(self, text: str) -> None:
        with self._lock:
            self._has_detail = True
            self._write_log(text)
            if not self._is_quiet:
                self._write_screen(text)

    def add_summary(self, text: str) -> None:
        if self._nested_depth or not self.is_started:
            self.detail(text)
            return
        with self._lock:
            self._list_summary.append(text)

    def result(self, line: str) -> None:
        with self._lock:
            if self.is_started:
                self._list_result.append(line)
            else:
                self._write_screen(line)

    def data(self, text: str) -> None:
        with self._lock:
            self._write_screen(text)

    def run_child(self, command: Sequence[str | Path], *, cwd: Path | None = None, environment: Mapping[str, str] | None = None,
                  timeout_seconds: float | None = None, fix: str = "") -> ProcessResult:
        """자식을 끝까지 돌린다. 출력은 로그로 가고 문제 줄만 화면에 오른다. 문제 줄 없이 졌으면 App 의 오류 로그를(없으면 오류로 보이는 첫 줄, 그것도 없으면 마지막 줄) 문제로 낸다.
        @p fix 는 자식이 낸 문제마다 붙일 고치는 명령이다."""
        has_error = False
        map_app_error: dict[str, int] = {}   # 오류 로그의 글 → 로그의 줄 번호
        suspect: tuple[str, int] | None = None
        last = ("", 0)

        def read_line(line: str) -> None:
            nonlocal has_error, suspect, last
            if (problem := Problem.parse(line)) is not None:
                self.problem(problem._replace(fix=fix))
                has_error |= problem.severity == Severity.ERROR
                return
            with self._lock:
                self.detail(line)
                number = self._log_line_count
                if STEP_LINE.match(line):
                    self._draw_progress(line)
            if line.strip():
                last = (line.strip(), number)
                suspect = suspect or (last if _SUSPICIOUS_LINE.search(line) else None)
                if app_error := _APP_ERROR_LINE.search(line):
                    map_app_error.setdefault(line[app_error.end():], number)

        result = run_process(command, cwd=cwd, timeout_seconds=timeout_seconds, on_line=read_line,
                             environment={**(os.environ if environment is None else environment), OUTPUT_VARIABLE: OUTPUT_FULL})
        if not result.succeeded and not has_error and map_app_error:
            for text, number in map_app_error.items():
                self.problem(Problem(text, self._log_path, number, fix=fix))
        elif not result.succeeded and not has_error:
            text, number = suspect or last
            reason = result.stderr or text or "아무것도 찍지 않았다"
            self.problem(Problem(f"{Path(str(command[0])).name} 종료 코드 {result.return_code}: {reason}", self._log_path, max(number, 1), fix=fix))
        return result

    def relay_child(self, command: Sequence[str | Path], environment: Mapping[str, str]) -> int:
        """이 명령을 다른 기계(WSL)에서 이어 도는 자식 — 화면을 그대로 물려준다. 문제 · 요약 · 로그 파일은 자식의 것 하나다."""
        self._is_relayed = True
        return spawn_process(command, environment=environment).wait()

    # --- 안쪽 ------------------------------------------------------------------------------------------------------------------

    def _normalize_path(self, path: str) -> str:
        path = path.replace("\\", "/")
        root = f"{get_project_root().as_posix()}/"
        return path[len(root):] if path.lower().startswith(root.lower()) else path

    def _clear_progress(self) -> None:
        # ANSI 이스케이프 없이 지운다 — Windows 콘솔 모드를 바꾸지 않아도 된다
        if self._progress_width:
            self._screen.write("\r" + " " * self._progress_width + "\r")
            self._progress_width = 0

    def _draw_progress(self, line: str) -> None:
        if self._is_quiet and self._screen.isatty():
            self._clear_progress()
            text = _clip_to_width(line, shutil.get_terminal_size().columns - 1)
            self._progress_width = _measure_width(text)
            self._screen.write(text)
            self._screen.flush()

    def _write_screen(self, text: str) -> None:
        screen = self._screen or sys.stdout
        self._clear_progress()
        screen.write(f"{text}\n")
        screen.flush()

    def _write_both(self, text: str) -> None:
        self._write_log(text)
        self._write_screen(text)

    def _write_log(self, text: str) -> None:
        if not self._is_quiet:
            return
        if self._log is None:
            self._open_log()
        self._log.write(f"{text}\n")
        self._log.flush()   # 도는 중의 상태를 로그 끝에서 읽는다
        self._log_line_count += text.count("\n") + 1

    def _open_log(self) -> None:
        """`build/Logs/<명령>.log` 를 새로 쓴다. 같은 명령이 겹쳐 돌면 뒤에 온 쪽은 `<명령>.<pid>.log` 다. 로그를 잠그면 도는 동안 남이 읽지 못해(Windows) 잠금 파일을 따로 둔다."""
        from common.file_store import try_lock_file   # 적을 것이 있는 명령만 — 이 모듈은 해시 · 임시 파일 모듈까지 끌고 온다
        folder = get_project_root() / DIR_LOGS
        folder.mkdir(parents=True, exist_ok=True)
        self._lock_file = open(folder / f"{self._name}.lock", "ab")
        is_owner = try_lock_file(self._lock_file)
        if not is_owner:
            self._lock_file.close()
            self._lock_file = None
        else:
            for stale in folder.glob(f"{self._name}.*.log"):   # 겹쳐 돌던 실행의 것 — 아직 도는 것은 지워지지 않는다(Windows 는 열린 파일을 지우지 못한다)
                with contextlib.suppress(OSError):
                    stale.unlink()
        file_name = f"{self._name}.log" if is_owner else f"{self._name}.{os.getpid()}.log"
        self._log = open(folder / file_name, "w", encoding="utf-8", errors="replace", newline="\n")
        self._log_path = f"{DIR_LOGS}/{file_name}"

    def _close_log(self) -> None:
        if self._log is not None:
            self._log.close()
        if self._lock_file is not None:
            self._lock_file.close()   # 닫으면 잠금도 풀린다


output = CommandOutput()
