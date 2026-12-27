#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/verify_record.py

묶음 검증(`preflight.sh`)의 통과 기록과 push 게이트. 기록은 메인 작업 폴더의 `build/` 에 둔다(빌드 · 검증은 그 폴더 하나).

- `build/Verify/stages.json`: 단계 → 마지막으로 통과한 sha. 다음 실행에서 그 sha 뒤 바뀐 파일이 모두 입력이 아닌 경로(`Scripts/verify/Verify.json` 의
  `_nonInputPaths`)면 그 단계를 건너뛴다. 거꾸로 적는 목록이다 — 단계마다 입력 경로를 적으면 git 밖 입력(도구 · 드라이버 · 임포트 산출물 · 셰이더 요청 기록)까지
  닫지 못해 빠진 경로가 "검증 안 된 단계 건너뛰기" 가 된다. 이 목록에서 빠뜨리면 더 돌 뿐이다(Bazel 은 샌드박스가 입력을 강제하지만 여기는 강제할 것이 없다).
  일부 단계만 읽지 않는 파일(부하 예산 표)은 `_stageNonInputPaths` 에 경로마다 건너뛸 단계를 적는다. push 게이트는 이 표를 보지 않는다.
  바뀐 파일만 보는 갈래(tidy · changed)의 범위 기준도 이 기록에서 고른다(`find_scope_base`).
- `build/Verify/ok`: Windows 단계가 모두 통과한 sha 한 줄. git `pre-push` 훅(`environment_setup/git_hooks.py`)이 보호 ref(`_verifiedPushRefs`)로 가는 sha 가 이것과 같은지(또는
  이것의 후손이고 그 뒤 바뀐 파일이 모두 `_nonInputPaths` 인지) 본다 — 스킬을 읽었다는 표지(도구 정책 훅)가 아니라 진짜 통과 기록을 본다. `--dry-run` 은 아무것도 적지 않는다(preflight.sh).
- 기록 JSON(stages · failed_tests · passed_items · load_groups)은 `_update_record` 하나로 고친다(잠금 + 임시 파일 원자 교체). 깨진 파일은 `_read_record` 가 까닭을 찍고 멈춘다.
- `build/Verify/failed_tests.json`: 기록 칸(`changed` · `cpu.server` · `gpu-release` · `linux`) → {진 커밋 sha, 진 이름(`changed` 는 못 끝낸 몫을 고른 파일 경로), `gpu-release` 는 통과가 유효한 체인 단계도}.
  다음 실행이 같은 단계에서 이어 돈다(`find_resume_point`): 진 커밋이 그 단계의 범위 기준(마지막 통과 커밋)의 자손이고 이 커밋의 조상이면 진 이름과 진 커밋 뒤 바뀐 것만 돈다.
  소스가 바뀌어도 통과한 항목은 다시 돌지 않는다(사용자 결정 2026-11-30: 묶음마다 전체를 돌지 않는다, 바뀐 소스가 깨뜨린 통과 항목은 다음 묶음의 증분 빌드 · 단위가 드러낸다).
  통과하면 칸을 지운다. 단계 하나가 지면 뒤 단계는 돌지 않으므로 그 단계의 통과한 하위 일은 진 커밋의 통과 기록으로 건너뛴다(`preflight_run._is_step_covered`).
- `build/Verify/passed_items.json`: changed 의 항목 → 통과한 입력의 해시(`item_inputs.py`). 해시가 같으면 어느 커밋 · 끊긴 실행이 적었든 다시 돌지 않는다.
- `build/Verify/load_groups.json`: 부하 묶음 → 미룬 수 · 진 표시 · 걸린 초(`LoadGroupRecord`). 진 표시는 `failed_tests.json` 과 달리 진 커밋이 조상인지 · `--full` 인지 보지 않고 통과할 때까지 남는다.

