"""
Scripts/common/key_tables.py

C++ 와 파이썬이 함께 쓰는 값 · 이름 표(`Config/Dev` · `Config/Build`) 읽기 — 시한, 보고 키, 칸 이름, 종료 코드, 쿠킹 표. 표에 없는 이름을 쓰면 멈춘다.
"""

from __future__ import annotations

import functools
import json
import re
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from types import SimpleNamespace

from common.config_file import ConfigError, require_config, require_table, require_value
from common.project_paths import get_project_root


# ------------------------------------------------------------------------------
# `Config/Dev/TimeLimits.json`(자동화 · 검증 시한의 정본) 읽기 — C++ 상수 헤더 생성기(`generators/config_headers.py`)와 세션 · 검증 스크립트가 함께 쓴다.
# 칸이 없거나 음수가 아닌 수가 아니면 멈춘다(폴백 없음, `config_file.ConfigError`).
# ------------------------------------------------------------------------------
TIME_LIMITS_PATH = Path("Config") / "Dev" / "TimeLimits.json"
SECTIONS = ("_scenario", "_devTools", "_scripts")


def read_time_limit_sections(project_root: Path | None = None) -> dict[str, dict[str, int | float]]:
    """칸 셋의 사본. 파일은 프로세스마다 한 번 읽는다(세션 스크립트가 칸마다 부른다)."""
    return {section: dict(rows) for section, rows in _read_sections((project_root or get_project_root()) / TIME_LIMITS_PATH).items()}


@functools.lru_cache(maxsize=None)
def _read_sections(path: Path) -> dict[str, dict[str, int | float]]:
    data = require_table(path)
    sections: dict[str, dict[str, int | float]] = {}
    for section in SECTIONS:
        rows = require_value(data, section, dict, path)
        if not rows:
            raise ConfigError(path, f"`{section}` 가 비었다")
        for key, value in rows.items():
            if isinstance(value, bool) or not isinstance(value, (int, float)) or value < 0:
                raise ConfigError(path, f"`{section}.{key}` 가 0 이상의 수가 아니다")
        sections[section] = rows
    return sections


def _read_time_limit(section: str, key: str, project_root: Path | None = None) -> float:
    value = read_time_limit_sections(project_root)[section].get(key)
    if value is None:
        raise ConfigError((project_root or get_project_root()) / TIME_LIMITS_PATH, f"`{section}.{key}` 가 없다")
    return float(value)


def read_script_time_limit(key: str) -> float:
    """`_scripts` 칸 하나(초)."""
    return _read_time_limit("_scripts", key)


def get_chain_kill_seconds(stage_count: int, project_root: Path | None = None) -> float:
    """단계가 @p stage_count 개인 시나리오 체인의 프로세스 시한(초). 이 식은 여기 한 곳이다(C++ 은 칸 값 `kChainStageSeconds` · `kProcessKillSeconds` 만 쓴다)."""
    scenario = read_time_limit_sections(project_root)["_scenario"]
    return float(stage_count * scenario["_chainStageSeconds"] + scenario["_processKillSeconds"])


# ------------------------------------------------------------------------------
# `Config/Dev/AutomationReportKeys.json`(테스트 보고 JSON 키의 정본) 읽기와 테스트 보고 공통 형식(단위 · 시나리오 단계 · 시나리오 부모 · 행 감시)의 읽기 입구.
# C++ 상수 헤더 생성기(`generators/config_headers.py`)와 보고를 읽는 스크립트가 함께 쓴다. 스크립트는 `ReportKey.<키>` 로 쓴다(표에 없는 이름이면 AttributeError 로 멈춘다).
# 표가 없거나 키가 겹치거나 camelCase 가 아니면 `ConfigError` 로 멈춘다(폴백 없음). 보고는 `read_test_report` 로 읽는다 — 옛 모양이면 `StaleReportError`.
# ------------------------------------------------------------------------------
REPORT_KEYS_PATH = Path("Config") / "Dev" / "AutomationReportKeys.json"
REPORT_KEY_SHAPE = re.compile(r"[a-z][A-Za-z0-9]*")


def read_report_keys(project_root: Path | None = None) -> list[str]:
    path = (project_root or get_project_root()) / REPORT_KEYS_PATH
    list_key = require_value(require_table(path), "_keys", list, path)
    if not list_key:
        raise ConfigError(path, "`_keys` 가 비었다")
    for key in list_key:
        if not isinstance(key, str) or REPORT_KEY_SHAPE.fullmatch(key) is None:
            raise ConfigError(path, f"키 {key!r} 는 camelCase 글이어야 한다")
    if len(set(list_key)) != len(list_key):
        raise ConfigError(path, "`_keys` 에 같은 키가 두 번 있다")
    return list_key


