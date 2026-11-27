"""
Scripts/common/module_manifest.py

모듈 매니페스트(`Source/**/<이름>.module.json`) 읽기 · 검사와 `_listDependency` 따라가기 — 파이썬 쪽 매니페스트 모델은 이것 하나다(언리얼 UBT 가 `.Build.cs` 한 모델에서
링크와 include 경로를 함께 내는 자리). 쓰는 곳: CMake 가 읽는 표를 쓰는 생성기(`generate/module_manifests.py` — CMake 는 JSON 을 다시 읽지 않는다),
모듈별 include 가드 생성기(`generate/target_guards.py`), 콘텐츠 모듈 검사(`verify/content_modules.py`).

낱말(종류 · 플랫폼 · 구성 · 대상)은 런타임 열거형(`Source/Engine/Module/ModuleCatalog.h` 의 `ModuleKind` · `ModulePlatform` · `ModuleConfiguration` · `ModuleTarget`)의
열거자 이름이 정본이다 — 매니페스트를 리플렉션으로 읽는 C++ 이 받는 낱말이 곧 그 이름이다. 기본값(`_bEnabledByDefault` 켜짐 · `_minVersion` 0.0.0)은 런타임
`ModuleCatalog::parseManifest` 도 들고, `ModuleCatalogTest.BuildAndRuntimeAgree` 가 두 해석을 견준다. 형식이 틀리면 `CommandError` 로 멈춘다.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable

from .command import CommandError
from .paths import list_files_under

MANIFEST_SUFFIX = ".module.json"
CATALOG_HEADER = Path("Engine/Module/ModuleCatalog.h")   # `Source/` 기준
MANIFEST_KEYS = ("_name", "_version", "_kind", "_description", "_listDependency", "_listExcludedPlatform", "_listConfiguration", "_listTarget", "_bEnabledByDefault", "_listModuleOverride")
ENUM_NAMES = {"KINDS": "ModuleKind", "PLATFORMS": "ModulePlatform", "CONFIGURATIONS": "ModuleConfiguration", "TARGETS": "ModuleTarget"}
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")
ENUMERATOR = re.compile(r"^[ \t]*([A-Za-z_][A-Za-z0-9_]*)[ \t]*(ENUMERATOR[ \t]*\(.*\))?[ \t]*[,=]")
DESKTOP_ONLY_KINDS = ("Editor", "EditorExtension")
# 키트 공유 모듈(`GF_<X>`)을 쓰면 서버 · 클라이언트 짝(`GF_Server_<X>` · `GF_Client_<X>`)도 켜진다 — CMake 의 활성 닫힘(`ModuleManifest.cmake`)과 같은 규칙이다.
KIT_SHARED_MODULE = re.compile(r"GF_(?!(?:Server|Client|EditorPlugin)_)(.+)")


@dataclass(frozen=True)
class ModuleManifest:
    """매니페스트 하나 — 기본값을 채우고 검사한 값이다. `folder` 는 `Source/` 기준 모듈 폴더."""
    path: Path
    name: str
    kind: str
    folder: str
    version: str
    list_platform: tuple[str, ...]
    list_configuration: tuple[str, ...]
    list_target: tuple[str, ...]
    enabled_by_default: bool
    list_dependency: tuple[str, ...]
    list_dependency_min_version: tuple[str, ...]
    list_override: tuple[tuple[str, bool], ...]   # 프로젝트의 켜기 / 끄기 표(게임 모듈만)

    @property
    def list_enabled_override(self) -> tuple[str, ...]:
        return tuple(name for name, enabled in self.list_override if enabled)


def read_enum_names(header_text: str, enum_name: str) -> list[str]:
    """`enum class <enum_name>` 몸통의 열거자 이름 — 리플렉션 메타 `ENUMERATOR( … )` · 값 · 주석은 건너뛴다. 없거나 비면 멈춘다."""
    match = re.search(r"enum class " + re.escape(enum_name) + r"[^{]*{([^}]*)}", header_text)
    names = [found.group(1) for line in (match.group(1).splitlines() if match else []) if (found := ENUMERATOR.match(line))]
    if not names:
        raise CommandError(f"{CATALOG_HEADER}: enum class {enum_name} not found or empty — the manifest words are read from it")
    return names


def read_module_words(source_dir: Path) -> dict[str, list[str]]:
    """매니페스트 낱말 표 — 키는 `ENUM_NAMES` 의 키(`KINDS` · `PLATFORMS` · `CONFIGURATIONS` · `TARGETS`)."""
    header_text = (source_dir / CATALOG_HEADER).read_text(encoding="utf-8")
    return {key: read_enum_names(header_text, enum_name) for key, enum_name in ENUM_NAMES.items()}


def _read_words(data: dict, path: Path, key: str, label: str, allowed: list[str]) -> tuple[str, ...]:
    """비면 안 되는 낱말 배열 — 낱말은 모두 런타임 열거자 이름이어야 한다."""
    words = data.get(key)
    if not isinstance(words, list) or not words:
        raise CommandError(f"[Module] {path}: {key} must be a non-empty array")
    for word in words:
        if word not in allowed:
            raise CommandError(f"[Module] {path}: unknown {label} '{word}' (one of {';'.join(allowed)})")
    return tuple(words)


def _read_bool(value: object, path: Path, key: str) -> bool:
    if not isinstance(value, bool):
        raise CommandError(f"[Module] {path}: {key} must be true or false")
    return value


def read_module_manifest(path: Path, source_dir: Path, words: dict[str, list[str]]) -> ModuleManifest:
    """매니페스트 하나를 읽고 검사한다. 형식이 틀리면 구성을 세운다(`CommandError`)."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exception:
        raise CommandError(f"[Module] {path}: unreadable ({exception})") from exception
    if not isinstance(data, dict):
        raise CommandError(f"[Module] {path}: a manifest is a JSON object")
    name = data.get("_name")
    if not isinstance(name, str) or not name:
        raise CommandError(f"[Module] {path}: _name is empty")
    if path.name != f"{name}{MANIFEST_SUFFIX}":
        raise CommandError(f"[Module] {path}: the file must be named '{name}{MANIFEST_SUFFIX}'")
    for key in data:
        if key not in MANIFEST_KEYS:
            raise CommandError(f"[Module] {path}: unknown key '{key}'")
    version = data.get("_version")
    if not isinstance(version, str) or VERSION.fullmatch(version) is None:
        raise CommandError(f"[Module] {path}: _version must be 'major.minor.patch'")
    kind = data.get("_kind")
    if kind not in words["KINDS"]:
        raise CommandError(f"[Module] {path}: unknown _kind '{kind}' (one of {';'.join(words['KINDS'])})")
    # 기본은 모든 플랫폼이고 `_listExcludedPlatform` 이 뺀다(언리얼 `PlatformDenyList`). 에디터 · 에디터 확장은 데스크톱 전용이다 — 런타임 `ModuleCatalog::computePlatformMask` 와 같은 규칙.
    list_platform = list(words["PLATFORMS"])
    if "_listExcludedPlatform" in data:
        excluded = _read_words(data, path, "_listExcludedPlatform", "platform", words["PLATFORMS"])
        list_platform = [platform for platform in list_platform if platform not in excluded]
    if kind in DESKTOP_ONLY_KINDS:
        list_platform = [platform for platform in list_platform if platform not in ("Android", "Web")]
    if not list_platform:
        raise CommandError(f"[Module] {path}: _listExcludedPlatform leaves no platform")
    list_configuration = _read_words(data, path, "_listConfiguration", "configuration", words["CONFIGURATIONS"])
    list_target = _read_words(data, path, "_listTarget", "target", words["TARGETS"])
    list_dependency, list_min_version = [], []
    for entry in data.get("_listDependency", []):
        if not isinstance(entry, dict) or not isinstance(entry.get("_name"), str):
            raise CommandError(f"[Module] {path}: every _listDependency entry needs _name")
        list_dependency.append(entry["_name"])
        list_min_version.append(entry.get("_minVersion", "0.0.0"))
    # 에디터 확장은 Dev 전용이고 EditorModule 에 의존한다(언리얼 Type "Editor" 모듈) — 런타임 `ModuleCatalog::parseManifest` 와 같은 검사.
    if kind == "EditorExtension":
        if list_configuration != ("Dev",):
            raise CommandError(f'[Module] {path}: an EditorExtension module is built for Dev only (_listConfiguration ["Dev"])')
        if "EditorModule" not in list_dependency:
            raise CommandError(f"[Module] {path}: an EditorExtension module must list EditorModule in _listDependency")
    list_override: list[tuple[str, bool]] = []
    if "_listModuleOverride" in data:
        if kind != "Game":
            raise CommandError(f"[Module] {path}: only a Game module (the project) has _listModuleOverride")
        for entry in data["_listModuleOverride"]:
            if not isinstance(entry, dict) or not isinstance(entry.get("_name"), str) or "_bEnabled" not in entry:
                raise CommandError(f"[Module] {path}: every _listModuleOverride entry needs _name and _bEnabled")
            list_override.append((entry["_name"], _read_bool(entry["_bEnabled"], path, "_bEnabled")))
    return ModuleManifest(path, name, kind, path.parent.relative_to(source_dir).as_posix(), version, tuple(list_platform), list_configuration, list_target,
                          _read_bool(data.get("_bEnabledByDefault", True), path, "_bEnabledByDefault"), tuple(list_dependency), tuple(list_min_version), tuple(list_override))


