"""
Scripts/lint/rules/layer_grid.py

층 격자(`Config/Rules/Layers/LayerGrid.toml`). Source 의 C++ 파일마다 칸(높이 · 종류)을 정하고, 높이나 종류가 더 높은 칸의 헤더를 include 하면 어긋남이다.
층 표(`layers`)는 모듈 안 폴더 순서를, 타깃 가드는 타깃마다 막을 접두를 본다. 격자는 그 위의 상한이라 둘과 겹치지 않는다.
- 칸은 가장 긴 `[cell]` 접두로 정하고, 런타임 모듈 안 `Dev/` · 키트 `Editor/` 는 개발 폴더 표(`DevFolders.json`)를 읽어 종류를 올린다.
- include 는 `layers` 와 같은 글(`QUOTED_INCLUDE`)을 Source 기준 경로로만 푼다. 같은 폴더 기준 include 는 `layers` 가 막는다.
- 지금 어긋남은 기준선(`Config/Rules/Lint/LayerGridBaseline.json`, 파일 → include → 수)에 둔다. 기준선에 없는 어긋남은 지고, 고친 줄은 `--ratchet` 으로 뺀다.

shortcut: 단위 테스트(`Test/`)는 보지 않는다. 테스트 짝을 모듈 칸으로 읽을지는 Foundation 폴더를 세울 때 정한다.

    py -3 -m Scripts lint layer-grid [--self-check | --ratchet | --accept <파일…>]
"""

from __future__ import annotations

import functools
from dataclasses import dataclass
from pathlib import Path
from typing import Mapping, Sequence

from common.compile_database import QUOTED_INCLUDE
from common.config_file import ConfigError, require_config, require_value
from common.layer_table import find_layer_key
from common.project_constants import CPP_LAYERED_SUFFIXES
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_staged_renames
from lint.rule_tables import Baseline

GRID_FILE = "Config/Rules/Layers/LayerGrid.toml"
DEV_FOLDERS_FILE = "Config/Rules/Build/DevFolders.json"
SOURCE = "Source/"
RATCHET_COMMAND = "py -3 -m Scripts lint layer-grid --ratchet"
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
    list_folder = tuple(FolderKind(value[len(SOURCE):], folder, find_index(list_kind, folder, section), value.endswith(f"/{folder}/"))
                        for section, folder in FOLDER_SECTIONS for value in dev_folders.get(section, {}))
    return LayerGrid(list_height, list_kind, map_cell, list_folder)


def find_runtime_dev_roots(grid: LayerGrid, dev_folders: Mapping) -> list[str]:
    """개발 전용 모듈 뿌리(`_devModuleRoots`)인데 격자가 Runtime 칸으로 읽는 곳 — 두 표가 엇갈리면 배포 분류가 둘이 된다."""
    return [f"{GRID_FILE}: `{root}` 는 {DEV_FOLDERS_FILE} 의 개발 전용 모듈인데 격자는 Runtime 칸이다 — [cell] 에 Dev · Editor 종류로 적는다"
            for root in dev_folders.get("_devModuleRoots", {}) if (cell := grid.find_cell(root[len(SOURCE):] + "x.h")) is not None and cell[1] == 0]


def find_violations(grid: LayerGrid, found: Mapping[str, Sequence[str]], set_repo: set[str]) -> tuple[dict[str, dict[str, int]], list[str]]:
    """@p found 는 저장소 기준 경로 → include 글이다. (파일 → 어긋난 include → 수, 칸이 없는 파일의 문제 줄)."""
    actual: dict[str, dict[str, int]] = {}
    list_problem: list[str] = []
    for path, list_include in found.items():
        cell = grid.find_cell(path[len(SOURCE):])
        if cell is None:
            list_problem.append(f"{path}: 격자 칸이 없다 — {GRID_FILE} 의 [cell] 에 높이 · 종류를 적는다")
            continue
        for include in list_include:
            target = grid.find_cell(include) if f"{SOURCE}{include}" in set_repo else None
            if target is not None and (target[0] > cell[0] or target[1] > cell[1]):
                counts = actual.setdefault(path, {})
                counts[include] = counts.get(include, 0) + 1
    return actual, list_problem


