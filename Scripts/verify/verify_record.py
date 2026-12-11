#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/verify_record.py

묶음 검증(`preflight.sh`)의 통과 기록과 push 게이트. 기록은 메인 작업 폴더의 `build/` 에 둔다(빌드 · 검증은 그 폴더 하나).

- `build/verify.stages.json`: 단계 → 마지막으로 통과한 sha. 다음 실행에서 그 sha 뒤 바뀐 파일이 모두 입력이 아닌 경로(`Config/Dev/Verify.json` 의
  `_nonInputPaths`)면 그 단계를 건너뛴다. 거꾸로 적는 목록이다 — 단계마다 입력 경로를 적으면 git 밖 입력(도구 · 드라이버 · 임포트 산출물 · 셰이더 요청 기록)까지
  닫지 못해 빠진 경로가 "검증 안 된 단계 건너뛰기" 가 된다. 이 목록에서 빠뜨리면 더 돌 뿐이다(Bazel 은 샌드박스가 입력을 강제하지만 여기는 강제할 것이 없다).
  바뀐 파일만 보는 갈래(syntax · tidy · changed)의 범위 기준도 이 기록에서 고른다(`find_scope_base`).
- `build/verify.ok`: Windows 단계가 모두 통과한 sha 한 줄. git `pre-push` 훅(`setup/git_hooks.py`)이 보호 ref(`_verifiedPushRefs`)로 가는 sha 가 이것과 같은지
  본다 — 스킬을 읽었다는 표지(도구 정책 훅)가 아니라 진짜 통과 기록을 본다. `--dry-run` 은 아무것도 적지 않는다(preflight.sh).
- 기록 JSON(stages · failed_tests)은 `update_record` 하나로 고친다(잠금 + 임시 파일 원자 교체). 깨진 파일은 `read_record` 가 까닭을 찍고 멈춘다.
- `build/verify.failed_tests.json`: 기록 칸(`cpu.nogpu` · `cpu.server` · `gpu-release` · `linux`) → {진 커밋 sha, 진 테스트 이름, 면제(진 실행이 `--from` 으로 건너뛴 앞 단계 → 그때 통과 sha)}.
  `preflight.sh --rerun-failed` 가 단계 차례에서 진 이름이 있는 가장 앞 단계의 칸을 모두 고른다(`plan_rerun`). 그 sha 에서 앞 단계가 모두 통과했거나 면제됐고 그 뒤 바뀐 파일이
  모두 진 테스트에만 닿는 경로(`_nonInputPaths` 또는 `_rerunFailedPaths` 글롭)일 때만 진 이름만 다시 돈다. 아니면 거절한다. Bazel 의 테스트 결과 캐시처럼 입력이
  같은 테스트만 결과를 잇는 자리라, 빌드 산출물 · 설정이 바뀌면 통과한 테스트도 다시 봐야 해서 단계 전체를 돈다.

- `build/verify.failures.jsonl` · `.md`: 이번 검증의 실패만 한 줄씩(단계 · 항목 · 백엔드 · 종류 · 까닭 · 로그 · 덤프 · 그 항목 하나만 다시 돌릴 명령). Linux 쪽(`linux_verify.py`)도 WSL 에서 같은 함수로 쓴다. 묶음 검증이 시작에서 비우고, 단계마다 실패가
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
from typing import Callable, Iterable, Sequence

from common.config_file import read_json
from common.automation_report_keys import ReportKey  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.git import get_main_working_tree, list_changed_files, run_git  # noqa: E402
from common.shared_file_update import lock_shared_file, replace_text_atomically  # noqa: E402
from common.stage_report import find_dump_path  # noqa: E402
from common.verify_config import read_verify_list  # noqa: E402
from verify.history_store import QUARANTINE_PATH  # noqa: E402

