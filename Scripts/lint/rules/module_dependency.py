"""
Scripts/lint/rules/module_dependency.py

모듈(키트 · 에디터 확장 · 게임 · 개발 기능)이 직접 include 하는 헤더의 주인 모듈이 그 모듈의 `_listDependency`(자기 포함)에 없으면 막는다.

왜 따로 보는가. 타깃 경계(`lint layers` 의 `targets` 갈래)는 include 를 따라 닿는 헤더를 전이 폐쇄까지 연다. 그런데 개발 기능 DLL 의 섀도 복사는 DLL 이 import 하는 모듈이
직접 의존 목록에 있는지 본다(`ModuleShadowCopy` 의 `ModuleImportsButDoes`). 직접 include 한 헤더의 모듈은 그 DLL 이 곧 import 하는 모듈이라, 직접 목록에 없으면 로드 때에야 진다.
이 규칙은 타깃 경계와 같은 함수(`collect_header_owners`)로 직접 include 줄만 직접 의존 목록에 대조한다.
직접 목록인 까닭: 의존 `A` 가 의존하는 `B` 의 헤더를 직접 include 해 쓰면 `A` 를 거치지 않고 `B` 를 import 하므로, 전이 폐쇄 안이어도 `_listDependency` 에 `B` 를 적어야 한다.
매니페스트(`*.module.json`)가 바뀌면 다른 파일의 판정도 바뀌므로 저장소 전체를 다시 본다. 매니페스트는 색인(`repo_index`)에서 읽어 커밋 훅이 스테이지 밖 파일을 열지 않는다.

  py -3 -m Scripts lint module-dependency [--self-check]
"""

from __future__ import annotations

import json
from typing import Mapping, Sequence

from common.include_graph import QUOTED_INCLUDE
from common.cpp_text import get_line_of
from common.module_manifest import MANIFEST_SUFFIX, ModuleManifest, add_game_kit_dependencies
from common.project_constants import CPP_LAYERED_SUFFIXES
from common.project_paths import SOURCE_ROOT
from common.layer_rules import MODULE_KINDS, collect_header_owners, extract_manifest, make_manifest
from common.repo_index import LintScope, list_repo_files, make_whole_scope, open_facts
from lint.lint_rule import LintRule, SourceFile


def find_includes(text: str) -> list[list]:
    """@p text 의 `#include "<경로>"` 줄(`[줄, 경로]`). 폴더가 없는 이름은 `Source/` 기준 경로가 아니라 보지 않는다."""
    return [[get_line_of(text, match.start()), match.group(1)] for match in QUOTED_INCLUDE.finditer(text) if "/" in match.group(1)]


def find_dependency_problems(map_include: Mapping[str, Sequence[Sequence]], list_module: list[ModuleManifest]) -> list[str]:
    """@p map_include(경로 → `[줄, include]`)에서 모듈 밖 헤더를 `_listDependency` 에 적지 않고 include 한 줄. 전이 의존은 인정하지 않는다(머리 글)."""
    map_folder_of_name = {module.name: module.folder for module in list_module if module.kind != "Game"}
    map_visible = {module.folder: {module.folder, *(map_folder_of_name[name] for name in module.list_dependency if name in map_folder_of_name)}
                   for module in list_module if module.kind in MODULE_KINDS}
    map_name = {module.folder: module.name for module in list_module}
    list_header = sorted({path[len(SOURCE_ROOT):] for path in map_include} | {include for list_row in map_include.values() for _, include in list_row})
    map_owner = collect_header_owners(list_header, list_module)
    list_problem: list[str] = []
    for path, list_row in sorted(map_include.items()):
        includer = map_owner.get(path[len(SOURCE_ROOT):])
        if includer is None:
            continue
        set_visible = map_visible[includer]
        for line, include in list_row:
            owner = map_owner.get(include)
            if owner is not None and owner not in set_visible:
                list_problem.append(f"{path}:{line}: #include \"{include}\" 는 모듈 {map_name[owner]} 의 헤더인데 {map_name[includer]} 의 _listDependency 에 없다 — "
                                    f"{map_name[includer]}.module.json 에 {map_name[owner]} 를 적거나 공유 형식을 아래로 내린다")
    return list_problem


class ModuleDependencyRule(LintRule):
    id = "module-dependency"
    group = "경계"
    blocks = "모듈이 직접 include 하는 헤더의 모듈이 _listDependency 에 없는 것"
    why_not_type = "include 는 파일 글이고 매니페스트 의존은 JSON 이라 형식이 잇지 못한다. 링크는 전이 의존만으로도 지난다"
    roots = (SOURCE_ROOT,)
    suffixes = CPP_LAYERED_SUFFIXES
    caches_inspect = True

    def inspect(self, file: SourceFile) -> list[list]:
        return find_includes(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, Sequence[Sequence]]) -> list[str]:
        if not scope.whole_repo and any(path.endswith(MANIFEST_SUFFIX) for path in (*scope.list_file, *scope.list_removed)):
            return self.list_problems(make_whole_scope(self.root))   # 의존이 바뀌면 바뀌지 않은 파일의 판정도 바뀐다
        if not found:
            return []
        list_path = [path for path in list_repo_files(self.root) if path.startswith(SOURCE_ROOT) and path.endswith(MANIFEST_SUFFIX)]
        facts = open_facts(self.root, "module-dependency", [__file__], list_path, extract_manifest, contribute=lambda path, fact: [] if fact is None else [json.dumps([path, *fact])])
        return find_dependency_problems(found, add_game_kit_dependencies([make_manifest(*fact) for fact in sorted(json.loads(token) for token in facts.summary)]))

    def self_check(self) -> None:
        list_module = [make_manifest("Source/Game/Framework/Kits/A/B/Alpha/Runtime/Game_Alpha.module.json", "Game_Alpha", "Kit", ["Game_Beta"]),
                       make_manifest("Source/Game/Framework/Kits/A/B/Beta/Runtime/Game_Beta.module.json", "Game_Beta", "Kit", []),
                       make_manifest("Source/Game/Framework/Kits/A/B/Gamma/Runtime/Game_Gamma.module.json", "Game_Gamma", "Kit", [])]
        alpha, beta, gamma = (f"Game/Framework/Kits/A/B/{name}/Runtime" for name in ("Alpha", "Beta", "Gamma"))
        map_include = {f"Source/{alpha}/A.cpp": [[1, f"{beta}/B.h"], [2, f"{alpha}/A.h"], [3, "Core/Base/X.h"], [4, f"{gamma}/G.h"]]}
        list_problem = find_dependency_problems(map_include, list_module)
        assert len(list_problem) == 1 and ":4:" in list_problem[0] and "Game_Gamma" in list_problem[0], list_problem
        assert find_dependency_problems({"Source/Engine/X.cpp": [[1, f"{gamma}/G.h"]]}, list_module) == [], "모듈 밖 파일은 모듈 의존이 없다"
        assert find_includes('#include "A/B.h"\n#include <vector>\n#include "Local.h"\n// #include "C/D.h"\n  #include "E/F.h"\n') == [[1, "A/B.h"], [5, "E/F.h"]]
