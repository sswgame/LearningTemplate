"""
Scripts/common/layer_rules.py

include 가 넘지 못하는 경계 — 층 표와 격자, 층 · 폴더 · 에디터 View 경계, 타깃 경계.
"""

from __future__ import annotations

import json
import re
from collections.abc import Mapping, Sequence
from dataclasses import dataclass, field
from pathlib import Path

from common.config_file import ConfigError, require_config, require_table, require_value
from common.cpp_text import strip_code
from common.include_graph import ANY_INCLUDE_PATTERN
from common.module_manifest import GAME_DEPENDENCY_KEY, ModuleManifest, collect_dependency_closure, read_module_manifests
from common.project_constants import CPP_HEADER_SUFFIXES, DEV_FOLDERS_FILE
from common.project_paths import CODE_ROOTS, SOURCE_ROOT, collect_folders, get_project_root, is_test_path, to_source_form


# ------------------------------------------------------------------------------
# 층 표(`Config/Build/Layers/<모듈>Layers.toml`) 읽기와 "이 파일은 몇 층인가" 판정 — CMake 목록 생성기(`generators/cmake_tables.py` 의 에디터 층 · 모듈 층)와
# 린트(`layers`)가 함께 쓴다. 규칙이 한 곳이라 CMake 부분 나누기와 린트 판정이 어긋나지 않는다
# (언리얼 UBT 가 `ModuleRules` 한 모델로 검사와 생성을 함께 내는 자리).
#
# - Engine · GameFramework(`Runtime`) · Core: 키는 모듈 폴더 아래 경로 접두어(폴더 또는 파일)이고 가장 긴 키가 이긴다.
# - Core 는 `[layer]` 와 `[sublayer]` 를 한 표로 읽고, `Source/Core` 바로 아래 .cpp 는 맨 위 층이다. 바로 아래 헤더는 층이 없다. 단위 테스트는 `Test/` 에 있어 표가 다루지 않는다(Core CMake 가 맨 위 부분으로 짓는다).
#   Core 의 CMake 는 이 판정을 다시 짓지 않고 생성기가 낸 `CoreLayers.cmake` 를 읽는다.
# - Editor: 층 이름은 묶음 폴더(`EDITOR_GROUP_FOLDERS`)의 `<묶음>/<하위>`(묶음 바로 아래 파일은 `<묶음>`), 그 밖의 최상위 폴더, `Source/Editor` 바로 아래 파일은 `<root>` 이다.
# - 층 격자(`LayerGrid.toml`): Source 의 C++ 파일마다 칸(높이 · 종류)을 가장 긴 `[cell]` 접두로 정한다. 런타임 모듈 안 `Dev/` · 키트 `Editor/` 는
#   개발 폴더 표(`DevFolders.json`)를 읽어 종류를 올린다. 린트 `layers` 의 `grid` 갈래와 `move-source` 가 쓴다.
# ------------------------------------------------------------------------------
EDITOR_ROOT_LAYER = "<root>"
#: 층을 `<묶음>/<하위 폴더>` 단위로 나누는 에디터 최상위 폴더. 묶음을 더하면 여기 한 줄이고 CMake 는 생성기가 낸 `SW_EDITOR_GROUP_FOLDERS` 로 받는다.
EDITOR_GROUP_FOLDERS = ("Base", "Shell")
#: 표마다 있어야 하는 절. 빈 절도 표에 적는다(쓰는 쪽이 `.get(절, {})` 로 빠진 절을 삼키지 않게).
REQUIRED_SECTIONS = {"Core": ("layer", "sublayer"), "Editor": ("layer", "prelude")}
#: 표마다 층을 매기는 모듈 폴더(`Source/` 기준). 린트 `layers` · 가드 생성기 · `move-source` 가 함께 쓴다.
MODULE_ROOT_FOLDER = {"Core": "Core", "Engine": "Engine", "GameFramework": "Game/Framework/Runtime", "Editor": "Editor"}
#: 키가 모듈 폴더 기준 경로인 절. 다른 절의 경로는 `Source/` 기준이다(Engine `[folderGuard]` 의 값, Editor `[prelude]` · `[panelViewAllowed]` 의 키).
MODULE_RELATIVE_SECTIONS = {"Core": ("layer", "sublayer"), "Engine": ("layer", "folderGuard"), "GameFramework": ("layer", "folderGuard"),
                            "Editor": ("layer", "panelViewExempt", "modelLayer", "modelViewExempt")}


def get_layer_table_path(module: str, project_root: Path | None = None) -> Path:
    return (project_root or get_project_root()) / "Config" / "Build" / "Layers" / f"{module}Layers.toml"


def read_layer_table(module: str, project_root: Path | None = None) -> dict:
    """`<module>Layers.toml` 전체. 파일이 없거나 TOML 이 깨졌거나 `REQUIRED_SECTIONS` 의 절(기본 `[layer]`)이 없으면 멈춘다(빈 표로 대신하지 않는다)."""
    path = get_layer_table_path(module, project_root)
    data = require_config(path)
    for section in REQUIRED_SECTIONS.get(module, ("layer",)):
        require_value(data, section, dict, path)
    return data


def find_layer_key(layer_map: dict[str, int], relative: str) -> str | None:
    """모듈 폴더 기준 경로 @p relative 를 덮는 가장 긴 키(폴더 또는 파일). 없으면 None."""
    best: str | None = None
    for key in layer_map:
        if (relative == key or relative.startswith(key + "/")) and (best is None or len(key) > len(best)):
            best = key
    return best


def find_layer(layer_map: dict[str, int], relative: str) -> int | None:
    key = find_layer_key(layer_map, relative)
    return layer_map[key] if key is not None else None


def read_core_layer_map(data: dict) -> dict[str, int]:
    """CoreLayers.toml 의 `[layer]` 와 `[sublayer]` 를 한 표로 — 키가 겹치면 멈춘다."""
    layer_map: dict[str, int] = dict(data["layer"])
    for key, layer in data["sublayer"].items():
        if key in layer_map:
            raise ConfigError(get_layer_table_path("Core"), f"'{key}' 가 [layer] 와 [sublayer] 에 함께 있다")
        layer_map[key] = layer
    return layer_map