class LayerGridRule(LintRule):
    id = "layer-grid"
    group = "경계"
    blocks = "높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가 더 높은 칸의 헤더를 include 함(지금 어긋남은 기준선)"
    why_not_type = "Source 가 모든 타깃의 include 루트라 빌드는 타깃 가드에 적은 접두만 막는다. 격자의 칸은 아직 타깃 · 폴더와 맞지 않는다(Foundation 은 폴더가 없다)"
    tables = ("Baseline",)
    inputs = (GRID_FILE, DEV_FOLDERS_FILE)
    baseline_comment = ("층 격자 기준선 — 파일 → 격자를 어긴 include → 수. lint `layer-grid` 가 읽고 `--ratchet` 이 고친 줄을 뺀다. "
                        "새 어긋남은 받지 않는다(층 격자는 Config/Rules/Layers/LayerGrid.toml).")

    roots = (SOURCE,)
    suffixes = CPP_LAYERED_SUFFIXES
    skip_parts = frozenset({"ThirdParty"})

    @functools.cached_property
    def dev_folders(self) -> dict:
        return require_config(self.root / DEV_FOLDERS_FILE)

    @functools.cached_property
    def grid(self) -> LayerGrid:
        path = self.root / GRID_FILE
        return make_grid(require_config(path), self.dev_folders, path)

    def inspect(self, file: SourceFile) -> list[str]:
        return QUOTED_INCLUDE.findall(file.text)

    def count_baseline(self, scope: LintScope, found: Mapping[str, list[str]]) -> Mapping[str, dict[str, int]]:
        return find_violations(self.grid, found, set(list_repo_files(self.root)))[0]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = find_runtime_dev_roots(self.grid, self.dev_folders) if scope.whole_repo else []
        if not list_path:
            return list_problem
        actual, list_uncovered = find_violations(self.grid, {path: found.get(path, []) for path in list_path}, set(list_repo_files(self.root)))
        baseline = Baseline.load(self.root, self.id)
        for path, include, limit, count in baseline.find_changes(actual, list_path, read_staged_renames(self.root, scope)):
            if count > limit:
                target = self.grid.find_cell(include)
                list_problem.append(f"{path}: {self.grid.describe(self.grid.find_cell(path[len(SOURCE):]))} 칸이 {self.grid.describe(target)} 칸 헤더 `{include}` 를 include 한다 — "
                                    "격자는 높이 · 종류가 같거나 낮은 칸만 본다. 필요한 것을 아래 칸으로 내리거나 인터페이스로 의존을 뒤집는다")
            else:
                list_problem.append(baseline.describe_lowered(path, include, limit, count, RATCHET_COMMAND))
        return list_problem + list_uncovered + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])

    def self_check(self) -> None:
        table = {"heights": ["Core", "Engine", "Game"], "kinds": ["Runtime", "Dev", "Editor"],
                 "cell": {"Core": ["Core", "Runtime"], "Core/Up.h": ["Engine", "Runtime"], "Engine": ["Engine", "Runtime"], "Dev/Engine": ["Engine", "Dev"],
                          "Editor": ["Engine", "Editor"], "Kits": ["Game", "Runtime"], "Engine/Scene": ["Engine", "Runtime"]}}
        dev_folders = {"_devFolderAllowed": {"Source/Kits/": "", "Source/Engine/Scene/Dev/": ""}, "_editorFolderAllowed": {"Source/Kits/": ""},
                       "_devModuleRoots": {"Source/Dev/Engine/": "", "Source/Editor/": ""}}
        grid = make_grid(table, dev_folders, Path(GRID_FILE))
        assert grid.find_cell("Core/Up.h") == (1, 0), "더 긴 파일 키가 칸을 정한다"
        assert grid.find_cell("Kits/A/B/Dev/x.h") == (2, 1) and grid.find_cell("Kits/A/Editor/y.h") == (2, 2), "키트 아래 어느 Dev/ · Editor/ 든 종류를 올린다"
        assert grid.find_cell("Kits/A/Dev.h") == (2, 0), "파일 이름은 폴더가 아니다"
        assert grid.find_cell("Engine/Scene/Dev/z.h") == (1, 1) and grid.find_cell("Engine/Scene/Other/Dev/z.h") == (1, 0), "`Dev/` 로 끝나는 값은 그 폴더 하나"
        assert grid.find_cell("Game/Samples/g.h") is None
        assert find_runtime_dev_roots(grid, dev_folders) == []
        assert len(find_runtime_dev_roots(grid, {"_devModuleRoots": {"Source/Engine/": ""}})) == 1, "개발 전용 모듈이 Runtime 칸이면 진다"
        set_repo = {f"{SOURCE}{path}" for path in ("Core/a.h", "Core/Up.h", "Engine/e.h", "Dev/Engine/d.h", "Editor/ed.h", "Kits/A/Dev/k.h")}
        found = {"Source/Core/a.cpp": ["Core/a.h", "Core/Up.h", "Engine/Gen.gen.h", "Engine/e.h"],
                 "Source/Engine/e.cpp": ["Core/a.h", "Dev/Engine/d.h", "Editor/ed.h"],
                 "Source/Dev/Engine/d.cpp": ["Engine/e.h", "Editor/ed.h"],
                 "Source/Kits/A/Dev/k.cpp": ["Dev/Engine/d.h", "Engine/e.h"],
                 "Source/Game/Samples/g.cpp": []}
        actual, list_uncovered = find_violations(grid, found, set_repo)
        assert actual == {"Source/Core/a.cpp": {"Core/Up.h": 1, "Engine/e.h": 1}, "Source/Engine/e.cpp": {"Dev/Engine/d.h": 1, "Editor/ed.h": 1},
                          "Source/Dev/Engine/d.cpp": {"Editor/ed.h": 1}}, actual
        assert len(list_uncovered) == 1 and "Game/Samples/g.cpp" in list_uncovered[0], "칸이 없는 파일은 진다"
        baseline = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/Core/a.cpp": {"Core/Up.h": 1, "Engine/e.h": 1, "Engine/gone.h": 1}}})
        list_change = baseline.find_changes(actual, ["Source/Core/a.cpp", "Source/Engine/e.cpp"], {})
        assert ("Source/Core/a.cpp", "Engine/gone.h", 1, 0) in list_change and ("Source/Engine/e.cpp", "Editor/ed.h", 0, 1) in list_change, "고친 줄은 줄고 새 줄은 는다"
        assert ("Source/Core/a.cpp", "Core/Up.h", 1, 1) not in list_change, "기준선의 줄은 통과한다"
