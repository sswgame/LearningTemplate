"""
Scripts/lint/rules/layers.py

경계 규칙 — 층 · 타깃 · 격자의 include 방향(`layers`), 모듈 매니페스트 의존(`module-dependency`), 헤더 포함 수 상한(`header-include-limits`).
"""

from __future__ import annotations

import functools
import graphlib
import json
import posixpath
import re
from collections import Counter
from pathlib import Path
from typing import Any, Iterable, Mapping, Sequence

from common import layer_rules, module_manifest
from common.command_output import Problem
from common.config_file import require_config, require_value
from common.cpp_text import NAMESPACE_OPEN, get_line_of, strip_code
from common.git import run_git
from common.include_graph import QUOTED_INCLUDE
from common.layer_rules import (CMAKE_LISTS, EDITOR_ROOT_LAYER, GRID_FILE, LayerGrid, MODULE_TYPES, TARGET_FOLDER_FILE, TARGET_LAYERS_FILE, collect_header_owners,
                                extract_includes, extract_internal_access, extract_manifest, find_layer_key, find_runtime_dev_roots, find_target_problems,
                                get_layer_table_path, make_grid, make_manifest, read_guard_rules, read_layer_boundary_rules, read_layer_grid, read_layer_table,
                                read_target_rules)
from common.module_manifest import MANIFEST_SUFFIX, ModuleManifest, add_default_dependencies
from common.project_constants import CPP_HEADER_SUFFIXES, CPP_LAYERED_SUFFIXES, CPP_TEXT_SUFFIXES, DEV_FOLDERS_FILE
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_FOLDER, SOURCE_ROOT, TEST_FOLDER, TEST_ROOT, to_source_form
from common.repo_index import (LintScope, expand_facts, fold_facts, get_repo_digest, get_repo_file_set, list_folder_files, list_repo_files, make_whole_scope, open_facts,
                               read_staged_renames)
from common.script_command import CommandError
from lint.source_facts import collect_pch_closure, compute_closure, open_include_facts, read_edges, resolve_edges
from lint.lint_rule import Baseline, LintRule, RulePart, SourceFile


# ------------------------------------------------------------------------------
# 층 표(`Config/Build/Layers/{Foundation,Engine,GameFramework,Editor}Layers.toml`)와 타깃 표(`TargetLayers.toml`)로 include 의 방향을 본다. 갈래는 같은 include 글을 읽는다.
# Core 는 폴더 층이 없다 — include 는 파일 순환만 막는다(`filecycles`, Source 전체). `CoreLayers.toml` 은 CMake 의 층별 pch 용이다.
#
# 0. 파일 순환(`filecycles`): Source 의 파일이 include 를 따라 자기 자신에 닿는다(`graphlib` 위상 정렬). `#if` 로 막힌 include 도 센다.
# 1. 폴더 기준 include(`includes`): Source 의 파일이 같은 폴더 기준으로 풀리는 include(`"Foo.h"`)를 쓴다. 다른 갈래는 `Source` 기준 글로 헤더를 찾는다.
# 2. 같은 층 순환(`cycles`): 엔진 · Foundation 층 표의 같은 층 두 폴더(표의 키)가 서로 include 한다. 같은 층은 한 부분이라 가드가 없다 — 폴더마다 부분을 나누면 층이 수십 개가
#    되고 층 번호가 폴더 순서를 흉내 낼 뿐이다. 한 방향 include 는 두고 두 방향만 막는다. 아직 순환이 남은 층은 표의 `[sameLayerCycle]`("층 번호" = "까닭")에 적는다.
#    순환은 두 방향이 모두 있어야 보이므로 저장소 전체 색인(`repo_index` — 바뀐 파일만 다시 뽑는다)으로 판정한다.
# 3. 층 격자(`grid`, `Scripts/common/LayerGrid.toml`): Source 의 C++ 파일이 높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가
#    더 높은 칸의 헤더를 include 한다. 층 표는 모듈 안 폴더 순서를, 타깃 가드는 타깃마다 막을 접두를 본다. 격자는 그 위의 상한이다(칸 판정은 `common/layer_rules.py`).
#    include 는 Source 기준 경로로만 푼다(같은 폴더 기준 include 는 1 이 막는다). 지금 어긋남은 기준선(`LayersBaseline.json`, 파일 → include → 수)에 두고,
#    기준선에 없는 어긋남은 지고, 고친 줄은 `--ratchet` 으로 뺀다. shortcut: 단위 테스트(`Test/`)는 보지 않는다. 테스트 짝을 모듈 칸으로 읽을지는 Foundation 폴더를 세울 때 정한다.
#
# 4. 경계(`targets`, `common/layer_rules.py`): 파일이 볼 수 없는 헤더에 include 를 따라 닿는다 — 타깃 · 모듈 의존 · 개발 전용 ·
#    서버 / 클라이언트 구성, 모듈 안 층(아래 층 → 위 층), `[folderGuard]`, 에디터 Model ↔ View. 빌드 가드가 없어 이 갈래가 유일한 검사다.
#    헤더의 `#error` 내부 가드(`EngineSubsystems.h`)만은 컴파일도 잡지만, 컴파일 없이 갈래를 합치므로 여기서 먼저 본다.
#    전이 include 도 잡으므로 Source · Test 의 include 그래프 전체를 본다. `#if` 로 막힌 include 도 센다.
#
# 파일의 층은 생성기와 같은 함수(`common/layer_rules.py`)로 정한다(가장 긴 키가 이긴다).
#
#   py -3 -m Scripts lint layers [--self-check | --ratchet | --accept <파일…>]
# ------------------------------------------------------------------------------
def _find_relative_includes(found: Mapping[str, Sequence[str]], set_repo: set[str]) -> list[Problem]:
    """@p found 는 저장소 기준 경로 → include 글이다. 같은 폴더 기준으로 풀리는 include(`"Foo.h"` · `"../Foo.h"` · `"Model/Foo.h"`)를 찾는다.

    include 는 `Source` 기준 전체 경로로 쓴다. 경계 판정(`targets`)과 격자(`grid`)가 그 글로 헤더를 찾는다.
    생성 파일 · 셰이더처럼 include 자리로만 풀리는 글은 폴더 기준으로 파일이 없어 걸리지 않는다.
    """
    list_problem: list[Problem] = []
    for path, list_include in found.items():
        folder = path.rpartition("/")[0]
        for include in list_include:
            if include == "pch.h":   # 미리 컴파일 머리 — 모듈 자리의 pch.h 를 뜻하는 관례다
                continue
            if posixpath.normpath(f"{folder}/{include}") in set_repo and f"{SOURCE_ROOT}{include}" not in set_repo:
                list_problem.append(Problem(f"`#include \"{include}\"` 는 같은 폴더 기준으로 풀린다 — Source 기준 전체 경로로 쓴다", path))
    return list_problem