def find_core_layer(layer_map: dict[str, int], relative: str, is_source: bool) -> int | None:
    """`Source/Core` 기준 경로의 층. @p is_source 는 컴파일되는 .cpp · .c(또는 include 하는 쪽)인지다. 표에 없으면 None."""
    top_layer = max(layer_map.values())
    if "/" not in relative:
        return top_layer if is_source else None
    return find_layer(layer_map, relative)


def get_editor_layer_name(relative: str) -> str:
    """`Source/Editor` 기준 경로의 층 이름."""
    list_part = relative.split("/")
    if len(list_part) == 1:
        return EDITOR_ROOT_LAYER
    if list_part[0] not in EDITOR_GROUP_FOLDERS:
        return list_part[0]
    return list_part[0] if len(list_part) == 2 else f"{list_part[0]}/{list_part[1]}"


GRID_FILE = "Scripts/common/LayerGrid.toml"
# DevFolders.json 칸 → 그 칸이 여는 폴더 이름(그 이름이 곧 종류다)
FOLDER_SECTIONS = (("_devFolderAllowed", "Dev"), ("_editorFolderAllowed", "Editor"))


@dataclass(frozen=True)
class FolderType:
    """`_head` 아래 `_folder/` 안 파일은 종류 `_type` 이상이다. `_b_exact` 면 `_head` 가 그 폴더 자체다(DevFolders 값이 `Dev/` 로 끝남)."""
    _head: str
    _folder: str
    _category: int
    _b_exact: bool

    def matches(self, relative: str) -> bool:
        if not relative.startswith(self._head):
            return False
        return self._b_exact or self._folder in relative[len(self._head):].split("/")[:-1]


@dataclass(frozen=True)
class LayerGrid:
    _heights: tuple[str, ...]
    _types: tuple[str, ...]
    _cell_map: dict[str, tuple[int, int]]   # `Source/` 기준 접두 → (높이, 종류)
    _folders: tuple[FolderType, ...]

    def find_cell(self, relative: str) -> tuple[int, int] | None:
        """`Source/` 기준 경로의 칸. 표에 없으면 None."""
        key = find_layer_key(self._cell_map, relative)
        if key is None:
            return None
        height, category = self._cell_map[key]
        return height, max([category, *(folder._category for folder in self._folders if folder.matches(relative))])

    def describe(self, cell: tuple[int, int]) -> str:
        return f"{self._heights[cell[0]]}.{self._types[cell[1]]}"


def make_grid(table: Mapping, dev_folders: Mapping, path: Path) -> LayerGrid:
    """격자 표와 개발 폴더 표로 격자를 짓는다. 높이 · 종류 이름이 차례 목록에 없으면 멈춘다."""
    heights = tuple(require_value(table, "heights", list, path))
    type_list = tuple(require_value(table, "types", list, path))

    def find_index(names: tuple[str, ...], name: object, key: str) -> int:
        if name not in names:
            raise ConfigError(path, f"[cell] '{key}' 의 '{name}' 이 {names} 에 없다")
        return names.index(name)

    cell_map: dict[str, tuple[int, int]] = {}
    for key, value in require_value(table, "cell", dict, path).items():
        if not isinstance(value, list) or len(value) != 2:
            raise ConfigError(path, f"[cell] '{key}' 는 [높이, 종류] 여야 한다")
        cell_map[key] = (find_index(heights, value[0], key), find_index(type_list, value[1], key))
    folder_list = tuple(FolderType(value[len(SOURCE_ROOT):], folder, find_index(type_list, folder, section), value.endswith(f"/{folder}/"))
                        for section, folder in FOLDER_SECTIONS for value in dev_folders.get(section, {}))
    return LayerGrid(heights, type_list, cell_map, folder_list)


def find_runtime_dev_roots(grid: LayerGrid, dev_folders: Mapping) -> list[str]:
    """개발 전용 모듈 뿌리(`_devModuleRoots`)인데 격자가 Runtime 칸으로 읽는 곳 — 두 표가 엇갈리면 배포 분류가 둘이 된다."""
    return [f"{GRID_FILE}: `{root}` 는 {DEV_FOLDERS_FILE} 의 개발 전용 모듈인데 격자는 Runtime 칸이다 — [cell] 에 Dev · Editor 종류로 적는다"
            for root in dev_folders.get("_devModuleRoots", {}) if (cell := grid.find_cell(root[len(SOURCE_ROOT):] + "x.h")) is not None and cell[1] == 0]


# ------------------------------------------------------------------------------
# 층 · 폴더 · 에디터 View 경계 — 파일마다 include 하면 안 되는 헤더를 층 표(`Config/Build/Layers/{Core,Engine,GameFramework,Editor}Layers.toml`)로 낸다.
# 린트 `layers` 의 `targets` 갈래가 타깃 가드(`layer_rules`)와 합쳐 include 그래프를 끝까지 따라간다(헤더를 거친 include 도 닿으면 진다).
#
# - 층: 층 N 의 파일은 같은 모듈의 N 보다 위 층 헤더를 보지 못한다. 에디터 `[prelude]` 잎 헤더는 어느 층에서나 본다. 단위 테스트 짝(`Test/Unit/<모듈 경로>`)은 모듈의 층을 따른다.
# - `[folderGuard]`: 폴더의 .cpp 가 적힌 헤더를 보지 못한다(같은 층 안에서 물리가 OS 시계를 읽는 것을 막는다).
# - 에디터 Model(모델 층 · `Model` 폴더의 .cpp): View 헤더(`Model` 밖, `[modelViewExempt]` · `[modelLayer]` 아닌 층)를 보지 못한다. 확장 모듈의 Model 은 자기 모듈의 `Model` 밖 헤더도. 바깥 ImGui 계열 헤더(`IMGUI_HEADER_NODE`)도 보지 못한다.
# - 에디터 View(뷰 층의 `Model` 밖 .cpp): `[panelViewGuard]` 에 맞는 모델 · 씬 헤더를 보지 못한다. `[panelViewExempt]` · `[extensionViewExempt]` 와 테스트는 빠진다.
#
# 파일 목록은 호출자가 준다(린트는 git 목록, 커밋 훅에서는 스테이지 기준).
# ------------------------------------------------------------------------------
COMPILED_SUFFIXES = (".cpp", ".c")
FOLDER_GUARD_SECTION = "folderGuard"
FOLDER_GUARD_MODULES = ("Engine", "GameFramework")
EDITOR_MODEL_VIEW = "EditorLayers.modelView"
EDITOR_PANEL_VIEW = "EditorLayers.panelView"
MODEL_FOLDER = "Model"
# ImGui 계열(imgui · implot · ImGuizmo · 노드 편집기)은 저장소 밖 헤더라 include 그래프에 잎 노드 하나로 세운다. vcpkg 는 모든 패키지 헤더를 한 include 자리에 두므로
# 링크만으로는 Model 이 imgui.h 를 보는 것을 막지 못한다.
IMGUI_HEADER_NODE = "<ImGui>"
IMGUI_INCLUDE = re.compile(r"(?:^|/)(?:imgui|implot|imguizmo|imnodes|imconfig|imstb)[^/]*$", re.IGNORECASE)