- `build/Verify/failures.jsonl` · `.md`: 이번 검증의 실패만 한 줄씩(단계 · 항목 · 백엔드 · 종류 · 까닭 · 로그 · 덤프 · 그 항목 하나만 다시 돌릴 명령). Linux 쪽(`linux_verify.py`)도 WSL 에서 같은 함수로 쓴다. 묶음 검증이 시작에서 비우고, 단계마다 실패가
  생기는 대로 `append_failures` 로 덧붙인다(`changed` 자식 프로세스도 같은 함수). 덧붙이기만 하는 JSON Lines 라 두 프로세스가 함께 써도 앞 줄을 덮지 않고, 죽은 실행도
  쓴 데까지 읽힌다(Buildkite annotation · GitHub Actions 의 job summary 자리). 읽기는 `verify-history failures [--new]`.
- 진행 줄 `[HH:MM:SS] [이름 n/전체] …`(`format_progress_line`) — 묶음 검증 출력과 `changed` 로그가 같은 꼴을 쓴다.

명령은 `verify-history` 의 skip · pass · clear · ok · failed · pre-push · failures 다(검증 기록과 테스트 이력을 한 명령에 둔다).
"""

from __future__ import annotations

import fnmatch
import functools
import json
import re
import sys
import threading
import time
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Callable, Iterable, Mapping, Sequence

from common.config_file import read_json
from common.key_tables import ReportKey  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from common.git import get_main_working_tree, list_changed_files, run_git  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from common.file_store import lock_shared_file, replace_text_atomically  # noqa: E402
from common.app_run import find_dump_path  # noqa: E402
from common.verify_config import read_verify_list, read_verify_list_table  # noqa: E402
from verify.history_store import QUARANTINE_PATH  # noqa: E402

VERIFY_FOLDER = Path("build") / "Verify"   # 묶음 검증의 기록 · 잠금 · 로그
STAGES_FILE = VERIFY_FOLDER / "stages.json"
OK_FILE = VERIFY_FOLDER / "ok"
FAILED_TESTS_FILE = VERIFY_FOLDER / "failed_tests.json"   # 기록 칸 → 진 커밋 · 진 테스트 이름(이어 돌기). 실패 요약(FAILURES_*)은 실행마다 비우고 이것은 다음 실행까지 남긴다
PASSED_ITEMS_FILE = VERIFY_FOLDER / "passed_items.json"
LOAD_GROUPS_FILE = VERIFY_FOLDER / "load_groups.json"
FAILURES_FILE = VERIFY_FOLDER / "failures.jsonl"
FAILURES_TABLE = VERIFY_FOLDER / "failures.md"
FAILURES_SEEN = VERIFY_FOLDER / "failures.seen"   # `failures --new` 가 마지막으로 보여 준 줄 수
FAILURES_HEAD = ("| 시각 | 단계 | 항목 | 백엔드 | 종류 | 까닭 | 로그 | 덤프 | 다시 돌릴 명령 |", "| --- | --- | --- | --- | --- | --- | --- | --- | --- |")
QUARANTINE_TABLE = QUARANTINE_PATH.as_posix()
MAX_REASON_LENGTH = 300
ZERO_SHA_CHARACTERS = frozenset("0")
LOG_FILE_ARGUMENT = re.compile(r"-log-file=\"?([^\"\s]+)")
_FAILURES_LOCK = threading.Lock()   # 갈래 스레드끼리 한 줄이 섞이지 않게(프로세스 사이는 줄 하나를 한 번에 쓰는 덧붙이기로 충분하다)


@dataclass(frozen=True)
class VerifyFailure:
    """실패 요약 한 줄."""

    stage: str
    item: str         # 시나리오 · ctest 항목 · 단위 케이스 · 갈래
    kind: str
    reason: str
    backend: str = ""
    log: str = ""
    dump: str = ""
    time: str = field(default_factory=lambda: time.strftime("%H:%M:%S"))
    rerun: str = ""   # 그 항목 하나만 다시 돌리는 명령(저장소 루트에서)

    @staticmethod
    def from_report(stage: str, report: dict, rerun: str = "") -> VerifyFailure:
        """
        편 시나리오 단계 보고 하나(`flatten_scenario_report` · 지은 `_make_crash_report`). 로그는 재현 명령의 `-log-file=`, 덤프는 그 로그의 크래시 보고 목록에서 읽는다.
        다시 돌릴 명령은 @p rerun, 없으면 보고의 재현 명령(그 시나리오 · 백엔드 하나를 띄우는 App 명령줄)이다.
        """
        reproduce = str(report.get(ReportKey.reproduce, ""))
        match = LOG_FILE_ARGUMENT.search(reproduce)
        log = match.group(1) if match else str(report.get(ReportKey.log, ""))   # 지은 Crash 보고(`_make_crash_report`)는 재현 명령 없이 자식 로그를 적는다
        return VerifyFailure(stage, str(report.get(ReportKey.name, "")), str(report.get(ReportKey.failureKind) or report.get(ReportKey.result, "")),
                             str(report.get(ReportKey.reason, "")), str(report.get(ReportKey.backend, "")), log, find_dump_path(log), rerun=rerun or reproduce)

    @staticmethod
    def from_quarantine_problems(stage: str, list_problem: Sequence[str]) -> list[VerifyFailure]:
        """격리 표(Quarantine.json) 검사의 문제 줄. 표를 고친 뒤 같은 검사는 `--dry-run` 이 몇 초 만에 다시 돈다."""
        return [VerifyFailure(stage, QUARANTINE_TABLE, "Quarantine", problem, log=QUARANTINE_TABLE, rerun="bash Scripts/verify/preflight.sh --dry-run")
                for problem in list_problem]

    def format_row(self) -> str:
        cells = (self.time, self.stage, self.item, self.backend or "-", self.kind, make_one_line(self.reason), self.log or "-", self.dump or "-", self.rerun or "-")
        return "| " + " | ".join(_make_table_cell(cell) for cell in cells) + " |"


@dataclass(frozen=True)
class LoadGroupRecord:
    """부하 묶음 하나(규모를 뺀 ctest 항목 이름)가 앞 실행들에서 남긴 것. 뜻과 쓰는 규칙은 `load_scope.py` 머리 글이다."""

    deferred: int = 1       # 판정까지 통과한 마지막 때 뒤로, 이 묶음을 미룬 채 load 가 통과한 수. 판정받은 적이 없으면 한 번 미룬 것으로 친다
    failed: bool = False
    seconds: Mapping[str, float] = field(default_factory=dict)   # 항목 → 마지막으로 통과한 ctest 의 초


def make_one_line(text: str, limit: int = MAX_REASON_LENGTH) -> str:
    line = text.strip().splitlines()[0] if text.strip() else ""
    return line if len(line) <= limit else line[: limit - 1] + "…"


def _make_table_cell(text: str) -> str:
    """표 칸 하나. 줄바꿈은 빈칸으로 잇고 `|` 는 이스케이프한다. 줄바꿈이 남으면 표의 줄이 갈라진다. 로그 경로 · 재실행 명령은 통째로 써야 해 자르지 않는다."""
    return " ".join(text.splitlines()).replace("|", "\\|")


def _read_seen_count(path: Path) -> int:
    """`failures --new` 가 지난번에 본 줄 수. 깨졌으면 그 파일과 까닭을 찍고 멈춘다(`_read_record` 와 같다). 0 으로 읽으면 본 줄을 다시 새것으로 찍는다."""
    if not path.is_file():
        return 0
    text = path.read_text(encoding="utf-8").strip()
    if not text.isdigit():
        raise CommandError(f"{path} 가 깨졌다(줄 수가 아니다: {text!r}) - 지우면 처음부터 다시 찍는다")
    return int(text)


def reset_failures(root: Path) -> None:
    """이번 검증의 실패 요약을 비운다(머리 줄만 남는다)."""
    (root / FAILURES_FILE).parent.mkdir(parents=True, exist_ok=True)
    (root / FAILURES_FILE).write_text("", encoding="utf-8")
    (root / FAILURES_TABLE).write_text("\n".join(FAILURES_HEAD) + "\n", encoding="utf-8")
    (root / FAILURES_SEEN).unlink(missing_ok=True)


def append_failures(root: Path, list_failure: Sequence[VerifyFailure]) -> None:
    """실패를 두 파일 끝에 덧붙인다. 표가 없으면(묶음 검증 밖에서 돈 changed) 머리 줄부터 쓴다."""
    if not list_failure:
        return
    with _FAILURES_LOCK:
        (root / FAILURES_FILE).parent.mkdir(parents=True, exist_ok=True)
        with open(root / FAILURES_FILE, "a", encoding="utf-8", newline="\n") as stream:
            stream.write("".join(json.dumps(asdict(failure), ensure_ascii=False) + "\n" for failure in list_failure))
        head = "" if (root / FAILURES_TABLE).is_file() else "\n".join(FAILURES_HEAD) + "\n"
        with open(root / FAILURES_TABLE, "a", encoding="utf-8", newline="\n") as stream:
            stream.write(head + "".join(failure.format_row() + "\n" for failure in list_failure))


def read_failures(root: Path) -> list[VerifyFailure]:
    """줄바꿈으로 끝난 줄만 읽는다 — 다른 프로세스가 쓰는 중인 마지막 줄은 다음에 읽는다."""
    path = root / FAILURES_FILE
    lines = path.read_text(encoding="utf-8").split("\n")[:-1] if path.is_file() else []
    return [VerifyFailure(**json.loads(line)) for line in lines if line.strip()]


def run_failures(project_root: Path, new_only: bool) -> int:
    """실패 요약을 찍는다. `new_only` 면 지난 `--new` 뒤에 덧붙은 줄만 찍고 본 줄 수를 적는다(검증이 도는 동안 되풀이해 부른다)."""
    main_tree = get_main_working_tree(project_root)
    list_failure = read_failures(main_tree)
    seen_path = main_tree / FAILURES_SEEN
    seen = _read_seen_count(seen_path) if new_only else 0
    list_shown = list_failure[seen:]
    for line in (*FAILURES_HEAD, *(failure.format_row() for failure in list_shown)) if list_shown else ():
        print(line)
    if new_only:
        seen_path.parent.mkdir(parents=True, exist_ok=True)
        replace_text_atomically(seen_path, str(len(list_failure)))   # 다른 `--new` 가 쓰는 도중의 빈 글을 읽지 않게
    print(f"실패 {len(list_failure)} 건{f' (새것 {len(list_shown)})' if new_only else ''} — {main_tree / FAILURES_TABLE}")
    return ExitCode.PASSED


def format_duration(seconds: float) -> str:
    whole = int(round(seconds))
    hours, rest = divmod(whole, 3600)
    minutes, secs = divmod(rest, 60)
    return f"{hours}시간 {minutes:02d}분" if hours else f"{minutes}분 {secs:02d}초" if minutes else f"{secs}초"


def format_remaining(done: int, total: int, elapsed_seconds: float) -> str:
    """남은 시간 어림 — 끝난 것의 평균 × 남은 수. 끝난 것이 없거나 다 끝났으면 빈 글."""
    return format_duration(elapsed_seconds / done * (total - done)) if 0 < done < total else ""


def format_progress_line(label: str, text: str) -> str:
    """`[HH:MM:SS] [이름 n/전체] 글` — 머리가 비면 시각만."""
    return f"[{time.strftime('%H:%M:%S')}] [{label}] {text}" if label else f"[{time.strftime('%H:%M:%S')}] {text}"


def is_non_input(path: str, list_prefix: Sequence[str]) -> bool:
    """`.md` 는 어느 폴더든 입력이 아니다(사용자 결정 2026-12-22: 문서는 검증 없이 push). `list_prefix` 의 줄은 `/` 로 끝나면 폴더, `*` 가 있으면 글롭, 아니면 파일 하나다."""
    return path.endswith(".md") or any(
        fnmatch.fnmatchcase(path, prefix) if "*" in prefix else path.startswith(prefix) if prefix.endswith("/") else path == prefix for prefix in list_prefix)


def find_input_changes(list_changed: Iterable[str], list_prefix: Sequence[str]) -> list[str]:
    """바뀐 파일 가운데 입력일 수 있는 것(목록 밖 — 모르는 경로는 입력으로 본다)."""
    return [path for path in list_changed if not is_non_input(path, list_prefix)]


def _read_record(path: Path) -> dict:
    """기록 JSON 하나(없으면 빈 것). 깨졌으면 그 파일과 까닭을 찍고 멈춘다. 빈 기록으로 읽으면 건너뛰기 · 재실행 판정이 말없이 바뀐다."""
    if not path.is_file():
        return {}
    try:
        return read_json(path)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise CommandError(f"{path} 가 깨졌다({error}) - 지우면 그 기록 없이 다시 돈다") from error


def _update_record(path: Path, change: Callable[[dict], None]) -> None:
    """기록 JSON 을 읽어 @p change 로 고치고 원자 교체로 쓴다. 뒤에서 도는 tidy 와 앞 단계가 같은 파일을 고치므로 읽기부터 쓰기까지 잠금 하나로 묶는다."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with lock_shared_file(path):
        value = _read_record(path)
        change(value)
        replace_text_atomically(path, json.dumps(value, indent=2, sort_keys=True) + "\n")


