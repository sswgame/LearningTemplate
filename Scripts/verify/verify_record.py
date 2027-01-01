"""
Scripts/verify/verify_record.py

시나리오 · 테스트 실행 이력(sqlite) — 보고 쌓기, 흔들림 · p95 추세 · 단계 시간 · 빌드 시간 요약, 격리 표. 명령은 `verify_history.py` 다.

묶음 검증(`preflight.sh`)의 통과 기록과 push 게이트. 기록은 메인 작업 폴더의 `build/` 에 둔다(빌드 · 검증은 그 폴더 하나).

- `build/Verify/stages.json`: 단계 → 마지막으로 통과한 sha. 다음 실행에서 그 sha 뒤 바뀐 파일이 모두 입력이 아닌 경로(`Scripts/verify/Verify.json` 의
  `_nonInputPaths`)면 그 단계를 건너뛴다. 거꾸로 적는 목록이다 — 단계마다 입력 경로를 적으면 git 밖 입력(도구 · 드라이버 · 임포트 산출물 · 셰이더 요청 기록)까지
  닫지 못해 빠진 경로가 "검증 안 된 단계 건너뛰기" 가 된다. 이 목록에서 빠뜨리면 더 돌 뿐이다(Bazel 은 샌드박스가 입력을 강제하지만 여기는 강제할 것이 없다).
  일부 단계만 읽지 않는 파일(부하 예산 표)은 `_stageNonInputPaths` 에 경로마다 건너뛸 단계를 적는다. push 게이트는 이 표를 보지 않는다.
  검증 스크립트(`Scripts/verify` 의 .py 와 그 테스트 `Scripts/Test/verify`)는 적지 않는다. 단계가 실행하는 것을 단계 표의 코드에서 읽어(`_read_stage_scripts`), 그 단계가 쓰는 정의가 그대로인 파일은 입력에서 뺀다.
  바뀐 파일만 보는 갈래(tidy · changed)의 범위 기준도 이 기록에서 고른다(`find_scope_base`).
- `build/Verify/ok`: Windows 단계가 모두 통과한 sha 한 줄. git `pre-push` 훅(`environment_setup/setup.py`)이 보호 ref(`_verifiedPushRefs`)로 가는 sha 가 이것과 같은지(또는
  이것의 후손이고 그 뒤 바뀐 파일이 모두 `_nonInputPaths` 인지) 본다 — 스킬을 읽었다는 표지(도구 정책 훅)가 아니라 진짜 통과 기록을 본다. `--dry-run` 은 아무것도 적지 않는다(preflight.sh).
- 기록 JSON(stages · failed_tests · passed_items)은 `_update_record` 하나로 고친다(잠금 + 임시 파일 원자 교체). 깨진 파일은 `_read_record` 가 까닭을 찍고 멈춘다.
- `build/Verify/failed_tests.json`: 기록 칸(`changed` · `cpu.server` · `gpu-release` · `linux`) → {진 커밋 sha, 진 이름(`changed` 는 못 끝낸 몫을 고른 파일 경로), `gpu-release` 는 통과가 유효한 체인 단계도}.
  다음 실행이 같은 단계에서 이어 돈다(`find_resume_point`): 진 커밋이 그 단계의 범위 기준(마지막 통과 커밋)의 자손이고 이 커밋의 조상이면 진 이름과 진 커밋 뒤 바뀐 것만 돈다.
  소스가 바뀌어도 통과한 항목은 다시 돌지 않는다(사용자 결정 2026-11-30: 묶음마다 전체를 돌지 않는다, 바뀐 소스가 깨뜨린 통과 항목은 다음 묶음의 증분 빌드 · 단위가 드러낸다).
  통과하면 칸을 지운다. 단계 하나가 져도 그 단계의 통과한 하위 일은 다음 실행에서 진 커밋의 통과 기록으로 건너뛴다(`preflight_run._is_step_covered`).
- `build/Verify/passed_items.json`: changed 의 항목 → 통과한 입력의 해시(`item_inputs.py`). 해시가 같으면 어느 커밋 · 끊긴 실행이 적었든 다시 돌지 않는다.

- `build/Verify/failures.jsonl` · `.md`: 이번 검증의 실패만 한 줄씩(단계 · 항목 · 백엔드 · 종류 · 까닭 · 로그 · 덤프 · 그 항목 하나만 다시 돌릴 명령). Linux 쪽(`linux_verify.py`)도 WSL 에서 같은 함수로 쓴다. 묶음 검증이 시작에서 비우고, 단계마다 실패가
  생기는 대로 `append_failures` 로 덧붙인다(`changed` 자식 프로세스도 같은 함수). 덧붙이기만 하는 JSON Lines 라 두 프로세스가 함께 써도 앞 줄을 덮지 않고, 죽은 실행도
  쓴 데까지 읽힌다(Buildkite annotation · GitHub Actions 의 job summary 자리). 읽기는 `verify-history failures [--new]`.
- 진행 줄 `[HH:MM:SS] [이름 n/전체] …`(`format_progress_line`) — 묶음 검증 출력과 `changed` 로그가 같은 꼴을 쓴다.

명령은 `verify-history` 의 skip · pass · clear · ok · failed · pre-push · failures 다(검증 기록과 테스트 이력을 한 명령에 둔다).
"""

from __future__ import annotations

from dataclasses import dataclass, asdict, field
import contextlib
import datetime
import fnmatch
import functools
import json
import math
from pathlib import Path
import re
import sqlite3
import sys
import threading
import time
from typing import Iterable, Mapping, Sequence, Callable

from common.key_tables import ReportKey, ReportType, StaleReportError, require_test_report
from common.config_file import require_table, require_value, read_json
from common.git import run_git_or_raise, get_main_working_tree, list_changed_files, read_blobs, run_git
from common.content_layout import SCENARIO_NAME
from common.project_constants import DIR_STATE
from common.project_paths import SCRIPT_TEST_ROOT
from common.script_command import COMMANDS, CommandError
from common.app_run import PASSED_RESULTS, SKIP_EXIT_LABELS, UNFINISHED_RESULT, AppExitLabel, StageRun, read_json_object, read_stage_runs, to_stage_report, find_dump_path
from common.run_process import ExitCode
from common.file_store import lock_shared_file, replace_text_atomically
from common.verify_config import read_verify_list, read_verify_list_table