def _find_owner(path: str, folder_list: Sequence[str]) -> str | None:
    """@p folder_list 가운데 @p path 를 안에 둔 첫 폴더. 중첩 폴더(`NetSimulation/Editor` 는 `NetSimulation` 안이지만 따로다)를 가리려면 긴 것부터 준다."""
    return next((folder for folder in folder_list if path.startswith(folder + "/")), None)


def is_view_header(header: str, view_layer_set: set[str], extensions: Sequence[str]) -> bool:
    """@p header(`Source/` 기준)가 Model · ViewModel 이 보면 안 되는 View 헤더인가 — 가드 층이나 확장 모듈의 `Model` 밖 헤더."""
    if f"/{MODEL_FOLDER}/" in header:
        return False
    head = MODULE_ROOT_FOLDER["Editor"] + "/"
    if header.startswith(head):
        return get_editor_layer_name(header[len(head):]) in view_layer_set
    return any(header.startswith(extension + "/") for extension in extensions)


def _is_panel_guarded(header: str, patterns: Sequence[str], default_list: Sequence[str], allowed_folders: Sequence[str]) -> bool:
    """@p header(`Source/` 기준)가 View 가 보면 안 되는 모델 · 씬 헤더인가 — `patterns` 에 맞거나, 기본 금지 폴더 안이면서 허용 폴더 밖."""
    if any(re.search(pattern, header) for pattern in patterns):
        return True
    return any(re.search(pattern, header) for pattern in default_list) and not header.startswith(tuple(allowed_folders))


@dataclass(frozen=True)
class LayerBoundaryRules:
    """표를 읽은 값. `guard_map` 는 가드 이름 → 막는 헤더(저장소 기준 경로)이고, 파일이 받는 가드 이름은 `find_guards` 가 낸다."""
    guard_map: dict[str, frozenset[str]]
    layer_guard_map: dict[str, list[tuple[int, str]]]   # 모듈 → (층, 가드 이름)
    table_map: dict[str, dict]                          # 모듈 이름 → 층 표
    core_layer_map: dict[str, int]
    extensions: list[str]                           # 확장 모듈 폴더(`Source/` 기준)

    def find_module_layer(self, path: str) -> tuple[str, str, int] | None:
        """(모듈, 모듈 폴더 아래 경로, 층). 층이 없는 파일(표 밖 모듈 · Core 바로 아래 헤더 · Core 테스트)은 None."""
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        for module, root in MODULE_ROOT_FOLDER.items():
            if not relative.startswith(root + "/"):
                continue
            inside = relative[len(root) + 1:]
            if module == "Core":   # Core 테스트는 맨 위 층 부분이 짓는다 — 위 층이 없다
                layer = None if is_test_path(path) else find_core_layer(self.core_layer_map, inside, path.endswith(COMPILED_SUFFIXES))
            elif module == "Editor":
                layer = self.table_map[module]["layer"].get(get_editor_layer_name(inside))
            else:
                layer = find_layer(self.table_map[module]["layer"], inside)
            return None if layer is None else (module, inside, layer)
        return None

    def has_layer_pch(self, path: str) -> bool:
        """Core 층 부분의 `#include "pch.h"` 는 `CoreMinimal.h` 에서 그 층 이하만 담은 생성 헤더다(Source/Core/CMakeLists.txt) — `Source/Core/pch.h` 를 따라가지 않는다."""
        place = self.find_module_layer(path)
        return place is not None and place[0] == "Core"

    def find_guards(self, path: str) -> tuple[str, ...]:
        """저장소 기준 @p path 가 받는 가드 이름. 층 가드는 모든 C++ 파일이, 폴더 · View · Model 가드는 컴파일하는 파일만 받는다."""
        place = self.find_module_layer(path)
        name_list: list[str] = []
        if place is not None:
            module, inside, layer = place
            name_list += [name for upper, name in self.layer_guard_map.get(module, []) if upper > layer]
            if path.endswith(COMPILED_SUFFIXES):
                name_list += [f"{module}Layers.{FOLDER_GUARD_SECTION}:{folder}" for folder in self.table_map[module].get(FOLDER_GUARD_SECTION, {})
                              if inside.startswith(folder + "/")]
        if path.endswith(COMPILED_SUFFIXES):
            name_list += self._find_view_guards(path, place)
        return tuple(sorted(name_list))

    def _find_view_guards(self, path: str, place: tuple[str, str, int] | None) -> list[str]:
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        table = self.table_map["Editor"]
        extension = _find_owner(relative, self.extensions)
        b_model_folder = MODEL_FOLDER in relative.split("/")[:-1]
        if extension is not None:
            if b_model_folder:
                return [EDITOR_MODEL_VIEW, f"{extension}.modelView"]
            b_exempt = any(relative == entry or relative.startswith(entry + "/") for entry in table["extensionViewExempt"])
            return [] if is_test_path(path) or b_exempt else [EDITOR_PANEL_VIEW]
        if place is None or place[0] != "Editor":
            return []
        inside = place[1]
        layer_name = get_editor_layer_name(inside)
        if layer_name == EDITOR_ROOT_LAYER:   # 셸 파일은 EditorModule 이 짓는다 — View · Model 가드가 없다
            return []
        if layer_name in table["modelLayer"] or (b_model_folder and layer_name not in EDITOR_GROUP_FOLDERS):
            return [EDITOR_MODEL_VIEW]
        # 층 이름 줄은 그 층의 파일만, 나머지 줄은 경로 아래 파일이다(`Base` 줄이 `Base/Workspace` 층까지 열지 않는다).
        b_exempt = any(layer_name == entry if entry in table["layer"] else inside == entry or inside.startswith(entry + "/") for entry in table["panelViewExempt"])
        return [] if is_test_path(path) or b_exempt else [EDITOR_PANEL_VIEW]


