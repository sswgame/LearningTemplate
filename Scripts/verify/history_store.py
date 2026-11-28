"""
시나리오 · 테스트 실행 이력(sqlite) — 보고 쌓기, 흔들림 · p95 추세 · 느려짐 · 단계 시간 · 시간표, 격리 표. 명령은 `verify_history.py` 다.
"""

from __future__ import annotations

import datetime
import json
import re
import sqlite3
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Sequence

from common.config_file import require_config, require_value



DEFAULT_DATABASE = Path("Saved") / "TestHistory" / "history.sqlite"
QUARANTINE_PATH = Path("Config") / "Rules" / "TestSelection" / "Quarantine.json"
RUN_KINDS = ("verify", "manual", "rerun")
STAGE_RESULTS = ("passed", "failed", "skipped")
SLOW_MIN_SAMPLES = 3
SCENARIO_COSTS_PATH = Path("Config") / "Dev" / "ScenarioCosts.json"
# 건너뜀(환경이 없어 돌지 않았다)은 실패가 아니다 — 흔들림 · 실패 수에서 통과 쪽에 둔다(단위 테스트 보고의 `skipped` 와 같은 뜻).
PASSED_RESULTS = frozenset({"Passed", "Skipped"})
# 부모 보고(`AutomationPerBackend`)에서 제 보고 없이 끝나도 크래시로 세지 않는 백엔드 결과(Config/Engine/ProcessExitCodes.json 의 label). 건너뜀(13 · 77)은 보고 없이 끝날 수 있다.
SKIP_EXIT_LABELS = frozenset({"skipped", "backendUnavailable"})
PARENT_REPORT_NAME = "parent.json"   # `-scenario-report` 없이 돈 per-backend 실행의 부모 보고(기본 폴더 안)
CRASH_RESULT = "Crash"               # 보고 없이 끝난 단계의 결과(`read_parent_report` 가 짓는다)
DUMP_PATH = re.compile(r"\S+\.dmp\b")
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


@dataclass(frozen=True)
class TestStats:
    name: str
    backend: str
    runs: int
    failures: int
    flakiness: float
    p95_recent: float
    p95_previous: float

    def get_trend(self) -> float:
        """최근 절반의 p95 / 앞 절반의 p95. 앞이 0 이면 1(비교할 것이 없다)."""
        return self.p95_recent / self.p95_previous if self.p95_previous > 0 else 1.0


@dataclass(frozen=True)
class StageRun:
    path: str            # 시나리오 에셋 경로
    name: str            # 시나리오 이름(보고의 `name`)
    report_path: Path    # 자식이 쓸 단계 보고(`AutomationScenarioChain::makeStageReportPath`)
    report: dict | None  # 읽은 보고 · 보고 없이 끝난 단계의 지은 `Crash` 보고 · 돌지 않은 단계(None)


@dataclass(frozen=True)
class BackendRun:
    backend: str
    result: str            # 부모가 적은 결과 이름(ProcessExitCodes.json label · crashed · unfinished)
    exit_code: int | None
    log: str
    stages: list[StageRun]

    def is_skipped(self) -> bool:
        return self.result in SKIP_EXIT_LABELS


def read_json_object(path: Path) -> dict | None:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None
    return document if isinstance(document, dict) else None


def is_stage_report(document: dict) -> bool:
    return {"name", "result", "startedAtUnixMs"} <= document.keys()


def is_parent_report(document: dict) -> bool:
    return isinstance(document.get("backends"), list) and "scenario" in document


def make_stage_report_path(report_path: Path, stage_index: int, stage_count: int) -> Path:
    """`AutomationScenarioChain::makeStageReportPath` 와 같은 규칙. 단계가 여럿이면 확장자 앞에 1 부터 센 번호를 넣는다."""
    return report_path if stage_count <= 1 else report_path.with_name(f"{report_path.stem}.{stage_index + 1}{report_path.suffix}")