def _find_module_includes(module: str, text: str) -> list[str]:
    """글 하나가 include 하는 `<module>/` 아래 경로(모듈 기준) — 위 층 갈래와 같은 include 글(`QUOTED_INCLUDE`)에서 고른다."""
    head = module + "/"
    return [include[len(head):] for include in QUOTED_INCLUDE.findall(text) if include.startswith(head)]


def _count_include_pairs(map_layer: dict[str, int], map_include: dict[str, list[str]]) -> Counter[tuple[str, str]]:
    """같은 층의 다른 키 사이 include 수 — (include 하는 키, include 되는 키). `map_include` 는 모듈 기준 경로 → include 목록."""
    counter: Counter[tuple[str, str]] = Counter()
    for relative, list_include in map_include.items():
        source = find_layer_key(map_layer, relative) or (EDITOR_ROOT_LAYER if "/" not in relative and EDITOR_ROOT_LAYER in map_layer else None)
        if source is None:
            continue
        for include in list_include:
            target = find_layer_key(map_layer, include)
            if target is not None and target != source and map_layer[target] == map_layer[source]:
                counter[(source, target)] += 1
    return counter


def _find_cycles(table_path: str, map_layer: dict[str, int], counter: Counter[tuple[str, str]], set_allowed_layer: set[int]) -> list[Problem]:
    list_problem: list[Problem] = []
    for (source, target), count in sorted(counter.items()):
        back = counter.get((target, source), 0)
        if back and source < target and map_layer[source] not in set_allowed_layer:
            list_problem.append(Problem(f"층 {map_layer[source]}: {source} ↔ {target} ({count}/{back}) — 같은 층 폴더가 서로 include 한다. 한쪽을 위 층으로 올리거나 창구를 아래로 내려 방향을 하나로", table_path))
    return list_problem


def _count_pairs(map_layer: dict[str, int], module: str, list_source: Iterable[tuple[str, str]]) -> Counter[tuple[str, str]]:
    return _count_include_pairs(map_layer, {relative: _find_module_includes(module, text) for relative, text in list_source})


def _read_pairs(project_root: Path, module: str, map_layer: dict[str, int]) -> Counter[tuple[str, str]]:
    """같은 층 키 사이 include 수 — 파일마다의 include 는 색인(`repo_index`)에 두고(바뀐 파일만 다시 뽑는다), 판정은 파일마다 접은 쌍의 수(요약)만 읽는다."""
    head = f"{SOURCE_ROOT}{module}/"
    list_path = [path for path in list_folder_files(project_root, head) if path.endswith(CPP_LAYERED_SUFFIXES)]
    facts = open_facts(project_root, f"layers-{module}", [__file__, str(get_layer_table_path(module, project_root))], list_path,
                      lambda _, text: _find_module_includes(module, text), errors="replace",
                      contribute=lambda path, list_include: [f"{source}\t{target}" for (source, target), count in _count_include_pairs(map_layer, {path[len(head):]: list_include}).items()
                                                            for _ in range(count)])
    return Counter({tuple(token.split("\t")): count for token, count in facts.summary.items()})


def _find_include_cycle(edges: Mapping[str, Sequence[str]]) -> list[Problem]:
    """@p edges(Source 기준 파일 → include 하는 파일)의 순환 하나를 문제 줄로. 없으면 빈 목록. 여럿이면 고칠 때마다 다음 것이 나온다."""
    try:
        graphlib.TopologicalSorter(edges).prepare()
    except graphlib.CycleError as error:
        # `args[1]` 은 뒤 노드가 앞 노드를 include 하는 차례다 — 뒤집어 include 방향으로 적는다
        list_path = list(reversed(error.args[1]))
        return [Problem(f"include 순환: {' -> '.join(list_path)} — 한쪽을 전방 선언 · 아래 파일로 끊는다", SOURCE_ROOT + list_path[0])]
    return []


class FileCyclePart(RulePart):
    key = "filecycles"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        if not scope.whole_repo and not scope.touches((SOURCE_FOLDER,), CPP_LAYERED_SUFFIXES):
            return []
        facts = open_include_facts(self.root)   # include 줄과 파일 목록이 그대로면 그래프를 풀지 않는다(그래프 약 7 천 파일에 200 ms)
        return self.remember(scope, (facts.digest, get_repo_digest(self.root)), lambda: _find_include_cycle(resolve_edges(self.root, facts)))

    def self_check(self) -> None:
        assert _find_include_cycle({"a.h": ["b.h"], "b.h": ["c.h"], "c.h": []}) == [], "순환이 없으면 통과한다"
        list_problem = _find_include_cycle({"a.h": ["b.h"], "b.h": ["c.h"], "c.h": ["a.h"]})
        assert len(list_problem) == 1 and any(path in list_problem[0].message for path in ("a.h -> b.h", "b.h -> c.h", "c.h -> a.h")), list_problem


