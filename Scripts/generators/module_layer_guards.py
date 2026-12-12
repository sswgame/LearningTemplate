#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/generators/module_layer_guards.py

모듈 층 표(`Config/Rules/Layers/<모듈>Layers.toml`)를 CMake 가 읽는 `<모듈>Layers.cmake` 로 옮긴다. 표 하나가 모듈 폴더 하나를 맡는다(`LIST_LAYER_TABLE`):
Engine(`Source/Engine`)과 GameFramework 런타임(`Source/Game/Framework/Runtime`).

왜 린트가 아니라 빌드인가. include 는 글자라 `#include "Engine/..."` 줄을 읽는 린트는 직접 include 만 본다.
그래서 모듈의 CMakeLists 가 층마다 부분(OBJECT 라이브러리 — 오브젝트는 모듈 이미지 안)을 짓고, 부분마다 자기 층보다 위 층의
모든 헤더 자리에 `#error` 가드를 먼저 놓는다(`sw_add_layer_guards`) — 위 층 헤더를 include 하면 컴파일이 멈춘다(헤더를 거쳐 닿는 전이 include 도 같다).
에디터 층(`editor_layer_guards.py`)과 같은 방식이다.

파일마다 층을 표에서 정한다(키는 모듈 폴더 아래 경로 접두어, 가장 긴 것이 이긴다). 표에 없는 파일이 있으면 멈춘다(configure 가 서지 않는다).

층 가드는 위 층만 막는다. 같은 부분 안의 폴더 하나가 아래 층 헤더를 읽지 못하게 할 때는 `[folderGuard]` 줄(폴더 → 막는 헤더)을 둔다.
물리는 렌더러 · 오디오와 같은 Engine 타깃 · 같은 층이라 타깃 · 층 가드로 가를 수 없어서다. 가드는 그 폴더의 .cpp 에만 소스 속성으로 건다(`sw_add_folder_guards`).