def read_stages(main_tree: Path) -> dict[str, str]:
    return _read_record(main_tree / STAGES_FILE)


@functools.lru_cache(maxsize=None)
def list_changed_between(project_root: Path, recorded: str, sha: str) -> tuple[str, ...]:
    """
    두 커밋 사이 바뀐 파일(`run_skip` 몫). 커밋 둘의 차이는 바뀌지 않으므로 프로세스 안에서 한 번만 묻는다. 묶음 검증은 하위 일마다 `skip` 을 이 프로세스에서
    부르고 기록 sha 는 몇 개뿐이라, 열세 번 물을 것을 세 번 묻는다. 못 견주면 RuntimeError(캐시에 남지 않는다).
    """
    return tuple(list_changed_files(project_root, recorded, sha))


def decide_skip(stage: str, sha: str, map_stage: dict[str, str], list_changed: Sequence[str] | None, list_prefix: Sequence[str]) -> tuple[bool, str]:
    """(건너뛰나, 까닭). `list_changed` 가 None 이면 기록한 sha 와 비교하지 못했다(지운 커밋 · 다른 저장소)."""
    recorded = map_stage.get(stage)
    if not recorded:
        return False, f"{stage}: 통과 기록이 없다"
    if recorded == sha:
        return True, f"{stage}: 이 커밋({sha[:10]})에서 이미 통과했다"
    if list_changed is None:
        return False, f"{stage}: 기록한 커밋 {recorded[:10]} 과 견주지 못했다"
    list_input = find_input_changes(list_changed, list_prefix)
    if list_input:
        return False, f"{stage}: {recorded[:10]} 뒤 입력이 바뀌었다({len(list_input)} 개 — 예: {list_input[0]})"
    return True, f"{stage}: {recorded[:10]} 에서 통과했고 그 뒤 입력이 아닌 경로만 바뀌었다({len(list_changed)} 개)"


