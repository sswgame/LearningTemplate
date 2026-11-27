"""
Scripts/generate/module_manifests.py

모듈 매니페스트(`Source/**/<이름>.module.json`)를 읽고 검사해 CMake 가 읽는 `ModuleManifests.cmake` 로 옮긴다. configure 는 생성기를 모듈 해석보다 먼저 돌리므로
`cmake/Modules/Build/ModuleManifest.cmake` 는 JSON 을 다시 읽지 않고 이 결과만 읽어 켜짐 · 대상 · 구성을 정한다(층 표의 `CoreLayers.cmake` 와 같은 틀 — 언리얼 UBT 가
`.Build.cs` 를 한 번 읽어 만든 모델을 나눠 쓰는 자리). 매니페스트 읽기의 파이썬 모델은 `common/module_manifest.py` 이고 낱말 검사 · 기본값을 여기서 더한다.

낱말(종류 · 플랫폼 · 구성 · 대상)은 런타임 열거형(`Source/Engine/Module/ModuleCatalog.h` 의 `ModuleKind` · `ModulePlatform` · `ModuleConfiguration` · `ModuleTarget`)의
열거자 이름이 정본이다 — 매니페스트를 리플렉션으로 읽는 C++ 이 받는 낱말이 곧 그 이름이다. 기본값(`_bEnabledByDefault` 켜짐 · `_minVersion` 0.0.0)은 런타임
`ModuleCatalog::parseManifest` 도 들고, `ModuleCatalogTest.BuildAndRuntimeAgree` 가 두 해석을 견준다.
"""

from __future__ import annotations

import json
import re
from pathlib import Path

from common.paths import get_project_root, list_files_under
from generate.generator_output import CodeGenerator, GeneratorError, write_generated_file

TAG = "ModuleManifests"
CATALOG_HEADER = Path("Source/Engine/Module/ModuleCatalog.h")
MANIFEST_SUFFIX = ".module.json"
MANIFEST_KEYS = ("_name", "_version", "_kind", "_description", "_listDependency", "_listExcludedPlatform", "_listConfiguration", "_listTarget", "_bEnabledByDefault", "_listModuleOverride")
ENUM_NAMES = {"KINDS": "ModuleKind", "PLATFORMS": "ModulePlatform", "CONFIGURATIONS": "ModuleConfiguration", "TARGETS": "ModuleTarget"}
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")
ENUMERATOR = re.compile(r"^[ \t]*([A-Za-z_][A-Za-z0-9_]*)[ \t]*(ENUMERATOR[ \t]*\(.*\))?[ \t]*[,=]")
DESKTOP_ONLY_KINDS = ("Editor", "EditorExtension")


def read_enum_names(header_text: str, enum_name: str) -> list[str]:
    """`enum class <enum_name>` 몸통의 열거자 이름 — 리플렉션 메타 `ENUMERATOR( … )` · 값 · 주석은 건너뛴다. 없거나 비면 멈춘다."""
    match = re.search(r"enum class " + re.escape(enum_name) + r"[^{]*{([^}]*)}", header_text)
    names = [found.group(1) for line in (match.group(1).splitlines() if match else []) if (found := ENUMERATOR.match(line))]
    if not names:
        raise GeneratorError(f"{CATALOG_HEADER}: enum class {enum_name} not found or empty — the manifest words are read from it")
    return names


def to_cmake_bool(value: object, path: Path, key: str) -> str:
    if not isinstance(value, bool):
        raise GeneratorError(f"[Module] {path}: {key} must be true or false")
    return "ON" if value else "OFF"


def read_words(data: dict, path: Path, key: str, label: str, allowed: list[str]) -> list[str]:
    """비면 안 되는 낱말 배열 — 낱말은 모두 런타임 열거자 이름이어야 한다."""
    words = data.get(key)
    if not isinstance(words, list) or not words:
        raise GeneratorError(f"[Module] {path}: {key} must be a non-empty array")
    for word in words:
        if word not in allowed:
            raise GeneratorError(f"[Module] {path}: unknown {label} '{word}' (one of {';'.join(allowed)})")
    return list(words)


def read_dependencies(data: dict, path: Path) -> tuple[list[str], list[str]]:
    names, min_versions = [], []
    for entry in data.get("_listDependency", []):
        if not isinstance(entry, dict) or not isinstance(entry.get("_name"), str):
            raise GeneratorError(f"[Module] {path}: every _listDependency entry needs _name")
        names.append(entry["_name"])
        min_versions.append(entry.get("_minVersion", "0.0.0"))
    return names, min_versions


def read_overrides(data: dict, path: Path, kind: str) -> tuple[list[str], list[str]]:
    """프로젝트의 켜기 / 끄기 표 — 게임 모듈만 가진다."""
    if "_listModuleOverride" not in data:
        return [], []
    if kind != "Game":
        raise GeneratorError(f"[Module] {path}: only a Game module (the project) has _listModuleOverride")
    names, values = [], []
    for entry in data["_listModuleOverride"]:
        if not isinstance(entry, dict) or not isinstance(entry.get("_name"), str) or "_bEnabled" not in entry:
            raise GeneratorError(f"[Module] {path}: every _listModuleOverride entry needs _name and _bEnabled")
        names.append(entry["_name"])
        values.append(to_cmake_bool(entry["_bEnabled"], path, "_bEnabled"))
    return names, values


