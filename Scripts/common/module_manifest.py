"""
Scripts/common/module_manifest.py

모듈 매니페스트(`Source/**/<이름>.module.json`) 읽기 · 검사와 `_listDependency` 따라가기 — 파이썬 쪽 매니페스트 모델은 이것 하나다(언리얼 UBT 가 `.Build.cs` 한 모델에서
링크와 include 경로를 함께 내는 자리). 쓰는 곳: 빌드 쪽 모듈 해석(`generators/resolve_modules.py` — CMake 는 JSON 을 읽지 않고 그 결과를 include 한다),
타깃 · 모듈 include 경계(`common/layer_rules.py`), 콘텐츠 모듈 검사(`assets/pack_files.py`).

종류 · 대상 낱말은 런타임 열거형(`Source/Engine/System/Module/ModuleCatalog.h` 의 `ModuleType` · `ModuleTarget`)의 열거자 이름이 정본이다 — 런타임이 모듈 표의
종류 칸을 그 이름으로 읽는다. 매니페스트를 읽는 코드는 여기뿐이고 런타임은 빌드가 쓴 모듈 표만 읽는다. 형식이 틀리면 `ConfigError` 로 멈춘다.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Callable, Iterable

from common.config_file import ConfigError, describe_path, require_config
from common.project_paths import SOURCE_FOLDER, list_relative_files_under
from common.key_tables import ModuleManifestKey, ScriptMember

MANIFEST_SUFFIX = ".module.json"
DEFAULT_VERSION = "1.0.0"   # `_version` 을 적지 않은 모듈의 판. 의존의 `_minVersion` 이 묻는 판을 올릴 때만 적는다
CATALOG_HEADER = Path("Engine/System/Module/ModuleCatalog.h")   # `Source/` 기준
GAME_DEPENDENCY_KEY = "_bGameDependency"   # 키트 공유 모듈(`Game_<X>`)이 게임 모듈의 의존인가(기본 true — `add_game_kit_dependencies`)
MANIFEST_KEYS = ("_name", "_version", "_type", "_description", "_listDependency", "_listExcludedPlatform", "_listConfiguration", "_listTarget", "_bEnabledByDefault", GAME_DEPENDENCY_KEY,
                 ModuleManifestKey._listModuleOverride)
NO_MIN_VERSION = "0.0.0"   # `_minVersion` 을 적지 않은 의존
ENUM_NAMES = {"TYPES": "ModuleType", "TARGETS": "ModuleTarget"}
PLATFORM_NAMES = ("Windows", "Linux", "Android", "Web")
CONFIGURATION_NAMES = ("Dev", "Shipping")
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")
ENUMERATOR = re.compile(r"^[ \t]*([A-Za-z_][A-Za-z0-9_]*)[ \t]*(ENUMERATOR[ \t]*\(.*\))?[ \t]*[,=]")
DESKTOP_ONLY_TYPES = ("Editor", "EditorExtension")
# 의존이 꺼지면 오류 대신 함께 꺼지는 종류(그 모듈만 없다). 쓰지 않는 키트를 살리는 쪽도 아니다.
FOLLOWER_TYPES = ("EditorExtension", "DevFeature")
# 키트 공유 모듈(`Game_<X>`)을 쓰면 서버 · 클라이언트 짝(`Game_Server_<X>` · `Game_Client_<X>`)도 켜진다. 빌드 쪽 쓰지 않는 키트 판정(`generate/resolve_modules.py` 의 _collect_unused_kits)이 이 규칙을 쓴다.
KIT_SHARED_MODULE = re.compile(r"Game_(?!(?:Server|Client|EditorPlugin)_)(.+)")
# 키트 · 게임 폴더 이름 규칙 — 모듈 폴더 이름이 모듈 이름과 대상을 정한다(언리얼 플러그인 모듈 Type: Runtime · ClientOnly · ServerOnly · Editor).
# 키트는 `Kits/<성격>/<묶음>/<키트>/` 이고 그 아래 모듈 폴더는 `KIT_FOLDER_TYPES` 의 하위 폴더뿐이다. 키트의 개발 몫은 `Source/Dev/Features/` 의 개발 기능 DLL(`DevFeature_<X>`)이다.
# 키트 모듈의 이름 · 종류 · 구성 · 대상과 늘 있는 의존은 폴더가 정하므로 매니페스트에 적지 않는다(적으면 `ConfigError`). 읽는 곳이 `fill_kit_manifest` 와 `add_default_dependencies` 로 채운다.
# 철자가 다른 폴더(`Shared/` · `ClientSide/`)나 폴더와 다른 파일 이름은 configure(`resolve-modules`)가 멈춘다.
KIT_ROOT = "Game/Framework/Kits"
GENRE_KIT_ROOT = f"{KIT_ROOT}/Genre"
EDITOR_PLUGIN_ROOT = "Game/Framework/Plugin/Editor"
GAME_ROOT = "Game/Samples"


@dataclass(frozen=True)
class KitFolderType:
    """키트의 모듈 폴더 하나가 정하는 값."""
    name_prefix: str
    category: str
    list_configuration: tuple[str, ...]
    list_target: tuple[str, ...]
    base_dependency: str   # 늘 있는 의존


_SHARED_KIT = KitFolderType("Game_", "Kit", CONFIGURATION_NAMES, ("Client", "Server"), "GameFramework")
KIT_FOLDER_TYPES = {
    "": _SHARED_KIT,
    "Runtime": _SHARED_KIT,
    "Client": KitFolderType("Game_Client_", "Kit", CONFIGURATION_NAMES, ("Client",), "GameFramework"),
    "Server": KitFolderType("Game_Server_", "Kit", CONFIGURATION_NAMES, ("Server",), "GameFramework"),
    "Editor": KitFolderType("Game_EditorPlugin_", "EditorExtension", ("Dev",), ("Client",), "EditorModule"),
}
EDITOR_PLUGIN_PREFIX = KIT_FOLDER_TYPES["Editor"].name_prefix
KIT_FILLED_KEYS = ("_name", "_type", "_listConfiguration", "_listTarget")   # 키트 매니페스트에 적지 않는 키
KIT_LAYOUT_PROBLEM = f"키트 모듈 폴더는 {KIT_ROOT}/<성격>/<묶음>/<키트>/ 나 그 아래 {' · '.join(key for key in KIT_FOLDER_TYPES if key)}/ 다"


def _find_kit_folder(folder: str) -> tuple[str, KitFolderType] | None:
    """키트 모듈 폴더(`Source/` 기준)의 (키트 이름, 정하는 값). 키트 폴더가 아니거나 자리가 틀리면 None."""
    if not folder.startswith(f"{KIT_ROOT}/"):
        return None
    relative = folder.removeprefix(f"{KIT_ROOT}/").split("/")
    subfolder = relative[3] if len(relative) == 4 else ""
    if len(relative) not in (3, 4) or subfolder not in KIT_FOLDER_TYPES:
        return None
    return relative[2], KIT_FOLDER_TYPES[subfolder]


def _find_shared_kit_name(folder: str) -> str | None:
    """키트의 Client · Server · Editor 모듈 폴더면 그 키트의 공유 모듈 이름, 아니면 None."""
    found = _find_kit_folder(folder)
    if found is None or found[1] is _SHARED_KIT:
        return None
    return f"{_SHARED_KIT.name_prefix}{found[0]}"


def fill_kit_manifest(data: dict, folder: str) -> dict:
    """키트 모듈 폴더(`Source/` 기준)의 매니페스트 @p data 에 폴더가 정하는 칸과 늘 있는 의존(`base_dependency`)을 채운 사본. 키트 폴더가 아니면 그대로다.
    공유 모듈 의존은 그 모듈이 있는지를 목록에서 알아 `add_default_dependencies` 가 더한다."""
    found = _find_kit_folder(folder)
    if found is None:
        return data
    kit, folder_type = found
    list_written = data.get("_listDependency", [])
    has_base = any(isinstance(entry, dict) and entry.get("_name") == folder_type.base_dependency for entry in list_written)
    return data | {"_name": f"{folder_type.name_prefix}{kit}", "_type": folder_type.category, "_listConfiguration": list(folder_type.list_configuration), "_listTarget": list(folder_type.list_target),
                   "_listDependency": list_written if has_base else [{"_name": folder_type.base_dependency}, *list_written]}


def find_kit_manifest_problem(data: dict, folder: str) -> str | None:
    """키트 폴더의 매니페스트 @p data 가 자리가 틀렸거나 채워지는 칸을 적었으면 그 까닭. 늘 있는 의존은 `_minVersion` 을 물을 때만 적는다."""
    if not folder.startswith(f"{KIT_ROOT}/"):
        return None
    found = _find_kit_folder(folder)
    if found is None:
        return KIT_LAYOUT_PROBLEM
    set_default = {found[1].base_dependency, _find_shared_kit_name(folder)}
    list_written = [key for key in KIT_FILLED_KEYS if key in data]
    list_written += [f"_listDependency 의 {entry['_name']}" for entry in data.get("_listDependency", [])
                     if isinstance(entry, dict) and entry.get("_name") in set_default and "_minVersion" not in entry]
    return f"키트의 폴더가 정하는 값은 적지 않는다 — {' · '.join(list_written)} 를 지운다" if list_written else None


def find_folder_problem(name: str, category: str, folder: str) -> str | None:
    """모듈 폴더(`Source/` 기준) @p folder 가 정하는 이름 · 종류와 매니페스트가 다르면 그 까닭, 맞으면 None 이다."""
    parts = folder.split("/")
    if folder.startswith(f"{KIT_ROOT}/"):   # 이름 · 종류는 폴더에서 채워 견줄 것이 없다
        return None if _find_kit_folder(folder) is not None else KIT_LAYOUT_PROBLEM
    if folder.startswith(f"{EDITOR_PLUGIN_ROOT}/"):
        if len(parts) != len(EDITOR_PLUGIN_ROOT.split("/")) + 1:
            return f"에디터 플러그인 모듈 폴더는 {EDITOR_PLUGIN_ROOT}/<이름>/ 다"
        expected_name, expected_type = f"{EDITOR_PLUGIN_PREFIX}{parts[-1]}", "EditorExtension"
    elif category == "Kit":
        return f"Kit 모듈은 {KIT_ROOT}/ 아래에 둔다"
    elif category == "Game":
        return None if len(parts) == len(GAME_ROOT.split("/")) + 1 and folder.startswith(f"{GAME_ROOT}/") else f"Game 모듈은 {GAME_ROOT}/<게임>/ 에 둔다"
    else:
        return None
    if (name, category) != (expected_name, expected_type):
        return f"이 폴더의 모듈은 이름 '{expected_name}' · 종류 {expected_type} 다(받은 값 '{name}' · {category})"
    return None


def find_genre_dependency_problem(name: str, folder: str, list_dependency: Iterable[str]) -> str | None:
    """장르 키트 모듈(`Source/` 기준 @p folder)이 제 키트와 제 장르 바탕 키트(`<장르>Base`) 밖의 키트 모듈에 의존하면 그 까닭, 아니면 None 이다(FolderLayout 4 절).
    키트 둘이 쓰는 코드는 바탕 키트로 내린다 — 옆 키트에 의존하면 그 키트의 규칙 · 데이터까지 딸려 온다."""
    if not folder.startswith(f"{GENRE_KIT_ROOT}/"):
        return None
    genre, kit, *subfolder = folder.removeprefix(f"{GENRE_KIT_ROOT}/").split("/")
    set_prefix = {_SHARED_KIT.name_prefix, KIT_FOLDER_TYPES[subfolder[0] if subfolder else ""].name_prefix}
    set_allowed = {f"{prefix}{owner}" for prefix in set_prefix for owner in (kit, f"{genre}Base")} - {name}
    list_outside = [dependency for dependency in list_dependency if dependency.startswith(_SHARED_KIT.name_prefix) and dependency not in set_allowed]
    return f"장르 키트는 {' · '.join(sorted(set_allowed))} 밖의 키트에 의존하지 않는다(받은 값 {', '.join(list_outside)}) — 함께 쓰는 코드를 바탕 키트로 옮긴다" if list_outside else None


@dataclass(frozen=True)
class ModuleManifest:
    """매니페스트 하나 — 기본값을 채우고 검사한 값이다. `folder` 는 `Source/` 기준 모듈 폴더."""
    path: Path
    name: str
    category: str
    folder: str
    version: str
    list_platform: tuple[str, ...]
    list_configuration: tuple[str, ...]
    list_target: tuple[str, ...]
    enabled_by_default: bool
    list_dependency: tuple[str, ...]
    list_dependency_min_version: tuple[str, ...]
    list_override: tuple[tuple[str, bool], ...]   # 프로젝트의 켜기 / 끄기 표(게임 모듈만)
    description: str = ""
    game_dependency: bool = True   # 키트 공유 모듈만 뜻이 있다(`GAME_DEPENDENCY_KEY`)

    @property
    def list_enabled_override(self) -> tuple[str, ...]:
        return tuple(name for name, enabled in self.list_override if enabled)


def read_enum_names(header_text: str, enum_name: str) -> list[str]:
    """`enum class <enum_name>` 몸통의 열거자 이름 — 리플렉션 메타 `ENUMERATOR( … )` · 값 · 주석은 건너뛴다. 없거나 비면 멈춘다."""
    match = re.search(r"enum class " + re.escape(enum_name) + r"[^{]*{([^}]*)}", header_text)
    names = [found.group(1) for line in (match.group(1).splitlines() if match else []) if (found := ENUMERATOR.match(line))]
    if not names:
        raise ConfigError(Path(SOURCE_FOLDER) / CATALOG_HEADER, f"enum class {enum_name} 가 없거나 비었다 — 매니페스트 낱말을 여기서 읽는다")
    return names


def _read_module_words(source_dir: Path) -> dict[str, list[str]]:
    """매니페스트 낱말 표 — 키는 `ENUM_NAMES` 의 키(`TYPES` · `TARGETS`)와 `PLATFORMS` · `CONFIGURATIONS`."""
    header_text = (source_dir / CATALOG_HEADER).read_text(encoding="utf-8")
    words = {key: read_enum_names(header_text, enum_name) for key, enum_name in ENUM_NAMES.items()}
    words["PLATFORMS"], words["CONFIGURATIONS"] = list(PLATFORM_NAMES), list(CONFIGURATION_NAMES)
    return words


def _read_words(data: dict, path: Path, key: str, label: str, allowed: list[str]) -> tuple[str, ...]:
    """비면 안 되는 낱말 배열 — 낱말은 모두 런타임 열거자 이름이어야 한다."""
    words = data.get(key)
    if not isinstance(words, list) or not words:
        raise ConfigError(path, f"{key} 는 비지 않은 배열이어야 한다")
    for word in words:
        if word not in allowed:
            raise ConfigError(path, f"모르는 {label} '{word}'({';'.join(allowed)} 중 하나)")
    return tuple(words)


def _read_bool(value: object, path: Path, key: str) -> bool:
    if not isinstance(value, bool):
        raise ConfigError(path, f"{key} 는 true 나 false 다")
    return value


def read_module_manifest(path: Path, source_dir: Path, words: dict[str, list[str]]) -> ModuleManifest:
    """매니페스트 하나를 읽고 검사한다. 형식이 틀리면 구성을 세운다(`ConfigError`)."""
    data = require_config(path)
    folder = path.parent.relative_to(source_dir).as_posix()
    if (kit_problem := find_kit_manifest_problem(data, folder)) is not None:
        raise ConfigError(path, kit_problem)
    data = fill_kit_manifest(data, folder)
    name = data.get("_name")
    if not isinstance(name, str) or not name:
        raise ConfigError(path, "_name 이 비었다")
    if path.name != f"{name}{MANIFEST_SUFFIX}":
        raise ConfigError(path, f"파일 이름이 '{name}{MANIFEST_SUFFIX}' 여야 한다")
    for key in data:
        if key not in MANIFEST_KEYS:
            raise ConfigError(path, f"모르는 키 '{key}'")
    version = data.get("_version", DEFAULT_VERSION)
    if not isinstance(version, str) or VERSION.fullmatch(version) is None:
        raise ConfigError(path, "_version 은 'major.minor.patch' 다")
    category = data.get("_type")
    if category not in words["TYPES"]:
        raise ConfigError(path, f"모르는 _type '{category}'({';'.join(words['TYPES'])} 중 하나)")
    if (folder_problem := find_folder_problem(name, category, folder)) is not None:
        raise ConfigError(path, folder_problem)
    # 기본은 모든 플랫폼이고 `_listExcludedPlatform` 이 뺀다(언리얼 `PlatformDenyList`). 에디터 · 에디터 확장은 데스크톱 전용이다.
    list_platform = list(words["PLATFORMS"])
    if "_listExcludedPlatform" in data:
        excluded = _read_words(data, path, "_listExcludedPlatform", "platform", words["PLATFORMS"])
        list_platform = [platform for platform in list_platform if platform not in excluded]
    if category in DESKTOP_ONLY_TYPES:
        list_platform = [platform for platform in list_platform if platform not in ("Android", "Web")]
    if not list_platform:
        raise ConfigError(path, "_listExcludedPlatform 이 플랫폼을 모두 뺐다")
    list_configuration = _read_words(data, path, "_listConfiguration", "configuration", words["CONFIGURATIONS"])
    list_target = _read_words(data, path, "_listTarget", "target", words["TARGETS"])
    list_dependency, list_min_version = [], []
    for entry in data.get("_listDependency", []):
        if not isinstance(entry, dict) or not isinstance(entry.get("_name"), str):
            raise ConfigError(path, "_listDependency 의 줄마다 _name 이 있어야 한다")
        min_version = entry.get("_minVersion", NO_MIN_VERSION)
        if not isinstance(min_version, str) or VERSION.fullmatch(min_version) is None:
            raise ConfigError(path, f"_listDependency '{entry['_name']}' 의 _minVersion 은 'major.minor.patch' 다")
        list_dependency.append(entry["_name"])
        list_min_version.append(min_version)
    if (genre_problem := find_genre_dependency_problem(name, folder, list_dependency)) is not None:
        raise ConfigError(path, genre_problem)
    # 에디터 확장은 Dev 전용이고 EditorModule 에 의존한다(언리얼 Type "Editor" 모듈). 개발 기능도 Dev 전용이다.
    if category == "DevFeature" and list_configuration != ("Dev",):
        raise ConfigError(path, 'DevFeature 모듈은 Dev 에서만 짓는다(_listConfiguration ["Dev"])')
    if category == "EditorExtension":
        if list_configuration != ("Dev",):
            raise ConfigError(path, 'EditorExtension 모듈은 Dev 에서만 짓는다(_listConfiguration ["Dev"])')
        if "EditorModule" not in list_dependency:
            raise ConfigError(path, "EditorExtension 모듈은 _listDependency 에 EditorModule 을 적는다")
    list_override: list[tuple[str, bool]] = []
    if ModuleManifestKey._listModuleOverride in data:
        override_field = ScriptMember.ModuleOverride
        if category != "Game":
            raise ConfigError(path, f"{ModuleManifestKey._listModuleOverride} 는 Game 모듈(프로젝트)만 가진다")
        for entry in data[ModuleManifestKey._listModuleOverride]:
            if not isinstance(entry, dict) or not isinstance(entry.get(override_field._name), str) or override_field._bEnabled not in entry:
                raise ConfigError(path, f"{ModuleManifestKey._listModuleOverride} 의 줄마다 {override_field._name} 과 {override_field._bEnabled} 가 있어야 한다")
            list_override.append((entry[override_field._name], _read_bool(entry[override_field._bEnabled], path, override_field._bEnabled)))
    description = data.get("_description", "")
    if not isinstance(description, str):
        raise ConfigError(path, "_description 은 글이다")
    if GAME_DEPENDENCY_KEY in data and not is_game_kit(name, category):
        raise ConfigError(path, f"{GAME_DEPENDENCY_KEY} 는 키트 공유 모듈(Game_<키트>)만 가진다")
    return ModuleManifest(path, name, category, folder, version, tuple(list_platform), list_configuration, list_target,
                          _read_bool(data.get("_bEnabledByDefault", True), path, "_bEnabledByDefault"), tuple(list_dependency), tuple(list_min_version), tuple(list_override),
                          description, _read_bool(data.get(GAME_DEPENDENCY_KEY, True), path, GAME_DEPENDENCY_KEY))


def is_game_kit(name: str, category: str) -> bool:
    """키트 공유 모듈(`Game_<X>` — 서버 · 클라이언트 짝과 에디터 확장이 아닌 것)인가."""
    return category == "Kit" and KIT_SHARED_MODULE.fullmatch(name) is not None


def add_game_kit_dependencies(list_manifest: list[ModuleManifest]) -> list[ModuleManifest]:
    """
    게임 모듈의 의존에 키트 공유 모듈을 모두 더한 목록. 키트를 더할 때 게임 매니페스트를 고치지 않는다 — 키트는 게임 의존으로만 링크되고(`sw_add_game_module`),
    쓰지 않는 키트 빼기(`SW_BUILD_UNUSED_KITS=OFF`)도 게임 의존에서 닿는 것만 남긴다. 언리얼이 `EnabledByDefault` 플러그인을 `.uproject` 에 적지 않는 자리다.

    게임이 쓰지 않는 키트는 제 매니페스트에 `_bGameDependency: false` 를 적는다(다른 모듈이 의존할 때만 남는다). 게임이 적은 의존(순서 · 최소 판)은 그대로 두고
    나머지를 이름 순으로 뒤에 붙인다.
    """
    list_kit = sorted(manifest.name for manifest in list_manifest if manifest.game_dependency and is_game_kit(manifest.name, manifest.category))
    list_result: list[ModuleManifest] = []
    for manifest in list_manifest:
        if manifest.category == "Game":
            list_added = [name for name in list_kit if name not in manifest.list_dependency]
            manifest = replace(manifest, list_dependency=(*manifest.list_dependency, *list_added),
                               list_dependency_min_version=(*manifest.list_dependency_min_version, *(NO_MIN_VERSION for _ in list_added)))
        list_result.append(manifest)
    return list_result


def add_default_dependencies(list_manifest: list[ModuleManifest]) -> list[ModuleManifest]:
    """목록을 봐야 아는 기본 의존을 더한 목록. 키트의 Client · Server · Editor 모듈은 제 공유 모듈(있을 때, 적은 의존 뒤)에, 게임 모듈은 키트 공유 모듈 모두에
    (`add_game_kit_dependencies`) 의존한다. 매니페스트 목록을 만드는 곳(`read_module_manifests` · 린트의 색인 요약)이 모두 이 함수를 지난다."""
    set_name = {manifest.name for manifest in list_manifest}
    list_result: list[ModuleManifest] = []
    for manifest in list_manifest:
        shared = _find_shared_kit_name(manifest.folder)
        if shared in set_name and shared not in manifest.list_dependency:
            manifest = replace(manifest, list_dependency=(*manifest.list_dependency, shared), list_dependency_min_version=(*manifest.list_dependency_min_version, NO_MIN_VERSION))
        list_result.append(manifest)
    return add_game_kit_dependencies(list_result)


def read_module_manifests(source_dir: Path) -> list[ModuleManifest]:
    """`Source/` 의 매니페스트를 모두 읽고 검사한다(경로 글 순). 게임 밖 모듈의 이름이 겹치면 멈춘다 — 게임 모듈은 이름이 모두 SWGame 이다.
    의존에는 기본 의존이 더해져 있다(`add_default_dependencies`)."""
    words = _read_module_words(source_dir)
    # 매니페스트만 고른 뒤 정렬한다(기준 경로가 같아 상대 경로 글 순이 곧 전체 경로 글 순이다) — `Source/` 파일 7 천 개를 모두 `Path` 로 만들어 정렬하지 않는다
    list_manifest = [read_module_manifest(source_dir / relative, source_dir, words)
                     for relative in sorted(relative for relative in list_relative_files_under(source_dir) if relative.endswith(MANIFEST_SUFFIX))]
    map_path: dict[str, Path] = {}
    for manifest in list_manifest:
        if manifest.category == "Game":
            continue
        if manifest.name in map_path:
            raise ConfigError(manifest.path, f"모듈 '{manifest.name}' 을 {describe_path(map_path[manifest.name])} 에서도 선언했다")
        map_path[manifest.name] = manifest.path
    # 같은 사실을 게임 매니페스트에 다시 적지 못하게 한다 — 적을 수 있으면 키트를 더할 때마다 그 줄을 더하던 꼴로 돌아간다.
    set_game_kit = {manifest.name for manifest in list_manifest if manifest.game_dependency and is_game_kit(manifest.name, manifest.category)}
    for manifest in list_manifest:
        list_repeated = [name for name in manifest.list_dependency if name in set_game_kit] if manifest.category == "Game" else []
        if list_repeated:
            raise ConfigError(manifest.path, f"_listDependency 의 {', '.join(list_repeated)} 는 적지 않아도 게임 의존인 키트다 — 줄을 지운다"
                                             f"(쓰지 않는 키트는 그 키트 매니페스트에 `{GAME_DEPENDENCY_KEY}: false`)")
    return add_default_dependencies(list_manifest)


def _find_kit_target_pairs(name: str, map_by_name: dict[str, ModuleManifest]) -> list[str]:
    match = KIT_SHARED_MODULE.fullmatch(name)
    if match is None:
        return []
    return [pair for pair in (f"{KIT_FOLDER_TYPES[subfolder].name_prefix}{match.group(1)}" for subfolder in ("Server", "Client")) if pair in map_by_name]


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
            list_pending.extend(_find_kit_target_pairs(name, map_by_name))
    return set_reached