def decide_scope_base(map_stage: dict[str, str], list_record: Sequence[str], fallback: str, sha: str, is_ancestor: Callable[[str, str], bool]) -> tuple[str, str]:
    """
    (변경 범위의 기준, 까닭). @p list_record 단계가 통과한 커밋 가운데 @p fallback 의 자손이고 @p sha 의 조상인 것에서 가장 새것, 없으면 @p fallback 이다.
    통과한 커밋까지 바뀐 파일은 그 단계가 이미 봤다. origin/main 을 기준으로 두면 push 가 밀린 만큼 범위가 커져 본 파일을 다시 본다
    (2026-11-29 325 커밋이 밀려 tidy 1556 TU · 헤더 단독 820 TU · std 컨테이너 1331 TU). CI 의 마지막 통과 커밋(last known good) 자리다.
    `is_ancestor(a, b)` 는 a 가 b 의 조상(같은 커밋 포함)인가.
    """
    list_valid = [recorded for recorded in dict.fromkeys(map_stage[record] for record in list_record if map_stage.get(record))
                  if is_ancestor(fallback, recorded) and is_ancestor(recorded, sha)]
    newest = next((recorded for recorded in list_valid if not any(other != recorded and is_ancestor(recorded, other) for other in list_valid)), None)
    if newest is None:
        return fallback, f"{'·'.join(list_record)} 통과 기록이 {fallback} 뒤 · 이 커밋 앞에 없다 - {fallback} 뒤를 본다"
    record = next(record for record in list_record if map_stage.get(record) == newest)
    return newest, f"{record} 가 {newest[:10]} 에서 통과했다 - 그 뒤 바뀐 것만 본다"