class RelativeIncludePart(RulePart):
    key = "includes"

    def selects(self, path: str) -> bool:
        # 상대 include 는 `targets` 갈래가 따라가지 못하는 자리를 만든다. Programs(따로 짓는 도구)는 층 · View 경계가 없어 뺀다.
        source_form = to_source_form(path)   # 단위 테스트 짝(`Test/Unit/<모듈 경로>`)도 본다
        return path.endswith(CPP_LAYERED_SUFFIXES) and source_form.startswith(SOURCE_ROOT) and not source_form.startswith(SOURCE_ROOT + "Programs/")

    def inspect(self, file: SourceFile) -> list[str]:
        return QUOTED_INCLUDE.findall(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[Problem]:
        if not found:
            return []   # 볼 C++ 파일이 없으면 저장소 목록(git ls-files, 약 500 ms)을 만들지 않는다
        return _find_relative_includes(found, get_repo_file_set(self.root))

    def self_check(self) -> None:
        set_repo = {"Source/Editor/Panels/P.h", "Source/Editor/Panels/Model/M.cpp", "Source/Editor/Panels/Model/N.h", "Source/Editor/Panels/pch.h"}
        for path, include in (("Source/Editor/Panels/x.cpp", "P.h"), ("Source/Editor/Panels/Model/M.cpp", "../P.h"), ("Source/Editor/Panels/Model/M.cpp", "N.h")):
            assert len(_find_relative_includes({path: [include]}, set_repo)) == 1, f"폴더 기준 include {include}"
        full = {"Source/Editor/Panels/Model/M.cpp": ["Editor/Panels/P.h", "pch.h", "Gen/Shader.hlsli", "M.cpp.gen.inl"], "Source/Editor/Panels/x.cpp": ["pch.h"]}
        assert _find_relative_includes(full, set_repo) == [], "Source 기준 경로 · pch.h · include 자리로만 풀리는 글은 통과한다"


class SameLayerCyclePart(RulePart):
    key = "cycles"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """커밋 훅은 그 모듈의 C++ 이 바뀌었을 때만 돈다."""
        list_problem: list[Problem] = []
        for module in ("Foundation", "Engine"):
            if not scope.whole_repo and not scope.touches((f"{SOURCE_ROOT}{module}",), CPP_LAYERED_SUFFIXES):
                continue
            table = read_layer_table(module, self.root)
            map_layer: dict[str, int] = table["layer"]
            set_allowed_layer = {int(layer) for layer in table.get("sameLayerCycle", {})}
            list_problem += _find_cycles(get_layer_table_path(module, self.root).relative_to(self.root).as_posix(), map_layer, _read_pairs(self.root, module, map_layer), set_allowed_layer)
        return list_problem

    def self_check(self) -> None:
        map_layer = {"A": 6, "B": 6, "C": 7, "A/Low": 5}
        list_source = [("A/x.cpp", '#include "Engine/B/y.h"\n'), ("B/y.cpp", '#include "Engine/A/x.h"\n'),
                      ("C/z.cpp", '#include "Engine/A/x.h"\n'), ("A/Low/w.cpp", '#include "Engine/B/y.h"\n')]
        counter = _count_pairs(map_layer, "Engine", list_source)
        assert counter == Counter({("A", "B"): 1, ("B", "A"): 1}), "다른 층 · 더 긴 키(A/Low)는 세지 않는다"
        assert len(_find_cycles("T.toml", map_layer, counter, set())) == 1, "A ↔ B 는 하나로 낸다"
        assert _find_cycles("T.toml", map_layer, counter, {6}) == [], "적은 층은 두고 본다"
        assert _find_cycles("T.toml", map_layer, _count_pairs(map_layer, "Engine", list_source[:1]), set()) == [], "한 방향은 통과한다"


def _extract_target_facts(path: str, text: str) -> list[Any] | None:
    """C++ 은 [include 글, 내부 가드], `CMakeLists.txt` 는 [없음, 내부 가드], 매니페스트는 매니페스트 사실이다. 색인 하나로 두어 커밋마다 파일 1 만 개의 키를 한 번만 견준다."""
    if path.endswith(MANIFEST_SUFFIX):
        return extract_manifest(path, text)
    return [None if path.endswith(CMAKE_LISTS) else extract_includes(path, text), extract_internal_access(path, text)]


class TargetIncludePart(RulePart):
    """타깃 · 모듈 · 층 · View 경계 — include 그래프를 끝까지 따라가 가드가 막는 헤더에 닿는 파일을 낸다(`common/layer_rules.py`).
    한 파일만 바뀌어도 그 파일을 거치는 다른 파일이 걸리므로 저장소 전체 색인(`repo_index`)으로 판정한다."""
    key = "targets"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        if not scope.whole_repo and not (scope.touches((SOURCE_FOLDER, TEST_FOLDER), CPP_LAYERED_SUFFIXES)
                                         or scope.touches((SOURCE_FOLDER,), (".module.json", CMAKE_LISTS))):
            return []
        # 판정은 요약(`contribute`)만 읽는다 — 커밋 훅은 스테이지 밖 파일도, 사실 줄도 읽지 않는다.
        list_source = [path for path in list_folder_files(self.root, SOURCE_ROOT) if path.endswith((*CPP_LAYERED_SUFFIXES, MANIFEST_SUFFIX, CMAKE_LISTS))]
        list_test = [path for path in list_folder_files(self.root, TEST_ROOT) if path.endswith(CPP_LAYERED_SUFFIXES)]
        facts = open_facts(self.root, "layers-targets", [__file__, layer_rules.__file__, module_manifest.__file__], list_source + list_test, _extract_target_facts, errors="replace",
                           contribute=fold_facts)

        def find_problems() -> list[Problem]:
            map_fact = expand_facts(facts.summary)
            list_module = add_default_dependencies([make_manifest(path, *fact) for path, fact in map_fact.items() if path.endswith(MANIFEST_SUFFIX)])
            map_code = {path: fact for path, fact in map_fact.items() if not path.endswith(MANIFEST_SUFFIX)}
            list_path = [path for path in list_source + list_test if path.endswith(CPP_LAYERED_SUFFIXES)]
            layers = read_layer_boundary_rules(self.root, list_path, [module.folder for module in list_module if module.category == "EditorExtension"],
                                               {path: access for path, (_, access) in map_code.items() if access is not None})
            map_include = {path: list_include for path, (list_include, _) in map_code.items() if list_include is not None}
            return find_target_problems(map_include, read_target_rules(self.root, list_repo_files(self.root), list_module), layers)

        # include 글 · 내부 가드 · 매니페스트 · 파일 목록 · 표(규칙의 판)가 그대로면 그래프를 다시 걷지 않는다. 본문만 고친 커밋이 이 갈래에 약 3 초를 썼다.
        return self.remember(scope, (facts.digest, get_repo_digest(self.root)), find_problems)


NAME_GUARDS = {"Core": "core", "Foundation": "foundation", "Engine": "engine", "Game/Framework/Runtime": "gameframework", "Dev/Tools": "devtools", "Editor": "editor"}   # 볼 타깃(`Source/` 기준 폴더) → 그 타깃의 [guard] 이름
# 밖에서 정의하는 안쪽 형식(`struct Owner::Event {`)은 끝 이름으로 센다 — 헤더의 안쪽 전방 선언(`struct Event;`)이 그 정의를 찾는다
TYPE_DEFINITION = re.compile(r"\b(?:class|struct)\s+(?:alignas\s*\([^)]*\)\s*)?(?:[A-Z][A-Z0-9_]*\s+)*(?:\w+\s*(?:<[^<>{};]*>\s*)?::\s*)*(\w+)\s*(?:final\s*)?(?::(?!:)|\{)")
TYPE_NAME_USE = re.compile(r"(?:\bfriend\s+(?:class|struct)\s+(?:\w+::)*(\w+)\s*;)|(?:(?:^|[;{}])[ \t]*(?:class|struct)\s+(?:[A-Z][A-Z0-9_]*\s+)*(\w+)\s*;)", re.MULTILINE)
# friend 함수 선언(`friend void Up::f();` · `friend R ns::f( … );`)의 한정 이름 — 함수 이름 앞의 `X::` 들(클래스 · 이름공간)
FRIEND_FUNCTION = re.compile(r"\bfriend\s+(?!class\b|struct\b)[^;{}()]*?((?:\w+\s*::\s*)+)(?:operator\s*[^\s(]+|~?\w+)\s*\(")


def _find_type_definitions(text: str) -> list[str]:
    """형식 정의와 이름공간 이름이다 — 이름공간은 friend 함수의 한정 이름(`friend void editor::f();`)이 어느 층 것인지 가르는 데 쓴다."""
    code = strip_code(text)
    set_namespace = {part.strip() for chain in NAMESPACE_OPEN.findall(code) for part in chain.split("::")}
    return sorted(set(TYPE_DEFINITION.findall(code)) | set_namespace)


def _find_type_name_uses(code: str) -> list[str]:
    """friend 선언 · 전방 선언이 받는 형식 이름과 friend 함수의 한정 이름 — include 없이 위 층 이름을 아는 길이다."""
    set_name = {friend or forward for friend, forward in TYPE_NAME_USE.findall(code)}
    set_name.update(part.strip() for chain in FRIEND_FUNCTION.findall(code) for part in chain.split("::") if part.strip())
    return sorted(set_name)


def _find_upward_names(found: Mapping[str, Sequence[str]], map_definition: Mapping[str, Sequence[str]], map_guard: Mapping[str, Sequence[str]],
                       map_allow: Mapping[str, Sequence[str]] | None = None) -> list[Problem]:
    """@p found 는 볼 파일(저장소 기준) → 받는 형식 이름, @p map_definition 은 이름 → 그 이름을 정의하는 파일(`Source/` 기준)이다.
    정의가 모두 그 타깃이 볼 수 없는 접두어 아래면 위 층 이름이다. 같은 이름이 볼 수 있는 곳에도 있으면 어느 쪽인지 모르므로 넘긴다(정의가 없는 서드파티 이름도).
    @p map_allow 는 타깃 → 가드 표 `[allow]` 가 연 헤더다. configure 가드가 여는 헤더라 거기서 정의한 이름도 볼 수 있다."""
    map_allow = map_allow or {}
    list_problem: list[Problem] = []
    for path, list_name in found.items():
        source_form = to_source_form(path)   # 단위 테스트 짝은 그 모듈 타깃에서 지어진다
        target = next((target for target in sorted(map_guard, key=len, reverse=True) if source_form.startswith(f"{SOURCE_ROOT}{target}/")), None)
        if target is None:
            continue
        tuple_denied = tuple(prefix + "/" for prefix in map_guard[target])
        set_allowed = set(map_allow.get(target, ()))
        for name in list_name:
            list_owner = map_definition.get(name, ())
            if list_owner and all(owner.startswith(tuple_denied) and owner not in set_allowed for owner in list_owner):
                list_problem.append(Problem(f"{target} 가 위 타깃 형식 `{name}`({list_owner[0]}) 를 friend · 전방 선언으로 안다 — 층 가드는 include 만 막는다. "
                                            "아래 층 열쇠는 `friend class PassKeyAccess<열쇠>;` 만 두고, 위 층 접근 형식이 `PassKeyAccess<열쇠>` 를 물려받아 자기 친구에게 낸다(`EngineThreadAccess` 꼴)", path))
    return list_problem


class UpwardNamePart(RulePart):
    """include 가드가 못 보는 길 — 아래 타깃 헤더가 위 타깃 클래스를 friend · 전방 선언으로 이름만 받는다(열쇠 형식의 친구 목록). 막는 접두어는 타깃 가드 표를 그대로 쓴다."""
    key = "names"

    def selects(self, path: str) -> bool:
        return path.endswith(CPP_LAYERED_SUFFIXES) and to_source_form(path).startswith(tuple(f"{SOURCE_ROOT}{target}/" for target in NAME_GUARDS))

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_type_name_uses(file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[Problem]:
        found = {path: list_name for path, list_name in found.items() if list_name}
        if not found:
            return []
        table_path = self.root / TARGET_LAYERS_FILE
        table = require_config(table_path)
        map_rule = read_guard_rules(table, table_path, self.root)
        map_guard = {target: map_rule[guard] for target, guard in NAME_GUARDS.items()}
        map_rule_allow = require_value(table, "allow", dict, table_path)
        map_allow = {target: map_rule_allow.get(guard, []) for target, guard in NAME_GUARDS.items()}
        list_path = [path for path in list_folder_files(self.root, SOURCE_ROOT) if path.endswith(CPP_LAYERED_SUFFIXES)]
        facts = open_facts(self.root, "layers-names", [__file__], list_path, lambda _, text: _find_type_definitions(text), errors="replace",
                          contribute=lambda path, list_name: [f"{name}\t{path[len(SOURCE_ROOT):]}" for name in list_name])
        set_name = {name for list_name in found.values() for name in list_name}   # 받는 이름의 정의만 — 정의 토큰 약 2 만 4 천 개를 커밋마다 모두 차례 짓지 않는다
        map_definition: dict[str, list[str]] = {}
        for token in sorted(token for token in facts.summary if token.partition("\t")[0] in set_name):
            name, owner = token.split("\t")
            map_definition.setdefault(name, []).append(owner)
        return _find_upward_names(found, map_definition, map_guard, map_allow)

    def self_check(self) -> None:
        code = "namespace sw { class Up; }\nclass Low;\n struct SW_API Gap;\nfriend class sw::Up;\nfriend struct Same;\nclass Def : public Base {};\n"
        assert _find_type_name_uses(code) == ["Gap", "Low", "Same", "Up"], "friend · 전방 선언만 고르고 정의는 넘긴다"
        functions = "friend void Up::run();\nfriend sw::string editor::Panel::name( int ) const;\nfriend bool Op::operator==( const A& );\nfriend void local( Up& );\n"
        assert _find_type_name_uses(functions) == ["Op", "Panel", "Up", "editor"], "friend 함수는 함수 이름 앞의 한정 이름만(반환 형식 · 한정 없는 함수는 넘긴다)"
        assert _find_type_definitions("class SW_API Up final : public X {};\nstruct Low{};\nclass Fwd;\nstd::a::b c;") == ["Low", "Up"]
        assert _find_type_definitions("struct Owner::Inner\n{\n};\n") == ["Inner"], "밖에서 정의하는 안쪽 형식"
        assert _find_type_definitions("template <typename T, typename U>\nstruct Owner<T, U>::Inner\n{\n};\n") == ["Inner"], "클래스 템플릿의 안쪽 형식"
        assert _find_type_definitions("namespace sw::editor {\nnamespace inner { }\n}") == ["editor", "inner", "sw"], "이름공간도 정의로 센다"
        map_space = {"editor": ["Editor/E.cpp"], "sw": ["Core/C.h", "Editor/E.cpp"]}
        list_space = _find_upward_names({"Source/Engine/k.h": _find_type_name_uses("friend void sw::editor::open();\n")}, map_space, {"Engine": ["Editor"]})
        assert len(list_space) == 1 and "`editor`" in str(list_space[0]), "위 층에만 있는 이름공간의 friend 함수"
        map_definition = {"Up": ["Editor/Up.h"], "Low": ["Core/Low.h"], "Twin": ["Editor/Twin.h", "Engine/Twin.h"]}
        map_guard = {"Core": ["Engine", "Editor"], "Engine": ["Editor"]}
        found = {"Source/Core/a.h": ["Up", "Low", "Twin", "ThirdParty"], "Source/Engine/b.h": ["Twin"]}
        list_problem = _find_upward_names(found, map_definition, map_guard)
        assert len(list_problem) == 2 and "`Up`" in str(list_problem[0]) and list_problem[1].path == "Source/Core/a.h" and "`Twin`" in str(list_problem[1]), list_problem
        assert _find_upward_names({"Source/Editor/c.h": ["Up"]}, map_definition, map_guard) == [], "표에 없는 타깃은 보지 않는다"
        assert _find_upward_names({"Source/Core/a.h": ["Up"]}, map_definition, map_guard, {"Core": ["Editor/Up.h"]}) == [], "[allow] 가 연 헤더의 이름은 볼 수 있다"


def _find_grid_violations(grid: LayerGrid, found: Mapping[str, Sequence[str]], set_repo: set[str]) -> tuple[dict[str, dict[str, int]], list[Problem]]:
    """@p found 는 저장소 기준 경로 → include 글이다. (파일 → 어긋난 include → 수, 칸이 없는 파일의 문제)."""
    actual: dict[str, dict[str, int]] = {}
    list_problem: list[Problem] = []
    for path, list_include in found.items():
        cell = grid.find_cell(path[len(SOURCE_ROOT):])
        if cell is None:
            list_problem.append(Problem(f"격자 칸이 없다 — {GRID_FILE} 의 [cell] 에 높이 · 종류를 적는다", path))
            continue
        for include in list_include:
            target = grid.find_cell(include) if f"{SOURCE_ROOT}{include}" in set_repo else None
            if target is not None and (target[0] > cell[0] or target[1] > cell[1]):
                counts = actual.setdefault(path, {})
                counts[include] = counts.get(include, 0) + 1
    return actual, list_problem


class LayerGridPart(RulePart):
    """층 격자 — 지금 어긋남은 규칙의 기준선(`LayersBaseline.json`)이 든다."""
    key = "grid"
    roots = (SOURCE_ROOT,)
    suffixes = CPP_LAYERED_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY

    @functools.cached_property
    def dev_folders(self) -> dict:
        return require_config(self.root / DEV_FOLDERS_FILE)

    @functools.cached_property
    def grid(self) -> LayerGrid:
        return read_layer_grid(self.root)

    def inspect(self, file: SourceFile) -> list[str]:
        return QUOTED_INCLUDE.findall(file.text)

    def count(self, scope: LintScope, found: Mapping[str, list[str]]) -> dict[str, dict[str, int]]:
        return _find_grid_violations(self.grid, found, get_repo_file_set(self.root))[0]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[Problem]:
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = find_runtime_dev_roots(self.grid, self.dev_folders) if scope.whole_repo else []
        if not list_path:
            return list_problem
        actual, list_uncovered = _find_grid_violations(self.grid, {path: found.get(path, []) for path in list_path}, get_repo_file_set(self.root))
        baseline = Baseline.load(self.root, self.id)
        for path, include, limit, count in baseline.find_changes(actual, list_path, read_staged_renames(self.root, scope)):
            if count > limit:
                target = self.grid.find_cell(include)
                list_problem.append(Problem(f"{self.grid.describe(self.grid.find_cell(path[len(SOURCE_ROOT):]))} 칸이 {self.grid.describe(target)} 칸 헤더 `{include}` 를 include 한다 — "
                                            "격자는 높이 · 종류가 같거나 낮은 칸만 본다. 필요한 것을 아래 칸으로 내리거나 인터페이스로 의존을 뒤집는다", path))
            else:
                list_problem.append(baseline.describe_lowered(path, include, limit, count, self.id))
        return list_problem + list_uncovered + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])

    def self_check(self) -> None:
        table = {"heights": ["Core", "Engine", "Game"], "types": ["Runtime", "Dev", "Editor"],
                 "cell": {"Core": ["Core", "Runtime"], "Core/Up.h": ["Engine", "Runtime"], "Engine": ["Engine", "Runtime"], "Dev/Tools": ["Engine", "Dev"],
                          "Editor": ["Engine", "Editor"], "Kits": ["Game", "Runtime"], "Engine/World/Scene": ["Engine", "Runtime"]}}
        dev_folders = {"_devFolderAllowed": {"Source/Kits/": "", "Source/Engine/World/Scene/Dev/": ""}, "_editorFolderAllowed": {"Source/Kits/": ""},
                       "_devModuleRoots": {"Source/Dev/Tools/": "", "Source/Editor/": ""}}
        grid = make_grid(table, dev_folders, Path(GRID_FILE))
        assert grid.find_cell("Core/Up.h") == (1, 0), "더 긴 파일 키가 칸을 정한다"
        assert grid.find_cell("Kits/A/B/Dev/x.h") == (2, 1) and grid.find_cell("Kits/A/Editor/y.h") == (2, 2), "키트 아래 어느 Dev/ · Editor/ 든 종류를 올린다"
        assert grid.find_cell("Kits/A/Dev.h") == (2, 0), "파일 이름은 폴더가 아니다"
        assert grid.find_cell("Engine/World/Scene/Dev/z.h") == (1, 1) and grid.find_cell("Engine/World/Scene/Other/Dev/z.h") == (1, 0), "`Dev/` 로 끝나는 값은 그 폴더 하나"
        assert grid.find_cell("Game/Samples/g.h") is None
        assert find_runtime_dev_roots(grid, dev_folders) == []
        assert len(find_runtime_dev_roots(grid, {"_devModuleRoots": {"Source/Engine/": ""}})) == 1, "개발 전용 모듈이 Runtime 칸이면 진다"
        set_repo = {f"{SOURCE_ROOT}{path}" for path in ("Core/a.h", "Core/Up.h", "Engine/e.h", "Dev/Tools/d.h", "Editor/ed.h", "Kits/A/Dev/k.h")}
        found = {"Source/Core/a.cpp": ["Core/a.h", "Core/Up.h", "Engine/Gen.gen.h", "Engine/e.h"],
                 "Source/Engine/e.cpp": ["Core/a.h", "Dev/Tools/d.h", "Editor/ed.h"],
                 "Source/Dev/Tools/d.cpp": ["Engine/e.h", "Editor/ed.h"],
                 "Source/Kits/A/Dev/k.cpp": ["Dev/Tools/d.h", "Engine/e.h"],
                 "Source/Game/Samples/g.cpp": []}
        actual, list_uncovered = _find_grid_violations(grid, found, set_repo)
        assert actual == {"Source/Core/a.cpp": {"Core/Up.h": 1, "Engine/e.h": 1}, "Source/Engine/e.cpp": {"Dev/Tools/d.h": 1, "Editor/ed.h": 1},
                          "Source/Dev/Tools/d.cpp": {"Editor/ed.h": 1}}, actual
        assert len(list_uncovered) == 1 and "Game/Samples/g.cpp" in str(list_uncovered[0]), "칸이 없는 파일은 진다"
        baseline = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/Core/a.cpp": {"Core/Up.h": 1, "Engine/e.h": 1, "Engine/gone.h": 1}}})
        list_change = baseline.find_changes(actual, ["Source/Core/a.cpp", "Source/Engine/e.cpp"], {})
        assert ("Source/Core/a.cpp", "Engine/gone.h", 1, 0) in list_change and ("Source/Engine/e.cpp", "Editor/ed.h", 0, 1) in list_change, "고친 줄은 줄고 새 줄은 는다"
        assert ("Source/Core/a.cpp", "Core/Up.h", 1, 1) not in list_change, "기준선의 줄은 통과한다"