def read_layer_boundary_rules(project_root: Path, path_list: Sequence[str], extensions: Sequence[str]) -> LayerBoundaryRules:
    """@p path_list 는 저장소의 C++ 파일, @p extensions 은 확장 모듈 폴더(`Source/` 기준). 표와 폴더의 어긋남은 configure 생성기가 멈춘다."""
    table_map = {module: read_layer_table(module, project_root) for module in MODULE_ROOT_FOLDER}
    denial = LayerBoundaryRules({}, {}, table_map, read_core_layer_map(table_map["Core"]), list(extensions))
    editor = table_map["Editor"]
    prelude_set = set(editor["prelude"])
    view_layer_set = set(editor["layer"]) - set(editor["modelViewExempt"]) - set(editor["modelLayer"])
    model_allowed_set = set(editor["modelViewAllowed"]) | prelude_set
    panel_allowed_set = set(editor["panelViewAllowed"])
    patterns = editor["panelViewGuard"]["patterns"]
    default_list = editor["panelViewGuard"].get("defaultGuard", [])
    allowed_folders = list(editor.get("panelViewAllowedFolders", {}))
    guard_map: dict[str, set[str]] = {EDITOR_MODEL_VIEW: {IMGUI_HEADER_NODE}, EDITOR_PANEL_VIEW: set(),
                                      **{f"{extension}.modelView": {IMGUI_HEADER_NODE} for extension in extensions}}
    layer_header_map: dict[tuple[str, int], set[str]] = {}
    for path in path_list:
        if not path.endswith(CPP_HEADER_SUFFIXES):
            continue
        b_source = path.startswith(SOURCE_ROOT)
        relative = path.removeprefix(SOURCE_ROOT)
        place = denial.find_module_layer(path)
        if place is not None and relative not in prelude_set:
            layer_header_map.setdefault((place[0], place[2]), set()).add(path)
        if not b_source:
            continue
        if is_view_header(relative, view_layer_set, ()) and relative not in model_allowed_set:
            guard_map[EDITOR_MODEL_VIEW].add(path)
        if relative not in panel_allowed_set and _is_panel_guarded(relative, patterns, default_list, allowed_folders):
            guard_map[EDITOR_PANEL_VIEW].add(path)
        extension = _find_owner(relative, extensions)
        if extension is not None and f"/{MODEL_FOLDER}/" not in relative and relative not in editor["modelViewAllowed"]:
            guard_map[f"{extension}.modelView"].add(path)
    for (module, layer), header_set in sorted(layer_header_map.items()):
        name = f"{module}Layers.layer{layer}"
        guard_map[name] = header_set
        denial.layer_guard_map.setdefault(module, []).append((layer, name))
    for module in FOLDER_GUARD_MODULES:
        for folder, header_list in table_map[module].get(FOLDER_GUARD_SECTION, {}).items():
            guard_map[f"{module}Layers.{FOLDER_GUARD_SECTION}:{folder}"] = {SOURCE_ROOT + header for header in header_list}
    denial.guard_map.update({name: frozenset(headers) for name, headers in guard_map.items()})
    return denial


# ------------------------------------------------------------------------------
# 타깃 경계 — 타깃 · 모듈마다 include 하면 안 되는 헤더를 표(`Config/Build/Layers/TargetLayers.toml`)와 매니페스트에서 낸다. 린트 `layers` 의 `targets` 갈래가 읽는다.
#
# `Source/` 가 모든 타깃의 include 루트라 Core 가 `Engine/...` 을, 키트가 매니페스트에 적지 않은 키트를 include 해도 헤더만 쓰면 컴파일 · 링크가 된다.
# 직접 include 만 봐서는 모자라 include 그래프를 끝까지 따라간다(`find_target_problems`). 타깃 경계는 귀납되지 않는다 — Engine 헤더는 RHI 를 include 해도 되지만
# 게임 코드는 그 Engine 헤더를 거쳐서도 RHI 를 보면 안 된다.
#
# - `[guard]` 가드 → 막는 접두어, `[guardFolder]` 가드 → 막는 폴더 이름, `[allow]` 막은 접두어 안에서 여는 헤더, `[devAllow]` 게임 `Dev/` · 테스트 파일에만 여는 접두어.
# - `[target]` 가드 → 그 가드를 받는 `Source/` 폴더(가장 긴 접두어가 이긴다). 키트 · 에디터 확장 · 게임 · 개발 기능은 적지 않는다 — 매니페스트 종류의 가드와
#   모듈별 가드(`module/<이름>`, `_dependencies` 전이 폐쇄 밖 모듈의 헤더)를 받는다. `none` 은 막는 것이 없는 폴더다.
# - `serverbuild` · `clientbuild` 는 그 대상 구성이 짓는 파일(그 가드가 막는 자리와 `[notBuilt]` 밖이고, 모듈이면 `_targets` 에 그 대상이 있는 파일)에 더한다.
# ------------------------------------------------------------------------------
TARGET_LAYERS_FILE = "Config/Build/Layers/TargetLayers.toml"
TARGET_FOLDER_FILE = "Config/Build/TargetFolders.json"
MODULE_TYPES = {"Kit", "EditorExtension", "Game", "DevFeature"}   # 모듈별 가드를 받는 종류
CONFIG_GUARD_TARGET = {"serverbuild": "Server", "clientbuild": "Client"}   # 구성 가드 → 매니페스트 `_targets` 낱말
NO_GUARD_NAME = "none"
MODULE_GUARD_GROUP = "module"
TEST_FRAMEWORK_ROOT = "Test/Framework/"   # 개발 구성의 Core 가 함께 짓는 테스트 틀(Source/Core/CMakeLists.txt)
TEST_FRAMEWORK_FOLDER = "Core"
PCH_ENTRY = "pch.h"   # `sw_add_pch_entry_folder` 가 타깃의 `Engine/pch.h` 나 `Core/pch.h` 로 넘긴다
ENGINE_PCH = "Engine/pch.h"
INTERFACE_FOLDER = "Interface"   # 서버가 보는 창구 폴더(FolderLayout 4 절)
CORE_PCH = "Core/pch.h"
GENERATED_INLINE_SUFFIX = ".cpp.gen.inl"   # .cpp 의 REFLECT 가 끝에서 include 하는 생성 파일 — 저장소에 없어 그 파일이 include 하는 헤더로 바꿔 읽는다
GENERATED_INLINE_TYPE_INCLUDE = "Engine/World/Object/GeneratedCodeIncludes.h"   # ReflectionParser `CodeGenerator` 가 쓰는 줄
GENERATED_INLINE_ENUM_INCLUDE = "Foundation/Reflection/TypeDesc.h"
REFLECTED_TYPE = re.compile(r"\bREFLECT\s*\(")