def find_scope_base(project_root: Path, sha: str, list_record: Sequence[str], fallback: str) -> tuple[str, str]:
    """`decide_scope_base` 를 기록 파일 · git 으로 부른다."""
    return decide_scope_base(read_stages(get_main_working_tree(project_root)), list_record, fallback, sha,
                             lambda ancestor, descendant: run_git(["merge-base", "--is-ancestor", ancestor, descendant], cwd=project_root).return_code == 0)


def read_failed_tests(main_tree: Path) -> dict[str, dict]:
    return _read_record(main_tree / FAILED_TESTS_FILE)


def list_resume_records(project_root: Path, sha: str, stage: str, floor: str) -> dict[str, tuple[str, tuple[str, ...]]]:
    """
    기록 칸 → (진 커밋, 진 이름). 칸 이름이 @p stage 이거나 `<stage>.` 로 시작하고, 진 이름이 있고, 진 커밋이 @p floor(그 단계의 범위 기준)의 자손이면서 @p sha 의 조상인 칸만이다
    (옛 실행의 기록은 잇지 않는다). 진 커밋까지는 그 단계가 이미 봤으니 다음 실행은 진 이름과 그 뒤 바뀐 것만 돈다. 소스가 바뀌어도 거절하지 않는다 —
    바뀐 소스가 깨뜨린 통과 항목은 다음 묶음의 증분 빌드 · 단위가 드러낸다(사용자 결정 2026-11-30).
    """
    def is_ancestor(ancestor: str, descendant: str) -> bool:
        return run_git(["merge-base", "--is-ancestor", ancestor, descendant], cwd=project_root).return_code == 0

    map_resume: dict[str, tuple[str, tuple[str, ...]]] = {}
    for record, failure in read_failed_tests(get_main_working_tree(project_root)).items():
        if (record == stage or record.startswith(f"{stage}.")) and failure.get("tests") and is_ancestor(floor, failure["sha"]) and is_ancestor(failure["sha"], sha):
            map_resume[record] = (failure["sha"], tuple(failure["tests"]))
    return map_resume