class LayersRule(LintRule):
    id = "layers"
    group = "경계"
    blocks = ("include 순환(파일이 include 를 따라 자기에 닿음) · 아래 층 파일이 위 층 헤더에 include 를 따라 닿음(Foundation · Engine · GameFramework · Editor 층 표) · 에디터 Model ↔ View 경계 · [folderGuard] · 폴더 기준 include · 같은 Engine · Foundation 층의 폴더끼리 서로 include(층 안 순환) · "
              "타깃 · 모듈 의존(_listDependency) · 개발 전용 · 서버 / 클라이언트 구성이 볼 수 없는 헤더에 include 를 따라 닿음(타깃 가드 표) · "
              "내부 매크로(SW_…_INTERNAL)가 없는 번역 단위가 #error 로 그 매크로를 요구하는 헤더에 include 를 따라 닿음 · "
              "Core · Engine · GameFramework 런타임 · DevTools · Editor 가 위 타깃 클래스를 friend · 전방 선언으로 받음(타깃 가드 표) · "
              "높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가 더 높은 격자 칸의 헤더를 include 함(지금 어긋남은 기준선)")
    why_not_type = ("include 는 글자라 컴파일러가 방향을 모른다 — Source 가 모든 타깃의 include 루트라 컴파일 · 링크가 지난다. 헤더 자리마다 #error 파일을 쓰던 가드는 "
                    "빌드 폴더마다 파일 수천 개였고 구성 시간을 늘렸으며, 그 부분을 컴파일할 때에야 드러났다. friend · 전방 선언은 헤더를 읽지 않는다. "
                    "같은 층은 폴더마다 부분을 나누면 층 번호가 폴더 순서를 흉내 낼 뿐이다. 격자의 칸은 아직 타깃 · 폴더와 맞지 않는다")
    exceptions = "Config/Build/Layers/EngineLayers.toml [sameLayerCycle]"
    tables = ("Baseline",)
    # 읽는 표만 적는다. 폴더(`Config/Build/Layers/`)로 적으면 읽지 않는 표가 바뀌어도 저장소 전체를 돈다.
    inputs = tuple(f"Config/Build/Layers/{module}Layers.toml" for module in layer_rules.MODULE_ROOT_FOLDER if module != "Core") + (TARGET_LAYERS_FILE, TARGET_FOLDER_FILE, GRID_FILE, DEV_FOLDERS_FILE)
    parts = (FileCyclePart, RelativeIncludePart, SameLayerCyclePart, UpwardNamePart, TargetIncludePart, LayerGridPart)
    caches_inspect = True
    baseline_comment = ("층 격자 기준선(layers 의 grid) — 파일 → 격자를 어긴 include → 수. 고친 줄은 `py -3 -m Scripts lint layers --ratchet` 이 뺀다. "
                        "새 어긋남은 받지 않는다(층 격자는 Scripts/common/LayerGrid.toml).")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """기준선은 격자 갈래의 것만 센다."""
        part = next(part for part in self.list_part if isinstance(part, LayerGridPart))
        return part.count(scope, {path: value[part.key] for path, value in found.items() if part.key in value})