# ------------------------------------------------------------------------------
# 시나리오 · 테스트 실행 이력(sqlite)과 격리 표
# ------------------------------------------------------------------------------
DEFAULT_DATABASE = Path(DIR_STATE) / "TestHistory" / "history.sqlite"   # 지우면 잃는 이력이라 파생물 폴더가 아니다
QUARANTINE_PATH = Path("Scripts/verify/Quarantine.json")
RUN_TYPES = ("verify", "manual", "rerun")
STAGE_RESULTS = ("passed", "failed", "skipped")
PARENT_REPORT_NAME = "parent.json"   # `-scenario-report` 없이 돈 per-backend 실행의 부모 보고(기본 폴더 안)
SCHEMA = """
CREATE TABLE IF NOT EXISTS run (
    name TEXT NOT NULL,
    backend TEXT NOT NULL,
    game TEXT NOT NULL,
    result TEXT NOT NULL,
    exitCode INTEGER NOT NULL,
    wallMilliseconds INTEGER NOT NULL,
    startedAtUnixMs INTEGER NOT NULL,
    commitSha TEXT NOT NULL,
    runType TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (name, backend, startedAtUnixMs)
);
CREATE TABLE IF NOT EXISTS stage (
    name TEXT NOT NULL,
    commitSha TEXT NOT NULL,
    result TEXT NOT NULL,
    seconds REAL NOT NULL,
    startedAtUnixMs INTEGER NOT NULL,
    PRIMARY KEY (name, startedAtUnixMs)
);
CREATE TABLE IF NOT EXISTS build (
    preset TEXT NOT NULL,
    commitSha TEXT NOT NULL,
    summary TEXT NOT NULL,
    recordedAtUnixMs INTEGER NOT NULL,
    PRIMARY KEY (preset, commitSha)
);
"""


PASSED_RESULT = "Passed"   # 걸린 시간을 견주는 결과 — 진 · 건너뛴 실행은 중간에 끝나 수 ms 짜리가 추세를 수천 배로 부풀렸다
MIN_TREND_SAMPLES = 3      # 추세를 낼 절반마다의 최소 통과 수. 한 개짜리 절반은 그 실행 하나의 잡음이다


def read_marker_time(path: Path) -> float:
    """`--since` 로 받은 시작 표지 파일의 수정 시각(초). 없으면 어느 보고가 이번 실행의 것인지 가를 수 없어 멈춘다."""
    if not path.is_file():
        raise CommandError(f"--since 표지가 없다: {path}")
    return path.stat().st_mtime


@dataclass(frozen=True)
class TestStats:
    name: str
    backend: str
    runs: int
    failures: int
    flakiness: float
    p95_recent: float
    p95_previous: float   # 0 이면 견줄 앞 절반이 없다(통과가 `MIN_TREND_SAMPLES` 의 두 배보다 적다)

    def get_trend(self) -> float | None:
        """최근 절반의 p95 / 앞 절반의 p95(두 절반 모두 통과한 실행만). 견줄 것이 없으면 None."""
        return self.p95_recent / self.p95_previous if self.p95_previous > 0 else None


@dataclass(frozen=True)
class BackendRun:
    backend: str
    result: str            # 부모가 적은 결과 이름(ProcessExitCodes.json label · crashed · unfinished)
    exit_code: int | None
    log: str
    stages: list[StageRun]

    def is_skipped(self) -> bool:
        return self.result in SKIP_EXIT_LABELS

    def is_startup_failed(self) -> bool:
        """앱 · 백엔드 초기화에서 끝나 단계를 하나도 돌지 못했는가 — 시나리오와 무관하므로 남은 단계를 다시 돌려도 같은 자리에서 끝난다."""
        return self.result == AppExitLabel.InitializationFailed

    def is_unfinished(self) -> bool:
        """부모가 이 자식을 거두기 전에 끊겼는가(부모의 시한). 부모는 자식을 띄우고 거둘 때마다 보고를 써, 맡은 단계는 이때도 남는다."""
        return self.result == UNFINISHED_RESULT


def _is_parent_report(document: dict) -> bool:
    """부모 보고(종류 ScenarioParent)인지. 머리 없이 `backends[]` 를 둔 옛 부모 보고는 StaleReportError(다시 돌려야 읽는다)."""
    if document.get(ReportKey.type) == ReportType.ScenarioParent:
        return True
    if ReportKey.type not in document and "backends" in document and ReportKey.scenario in document:
        raise StaleReportError("옛 앱이 쓴 부모 보고다(테스트 보고 공통 형식이 아니다). 체인을 지금 앱으로 다시 돌린다")
    return False


def read_parent_report(parent_path: Path) -> list[BackendRun]:
    """
    부모 보고(`AutomationPerBackend`, 종류 ScenarioParent — 항목 하나가 백엔드 자식)가 띄운 실행. 백엔드 · 단계 목록은 자식 보고가 생긴 폴더가 아니라 이 보고에서 정한다
    (죽은 자식은 보고를 남기지 않는다). 건너뛰지 않은 백엔드에서 처음 보고가 빠진 단계는 그 자식이 끝난 자리라 `Crash` 보고를 지어 넣는다. 그 뒤 단계는 돌지 않았다(None).
    앞 단계가 지고 체인이 멈춘 자식(`failed`)은 빠진 단계가 크래시가 아니다. 부모 보고가 없거나 형식이 다르면(옛 앱) 멈춘다.
    """
    parent = read_json_object(parent_path)
    if parent is None:
        raise ValueError(f"{parent_path}: 부모 보고가 없다. 체인을 지금 앱으로 다시 돌린다")
    require_test_report(parent, ReportType.ScenarioParent, parent_path)
    list_run: list[BackendRun] = []
    for entry in parent[ReportKey.items]:
        if ReportKey.stages not in entry or ReportKey.startedAtUnixMs not in entry:
            raise StaleReportError(f"{parent_path}: 백엔드 {entry.get(ReportKey.name)} 에 stages · startedAtUnixMs 가 없다(옛 앱의 보고). 다시 빌드해 돌린다")
        list_stage = read_stage_runs(entry)
        list_run.append(BackendRun(str(entry[ReportKey.name]), str(entry.get(ReportKey.result, "")), entry.get(ReportKey.exitCode), str(entry.get(ReportKey.log, "")), list_stage))
    return list_run


