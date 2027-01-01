"""
Scripts/common/layer_rules.py

include 가 넘지 못하는 경계 — 층 표와 격자, 층 · 폴더 · 에디터 View 경계, 타깃 경계.
"""

from __future__ import annotations

import bisect
import json
import re
from collections.abc import Container, Iterable, Mapping, Sequence
from dataclasses import dataclass, field
from functools import cached_property
from pathlib import Path

from common.command_output import Problem
from common.config_file import ConfigError, require_config, require_table, require_value
from common.cpp_text import strip_code
from common.include_graph import ANY_INCLUDE_PATTERN
from common.module_manifest import GAME_DEPENDENCY_KEY, ModuleManifest, collect_dependency_closure, fill_kit_manifest, read_module_manifests
from common.project_constants import CPP_HEADER_SUFFIXES, DEV_FOLDERS_FILE
from common.project_paths import CODE_ROOTS, DEV_FOLDER, EDITOR_FOLDER, SOURCE_FOLDER, SOURCE_ROOT, TEST_FRAMEWORK_ROOT, TEST_ROOT, collect_folders, get_project_root, is_test_path, to_source_form


# ------------------------------------------------------------------------------
# 층 표(`Config/Build/Layers/<모듈>Layers.toml`) 읽기와 "이 파일은 몇 층인가" 판정 — CMake 목록 생성기(`generators/cmake_tables.py` 의 에디터 층 · 모듈 층)와
# 린트(`layers`)가 함께 쓴다. 규칙이 한 곳이라 CMake 부분 나누기와 린트 판정이 어긋나지 않는다
# (언리얼 UBT 가 `ModuleRules` 한 모델로 검사와 생성을 함께 내는 자리).
#
# - Engine · GameFramework(`Runtime`) · Core: 키는 모듈 폴더 아래 경로 접두어(폴더 또는 파일)이고 가장 긴 키가 이긴다.
# - Foundation: 키는 Engine 과 같다. CMake 는 부분 하나로 지어 층 목록을 받지 않고(생성기는 표의 빠진 파일 · 낡은 줄만 본다), 단위 테스트는 그 한 부분이 지어 층이 없다.
# - Core: 폴더 층으로 include 를 막지 않는다(파일 순환만 린트 `layers` 가 막는다). `[layer]` · `[sublayer]` 는 CMake 가 층 부분과 층별 pch 를 가르는 데만 쓴다 — 생성기가 `find_core_layer` 로 `CoreLayers.cmake` 를 쓰고,
#   `Source/Core` 바로 아래 .cpp 는 맨 위 층이다.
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
MODULE_ROOT_FOLDER = {"Core": "Core", "Foundation": "Foundation", "Engine": "Engine", "GameFramework": "Game/Framework/Runtime", "Editor": "Editor"}
#: 키가 모듈 폴더 기준 경로인 절. 다른 절의 경로는 `Source/` 기준이다(Engine `[folderGuard]` 의 값, Editor `[prelude]` · `[panelViewAllowed]` 의 키).
MODULE_RELATIVE_SECTIONS = {"Core": ("layer", "sublayer"), "Foundation": ("layer",), "Engine": ("layer", "folderGuard"), "GameFramework": ("layer", "folderGuard"),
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


def find_layer_key(map_layer: dict[str, int], relative: str) -> str | None:
    """모듈 폴더 기준 경로 @p relative 를 덮는 가장 긴 키(폴더 또는 파일). 없으면 None."""
    best: str | None = None
    for key in map_layer:
        if (relative == key or relative.startswith(key + "/")) and (best is None or len(key) > len(best)):
            best = key
    return best


def find_layer(map_layer: dict[str, int], relative: str) -> int | None:
    key = find_layer_key(map_layer, relative)
    return map_layer[key] if key is not None else None


def read_core_layer_map(data: dict) -> dict[str, int]:
    """CoreLayers.toml 의 `[layer]` 와 `[sublayer]` 를 한 표로 — 키가 겹치면 멈춘다."""
    map_layer: dict[str, int] = dict(data["layer"])
    for key, layer in data["sublayer"].items():
        if key in map_layer:
            raise ConfigError(get_layer_table_path("Core"), f"'{key}' 가 [layer] 와 [sublayer] 에 함께 있다")
        map_layer[key] = layer
    return map_layer


def find_core_layer(map_layer: dict[str, int], relative: str, is_source: bool) -> int | None:
    """`Source/Core` 기준 경로의 층. @p is_source 는 컴파일되는 .cpp · .c(또는 include 하는 쪽)인지다. 표에 없으면 None."""
    top_layer = max(map_layer.values())
    if "/" not in relative:
        return top_layer if is_source else None
    return find_layer(map_layer, relative)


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
FOLDER_SECTIONS = (("_devFolderAllowed", DEV_FOLDER), ("_editorFolderAllowed", EDITOR_FOLDER))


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
    _list_height: tuple[str, ...]
    _list_type: tuple[str, ...]
    _map_cell: dict[str, tuple[int, int]]   # `Source/` 기준 접두 → (높이, 종류)
    _list_folder: tuple[FolderType, ...]

    def find_cell(self, relative: str) -> tuple[int, int] | None:
        """`Source/` 기준 경로의 칸. 표에 없으면 None."""
        key = find_layer_key(self._map_cell, relative)
        if key is None:
            return None
        height, category = self._map_cell[key]
        return height, max([category, *(folder._category for folder in self._list_folder if folder.matches(relative))])

    def collect_upper_prefixes(self, list_folder: Sequence[str]) -> list[str]:
        """@p list_folder(`Source/` 기준 폴더)가 함께 볼 수 없는 위 칸의 `[cell]` 접두 — 폴더 가운데 가장 낮은 높이 · 종류보다 높거나 위 종류다."""
        list_cell = [cell for folder in list_folder if (cell := self.find_cell(folder + "/x.h")) is not None]
        if not list_cell:
            return []
        height, category = (min(axis) for axis in zip(*list_cell))
        # shortcut: 접두로 막으므로 위 칸 접두 안에 더 낮은 칸을 두는 표는 더 막는다. 그런 `[cell]` 줄이 생기면 헤더마다 칸을 본다
        return [key for key, cell in self._map_cell.items() if cell[0] > height or cell[1] > category]

    def describe(self, cell: tuple[int, int]) -> str:
        return f"{self._list_height[cell[0]]}.{self._list_type[cell[1]]}"


def make_grid(table: Mapping, dev_folders: Mapping, path: Path) -> LayerGrid:
    """격자 표와 개발 폴더 표로 격자를 짓는다. 높이 · 종류 이름이 차례 목록에 없으면 멈춘다."""
    list_height = tuple(require_value(table, "heights", list, path))
    list_type = tuple(require_value(table, "types", list, path))

    def find_index(names: tuple[str, ...], name: object, key: str) -> int:
        if name not in names:
            raise ConfigError(path, f"[cell] '{key}' 의 '{name}' 이 {names} 에 없다")
        return names.index(name)

    map_cell: dict[str, tuple[int, int]] = {}
    for key, value in require_value(table, "cell", dict, path).items():
        if not isinstance(value, list) or len(value) != 2:
            raise ConfigError(path, f"[cell] '{key}' 는 [높이, 종류] 여야 한다")
        map_cell[key] = (find_index(list_height, value[0], key), find_index(list_type, value[1], key))
    list_folder = tuple(FolderType(value[len(SOURCE_ROOT):], folder, find_index(list_type, folder, section), value.endswith(f"/{folder}/"))
                        for section, folder in FOLDER_SECTIONS for value in dev_folders.get(section, {}))
    return LayerGrid(list_height, list_type, map_cell, list_folder)


def read_layer_grid(project_root: Path) -> LayerGrid:
    path = project_root / GRID_FILE
    return make_grid(require_config(path), require_config(project_root / DEV_FOLDERS_FILE), path)


def find_runtime_dev_roots(grid: LayerGrid, dev_folders: Mapping) -> list[Problem]:
    """개발 전용 모듈 뿌리(`_devModuleRoots`)인데 격자가 Runtime 칸으로 읽는 곳 — 두 표가 엇갈리면 배포 분류가 둘이 된다."""
    return [Problem(f"`{root}` 는 {DEV_FOLDERS_FILE} 의 개발 전용 모듈인데 격자는 Runtime 칸이다 — [cell] 에 Dev · Editor 종류로 적는다", GRID_FILE)
            for root in dev_folders.get("_devModuleRoots", {}) if (cell := grid.find_cell(root[len(SOURCE_ROOT):] + "x.h")) is not None and cell[1] == 0]


# ------------------------------------------------------------------------------
# 층 · 폴더 · 에디터 View 경계 — 파일마다 include 하면 안 되는 헤더를 층 표(`Config/Build/Layers/{Foundation,Engine,GameFramework,Editor}Layers.toml`)로 낸다.
# 린트 `layers` 의 `targets` 갈래가 타깃 가드(`layer_rules`)와 합쳐 include 그래프를 끝까지 따라간다(헤더를 거친 include 도 닿으면 진다).
#
# - 층: 층 N 의 파일은 같은 모듈의 N 보다 위 층 헤더를 보지 못한다. 에디터 `[prelude]` 잎 헤더는 어느 층에서나 본다. 단위 테스트 짝(`Test/Unit/<모듈 경로>`)은 모듈의 층을 따른다(Foundation 테스트는 층이 없다). Core 는 층 가드가 없다.
# - `[folderGuard]`: 폴더의 .cpp 가 적힌 헤더를 보지 못한다(같은 층 안에서 물리가 OS 시계를 읽는 것을 막는다).
# - 에디터 Model(모델 층 · `Model` 폴더의 .cpp): View 헤더(`Model` 밖, `[modelViewExempt]` · `[modelLayer]` 아닌 층)를 보지 못한다. 확장 모듈의 Model 은 자기 모듈의 `Model` 밖 헤더도. 바깥 ImGui 계열 헤더(`IMGUI_HEADER_NODE`)도 보지 못한다.
# - 에디터 View(뷰 층의 `Model` 밖 .cpp): `[panelViewGuard]` 에 맞는 모델 · 씬 헤더를 보지 못한다. `[panelViewExempt]` · `[extensionViewExempt]` 와 테스트는 빠진다.
# - 헤더의 내부 가드: `#if !defined( SW_..._INTERNAL ) && …` 바로 아래가 `#error` 인 헤더는 그 매크로가 있는 번역 단위만 읽는다. 매크로는 그 파일의 `#define` 이거나
#   위 폴더 `CMakeLists.txt` 의 컴파일 정의다(단위 테스트는 짝 모듈 타깃이 지어 `Source/` 짝 폴더의 정의를 받는다). 목록은 따로 두지 않는다(`extract_internal_access`).
#   shortcut: 정의는 폴더 단위로 읽는다 — 한 CMakeLists 의 타깃들이 서로 다른 내부 매크로를 받게 되면 타깃의 소스 목록까지 읽는다.
#
# 파일 목록은 호출자가 준다(린트는 git 목록, 커밋 훅에서는 스테이지 기준).
# ------------------------------------------------------------------------------
COMPILED_SUFFIXES = (".cpp", ".c")
#: 단위 테스트가 층 부분으로 나뉘지 않는 모듈 — 하나뿐인 부분이 테스트를 모두 짓는다. 위 층 픽스처(루프백 클러스터)를 아래 폴더의 테스트도 쓴다.
SINGLE_PART_TEST_MODULES = ("Foundation",)
FOLDER_GUARD_SECTION = "folderGuard"
FOLDER_GUARD_MODULES = ("Engine", "GameFramework")
EDITOR_MODEL_VIEW = "EditorLayers.modelView"
EDITOR_PANEL_VIEW = "EditorLayers.panelView"
MODEL_FOLDER = "Model"
# ImGui 계열(imgui · implot · ImGuizmo · 노드 편집기)은 저장소 밖 헤더라 include 그래프에 잎 노드 하나로 세운다. vcpkg 는 모든 패키지 헤더를 한 include 자리에 두므로
# 링크만으로는 Model 이 imgui.h 를 보는 것을 막지 못한다.
IMGUI_HEADER_NODE = "<ImGui>"
IMGUI_INCLUDE = re.compile(r"(?:^|/)(?:imgui|implot|imguizmo|imnodes|imconfig|imstb)[^/]*$", re.IGNORECASE)
CMAKE_LISTS = "CMakeLists.txt"
INTERNAL_MACRO = r"SW_\w+_INTERNAL"
INTERNAL_GUARD = re.compile(rf"^[ \t]*#[ \t]*if(ndef[ \t]+{INTERNAL_MACRO}|(?:[ \t]*(?:&&[ \t]*)?![ \t]*defined[ \t]*\([ \t]*{INTERNAL_MACRO}[ \t]*\))+)[ \t]*\r?\n\s*#[ \t]*error\b", re.MULTILINE)
INTERNAL_DEFINE = re.compile(rf"^[ \t]*#[ \t]*define[ \t]+({INTERNAL_MACRO})\b", re.MULTILINE)


def extract_internal_access(path: str, text: str) -> list[list[str]] | None:
    """[@p path 의 내부 가드가 받는 매크로, @p path 가 주는 매크로] — 주는 쪽은 C++ 의 `#define`, `CMakeLists.txt` 의 컴파일 정의다. 둘 다 없으면 None."""
    if "_INTERNAL" not in text:
        return None
    if path.endswith(CMAKE_LISTS):
        guard = None
        list_granted = re.findall(rf"\b{INTERNAL_MACRO}\b", re.sub(r"#.*", "", text))
    else:
        guard = INTERNAL_GUARD.search(re.sub(r"\\\r?\n", " ", text))   # 줄 잇기(`\`)로 나눈 조건도 한 줄로 읽는다
        list_granted = INTERNAL_DEFINE.findall(text)
    list_allowed = re.findall(INTERNAL_MACRO, guard.group(1)) if guard else []
    return [sorted(set(list_allowed)), sorted(set(list_granted))] if list_allowed or list_granted else None


def _find_owner(path: str, set_folder: Container[str]) -> str | None:
    """@p path 를 안에 둔 @p set_folder 의 폴더 가운데 가장 깊은 것(`NetSimulation/Editor` 는 `NetSimulation` 안이지만 따로다).
    파일의 위 폴더를 아래부터 물어 폴더 수와 상관없다 — 파일마다 표 전체를 대조하면 파일 수 × 폴더 수다."""
    folder = path.rpartition("/")[0]
    while folder and folder not in set_folder:
        folder = folder.rpartition("/")[0]
    return folder or None


def is_view_header(header: str, set_view_layer: set[str], list_extension: Sequence[str]) -> bool:
    """@p header(`Source/` 기준)가 Model · ViewModel 이 보면 안 되는 View 헤더인가 — 가드 층이나 확장 모듈의 `Model` 밖 헤더."""
    if f"/{MODEL_FOLDER}/" in header:
        return False
    head = MODULE_ROOT_FOLDER["Editor"] + "/"
    if header.startswith(head):
        return get_editor_layer_name(header[len(head):]) in set_view_layer
    return any(header.startswith(extension + "/") for extension in list_extension)


def _is_panel_guarded(header: str, list_pattern: Sequence[str], list_default: Sequence[str], list_allowed_folder: Sequence[str]) -> bool:
    """@p header(`Source/` 기준)가 View 가 보면 안 되는 모델 · 씬 헤더인가 — `patterns` 에 맞거나, 기본 금지 폴더 안이면서 허용 폴더 밖."""
    if any(re.search(pattern, header) for pattern in list_pattern):
        return True
    return any(re.search(pattern, header) for pattern in list_default) and not header.startswith(tuple(list_allowed_folder))


@dataclass(frozen=True)
class LayerBoundaryRules:
    """표를 읽은 값. `map_guard` 는 가드 이름 → 막는 헤더(저장소 기준 경로)이고, 파일이 받는 가드 이름은 `find_guards` 가 낸다."""
    map_guard: dict[str, frozenset[str]]
    map_layer_guard: dict[str, list[tuple[int, str]]]   # 모듈 → (층, 가드 이름)
    map_table: dict[str, dict]                          # 모듈 이름 → 층 표
    list_extension: list[str]                           # 확장 모듈 폴더(`Source/` 기준)
    map_internal: dict[str, frozenset[str]]             # 내부 가드 이름 → 그 헤더를 읽어도 되는 매크로
    map_granted: dict[str, frozenset[str]]              # 파일(`#define`) · 폴더(`CMakeLists.txt`) → 주는 내부 매크로

    def _find_granted(self, path: str) -> set[str]:
        """저장소 기준 번역 단위 @p path 가 가진 내부 매크로 — 자기 `#define` 과 위 폴더마다의 CMake 정의."""
        set_macro = set(self.map_granted.get(path, ()))
        folder = to_source_form(path)
        while "/" in folder:
            folder = folder.rpartition("/")[0]
            set_macro |= self.map_granted.get(folder, frozenset())
        return set_macro

    def find_module_layer(self, path: str) -> tuple[str, str, int] | None:
        """(모듈, 모듈 폴더 아래 경로, 층). 층이 없는 파일(표 밖 모듈 · Core · Foundation 테스트)은 None."""
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        for module, root in MODULE_ROOT_FOLDER.items():
            if module == "Core" or not relative.startswith(root + "/"):
                continue
            inside = relative[len(root) + 1:]
            if module in SINGLE_PART_TEST_MODULES and is_test_path(path):
                layer = None
            elif module == "Editor":
                layer = self.map_table[module]["layer"].get(get_editor_layer_name(inside))
            else:
                layer = find_layer(self.map_table[module]["layer"], inside)
            return None if layer is None else (module, inside, layer)
        return None

    def find_guards(self, path: str) -> tuple[str, ...]:
        """저장소 기준 @p path 가 받는 가드 이름. 층 가드는 모든 C++ 파일이, 폴더 · View · Model · 내부 가드는 컴파일하는 파일만 받는다."""
        place = self.find_module_layer(path)
        list_name: list[str] = []
        if place is not None:
            module, inside, layer = place
            list_name += [name for upper, name in self.map_layer_guard.get(module, []) if upper > layer]
            if path.endswith(COMPILED_SUFFIXES):
                list_name += [f"{module}Layers.{FOLDER_GUARD_SECTION}:{folder}" for folder in self.map_table[module].get(FOLDER_GUARD_SECTION, {})
                              if inside.startswith(folder + "/")]
        if path.endswith(COMPILED_SUFFIXES):
            list_name += self._find_view_guards(path, place)
            set_macro = self._find_granted(path)
            list_name += [name for name, set_allowed in self.map_internal.items() if not set_allowed & set_macro]
        return tuple(sorted(list_name))

    def _find_view_guards(self, path: str, place: tuple[str, str, int] | None) -> list[str]:
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        table = self.map_table["Editor"]
        extension = _find_owner(relative, self.list_extension)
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


def read_layer_boundary_rules(project_root: Path, list_path: Sequence[str], list_extension: Sequence[str],
                              map_access: Mapping[str, Sequence[Sequence[str]]]) -> LayerBoundaryRules:
    """@p list_path 는 저장소의 C++ 파일, @p list_extension 은 확장 모듈 폴더(`Source/` 기준), @p map_access 는 파일 → `extract_internal_access`(C++ 와 `CMakeLists.txt`).
    표와 폴더의 어긋남은 configure 생성기가 멈춘다."""
    map_table = {module: read_layer_table(module, project_root) for module in MODULE_ROOT_FOLDER if module != "Core"}
    denial = LayerBoundaryRules({}, {}, map_table, list(list_extension), {}, {})
    editor = map_table["Editor"]
    set_prelude = set(editor["prelude"])
    set_view_layer = set(editor["layer"]) - set(editor["modelViewExempt"]) - set(editor["modelLayer"])
    set_model_allowed = set(editor["modelViewAllowed"]) | set_prelude
    set_panel_allowed = set(editor["panelViewAllowed"])
    list_pattern = editor["panelViewGuard"]["patterns"]
    list_default = editor["panelViewGuard"].get("defaultGuard", [])
    list_allowed_folder = list(editor.get("panelViewAllowedFolders", {}))
    map_guard: dict[str, set[str]] = {EDITOR_MODEL_VIEW: {IMGUI_HEADER_NODE}, EDITOR_PANEL_VIEW: set(),
                                      **{f"{extension}.modelView": {IMGUI_HEADER_NODE} for extension in list_extension}}
    map_layer_header: dict[tuple[str, int], set[str]] = {}
    for path in list_path:
        if not path.endswith(CPP_HEADER_SUFFIXES):
            continue
        b_source = path.startswith(SOURCE_ROOT)
        relative = path.removeprefix(SOURCE_ROOT)
        place = denial.find_module_layer(path)
        if place is not None and relative not in set_prelude:
            map_layer_header.setdefault((place[0], place[2]), set()).add(path)
        if not b_source:
            continue
        if is_view_header(relative, set_view_layer, ()) and relative not in set_model_allowed:
            map_guard[EDITOR_MODEL_VIEW].add(path)
        if relative not in set_panel_allowed and _is_panel_guarded(relative, list_pattern, list_default, list_allowed_folder):
            map_guard[EDITOR_PANEL_VIEW].add(path)
        extension = _find_owner(relative, list_extension)
        if extension is not None and f"/{MODEL_FOLDER}/" not in relative and relative not in editor["modelViewAllowed"]:
            map_guard[f"{extension}.modelView"].add(path)
    for (module, layer), set_header in sorted(map_layer_header.items()):
        name = f"{module}Layers.layer{layer}"
        map_guard[name] = set_header
        denial.map_layer_guard.setdefault(module, []).append((layer, name))
    for module in FOLDER_GUARD_MODULES:
        for folder, list_header in map_table[module].get(FOLDER_GUARD_SECTION, {}).items():
            map_guard[f"{module}Layers.{FOLDER_GUARD_SECTION}:{folder}"] = {SOURCE_ROOT + header for header in list_header}
    for path, (list_allowed, list_granted) in map_access.items():
        if list_allowed:
            name = f"#error({' · '.join(list_allowed)} 만)"
            denial.map_internal[name] = frozenset(list_allowed)
            map_guard.setdefault(name, set()).add(path)
        if list_granted:
            key = path.rpartition("/")[0] if path.endswith(CMAKE_LISTS) else path
            denial.map_granted[key] = denial.map_granted.get(key, frozenset()) | frozenset(list_granted)
    denial.map_guard.update({name: frozenset(headers) for name, headers in map_guard.items()})
    return denial


# ------------------------------------------------------------------------------
# 타깃 경계 — 타깃 · 모듈마다 include 하면 안 되는 헤더를 표(`Config/Build/Layers/TargetLayers.toml`)와 매니페스트에서 낸다. 린트 `layers` 의 `targets` 갈래가 읽는다.
#
# `Source/` 가 모든 타깃의 include 루트라 Core 가 `Engine/...` 을, 키트가 매니페스트에 적지 않은 키트를 include 해도 헤더만 쓰면 컴파일 · 링크가 된다.
# 직접 include 만 봐서는 모자라 include 그래프를 끝까지 따라간다(`find_target_problems`). 타깃 경계는 귀납되지 않는다 — Engine 헤더는 RHI 를 include 해도 되지만
# 게임 코드는 그 Engine 헤더를 거쳐서도 RHI 를 보면 안 된다.
#
# - 층 격자(`LayerGrid.toml`)의 위 칸은 `[guard]` 에 적지 않는다 — 가드를 받는 폴더(`[target]` 줄, 모듈 종류면 그 종류의 모듈 폴더)의 칸보다 위인 `[cell]` 접두를 읽을 때 더한다.
# - `[guard]` 가드 → 막는 접두어, `[guardFolder]` 가드 → 막는 폴더 이름, `[allow]` 막은 접두어 안에서 여는 헤더, `[devAllow]` 게임 `Dev/` · 테스트 파일에만 여는 접두어.
# - `[target]` 가드 → 그 가드를 받는 `Source/` 폴더(가장 긴 접두어가 이긴다). 키트 · 에디터 확장 · 게임 · 개발 기능은 적지 않는다 — 매니페스트 종류의 가드와
#   모듈별 가드(`module/<이름>`, `_listDependency` 전이 폐쇄 밖 모듈의 헤더)를 받는다. `none` 은 막는 것이 없는 폴더다.
# - `serverbuild` · `clientbuild` 는 그 대상 구성이 짓는 파일(그 가드가 막는 자리와 `[notBuilt]` 밖이고, 모듈이면 `_listTarget` 에 그 대상이 있는 파일)에 더한다.
# ------------------------------------------------------------------------------
TARGET_LAYERS_FILE = "Config/Build/Layers/TargetLayers.toml"
TARGET_FOLDER_FILE = "Config/Build/TargetFolders.json"
MODULE_TYPES = {"Kit", "EditorExtension", "Game", "DevFeature"}   # 모듈별 가드를 받는 종류
CONFIG_GUARD_TARGET = {"serverbuild": "Server", "clientbuild": "Client"}   # 구성 가드 → 매니페스트 `_listTarget` 낱말
NO_GUARD_NAME = "none"
MODULE_GUARD_GROUP = "module"
TEST_FRAMEWORK_FOLDER = "Core"
PCH_ENTRY = "pch.h"   # `sw_add_pch_entry_folder` 가 타깃의 `Engine/pch.h` 나 `Core/pch.h` 로 넘긴다
ENGINE_PCH = "Engine/pch.h"
INTERFACE_FOLDER = "Interface"   # 서버가 보는 창구 폴더(FolderLayout 4 절)
CORE_PCH = "Core/pch.h"
GENERATED_INLINE_SUFFIX = ".cpp.gen.inl"   # .cpp 의 REFLECT 가 끝에서 include 하는 생성 파일 — 저장소에 없어 그 파일이 include 하는 헤더로 바꿔 읽는다
GENERATED_INLINE_FOUNDATION_INCLUDE = "Foundation/Reflection/GeneratedCodeFoundationIncludes.h"   # ReflectionParser `CodeGenerator` 가 쓰는 줄(아래 둘)
GENERATED_INLINE_ENGINE_INCLUDE = "Engine/Data/Serialization/Layout/GeneratedCodeIncludes.h"
GENERATED_INLINE_ENUM_INCLUDE = "Foundation/Reflection/TypeDesc.h"
BELOW_ENGINE_ROOT = "Source/Foundation/"   # CMake `sw_add_reflection_step(… BELOW_ENGINE)` 로 짓는 폴더
REFLECTED_TYPE = re.compile(r"\bREFLECT\s*\(")


def read_guard_rules(table: dict, rule_file: Path, project_root: Path, list_module: Sequence[ModuleManifest] = ()) -> dict[str, list[str]]:
    """`[guard]` 가드 이름 → 막는 접두어. 표의 줄에 격자 위 칸의 접두를 더하고, 서버 가드에는 서버가 짓지 않는 엔진 폴더(CMake 가 소스를 빼는 표의 칸)를 더한다. 가드와 빼기가 따로 적은 목록을 읽어 어긋나면 서버가 짓지 않는 헤더를 읽어 링크에서야 드러났다.
    @p list_module 은 모듈 종류 가드(`kit` · `game` …)의 칸을 정한다 — `[target]` 가드만 읽는 호출자는 비운다."""
    map_rule: dict[str, list[str]] = dict(require_value(table, "guard", dict, rule_file))
    map_guard_folder = {guard: list(list_folder) for guard, list_folder in require_value(table, "target", dict, rule_file).items()}
    for module in list_module:
        if module.category in MODULE_TYPES:
            map_guard_folder.setdefault(module.category.lower(), []).append(module.folder)
    grid = read_layer_grid(project_root)
    for guard_name, list_folder in map_guard_folder.items():
        if guard_name in map_rule:
            map_rule[guard_name] = list(dict.fromkeys([*map_rule[guard_name], *grid.collect_upper_prefixes(list_folder)]))
    target_folder_file = project_root / TARGET_FOLDER_FILE
    list_server_prefix = require_value(map_rule, "serverbuild", list, rule_file)
    require_value(map_rule, "clientbuild", list, rule_file)
    map_engine_folder = require_value(require_table(target_folder_file), "_serverExcludedEngineFolders", dict, target_folder_file)
    if not map_engine_folder or not all(prefix.startswith(SOURCE_ROOT + "Engine/") and prefix.endswith("/") for prefix in map_engine_folder):
        raise ConfigError(target_folder_file, "_serverExcludedEngineFolders 는 비지 않은 `Source/Engine/<폴더>/` 목록이어야 한다")
    map_rule["serverbuild"] = [*list_server_prefix, *(prefix[len(SOURCE_ROOT):-1] for prefix in map_engine_folder)]
    return map_rule


ANY_DEPTH_MARK = "/**/"   # 여는 줄에서 폴더와 그 아래 폴더 이름을 가른다


def _is_under_prefix(header: str, prefix: str) -> bool:
    """@p header 가 @p prefix 폴더 안이거나 @p prefix 그 파일이면 참이다(`[guard]` 줄은 폴더도, 헤더 한 장도 된다).
    `[allow]` · `[devAllow]` 의 `<폴더>/**/<이름>` 은 그 폴더 아래 어느 깊이든 이름이 같은 폴더의 헤더를 모두 뜻한다(`Dev/Tools/**/Interface`)."""
    base, wildcard, folder_name = prefix.partition(ANY_DEPTH_MARK)
    if wildcard:
        return header.startswith(f"{base}/") and folder_name in header[len(base) + 1:].split("/")[:-1]
    return header == prefix or header.startswith(prefix + "/")


def is_blocked_by(header: str, guard_name: str, prefix: str) -> bool:
    """가드 @p guard_name 의 접두어 @p prefix 가 @p header 를 막는가. 서버가 짓지 않는 엔진 폴더의 `Interface/` 는 서버도 짓는다(CMake `ExcludedSources.cmake` 와 같은 판정)."""
    if guard_name == "serverbuild" and prefix.startswith("Engine/") and header.startswith(f"{prefix}/{INTERFACE_FOLDER}/"):
        return False
    return _is_under_prefix(header, prefix)


def _is_under_folder_name(header: str, set_folder_name: set[str]) -> bool:
    """@p header 의 폴더 마디 중 하나가 @p set_folder_name 에 있으면 참이다(파일 이름은 보지 않는다)."""
    return any(segment in set_folder_name for segment in header.split("/")[:-1])


def extract_manifest(path: str, text: str) -> list | None:
    """린트 색인에 둘 매니페스트 사실 `[이름, 종류, 의존 이름들, 대상들, 게임 의존인가]`. 깨진 매니페스트는 None — 읽기 오류는 configure 가 멈춘다.
    커밋 훅은 스테이지 밖 파일을 열지 못해 `read_module_manifests` 대신 색인(`repo_index`)의 요약으로 읽는다."""
    try:
        data = fill_kit_manifest(json.loads(text), path.removeprefix(SOURCE_ROOT).rpartition("/")[0])
        return [data["_name"], data["_type"], [entry["_name"] for entry in data.get("_listDependency", [])], data.get("_listTarget", []), data.get(GAME_DEPENDENCY_KEY, True)]
    except (ValueError, KeyError, TypeError, AttributeError):
        return None


def make_manifest(path: str, name: str, category: str, list_dependency: Sequence[str], list_target: Sequence[str] = (), game_dependency: bool = True) -> ModuleManifest:
    """include 경계가 쓰는 칸(이름 · 종류 · 폴더 · 의존 · 대상 · 게임 의존)만 채운 매니페스트 — 형식 검사 · 기본값은 configure(`read_module_manifests`)의 몫이다.
    목록으로 모은 뒤 `add_default_dependencies` 를 지나야 게임 모듈이 키트를, 키트의 짝이 제 공유 모듈을 본다."""
    return ModuleManifest(Path(path), name, category, Path(path).parent.relative_to(SOURCE_ROOT.rstrip("/")).as_posix(), "", (), (), tuple(list_target), True,
                          tuple(list_dependency), (), (), game_dependency=game_dependency)


def _get_guard_name(module: ModuleManifest) -> str:
    """모듈별 가드 이름 — 게임은 이름이 모두 SWGame 이라 `Game/Samples/<폴더>` 의 폴더 이름으로 가른다."""
    return f"SWGame_{module.folder.rsplit('/', 1)[-1]}" if module.category == "Game" else module.name


def _compute_closure(module: ModuleManifest, map_by_name: dict[str, ModuleManifest]) -> set[str]:
    """@p module 이 볼 수 있는 모듈 폴더 — 자기와 `_listDependency` 의 전이 폐쇄. 없는 모듈은 매니페스트 해석(`resolve-modules`)이 멈추므로 여기서는 건너뛴다."""
    set_name = collect_dependency_closure(module.list_dependency, map_by_name, include_kit_pairs=False)
    return {module.folder} | {map_by_name[name].folder for name in set_name if name in map_by_name}


def collect_header_owners(list_header: Sequence[str], list_module: list[ModuleManifest]) -> dict[str, str]:
    """헤더 → 그것을 가진 모듈별 가드 대상 모듈의 폴더. 그런 모듈 밖 헤더는 없다."""
    set_folder = {module.folder for module in list_module if module.category in MODULE_TYPES}
    return {header: owner for header in list_header if (owner := _find_owner(header, set_folder)) is not None}


def _collect_module_closures(list_module: list[ModuleManifest]) -> dict[str, set[str]]:
    """모듈별 가드 이름(`module/<이름>`) → 그 모듈이 보는 모듈 폴더."""
    map_by_name = {module.name: module for module in list_module if module.category != "Game"}
    return {f"{MODULE_GUARD_GROUP}/{_get_guard_name(module)}": _compute_closure(module, map_by_name) for module in list_module if module.category in MODULE_TYPES}


def _list_under_prefix(list_header: Sequence[str], prefix: str) -> Sequence[str]:
    """정렬한 @p list_header 가운데 `_is_under_prefix` 가 참인 것. `<폴더>/` 로 시작하는 헤더는 이어 있어 이분 탐색으로 자른다(`0` 은 `/` 다음 글자다) —
    접두어마다 헤더 전체를 대조하지 않는다."""
    base = prefix.partition(ANY_DEPTH_MARK)[0]
    start = bisect.bisect_left(list_header, base + "/")
    list_under = list_header[start:bisect.bisect_left(list_header, base + "0", start)]
    if base != prefix:
        return [header for header in list_under if _is_under_prefix(header, prefix)]
    index = bisect.bisect_left(list_header, prefix)
    return [prefix, *list_under] if list_header[index:index + 1] == [prefix] else list_under


def collect_guards(list_source_file: Sequence[str], map_rule: dict[str, list[str]], map_allow: dict[str, list[str]], map_folder: dict[str, list[str]],
                   list_module: list[ModuleManifest], rule_file: Path) -> dict[str, list[str]]:
    """가드 이름 → 막는 헤더. @p list_source_file 은 `Source/` 아래 저장소 파일(`Source/` 기준)이다. 없는 폴더 · 헤더를 적은 낡은 줄은 멈춘다(옮긴 파일의 줄이 남아 아무것도 막지 않는 꼴)."""
    set_file = set(list_source_file)
    set_existing = set_file | collect_folders(set_file)
    list_header = sorted(path for path in set_file if path.endswith(CPP_HEADER_SUFFIXES))
    list_stale = [prefix for list_prefix in map_rule.values() for prefix in list_prefix if prefix not in set_existing]
    if list_stale:
        raise ConfigError(rule_file, f"폴더가 없는 가드 줄: {', '.join(sorted(set(list_stale)))} — 표에서 지우세요")
    list_unknown_allow = [guard_name for guard_name in map_allow if guard_name not in map_rule]
    if list_unknown_allow:
        raise ConfigError(rule_file, f"[allow] 에 [guard] 에 없는 가드: {', '.join(sorted(list_unknown_allow))}")
    list_missing_allow = [allowed for list_allowed in map_allow.values() for allowed in list_allowed
                          if (not _list_under_prefix(list_header, allowed) if ANY_DEPTH_MARK in allowed else allowed not in set_file)]
    if list_missing_allow:
        raise ConfigError(rule_file, f"[allow] 의 헤더가 없다: {', '.join(sorted(set(list_missing_allow)))} — 표를 고치세요")
    list_unknown_folder_guard = [guard_name for guard_name in map_folder if guard_name not in map_rule]
    if list_unknown_folder_guard:
        raise ConfigError(rule_file, f"[guardFolder] 에 [guard] 에 없는 가드: {', '.join(sorted(list_unknown_folder_guard))}")
    set_present_folder = {segment for header in list_header for segment in header.split("/")[:-1]}
    list_stale_folder = [name for list_name in map_folder.values() for name in list_name if name not in set_present_folder]
    if list_stale_folder:
        raise ConfigError(rule_file, f"[guardFolder] 의 폴더 이름을 가진 헤더가 없다: {', '.join(sorted(set(list_stale_folder)))} — 표에서 지우세요")
    map_guard: dict[str, list[str]] = {}
    for guard_name, list_prefix in map_rule.items():
        set_denied = {header for prefix in list_prefix for header in _list_under_prefix(list_header, prefix) if is_blocked_by(header, guard_name, prefix)}
        if set_folder_name := set(map_folder.get(guard_name, [])):
            set_denied.update(header for header in list_header if _is_under_folder_name(header, set_folder_name))
        set_denied.difference_update(*(_list_under_prefix(list_header, allowed) for allowed in map_allow.get(guard_name, [])))
        map_guard[guard_name] = sorted(set_denied)
    map_owner = collect_header_owners(list_header, list_module)
    for guard_name, set_visible in _collect_module_closures(list_module).items():
        map_guard[guard_name] = sorted(header for header, owner in map_owner.items() if owner not in set_visible)
    return map_guard


def collect_dev_allow_headers(map_rule: dict[str, list[str]], map_dev_allow: dict[str, list[str]], map_guard: dict[str, list[str]], rule_file: Path) -> dict[str, list[str]]:
    """가드 이름 → `Dev/` · 테스트 파일에 여는 헤더(`[devAllow]` 접두어 아래 막힌 헤더). 가드가 막지 않는 접두어는 낡은 줄이라 멈춘다."""
    list_stale = [f"{guard_name}: {prefix}" for guard_name, list_prefix in map_dev_allow.items() for prefix in list_prefix
                  if prefix.partition(ANY_DEPTH_MARK)[0] not in map_rule.get(guard_name, [])]
    if list_stale:
        raise ConfigError(rule_file, f"[devAllow] 에 가드가 막지 않는 접두어: {', '.join(sorted(list_stale))} — 표에서 지우세요")
    return {guard_name: [header for header in map_guard[guard_name] if any(_is_under_prefix(header, prefix) for prefix in list_prefix)]
            for guard_name, list_prefix in sorted(map_dev_allow.items())}


@dataclass(frozen=True)
class TargetRules:
    """표와 매니페스트를 읽은 값 — 파일마다 받는 가드와 막는 헤더를 낸다(`find_denied`)."""
    map_rule: dict[str, list[str]]                     # 가드 이름 → 막는 접두어(표 그대로)
    map_folder: dict[str, list[str]]                   # 가드 이름 → 막는 폴더 이름
    map_not_built: dict[str, list[str]]                # 구성 가드 → 그 구성이 타깃째 짓지 않는 폴더
    map_guard: dict[str, set[str]]                     # 가드 이름 → 막는 헤더(`Source/` 기준)
    map_dev_allow: dict[str, set[str]]                 # 가드 이름 → `Dev/` · 테스트 · 에디터 확장 파일에 여는 헤더
    list_target_folder: list[tuple[str, str]]          # (`Source/` 폴더, 가드 이름), 긴 폴더부터
    list_module: list[ModuleManifest]                  # 폴더 긴 것부터
    map_union: dict[tuple[tuple[str, ...], bool], frozenset[str]] = field(default_factory=dict)   # (가드 이름, 개발 파일) → 막는 헤더

    @cached_property
    def _map_module(self) -> dict[str, ModuleManifest]:
        """모듈 폴더 → 매니페스트."""
        return {module.folder: module for module in self.list_module}

    @cached_property
    def _map_target_folder(self) -> dict[str, str]:
        """`[target]` 의 `Source/` 폴더 → 가드 이름."""
        return dict(self.list_target_folder)

    def find_denied(self, path: str) -> tuple[tuple[str, ...], frozenset[str]] | None:
        """저장소 기준 @p path 의 (가드 이름, 막는 헤더). 모듈 밖이고 `[target]` 에도 없으면 None."""
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        if path.startswith(TEST_FRAMEWORK_ROOT):
            relative = f"{TEST_FRAMEWORK_FOLDER}/{path.removeprefix(TEST_FRAMEWORK_ROOT)}"
        module_folder = _find_owner(relative, self._map_module)
        module = None if module_folder is None else self._map_module[module_folder]
        if module is not None and module.category in MODULE_TYPES:
            list_guard = [module.category.lower(), f"{MODULE_GUARD_GROUP}/{_get_guard_name(module)}"]
        else:
            target_folder = _find_owner(relative, self._map_target_folder)
            guard_name = None if target_folder is None else self._map_target_folder[target_folder]
            if guard_name is None:
                return None
            if guard_name == NO_GUARD_NAME:
                return (), set()
            list_guard = [guard_name]
        b_dev_file = is_test_path(path) or DEV_FOLDER in path.split("/")[:-1]
        for config_guard, target in CONFIG_GUARD_TARGET.items():   # 그 구성이 짓는 파일만 구성 가드를 받는다
            if config_guard == "clientbuild" and b_dev_file:
                continue   # 클라이언트 구성은 배포뿐이라 테스트 · `Dev/` 를 짓지 않는다
            b_excluded = (any(is_blocked_by(relative, config_guard, prefix) for prefix in (*self.map_rule[config_guard], *self.map_not_built[config_guard]))
                          or _is_under_folder_name(relative, set(self.map_folder.get(config_guard, []))))
            if not b_excluded and (module is None or target in module.list_target):
                list_guard.append(config_guard)
        # 에디터 확장은 개발 구성에서만 지어 개발 헤더(`[devAllow]`)를 읽는다. 구성 가드는 그대로 받아 `Server/` 헤더는 막힌다.
        key = (tuple(list_guard), b_dev_file or (module is not None and module.category == "EditorExtension"))
        if key not in self.map_union:   # 같은 타깃의 파일 수천 개가 같은 합집합을 쓴다
            set_denied: set[str] = set().union(*(self.map_guard[guard] for guard in list_guard))
            if key[1]:
                set_denied -= set().union(*(self.map_dev_allow.get(guard, set()) for guard in list_guard))
            self.map_union[key] = frozenset(set_denied)
        return key[0], self.map_union[key]


def read_target_rules(project_root: Path, list_file: Sequence[str], list_module: list[ModuleManifest] | None = None) -> TargetRules:
    """@p list_file 은 저장소 파일(저장소 기준)이다. 디스크를 걷지 않아 판정이 목록의 지문(`repo_index.get_repo_digest`)으로 정해진다. @p list_module 이 없으면 매니페스트를 디스크에서 읽는다."""
    rule_file = project_root / TARGET_LAYERS_FILE
    table = require_config(rule_file)
    if list_module is None:
        list_module = read_module_manifests(project_root / SOURCE_FOLDER)
    map_rule = read_guard_rules(table, rule_file, project_root, list_module)
    map_folder = require_value(table, "guardFolder", dict, rule_file)
    list_source_file = [path[len(SOURCE_ROOT):] for path in list_file if path.startswith(SOURCE_ROOT)]
    set_folder = collect_folders(list_source_file)
    map_guard = collect_guards(list_source_file, map_rule, require_value(table, "allow", dict, rule_file), map_folder, list_module, rule_file)
    map_dev_allow = collect_dev_allow_headers(map_rule, require_value(table, "devAllow", dict, rule_file), map_guard, rule_file)
    map_target = require_value(table, "target", dict, rule_file)
    map_not_built = require_value(table, "notBuilt", dict, rule_file)
    for config_guard in CONFIG_GUARD_TARGET:
        require_value(map_not_built, config_guard, list, rule_file)
    list_unknown = [guard for guard in map_target if guard != NO_GUARD_NAME and guard not in map_rule]
    list_stale = [folder for list_folder in (*map_target.values(), *map_not_built.values()) for folder in list_folder if folder not in set_folder]
    if list_unknown or list_stale:
        raise ConfigError(rule_file, f"[target] 에 [guard] 에 없는 가드({', '.join(list_unknown)}), [target] · [notBuilt] 에 없는 폴더({', '.join(list_stale)})")
    list_target_folder = sorted(((folder, guard) for guard, list_folder in map_target.items() for folder in list_folder), key=lambda pair: len(pair[0]), reverse=True)
    return TargetRules(map_rule, map_folder, map_not_built, {name: set(headers) for name, headers in map_guard.items()}, {name: set(headers) for name, headers in map_dev_allow.items()},
                            list_target_folder, sorted(list_module, key=lambda module: len(module.folder), reverse=True))


def _list_generated_type_includes(path: str) -> list[str]:
    """`REFLECT` 타입이 있는 @p path(.cpp)의 생성 파일이 include 하는 공통 머리. Engine 아래 층은 Foundation 몫만이다."""
    if path.startswith(BELOW_ENGINE_ROOT):
        return [GENERATED_INLINE_FOUNDATION_INCLUDE]
    return [GENERATED_INLINE_FOUNDATION_INCLUDE, GENERATED_INLINE_ENGINE_INCLUDE]


def extract_includes(path: str, text: str) -> list[str]:
    """저장소 기준 @p path 의 C++ 글의 include 글. 생성 파일(`.cpp.gen.inl`)은 저장소에 없어 그 파일이 include 하는 헤더로 바꾼다 — `REFLECT` 타입이 있으면
    공통 머리(`_list_generated_type_includes`), 열거만 있으면 Foundation 의 선언 헤더다(ReflectionParser `CodeGenerator::makeInlineText`)."""
    list_include = [quoted or angled for quoted, angled, _ in ANY_INCLUDE_PATTERN.findall(text) if quoted or angled]   # 꺾쇠로 쓴 저장소 헤더도 같은 경계를 받는다
    if not any(include.endswith(GENERATED_INLINE_SUFFIX) for include in list_include):
        return list_include
    list_generated = _list_generated_type_includes(path) if REFLECTED_TYPE.search(strip_code(text)) else [GENERATED_INLINE_ENUM_INCLUDE]
    return [expanded for include in list_include for expanded in (list_generated if include.endswith(GENERATED_INLINE_SUFFIX) else [include])]


def _resolve_include(path: str, include: str, set_denied: set[str], set_file: set[str]) -> str | None:
    """저장소 기준 @p path 의 `#include "include"` 가 가리키는 저장소 파일. 저장소에 없는 ImGui 계열 헤더는 잎 노드, 그 밖(생성 헤더 · 바깥 헤더)은 None."""
    if include.endswith(GENERATED_INLINE_SUFFIX):   # 글을 읽지 않고 include 글만 준 호출자(테스트)는 타입이 있는 쪽의 끝 머리로 본다
        include = _list_generated_type_includes(path)[-1]
    if include == PCH_ENTRY:
        return SOURCE_ROOT + (CORE_PCH if ENGINE_PCH in set_denied else ENGINE_PCH)
    for candidate in (SOURCE_ROOT + include, TEST_ROOT + include, path.rsplit("/", 1)[0] + "/" + include):
        if candidate in set_file:
            return candidate
    return IMGUI_HEADER_NODE if IMGUI_INCLUDE.search(include) else None


def _compute_reach_masks(map_edge: Mapping[str, Sequence[str]], map_bit: Mapping[str, int]) -> dict[str, int]:
    """파일 → include 를 따라 닿는 파일의 비트 마스크. include 가드가 끊는 상호 include 는 강한 연결 요소로 묶는다(Tarjan)."""
    map_mask: dict[str, int] = {}
    map_order: dict[str, int] = {}
    map_low: dict[str, int] = {}
    list_stack: list[str] = []
    set_on_stack: set[str] = set()
    for root in map_edge:
        if root in map_order:
            continue
        list_work: list = []
        pending: str | None = root
        while pending is not None or list_work:
            if pending is not None:
                map_order[pending] = map_low[pending] = len(map_order)
                list_stack.append(pending)
                set_on_stack.add(pending)
                list_work.append((pending, iter(map_edge.get(pending, ()))))
                pending = None
            node, iterator = list_work[-1]
            child = next(iterator, None)
            if child is not None:
                if child not in map_order:
                    pending = child
                elif child in set_on_stack:
                    map_low[node] = min(map_low[node], map_order[child])
                continue
            list_work.pop()
            if list_work:
                parent = list_work[-1][0]
                map_low[parent] = min(map_low[parent], map_low[node])
            if map_low[node] != map_order[node]:
                continue
            list_member = []
            while not list_member or list_member[-1] != node:
                list_member.append(list_stack.pop())
                set_on_stack.discard(list_member[-1])
            mask = 0
            for member in list_member:
                for target in map_edge.get(member, ()):
                    mask |= (1 << map_bit[target]) | map_mask.get(target, 0)
            for member in list_member:
                map_mask[member] = mask
    return map_mask


def _find_route(start: str, map_edge: Mapping[str, Sequence[str]], set_denied_path: set[str]) -> list[str]:
    """@p start 에서 막힌 파일까지의 가장 짧은 include 사슬(막힌 파일에 닿는 것을 아는 자리에서 부른다)."""
    map_parent: dict[str, str] = {start: ""}
    list_queue = [start]
    for node in list_queue:
        for child in map_edge.get(node, ()):
            if child in set_denied_path:
                route = [child, node]
                while map_parent[route[-1]]:
                    route.append(map_parent[route[-1]])
                return route[::-1]
            if child not in map_parent:
                map_parent[child] = node
                list_queue.append(child)
    raise ValueError(f"{start} 는 막힌 파일에 닿지 않는다")


def _make_mask(set_path: Iterable[str], map_bit: Mapping[str, int]) -> int:
    """@p set_path 파일의 비트를 켠 마스크. 비트마다 큰 정수를 더하면 파일 수의 제곱이 들어 바이트에 켜고 한 번 바꾼다."""
    bits = bytearray((len(map_bit) >> 3) + 1)
    for target in set_path:
        if (index := map_bit.get(target)) is not None:
            bits[index >> 3] |= 1 << (index & 7)
    return int.from_bytes(bits, "little")


def find_target_problems(map_include: Mapping[str, Sequence[str]], rules: TargetRules, layers: LayerBoundaryRules | None = None) -> list[Problem]:
    """@p map_include(저장소 기준 C++ 파일 → include 글)에서 막힌 헤더에 닿는 파일. 같은 마지막 include 줄에 걸린 파일은 한 줄로 모은다(가장 짧은 사슬 하나와 파일 수).
    @p layers 를 주면 층 · 폴더 · 에디터 View 가드(`layer_rules`)도 같은 그래프로 본다."""
    set_file = set(map_include) | {SOURCE_ROOT + header for headers in rules.map_guard.values() for header in headers}
    if layers:
        set_file = set_file.union(*layers.map_guard.values())
    list_problem: list[Problem] = []
    map_denied: dict[str, tuple[tuple[str, ...], frozenset[str]]] = {}
    map_layer_name: dict[str, tuple[str, ...]] = {}
    for path in sorted(map_include):
        b_shared_header = path.startswith(TEST_FRAMEWORK_ROOT) and path.endswith(CPP_HEADER_SUFFIXES)   # 테스트 틀 헤더는 include 하는 TU 의 타깃이 판정한다
        if path.startswith(CODE_ROOTS) and not b_shared_header:   # CODE_ROOTS 는 모듈 타깃이 짓는 자리이기도 하다
            denied = rules.find_denied(path)
            if denied is None:
                list_problem.append(Problem(f"{TARGET_LAYERS_FILE} 의 [target] 에 없는 폴더다 — 받을 가드를 적는다(막는 것이 없으면 {NO_GUARD_NAME})", path))
            elif denied[1]:
                map_denied[path] = denied
            list_layer_name = layers.find_guards(path) if layers else ()
            if list_layer_name:
                map_layer_name[path] = list_layer_name
    map_edge = {path: [target for include in list_include
                       if (target := _resolve_include(path, include, map_denied.get(path, ((), set()))[1], set_file)) is not None]
                for path, list_include in map_include.items()}
    map_bit = {path: index for index, path in enumerate(sorted(set_file | {target for list_target in map_edge.values() for target in list_target}))}
    map_mask = _compute_reach_masks(map_edge, map_bit)
    map_denied_mask: dict[tuple[frozenset[str], tuple[str, ...]], tuple[set[str], int]] = {}   # (타깃이 막는 헤더, 층 가드) → (막는 파일, 마스크)
    map_hit: dict[tuple[str, str], list[tuple[list[str], tuple[str, ...], tuple[str, ...]]]] = {}
    for path in sorted(map_denied.keys() | map_layer_name.keys()):
        list_guard, set_denied = map_denied.get(path, ((), frozenset()))
        list_layer_name = map_layer_name.get(path, ())
        key = (set_denied, list_layer_name)
        if key not in map_denied_mask:
            set_path = {SOURCE_ROOT + header for header in set_denied}.union(*(layers.map_guard[name] for name in list_layer_name))
            map_denied_mask[key] = (set_path, _make_mask(set_path, map_bit))
        set_path, mask = map_denied_mask[key]
        if not map_mask.get(path, 0) & mask:
            continue
        route = _find_route(path, map_edge, set_path)
        map_hit.setdefault((route[-2], route[-1]), []).append((route, list_guard, list_layer_name))
    for (_, header), list_hit in sorted(map_hit.items()):
        route, list_guard, list_layer_name = min(list_hit, key=lambda hit: (len(hit[0]), hit[0][0]))
        list_cause = ([guard for guard in list_guard if header.removeprefix(SOURCE_ROOT) in rules.map_guard[guard]]
                      + [name for name in list_layer_name if header in layers.map_guard[name]])
        more = f" (같은 include 줄에 걸린 파일 {len(list_hit)} 개)" if len(list_hit) > 1 else ""
        list_problem.append(Problem(f"가드 {' · '.join(list_cause)} 가 막는 `{header}` 에 닿는다{more} — {' -> '.join(route)}. 필요한 것을 아래로 내리거나 의존을 뒤집는다"
                                    f"(층 · View 가드는 Config/Build/Layers/<모듈>Layers.toml, 타깃 가드는 {TARGET_LAYERS_FILE}, 모듈 가드는 _listDependency)", route[0]))
    return list_problem
