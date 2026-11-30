"""
Scripts/common/automation_report_keys.py

`Config/Dev/AutomationReportKeys.json`(테스트 보고 JSON 키의 정본) 읽기와 테스트 보고 공통 형식(단위 · 시나리오 단계 · 시나리오 부모 · 행 감시)의 읽기 입구.
C++ 상수 헤더 생성기(`generate/automation_report_keys.py`)와 보고를 읽는 스크립트가 함께 쓴다. 스크립트는 `ReportKey.<키>` 로 쓴다(표에 없는 이름이면 AttributeError 로 멈춘다).
표가 없거나 키가 겹치거나 camelCase 가 아니면 `ConfigError` 로 멈춘다(폴백 없음). 보고는 `read_test_report` 로 읽는다 — 옛 모양이면 `StaleReportError`.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from types import SimpleNamespace

from .config_file import ConfigError, require_config, require_value
from .paths import get_project_root

REPORT_KEYS_PATH = Path("Config") / "Dev" / "AutomationReportKeys.json"
KEY_SHAPE = re.compile(r"[a-z][A-Za-z0-9]*")


def read_report_keys(project_root: Path | None = None) -> list[str]:
    path = (project_root or get_project_root()) / REPORT_KEYS_PATH
    list_key = require_value(require_config(path), "_keys", list, path)
    if not list_key:
        raise ConfigError(path, "`_keys` 가 비었다")
    for key in list_key:
        if not isinstance(key, str) or KEY_SHAPE.fullmatch(key) is None:
            raise ConfigError(path, f"키 {key!r} 는 camelCase 글이어야 한다")
    if len(set(list_key)) != len(list_key):
        raise ConfigError(path, "`_keys` 에 같은 키가 두 번 있다")
    return list_key


#: 보고 키 — `ReportKey.startedAtUnixMs == "startedAtUnixMs"`. 글자를 스크립트마다 다시 적지 않는다.
ReportKey = SimpleNamespace(**{key: key for key in read_report_keys()})

#: 테스트 보고 공통 형식의 판(C++ `TestReportWriter::kReportSchemaVersion`). 저장소 규칙대로 0 에 두고 칸을 바로 바꾼다.
REPORT_SCHEMA_VERSION = 0


class ReportKind:
    """보고의 `kind`(C++ `TestReportKind` 이름)."""
    UnitTest = "UnitTest"
    Scenario = "Scenario"
    ScenarioParent = "ScenarioParent"


class StaleReportError(ValueError):
    """테스트 보고 공통 형식이 아닌 보고(옛 앱이 쓴 것) — 조용히 넘기지 않고 다시 돌리라고 알린다."""


def require_test_report(document: object, kind: str, source: object) -> dict:
    """@p document 가 @p kind 의 테스트 보고 공통 형식(`schemaVersion` · `kind` · `run` · `items[]`)인지 보고 그대로 돌려준다. 아니면 StaleReportError."""
    if (not isinstance(document, dict) or document.get(ReportKey.schemaVersion) != REPORT_SCHEMA_VERSION or document.get(ReportKey.kind) != kind
            or not isinstance(document.get(ReportKey.run), dict) or not isinstance(document.get(ReportKey.items), list)):
        raise StaleReportError(f"{source}: {kind} 테스트 보고 형식(schemaVersion {REPORT_SCHEMA_VERSION} · kind · run · items)이 아니다 — 옛 앱이 쓴 보고다. 다시 빌드해 돌린다")
    return document


def read_test_report(path: Path, kind: str) -> dict:
    """@p path 의 테스트 보고를 읽어 형식을 본다(`require_test_report`). 파일이 없거나 JSON 이 아니면 그 예외 그대로다."""
    return require_test_report(json.loads(path.read_text(encoding="utf-8")), kind, path)


def flatten_scenario_report(document: dict) -> dict:
    """시나리오 단계 보고(항목 하나)를 `run` 칸과 그 항목 칸을 합친 한 사전으로 편다. 단계 하나를 다루는 읽는 쪽이 칸을 한 자리에서 읽는다."""
    list_item = document[ReportKey.items]
    if len(list_item) != 1:
        raise StaleReportError(f"시나리오 보고의 항목이 {len(list_item)} 개다(하나여야 한다)")
    return {**document[ReportKey.run], **list_item[0]}


#: 시나리오 보고의 `run` 칸(C++ `AutomationReportWriter::writeRun`). 나머지 칸은 항목에 있다.
SCENARIO_RUN_KEYS = (ReportKey.backend, ReportKey.game, ReportKey.startedAt, ReportKey.startedAtUnixMs, ReportKey.exitCode, ReportKey.wallLimitMilliseconds,
                     ReportKey.reproduce, ReportKey.hang)


def make_test_report(kind: str, run: dict, list_item: list[dict]) -> dict:
    """공통 형식의 보고 사전(`TestReportWriter` 와 같은 모양). 테스트가 고정 보고를 지을 때 쓴다."""
    return {ReportKey.schemaVersion: REPORT_SCHEMA_VERSION, ReportKey.kind: kind, ReportKey.run: run, ReportKey.items: list_item}


def make_scenario_report(flat: dict) -> dict:
    """편 단계 보고(`flatten_scenario_report` 의 꼴)를 보고 모양으로 되돌린다 — `SCENARIO_RUN_KEYS` 는 `run`, 나머지는 항목 하나."""
    return make_test_report(ReportKind.Scenario, {key: value for key, value in flat.items() if key in SCENARIO_RUN_KEYS},
                            [{key: value for key, value in flat.items() if key not in SCENARIO_RUN_KEYS}])


def read_scenario_report(path: Path) -> dict:
    """시나리오 단계 보고 하나를 읽어 편 사전(`flatten_scenario_report`)으로 돌려준다."""
    return flatten_scenario_report(read_test_report(path, ReportKind.Scenario))