def read_reports(list_root: Iterable[Path]) -> list[dict]:
    """
    폴더 아래 실행의 보고. 부모 보고가 있는 실행은 `read_parent_report` 가 정한 단계마다 하나(보고 없이 끝난 단계는 `Crash`),
    부모 없이 혼자 돈 실행은 제 단계 보고(편 사전)다. 다른 JSON 은 건너뛴다(같은 폴더에 측정 파일이 있다).
    옛 앱의 보고는 건너뛰고 몇 개였는지 한 줄로 알린다 — 지난 실행의 기록이라 다시 돌려 고칠 수 없고, 새 실행이 쌓이면 밀려난다.
    """
    list_parent: list[Path] = []
    map_stage: dict[Path, dict] = {}
    stale_count = 0
    for root in list_root:
        for path in sorted(root.rglob("*.json")):
            document = read_json_object(path)
            if document is None:
                continue
            try:
                if _is_parent_report(document):
                    list_parent.append(path)
                elif (stage_report := to_stage_report(document, path)) is not None:
                    map_stage[path.resolve()] = stage_report
            except StaleReportError:
                stale_count += 1
    list_report: list[dict] = []
    set_claimed: set[Path] = set()
    list_run_by_parent: list[list] = []
    for parent_path in list_parent:
        try:
            list_run_by_parent.append(read_parent_report(parent_path))
        except StaleReportError:
            stale_count += 1
    if stale_count > 0:
        print(f"[history] 옛 앱이 쓴 보고 {stale_count} 개를 건너뛰었다(지난 실행 기록)", file=sys.stderr)
    for list_run in list_run_by_parent:
        for run in list_run:
            for stage in run.stages:
                set_claimed.add(stage.report_path.resolve())
                if stage.report is not None:
                    list_report.append(stage.report)
    return list_report + [document for path, document in map_stage.items() if path not in set_claimed]


def open_database(path: Path) -> sqlite3.Connection:
    path.parent.mkdir(parents=True, exist_ok=True)
    connection = sqlite3.connect(path)
    connection.executescript(SCHEMA)
    # 이력은 지우면 잃는다 — 옛 열 이름(runKind)으로 만든 DB 는 열 이름만 바꾼다.
    if any(column[1] == "runKind" for column in connection.execute("PRAGMA table_info(run)")):
        connection.execute("ALTER TABLE run RENAME COLUMN runKind TO runType")
    return connection


def ingest(connection: sqlite3.Connection, list_report: Iterable[dict], commit_sha: str, run_type: str = "manual", since_unix_ms: int | None = None) -> int:
    """
    보고를 쌓는다. 같은 (이름, 백엔드, 시작 시각)은 한 번만 — 같은 폴더를 두 번 넣어도 늘지 않는다. 새로 넣은 수를 돌려준다.
    `since_unix_ms` 가 있으면 그 앞에 시작한 보고는 이 실행의 것이 아니다 — sha 없이 `manual` 로 넣는다.
    """
    before = connection.total_changes
    rows = []
    for report in list_report:
        started = int(report[ReportKey.startedAtUnixMs])
        is_this_run = since_unix_ms is None or started >= since_unix_ms
        rows.append((report[ReportKey.name], report.get(ReportKey.backend, ""), report.get(ReportKey.game, ""), report[ReportKey.result], int(report.get(ReportKey.exitCode, 0)),
                     int(report.get(ReportKey.milliseconds, 0)), started, commit_sha if is_this_run else "", run_type if is_this_run else "manual"))
    connection.executemany("INSERT OR IGNORE INTO run (name, backend, game, result, exitCode, wallMilliseconds, startedAtUnixMs, commitSha, runType) "
                           "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)", rows)
    connection.commit()
    return connection.total_changes - before


def find_report_commits(connection: sqlite3.Connection, list_report: Iterable[dict]) -> set[str]:
    """보고들이 돈 커밋 — 묶음 검증이 쌓을 때 붙인 것(손으로 돈 실행은 없다)."""
    list_row = [connection.execute("SELECT commitSha FROM run WHERE name = ? AND backend = ? AND startedAtUnixMs = ?",
                                   (report[ReportKey.name], report.get(ReportKey.backend, ""), int(report[ReportKey.startedAtUnixMs]))).fetchone() for report in list_report]
    return {row[0] for row in list_row if row is not None and row[0]}


def record_stage(connection: sqlite3.Connection, name: str, commit_sha: str, result: str, seconds: float, now_unix_ms: int) -> None:
    """단계 시간을 쌓는다(예상 시간 p50 의 입력)."""
    connection.execute("INSERT OR REPLACE INTO stage VALUES (?, ?, ?, ?, ?)", (name, commit_sha, result, seconds, now_unix_ms))
    connection.commit()


def compute_stage_p50(connection: sqlite3.Connection) -> dict[str, float]:
    """단계 → 지난 통과 시간의 p50(초). 묶음 검증이 단계 시작 줄에 예상 시간으로 찍는다."""
    groups: dict[str, list[float]] = {}
    for name, seconds in connection.execute("SELECT name, seconds FROM stage WHERE result = 'passed'"):
        groups.setdefault(name, []).append(float(seconds))
    return {name: compute_percentile(list_seconds, 0.5) for name, list_seconds in groups.items()}


def find_flaky(connection: sqlite3.Connection, commit_window: int, set_excluded: set[str]) -> tuple[list[tuple[str, str, str]], int]:
    """
    최근 검증 커밋 `commit_window` 개에서 통과와 실패가 함께 있는 (이름, 백엔드, 커밋) 목록과, 그 창의 (이름, 백엔드, 커밋) 묶음 수.
    `set_excluded`(격리 표의 이름)는 목록에서 뺀다 — 묶음 수에는 남긴다(분모는 그 창에서 돈 것 전부).
    """
    list_commit = [row[0] for row in connection.execute(
        "SELECT commitSha FROM run WHERE runType = 'verify' AND commitSha != '' GROUP BY commitSha ORDER BY MAX(startedAtUnixMs) DESC LIMIT ?", (commit_window,))]
    groups: dict[tuple[str, str, str], set[bool]] = {}
    for name, backend, sha, result in connection.execute(
            f"SELECT name, backend, commitSha, result FROM run WHERE runType = 'verify' AND commitSha IN ({','.join('?' * len(list_commit))})", list_commit):
        groups.setdefault((name, backend, sha), set()).add(result in PASSED_RESULTS)
    return sorted(key for key, outcomes in groups.items() if len(outcomes) == 2 and key[0] not in set_excluded), len(groups)