STAGES_FILE = Path("build") / "verify.stages.json"
OK_FILE = Path("build") / "verify.ok"
FAILED_TESTS_FILE = Path("build") / "verify.failed_tests.json"   # 기록 칸 → 진 커밋 · 진 테스트 이름(--rerun-failed). 실패 요약(FAILURES_*)은 실행마다 비우고 이것은 다음 실행까지 남긴다
FAILURES_FILE = Path("build") / "verify.failures.jsonl"
FAILURES_TABLE = Path("build") / "verify.failures.md"
FAILURES_SEEN = Path("build") / "verify.failures.seen"   # `failures --new` 가 마지막으로 보여 준 줄 수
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
        편 시나리오 단계 보고 하나(`flatten_scenario_report` · 지은 `make_crash_report`). 로그는 재현 명령의 `-log-file=`, 덤프는 그 로그의 크래시 보고 목록에서 읽는다.
        다시 돌릴 명령은 @p rerun, 없으면 보고의 재현 명령(그 시나리오 · 백엔드 하나를 띄우는 App 명령줄)이다.
        """
        reproduce = str(report.get(ReportKey.reproduce, ""))
        match = LOG_FILE_ARGUMENT.search(reproduce)
        log = match.group(1) if match else str(report.get(ReportKey.log, ""))   # 지은 Crash 보고(`make_crash_report`)는 재현 명령 없이 자식 로그를 적는다
        return VerifyFailure(stage, str(report.get(ReportKey.name, "")), str(report.get(ReportKey.failureKind) or report.get(ReportKey.result, "")),
                             str(report.get(ReportKey.reason, "")), str(report.get(ReportKey.backend, "")), log, find_dump_path(log), rerun=rerun or reproduce)

    @staticmethod
    def from_quarantine_problems(stage: str, list_problem: Sequence[str]) -> list[VerifyFailure]:
        """격리 표(Quarantine.json) 검사의 문제 줄. 표를 고친 뒤 같은 검사는 `--dry-run` 이 몇 초 만에 다시 돈다."""
        return [VerifyFailure(stage, QUARANTINE_TABLE, "Quarantine", problem, log=QUARANTINE_TABLE, rerun="bash Scripts/verify/preflight.sh --dry-run")
                for problem in list_problem]

    def format_row(self) -> str:
        cells = (self.time, self.stage, self.item, self.backend or "-", self.kind, make_one_line(self.reason), self.log or "-", self.dump or "-", self.rerun or "-")
        return "| " + " | ".join(cell.replace("|", "\\|") for cell in cells) + " |"


def make_one_line(text: str, limit: int = MAX_REASON_LENGTH) -> str:
    line = text.strip().splitlines()[0] if text.strip() else ""
    return line if len(line) <= limit else line[: limit - 1] + "…"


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
    seen = int(seen_path.read_text(encoding="utf-8")) if new_only and seen_path.is_file() else 0
    list_shown = list_failure[seen:]
    for line in (*FAILURES_HEAD, *(failure.format_row() for failure in list_shown)) if list_shown else ():
        print(line)
    if new_only:
        seen_path.write_text(str(len(list_failure)), encoding="utf-8")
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
    """`list_prefix` 의 줄은 `/` 로 끝나면 폴더, 아니면 파일 하나다."""
    return any(path.startswith(prefix) if prefix.endswith("/") else path == prefix for prefix in list_prefix)


def find_input_changes(list_changed: Iterable[str], list_prefix: Sequence[str]) -> list[str]:
    """바뀐 파일 가운데 입력일 수 있는 것(목록 밖 — 모르는 경로는 입력으로 본다)."""
    return [path for path in list_changed if not is_non_input(path, list_prefix)]


def read_record(path: Path) -> dict:
    """기록 JSON 하나(없으면 빈 것). 깨졌으면 그 파일과 까닭을 찍고 멈춘다. 빈 기록으로 읽으면 건너뛰기 · 재실행 판정이 말없이 바뀐다."""
    if not path.is_file():
        return {}
    try:
        return read_json(path)
    except json.JSONDecodeError as error:
        raise SystemExit(f"[VerifyRecord] {path} 가 깨졌다({error}) - 지우면 그 기록 없이 다시 돈다") from error


def update_record(path: Path, change: Callable[[dict], None]) -> None:
    """기록 JSON 을 읽어 @p change 로 고치고 원자 교체로 쓴다. 뒤에서 도는 tidy 와 앞 단계가 같은 파일을 고치므로 읽기부터 쓰기까지 잠금 하나로 묶는다."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with lock_shared_file(path):
        value = read_record(path)
        change(value)
        replace_text_atomically(path, json.dumps(value, indent=2, sort_keys=True) + "\n")