# ------------------------------------------------------------------------------
# 모듈(키트 · 에디터 확장 · 게임 · 개발 기능)이 직접 include 하는 헤더의 주인 모듈이 그 모듈의 `_listDependency`(자기 포함)에 없으면 막는다.
#
# 왜 따로 보는가. 타깃 경계(`lint layers` 의 `targets` 갈래)는 include 를 따라 닿는 헤더를 전이 폐쇄까지 연다. 그런데 개발 기능 DLL 의 섀도 복사는 DLL 이 import 하는 모듈이
# 직접 의존 목록에 있는지 본다(`ModuleShadowCopy` 의 `ModuleImportsButDoes`). 직접 include 한 헤더의 모듈은 그 DLL 이 곧 import 하는 모듈이라, 직접 목록에 없으면 로드 때에야 진다.
# 이 규칙은 타깃 경계와 같은 함수(`collect_header_owners`)로 직접 include 줄만 직접 의존 목록에 대조한다.
# 직접 목록인 까닭: 의존 `A` 가 의존하는 `B` 의 헤더를 직접 include 해 쓰면 `A` 를 거치지 않고 `B` 를 import 하므로, 전이 폐쇄 안이어도 `_listDependency` 에 `B` 를 적어야 한다.
# 매니페스트(`*.module.json`)가 바뀌면 다른 파일의 판정도 바뀌므로 저장소 전체를 다시 본다. 매니페스트는 색인(`repo_index`)에서 읽어 커밋 훅이 스테이지 밖 파일을 열지 않는다.
#
#   py -3 -m Scripts lint module-dependency [--self-check]
# ------------------------------------------------------------------------------
def find_includes(text: str) -> list[list]:
    """@p text 의 `#include "<경로>"` 줄(`[줄, 경로]`). 폴더가 없는 이름은 `Source/` 기준 경로가 아니라 보지 않는다."""
    return [[get_line_of(text, match.start()), match.group(1)] for match in QUOTED_INCLUDE.finditer(text) if "/" in match.group(1)]