def read_guard_rules(table: dict, rule_file: Path, target_folder_file: Path) -> dict[str, list[str]]:
    """`[guard]` 가드 이름 → 막는 접두어. 서버 가드에는 서버가 짓지 않는 엔진 폴더(CMake 가 소스를 빼는 표의 칸)를 더한다. 가드와 빼기가 따로 적은 목록을 읽어 어긋나면 서버가 짓지 않는 헤더를 읽어 링크에서야 드러났다."""
    rule_map: dict[str, list[str]] = dict(require_value(table, "guard", dict, rule_file))
    server_prefixes = require_value(rule_map, "serverbuild", list, rule_file)
    require_value(rule_map, "clientbuild", list, rule_file)
    engine_folder_map = require_value(require_table(target_folder_file), "_serverExcludedEngineFolders", dict, target_folder_file)
    if not engine_folder_map or not all(prefix.startswith(SOURCE_ROOT + "Engine/") and prefix.endswith("/") for prefix in engine_folder_map):
        raise ConfigError(target_folder_file, "_serverExcludedEngineFolders 는 비지 않은 `Source/Engine/<폴더>/` 목록이어야 한다")
    rule_map["serverbuild"] = [*server_prefixes, *(prefix[len(SOURCE_ROOT):-1] for prefix in engine_folder_map)]
    return rule_map


def _is_under_prefix(header: str, prefix: str) -> bool:
    """@p header 가 @p prefix 폴더 안이거나 @p prefix 그 파일이면 참이다(`[guard]` 줄은 폴더도, 헤더 한 장도 된다)."""
    return header == prefix or header.startswith(prefix + "/")


def is_blocked_by(header: str, guard_name: str, prefix: str) -> bool:
    """가드 @p guard_name 의 접두어 @p prefix 가 @p header 를 막는가. 서버가 짓지 않는 엔진 폴더의 `Interface/` 는 서버도 짓는다(CMake `ExcludedSources.cmake` 와 같은 판정)."""
    if guard_name == "serverbuild" and prefix.startswith("Engine/") and header.startswith(f"{prefix}/{INTERFACE_FOLDER}/"):
        return False
    return _is_under_prefix(header, prefix)


def _is_under_folder_name(header: str, folder_name_set: set[str]) -> bool:
    """@p header 의 폴더 마디 중 하나가 @p folder_name_set 에 있으면 참이다(파일 이름은 보지 않는다)."""
    return any(segment in folder_name_set for segment in header.split("/")[:-1])


def extract_manifest(path: str, text: str) -> list | None:
    """린트 색인에 둘 매니페스트 사실 `[이름, 종류, 의존 이름들, 대상들, 게임 의존인가]`. 깨진 매니페스트는 None — 읽기 오류는 configure 가 멈춘다.
    커밋 훅은 스테이지 밖 파일을 열지 못해 `read_module_manifests` 대신 색인(`repo_index`)의 요약으로 읽는다."""
    try:
        data = json.loads(text)
        return [data["_name"], data["_type"], [entry["_name"] for entry in data.get("_dependencies", [])], data.get("_targets", []), data.get(GAME_DEPENDENCY_KEY, True)]
    except (ValueError, KeyError, TypeError):
        return None


def make_manifest(path: str, name: str, category: str, dependency_list: Sequence[str], targets: Sequence[str] = (), game_dependency: bool = True) -> ModuleManifest:
    """include 경계가 쓰는 칸(이름 · 종류 · 폴더 · 의존 · 대상 · 게임 의존)만 채운 매니페스트 — 형식 검사 · 기본값은 configure(`read_module_manifests`)의 몫이다.
    목록으로 모은 뒤 `add_game_kit_dependencies` 를 지나야 게임 모듈이 키트를 본다."""
    return ModuleManifest(Path(path), name, category, Path(path).parent.relative_to(SOURCE_ROOT.rstrip("/")).as_posix(), "", (), (), tuple(targets), True,
                          tuple(dependency_list), (), (), game_dependency=game_dependency)


def _get_guard_name(module: ModuleManifest) -> str:
    """모듈별 가드 이름 — 게임은 이름이 모두 SWGame 이라 `Game/Samples/<폴더>` 의 폴더 이름으로 가른다."""
    return f"SWGame_{module.folder.rsplit('/', 1)[-1]}" if module.category == "Game" else module.name


def _compute_closure(module: ModuleManifest, by_name_map: dict[str, ModuleManifest]) -> set[str]:
    """@p module 이 볼 수 있는 모듈 폴더 — 자기와 `_dependencies` 의 전이 폐쇄. 없는 모듈은 매니페스트 해석(`resolve-modules`)이 멈추므로 여기서는 건너뛴다."""
    name_set = collect_dependency_closure(module.dependency_list, by_name_map, include_kit_pairs=False)
    return {module.folder} | {by_name_map[name].folder for name in name_set if name in by_name_map}


def collect_header_owners(header_list: Sequence[str], modules: list[ModuleManifest]) -> dict[str, str]:
    """헤더 → 그것을 가진 모듈별 가드 대상 모듈의 폴더. 그런 모듈 밖 헤더는 없다."""
    folder_list = sorted((module.folder for module in modules if module.category in MODULE_TYPES), key=len, reverse=True)
    return {header: owner for header in header_list if (owner := _find_owner(header, folder_list)) is not None}


