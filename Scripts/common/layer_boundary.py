"""
Scripts/common/layer_boundary.py

층 · 폴더 · 에디터 View 경계 — 파일마다 include 하면 안 되는 헤더를 층 표(`Config/Build/Layers/{Core,Engine,GameFramework,Editor}Layers.toml`)로 낸다.
린트 `layers` 의 `targets` 갈래가 타깃 가드(`target_rules`)와 합쳐 include 그래프를 끝까지 따라간다(헤더를 거친 include 도 닿으면 진다).

- 층: 층 N 의 파일은 같은 모듈의 N 보다 위 층 헤더를 보지 못한다. 에디터 `[prelude]` 잎 헤더는 어느 층에서나 본다. 단위 테스트 짝(`Test/Unit/<모듈 경로>`)은 모듈의 층을 따른다.
- `[folderGuard]`: 폴더의 .cpp 가 적힌 헤더를 보지 못한다(같은 층 안에서 물리가 OS 시계를 읽는 것을 막는다).
- 에디터 Model(모델 층 · `Model` 폴더의 .cpp): View 헤더(`Model` 밖, `[modelViewExempt]` · `[modelLayer]` 아닌 층)를 보지 못한다. 확장 모듈의 Model 은 자기 모듈의 `Model` 밖 헤더도. 바깥 ImGui 계열 헤더(`IMGUI_HEADER_NODE`)도 보지 못한다.
- 에디터 View(뷰 층의 `Model` 밖 .cpp): `[panelViewGuard]` 에 맞는 모델 · 씬 헤더를 보지 못한다. `[panelViewExempt]` · `[extensionViewExempt]` 와 테스트는 빠진다.

파일 목록은 호출자가 준다(린트는 git 목록, 커밋 훅에서는 스테이지 기준).
"""

from __future__ import annotations

import re
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

from common.layer_table import (EDITOR_COMMON_FOLDER, EDITOR_ROOT_LAYER, MODULE_ROOT_FOLDER, find_core_layer, find_layer, get_editor_layer_name,
                                read_core_layer_map, read_layer_table)
from common.project_constants import CPP_HEADER_SUFFIXES
from common.project_paths import SOURCE_ROOT, is_test_path, to_source_form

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


def find_owner(path: str, list_folder: Sequence[str]) -> str | None:
    """@p list_folder 가운데 @p path 를 안에 둔 첫 폴더. 중첩 폴더(`NetSimulation/Editor` 는 `NetSimulation` 안이지만 따로다)를 가리려면 긴 것부터 준다."""
    return next((folder for folder in list_folder if path.startswith(folder + "/")), None)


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
    map_core_layer: dict[str, int]
    list_extension: list[str]                           # 확장 모듈 폴더(`Source/` 기준)

    def find_module_layer(self, path: str) -> tuple[str, str, int] | None:
        """(모듈, 모듈 폴더 아래 경로, 층). 층이 없는 파일(표 밖 모듈 · Core 바로 아래 헤더 · Core 테스트)은 None."""
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        for module, root in MODULE_ROOT_FOLDER.items():
            if not relative.startswith(root + "/"):
                continue
            inside = relative[len(root) + 1:]
            if module == "Core":   # Core 테스트는 맨 위 층 부분이 짓는다 — 위 층이 없다
                layer = None if is_test_path(path) else find_core_layer(self.map_core_layer, inside, path.endswith(COMPILED_SUFFIXES))
            elif module == "Editor":
                layer = self.map_table[module]["layer"].get(get_editor_layer_name(inside))
            else:
                layer = find_layer(self.map_table[module]["layer"], inside)
            return None if layer is None else (module, inside, layer)
        return None

    def has_layer_pch(self, path: str) -> bool:
        """Core 층 부분의 `#include "pch.h"` 는 `CoreMinimal.h` 에서 그 층 이하만 담은 생성 헤더다(Source/Core/CMakeLists.txt) — `Source/Core/pch.h` 를 따라가지 않는다."""
        place = self.find_module_layer(path)
        return place is not None and place[0] == "Core"

    def find_guards(self, path: str) -> tuple[str, ...]:
        """저장소 기준 @p path 가 받는 가드 이름. 층 가드는 모든 C++ 파일이, 폴더 · View · Model 가드는 컴파일하는 파일만 받는다."""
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
        return tuple(sorted(list_name))

    def _find_view_guards(self, path: str, place: tuple[str, str, int] | None) -> list[str]:
        relative = to_source_form(path).removeprefix(SOURCE_ROOT)
        table = self.map_table["Editor"]
        extension = find_owner(relative, self.list_extension)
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
        if layer_name in table["modelLayer"] or (b_model_folder and layer_name != EDITOR_COMMON_FOLDER):
            return [EDITOR_MODEL_VIEW]
        # 층 이름 줄은 그 층의 파일만, 나머지 줄은 경로 아래 파일이다(`Common` 줄이 `Common/GUI` 층까지 열지 않는다).
        b_exempt = any(layer_name == entry if entry in table["layer"] else inside == entry or inside.startswith(entry + "/") for entry in table["panelViewExempt"])
        return [] if is_test_path(path) or b_exempt else [EDITOR_PANEL_VIEW]


def read_layer_boundary_rules(project_root: Path, list_path: Sequence[str], list_extension: Sequence[str]) -> LayerBoundaryRules:
    """@p list_path 는 저장소의 C++ 파일, @p list_extension 은 확장 모듈 폴더(`Source/` 기준). 표와 폴더의 어긋남은 configure 생성기가 멈춘다."""
    map_table = {module: read_layer_table(module, project_root) for module in MODULE_ROOT_FOLDER}
    denial = LayerBoundaryRules({}, {}, map_table, read_core_layer_map(map_table["Core"]), list(list_extension))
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
        extension = find_owner(relative, list_extension)
        if extension is not None and f"/{MODEL_FOLDER}/" not in relative and relative not in editor["modelViewAllowed"]:
            map_guard[f"{extension}.modelView"].add(path)
    for (module, layer), set_header in sorted(map_layer_header.items()):
        name = f"{module}Layers.layer{layer}"
        map_guard[name] = set_header
        denial.map_layer_guard.setdefault(module, []).append((layer, name))
    for module in FOLDER_GUARD_MODULES:
        for folder, list_header in map_table[module].get(FOLDER_GUARD_SECTION, {}).items():
            map_guard[f"{module}Layers.{FOLDER_GUARD_SECTION}:{folder}"] = {SOURCE_ROOT + header for header in list_header}
    denial.map_guard.update({name: frozenset(headers) for name, headers in map_guard.items()})
    return denial