def find_resume_point(project_root: Path, sha: str, record: str, floor: str) -> tuple[str, tuple[str, ...]] | None:
    """`list_resume_records` 의 @p record 한 칸 — (진 커밋, 진 이름), 이어 돌 수 없으면 None."""
    return list_resume_records(project_root, sha, record, floor).get(record)


def read_passed_stages(project_root: Path, record: str, failed_sha: str) -> tuple[str, ...]:
    """
    기록 칸 @p record 가 @p failed_sha 에서 진 실행의 것이면 그때까지 통과가 유효한 체인 단계(`write_failed_tests`), 다른 커밋의 기록이면 빈 것이다.
    이어 돌 수 있는 커밋인지는 `find_resume_point` 가 먼저 본다 — 그 진 커밋을 넘긴다.
    """
    failure = read_failed_tests(get_main_working_tree(project_root)).get(record, {})
    return tuple(failure.get("passed_stages", ())) if failure.get("sha") == failed_sha else ()


def write_failed_tests(project_root: Path, stage: str, sha: str, list_test: Sequence[str], list_passed_stage: Sequence[str] = ()) -> int:
    """
    기록 칸의 진 테스트 이름을 적는다. 이름이 비면 그 칸을 지운다(통과).
    @p list_passed_stage 는 이 커밋까지 통과가 유효한 체인 단계(시나리오 경로)다 — 진 실행이 통과를 확인했거나, 앞선 통과가 덮어 그 실행의 범위에서 뺀 단계.
    진 이름과 같은 커밋에 묶여, 다음 실행이 진 체인에서 나머지 단계와 그 뒤 바뀐 것이 닿는 단계만 돈다(`gpu_scope.merge_pending`).
    """
    def change(map_failure: dict) -> None:
        if list_test:
            map_failure[stage] = {"sha": sha, "tests": sorted(set(list_test)), **({"passed_stages": sorted(set(list_passed_stage))} if list_passed_stage else {})}
        else:
            map_failure.pop(stage, None)

    _update_record(get_main_working_tree(project_root) / FAILED_TESTS_FILE, change)
    return ExitCode.PASSED