def _collect_module_closures(modules: list[ModuleManifest]) -> dict[str, set[str]]:
    """모듈별 가드 이름(`module/<이름>`) → 그 모듈이 보는 모듈 폴더."""
    by_name_map = {module.name: module for module in modules if module.category != "Game"}
    return {f"{MODULE_GUARD_GROUP}/{_get_guard_name(module)}": _compute_closure(module, by_name_map) for module in modules if module.category in MODULE_TYPES}


def collect_guards(source_files: Sequence[str], rule_map: dict[str, list[str]], allow_map: dict[str, list[str]], folder_map: dict[str, list[str]],
                   modules: list[ModuleManifest], rule_file: Path) -> dict[str, list[str]]:
    """가드 이름 → 막는 헤더. @p source_files 은 `Source/` 아래 저장소 파일(`Source/` 기준)이다. 없는 폴더 · 헤더를 적은 낡은 줄은 멈춘다(옮긴 파일의 줄이 남아 아무것도 막지 않는 꼴)."""
    file_set = set(source_files)
    existing_set = file_set | collect_folders(file_set)
    header_list = sorted(path for path in file_set if path.endswith(CPP_HEADER_SUFFIXES))
    stale_list = [prefix for prefixes in rule_map.values() for prefix in prefixes if prefix not in existing_set]
    if stale_list:
        raise ConfigError(rule_file, f"폴더가 없는 가드 줄: {', '.join(sorted(set(stale_list)))} — 표에서 지우세요")
    unknown_allows = [guard_name for guard_name in allow_map if guard_name not in rule_map]
    if unknown_allows:
        raise ConfigError(rule_file, f"[allow] 에 [guard] 에 없는 가드: {', '.join(sorted(unknown_allows))}")
    missing_allows = [header for allowed_list in allow_map.values() for header in allowed_list if header not in file_set]
    if missing_allows:
        raise ConfigError(rule_file, f"[allow] 의 헤더가 없다: {', '.join(sorted(set(missing_allows)))} — 표를 고치세요")
    unknown_folder_guards = [guard_name for guard_name in folder_map if guard_name not in rule_map]
    if unknown_folder_guards:
        raise ConfigError(rule_file, f"[guardFolder] 에 [guard] 에 없는 가드: {', '.join(sorted(unknown_folder_guards))}")
    present_folder_set = {segment for header in header_list for segment in header.split("/")[:-1]}
    stale_folders = [name for name_list in folder_map.values() for name in name_list if name not in present_folder_set]
    if stale_folders:
        raise ConfigError(rule_file, f"[guardFolder] 의 폴더 이름을 가진 헤더가 없다: {', '.join(sorted(set(stale_folders)))} — 표에서 지우세요")
    guard_map: dict[str, list[str]] = {}
    for guard_name, prefixes in rule_map.items():
        allowed_set = set(allow_map.get(guard_name, []))
        folder_name_set = set(folder_map.get(guard_name, []))
        guard_map[guard_name] = [header for header in header_list
                                 if (any(is_blocked_by(header, guard_name, prefix) for prefix in prefixes) or _is_under_folder_name(header, folder_name_set)) and header not in allowed_set]
    owner_map = collect_header_owners(header_list, modules)
    for guard_name, visible_set in _collect_module_closures(modules).items():
        guard_map[guard_name] = sorted(header for header, owner in owner_map.items() if owner not in visible_set)
    return guard_map


def collect_dev_allow_headers(rule_map: dict[str, list[str]], dev_allow_map: dict[str, list[str]], guard_map: dict[str, list[str]], rule_file: Path) -> dict[str, list[str]]:
    """가드 이름 → `Dev/` · 테스트 파일에 여는 헤더(`[devAllow]` 접두어 아래 막힌 헤더). 가드가 막지 않는 접두어는 낡은 줄이라 멈춘다."""
    stale_list = [f"{guard_name}: {prefix}" for guard_name, prefixes in dev_allow_map.items() for prefix in prefixes if prefix not in rule_map.get(guard_name, [])]
    if stale_list:
        raise ConfigError(rule_file, f"[devAllow] 에 가드가 막지 않는 접두어: {', '.join(sorted(stale_list))} — 표에서 지우세요")
    return {guard_name: [header for header in guard_map[guard_name] if any(_is_under_prefix(header, prefix) for prefix in prefixes)]
            for guard_name, prefixes in sorted(dev_allow_map.items())}


@dataclass(frozen=True)
class TargetRules:
    """표와 매니페스트를 읽은 값 — 파일마다 받는 가드와 막는 헤더를 낸다(`find_denied`)."""
    rule_map: dict[str, list[str]]                     # 가드 이름 → 막는 접두어(표 그대로)
    folder_map: dict[str, list[str]]                   # 가드 이름 → 막는 폴더 이름
    not_built_map: dict[str, list[str]]                # 구성 가드 → 그 구성이 타깃째 짓지 않는 폴더
    guard_map: dict[str, set[str]]                     # 가드 이름 → 막는 헤더(`Source/` 기준)
    dev_allow_map: dict[str, set[str]]                 # 가드 이름 → `Dev/` · 테스트 파일에 여는 헤더
    target_folders: list[tuple[str, str]]          # (`Source/` 폴더, 가드 이름), 긴 폴더부터
    modules: list[ModuleManifest]                  # 폴더 긴 것부터
    union_map: dict[tuple[tuple[str, ...], bool], frozenset[str]] = field(default_factory=dict)   # (가드 이름, 개발 파일) → 막는 헤더

    def find_denied(self, path: str) -> tuple[tuple[str, ...], frozenset[str]] | None:
        """저장소 기준 @p path 의 (가드 이름, 막는 헤더). 모듈 밖이고 `[target]` 에도 없으면 None."""
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        if path.startswith(TEST_FRAMEWORK_ROOT):
            relative = f"{TEST_FRAMEWORK_FOLDER}/{path.removeprefix(TEST_FRAMEWORK_ROOT)}"
        module = next((module for module in self.modules if relative.startswith(module.folder + "/")), None)
        if module is not None and module.category in MODULE_TYPES:
            guards = [module.category.lower(), f"{MODULE_GUARD_GROUP}/{_get_guard_name(module)}"]
        else:
            guard_name = next((guard for folder, guard in self.target_folders if relative.startswith(folder + "/")), None)
            if guard_name is None:
                return None
            if guard_name == NO_GUARD_NAME:
                return (), set()
            guards = [guard_name]
        b_dev_file = is_test_path(path) or "Dev" in path.split("/")[:-1]
        for config_guard, target in CONFIG_GUARD_TARGET.items():   # 그 구성이 짓는 파일만 구성 가드를 받는다
            if config_guard == "clientbuild" and b_dev_file:
                continue   # 클라이언트 구성은 배포뿐이라 테스트 · `Dev/` 를 짓지 않는다
            b_excluded = (any(is_blocked_by(relative, config_guard, prefix) for prefix in (*self.rule_map[config_guard], *self.not_built_map[config_guard]))
                          or _is_under_folder_name(relative, set(self.folder_map.get(config_guard, []))))
            if not b_excluded and (module is None or target in module.targets):
                guards.append(config_guard)
        key = (tuple(guards), b_dev_file)
        if key not in self.union_map:   # 같은 타깃의 파일 수천 개가 같은 합집합을 쓴다
            denied_set: set[str] = set().union(*(self.guard_map[guard] for guard in guards))
            if key[1]:
                denied_set -= set().union(*(self.dev_allow_map.get(guard, set()) for guard in guards))
            self.union_map[key] = frozenset(denied_set)
        return key[0], self.union_map[key]