def read_stages(main_tree: Path) -> dict[str, str]:
    return read_record(main_tree / STAGES_FILE)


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


def find_resume_point(project_root: Path, sha: str, record: str, scope_base: str) -> tuple[str, tuple[str, ...]] | None:
    """
    (진 커밋, 진 이름). @p record 칸에 진 이름이 있고 그 진 커밋이 @p scope_base 의 자손이면서 @p sha 의 조상일 때만이다(옛 실행의 기록은 잇지 않는다).
    진 커밋까지는 그 단계가 이미 봤으니 다음 실행은 진 이름과 그 뒤 바뀐 것만 돈다. `--rerun-failed` 와 달리 소스가 바뀌어도 거절하지 않는다.
    바뀐 소스가 깨뜨린 통과 항목은 다음 묶음의 증분 빌드 · 단위가 드러낸다(사용자 결정 2026-11-30).
    """
    failure = read_failed_tests(get_main_working_tree(project_root)).get(record)
    if not failure or not failure.get("tests"):
        return None

    def is_ancestor(ancestor: str, descendant: str) -> bool:
        return run_git(["merge-base", "--is-ancestor", ancestor, descendant], cwd=project_root).return_code == 0

    failed = failure["sha"]
    if not (is_ancestor(scope_base, failed) and is_ancestor(failed, sha)):
        return None
    return failed, tuple(failure["tests"])


def decide_rerun(stage: str, failure: dict | None, map_stage: dict[str, str], list_before: Sequence[str], list_changed: Sequence[str] | None,
                 list_prefix: Sequence[str], list_pattern: Sequence[str]) -> tuple[list[str], str, str]:
    """
    (다시 돌 ctest 이름, 진 커밋, 까닭). 이름이 비면 거절이다. `failure` 는 `verify.failed_tests.json` 의 그 단계 칸, `list_before` 는 앞 단계 기록 이름,
    `list_changed` 는 진 커밋 뒤 바뀐 파일(None 이면 견주지 못했다).
    `failure["skipped"]` 는 진 실행이 `--from` 으로 건너뛰었고 기록이 진 커밋을 덮지 못한 앞 단계 → 그때의 통과 sha 다. 진 실행이 받아들인 면제라 통과로 본다.
    진 커밋 뒤 바뀐 파일은 다른 앞 단계와 같이 `list_changed` 로 판정한다.
    """
    if not failure or not failure.get("tests"):
        return [], "", f"{stage}: 진 테스트 기록이 없다({FAILED_TESTS_FILE.as_posix()}) - 단계 전체를 돈다"
    base = failure["sha"]
    map_skipped: dict[str, str] = failure.get("skipped") or {}
    list_behind = [record for record in list_before if map_stage.get(record) != base and record not in map_skipped]
    if list_behind:
        # 면제 기록이 없는 진 실행(기록 꼴이 바뀌기 전)이거나, 앞 단계 기록이 진 실행 뒤 다른 커밋으로 바뀌었다.
        list_note = [f"{record}: 기록이 {map_stage[record][:10]} 이고 진 실행의 면제 기록에 없다" if map_stage.get(record) else f"{record}: 기록 없음" for record in list_behind]
        return [], base, (f"{stage}: 앞 단계가 진 커밋 {base[:10]} 에서 통과한 기록이 없다({'; '.join(list_note)}) - "
                          f"`bash Scripts/verify/preflight.sh --from {list_behind[0]} --no-linux` 로 그 단계부터 다시 돈다")
    if list_changed is None:
        return [], base, f"{stage}: 진 커밋 {base[:10]} 과 견주지 못했다 - 단계 전체를 돈다"
    list_outside = [path for path in list_changed if not is_non_input(path, list_prefix) and not any(fnmatch.fnmatchcase(path, pattern) for pattern in list_pattern)]
    if list_outside:
        return [], base, (f"{stage}: {base[:10]} 뒤 진 테스트 밖에도 닿는 파일이 바뀌었다({len(list_outside)} 개, 예: {list_outside[0]}) - "
                          "빌드 산출물 · 설정이 바뀌면 통과한 테스트도 다시 봐야 하니 단계 전체를 돈다")
    list_test = list(failure["tests"])
    skipped = "".join(f", {record} 는 진 실행이 --from 으로 면제(기록 {sha[:10] or '없음'})" for record, sha in map_skipped.items() if record in list_before)
    return list_test, base, f"{stage}: {base[:10]} 에서 진 {len(list_test)} 개만 다시 돈다(그 뒤 바뀐 {len(list_changed)} 개는 모두 테스트 · 스크립트 범위{skipped})"