def decide_flaky(list_flaky: Sequence[tuple[str, str, str]], group_count: int, rate_limit: float, commit_window: int) -> tuple[bool, str]:
    """(통과인가, 끝 줄 `FLAKY=<수> …`)."""
    rate = len(list_flaky) / group_count if group_count else 0.0
    passed = rate <= rate_limit
    return passed, f"FLAKY={len(list_flaky)} rate={rate:.2%} limit={rate_limit:.2%} groups={group_count} commits<={commit_window}{'' if passed else ' - 격리 표에 적거나 고친다'}"


def compute_percentile(list_value: Sequence[float], ratio: float) -> float:
    """가장 가까운 순위 백분위(표본이 적어도 실제 값 하나를 고른다). 비면 0."""
    if not list_value:
        return 0.0
    ordered = sorted(list_value)
    # 순위는 ceil(비율 × n) 이다. round(x + 0.5) 는 은행가 반올림이라 홀수 정수 x 에서 한 칸 올라갔다. 9 자리 반올림은 0.07 × 100 = 7.000000000000001 같은 부동소수 꼬리를 지운다.
    index = max(0, min(len(ordered) - 1, math.ceil(round(ratio * len(ordered), 9)) - 1))
    return float(ordered[index])


def parse_scenario_renames(log_text: str) -> dict[str, str]:
    """
    `git log --reverse -M -U0 -G<Scenario name> --format=%x00%H` 출력에서 시나리오 이름 바꿈(옛 → 새). 파일 diff 하나의 `-<Scenario name="A"` 와 `+<Scenario name="B"` 가 짝이다.
    옮기면서 바꾼 파일(rename)도 diff 하나다. 차례는 오래된 커밋부터라 같은 옛 이름은 마지막 바꿈이 이긴다.
    """
    map_rename: dict[str, str] = {}
    for file_diff in re.split(r"^diff --git ", log_text, flags=re.M)[1:]:
        list_old = [match.group(1) for line in file_diff.splitlines() if line.startswith("-") and (match := SCENARIO_NAME.search(line))]
        list_new = [match.group(1) for line in file_diff.splitlines() if line.startswith("+") and (match := SCENARIO_NAME.search(line))]
        if len(list_old) == 1 and len(list_new) == 1 and list_old[0] != list_new[0]:
            map_rename[list_old[0]] = list_new[0]
    return map_rename


def read_scenario_renames(project_root: Path) -> dict[str, str]:
    """저장소 이력의 시나리오 이름 바꿈 — 보고의 `name` 은 파일 속 `<Scenario name>` 이라 팩을 옮기거나(`game.empty` → `game.playground` → `game.testbed`) 이름을 고치면 이력이 끊긴다."""
    return parse_scenario_renames(run_git_or_raise(["log", "--reverse", "-M", "-U0", "--format=%x00%H", "-G<Scenario[^>]* name=", "--", "*.scenario.xml"], cwd=project_root))


def resolve_name(map_rename: Mapping[str, str], name: str) -> str:
    """바꿈을 끝까지 따라간 지금 이름. 되돌린 바꿈(A → B → A)에서는 처음 다시 만난 이름에서 멈춘다."""
    set_seen = {name}
    while (renamed := map_rename.get(name)) is not None and renamed not in set_seen:
        set_seen.add(renamed)
        name = renamed
    return name


def compute_stats(connection: sqlite3.Connection, min_runs: int, map_rename: Mapping[str, str] | None = None) -> list[TestStats]:
    """
    (지금 이름, 백엔드)마다 흔들림 · 걸린 시간 p95 추세. 묶음 검증의 실행(`runType = 'verify'`)만 본다 — 손 · 다시 돌리기 실행은 다른 코드 · 다른 부하에서 돌아
    흔들림 판정(`find_flaky`)과 같은 까닭으로 뺀다. 옛 이름의 실행은 @p map_rename(`read_scenario_renames`)으로 지금 이름에 모은다.
    """
    list_stats: list[TestStats] = []
    rows = connection.execute("SELECT name, backend, result, wallMilliseconds FROM run WHERE runType = 'verify' ORDER BY startedAtUnixMs").fetchall()
    groups: dict[tuple[str, str], list[tuple[str, int]]] = {}
    for name, backend, result, wall in rows:
        groups.setdefault((resolve_name(map_rename or {}, name), backend), []).append((result, wall))
    for (name, backend), list_run in sorted(groups.items()):
        if len(list_run) < min_runs:
            continue
        list_passed = [result in PASSED_RESULTS for result, _ in list_run]
        flips = sum(1 for previous, current in zip(list_passed, list_passed[1:]) if previous != current)
        list_wall = [float(wall) for result, wall in list_run if result == PASSED_RESULT]
        half = len(list_wall) // 2
        previous = compute_percentile(list_wall[:half], 0.95) if half >= MIN_TREND_SAMPLES else 0.0
        list_stats.append(TestStats(name, backend, len(list_run), list_passed.count(False), flips / max(1, len(list_run) - 1),
                                   compute_percentile(list_wall[half:], 0.95), previous))
    return sorted(list_stats, key=lambda stats: (-stats.flakiness, -(stats.get_trend() or 1.0), stats.name))


@dataclass(frozen=True)
class ScenarioCost:
    """시나리오 하나가 검증 한 번에 쓰는 시간 — 백엔드마다 통과한 실행의 p50 을 더한 값과 돈 백엔드 수."""
    name: str
    backends: int
    milliseconds: float


def compute_costs(connection: sqlite3.Connection, commit_window: int, map_rename: Mapping[str, str] | None = None) -> list[ScenarioCost]:
    """
    (지금 이름)마다 검증 한 번에 드는 시간, 큰 것부터. 최근 검증 커밋 `commit_window` 개에서 통과한 실행의 (이름, 백엔드) p50 을 백엔드에 걸쳐 더한다.
    실행 하나의 값은 그때의 부하 · 창 표시로 몇 배씩 다르다(창을 보이며 돈 2026-12-27 전체 실행은 숨긴 실행의 3.45 배였다). 그래서 한 실행이 아니라 창의 p50 으로 본다.
    백엔드 수가 1 보다 크면 판정이 백엔드에 달린 시나리오다(`-scenario-backend-split=independent`) — 긴 시나리오가 그 줄에 있으면 렌더 판정을 작은 시나리오로 뗀다.
    """
    list_commit = [row[0] for row in connection.execute(
        "SELECT commitSha FROM run WHERE runType = 'verify' AND commitSha != '' GROUP BY commitSha ORDER BY MAX(startedAtUnixMs) DESC LIMIT ?", (commit_window,))]
    groups: dict[str, dict[str, list[float]]] = {}
    for name, backend, wall in connection.execute(
            f"SELECT name, backend, wallMilliseconds FROM run WHERE runType = 'verify' AND result = ? AND commitSha IN ({','.join('?' * len(list_commit))})", (PASSED_RESULT, *list_commit)):
        groups.setdefault(resolve_name(map_rename or {}, name), {}).setdefault(backend, []).append(float(wall))
    list_cost = [ScenarioCost(name, len(map_backend), sum(compute_percentile(list_wall, 0.5) for list_wall in map_backend.values())) for name, map_backend in groups.items()]
    return sorted(list_cost, key=lambda cost: (-cost.milliseconds, cost.name))