def read_manifest(path: Path, words: dict[str, list[str]]) -> dict[str, object]:
    """매니페스트 하나의 CMake 칸들. 형식이 틀리면 구성을 세운다(`GeneratorError`)."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exception:
        raise GeneratorError(f"[Module] {path}: unreadable ({exception})") from exception
    if not isinstance(data, dict):
        raise GeneratorError(f"[Module] {path}: a manifest is a JSON object")
    name = data.get("_name")
    if not isinstance(name, str) or not name:
        raise GeneratorError(f"[Module] {path}: _name is empty")
    if path.name != f"{name}{MANIFEST_SUFFIX}":
        raise GeneratorError(f"[Module] {path}: the file must be named '{name}{MANIFEST_SUFFIX}'")
    for key in data:
        if key not in MANIFEST_KEYS:
            raise GeneratorError(f"[Module] {path}: unknown key '{key}'")
    version = data.get("_version")
    if not isinstance(version, str) or VERSION.fullmatch(version) is None:
        raise GeneratorError(f"[Module] {path}: _version must be 'major.minor.patch'")
    kind = data.get("_kind")
    if kind not in words["KINDS"]:
        raise GeneratorError(f"[Module] {path}: unknown _kind '{kind}' (one of {';'.join(words['KINDS'])})")
    # 기본은 모든 플랫폼이고 `_listExcludedPlatform` 이 뺀다(언리얼 `PlatformDenyList`). 에디터 · 에디터 확장은 데스크톱 전용이다 — 런타임 `ModuleCatalog::computePlatformMask` 와 같은 규칙.
    platforms = list(words["PLATFORMS"])
    if "_listExcludedPlatform" in data:
        excluded = read_words(data, path, "_listExcludedPlatform", "platform", words["PLATFORMS"])
        platforms = [platform for platform in platforms if platform not in excluded]
    if kind in DESKTOP_ONLY_KINDS:
        platforms = [platform for platform in platforms if platform not in ("Android", "Web")]
    if not platforms:
        raise GeneratorError(f"[Module] {path}: _listExcludedPlatform leaves no platform")
    configurations = read_words(data, path, "_listConfiguration", "configuration", words["CONFIGURATIONS"])
    targets = read_words(data, path, "_listTarget", "target", words["TARGETS"])
    enabled = to_cmake_bool(data.get("_bEnabledByDefault", True), path, "_bEnabledByDefault")
    dependency_names, dependency_min_versions = read_dependencies(data, path)
    # 에디터 확장은 Dev 전용이고 EditorModule 에 의존한다(언리얼 Type "Editor" 모듈) — 런타임 `ModuleCatalog::parseManifest` 와 같은 검사.
    if kind == "EditorExtension":
        if configurations != ["Dev"]:
            raise GeneratorError(f'[Module] {path}: an EditorExtension module is built for Dev only (_listConfiguration ["Dev"])')
        if "EditorModule" not in dependency_names:
            raise GeneratorError(f"[Module] {path}: an EditorExtension module must list EditorModule in _listDependency")
    override_names, override_values = read_overrides(data, path, kind)
    return {"NAME": name, "KIND": kind, "VERSION": version, "PLATFORMS": platforms, "CONFIGURATIONS": configurations, "TARGETS": targets,
            "ENABLED_BY_DEFAULT": enabled, "DEPENDENCIES": dependency_names, "DEPENDENCY_MIN_VERSIONS": dependency_min_versions,
            "OVERRIDE_NAMES": override_names, "OVERRIDE_VALUES": override_values}


def make_cmake_text(words: dict[str, list[str]], list_manifest: list[tuple[Path, dict[str, object]]]) -> str:
    lines = ["# AUTO-GENERATED by Scripts/generate/module_manifests.py — do not edit.",
             "# 쓰는 곳: cmake/Modules/Build/ModuleManifest.cmake(sw_read_all_module_manifests) — 매니페스트 i 의 칸은 SW_MANIFEST_<i>_<칸>, 파일은 SW_MANIFEST_<i>_FILE 이다.", ""]
    for key, names in words.items():
        lines.append(f'set(SW_MODULE_{key} "{";".join(names)}")')
    lines.append(f"set(SW_MANIFEST_COUNT {len(list_manifest)})")
    for index, (path, fields) in enumerate(list_manifest):
        lines.append(f'set(SW_MANIFEST_{index}_FILE "{path.as_posix()}")')
        for key, value in fields.items():
            text = ";".join(value) if isinstance(value, list) else value
            lines.append(f'set(SW_MANIFEST_{index}_{key} "{text}")')
    return "\n".join(lines) + "\n"


def generate_module_manifests(output_path: Path) -> None:
    root = get_project_root()
    header_text = (root / CATALOG_HEADER).read_text(encoding="utf-8")
    words = {key: read_enum_names(header_text, enum_name) for key, enum_name in ENUM_NAMES.items()}
    source_dir = root / "Source"
    list_manifest = [(path, read_manifest(path, words)) for path in sorted(list_files_under(source_dir), key=Path.as_posix) if path.name.endswith(MANIFEST_SUFFIX)]
    map_path: dict[str, Path] = {}
    for path, fields in list_manifest:
        name = str(fields["NAME"])
        if fields["KIND"] == "Game":
            continue   # 게임 모듈은 이름이 모두 SWGame 이다 — 이 빌드의 표에는 활성 게임 하나만 든다(CMake 가 고른다)
        if name in map_path:
            raise GeneratorError(f"[Module] '{name}' is declared twice ({map_path[name]}, {path})")
        map_path[name] = path
    write_generated_file(output_path, make_cmake_text(words, list_manifest), tag=TAG, summary=f"{len(list_manifest)} manifests")


class ModuleManifestsGenerator(CodeGenerator):
    def generate(self, output_dir: Path, game_name: str) -> None:
        generate_module_manifests(output_dir / "ModuleManifests.cmake")