def find_dump_path(log_path: str) -> str:
    """자식 로그의 크래시 보고 파일 목록(`CrashHandler::writeReport`)에 적힌 덤프 경로. 없으면 빈 글."""
    try:
        list_dump = DUMP_PATH.findall(Path(log_path).read_text(encoding="utf-8", errors="replace")) if log_path else []
    except OSError:
        return ""
    return list_dump[-1] if list_dump else ""


def make_crash_report(name: str, backend: str, entry: dict) -> dict:
    """보고 없이 끝난 단계의 보고. 자식의 종료 결과 · 덤프 · 로그를 까닭에 적는다."""
    log = str(entry.get("log", ""))
    reason = f"보고 없이 끝났다({entry.get('result', '')}, 종료 코드 {entry.get('exitCode')}), 덤프 {find_dump_path(log) or '없음'} · 로그 {log}"
    exit_code = entry.get("exitCode")
    return {"name": name, "backend": backend, "result": CRASH_RESULT, "exitCode": exit_code if isinstance(exit_code, int) else -1, "wallMilliseconds": 0,
            "startedAtUnixMs": int(entry["startedAtUnixMs"]), "reason": reason, "failure": {"kind": CRASH_RESULT, "step": "", "reason": reason}, "log": log}


def read_parent_report(parent_path: Path) -> list[BackendRun]:
    """
    부모 보고(`AutomationPerBackend` 의 `backends[]`)가 띄운 실행. 백엔드 · 단계 목록은 자식 보고가 생긴 폴더가 아니라 이 보고에서 정한다(죽은 자식은 보고를 남기지 않는다).
    건너뛰지 않은 백엔드에서 처음 보고가 빠진 단계는 그 자식이 끝난 자리라 `Crash` 보고를 지어 넣는다. 그 뒤 단계는 돌지 않았다(None).
    앞 단계가 지고 체인이 멈춘 자식(`failed`)은 빠진 단계가 크래시가 아니다. 부모 보고가 없거나 칸이 빠졌으면(옛 앱) 멈춘다.
    """
    parent = read_json_object(parent_path)
    if parent is None or not is_parent_report(parent):
        raise ValueError(f"{parent_path}: 부모 보고가 없거나 형식이 다르다. 체인을 지금 앱으로 다시 돌린다")
    list_run: list[BackendRun] = []
    for entry in parent["backends"]:
        if "stages" not in entry or "startedAtUnixMs" not in entry:
            raise ValueError(f"{parent_path}: 백엔드 {entry.get('backend')} 에 stages · startedAtUnixMs 가 없다(옛 앱의 보고). 다시 빌드해 돌린다")
        list_stage = read_stage_runs(entry)
        list_run.append(BackendRun(str(entry["backend"]), str(entry.get("result", "")), entry.get("exitCode"), str(entry.get("log", "")), list_stage))
    return list_run


def read_stage_runs(entry: dict) -> list[StageRun]:
    """
    띄운 쪽이 기대한 단계 목록(`entry["stages"]`, 경로 · 이름) 대 자식이 쓴 보고. 부모 보고의 백엔드 칸 하나, 또는 부모 없이 띄운 프로세스 하나(`process_session`)가 같은 꼴로 부른다.
    칸: backend · result(ProcessExitCodes.json label) · exitCode · log · report(`-scenario-report` 경로) · startedAtUnixMs · stages.
    """
    backend, result = str(entry.get("backend", "")), str(entry.get("result", ""))
    list_stage_entry = entry["stages"]
    list_stage: list[StageRun] = []
    is_ended = result in SKIP_EXIT_LABELS
    for index, stage in enumerate(list_stage_entry):
        report_path = make_stage_report_path(Path(str(entry.get("report", ""))), index, len(list_stage_entry))
        report = read_json_object(report_path)
        if report is not None and not is_stage_report(report):
            report = None
        if report is None and not is_ended:
            is_ended = True
            is_halted = result == "failed" and any(previous.report is not None and previous.report.get("result") not in PASSED_RESULTS for previous in list_stage)
            report = None if is_halted else make_crash_report(str(stage["name"]), backend, entry)
        list_stage.append(StageRun(str(stage["path"]), str(stage["name"]), report_path, report))
    return list_stage


