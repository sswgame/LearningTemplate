"""
Scripts/common/layer_table.py

층 표(`Config/Rules/Layers/<모듈>Layers.toml`) 읽기와 "이 파일은 몇 층인가" 판정 — 가드 생성기(`generators/module_layer_guards.py` ·
`generators/editor_layer_guards.py`)와 린트(`layers`)가 함께 쓴다. 규칙이 한 곳이라 린트와 컴파일 가드가 다르게 판정하지 않는다
(언리얼 UBT 가 `ModuleRules` 한 모델로 검사와 생성을 함께 내는 자리).

- Engine · GameFramework(`Runtime`) · Core: 키는 모듈 폴더 아래 경로 접두어(폴더 또는 파일)이고 가장 긴 키가 이긴다.
- Core 는 `[layer]` 와 `[sublayer]` 를 한 표로 읽고, `Source/Core` 바로 아래 .cpp 는 맨 위 층이다. 바로 아래 헤더는 층이 없다. 단위 테스트는 `Test/` 에 있어 표가 다루지 않는다(Core CMake 가 맨 위 부분으로 짓는다).
  Core 의 CMake 는 이 판정을 다시 짓지 않고 생성기가 낸 `CoreLayers.cmake` 를 읽는다.
- Editor: 층 이름은 `Common/<하위>`(Common 바로 아래 파일은 `Common`), 그 밖의 최상위 폴더, `Source/Editor` 바로 아래 파일은 `<root>` 이다.
- 층 격자(`LayerGrid.toml`): Source 의 C++ 파일마다 칸(높이 · 종류)을 가장 긴 `[cell]` 접두로 정한다. 런타임 모듈 안 `Dev/` · 키트 `Editor/` 는
  개발 폴더 표(`DevFolders.json`)를 읽어 종류를 올린다. 린트 `layers` 의 `grid` 갈래와 `move-source` 가 쓴다.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Mapping

from .config_file import ConfigError, require_config, require_value
from .project_paths import get_project_root

EDITOR_ROOT_LAYER = "<root>"
EDITOR_COMMON_FOLDER = "Common"
#: 표마다 있어야 하는 절. 빈 절도 표에 적는다(쓰는 쪽이 `.get(절, {})` 로 빠진 절을 삼키지 않게).
REQUIRED_SECTIONS = {"Core": ("layer", "sublayer"), "Editor": ("layer", "prelude")}
#: 표마다 층을 매기는 모듈 폴더(`Source/` 기준). 린트 `layers` · 가드 생성기 · `move-source` 가 함께 쓴다.
MODULE_ROOT_FOLDER = {"Core": "Core", "Engine": "Engine", "GameFramework": "Game/Framework/Runtime", "Editor": "Editor"}
#: 키가 모듈 폴더 기준 경로인 절. 다른 절의 경로는 `Source/` 기준이다(Engine `[folderGuard]` 의 값, Editor `[prelude]` · `[panelViewAllowed]` 의 키).
MODULE_RELATIVE_SECTIONS = {"Core": ("layer", "sublayer"), "Engine": ("layer", "folderGuard"), "GameFramework": ("layer", "folderGuard"),
                            "Editor": ("layer", "panelViewExempt", "modelLayer", "modelViewExempt")}


def get_layer_table_path(module: str, project_root: Path | None = None) -> Path:
    return (project_root or get_project_root()) / "Config" / "Rules" / "Layers" / f"{module}Layers.toml"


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
    if list_part[0] != EDITOR_COMMON_FOLDER:
        return list_part[0]
    return EDITOR_COMMON_FOLDER if len(list_part) == 2 else f"{EDITOR_COMMON_FOLDER}/{list_part[1]}"


GRID_FILE = "Config/Rules/Layers/LayerGrid.toml"
DEV_FOLDERS_FILE = "Config/Rules/Build/DevFolders.json"
GRID_SOURCE = "Source/"
# DevFolders.json 칸 → 그 칸이 여는 폴더 이름(그 이름이 곧 종류다)
FOLDER_SECTIONS = (("_devFolderAllowed", "Dev"), ("_editorFolderAllowed", "Editor"))


@dataclass(frozen=True)
class FolderKind:
    """`_head` 아래 `_folder/` 안 파일은 종류 `_kind` 이상이다. `_b_exact` 면 `_head` 가 그 폴더 자체다(DevFolders 값이 `Dev/` 로 끝남)."""
    _head: str
    _folder: str
    _kind: int
    _b_exact: bool

    def matches(self, relative: str) -> bool:
        if not relative.startswith(self._head):
            return False
        return self._b_exact or self._folder in relative[len(self._head):].split("/")[:-1]


@dataclass(frozen=True)
class LayerGrid:
    _list_height: tuple[str, ...]
    _list_kind: tuple[str, ...]
    _map_cell: dict[str, tuple[int, int]]   # `Source/` 기준 접두 → (높이, 종류)
    _list_folder: tuple[FolderKind, ...]

    def find_cell(self, relative: str) -> tuple[int, int] | None:
        """`Source/` 기준 경로의 칸. 표에 없으면 None."""
        key = find_layer_key(self._map_cell, relative)
        if key is None:
            return None
        height, kind = self._map_cell[key]
        return height, max([kind, *(folder._kind for folder in self._list_folder if folder.matches(relative))])

    def describe(self, cell: tuple[int, int]) -> str:
        return f"{self._list_height[cell[0]]}.{self._list_kind[cell[1]]}"


def make_grid(table: Mapping, dev_folders: Mapping, path: Path) -> LayerGrid:
    """격자 표와 개발 폴더 표로 격자를 짓는다. 높이 · 종류 이름이 차례 목록에 없으면 멈춘다."""
    list_height = tuple(require_value(table, "heights", list, path))
    list_kind = tuple(require_value(table, "kinds", list, path))

    def find_index(names: tuple[str, ...], name: object, key: str) -> int:
        if name not in names:
            raise ConfigError(path, f"[cell] '{key}' 의 '{name}' 이 {names} 에 없다")
        return names.index(name)

    map_cell: dict[str, tuple[int, int]] = {}
    for key, value in require_value(table, "cell", dict, path).items():
        if not isinstance(value, list) or len(value) != 2:
            raise ConfigError(path, f"[cell] '{key}' 는 [높이, 종류] 여야 한다")
        map_cell[key] = (find_index(list_height, value[0], key), find_index(list_kind, value[1], key))
    list_folder = tuple(FolderKind(value[len(GRID_SOURCE):], folder, find_index(list_kind, folder, section), value.endswith(f"/{folder}/"))
                        for section, folder in FOLDER_SECTIONS for value in dev_folders.get(section, {}))
    return LayerGrid(list_height, list_kind, map_cell, list_folder)


def find_runtime_dev_roots(grid: LayerGrid, dev_folders: Mapping) -> list[str]:
    """개발 전용 모듈 뿌리(`_devModuleRoots`)인데 격자가 Runtime 칸으로 읽는 곳 — 두 표가 엇갈리면 배포 분류가 둘이 된다."""
    return [f"{GRID_FILE}: `{root}` 는 {DEV_FOLDERS_FILE} 의 개발 전용 모듈인데 격자는 Runtime 칸이다 — [cell] 에 Dev · Editor 종류로 적는다"
            for root in dev_folders.get("_devModuleRoots", {}) if (cell := grid.find_cell(root[len(GRID_SOURCE):] + "x.h")) is not None and cell[1] == 0]