#: 보고 키 — `ReportKey.startedAtUnixMs == "startedAtUnixMs"`. 글자를 스크립트마다 다시 적지 않는다.
ReportKey = SimpleNamespace(**{key: key for key in read_report_keys()})

#: 테스트 보고 공통 형식의 판(C++ `TestReportWriter::kReportSchemaVersion`). 저장소 규칙대로 0 에 두고 칸을 바로 바꾼다.
REPORT_SCHEMA_VERSION = 0


class ReportType:
    """보고의 `type`(C++ `TestReportType` 이름)."""
    UnitTest = "UnitTest"
    Scenario = "Scenario"
    ScenarioParent = "ScenarioParent"


class StaleReportError(ValueError):
    """테스트 보고 공통 형식이 아닌 보고(옛 앱이 쓴 것) — 조용히 넘기지 않고 다시 돌리라고 알린다."""


def require_test_report(document: object, category: str, source: object) -> dict:
    """@p document 가 @p type 의 테스트 보고 공통 형식(`schemaVersion` · `type` · `run` · `items[]`)인지 보고 그대로 돌려준다. 아니면 StaleReportError."""
    if (not isinstance(document, dict) or document.get(ReportKey.schemaVersion) != REPORT_SCHEMA_VERSION or document.get(ReportKey.type) != category
            or not isinstance(document.get(ReportKey.run), dict) or not isinstance(document.get(ReportKey.items), list)):
        raise StaleReportError(f"{source}: {category} 테스트 보고 형식(schemaVersion {REPORT_SCHEMA_VERSION} · type · run · items)이 아니다 — 옛 앱이 쓴 보고다. 다시 빌드해 돌린다")
    return document


def read_test_report(path: Path, category: str) -> dict:
    """@p path 의 테스트 보고를 읽어 형식을 본다(`require_test_report`). 파일이 없거나 JSON 이 아니면 그 예외 그대로다."""
    return require_test_report(json.loads(path.read_text(encoding="utf-8")), category, path)


def flatten_scenario_report(document: dict) -> dict:
    """시나리오 단계 보고(항목 하나)를 `run` 칸과 그 항목 칸을 합친 한 사전으로 편다. 단계 하나를 다루는 읽는 쪽이 칸을 한 자리에서 읽는다."""
    list_item = document[ReportKey.items]
    if len(list_item) != 1:
        raise StaleReportError(f"시나리오 보고의 항목이 {len(list_item)} 개다(하나여야 한다)")
    return {**document[ReportKey.run], **list_item[0]}


#: 시나리오 보고의 `run` 칸(C++ `AutomationReportRun::write`). 나머지 칸은 항목에 있다.
SCENARIO_RUN_KEYS = (ReportKey.backend, ReportKey.game, ReportKey.startedAt, ReportKey.startedAtUnixMs, ReportKey.exitCode, ReportKey.wallLimitMilliseconds,
                     ReportKey.reproduce, ReportKey.hang)


def make_test_report(category: str, run: dict, list_item: list[dict]) -> dict:
    """공통 형식의 보고 사전(`TestReportWriter` 와 같은 모양). 테스트가 고정 보고를 지을 때 쓴다."""
    return {ReportKey.schemaVersion: REPORT_SCHEMA_VERSION, ReportKey.type: category, ReportKey.run: run, ReportKey.items: list_item}


def make_scenario_report(flat: dict) -> dict:
    """편 단계 보고(`flatten_scenario_report` 의 꼴)를 보고 모양으로 되돌린다 — `SCENARIO_RUN_KEYS` 는 `run`, 나머지는 항목 하나."""
    return make_test_report(ReportType.Scenario, {key: value for key, value in flat.items() if key in SCENARIO_RUN_KEYS},
                            [{key: value for key, value in flat.items() if key not in SCENARIO_RUN_KEYS}])