def format_costs(list_cost: Sequence[ScenarioCost], top: int) -> list[str]:
    """`verify-history cost` 의 줄 — 상위 @p top 개(시간 · 백엔드 수 · 비율 · 누적 비율)와 끝 줄(합, 여러 백엔드에서 도는 몫과 하나에서 도는 몫)."""
    total = sum(cost.milliseconds for cost in list_cost) or 1.0   # 이력이 비면 비율은 0 이다
    list_line: list[str] = []
    accumulated = 0.0
    for cost in list_cost[:top]:
        accumulated += cost.milliseconds
        list_line.append(f"  {cost.milliseconds / 1000:7.1f} 초 x{cost.backends} {cost.milliseconds / total:6.1%} (누적 {accumulated / total:6.1%}) {cost.name}")
    list_every = [cost for cost in list_cost if cost.backends > 1]
    every_time = sum(cost.milliseconds for cost in list_every)
    list_line.append(f"COST 합 {total / 60000:.1f} 분 · 시나리오 {len(list_cost)} · 여러 백엔드 {len(list_every)} 개 {every_time / 60000:.1f} 분 · "
                     f"백엔드 하나 {len(list_cost) - len(list_every)} 개 {(total - every_time) / 60000:.1f} 분")
    return list_line


# ------------------------------------------------------------------------------
# 빌드 시간 요약(.ninja_log)
# ------------------------------------------------------------------------------
MAX_BUILD_TIME_LINES = 15       # 요약에 찍는 타깃 · TU · 차이 줄 수
MAX_STORED_BUILD_UNITS = 200    # 이력에 남기는 TU 수(큰 것부터) — 다음 요약이 TU 차이를 이 안에서 낸다
NINJA_OBJECT = re.compile(r"(?:^|/)CMakeFiles/([^/]+)\.dir/(.+?)(?:\.obj|\.o|\.pch|\.gch|\.res)?$")   # (타깃, 번역 단위)
BUILD_EDGE_TYPES = (("compile", "컴파일"), ("link", "링크"), ("other", "그 밖"))


def summarize_build(log_text: str, targets_text: str) -> dict:
    """
    `.ninja_log` 의 산출물마다 마지막 기록을 요약한다(ms). 지금 그래프의 산출물(@p targets_text 는 `ninja -t targets all` 의 `<산출물>: <규칙>` 줄)만 센다 —
    지우거나 이름을 바꾼 소스의 기록은 재압축 때까지 로그에 남는다. 이번 빌드가 다시 짓지 않은 산출물은 앞 기록 그대로라 앞 요약과의 차이는 다시 지은 것에서만 난다.
    산출물이 여럿인 명령(dll + lib)은 (시작, 끝, 명령 해시)가 같아 한 번만 센다. 값은 겹쳐 도는 부하 속의 태스크 시간이라 벽시계가 아니다.
    """
    map_rule = dict(line.rsplit(": ", 1) for line in targets_text.splitlines() if ": " in line)
    map_latest = {}
    for line in log_text.splitlines():
        list_field = line.split("\t")   # 시작 ms · 끝 ms · mtime · 산출물 · 명령 해시
        if len(list_field) == 5 and list_field[3] in map_rule:
            map_latest[list_field[3]] = (list_field[0], list_field[1], list_field[4])
    totals = {edge_type: [0, 0] for edge_type, _ in BUILD_EDGE_TYPES}   # [ms, 수]
    map_target: dict[str, int] = {}
    map_unit: dict[str, int] = {}
    for (start, end, _), output in {edge: output for output, edge in map_latest.items()}.items():
        rule = map_rule[output]
        milliseconds = int(end) - int(start)
        edge_type = "compile" if "_COMPILER__" in rule else "link" if "_LINKER__" in rule else "other"
        totals[edge_type][0] += milliseconds
        totals[edge_type][1] += 1
        if edge_type == "compile":
            match = NINJA_OBJECT.search(output)
            target, unit = (match[1], match[2]) if match else ("?", output)
            map_target[target] = map_target.get(target, 0) + milliseconds
            map_unit[f"{target}/{unit}"] = milliseconds
    list_unit = sorted(map_unit.items(), key=lambda item: (-item[1], item[0]))[:MAX_STORED_BUILD_UNITS]
    return {"totals": totals, "targets": map_target, "units": dict(list_unit)}


def _format_build_time(preset: str, summary: dict, previous: dict | None) -> list[str]:
    """첫 줄은 합계 한 줄(검증 출력), 나머지는 타깃 · TU 상위와 타깃 차이(요약 로그). @p previous 가 있으면 값마다 차이를 붙인다."""
    def make_delta(milliseconds: int, before: int | None) -> str:
        return "" if before is None else f" ({(milliseconds - before) / 1000:+.1f})"

    list_part: list[str] = []
    for edge_type, label in BUILD_EDGE_TYPES:
        milliseconds, count = summary["totals"][edge_type]
        before_ms, before_count = previous["totals"][edge_type] if previous else (None, None)
        count_delta = "" if before_count is None else f" ({count - before_count:+d})"
        list_part.append(f"{label} {milliseconds / 1000:.1f} 초{make_delta(milliseconds, before_ms)} {count} 개{count_delta}")
    list_line = [f"{preset} 빌드 시간(산출물마다 마지막 기록의 태스크 초{'' if previous else ', 앞 요약 없음'}): {' · '.join(list_part)}"]
    for title, section in (("타깃 상위", "targets"), ("TU 상위", "units")):
        list_line.append(f"[{title}]")
        for name, milliseconds in sorted(summary[section].items(), key=lambda item: (-item[1], item[0]))[:MAX_BUILD_TIME_LINES]:
            before = previous[section].get(name) if previous else None
            missing = " (앞 요약에 없음)" if previous and before is None else ""
            list_line.append(f"  {milliseconds / 1000:8.1f}{make_delta(milliseconds, before)}{missing}  {name}")
    if previous:
        map_delta = {name: summary["targets"].get(name, 0) - previous["targets"].get(name, 0) for name in {*summary["targets"], *previous["targets"]}}
        list_changed = sorted((item for item in map_delta.items() if item[1]), key=lambda item: (-abs(item[1]), item[0]))[:MAX_BUILD_TIME_LINES]
        list_line.append(f"[타깃 차이 상위]{'' if list_changed else ' 없음'}")
        list_line.extend(f"  {delta / 1000:+8.1f}  {name}" for name, delta in list_changed)
    return list_line


