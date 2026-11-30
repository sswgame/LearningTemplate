"""
시나리오 단계 보고(`-scenario-report`) 읽기와 판정. 띄운 쪽이 기대한 단계 목록을 보고와 견주고, 보고 없이 끝난 단계는 `Crash` 보고를 지어 넣는다.
체인 부모 보고(`verify/history_store.read_parent_report`)와 묶음 실행기(`common/process_session`)가 함께 쓴다.
키 이름은 `ReportKey`(Config/Dev/AutomationReportKeys.json)로 쓴다. 지은 보고도 자식이 쓰는 보고와 같은 표를 따른다.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path

from .config_file import read_json
from .automation_report_keys import ReportKey
from .app_exit_codes import AppExitLabel

# 건너뜀(환경이 없어 돌지 않았다)은 실패가 아니다 — 흔들림 · 실패 수에서 통과 쪽에 둔다(단위 테스트 보고의 `skipped` 와 같은 뜻).
PASSED_RESULTS = frozenset({"Passed", "Skipped"})
# 부모 보고(`AutomationPerBackend`)에서 제 보고 없이 끝나도 크래시로 세지 않는 백엔드 결과(종료 코드 표의 label). 건너뜀은 보고 없이 끝날 수 있다.
SKIP_EXIT_LABELS = frozenset({AppExitLabel.Skipped, AppExitLabel.RHIUnusableHere})
CRASH_RESULT = "Crash"               # 보고 없이 끝난 단계의 결과(`read_stage_runs` 가 짓는다)
DUMP_PATH = re.compile(r"\S+\.dmp\b")


@dataclass(frozen=True)
class StageRun:
    path: str            # 시나리오 에셋 경로
    name: str            # 시나리오 이름(보고의 `name`)
    report_path: Path    # 자식이 쓸 단계 보고(`AutomationScenarioChain::makeStageReportPath`)
    report: dict | None  # 읽은 보고 · 보고 없이 끝난 단계의 지은 `Crash` 보고 · 돌지 않은 단계(None)


def read_json_object(path: Path) -> dict | None:
    try:
        document = read_json(path)
    except (OSError, json.JSONDecodeError):
        return None
    return document if isinstance(document, dict) else None


def is_stage_report(document: dict) -> bool:
    return {ReportKey.name, ReportKey.result, ReportKey.startedAtUnixMs} <= document.keys()


def read_stage_report(path: Path) -> dict | None:
    """단계 보고 하나. 없거나 단계 보고 꼴이 아니면(측정 파일 · 부모 보고) None."""
    document = read_json_object(path)
    return document if document is not None and is_stage_report(document) else None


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
    log = str(entry.get(ReportKey.log, ""))
    exit_code = entry.get(ReportKey.exitCode)
    reason = f"보고 없이 끝났다({entry.get(ReportKey.result, '')}, 종료 코드 {exit_code}), 덤프 {find_dump_path(log) or '없음'} · 로그 {log}"
    return {ReportKey.name: name, ReportKey.backend: backend, ReportKey.result: CRASH_RESULT, ReportKey.exitCode: exit_code if isinstance(exit_code, int) else -1,
            ReportKey.wallMilliseconds: 0, ReportKey.startedAtUnixMs: int(entry[ReportKey.startedAtUnixMs]), ReportKey.reason: reason,
            ReportKey.failure: {ReportKey.kind: CRASH_RESULT, ReportKey.step: "", ReportKey.reason: reason}, ReportKey.log: log}


def read_stage_runs(entry: dict) -> list[StageRun]:
    """
    띄운 쪽이 기대한 단계 목록(`entry["stages"]`, 경로 · 이름) 대 자식이 쓴 보고. 부모 보고의 백엔드 칸 하나, 또는 부모 없이 띄운 프로세스 하나(`process_session`)가 같은 꼴로 부른다.
    칸: backend · result(ProcessExitCodes.json label) · exitCode · log · report(`-scenario-report` 경로) · startedAtUnixMs · stages.
    """
    backend, result = str(entry.get(ReportKey.backend, "")), str(entry.get(ReportKey.result, ""))
    list_stage_entry = entry[ReportKey.stages]
    list_stage: list[StageRun] = []
    is_ended = result in SKIP_EXIT_LABELS
    for index, stage in enumerate(list_stage_entry):
        report_path = make_stage_report_path(Path(str(entry.get(ReportKey.report, ""))), index, len(list_stage_entry))
        report = read_json_object(report_path)
        if report is not None and not is_stage_report(report):
            report = None
        if report is None and not is_ended:
            is_ended = True
            is_halted = result == AppExitLabel.Failed and any(previous.report is not None and previous.report.get(ReportKey.result) not in PASSED_RESULTS for previous in list_stage)
            report = None if is_halted else make_crash_report(str(stage[ReportKey.name]), backend, entry)
        list_stage.append(StageRun(str(stage[ReportKey.path]), str(stage[ReportKey.name]), report_path, report))
    return list_stage