# ------------------------------------------------------------------------------
# `Config/Dev/ScriptReadKeys.json`(C++ 와 파이썬이 JSON · XML 로 주고받는 칸 이름의 정본) 읽기. 생성기(`generators/config_headers.py`)와 함께 쓴다.
# 스크립트는 `StateLayoutKey.states` · `ScriptMember.ServerConfig._gamePort` 로 쓴다(표에 없는 이름이면 AttributeError 로 멈춘다).
# 표의 모양이 틀리면 `ConfigError` 로 멈춘다(폴백 없음).
# ------------------------------------------------------------------------------
SCRIPT_KEYS_PATH = Path("Config") / "Dev" / "ScriptReadKeys.json"
MEMBER_KEY_SHAPE = re.compile(r"_?[a-z][A-Za-z0-9]*")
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
    map_key = {group: _require_names(names, MEMBER_KEY_SHAPE, f"_keys.{group}", path) for group, names in require_value(table, "_keys", dict, path).items()}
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
#: 파괴 해시 로그 줄 본문(C++ `DestructionNetSession::recordChangedHashes`)의 키.
DestructionHashLineKey = _make_namespace(_map_key["DestructionHashLineKey"])
#: 서버가 받기 시작할 때 남기는 와이어 버전 로그 줄 본문(C++ `NetSessionSubsystem::logListening`)의 키. 값은 부하 봇의 `--game-wire-version` 에 그대로 준다.
NetWireVersionLineKey = _make_namespace(_map_key["NetWireVersionLineKey"])
#: 페어드 애니메이션 세션 사건 로그 줄 본문(C++ `NetPairedAnimationMessage::formatEventLine`)의 키.
PairedAnimationEventLineKey = _make_namespace(_map_key["PairedAnimationEventLineKey"])
#: 셰이더 컴파일 계획(C++ `ShaderBatchCooker::writeCompilePlan`)의 키.
ShaderPlanKey = _make_namespace(_map_key["ShaderPlanKey"])
#: 크래시 묶음을 보낸 로그 줄 본문(C++ `TelemetryUploadSubsystem::uploadCrashReports`)의 키.
CrashReportsSentKey = _make_namespace(_map_key["CrashReportsSentKey"])
#: 크래시 묶음 매니페스트(C++ `CrashReportManifest`)의 키. 스크립트가 써서 C++ 가 읽는다.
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


# ------------------------------------------------------------------------------
# `Config/Build/ProcessExitCodes.json`(프로세스 종료 코드 표의 단일 출처) 읽기. C++ 열거형 `ProcessExitCode` · CMake `SW_EXIT_CODE_<이름>` 을 만드는
# 생성기(`generators/config_headers.py`)와 종료 코드 · 결과 이름을 읽는 스크립트가 함께 쓴다. 숫자와 이름을 스크립트마다 다시 적지 않는다
# (`AppExitCode.TimedOut == 12`, `AppExitLabel.Skipped == "skipped"` — 표에 없는 이름이면 AttributeError 로 멈춘다).
# 칸이 없거나 꼴이 틀리면 `ConfigError` 로 멈춘다(폴백 없음). 범위 · 예약 코드 검사는 생성기가 한다.
# ------------------------------------------------------------------------------
EXIT_CODES_PATH = Path("Config") / "Build" / "ProcessExitCodes.json"


def read_exit_codes(project_root: Path | None = None, path: Path | None = None) -> list[tuple[str, int, str]]:
    """(name, code, label) 줄 목록 — 표의 차례 그대로."""
    path = path or (project_root or get_project_root()) / EXIT_CODES_PATH
    list_row = []
    for row in require_value(require_config(path), "exit_codes", list, path):
        try:
            name, code, label = row["name"], row["code"], row["label"]
        except (KeyError, TypeError) as exception:
            raise ConfigError(path, f"exit_codes 줄의 칸이 없거나 꼴이 틀렸다({exception!r})") from exception
        if not isinstance(name, str) or not isinstance(label, str) or not isinstance(code, int) or isinstance(code, bool):
            raise ConfigError(path, f"exit_codes 줄 {row!r} 은 name · label 이 글, code 가 정수여야 한다")
        list_row.append((name, code, label))
    return list_row


_ROWS = read_exit_codes()
#: 종료 코드 — 이름은 C++ `ProcessExitCode` 열거자와 같다.
AppExitCode = SimpleNamespace(**{name: code for name, code, _ in _ROWS})
#: 부모 보고 · 요약 줄의 결과 이름(`findProcessExitCodeLabel`).
AppExitLabel = SimpleNamespace(**{name: label for name, _, label in _ROWS})


# ------------------------------------------------------------------------------
# 쿠킹 표(`Config/Build/CookContract.json`)를 읽은 결과 — RHI 백엔드 표 · 쿡 접미사 표 · 빌드 타깃별 제외 에셋 종류 표.
#
# C++(쿠커 `PackCooker` · `ShaderCooker` 포함)은 같은 파일에서 생성한 X-macro(`sw/config/CookContract.gen.h`, `config_headers.py`)로 읽고,
# 파이썬 도구(패키징 · 쿠킹 도구)는 이 객체에 묻는다. 파이썬에서 표를 읽고 검증하는 일은 여기 한 곳이다 — 헤더 생성기와 도구가 같은 객체를 쓴다.
# ------------------------------------------------------------------------------
#: 계약 파일 (저장소 기준 경로).
COOK_CONTRACT_CONFIG_RELATIVE = "Config/Build/CookContract.json"