def _record_build_time(connection: sqlite3.Connection, preset: str, commit_sha: str, summary: dict, now_unix_ms: int) -> dict | None:
    """요약을 쌓고 견줄 앞 요약을 돌려준다 — 같은 프리셋의 다른 커밋 가운데 마지막 것이다(같은 커밋을 다시 지어도 견주는 상대가 바뀌지 않는다)."""
    row = connection.execute("SELECT summary FROM build WHERE preset = ? AND commitSha != ? ORDER BY recordedAtUnixMs DESC LIMIT 1", (preset, commit_sha)).fetchone()
    connection.execute("INSERT OR REPLACE INTO build VALUES (?, ?, ?, ?)", (preset, commit_sha, json.dumps(summary), now_unix_ms))
    connection.commit()
    return None if row is None else json.loads(row[0])


def write_build_time(project_root: Path, preset: str, commit_sha: str, targets_text: str) -> str:
    """지은 프리셋의 `.ninja_log` 를 요약해 이력에 쌓고 `Testing/Logs/verify.buildtime.log` 에 적는다. 검증 출력에 찍을 한 줄을 돌려준다."""
    build_folder = project_root / "build" / preset
    summary = summarize_build((build_folder / ".ninja_log").read_text(encoding="utf-8", errors="replace"), targets_text)
    with contextlib.closing(open_database(project_root / DEFAULT_DATABASE)) as connection:
        previous = _record_build_time(connection, preset, commit_sha, summary, int(time.time() * 1000))
    list_line = _format_build_time(preset, summary, previous)
    log = build_folder / "Testing" / "Logs" / "verify.buildtime.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text("".join(f"{line}\n" for line in list_line), encoding="utf-8")
    return f"{list_line[0]} - {log.relative_to(project_root).as_posix()}"


@dataclass(frozen=True)
class QuarantineEntry:
    test: str
    reason: str
    expires: datetime.date


def read_quarantine(project_root: Path, today: datetime.date) -> tuple[list[QuarantineEntry], list[str]]:
    """
    격리 표를 읽고 (유효한 항목, 문제)를 돌려준다. 표 · 칸(test · reason · expires)이 없으면 멈추고, 날짜가 틀렸거나 만료가 지났으면 문제다
    (지난 격리는 풀든 사유를 새로 적든 사람이 정한다).
    """
    path = project_root / QUARANTINE_PATH
    list_entry: list[QuarantineEntry] = []
    list_problem: list[str] = []
    for item in require_value(require_table(path), "_quarantined", list, path):
        test, reason, expires = (require_value(item, key, str, path) for key in ("test", "reason", "expires"))
        try:
            expiry = datetime.date.fromisoformat(expires)
        except ValueError:
            list_problem.append(f"{QUARANTINE_PATH}: `{test}` 의 expires '{expires}' 는 YYYY-MM-DD 가 아니다")
            continue
        if expiry < today:
            list_problem.append(f"{QUARANTINE_PATH}: `{test}` 의 격리가 {expires} 에 끝났다 — 고쳐서 빼거나 사유와 새 만료를 적는다")
            continue
        list_entry.append(QuarantineEntry(test, reason, expiry))
    return list_entry, list_problem


def make_ctest_name_regex(list_name: Iterable[str]) -> str:
    """ctest `-R` · `-E` 정규식(테스트 이름 그대로, 정규식 글자는 이스케이프). 비면 빈 글."""
    return "|".join(f"^{re.escape(name)}$" for name in list_name)


def make_ctest_exclude(list_entry: Sequence[QuarantineEntry]) -> str:
    """격리 표의 ctest `-E` 정규식."""
    return make_ctest_name_regex(entry.test for entry in list_entry)


# ------------------------------------------------------------------------------
# 묶음 검증의 통과 기록 · 실패 표 · push 게이트
# ------------------------------------------------------------------------------
VERIFY_FOLDER = Path("build") / "Verify"   # 묶음 검증의 기록 · 잠금 · 로그
STAGES_FILE = VERIFY_FOLDER / "stages.json"
OK_FILE = VERIFY_FOLDER / "ok"
FAILED_TESTS_FILE = VERIFY_FOLDER / "failed_tests.json"   # 기록 칸 → 진 커밋 · 진 테스트 이름(이어 돌기). 실패 요약(FAILURES_*)은 실행마다 비우고 이것은 다음 실행까지 남긴다
PASSED_ITEMS_FILE = VERIFY_FOLDER / "passed_items.json"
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
    category: str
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
        return VerifyFailure(stage, str(report.get(ReportKey.name, "")), str(report.get(ReportKey.failureType) or report.get(ReportKey.result, "")),
                             str(report.get(ReportKey.reason, "")), str(report.get(ReportKey.backend, "")), log, find_dump_path(log), rerun=rerun or reproduce)

    @staticmethod
    def from_quarantine_problems(stage: str, list_problem: Sequence[str]) -> list[VerifyFailure]:
        """격리 표(Quarantine.json) 검사의 문제 줄. 표를 고친 뒤 같은 검사는 `--dry-run` 이 몇 초 만에 다시 돈다."""
        return [VerifyFailure(stage, QUARANTINE_TABLE, "Quarantine", problem, log=QUARANTINE_TABLE, rerun="bash Scripts/verify/preflight.sh --dry-run")
                for problem in list_problem]

    def format_row(self) -> str:
        cells = (self.time, self.stage, self.item, self.backend or "-", self.category, make_one_line(self.reason), self.log or "-", self.dump or "-", self.rerun or "-")
        return "| " + " | ".join(_make_table_cell(cell) for cell in cells) + " |"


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