"""

from __future__ import annotations

import posixpath
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

from common.project_constants import CPP_LAYERED_SUFFIXES
from common.layer_table import MODULE_ROOT_FOLDER, find_core_layer, find_layer, get_layer_table_path, read_core_layer_map, read_layer_table
from common.project_paths import list_files_under
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, GeneratorError, write_generated_file
from generators.target_guards import write_guard_set

TAG = "ModuleLayers"
SOURCE_SUFFIX = {".cpp", ".c"}


@dataclass(frozen=True)
class LayerTable:
    """층 표 하나 — 모듈 이름(출력 파일 · 표 파일 이름), 층을 매기는 폴더(`Source/` 기준), CMake 변수 머리."""
    _module: str
    _root_folder: str
    _var_prefix: str

    def get_rule_file(self) -> Path:
        return get_layer_table_path(self._module)


LIST_LAYER_TABLE = (
    LayerTable("Engine", MODULE_ROOT_FOLDER["Engine"], "SW_ENGINE_LAYER"),
    LayerTable("GameFramework", MODULE_ROOT_FOLDER["GameFramework"], "SW_GAMEFRAMEWORK_LAYER"),
)


def find_layer_table(module: str) -> LayerTable:
    for table in LIST_LAYER_TABLE:
        if table._module == module:
            return table
    raise GeneratorError(get_layer_table_path(module), f"층 표가 없는 모듈이다 — {', '.join(table._module for table in LIST_LAYER_TABLE)} 중 하나다")


def assign_layers(map_layer: dict[str, int], list_relative: Sequence[str], rule_name: str, module: str) -> dict[str, int]:
    """모듈 폴더 기준 경로마다 층을 정한다. 표에 없는 파일이 하나라도 있으면 멈춘다 — 포괄 키 없는 폴더(`Engine/Automation` 뿌리)에 더한 파일이 configure 오류가 되는 자리다."""
    map_result: dict[str, int] = {}
    list_unknown: list[str] = []
    for relative in list_relative:
        layer = find_layer(map_layer, relative)
        if layer is None:
            list_unknown.append(relative)
        else:
            map_result[relative] = layer
    if list_unknown:
        raise GeneratorError(rule_name, f"층 표에 없는 {module} 파일: {', '.join(list_unknown[:20])} — [layer] 에 층을 정해 넣으세요")
    return map_result


def require_no_stale_keys(map_layer: dict[str, int], list_root_dir: Sequence[Path], rule_name: str) -> None:
    """[layer] 키가 가리키는 폴더 · 파일이 어느 뿌리(모듈 폴더 · 단위 테스트 짝)에도 없으면 멈춘다. 파일을 옮기고 표 줄을 남기면 configure 가 여기서 선다."""
    list_stale = [key for key in map_layer if not any((root_dir / key).exists() for root_dir in list_root_dir)]
    if list_stale:
        raise GeneratorError(rule_name, f"폴더 · 파일이 없는 층 표 줄: {', '.join(list_stale)} — [layer] 에서 지우세요")


def get_layer_guard_name(module: str, layer: int) -> str:
    """층 부분 하나의 가드 폴더(`<빌드>/generated/sw` 기준). CMake(`sw_add_layer_guards` · Core 의 층 부분)가 같은 자리를 include 앞에 둔다."""
    return f"{module}LayerGuards/layer{layer}"


FOLDER_GUARD_SECTION = "folderGuard"


def get_folder_guard_name(module: str, folder: str) -> str:
    """`[folderGuard]` 줄 하나의 가드 폴더(`<빌드>/generated/sw` 기준). 폴더 키의 `/` 는 `_` 로 펴서 가드 이름이 한 마디가 되게 한다(`write_guard_set` 이 부모 폴더를 정리한다)."""
    return f"{module}FolderGuards/{folder.replace('/', '_')}"


def read_folder_guards(module: str) -> dict[str, list[str]]:
    """`[folderGuard]` 폴더(모듈 폴더 기준 접두어) → 그 폴더의 .cpp 가 include 하지 못하는 헤더(Source 기준). 절이 없으면 빈 표다(층 표마다 고르는 절).
    폴더 · 헤더가 없거나 헤더 목록이 비었으면 멈춘다 — 옮긴 뒤 남은 줄이 아무것도 막지 않는 채로 지나가지 않게."""
    table = find_layer_table(module)
    rule_file = table.get_rule_file()
    map_guard: dict[str, list[str]] = dict(read_layer_table(module).get(FOLDER_GUARD_SECTION, {}))
    source_dir = get_project_root() / "Source"
    for folder, list_header in map_guard.items():
        if not isinstance(list_header, list) or not list_header or not all(isinstance(header, str) for header in list_header):
            raise GeneratorError(rule_file, f"[{FOLDER_GUARD_SECTION}] '{folder}' 는 막을 헤더(Source 기준) 목록이어야 한다")
        if not (source_dir / table._root_folder / folder).is_dir():
            raise GeneratorError(rule_file, f"[{FOLDER_GUARD_SECTION}] '{folder}' 폴더가 Source/{table._root_folder} 아래에 없다 — 줄을 고치거나 지우세요")
        list_missing = [header for header in list_header if not (source_dir / header).is_file()]
        if list_missing:
            raise GeneratorError(rule_file, f"[{FOLDER_GUARD_SECTION}] '{folder}' 가 막는 헤더가 없다: {', '.join(list_missing)}")
    return map_guard


def collect_folder_guards(module: str) -> dict[str, tuple[list[str], str]]:
    """`[folderGuard]` 가드 전부(가드 이름 → (막는 헤더, 글)). 층 가드와 같은 `write_guard_set` 으로 쓴다."""
    return {get_folder_guard_name(module, folder): (sorted(list_header),
                                                    f"#error \"{module} folder '{folder}' cannot include @HEADER@ (Config/Rules/Layers/{module}Layers.toml [{FOLDER_GUARD_SECTION}]). "
                                                    "Read time from the tick (step delta, frame clock) instead - the line's comment in the table says why.\"\n")
            for folder, list_header in read_folder_guards(module).items()}


def collect_upper_layer_guards(module: str, list_layer: Sequence[int], map_header: dict[int, list[str]], message: str) -> dict[str, tuple[list[str], str]]:
    """가드 이름(`get_layer_guard_name`) → (그 층보다 위 층의 헤더, `#error` 글). 생성기와 `cpp-syntax-check`(워크트리 표로 다시 만든다)가 같이 쓴다."""
    return {get_layer_guard_name(module, layer): (sorted(header for upper in list_layer if upper > layer for header in map_header.get(upper, [])),
                                                  f"#error \"{message.format(layer=layer)}\"\n")
            for layer in list_layer}


def get_mirror_to_root(table: LayerTable) -> str:
    """단위 테스트 짝 폴더(`Test/Unit/<모듈 폴더>`)를 모듈 폴더에서 본 상대 경로. 소비하는 CMake 가 모듈 폴더 뒤에 붙이고 정규화한다."""
    project_root = get_project_root()
    return posixpath.relpath((project_root / "Test" / "Unit" / table._root_folder).as_posix(), (project_root / "Source" / table._root_folder).as_posix())


def collect_folder_guard_sources(module: str, map_source: dict[int, list[str]]) -> dict[str, list[str]]:
    """`[folderGuard]` 폴더 → 그 폴더(와 단위 테스트 짝)의 .cpp(층 표의 소스 목록과 같은 모양). 판정은 모듈 폴더 기준 접두어다."""
    mirror_prefix = get_mirror_to_root(find_layer_table(module)) + "/"
    list_source = sorted(source for list_layer_source in map_source.values() for source in list_layer_source)
    map_result: dict[str, list[str]] = {}
    for folder in read_folder_guards(module):
        map_result[folder] = [source for source in list_source
                              if source.removeprefix(mirror_prefix).startswith(folder + "/")]
    return map_result


def collect_module_layers(module: str) -> tuple[list[int], dict[int, list[str]], dict[int, list[str]]]:
    """층 표 하나의 (층 번호, 층 → .cpp(모듈 폴더 기준), 층 → 헤더(Source 기준)). 표에 없는 파일 · 파일 없는 표 줄이 있으면 멈춘다."""
    table = find_layer_table(module)
    rule_file = table.get_rule_file()
    map_layer: dict[str, int] = read_layer_table(module)["layer"]
    project_root = get_project_root()
    source_dir = project_root / "Source"
    root_dir = source_dir / table._root_folder
    mirror_dir = project_root / "Test" / "Unit" / table._root_folder   # 단위 테스트 짝. 같은 모듈 경로 키로 층을 정한다
    list_relative = [path.relative_to(root_dir).as_posix() for path in list_files_under(source_dir)   # 같은 프로세스의 다른 층 표 · TargetLayers 와 한 번 훑은 목록을 나눠 쓴다
                     if path.suffix in CPP_LAYERED_SUFFIXES and path.is_relative_to(root_dir)]
    list_mirror = [path.relative_to(mirror_dir).as_posix() for path in list_files_under(mirror_dir)
                   if path.suffix in CPP_LAYERED_SUFFIXES] if mirror_dir.is_dir() else []
    map_source: dict[int, list[str]] = {}
    map_header: dict[int, list[str]] = {}
    for relative, layer in assign_layers(map_layer, list_relative, rule_file.name, module).items():
        if Path(relative).suffix in SOURCE_SUFFIX:
            map_source.setdefault(layer, []).append(relative)
        else:
            map_header.setdefault(layer, []).append(f"{table._root_folder}/{relative}")
    mirror_to_root = get_mirror_to_root(table)
    for relative, layer in assign_layers(map_layer, list_mirror, rule_file.name, module).items():
        if Path(relative).suffix in SOURCE_SUFFIX:
            map_source.setdefault(layer, []).append(f"{mirror_to_root}/{relative}")
        else:
            map_header.setdefault(layer, []).append(f"Unit/{table._root_folder}/{relative}")   # `Test/` 가 include 뿌리라 `Unit/…` 꼴이다
    require_no_stale_keys(map_layer, (root_dir, mirror_dir), rule_file.name)   # 테스트 파일 키(위 층을 픽스처로 쓰는 테스트)는 짝에만 있다
    return sorted(set(map_layer.values())), map_source, map_header


def collect_module_layer_guards(module: str) -> dict[str, tuple[list[str], str]]:
    list_layer, _, map_header = collect_module_layers(module)
    return collect_upper_layer_guards(module, list_layer, map_header,
                                      f"{module} layer header @HEADER@ is above layer {{layer}} and cannot be included from layer {{layer}} code (Config/Rules/Layers/{module}Layers.toml). "
                                      "A lower layer must not see an upper layer: move what you need down, or invert the dependency.")


def generate_module_layer_guards(module: str, output_path: Path) -> None:
    table = find_layer_table(module)
    rule_file = table.get_rule_file()
    list_layer, map_source, map_header = collect_module_layers(module)
    header = f"""# ==============================================================================