#: 열거자 · 명령줄 인자 이름으로 쓸 수 있는 철자(C++ 식별자).
_IDENTIFIER_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
#: 별칭 · 폴더 이름의 철자(소문자 — 쿠커와 서브폴더 비교가 소문자로 한다).
_LOWER_NAME_PATTERN = re.compile(r"^[a-z0-9_]+$")


@dataclass(frozen=True)
class RHIBackendInfo:
    """RHI 백엔드 한 줄. 줄 순서가 `RHIBackend` 열거값이다."""

    name: str
    shader_folder: str
    command_line_argument: str
    command_line_name: str
    module_name: str
    source_folder: str
    graphics_libs: str
    shipping_define: str
    #: 셰이더 단계 하나가 쓸 수 있는 텍스처 단위 수. None 은 텍스처가 고정 칸이 아닌 백엔드(bindless 배열 · 기기마다 다른 한도)다 — 칸은 반드시 적는다.
    stage_texture_unit_limit: int | None
    #: 셰이더 단계 하나가 선언해도 되는 저장 버퍼 수. None 은 장치 하한이 셰이더보다 넉넉한 백엔드다 — 칸은 반드시 적는다.
    stage_storage_buffer_limit: int | None


#: 빌드 타깃 이름(CMake `SW_TARGET_TYPE`).
LIST_BUILD_TARGET = ("Game", "Client", "Server")


class CookContractConfig:
    """
    계약 파일 전체. `load()` 는 같은 프로젝트 루트에 대해 한 번만 읽는다.

    읽을 때 표의 규칙(이름 철자 · 별칭과 폴더의 중복 · 접미사 순서)을 검사해 어긋나면 `ValueError` 를 던진다 —
    configure 단계의 헤더 생성이 그 자리에서 멈춘다.
    """

    _map_cached: dict[Path, CookContractConfig] = {}

    def __init__(self, contract_data: dict) -> None:
        self.list_backend: list[RHIBackendInfo] = [_make_backend(row) for row in contract_data["rhi_backends"]]
        #: 빌드 타깃 → 그 타깃이 빼는 제외 묶음 이름(표 순서, 엔진 `AssetTypeDesc::_excludeGroup`).
        self.map_excluded_type_by_target: dict[str, tuple[str, ...]] = {
            str(row["target"]): tuple(str(category) for category in row["types"]) for row in contract_data["target_excluded_asset_types"]
        }
        #: 플랫폼 → 만들 수 있는 백엔드(건너갈 순서).
        self.map_backend_order_by_platform: dict[str, tuple[str, ...]] = {
            str(row["platform"]): tuple(str(name) for name in row["backends"]) for row in contract_data["platform_rhi_backends"]
        }
        #: 플랫폼 → 그 플랫폼의 기본 백엔드(`default` 필수 칸, backends 안의 이름). 칸이 없으면 KeyError 로 멈춘다.
        self.map_default_backend_by_platform: dict[str, str] = {
            str(row["platform"]): str(row["default"]) for row in contract_data["platform_rhi_backends"]
        }
        #: 플랫폼 → 검증 체인(`-scenario-backends=all`)이 묶음마다 도는 백엔드 — 만들 수 있는 것의 부분집합. 새 백엔드는 골든을 갖춘 뒤 여기에 든다
        #: (데스크톱 WebGPU 는 만들 수 있지만 골든이 없어 아직 아니다 — 언리얼 자동화도 플랫폼 기본 RHI 로 돌고 다른 RHI 는 따로 지정한다).
        self.map_scenario_backends_by_platform: dict[str, tuple[str, ...]] = {
            str(row["platform"]): tuple(str(name) for name in row["scenario_backends"]) for row in contract_data["platform_rhi_backends"]
        }
        backend_names = {backend.name for backend in self.list_backend}
        for platform, list_name in self.map_backend_order_by_platform.items():
            if not list_name or any(name not in backend_names for name in list_name):
                raise ValueError(f"platform_rhi_backends '{platform}': 비었거나 rhi_backends 에 없는 이름이 있습니다 {list_name}")
            if self.map_default_backend_by_platform[platform] not in list_name:
                raise ValueError(f"platform_rhi_backends '{platform}': default '{self.map_default_backend_by_platform[platform]}' 가 backends 에 없습니다 {list_name}")
            list_scenario = self.map_scenario_backends_by_platform[platform]
            if not list_scenario or any(name not in list_name for name in list_scenario):
                raise ValueError(f"platform_rhi_backends '{platform}': scenario_backends 는 그 플랫폼 backends 의 비지 않은 부분집합이어야 합니다 {list_scenario}")
        default_name = str(contract_data["default_rhi_backend"])
        self.default_backend: RHIBackendInfo = next(
            (backend for backend in self.list_backend if backend.name == default_name), None
        )
        if self.default_backend is None:
            raise ValueError(f"default_rhi_backend '{default_name}' 는 rhi_backends 에 없습니다")
        _validate(self)

    @classmethod
    def load(cls, project_root: Path | None = None) -> CookContractConfig:
        root = (project_root or get_project_root()).resolve()
        if root not in cls._map_cached:
            cls._map_cached[root] = cls(require_config(root / COOK_CONTRACT_CONFIG_RELATIVE))
        return cls._map_cached[root]