def read_module_manifests(source_dir: Path) -> list[ModuleManifest]:
    """`Source/` 의 매니페스트를 모두 읽고 검사한다(경로 글 순). 게임 밖 모듈의 이름이 겹치면 멈춘다 — 게임 모듈은 이름이 모두 SWGame 이다."""
    words = read_module_words(source_dir)
    list_manifest = [read_module_manifest(path, source_dir, words) for path in sorted(list_files_under(source_dir), key=Path.as_posix) if path.name.endswith(MANIFEST_SUFFIX)]
    map_path: dict[str, Path] = {}
    for manifest in list_manifest:
        if manifest.kind == "Game":
            continue
        if manifest.name in map_path:
            raise CommandError(f"[Module] '{manifest.name}' is declared twice ({map_path[manifest.name]}, {manifest.path})")
        map_path[manifest.name] = manifest.path
    return list_manifest

def find_kit_target_pairs(name: str, map_by_name: dict[str, ModuleManifest]) -> list[str]:
    match = KIT_SHARED_MODULE.fullmatch(name)
    if match is None:
        return []
    return [pair for pair in (f"GF_Server_{match.group(1)}", f"GF_Client_{match.group(1)}") if pair in map_by_name]


def collect_dependency_closure(list_start: Iterable[str], map_by_name: dict[str, ModuleManifest], include_kit_pairs: bool,
                      on_missing: Callable[[str], None] | None = None) -> set[str]:
    """@p list_start 에서 `_listDependency` 를 따라 닿는 모듈 이름(시작 포함). 없는 모듈은 @p on_missing 에 알리고(없으면 건너뛴다) 더 따라가지 않는다."""
    set_reached: set[str] = set()
    list_pending = list(list_start)
    while list_pending:
        name = list_pending.pop()
        if name in set_reached:
            continue
        set_reached.add(name)
        manifest = map_by_name.get(name)
        if manifest is None:
            if on_missing is not None:
                on_missing(name)
            continue
        list_pending.extend(manifest.list_dependency)
        if include_kit_pairs:
            list_pending.extend(find_kit_target_pairs(name, map_by_name))
    return set_reached
