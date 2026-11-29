"""
Scripts/common/automation_report_keys.py

`Config/Dev/AutomationReportKeys.json`(자동화 시나리오 보고 JSON 키의 정본) 읽기. C++ 상수 헤더 생성기(`generate/automation_report_keys.py`)와
보고를 읽는 스크립트가 함께 쓴다. 스크립트는 `ReportKey.<키>` 로 쓴다(표에 없는 이름이면 AttributeError 로 멈춘다).
표가 없거나 키가 겹치거나 camelCase 가 아니면 `ConfigError` 로 멈춘다(폴백 없음).
"""

from __future__ import annotations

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