def find_dependency_problems(map_include: Mapping[str, Sequence[Sequence]], list_module: list[ModuleManifest]) -> list[Problem]:
    """@p map_include(경로 → `[줄, include]`)에서 모듈 밖 헤더를 `_listDependency` 에 적지 않고 include 한 줄. 전이 의존은 인정하지 않는다(머리 글)."""
    map_folder_of_name = {module.name: module.folder for module in list_module if module.category != "Game"}
    map_visible = {module.folder: {module.folder, *(map_folder_of_name[name] for name in module.list_dependency if name in map_folder_of_name)}
                   for module in list_module if module.category in MODULE_TYPES}
    map_name = {module.folder: module.name for module in list_module}
    list_header = sorted({path[len(SOURCE_ROOT):] for path in map_include} | {include for list_row in map_include.values() for _, include in list_row})
    map_owner = collect_header_owners(list_header, list_module)
    list_problem: list[Problem] = []
    for path, list_row in sorted(map_include.items()):
        includer = map_owner.get(path[len(SOURCE_ROOT):])
        if includer is None:
            continue
        set_visible = map_visible[includer]
        for line, include in list_row:
            owner = map_owner.get(include)
            if owner is not None and owner not in set_visible:
                list_problem.append(Problem(f"#include \"{include}\" 는 모듈 {map_name[owner]} 의 헤더인데 {map_name[includer]} 의 _listDependency 에 없다 — "
                                            f"{map_name[includer]}.module.json 에 {map_name[owner]} 를 적거나 공유 형식을 아래로 내린다", path, line))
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

    def evaluate(self, scope: LintScope, found: Mapping[str, Sequence[Sequence]]) -> list[Problem]:
        if not scope.whole_repo and any(path.endswith(MANIFEST_SUFFIX) for path in (*scope.list_file, *scope.list_removed)):
            return self.list_problems(make_whole_scope(self.root))   # 의존이 바뀌면 바뀌지 않은 파일의 판정도 바뀐다
        if not found:
            return []
        list_path = [path for path in list_folder_files(self.root, SOURCE_ROOT) if path.endswith(MANIFEST_SUFFIX)]
        facts = open_facts(self.root, "module-dependency", [__file__, layer_rules.__file__, module_manifest.__file__], list_path, extract_manifest,
                           contribute=lambda path, fact: [] if fact is None else [json.dumps([path, *fact])])
        return find_dependency_problems(found, add_default_dependencies([make_manifest(*fact) for fact in sorted(json.loads(token) for token in facts.summary)]))

    def self_check(self) -> None:
        list_module = [make_manifest("Source/Game/Framework/Kits/A/B/Alpha/Runtime/Game_Alpha.module.json", "Game_Alpha", "Kit", ["Game_Beta"]),
                       make_manifest("Source/Game/Framework/Kits/A/B/Beta/Runtime/Game_Beta.module.json", "Game_Beta", "Kit", []),
                       make_manifest("Source/Game/Framework/Kits/A/B/Gamma/Runtime/Game_Gamma.module.json", "Game_Gamma", "Kit", [])]
        alpha, beta, gamma = (f"Game/Framework/Kits/A/B/{name}/Runtime" for name in ("Alpha", "Beta", "Gamma"))
        map_include = {f"Source/{alpha}/A.cpp": [[1, f"{beta}/B.h"], [2, f"{alpha}/A.h"], [3, "Core/Base/X.h"], [4, f"{gamma}/G.h"]]}
        list_problem = find_dependency_problems(map_include, list_module)
        assert len(list_problem) == 1 and ":4:" in str(list_problem[0]) and "Game_Gamma" in str(list_problem[0]), list_problem
        assert find_dependency_problems({"Source/Engine/X.cpp": [[1, f"{gamma}/G.h"]]}, list_module) == [], "모듈 밖 파일은 모듈 의존이 없다"
        assert find_includes('#include "A/B.h"\n#include <vector>\n#include "Local.h"\n// #include "C/D.h"\n  #include "E/F.h"\n') == [[1, "A/B.h"], [5, "E/F.h"]]