# AUTO-GENERATED by Scripts/generators/module_layer_guards.py — do not edit.
#
# 출처: Config/Rules/Layers/{rule_file.name} 의 [layer] 와 Source/{table._root_folder} 의 파일.
# 쓰는 곳: {module} 의 CMakeLists — 층마다 부분을 짓고 위 층 헤더 자리에 #error 가드를 놓는다(sw_add_layer_guards).
#   {table._var_prefix}_<N>_SOURCES : 그 층의 .cpp · .c(Source/{table._root_folder} 기준)
#   {table._var_prefix}_<N>_HEADERS : 그 층의 헤더(Source 기준 — include 줄과 같은 모양)
# =============================================================================="""
    list_line = [header, "", f'set({table._var_prefix}_LIST "{";".join(str(layer) for layer in list_layer)}")']
    for layer in list_layer:
        list_line.append(f'set({table._var_prefix}_{layer}_SOURCES "{";".join(map_source.get(layer, []))}")')
        list_line.append(f'set({table._var_prefix}_{layer}_HEADERS "{";".join(map_header.get(layer, []))}")')
    # [folderGuard] — 줄마다 번호를 매긴다(폴더 키에 `/` 가 있어 변수 이름에 쓰지 않는다). `sw_add_folder_guards` 가 소스 속성으로 가드 폴더를 앞에 둔다.
    map_folder_source = collect_folder_guard_sources(module, map_source)
    list_line.append(f'set({table._var_prefix}_FOLDER_GUARD_LIST "{";".join(str(index) for index in range(len(map_folder_source)))}")')
    for index, (folder, list_folder_source) in enumerate(map_folder_source.items()):
        list_line.append(f'set({table._var_prefix}_FOLDER_GUARD_{index}_DIR "{get_folder_guard_name(module, folder)}")')
        list_line.append(f'set({table._var_prefix}_FOLDER_GUARD_{index}_SOURCES "{";".join(list_folder_source)}")')
    list_line.append("")
    file_count = sum(len(v) for v in map_source.values()) + sum(len(v) for v in map_header.values())
    write_generated_file(output_path, "\n".join(list_line), tag=f"{module}Layers", summary=f"{file_count} files · {len(list_layer)} layers · {len(map_folder_source)} folder guards")