def read_target_rules(project_root: Path, file_list: Sequence[str], modules: list[ModuleManifest] | None = None) -> TargetRules:
    """@p file_list 은 저장소 파일(저장소 기준)이다. 디스크를 걷지 않아 판정이 목록의 지문(`repo_index.get_repo_digest`)으로 정해진다. @p modules 이 없으면 매니페스트를 디스크에서 읽는다."""
    rule_file = project_root / TARGET_LAYERS_FILE
    table = require_config(rule_file)
    rule_map = read_guard_rules(table, rule_file, project_root / TARGET_FOLDER_FILE)
    folder_map = require_value(table, "guardFolder", dict, rule_file)
    if modules is None:
        modules = read_module_manifests(project_root / "Source")
    source_files = [path[len(SOURCE_ROOT):] for path in file_list if path.startswith(SOURCE_ROOT)]
    folder_set = collect_folders(source_files)
    guard_map = collect_guards(source_files, rule_map, require_value(table, "allow", dict, rule_file), folder_map, modules, rule_file)
    dev_allow_map = collect_dev_allow_headers(rule_map, require_value(table, "devAllow", dict, rule_file), guard_map, rule_file)
    target_map = require_value(table, "target", dict, rule_file)
    not_built_map = require_value(table, "notBuilt", dict, rule_file)
    for config_guard in CONFIG_GUARD_TARGET:
        require_value(not_built_map, config_guard, list, rule_file)
    unknown_list = [guard for guard in target_map if guard != NO_GUARD_NAME and guard not in rule_map]
    stale_list = [folder for folder_list in (*target_map.values(), *not_built_map.values()) for folder in folder_list if folder not in folder_set]
    if unknown_list or stale_list:
        raise ConfigError(rule_file, f"[target] 에 [guard] 에 없는 가드({', '.join(unknown_list)}), [target] · [notBuilt] 에 없는 폴더({', '.join(stale_list)})")
    target_folders = sorted(((folder, guard) for guard, folder_list in target_map.items() for folder in folder_list), key=lambda pair: len(pair[0]), reverse=True)
    return TargetRules(rule_map, folder_map, not_built_map, {name: set(headers) for name, headers in guard_map.items()}, {name: set(headers) for name, headers in dev_allow_map.items()},
                            target_folders, sorted(modules, key=lambda module: len(module.folder), reverse=True))


def extract_includes(text: str) -> list[str]:
    """C++ 글의 include 글. 생성 파일(`.cpp.gen.inl`)은 저장소에 없어 그 파일이 include 하는 헤더로 바꾼다 — `REFLECT` 타입이 있는 .cpp 는 엔진 헤더,
    열거만 있으면 Foundation 의 선언 헤더다(ReflectionParser `CodeGenerator::makeInlineText`)."""
    include_list = [quoted or angled for quoted, angled, _ in ANY_INCLUDE_PATTERN.findall(text) if quoted or angled]   # 꺾쇠로 쓴 저장소 헤더도 같은 경계를 받는다
    if not any(include.endswith(GENERATED_INLINE_SUFFIX) for include in include_list):
        return include_list
    generated = GENERATED_INLINE_TYPE_INCLUDE if REFLECTED_TYPE.search(strip_code(text)) else GENERATED_INLINE_ENUM_INCLUDE
    return [generated if include.endswith(GENERATED_INLINE_SUFFIX) else include for include in include_list]


def _resolve_include(path: str, include: str, denied_set: set[str], file_set: set[str]) -> str | None:
    """저장소 기준 @p path 의 `#include "include"` 가 가리키는 저장소 파일. 저장소에 없는 ImGui 계열 헤더는 잎 노드, 그 밖(생성 헤더 · 바깥 헤더)은 None."""
    if include.endswith(GENERATED_INLINE_SUFFIX):   # 글을 읽지 않고 include 글만 준 호출자(테스트)는 타입이 있는 쪽으로 본다
        include = GENERATED_INLINE_TYPE_INCLUDE
    if include == PCH_ENTRY:
        return SOURCE_ROOT + (CORE_PCH if ENGINE_PCH in denied_set else ENGINE_PCH)
    for candidate in (SOURCE_ROOT + include, "Test/" + include, path.rsplit("/", 1)[0] + "/" + include):
        if candidate in file_set:
            return candidate
    return IMGUI_HEADER_NODE if IMGUI_INCLUDE.search(include) else None