# ------------------------------------------------------------------------------
# 헤더 포함 상한(래칫) — 다이어트한 헤더(docs/agents/CppStyle.md Includes and layers)가 pch 밖에서 (전이적으로) 끌어오는 헤더 수를
# 기준선(`Scripts/lint/tables/HeaderIncludeLimitsBaseline.json` — 헤더 → `non-pch` 상한 · `_reason` 까닭)과 견준다.
# pch(`Engine/pch.h` · `Core/pch.h`)가 끄는 헤더는 TU 마다 이미 읽히므로 세지 않고, include 는 `#include "..."` 만 본다(조건부 포함은 모두 포함한 것으로 센다).
# - 수가 상한보다 늘면 진다 — 전방 선언(`Engine/World/Object/ObjectFwd.h` · `Foundation/Reflection/ReflectionFwd.h`)이나 `.inl` · .cpp 로 옮긴다.
# - 수가 줄면 기준선도 같이 낮춰야 선다 — 옮긴 자리에 포함이 다시 들어오지 못한다(`dev-macros` 와 같은 `Baseline` 형식).
# - 상한을 커밋된 값(HEAD)보다 올린 변경은 까닭이 있어도 진다. 낮추는 길은 `--ratchet` 하나이고 올리는 길(`--accept`)은 없다. 헤더 구조를 고친다.
#
#     py -3 -m Scripts lint header-include-limits [--self-check | --ratchet]
# ------------------------------------------------------------------------------
TYPE = "non-pch"
_BRACKET_NAME = re.compile(r"\(([A-Za-z_]\w*(?:\.h)?)\)")
GROWN_ADVICE = "전방 선언(`ObjectFwd.h` · `ReflectionFwd.h`) · `.inl` · .cpp 로 옮긴다"


def _measure_non_pch(edges: dict[str, list[str]], list_path: Iterable[str]) -> dict[str, dict[str, int]]:
    """저장소 기준 헤더 경로마다 pch 밖에서 끌어오는 헤더 수(`Baseline` 꼴, 0 이면 빈 사전) — Source 에 없는 헤더는 뺀다(`list_missing` 이 낸다)."""
    pch_closure = collect_pch_closure(edges)
    result: dict[str, dict[str, int]] = {}
    for path in list_path:
        header = path[len(SOURCE_ROOT):]
        if path.startswith(SOURCE_ROOT) and header in edges:
            count = len(compute_closure(edges, header) - pch_closure)
            result[path] = {TYPE: count} if count else {}
    return result


def _find_raised(head: Baseline | None, now: Baseline) -> list[Problem]:
    """커밋된 기준선(HEAD)보다 상한이 늘어난 줄. 까닭이 있어도 진다. 새로 더한 헤더 줄은 제약을 더하는 것이라 받는다."""
    if head is None:
        return []
    list_problem = []
    for path in sorted(head.files.keys() & now.files.keys()):
        old, new = head.files[path].get(TYPE, 0), now.files[path].get(TYPE, 0)
        if new > old:
            list_problem.append(Problem(f"`{path}` 상한 {old} -> {new} — 상한은 올리지 않는다. 표가 아니라 헤더 구조를 고친다({GROWN_ADVICE})", now.path))
    return list_problem


def _read_head_baseline(project_root: Path, path: str) -> Baseline | None:
    """HEAD 에 커밋된 기준선. HEAD 에 없으면(처음 만드는 커밋) None."""
    result = run_git(["show", f"HEAD:{path}"], cwd=project_root)
    return Baseline(path, json.loads(result.stdout)) if result.return_code == 0 else None