CORE_HEADER_SUFFIX = {".h", ".hpp", ".inl"}


def collect_core_layers() -> tuple[dict, dict[int, list[str]], dict[int, list[str]]]:
    """Core 층 표의 (표, 층 → .cpp(Source/Core 기준), 층 → 헤더(Source 기준)). 판정은 린트(`layers`)와 같은 함수(`find_core_layer`)다."""
    rule_file = get_layer_table_path("Core")
    data = read_layer_table("Core")
    map_layer = read_core_layer_map(data)
    source_dir = get_project_root() / "Source"
    root_dir = source_dir / MODULE_ROOT_FOLDER["Core"]
    map_source: dict[int, list[str]] = {}
    map_header: dict[int, list[str]] = {}
    list_unknown: list[str] = []
    for path in list_files_under(source_dir):
        if not path.is_relative_to(root_dir) or path.suffix not in SOURCE_SUFFIX | CORE_HEADER_SUFFIX:
            continue
        relative = path.relative_to(root_dir).as_posix()
        is_source = path.suffix in SOURCE_SUFFIX
        layer = find_core_layer(map_layer, relative, is_source)
        if layer is None:
            if "/" in relative:
                list_unknown.append(relative)
            continue   # 바로 아래 헤더(pch · CoreMinimal 진입 헤더)는 층이 없다
        (map_source if is_source else map_header).setdefault(layer, []).append(relative if is_source else f"Core/{relative}")
    if list_unknown:
        raise GeneratorError(rule_file, f"층 표에 없는 Core 파일: {', '.join(sorted(list_unknown)[:20])} — [layer] 에 층을 정해 넣으세요")
    require_no_stale_keys(map_layer, (root_dir,), rule_file.name)
    return data, map_source, map_header