def _make_backend(row: dict) -> RHIBackendInfo:
    backend = RHIBackendInfo(
        name=str(row["name"]),
        shader_folder=str(row["shader_folder"]),
        command_line_argument=str(row["command_line_argument"]),
        command_line_name=str(row["command_line_name"]),
        module_name=str(row["module"]),
        source_folder=str(row["source_folder"]),
        graphics_libs=str(row["graphics_libs"]),
        shipping_define=str(row["shipping_define"]),
        stage_texture_unit_limit=row["stage_texture_unit_limit"],
        stage_storage_buffer_limit=row["stage_storage_buffer_limit"],
    )
    for key, limit in (("stage_texture_unit_limit", backend.stage_texture_unit_limit), ("stage_storage_buffer_limit", backend.stage_storage_buffer_limit)):
        if limit is not None and (isinstance(limit, bool) or not isinstance(limit, int) or limit <= 0):
            raise ValueError(f"rhi_backends '{backend.name}': {key} 는 양의 정수이거나 null 이어야 합니다 ({limit!r})")
    for identifier in (backend.name, backend.command_line_argument, backend.module_name,
                       backend.graphics_libs, backend.shipping_define):
        if not _IDENTIFIER_PATTERN.match(identifier):
            raise ValueError(f"rhi_backends '{backend.name}': '{identifier}' 는 C++ 식별자가 아닙니다")
    # 소스 폴더는 `Source/Engine/Rendering/Graphics/RHI` 아래 경로다(공용 코드를 묶은 `DX/DX12` 처럼 한 단계 더 들어갈 수 있다) — 마디마다 식별자다.
    if not all(_IDENTIFIER_PATTERN.match(segment) for segment in backend.source_folder.split("/")):
        raise ValueError(f"rhi_backends '{backend.name}': '{backend.source_folder}' 는 식별자를 '/' 로 이은 폴더 경로가 아닙니다")
    for lower_name in (backend.shader_folder, backend.command_line_name):
        if not _LOWER_NAME_PATTERN.match(lower_name):
            raise ValueError(f"rhi_backends '{backend.name}': '{lower_name}' 는 소문자 이름이 아닙니다")
    return backend


def _validate(contract_data: CookContractConfig) -> None:
    """표 전체 규칙 — 이름 · 폴더 · 명령줄 이름이 백엔드끼리 겹치지 않고, 타깃 제외가 아는 종류만 가리킨다. 쿡 접미사는 엔진의 에셋 종류 표(`AssetTypeRegistry`)가 가진다."""
    map_owner_by_name: dict[str, str] = {}
    for backend in contract_data.list_backend:
        for name in {backend.name.lower(), backend.shader_folder, backend.command_line_name, backend.module_name, backend.source_folder,
                     backend.graphics_libs, backend.shipping_define}:
            owner = map_owner_by_name.setdefault(name, backend.name)
            if owner != backend.name:
                raise ValueError(f"rhi_backends: '{name}' 를 '{owner}' 와 '{backend.name}' 가 같이 씁니다")

    for target, list_type in contract_data.map_excluded_type_by_target.items():
        if target not in LIST_BUILD_TARGET:
            raise ValueError(f"target_excluded_asset_types: 모르는 빌드 타깃 '{target}' ({' · '.join(LIST_BUILD_TARGET)})")
        if target == "Game":
            raise ValueError("target_excluded_asset_types: Game 타깃은 클라이언트 · 서버를 다 담으므로 아무것도 빼지 않습니다")
        for type_name in list_type:
            if not _IDENTIFIER_PATTERN.match(type_name):
                raise ValueError(f"target_excluded_asset_types '{target}': '{type_name}' 는 C++ 식별자가 아닙니다")
