"""
시나리오 · 테스트 실행 이력(sqlite) — 보고 쌓기, 흔들림 · p95 추세 · 단계 시간, 격리 표. 명령은 `verify_history.py` 다.
"""

from __future__ import annotations

import datetime
import math
import re
import sqlite3
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Mapping, Sequence

from common.key_tables import ReportKey, ReportKind, StaleReportError, require_test_report
from common.config_file import require_table, require_value
from common.git import run_git_or_raise
from common.content_layout import SCENARIO_NAME
from common.project_constants import DIR_STATE
from common.script_command import CommandError
from common.app_run import PASSED_RESULTS, SKIP_EXIT_LABELS, UNFINISHED_RESULT, AppExitLabel, StageRun, read_json_object, read_stage_runs, to_stage_report


DEFAULT_DATABASE = Path(DIR_STATE) / "TestHistory" / "history.sqlite"   # 지우면 잃는 이력이라 파생물 폴더가 아니다
QUARANTINE_PATH = Path("Scripts/verify/Quarantine.json")
RUN_KINDS = ("verify", "manual", "rerun")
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
    runKind TEXT NOT NULL DEFAULT '',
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
    if document.get(ReportKey.kind) == ReportKind.ScenarioParent:
        return True
    if ReportKey.kind not in document and "backends" in document and ReportKey.scenario in document:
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
    require_test_report(parent, ReportKind.ScenarioParent, parent_path)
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
    return connection


def ingest(connection: sqlite3.Connection, list_report: Iterable[dict], commit_sha: str, run_kind: str = "manual", since_unix_ms: int | None = None) -> int:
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
                     int(report.get(ReportKey.milliseconds, 0)), started, commit_sha if is_this_run else "", run_kind if is_this_run else "manual"))
    connection.executemany("INSERT OR IGNORE INTO run (name, backend, game, result, exitCode, wallMilliseconds, startedAtUnixMs, commitSha, runKind) "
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
        "SELECT commitSha FROM run WHERE runKind = 'verify' AND commitSha != '' GROUP BY commitSha ORDER BY MAX(startedAtUnixMs) DESC LIMIT ?", (commit_window,))]
    groups: dict[tuple[str, str, str], set[bool]] = {}
    for name, backend, sha, result in connection.execute(
            f"SELECT name, backend, commitSha, result FROM run WHERE runKind = 'verify' AND commitSha IN ({','.join('?' * len(list_commit))})", list_commit):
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
    (지금 이름, 백엔드)마다 흔들림 · 걸린 시간 p95 추세. 묶음 검증의 실행(`runKind = 'verify'`)만 본다 — 손 · 다시 돌리기 실행은 다른 코드 · 다른 부하에서 돌아
    흔들림 판정(`find_flaky`)과 같은 까닭으로 뺀다. 옛 이름의 실행은 @p map_rename(`read_scenario_renames`)으로 지금 이름에 모은다.
    """
    list_stats: list[TestStats] = []
    rows = connection.execute("SELECT name, backend, result, wallMilliseconds FROM run WHERE runKind = 'verify' ORDER BY startedAtUnixMs").fetchall()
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