def collect_core_layer_guards() -> dict[str, tuple[list[str], str]]:
    _, map_source, map_header = collect_core_layers()
    return collect_upper_layer_guards("Core", sorted(set(map_source) | set(map_header)), map_header,
                                      "Core layer header @HEADER@ is above layer {layer} and cannot be included from layer {layer} Core code (Config/Rules/Layers/CoreLayers.toml). "
                                      "A lower layer must not see an upper one: move what you need down, or report through SW_LOW_LEVEL_REPORT.")


def generate_core_layer_guards(output_path: Path) -> None:
    """
    Core 층 표(`CoreLayers.toml` 의 `[layer]` · `[sublayer]`)를 `CoreLayers.cmake` 로 옮긴다 — Source/Core/CMakeLists.txt 가 층마다 부분 · 가드 · pch 를 짓는다.
    표에 없는 폴더의 파일이나 파일이 없는 표 줄이 있으면 멈춘다.
    """
    rule_file = get_layer_table_path("Core")
    data, map_source, map_header = collect_core_layers()
    list_layer = sorted(set(map_source) | set(map_header))
    header = f"""# ==============================================================================
# AUTO-GENERATED by Scripts/generators/module_layer_guards.py — do not edit.
#
# 출처: Config/Rules/Layers/{rule_file.name} 의 [layer] · [sublayer] 와 Source/Core 의 파일(판정은 common/layer_table.find_core_layer — 린트와 같다).
# 쓰는 곳: Source/Core/CMakeLists.txt — 층마다 OBJECT 부분 · 위 층 #error 가드 · 층별 pch.
#   SW_CORE_LAYER_<N>_SOURCES : 그 층의 .cpp · .c(Source/Core 기준. 바로 아래 .cpp 는 맨 위 층)
#   SW_CORE_LAYER_<N>_HEADERS : 그 층의 헤더(Source 기준 — include 줄과 같은 모양)
#   SW_CORE_FOLDER_LAYER_<폴더> : [layer] 폴더의 층(링크 · 정의를 층으로 가르는 자리가 읽는다)
# =============================================================================="""
    list_line = [header, "", f'set(SW_CORE_LAYER_LIST "{";".join(str(layer) for layer in list_layer)}")']
    for layer in list_layer:
        list_line.append(f'set(SW_CORE_LAYER_{layer}_SOURCES "{";".join(sorted(map_source.get(layer, [])))}")')
        list_line.append(f'set(SW_CORE_LAYER_{layer}_HEADERS "{";".join(sorted(map_header.get(layer, [])))}")')
    for key, layer in data["layer"].items():
        list_line.append(f"set(SW_CORE_FOLDER_LAYER_{key} {layer})")
    list_line.append("")
    file_count = sum(len(v) for v in map_source.values()) + sum(len(v) for v in map_header.values())
    write_generated_file(output_path, "\n".join(list_line), tag="CoreLayers", summary=f"{file_count} files · {len(list_layer)} layers")


def collect_all_module_layer_guards() -> dict[str, tuple[list[str], str]]:
    """Engine · GameFramework · Core 층 부분의 가드와 `[folderGuard]` 가드 전부(가드 이름 → (막는 헤더, 글))."""
    map_guard = collect_core_layer_guards()
    for table in LIST_LAYER_TABLE:
        map_guard.update(collect_module_layer_guards(table._module))
        map_guard.update(collect_folder_guards(table._module))
    return map_guard


class ModuleLayerGuardsGenerator(CodeGenerator):
    def generate(self, output_dir: Path) -> None:
        for table in LIST_LAYER_TABLE:
            generate_module_layer_guards(table._module, output_dir / f"{table._module}Layers.cmake")
        generate_core_layer_guards(output_dir / "CoreLayers.cmake")
        # 가드 파일은 CMake 대신 여기서 쓴다(타깃 가드와 같은 함수). `cpp-syntax-check` 가 워크트리 표로 같은 가드를 다시 만들 수 있게 판정을 한 곳에 둔다.
        write_guard_set(output_dir.parent, collect_all_module_layer_guards())