def read_passed_items(project_root: Path) -> dict[str, dict[str, str]]:
    return _read_record(get_main_working_tree(project_root) / PASSED_ITEMS_FILE)


def update_passed_items(project_root: Path, map_digest: Mapping[str, Mapping[str, str] | None]) -> None:
    """항목마다 통과한 입력(`item_inputs.PassedItems`)을 적는다. None 이면 그 항목을 지운다."""
    def change(map_passed: dict) -> None:
        for key, digest in map_digest.items():
            if digest is None:
                map_passed.pop(key, None)
            else:
                map_passed[key] = digest

    _update_record(get_main_working_tree(project_root) / PASSED_ITEMS_FILE, change)


def read_load_groups(project_root: Path) -> dict[str, LoadGroupRecord]:
    return {group: LoadGroupRecord(**row) for group, row in _read_record(get_main_working_tree(project_root) / LOAD_GROUPS_FILE).items()}


def update_load_groups(project_root: Path, change: Callable[[dict[str, LoadGroupRecord]], None]) -> None:
    """부하 묶음의 기록을 @p change 로 고친다(잠금 + 원자 교체)."""
    def change_rows(map_row: dict) -> None:
        map_record = {group: LoadGroupRecord(**row) for group, row in map_row.items()}
        change(map_record)
        map_row.clear()
        map_row.update({group: asdict(record) for group, record in map_record.items()})

    _update_record(get_main_working_tree(project_root) / LOAD_GROUPS_FILE, change_rows)


def find_unverified_pushes(list_line: Iterable[str], verified_sha: str, list_protected: Sequence[str],
                           is_covered: Callable[[str], bool] = lambda sha: False) -> list[str]:
    """pre-push 표준 입력 줄 가운데 보호 ref 로 가는데 검증한 sha 가 아닌 것(지우기 포함)의 까닭. `is_covered` 는 검증한 sha 를 덮는 후손(입력이 아닌 파일만 바뀜)을 통과시킨다."""
    list_problem: list[str] = []
    for line in list_line:
        parts = line.split()
        if len(parts) != 4 or parts[2] not in list_protected:
            continue
        local_sha, remote_ref = parts[1], parts[2]
        if set(local_sha) <= ZERO_SHA_CHARACTERS:
            list_problem.append(f"{remote_ref} 를 지우는 push 는 막는다")
        elif local_sha != verified_sha and not is_covered(local_sha):
            list_problem.append(f"{remote_ref} 로 가는 {local_sha[:10]} 는 검증한 커밋({verified_sha[:10] or '없음'})이 아니다")
    return list_problem


