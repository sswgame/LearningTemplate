"""
Scripts/common/script_read_keys.py

`Config/Dev/ScriptReadKeys.json`(C++ 와 파이썬이 JSON · XML 로 주고받는 칸 이름의 정본) 읽기. 생성기(`generators/script_read_keys_header.py`)와 함께 쓴다.
스크립트는 `StateLayoutKey.states` · `ScriptMember.ServerConfig._gamePort` 로 쓴다(표에 없는 이름이면 AttributeError 로 멈춘다).
표의 모양이 틀리면 `ConfigError` 로 멈춘다(폴백 없음).
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from types import SimpleNamespace

from .config_file import ConfigError, require_table, require_value
from .project_paths import get_project_root

SCRIPT_KEYS_PATH = Path("Config") / "Dev" / "ScriptReadKeys.json"
KEY_SHAPE = re.compile(r"_?[a-z][A-Za-z0-9]*")
MEMBER_SHAPE = re.compile(r"_[a-z][A-Za-z0-9]*")


@dataclass(frozen=True)
class MemberHeader:
    """리플렉션 형식을 선언한 C++ 헤더 하나 — 생성 헤더를 include 해 이름을 검사하는 .cpp(`Source/` 기준)와 형식마다 스크립트가 쓰는 멤버 이름."""
    source: str
    types: dict[str, list[str]]


def _require_names(value: object, shape: re.Pattern[str], subject: str, path: Path) -> list[str]:
    if not isinstance(value, list) or not value or any(not isinstance(name, str) or shape.fullmatch(name) is None for name in value):
        raise ConfigError(path, f"`{subject}` 는 {shape.pattern} 꼴 이름의 빈 것이 아닌 목록이어야 한다")
    if len(set(value)) != len(value):
        raise ConfigError(path, f"`{subject}` 에 같은 이름이 두 번 있다")
    return value


def read_script_read_keys(project_root: Path | None = None) -> tuple[dict[str, list[str]], dict[str, MemberHeader]]:
    """(`_keys` 묶음 → 키 목록, `_members` 의 C++ 헤더(include 경로) → `MemberHeader`)."""
    path = (project_root or get_project_root()) / SCRIPT_KEYS_PATH
    table = require_table(path)
    map_key = {group: _require_names(names, KEY_SHAPE, f"_keys.{group}", path) for group, names in require_value(table, "_keys", dict, path).items()}
    map_header: dict[str, MemberHeader] = {}
    set_type: set[str] = set()
    for header, row in require_value(table, "_members", dict, path).items():
        if not isinstance(row, dict):
            raise ConfigError(path, f"`_members.{header}` 은 객체여야 한다")
        types = {type_name: _require_names(names, MEMBER_SHAPE, f"_members.{header}.{type_name}", path) for type_name, names in require_value(row, "types", dict, path).items()}
        if not types or not set_type.isdisjoint(types):
            raise ConfigError(path, f"`_members.{header}.types` 가 비었거나 다른 헤더와 형식 이름이 겹친다")
        set_type.update(types)
        map_header[header] = MemberHeader(require_value(row, "source", str, path), types)
    if len({PurePosixPath(header).stem for header in map_header}) != len(map_header):
        raise ConfigError(path, "`_members` 의 헤더 줄기가 겹친다 — 생성 헤더 이름이 하나가 된다")
    return map_key, map_header


def _make_namespace(names: list[str]) -> SimpleNamespace:
    return SimpleNamespace(**{name: name for name in names})


_map_key, _map_header = read_script_read_keys()
#: `--write-state-layouts` 글(와 출시 스냅숏의 `states` · `records`)의 키.
StateLayoutKey = _make_namespace(_map_key["StateLayoutKey"])
#: 파괴 해시 로그 줄 본문(C++ `DestructionNetSession::formatHashLine`)의 키.
DestructionHashLineKey = _make_namespace(_map_key["DestructionHashLineKey"])
#: 서버가 받기 시작할 때 남기는 와이어 버전 로그 줄 본문(C++ `NetSessionSubsystem::logListening`)의 키. 값은 부하 봇의 `--game-wire-version` 에 그대로 준다.
NetWireVersionLineKey = _make_namespace(_map_key["NetWireVersionLineKey"])
#: 페어드 애니메이션 세션 사건 로그 줄 본문(C++ `NetPairedAnimationMessage::formatEventLine`)의 키.
PairedAnimationEventLineKey = _make_namespace(_map_key["PairedAnimationEventLineKey"])
#: 셰이더 컴파일 계획(C++ `ShaderBatchCooker::writeCompilePlan`)의 키.
ShaderPlanKey = _make_namespace(_map_key["ShaderPlanKey"])
#: 크래시 묶음을 보낸 로그 줄 본문(C++ `TelemetryUploadSubsystem::uploadCrashReports`)의 키.
CrashReportsSentKey = _make_namespace(_map_key["CrashReportsSentKey"])
#: 크래시 묶음 매니페스트(C++ `CrashReportSubsystem`)의 키. 스크립트가 써서 C++ 가 읽는다.
CrashReportManifestKey = _make_namespace(_map_key["CrashReportManifestKey"])
#: 골든 메타(C++ `AutomationGoldenUtil::makeMetaText`)의 키.
GoldenMetaKey = _make_namespace(_map_key["GoldenMetaKey"])
#: 개발 설정 `Config/Dev/DevConfig.json` 에서 C++ 도 읽는 섹션 이름.
DevConfigSection = _make_namespace(_map_key["DevConfigSection"])
#: 생성물 표지 칸(에디터가 이 칸으로 읽기 전용을 정한다).
GeneratedFileKey = _make_namespace(_map_key["GeneratedFileKey"])
#: 모듈 매니페스트에서 C++(에디터 모듈 창)도 읽고 쓰는 칸.
ModuleManifestKey = _make_namespace(_map_key["ModuleManifestKey"])
#: 저작 XML 의 형식 판 칸(C++ `kSchemaVersionKey`).
SchemaKey = _make_namespace(_map_key["SchemaKey"])
#: 리플렉션 형식의 멤버 이름 — `ScriptMember.<C++ 형식>.<멤버>`.
ScriptMember = SimpleNamespace(**{type_name: _make_namespace(names) for row in _map_header.values() for type_name, names in row.types.items()})