def read_failed_tests(main_tree: Path) -> dict[str, dict]:
    return read_record(main_tree / FAILED_TESTS_FILE)


def plan_rerun(project_root: Path, sha: str, list_target: Sequence[tuple[Sequence[str], Sequence[str]]]) -> tuple[dict[str, tuple[str, ...]], str, str]:
    """
    (고른 단계의 기록 칸 → 다시 돌 테스트 이름, 진 커밋, 까닭). 칸 표가 비면 거절이다. @p list_target 은 단계 차례대로 (그 단계의 기록 칸들, 그 앞 단계 기록 이름)이다.
    진 이름이 있는 가장 앞의 단계를 골라 그 단계의 칸을 모두 돌려준다(이름이 없는 칸은 빈 이름 — 그 일은 전체를 돌고 진 기록은 진 커밋에 둔다).
    앞 단계가 지면 뒤 단계는 돌지 않으므로 뒤 칸은 그보다 옛 실행의 것이다. 고른 칸마다 `decide_rerun` 이 기록 파일 · git · `Config/Dev/Verify.json` 과 견준다.
    """
    main_tree = get_main_working_tree(project_root)
    map_failure = read_failed_tests(main_tree)

    def has_tests(record: str) -> bool:
        return bool((map_failure.get(record) or {}).get("tests"))

    list_record, list_before = next(((records, before) for records, before in list_target if any(has_tests(record) for record in records)),
                                    ([record for records, _ in list_target for record in records], ()))
    list_failed = [record for record in list_record if has_tests(record)]
    if not list_failed:
        return {}, *decide_rerun(" · ".join(list_record), None, {}, (), [], (), ())[1:]
    set_base = {map_failure[record]["sha"] for record in list_failed}
    if len(set_base) > 1:
        list_note = [f"{record} {map_failure[record]['sha'][:10]}" for record in list_failed]
        return {}, "", f"{' · '.join(list_failed)}: 칸마다 진 커밋이 다르다({', '.join(list_note)}) - 단계 전체를 돈다"
    base = set_base.pop()
    list_changed: list[str] | None = []
    if base and base != sha:
        try:
            list_changed = list_changed_files(project_root, base, sha)
        except RuntimeError:
            list_changed = None
    map_stage = read_stages(main_tree)
    list_prefix, list_pattern = read_verify_list("_nonInputPaths", project_root), read_verify_list("_rerunFailedPaths", project_root)
    map_test: dict[str, tuple[str, ...]] = {record: () for record in list_record}
    list_reason: list[str] = []
    for record in list_failed:
        list_test, base, reason = decide_rerun(record, map_failure[record], map_stage, list_before, list_changed, list_prefix, list_pattern)
        if not list_test:
            return {}, base, reason
        map_test[record] = tuple(list_test)
        list_reason.append(reason)
    return map_test, base, "; ".join(list_reason)


def write_failed_tests(project_root: Path, stage: str, sha: str, list_test: Sequence[str], list_skipped: Sequence[str] = ()) -> int:
    """
    기록 칸의 진 테스트 이름을 적는다. 이름이 비면 그 칸을 지운다(통과). @p list_skipped 는 이 실행이 `--from` 으로 건너뛰었고 기록이 이 커밋을 덮지 못한 앞 단계다.
    그 단계가 그때 통과한 sha 를 함께 적어 `--rerun-failed` 가 면제를 잇는다(`decide_rerun`).
    """
    main_tree = get_main_working_tree(project_root)
    map_stage = read_stages(main_tree)

    def change(map_failure: dict) -> None:
        if list_test:
            map_failure[stage] = {"sha": sha, "tests": sorted(set(list_test)), "skipped": {record: map_stage.get(record, "") for record in sorted(set(list_skipped))}}
        else:
            map_failure.pop(stage, None)

    update_record(main_tree / FAILED_TESTS_FILE, change)
    return ExitCode.PASSED