def run_pre_push(project_root: Path, list_line: Sequence[str]) -> int:
    main_tree = get_main_working_tree(project_root)
    ok_path = main_tree / OK_FILE
    verified_sha = ok_path.read_text(encoding="utf-8").strip() if ok_path.is_file() else ""
    list_non_input = read_verify_list("_nonInputPaths", main_tree)

    def is_covered(sha: str) -> bool:
        """검증한 커밋의 후손이고 그 뒤 바뀐 파일이 모두 입력이 아닌 경로(단계 건너뛰기와 같은 목록)면 같은 검증이 덮는다."""
        if not verified_sha or run_git(["merge-base", "--is-ancestor", verified_sha, sha], cwd=main_tree).return_code != 0:
            return False
        try:
            return not find_input_changes(list_changed_files(main_tree, verified_sha, sha), list_non_input)
        except RuntimeError:
            return False

    list_problem = find_unverified_pushes(list_line, verified_sha, read_verify_list("_verifiedPushRefs", main_tree), is_covered)
    for problem in list_problem:
        print(f"[pre-push] {problem} — `bash Scripts/verify/preflight.sh --no-linux` 의 끝 줄 WINDOWS_OK=<sha> 를 push 한다({ok_path})", file=sys.stderr)
    return ExitCode.FAILURE if list_problem else ExitCode.PASSED


def read_non_input_paths(project_root: Path, stage: str) -> list[str]:
    """단계 @p stage 의 입력이 아닌 경로 — `_nonInputPaths` 에 `_stageNonInputPaths` 가운데 그 단계의 것을 더한 것."""
    map_stage_path = read_verify_list_table("_stageNonInputPaths", project_root)
    return [*read_verify_list("_nonInputPaths", project_root), *(path for path, list_stage in map_stage_path.items() if stage in list_stage)]


def read_skip_decision(project_root: Path, stage: str, sha: str) -> tuple[bool, str]:
    """
    `decide_skip` 을 기록 파일 · git · Scripts/verify/Verify.json 으로 부른다 — (통과 기록 @p stage 가 @p sha 를 덮나, 까닭).
    입력이 아닌 경로는 `read_non_input_paths` 다(`build.shipping` 은 build 의 것).
    """
    main_tree = get_main_working_tree(project_root)
    map_stage = read_stages(main_tree)
    list_changed: Sequence[str] | None = None
    recorded = map_stage.get(stage)
    if recorded and recorded != sha:
        try:
            list_changed = list_changed_between(project_root, recorded, sha)
        except RuntimeError:
            list_changed = None   # 지운 커밋 · 다른 저장소 — 견주지 못했다고 적고 돈다
    return decide_skip(stage, sha, map_stage, list_changed, read_non_input_paths(project_root, stage.partition(".")[0]))


def run_skip(project_root: Path, stage: str, sha: str) -> int:
    skip, reason = read_skip_decision(project_root, stage, sha)
    print(f"[VerifyRecord] {'건너뜀' if skip else '돈다'} — {reason}")
    return ExitCode.PASSED if skip else ExitCode.FAILURE


def write_stage(project_root: Path, stage: str, sha: str) -> int:
    _update_record(get_main_working_tree(project_root) / STAGES_FILE, lambda map_stage: map_stage.__setitem__(stage, sha))
    return ExitCode.PASSED


def clear_stage(project_root: Path, stage: str) -> int:
    """단계 통과 기록을 지운다 — 다시 돌기 시작한 하위 일(preflight_run `_is_step_covered`)이 지거나 끊겨도 옛 기록으로 건너뛰지 않게."""
    _update_record(get_main_working_tree(project_root) / STAGES_FILE, lambda map_stage: map_stage.pop(stage, None))
    return ExitCode.PASSED


def write_ok(project_root: Path, sha: str) -> int:
    path = get_main_working_tree(project_root) / OK_FILE
    path.parent.mkdir(parents=True, exist_ok=True)
    replace_text_atomically(path, sha + "\n")   # pre-push 훅이 반쯤 쓴 sha 를 읽지 않게
    return ExitCode.PASSED