def _find_problems(actual: Mapping[str, Mapping[str, int]], baseline: Baseline) -> list[Problem]:
    """까닭 빈 줄, 없는 헤더, 상한과 다른 수 — 상한은 기준선에 적힌 헤더만 잰다."""
    list_problem = [Problem(f"`{path}` 의 `_reason` 이 비었다 — 그 헤더를 다이어트한 까닭을 적는다", baseline.path)
                    for path in sorted(baseline.files) if not baseline.reasons.get(path, "").strip()]
    list_problem += baseline.list_missing(set(actual))
    return list_problem + baseline.compare(actual, [path for path in baseline.files if path in actual], {}, (TYPE,), lambda _: GROWN_ADVICE, HeaderIncludeLimitsRule.id)


def _drop_missing_parts(reason: str, set_existing: set[str]) -> str:
    """@p reason 의 마디(`, `) 가운데 괄호에 적은 이름이 @p set_existing 에 없는 것을 뺀다. 끝 마디를 빼면 서술어(마지막 낱말)는 남는 끝 마디로 옮긴다."""
    list_clause = reason.split(", ")
    list_kept = [clause for clause in list_clause if all(name in set_existing for name in _BRACKET_NAME.findall(clause))]
    if not list_kept:
        return reason   # 까닭을 통째로 지우면 손으로 되살릴 길이 없다(기준선은 손으로 고치지 않는다)
    if list_kept[-1] != list_clause[-1]:
        list_kept[-1] += " " + list_clause[-1].split()[-1]
    return ", ".join(list_kept)


def _collect_source_names(project_root: Path) -> set[str]:
    """Source 에 있는 파일 이름과 식별자 — `_reason` 이 가리키는 이름이 아직 있는지 본다(`--ratchet` 만 부른다)."""
    set_name: set[str] = set()
    for path in list_repo_files(project_root):
        if path.startswith(SOURCE_ROOT) and path.endswith(CPP_TEXT_SUFFIXES):
            set_name.add(path.rpartition("/")[2])
            set_name.update(re.findall(r"[A-Za-z_]\w*", (project_root / path).read_text(encoding="utf-8", errors="replace")))
    return set_name


class HeaderIncludeLimitsRule(LintRule):
    id = "header-include-limits"
    group = "래칫"
    blocks = "다이어트한 헤더가 pch 밖에서 끌어오는 헤더 수가 기준선보다 늘어남(줄면 기준선을 낮춘다)"
    why_not_type = "포함 사슬이 다시 길어지는 것을 막는 형식이 C++17 에 없다"
    tables = ("Baseline",)

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        # 상한은 헤더의 포함 사슬만 본다 — .cpp 만 바뀐 커밋은 수가 바뀌지 않는다
        baseline = Baseline.load(self.root, self.id)
        if not scope.whole_repo and not scope.touches(roots=(SOURCE_FOLDER,), suffixes=CPP_HEADER_SUFFIXES, files=(baseline.path,)):
            return []
        # 상한을 올렸는지는 기준선이 바뀐 커밋과 저장소 전체 실행만 본다(바뀌지 않은 기준선은 HEAD 의 것이다 — 헤더 커밋마다 `git show` 를 띄웠다).
        list_raised = _find_raised(_read_head_baseline(self.root, baseline.path), baseline) if scope.whole_repo or scope.touches(roots=(), files=(baseline.path,)) else []
        includes = open_include_facts(self.root)
        # include 글 · 파일 목록 · 기준선이 그대로면 닫힘을 다시 재지 않는다(본문만 고친 헤더 커밋).
        return list_raised + self.remember(scope, "", (includes.digest, get_repo_digest(self.root), baseline.dump()),
                                           lambda: _find_problems(_measure_non_pch(resolve_edges(self.root, includes), baseline.files), baseline))

    def update_baseline(self, list_accept: Sequence[str] | None) -> None:
        """`--ratchet`: 줄어든 상한만 낮추고, `_reason` 에서 사라진 이름을 적은 마디를 뺀다. 올리는 길(`--accept`)은 없다."""
        if list_accept is not None:
            raise CommandError(f"{self.id} 는 --accept 가 없다 — 상한을 올리지 않고 헤더 구조를 고친다")
        baseline = Baseline.load(self.root, self.id)
        set_existing = _collect_source_names(self.root)
        baseline.reasons = {path: _drop_missing_parts(reason, set_existing) for path, reason in baseline.reasons.items()}
        baseline.update(self.root, _measure_non_pch(read_edges(self.root), baseline.files), None)

    def self_check(self) -> None:
        baseline = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/A.h": {TYPE: 3, "_reason": "까닭"}, "Source/Z.h": {"_reason": "상한 0"}}})
        assert _find_problems({"Source/A.h": {TYPE: 3}, "Source/Z.h": {}}, baseline) == [], "상한과 같으면 통과해야 한다"
        assert "늘었다" in _find_problems({"Source/A.h": {TYPE: 4}, "Source/Z.h": {}}, baseline)[0].message, "상한보다 늘면 져야 한다"
        assert "늘었다" in _find_problems({"Source/A.h": {TYPE: 3}, "Source/Z.h": {TYPE: 1}}, baseline)[0].message, "상한 0 인 헤더도 늘면 져야 한다"
        assert "--ratchet" in _find_problems({"Source/A.h": {TYPE: 2}, "Source/Z.h": {}}, baseline)[0].message, "줄면 기준선을 낮추게 해야 한다(래칫)"
        assert "없는 파일" in _find_problems({"Source/Z.h": {}}, baseline)[0].message, "없는 헤더의 줄은 낡은 줄이다"
        assert "비었다" in _find_problems({"Source/A.h": {TYPE: 3}, "Source/Z.h": {}}, Baseline("T.json", {"_comment": "테스트", "_files": {"Source/A.h": {TYPE: 3}, "Source/Z.h": {"_reason": "r"}}}))[0].message, "까닭 없는 줄은 진다"
        raised = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/A.h": {TYPE: 4, "_reason": "r"}}})
        assert "올리지 않는다" in _find_raised(baseline, raised)[0].message, "기준선의 상한을 올리면 져야 한다"
        assert _find_raised(raised, baseline) == [], "낮추기 · 새 줄은 받는다"
        assert _drop_missing_parts("가(A.h)를 뺐고, 나(IGone)는 선언만 쓴다", {"A.h"}) == "가(A.h)를 뺐고 쓴다", "없는 이름의 마디를 빼고 서술어를 남긴다"
        assert _drop_missing_parts("가(A.h)를 뺐고, 나(INow)는 선언만 쓴다", {"A.h", "INow"}) == "가(A.h)를 뺐고, 나(INow)는 선언만 쓴다", "있는 이름은 그대로 둔다"
        assert _drop_missing_parts("다(IGone)는 선언만 쓴다", set()) == "다(IGone)는 선언만 쓴다", "마디가 다 빠지면 까닭을 그대로 둔다"
        baseline.lower({"Source/A.h": {}, "Source/Z.h": {}}, {"Source/A.h", "Source/Z.h"})
        assert '"Source/A.h": {"_reason": "까닭"}' in baseline.dump(), "까닭이 있는 줄은 상한이 0 이 되어도 남는다"