def read_reports(list_root: Iterable[Path]) -> list[dict]:
    """
    폴더 아래 실행의 보고. 부모 보고가 있는 실행은 `read_parent_report` 가 정한 단계마다 하나(보고 없이 끝난 단계는 `Crash`),
    부모 없이 혼자 돈 실행은 제 보고(이름 · 결과 · 시작 시각이 있는 JSON)다. 다른 JSON 은 건너뛴다(같은 폴더에 측정 파일이 있다).
    """
    list_parent: list[Path] = []
    map_stage: dict[Path, dict] = {}
    for root in list_root:
        for path in sorted(root.rglob("*.json")):
            document = read_json_object(path)
            if document is None:
                continue
            if is_parent_report(document):
                list_parent.append(path)
            elif is_stage_report(document):
                map_stage[path.resolve()] = document
    list_report: list[dict] = []
    set_claimed: set[Path] = set()
    for parent_path in list_parent:
        for run in read_parent_report(parent_path):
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
        started = int(report["startedAtUnixMs"])
        is_this_run = since_unix_ms is None or started >= since_unix_ms
        rows.append((report["name"], report.get("backend", ""), report.get("game", ""), report["result"], int(report.get("exitCode", 0)),
                     int(report.get("wallMilliseconds", 0)), started, commit_sha if is_this_run else "", run_kind if is_this_run else "manual"))
    connection.executemany("INSERT OR IGNORE INTO run (name, backend, game, result, exitCode, wallMilliseconds, startedAtUnixMs, commitSha, runKind) "
                           "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)", rows)
    connection.commit()
    return connection.total_changes - before


def find_report_commits(connection: sqlite3.Connection, list_report: Iterable[dict]) -> set[str]:
    """보고들이 돈 커밋 — 묶음 검증이 쌓을 때 붙인 것(손으로 돈 실행은 없다)."""
    list_row = [connection.execute("SELECT commitSha FROM run WHERE name = ? AND backend = ? AND startedAtUnixMs = ?",
                                   (report["name"], report.get("backend", ""), int(report["startedAtUnixMs"]))).fetchone() for report in list_report]
    return {row[0] for row in list_row if row is not None and row[0]}


def find_slow_runs(connection: sqlite3.Connection, list_report: Iterable[dict], slow_factor: float) -> list[str]:
    """보고 가운데 통과했는데 같은 (이름, 백엔드)의 앞선 통과 실행 p95 의 `slow_factor` 배를 넘은 것. ingest 전에 부른다(자기 자신을 표본에 넣지 않게)."""
    list_warning: list[str] = []
    for report in list_report:
        if report["result"] != "Passed":
            continue
        previous = [float(row[0]) for row in connection.execute(
            "SELECT wallMilliseconds FROM run WHERE name = ? AND backend = ? AND result = 'Passed' AND startedAtUnixMs < ?",
            (report["name"], report.get("backend", ""), int(report["startedAtUnixMs"])))]
        if len(previous) < SLOW_MIN_SAMPLES:
            continue
        p95 = compute_percentile(previous, 0.95)
        wall = float(report.get("wallMilliseconds", 0))
        if p95 > 0 and wall > slow_factor * p95:
            list_warning.append(f"{report['name']} [{report.get('backend', '')}] {wall:.0f} ms — 지난 p95 {p95:.0f} ms 의 {wall / p95:.1f} 배")
    return list_warning