def find_unverified_pushes(list_line: Iterable[str], verified_sha: str, list_protected: Sequence[str]) -> list[str]:
    """pre-push 표준 입력 줄 가운데 보호 ref 로 가는데 검증한 sha 가 아닌 것(지우기 포함)의 까닭."""
    list_problem: list[str] = []
    for line in list_line:
        parts = line.split()
        if len(parts) != 4 or parts[2] not in list_protected:
            continue
        local_sha, remote_ref = parts[1], parts[2]
        if set(local_sha) <= ZERO_SHA_CHARACTERS:
            list_problem.append(f"{remote_ref} 를 지우는 push 는 막는다")
        elif local_sha != verified_sha:
            list_problem.append(f"{remote_ref} 로 가는 {local_sha[:10]} 는 검증한 커밋({verified_sha[:10] or '없음'})이 아니다")
    return list_problem


def run_pre_push(project_root: Path, list_line: Sequence[str]) -> int:
    main_tree = get_main_working_tree(project_root)
    ok_path = main_tree / OK_FILE
    verified_sha = ok_path.read_text(encoding="utf-8").strip() if ok_path.is_file() else ""
    list_problem = find_unverified_pushes(list_line, verified_sha, read_verify_list("_verifiedPushRefs", main_tree))
    for problem in list_problem:
        print(f"[pre-push] {problem} — `bash Scripts/verify/preflight.sh --no-linux` 의 끝 줄 WINDOWS_OK=<sha> 를 push 한다({ok_path})", file=sys.stderr)
    return ExitCode.FAILURE if list_problem else ExitCode.PASSED


def run_skip(project_root: Path, stage: str, sha: str) -> int:
    main_tree = get_main_working_tree(project_root)
    map_stage = read_stages(main_tree)
    list_changed: Sequence[str] | None = None
    recorded = map_stage.get(stage)
    if recorded and recorded != sha:
        try:
            list_changed = list_changed_between(project_root, recorded, sha)
        except RuntimeError:
            list_changed = None   # 지운 커밋 · 다른 저장소 — 견주지 못했다고 적고 돈다
    skip, reason = decide_skip(stage, sha, map_stage, list_changed, read_verify_list("_nonInputPaths", project_root))
    print(f"[VerifyRecord] {'건너뜀' if skip else '돈다'} — {reason}")
    return ExitCode.PASSED if skip else ExitCode.FAILURE


def write_stage(project_root: Path, stage: str, sha: str) -> int:
    update_record(get_main_working_tree(project_root) / STAGES_FILE, lambda map_stage: map_stage.__setitem__(stage, sha))
    return ExitCode.PASSED


def clear_stage(project_root: Path, stage: str) -> int:
    """단계 통과 기록을 지운다 — 다시 돌기 시작한 하위 일(preflight_run `_is_step_covered`)이 지거나 끊겨도 옛 기록으로 건너뛰지 않게."""
    update_record(get_main_working_tree(project_root) / STAGES_FILE, lambda map_stage: map_stage.pop(stage, None))
    return ExitCode.PASSED


def write_ok(project_root: Path, sha: str) -> int:
    path = get_main_working_tree(project_root) / OK_FILE
    path.parent.mkdir(parents=True, exist_ok=True)
    replace_text_atomically(path, sha + "\n")   # pre-push 훅이 반쯤 쓴 sha 를 읽지 않게
    return ExitCode.PASSED


if __name__ == "__main__":
    # shortcut: 옛 git 훅(파일 경로로 부른다) 자리 — 훅을 입구 꼴로 다시 깔고 이번 검사는 그대로 돈다(조용히 통과시키지 않는다). 모든 PC 의 훅이 바뀐 뒤 지운다.
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))   # Scripts
    from common.git import get_main_working_tree
    from setup.git_hooks import install_pre_commit_hook
    from verify.verify_history import VerifyHistoryCommand
    install_pre_commit_hook(get_main_working_tree(Path.cwd()))
    sys.exit(VerifyHistoryCommand.main())