def _is_listed_path(path: str, list_prefix: Sequence[str]) -> bool:
    """@p path 가 경로 줄 @p list_prefix 에 드나 — 줄은 `/` 로 끝나면 폴더, `*` 가 있으면 글롭, 아니면 파일 하나다."""
    return any(fnmatch.fnmatchcase(path, prefix) if "*" in prefix else path.startswith(prefix) if prefix.endswith("/") else path == prefix for prefix in list_prefix)


def is_non_input(path: str, list_prefix: Sequence[str]) -> bool:
    """`.md` 는 어느 폴더든 입력이 아니다(사용자 결정 2026-12-22: 문서는 검증 없이 push). 나머지는 `list_prefix` 에 든 경로다(`_is_listed_path`)."""
    return path.endswith(".md") or _is_listed_path(path, list_prefix)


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


def decide_scope_base(map_stage: dict[str, str], list_record: Sequence[str], fallback: str, sha: str, is_ancestor: Callable[[str, str], bool],
                      gates_push: bool = True) -> tuple[str, str]:
    """
    (변경 범위의 기준, 까닭). @p list_record 단계가 통과한 커밋 가운데 @p fallback 의 자손이고 @p sha 의 조상인 것에서 가장 새것, 없으면 @p fallback 이다.
    통과한 커밋까지 바뀐 파일은 그 단계가 이미 봤다. origin/main 을 기준으로 두면 push 가 밀린 만큼 범위가 커져 본 파일을 다시 본다
    (2026-11-29 325 커밋이 밀려 tidy 1556 TU · 헤더 단독 820 TU · std 컨테이너 1331 TU). CI 의 마지막 통과 커밋(last known good) 자리다.
    `is_ancestor(a, b)` 는 a 가 b 의 조상(같은 커밋 포함)인가.
    @p gates_push 가 거짓인 단계(push 뒤에 도는 tidy · periodic)는 push 된 커밋을 통과한 적이 없을 수 있다. @p fallback 보다 앞선 기록도 기준으로 쓴다 —
    push 가 origin/main 을 HEAD 로 옮긴 뒤 기록을 버리면 범위가 비어, 아무 파일도 보지 않고 통과했다(2026-12-28 b613f3d585 의 tidy 가 TU 0).
    """
    list_valid = [recorded for recorded in dict.fromkeys(map_stage[record] for record in list_record if map_stage.get(record))
                  if (not gates_push or is_ancestor(fallback, recorded)) and is_ancestor(recorded, sha)]
    newest = next((recorded for recorded in list_valid if not any(other != recorded and is_ancestor(recorded, other) for other in list_valid)), None)
    if newest is None:
        return fallback, f"{'·'.join(list_record)} 통과 기록이 {fallback} 뒤 · 이 커밋 앞에 없다 - {fallback} 뒤를 본다"
    record = next(record for record in list_record if map_stage.get(record) == newest)
    return newest, f"{record} 가 {newest[:10]} 에서 통과했다 - 그 뒤 바뀐 것만 본다"


def find_scope_base(project_root: Path, sha: str, list_record: Sequence[str], fallback: str, gates_push: bool = True) -> tuple[str, str]:
    """`decide_scope_base` 를 기록 파일 · git 으로 부른다."""
    return decide_scope_base(read_stages(get_main_working_tree(project_root)), list_record, fallback, sha,
                             lambda ancestor, descendant: run_git(["merge-base", "--is-ancestor", ancestor, descendant], cwd=project_root).return_code == 0, gates_push)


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
    진 이름과 같은 커밋에 묶여, 다음 실행이 진 체인에서 나머지 단계와 그 뒤 바뀐 것이 닿는 단계만 돈다(`stage_scope.merge_pending`).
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


VERIFY_SCRIPT_FOLDER = "Scripts/verify/"
VERIFY_TEST_FOLDER = f"{SCRIPT_TEST_ROOT}verify/"   # 검증 스크립트의 자체 테스트 — 어느 단계의 코드도 쓰지 않고, 띄우는 단계가 `Stage.script_inputs` 로 적는다
COMMAND_LITERAL = re.compile(r"Constant\(value='([a-z-]+)'\)")   # 정의의 코드(`ast.dump`)에 든 글자 리터럴 가운데 명령 이름 꼴


@functools.lru_cache(maxsize=None)
def _read_stage_scripts(stage: str) -> tuple[Mapping[str, frozenset[str]], tuple[str, ...]] | None:
    """
    단계 @p stage(통과 기록 이름)가 실행하는 검증 스크립트 — (파일 → 그 파일에서 쓰는 최상위 정의 이름, 코드 밖에서 실행하는 경로 `Stage.script_inputs`).
    그 기록의 단계가 없으면 None 이다(가리지 않는다). 손으로 적는 목록이 없다. 단계가 부르는 것을 고치면 판정이 따라온다(Bazel 이 액션의 입력을 규칙에서 읽는 자리).
    뿌리는 묶음 검증 명령의 모듈과 그 단계의 클래스이고, 거기서 이름으로 닿는 최상위 정의를 따라간다(`lint_rule.find_used_definitions` — 린트가 규칙마다 제 코드를 가르는 장치).
    자식으로 띄우는 검증 명령은 인자 목록의 글자 리터럴(`[*SCRIPTS, "load-budget", …]`)에서 찾아 그 명령의 모듈을 뿌리에 더한다.
    `VERIFY_SCRIPT_FOLDER` 만 가린다: 이 폴더는 import 차례의 끝이라(FolderLayout 3 절, 린트 `python-style`) 빌드 · ctest 가 부르는 다른 폴더의 명령이 이 폴더를 실행하지 못한다.
    다른 폴더의 스크립트는 빌드 · ctest 가 어느 것을 부르는지 여기서 알 수 없어 모든 단계의 입력으로 남는다.
    shortcut: 문장에 끼운 명령 이름(`f"… Scripts {name}"`)과 글로 찾는 이름(`getattr`)은 보지 못한다, 단계가 스크립트를 그렇게 부르게 되면 올린다.
    """
    from common.repo_index import get_module_file
    from lint.lint_rule import find_used_definitions
    from verify.preflight_stages import list_stages   # 단계 표가 이 모듈을 import 한다

    list_stage = [item for item in list_stages() if item.record == stage]
    if not list_stage:
        return None
    find_file = functools.cache(get_module_file)
    set_root = {(COMMANDS["preflight"].module, "*"), *((type(item).__module__, type(item).__name__) for item in list_stage)}
    while True:
        map_used = find_used_definitions(set_root)
        set_command = {(COMMANDS[name].module, "*") for (module, _), definition in map_used.items() if find_file(module).startswith(VERIFY_SCRIPT_FOLDER)
                       for name in COMMAND_LITERAL.findall(definition.code) if name in COMMANDS}
        if set_command <= set_root:
            break
        set_root |= set_command
    map_name: dict[str, set[str]] = {}
    for module, name in map_used:
        map_name.setdefault(find_file(module), set()).add(name)
    return ({path: frozenset(set_name) for path, set_name in map_name.items() if path.startswith(VERIFY_SCRIPT_FOLDER)},
            tuple(path for item in list_stage for path in item.script_inputs))