def record_stage(connection: sqlite3.Connection, name: str, commit_sha: str, result: str, seconds: float, now_unix_ms: int, slow_factor: float) -> str | None:
    """단계 시간을 쌓고, 통과한 단계가 지난 통과 시간 p95 의 `slow_factor` 배를 넘으면 경고 글을 돌려준다."""
    previous = [float(row[0]) for row in connection.execute("SELECT seconds FROM stage WHERE name = ? AND result = 'passed'", (name,))]
    connection.execute("INSERT OR REPLACE INTO stage VALUES (?, ?, ?, ?, ?)", (name, commit_sha, result, seconds, now_unix_ms))
    connection.commit()
    if result != "passed" or len(previous) < SLOW_MIN_SAMPLES:
        return None
    p95 = compute_percentile(previous, 0.95)
    return f"단계 {name} {seconds:.0f} 초 — 지난 p95 {p95:.0f} 초의 {seconds / p95:.1f} 배" if p95 > 0 and seconds > slow_factor * p95 else None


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
    index = max(0, min(len(ordered) - 1, int(round(ratio * len(ordered) + 0.5)) - 1))
    return float(ordered[index])


def compute_stats(connection: sqlite3.Connection, min_runs: int) -> list[TestStats]:
    list_stats: list[TestStats] = []
    rows = connection.execute("SELECT name, backend, result, wallMilliseconds FROM run ORDER BY name, backend, startedAtUnixMs").fetchall()
    groups: dict[tuple[str, str], list[tuple[str, int]]] = {}
    for name, backend, result, wall in rows:
        groups.setdefault((name, backend), []).append((result, wall))
    for (name, backend), list_run in groups.items():
        if len(list_run) < min_runs:
            continue
        list_passed = [result in PASSED_RESULTS for result, _ in list_run]
        flips = sum(1 for previous, current in zip(list_passed, list_passed[1:]) if previous != current)
        half = len(list_run) // 2
        list_wall = [float(wall) for _, wall in list_run]
        list_stats.append(TestStats(name, backend, len(list_run), list_passed.count(False), flips / (len(list_run) - 1),
                                   compute_percentile(list_wall[half:], 0.95), compute_percentile(list_wall[:half], 0.95)))
    return sorted(list_stats, key=lambda stats: (-stats.flakiness, -stats.get_trend(), stats.name))


def compute_scenario_costs(connection: sqlite3.Connection) -> dict[str, float]:
    """시나리오 → 초. 통과한 실행만(진 실행은 시간 제한에서 잘린다), 백엔드마다 p50 을 내 더한다 — 체인은 한 시나리오를 백엔드마다 차례로 돈다."""
    rows = connection.execute("SELECT name, backend, wallMilliseconds FROM run WHERE result = 'Passed'").fetchall()
    groups: dict[str, dict[str, list[float]]] = {}
    for name, backend, wall in rows:
        groups.setdefault(name, {}).setdefault(backend, []).append(float(wall))
    return {name: round(sum(compute_percentile(list_wall, 0.5) for list_wall in by_backend.values()) / 1000.0, 1)
            for name, by_backend in sorted(groups.items())}


def find_scenario_cost(map_cost: dict[str, float], name: str) -> float:
    """표의 초. 표에 없는 시나리오(새로 더했다)는 표의 중앙값이다. 표가 비면 나눌 근거가 없어 오류다."""
    if name in map_cost:
        return map_cost[name]
    if not map_cost:
        raise ValueError(f"{SCENARIO_COSTS_PATH} 가 비었다 — `verify-history costs --write` 로 먼저 쓴다")
    return compute_percentile(list(map_cost.values()), 0.5)


def make_scenario_costs_text(map_cost: dict[str, float]) -> str:
    return json.dumps({"_comment": "verify-history costs --write 가 쓴다 — 시나리오 → 초(통과한 실행의 백엔드별 p50 합). 사람이 커밋할 때만 바뀐다",
                       "scenarioSeconds": map_cost}, ensure_ascii=False, indent=2) + "\n"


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
    for item in require_value(require_config(path), "_quarantined", list, path):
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


def make_ctest_exclude(list_entry: Sequence[QuarantineEntry]) -> str:
    """ctest `-E` 정규식(테스트 이름 그대로 — 정규식 글자는 이스케이프). 비면 빈 글."""
    return "|".join(f"^{re.escape(entry.test)}$" for entry in list_entry)
