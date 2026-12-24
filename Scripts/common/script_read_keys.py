"""
Scripts/common/script_read_keys.py

`Config/Dev/ScriptReadKeys.json`(C++ 가 쓰고 파이썬이 읽는 JSON 칸 이름의 정본) 읽기. 생성기(`generators/script_read_keys_header.py`)와 함께 쓴다.
스크립트는 `StateLayoutKey.states` · `FrameProfileReportKey._build` 로 쓴다(표에 없는 이름이면 AttributeError 로 멈춘다).
표의 모양이 틀리면 `ConfigError` 로 멈춘다(폴백 없음).
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path
from types import SimpleNamespace

from .config_file import ConfigError, require_table, require_value
from .project_paths import get_project_root

SCRIPT_KEYS_PATH = Path("Config") / "Dev" / "ScriptReadKeys.json"
KEY_SHAPE = re.compile(r"[a-z][A-Za-z0-9]*")
MEMBER_SHAPE = re.compile(r"_[a-z][A-Za-z0-9]*")


@dataclass(frozen=True)
class MemberRow:
    """리플렉션 형식 하나 — 선언 헤더(include 경로)와 스크립트가 읽는 멤버 이름."""
    header: str
    fields: list[str]


def _require_names(value: object, shape: re.Pattern[str], subject: str, path: Path) -> list[str]:
    if not isinstance(value, list) or not value or any(not isinstance(name, str) or shape.fullmatch(name) is None for name in value):
        raise ConfigError(path, f"`{subject}` 는 {shape.pattern} 꼴 이름의 빈 것이 아닌 목록이어야 한다")
    if len(set(value)) != len(value):
        raise ConfigError(path, f"`{subject}` 에 같은 이름이 두 번 있다")
    return value


def read_script_read_keys(project_root: Path | None = None) -> tuple[dict[str, list[str]], dict[str, MemberRow]]:
    """(`_keys` 묶음 → 키 목록, `_members` 형식 → `MemberRow`)."""
    path = (project_root or get_project_root()) / SCRIPT_KEYS_PATH
    table = require_table(path)
    map_key = {group: _require_names(names, KEY_SHAPE, f"_keys.{group}", path) for group, names in require_value(table, "_keys", dict, path).items()}
    map_member = {}
    for type_name, row in require_value(table, "_members", dict, path).items():
        if not isinstance(row, dict):
            raise ConfigError(path, f"`_members.{type_name}` 은 객체여야 한다")
        map_member[type_name] = MemberRow(require_value(row, "header", str, path), _require_names(row.get("fields"), MEMBER_SHAPE, f"_members.{type_name}.fields", path))
    return map_key, map_member


def _make_namespace(names: list[str]) -> SimpleNamespace:
    return SimpleNamespace(**{name: name for name in names})


_map_key, _map_member = read_script_read_keys()
#: `--write-state-layouts` 글(와 출시 스냅숏의 `states` · `records`)의 키.
StateLayoutKey = _make_namespace(_map_key["StateLayoutKey"])
#: 파괴 해시 로그 줄 본문(C++ `DestructionNetSession::formatHashLine`)의 키.
DestructionHashLineKey = _make_namespace(_map_key["DestructionHashLineKey"])
#: 셰이더 컴파일 계획(C++ `ShaderBatchCooker::writeCompilePlan`)의 키.
ShaderPlanKey = _make_namespace(_map_key["ShaderPlanKey"])
#: 크래시 묶음을 보낸 로그 줄 본문(C++ `TelemetryUploadSubsystem::uploadCrashReports`)의 키.
CrashReportsSentKey = _make_namespace(_map_key["CrashReportsSentKey"])
#: 크래시 묶음 매니페스트(C++ `CrashReportSubsystem`)의 키. 스크립트가 써서 C++ 가 읽는다.
CrashReportManifestKey = _make_namespace(_map_key["CrashReportManifestKey"])
#: 골든 메타(C++ `AutomationGoldenUtil::makeMetaText`)의 키.
GoldenMetaKey = _make_namespace(_map_key["GoldenMetaKey"])
#: `-gv_profileReportPath` 보고의 칸(C++ `FrameProfileReport` · `FrameProfileMemoryTag` 멤버 이름).
FrameProfileReportKey = _make_namespace(_map_member["FrameProfileReport"].fields)
FrameProfileMemoryTagKey = _make_namespace(_map_member["FrameProfileMemoryTag"].fields)