def _is_stage_script(path: str) -> bool:
    """단계마다 실행하는지 가리는 파일인가(검증 스크립트와 그 자체 테스트). 패키지 표지(`__init__.py`)는 폴더의 import 를 바꾸므로 늘 입력이다."""
    return path.startswith((VERIFY_SCRIPT_FOLDER, VERIFY_TEST_FOLDER)) and path.endswith(".py") and not path.endswith("/__init__.py")


def _list_unused_scripts(stage: str, list_path: Iterable[str]) -> list[str]:
    """@p list_path 가운데 단계 @p stage 가 정의 하나도 쓰지 않고 코드 밖에서도 실행하지 않는 검증 스크립트."""
    scripts = _read_stage_scripts(stage)
    return [] if scripts is None else [path for path in list_path if _is_stage_script(path) and path not in scripts[0] and not _is_listed_path(path, scripts[1])]


def _list_unchanged_scripts(project_root: Path, stage: str, recorded: str, sha: str, list_changed: Sequence[str]) -> list[str]:
    """
    @p list_changed 가운데 단계 @p stage 가 쓰는 정의가 @p recorded 와 @p sha 사이 그대로인 검증 스크립트 — 파일은 바뀌었어도 이 단계의 명령 · 판정은 같다
    (`preflight_stages.py` 의 load 단계만 고친 커밋은 build · cpu · gpu-release 를 다시 돌지 않는다). 어느 판이든 읽지 못한 파일은 바뀐 것으로 둔다.
    """
    scripts = _read_stage_scripts(stage)
    list_path = [] if scripts is None else [path for path in list_changed if _is_stage_script(path) and path in scripts[0]]
    if not list_path:
        return []
    from lint.lint_rule import read_definitions

    map_blob = read_blobs(project_root, [f"{commit}:{path}" for path in list_path for commit in (recorded, sha)])

    def read_codes(commit: str, path: str) -> dict[str, str] | None:
        blob = map_blob[f"{commit}:{path}"]
        try:
            return None if blob is None else {name: definition.code for name, definition in read_definitions(path.removeprefix("Scripts/").removesuffix(".py").replace("/", "."), blob.decode("utf-8")).items()}
        except (SyntaxError, UnicodeDecodeError):
            return None

    list_same: list[str] = []
    for path in list_path:
        old, new = read_codes(recorded, path), read_codes(sha, path)
        if old is not None and new is not None and all(name in old and name in new and old[name] == new[name] for name in scripts[0][path]):
            list_same.append(path)
    return list_same


def _read_listed_non_inputs(project_root: Path, stage: str) -> list[str]:
    """`_nonInputPaths` 에 `_stageNonInputPaths` 가운데 단계 @p stage 의 것을 더한 것."""
    map_stage_path = read_verify_list_table("_stageNonInputPaths", project_root)
    return [*read_verify_list("_nonInputPaths", project_root), *(path for path, list_stage in map_stage_path.items() if stage in list_stage)]


def read_non_input_paths(project_root: Path, stage: str) -> list[str]:
    """단계 @p stage 의 입력이 아닌 경로 — Scripts/verify/Verify.json 의 두 표와, 그 단계가 실행하지 않는 검증 스크립트 파일(`_read_stage_scripts`)."""
    list_script = [path.relative_to(project_root).as_posix() for folder in (VERIFY_SCRIPT_FOLDER, VERIFY_TEST_FOLDER) for path in sorted((project_root / folder).rglob("*.py"))]
    return [*_read_listed_non_inputs(project_root, stage), *_list_unused_scripts(stage, list_script)]


def _read_changed_non_inputs(project_root: Path, stage: str, recorded: str, sha: str, list_changed: Sequence[str]) -> list[str]:
    """
    @p recorded 와 @p sha 사이 바뀐 @p list_changed 를 가를 단계 @p stage 의 입력이 아닌 경로(`build.shipping` 은 build 의 것) — Verify.json 의 두 표와,
    바뀐 검증 스크립트 가운데 이 단계가 실행하지 않거나 쓰는 정의가 그대로인 것. 스크립트를 가르는 일(`_read_stage_scripts`, 처음에 몇 초)은 검증 스크립트가 바뀐 때만 한다.
    """
    owner = stage.partition(".")[0]
    list_prefix = _read_listed_non_inputs(project_root, owner)
    if any(_is_stage_script(path) for path in list_changed):
        list_prefix += [*_list_unused_scripts(owner, list_changed), *_list_unchanged_scripts(project_root, owner, recorded, sha, list_changed)]
    return list_prefix


def list_stage_input_changes(project_root: Path, stage: str, recorded: str, sha: str) -> list[str]:
    """@p recorded 와 @p sha 사이 바뀐 파일(지운 것도 든다) 가운데 단계 @p stage 의 입력 — `read_skip_decision` 이 그 단계를 다시 돌게 하는 파일이다. 못 견주면 RuntimeError."""
    list_changed = list_changed_between(project_root, recorded, sha)
    return find_input_changes(list_changed, _read_changed_non_inputs(project_root, stage, recorded, sha, list_changed))


def read_skip_decision(project_root: Path, stage: str, sha: str) -> tuple[bool, str]:
    """
    `decide_skip` 을 기록 파일 · git · Scripts/verify/Verify.json 으로 부른다 — (통과 기록 @p stage 가 @p sha 를 덮나, 까닭).
    입력이 아닌 경로는 `_read_changed_non_inputs` 다.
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
    return decide_skip(stage, sha, map_stage, list_changed, _read_changed_non_inputs(project_root, stage, recorded or "", sha, list_changed or ()))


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