def _compute_reach_masks(edge_map: Mapping[str, Sequence[str]], bit_map: Mapping[str, int]) -> dict[str, int]:
    """파일 → include 를 따라 닿는 파일의 비트 마스크. include 가드가 끊는 상호 include 는 강한 연결 요소로 묶는다(Tarjan)."""
    mask_map: dict[str, int] = {}
    order_map: dict[str, int] = {}
    low_map: dict[str, int] = {}
    stacks: list[str] = []
    on_stack_set: set[str] = set()
    for root in edge_map:
        if root in order_map:
            continue
        work_list: list = []
        pending: str | None = root
        while pending is not None or work_list:
            if pending is not None:
                order_map[pending] = low_map[pending] = len(order_map)
                stacks.append(pending)
                on_stack_set.add(pending)
                work_list.append((pending, iter(edge_map.get(pending, ()))))
                pending = None
            node, iterator = work_list[-1]
            child = next(iterator, None)
            if child is not None:
                if child not in order_map:
                    pending = child
                elif child in on_stack_set:
                    low_map[node] = min(low_map[node], order_map[child])
                continue
            work_list.pop()
            if work_list:
                parent = work_list[-1][0]
                low_map[parent] = min(low_map[parent], low_map[node])
            if low_map[node] != order_map[node]:
                continue
            members = []
            while not members or members[-1] != node:
                members.append(stacks.pop())
                on_stack_set.discard(members[-1])
            mask = 0
            for member in members:
                for target in edge_map.get(member, ()):
                    mask |= (1 << bit_map[target]) | mask_map.get(target, 0)
            for member in members:
                mask_map[member] = mask
    return mask_map


def _find_route(start: str, edge_map: Mapping[str, Sequence[str]], denied_path_set: set[str]) -> list[str]:
    """@p start 에서 막힌 파일까지의 가장 짧은 include 사슬(막힌 파일에 닿는 것을 아는 자리에서 부른다)."""
    parent_map: dict[str, str] = {start: ""}
    queues = [start]
    for node in queues:
        for child in edge_map.get(node, ()):
            if child in denied_path_set:
                route = [child, node]
                while parent_map[route[-1]]:
                    route.append(parent_map[route[-1]])
                return route[::-1]
            if child not in parent_map:
                parent_map[child] = node
                queues.append(child)
    raise ValueError(f"{start} 는 막힌 파일에 닿지 않는다")


def find_target_problems(include_map: Mapping[str, Sequence[str]], rules: TargetRules, layers: LayerBoundaryRules | None = None) -> list[str]:
    """@p include_map(저장소 기준 C++ 파일 → include 글)에서 막힌 헤더에 닿는 파일. 같은 마지막 include 줄에 걸린 파일은 한 줄로 모은다(가장 짧은 사슬 하나와 파일 수).
    @p layers 를 주면 층 · 폴더 · 에디터 View 가드(`layer_rules`)도 같은 그래프로 본다."""
    file_set = set(include_map) | {SOURCE_ROOT + header for headers in rules.guard_map.values() for header in headers}
    if layers:
        file_set = file_set.union(*layers.guard_map.values())
    problem_list: list[str] = []
    denied_map: dict[str, tuple[tuple[str, ...], frozenset[str]]] = {}
    layer_name_map: dict[str, tuple[str, ...]] = {}
    for path in sorted(include_map):
        b_shared_header = path.startswith(TEST_FRAMEWORK_ROOT) and path.endswith(CPP_HEADER_SUFFIXES)   # 테스트 틀 헤더는 include 하는 TU 의 타깃이 판정한다
        if path.startswith(CODE_ROOTS) and not b_shared_header:   # CODE_ROOTS 는 모듈 타깃이 짓는 자리이기도 하다
            denied = rules.find_denied(path)
            if denied is None:
                problem_list.append(f"{path}: {TARGET_LAYERS_FILE} 의 [target] 에 없는 폴더다 — 받을 가드를 적는다(막는 것이 없으면 {NO_GUARD_NAME})")
            elif denied[1]:
                denied_map[path] = denied
            layer_names = layers.find_guards(path) if layers else ()
            if layer_names:
                layer_name_map[path] = layer_names
    edge_map = {path: [target for include in include_list
                       if not (include == PCH_ENTRY and layers and layers.has_layer_pch(path))
                       and (target := _resolve_include(path, include, denied_map.get(path, ((), set()))[1], file_set)) is not None]
                for path, include_list in include_map.items()}
    bit_map = {path: index for index, path in enumerate(sorted(file_set | {target for targets in edge_map.values() for target in targets}))}
    mask_map = _compute_reach_masks(edge_map, bit_map)
    denied_mask_map: dict[tuple[frozenset[str], tuple[str, ...]], tuple[set[str], int]] = {}   # (타깃이 막는 헤더, 층 가드) → (막는 파일, 마스크)
    hit_map: dict[tuple[str, str], list[tuple[list[str], tuple[str, ...], tuple[str, ...]]]] = {}
    for path in sorted(denied_map.keys() | layer_name_map.keys()):
        guards, denied_set = denied_map.get(path, ((), frozenset()))
        layer_names = layer_name_map.get(path, ())
        key = (denied_set, layer_names)
        if key not in denied_mask_map:
            path_set = {SOURCE_ROOT + header for header in denied_set}.union(*(layers.guard_map[name] for name in layer_names))
            denied_mask_map[key] = (path_set, sum(1 << bit_map[target] for target in path_set if target in bit_map))
        path_set, mask = denied_mask_map[key]
        if not mask_map.get(path, 0) & mask:
            continue
        route = _find_route(path, edge_map, path_set)
        hit_map.setdefault((route[-2], route[-1]), []).append((route, guards, layer_names))
    for (_, header), hits in sorted(hit_map.items()):
        route, guards, layer_names = min(hits, key=lambda hit: (len(hit[0]), hit[0][0]))
        causes = ([guard for guard in guards if header.removeprefix(SOURCE_ROOT) in rules.guard_map[guard]]
                      + [name for name in layer_names if header in layers.guard_map[name]])
        more = f" (같은 include 줄에 걸린 파일 {len(hits)} 개)" if len(hits) > 1 else ""
        problem_list.append(f"{route[0]}: 가드 {' · '.join(causes)} 가 막는 `{header}` 에 닿는다{more} — {' -> '.join(route)}. 필요한 것을 아래로 내리거나 의존을 뒤집는다"
                            f"(층 · View 가드는 Config/Build/Layers/<모듈>Layers.toml, 타깃 가드는 {TARGET_LAYERS_FILE}, 모듈 가드는 _dependencies)")
    return problem_list
