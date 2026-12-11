"""
Scripts/common/layer_table.py

층 표(`Config/Rules/Layers/<모듈>Layers.toml`) 읽기와 "이 파일은 몇 층인가" 판정 — 가드 생성기(`generators/module_layer_guards.py` ·
`generators/editor_layer_guards.py`)와 린트(`layers`)가 함께 쓴다. 규칙이 한 곳이라 린트와 컴파일 가드가 다르게 판정하지 않는다
(언리얼 UBT 가 `ModuleRules` 한 모델로 검사와 생성을 함께 내는 자리).

- Engine · GameFramework(`Runtime`) · Core: 키는 모듈 폴더 아래 경로 접두어(폴더 또는 파일)이고 가장 긴 키가 이긴다.
- Core 는 `[layer]` 와 `[sublayer]` 를 한 표로 읽고, `Source/Core` 바로 아래 .cpp 는 맨 위 층이다. 바로 아래 헤더는 층이 없다. 단위 테스트는 `Test/` 에 있어 표가 다루지 않는다(Core CMake 가 맨 위 부분으로 짓는다).
  Core 의 CMake 는 이 판정을 다시 짓지 않고 생성기가 낸 `CoreLayers.cmake` 를 읽는다.
- Editor: 층 이름은 `Common/<하위>`(Common 바로 아래 파일은 `Common`), 그 밖의 최상위 폴더, `Source/Editor` 바로 아래 파일은 `<root>` 이다.
"""

from __future__ import annotations

from pathlib import Path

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

