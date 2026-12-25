"""
Scripts/lint/rules/layers/layers.py

층 표(`Config/Build/Layers/{Core,Engine,GameFramework,Editor}Layers.toml`)와 타깃 표(`TargetLayers.toml`)로 include 의 방향을 본다. 갈래는 같은 include 글을 읽는다.

1. 폴더 기준 include(`includes`): Source 의 파일이 같은 폴더 기준으로 풀리는 include(`"Foo.h"`)를 쓴다. 다른 갈래는 `Source` 기준 글로 헤더를 찾는다.
2. 같은 층 순환(`cycles`): 엔진 층 표의 같은 층 두 폴더(표의 키)가 서로 include 한다. 같은 층은 한 부분이라 가드가 없다 — 폴더마다 부분을 나누면 층이 수십 개가
   되고 층 번호가 폴더 순서를 흉내 낼 뿐이다. 한 방향 include 는 두고 두 방향만 막는다. 아직 순환이 남은 층은 표의 `[sameLayerCycle]`("층 번호" = "까닭")에 적는다.
   순환은 두 방향이 모두 있어야 보이므로 저장소 전체 색인(`index_cache` — 바뀐 파일만 다시 뽑는다)으로 판정한다.
3. 층 격자(`grid`, `Config/Build/Layers/LayerGrid.toml`): Source 의 C++ 파일이 높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가
   더 높은 칸의 헤더를 include 한다. 층 표는 모듈 안 폴더 순서를, 타깃 가드는 타깃마다 막을 접두를 본다. 격자는 그 위의 상한이다(칸 판정은 `common/layer_table.py`).
   include 는 Source 기준 경로로만 푼다(같은 폴더 기준 include 는 1 이 막는다). 지금 어긋남은 기준선(`LayersBaseline.json`, 파일 → include → 수)에 두고,
   기준선에 없는 어긋남은 지고, 고친 줄은 `--ratchet` 으로 뺀다. shortcut: 단위 테스트(`Test/`)는 보지 않는다. 테스트 짝을 모듈 칸으로 읽을지는 Foundation 폴더를 세울 때 정한다.

4. 경계(`targets`, `common/target_rules.py` · `common/layer_boundary.py`): 파일이 볼 수 없는 헤더에 include 를 따라 닿는다 — 타깃 · 모듈 의존 · 개발 전용 ·
   서버 / 클라이언트 구성, 모듈 안 층(아래 층 → 위 층), `[folderGuard]`, 에디터 Model ↔ View. 빌드 가드가 없어 이 갈래가 유일한 검사다.
   전이 include 도 잡으므로 Source · Test 의 include 그래프 전체를 본다. `#if` 로 막힌 include 도 센다.

파일의 층은 생성기와 같은 함수(`common/layer_table.py`)로 정한다(가장 긴 키가 이긴다).

  py -3 -m Scripts lint layers [--self-check | --ratchet | --accept <파일…>]
"""

from __future__ import annotations

import functools
import posixpath
import re
from collections import Counter
from pathlib import Path
from typing import Any, Iterable, Mapping, Sequence

from common.compile_database import QUOTED_INCLUDE
from common.layer_boundary import read_layer_boundary_rules
from common.config_file import require_config, require_value
from common.layer_table import (EDITOR_ROOT_LAYER, GRID_FILE, LayerGrid, find_layer_key,
                                find_runtime_dev_roots, get_layer_table_path, make_grid, read_layer_table)
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT, to_source_form
from common.project_constants import CPP_LAYERED_SUFFIXES, DEV_FOLDERS_FILE
from common.cpp_text import strip_code
from common import target_rules
from common.target_rules import TARGET_FOLDER_FILE, TARGET_LAYERS_FILE, extract_includes, extract_manifest, find_target_problems, make_manifest, read_target_rules
from common.module_manifest import MANIFEST_SUFFIX
from lint.index_cache import fold_facts, open_facts, expand_facts
from lint.lint_rule import LintRule, RulePart, SourceFile
from lint.lint_scope import LintScope, get_repo_digest, list_repo_files, read_staged_renames
from lint.rule_tables import Baseline


def _find_relative_includes(found: Mapping[str, Sequence[str]], set_repo: set[str]) -> list[str]:
    """@p found 는 저장소 기준 경로 → include 글이다. 같은 폴더 기준으로 풀리는 include(`"Foo.h"` · `"../Foo.h"` · `"Model/Foo.h"`)를 찾는다.

    include 는 `Source` 기준 전체 경로로 쓴다. 경계 판정(`targets`)과 격자(`grid`)가 그 글로 헤더를 찾는다.
    생성 파일 · 셰이더처럼 include 자리로만 풀리는 글은 폴더 기준으로 파일이 없어 걸리지 않는다.
    """
    list_problem: list[str] = []
    for path, list_include in found.items():
        folder = path.rpartition("/")[0]
        for include in list_include:
            if include == "pch.h":   # 미리 컴파일 머리 — 모듈 자리의 pch.h 를 뜻하는 관례다
                continue
            if posixpath.normpath(f"{folder}/{include}") in set_repo and f"Source/{include}" not in set_repo:
                list_problem.append(f"{path}: `#include \"{include}\"` 는 같은 폴더 기준으로 풀린다 — Source 기준 전체 경로로 쓴다")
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


def _find_cycles(map_layer: dict[str, int], counter: Counter[tuple[str, str]], set_allowed_layer: set[int]) -> list[str]:
    list_problem: list[str] = []
    for (source, target), count in sorted(counter.items()):
        back = counter.get((target, source), 0)
        if back and source < target and map_layer[source] not in set_allowed_layer:
            list_problem.append(f"층 {map_layer[source]}: {source} ↔ {target} ({count}/{back}) — 같은 층 폴더가 서로 include 한다. 한쪽을 위 층으로 올리거나 창구를 아래로 내려 방향을 하나로")
    return list_problem


def _count_pairs(map_layer: dict[str, int], module: str, list_source: Iterable[tuple[str, str]]) -> Counter[tuple[str, str]]:
    return _count_include_pairs(map_layer, {relative: _find_module_includes(module, text) for relative, text in list_source})


def _read_pairs(project_root: Path, module: str, map_layer: dict[str, int]) -> Counter[tuple[str, str]]:
    """같은 층 키 사이 include 수 — 파일마다의 include 는 색인(`index_cache`)에 두고(바뀐 파일만 다시 뽑는다), 판정은 파일마다 접은 쌍의 수(요약)만 읽는다."""
    head = f"Source/{module}/"
    list_path = [path for path in list_repo_files(project_root) if path.startswith(head) and path.endswith(CPP_LAYERED_SUFFIXES)]
    facts = open_facts(project_root, f"layers-{module}", [__file__, str(get_layer_table_path(module, project_root))], list_path,
                      lambda _, text: _find_module_includes(module, text), errors="replace",
                      contribute=lambda path, list_include: [f"{source}\t{target}" for (source, target), count in _count_include_pairs(map_layer, {path[len(head):]: list_include}).items()
                                                            for _ in range(count)])
    return Counter({tuple(token.split("\t")): count for token, count in facts.summary.items()})


class RelativeIncludePart(RulePart):
    key = "includes"

    def selects(self, path: str) -> bool:
        # 상대 include 는 `targets` 갈래가 따라가지 못하는 자리를 만든다. Programs(따로 짓는 도구)는 층 · View 경계가 없어 뺀다.
        source_form = to_source_form(path)   # 단위 테스트 짝(`Test/Unit/<모듈 경로>`)도 본다
        return path.endswith(CPP_LAYERED_SUFFIXES) and source_form.startswith(SOURCE_ROOT) and not source_form.startswith(SOURCE_ROOT + "Programs/")

    def inspect(self, file: SourceFile) -> list[str]:
        return QUOTED_INCLUDE.findall(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        if not found:
            return []   # 볼 C++ 파일이 없으면 저장소 목록(git ls-files, 약 500 ms)을 만들지 않는다
        return _find_relative_includes(found, set(list_repo_files(self.root)))

    def self_check(self) -> None:
        set_repo = {"Source/Editor/Panels/P.h", "Source/Editor/Panels/Model/M.cpp", "Source/Editor/Panels/Model/N.h", "Source/Editor/Panels/pch.h"}
        for path, include in (("Source/Editor/Panels/x.cpp", "P.h"), ("Source/Editor/Panels/Model/M.cpp", "../P.h"), ("Source/Editor/Panels/Model/M.cpp", "N.h")):
            assert len(_find_relative_includes({path: [include]}, set_repo)) == 1, f"폴더 기준 include {include}"
        full = {"Source/Editor/Panels/Model/M.cpp": ["Editor/Panels/P.h", "pch.h", "Gen/Shader.hlsli", "M.cpp.gen.inl"], "Source/Editor/Panels/x.cpp": ["pch.h"]}
        assert _find_relative_includes(full, set_repo) == [], "Source 기준 경로 · pch.h · include 자리로만 풀리는 글은 통과한다"


class SameLayerCyclePart(RulePart):
    key = "cycles"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """커밋 훅은 Engine C++ 이 바뀌었을 때만 돈다."""
        if not scope.whole_repo and not scope.touches(("Source/Engine",), CPP_LAYERED_SUFFIXES):
            return []
        table = read_layer_table("Engine", self.root)
        map_layer: dict[str, int] = table["layer"]
        set_allowed_layer = {int(layer) for layer in table.get("sameLayerCycle", {})}
        return _find_cycles(map_layer, _read_pairs(self.root, "Engine", map_layer), set_allowed_layer)

    def self_check(self) -> None:
        map_layer = {"A": 6, "B": 6, "C": 7, "A/Low": 5}
        list_source = [("A/x.cpp", '#include "Engine/B/y.h"\n'), ("B/y.cpp", '#include "Engine/A/x.h"\n'),
                      ("C/z.cpp", '#include "Engine/A/x.h"\n'), ("A/Low/w.cpp", '#include "Engine/B/y.h"\n')]
        counter = _count_pairs(map_layer, "Engine", list_source)
        assert counter == Counter({("A", "B"): 1, ("B", "A"): 1}), "다른 층 · 더 긴 키(A/Low)는 세지 않는다"
        assert len(_find_cycles(map_layer, counter, set())) == 1, "A ↔ B 는 하나로 낸다"
        assert _find_cycles(map_layer, counter, {6}) == [], "적은 층은 두고 본다"
        assert _find_cycles(map_layer, _count_pairs(map_layer, "Engine", list_source[:1]), set()) == [], "한 방향은 통과한다"


class TargetIncludePart(RulePart):
    """타깃 · 모듈 · 층 · View 경계 — include 그래프를 끝까지 따라가 가드가 막는 헤더에 닿는 파일을 낸다(`common/target_rules.py` · `layer_boundary.py`).
    한 파일만 바뀌어도 그 파일을 거치는 다른 파일이 걸리므로 저장소 전체 색인(`index_cache`)으로 판정한다."""
    key = "targets"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        if not scope.whole_repo and not (scope.touches(("Source", "Test"), CPP_LAYERED_SUFFIXES) or scope.touches(("Source",), (".module.json",))):
            return []
        # 판정은 요약(`contribute`)만 읽는다 — 커밋 훅은 스테이지 밖 파일도, 사실 조각 여럿도 열지 않는다.
        list_file = list_repo_files(self.root)
        list_path = [path for path in list_file if path.startswith((SOURCE_ROOT, "Test/")) and path.endswith(CPP_LAYERED_SUFFIXES)]
        includes = open_facts(self.root, "layers-targets", [__file__, target_rules.__file__], list_path, lambda _, text: extract_includes(text), errors="replace", contribute=fold_facts)
        list_manifest = [path for path in list_file if path.startswith(SOURCE_ROOT) and path.endswith(MANIFEST_SUFFIX)]
        manifests = open_facts(self.root, "layers-target-manifests", [__file__], list_manifest, extract_manifest, contribute=fold_facts)

        def find_problems() -> list[str]:
            list_module = [make_manifest(path, *fact) for path, fact in expand_facts(manifests.summary).items()]
            layers = read_layer_boundary_rules(self.root, list_path, [module.folder for module in list_module if module.kind == "EditorExtension"])
            return find_target_problems(expand_facts(includes.summary), read_target_rules(self.root, list_file, list_module), layers)

        # include 글 · 매니페스트 · 파일 목록 · 표(규칙의 판)가 그대로면 그래프를 다시 걷지 않는다. 본문만 고친 커밋이 이 갈래에 약 3 초를 썼다.
        return self.remember(scope, (includes.digest, manifests.digest, get_repo_digest(self.root)), find_problems)


NAME_GUARDS = {"Core": "core", "Foundation": "foundation", "Engine": "engine", "Game/Framework/Runtime": "gameframework", "Dev/Tools": "devtools", "Editor": "editor"}   # 볼 타깃(`Source/` 기준 폴더) → 그 타깃의 [guard] 이름
# 밖에서 정의하는 안쪽 형식(`struct Owner::Event {`)은 끝 이름으로 센다 — 헤더의 안쪽 전방 선언(`struct Event;`)이 그 정의를 찾는다
TYPE_DEFINITION = re.compile(r"\b(?:class|struct)\s+(?:alignas\s*\([^)]*\)\s*)?(?:[A-Z][A-Z0-9_]*\s+)*(?:\w+\s*::\s*)*(\w+)\s*(?:final\s*)?(?::(?!:)|\{)")
TYPE_NAME_USE = re.compile(r"(?:\bfriend\s+(?:class|struct)\s+(?:\w+::)*(\w+)\s*;)|(?:(?:^|[;{}])[ \t]*(?:class|struct)\s+(?:[A-Z][A-Z0-9_]*\s+)*(\w+)\s*;)", re.MULTILINE)
# friend 함수 선언(`friend void Up::f();` · `friend R ns::f( … );`)의 한정 이름 — 함수 이름 앞의 `X::` 들(클래스 · 이름공간)
FRIEND_FUNCTION = re.compile(r"\bfriend\s+(?!class\b|struct\b)[^;{}()]*?((?:\w+\s*::\s*)+)(?:operator\s*[^\s(]+|~?\w+)\s*\(")
NAMESPACE_DEFINITION = re.compile(r"\bnamespace\s+(\w+(?:\s*::\s*\w+)*)\s*\{")


def _find_type_definitions(text: str) -> list[str]:
    """형식 정의와 이름공간 이름이다 — 이름공간은 friend 함수의 한정 이름(`friend void editor::f();`)이 어느 층 것인지 가르는 데 쓴다."""
    code = strip_code(text)
    set_namespace = {part.strip() for chain in NAMESPACE_DEFINITION.findall(code) for part in chain.split("::")}
    return sorted(set(TYPE_DEFINITION.findall(code)) | set_namespace)


def _find_type_name_uses(code: str) -> list[str]:
    """friend 선언 · 전방 선언이 받는 형식 이름과 friend 함수의 한정 이름 — include 없이 위 층 이름을 아는 길이다."""
    set_name = {friend or forward for friend, forward in TYPE_NAME_USE.findall(code)}
    set_name.update(part.strip() for chain in FRIEND_FUNCTION.findall(code) for part in chain.split("::") if part.strip())
    return sorted(set_name)


def _find_upward_names(found: Mapping[str, Sequence[str]], map_definition: Mapping[str, Sequence[str]], map_guard: Mapping[str, Sequence[str]],
                       map_allow: Mapping[str, Sequence[str]] | None = None) -> list[str]:
    """@p found 는 볼 파일(저장소 기준) → 받는 형식 이름, @p map_definition 은 이름 → 그 이름을 정의하는 파일(`Source/` 기준)이다.
    정의가 모두 그 타깃이 볼 수 없는 접두어 아래면 위 층 이름이다. 같은 이름이 볼 수 있는 곳에도 있으면 어느 쪽인지 모르므로 넘긴다(정의가 없는 서드파티 이름도).
    @p map_allow 는 타깃 → 가드 표 `[allow]` 가 연 헤더다. configure 가드가 여는 헤더라 거기서 정의한 이름도 볼 수 있다."""
    map_allow = map_allow or {}
    list_problem: list[str] = []
    for path, list_name in found.items():
        source_form = to_source_form(path)   # 단위 테스트 짝은 그 모듈 타깃에서 지어진다
        target = next((target for target in sorted(map_guard, key=len, reverse=True) if source_form.startswith(f"Source/{target}/")), None)
        if target is None:
            continue
        tuple_denied = tuple(prefix + "/" for prefix in map_guard[target])
        set_allowed = set(map_allow.get(target, ()))
        for name in list_name:
            list_owner = map_definition.get(name, ())
            if list_owner and all(owner.startswith(tuple_denied) and owner not in set_allowed for owner in list_owner):
                list_problem.append(f"{path}: {target} 가 위 타깃 형식 `{name}`({list_owner[0]}) 를 friend · 전방 선언으로 안다 — 층 가드는 include 만 막는다. "
                                    "아래 층 열쇠는 `friend class PassKeyAccess<열쇠>;` 만 두고, 위 층 접근 형식이 `PassKeyAccess<열쇠>` 를 물려받아 자기 친구에게 낸다(`EngineThreadAccess` 꼴)")
    return list_problem


class UpwardNamePart(RulePart):
    """include 가드가 못 보는 길 — 아래 타깃 헤더가 위 타깃 클래스를 friend · 전방 선언으로 이름만 받는다(열쇠 형식의 친구 목록). 막는 접두어는 타깃 가드 표를 그대로 쓴다."""
    key = "names"

    def selects(self, path: str) -> bool:
        return path.endswith(CPP_LAYERED_SUFFIXES) and to_source_form(path).startswith(tuple(f"Source/{target}/" for target in NAME_GUARDS))

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_type_name_uses(file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        found = {path: list_name for path, list_name in found.items() if list_name}
        if not found:
            return []
        table_path = self.root / TARGET_LAYERS_FILE
        table = require_config(table_path)
        map_rule = require_value(table, "guard", dict, table_path)
        map_guard = {target: map_rule[guard] for target, guard in NAME_GUARDS.items()}
        map_rule_allow = require_value(table, "allow", dict, table_path)
        map_allow = {target: map_rule_allow.get(guard, []) for target, guard in NAME_GUARDS.items()}
        list_path = [path for path in list_repo_files(self.root) if path.startswith(SOURCE_ROOT) and path.endswith(CPP_LAYERED_SUFFIXES)]
        facts = open_facts(self.root, "layers-names", [__file__], list_path, lambda _, text: _find_type_definitions(text), errors="replace",
                          contribute=lambda path, list_name: [f"{name}\t{path[len(SOURCE_ROOT):]}" for name in list_name])
        map_definition: dict[str, list[str]] = {}
        for token in sorted(facts.summary):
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
        assert _find_type_definitions("namespace sw::editor {\nnamespace inner { }\n}") == ["editor", "inner", "sw"], "이름공간도 정의로 센다"
        map_space = {"editor": ["Editor/E.cpp"], "sw": ["Core/C.h", "Editor/E.cpp"]}
        list_space = _find_upward_names({"Source/Engine/k.h": _find_type_name_uses("friend void sw::editor::open();\n")}, map_space, {"Engine": ["Editor"]})
        assert len(list_space) == 1 and "`editor`" in list_space[0], "위 층에만 있는 이름공간의 friend 함수"
        map_definition = {"Up": ["Editor/Up.h"], "Low": ["Core/Low.h"], "Twin": ["Editor/Twin.h", "Engine/Twin.h"]}
        map_guard = {"Core": ["Engine", "Editor"], "Engine": ["Editor"]}
        found = {"Source/Core/a.h": ["Up", "Low", "Twin", "ThirdParty"], "Source/Engine/b.h": ["Twin"]}
        list_problem = _find_upward_names(found, map_definition, map_guard)
        assert len(list_problem) == 2 and "`Up`" in list_problem[0] and "Core/a.h: Core" in list_problem[1] and "`Twin`" in list_problem[1], list_problem
        assert _find_upward_names({"Source/Editor/c.h": ["Up"]}, map_definition, map_guard) == [], "표에 없는 타깃은 보지 않는다"
        assert _find_upward_names({"Source/Core/a.h": ["Up"]}, map_definition, map_guard, {"Core": ["Editor/Up.h"]}) == [], "[allow] 가 연 헤더의 이름은 볼 수 있다"




def _find_grid_violations(grid: LayerGrid, found: Mapping[str, Sequence[str]], set_repo: set[str]) -> tuple[dict[str, dict[str, int]], list[str]]:
    """@p found 는 저장소 기준 경로 → include 글이다. (파일 → 어긋난 include → 수, 칸이 없는 파일의 문제 줄)."""
    actual: dict[str, dict[str, int]] = {}
    list_problem: list[str] = []
    for path, list_include in found.items():
        cell = grid.find_cell(path[len(SOURCE_ROOT):])
        if cell is None:
            list_problem.append(f"{path}: 격자 칸이 없다 — {GRID_FILE} 의 [cell] 에 높이 · 종류를 적는다")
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
        path = self.root / GRID_FILE
        return make_grid(require_config(path), self.dev_folders, path)

    def inspect(self, file: SourceFile) -> list[str]:
        return QUOTED_INCLUDE.findall(file.text)

    def count(self, scope: LintScope, found: Mapping[str, list[str]]) -> dict[str, dict[str, int]]:
        return _find_grid_violations(self.grid, found, set(list_repo_files(self.root)))[0]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = find_runtime_dev_roots(self.grid, self.dev_folders) if scope.whole_repo else []
        if not list_path:
            return list_problem
        actual, list_uncovered = _find_grid_violations(self.grid, {path: found.get(path, []) for path in list_path}, set(list_repo_files(self.root)))
        baseline = Baseline.load(self.root, self.id)
        for path, include, limit, count in baseline.find_changes(actual, list_path, read_staged_renames(self.root, scope)):
            if count > limit:
                target = self.grid.find_cell(include)
                list_problem.append(f"{path}: {self.grid.describe(self.grid.find_cell(path[len(SOURCE_ROOT):]))} 칸이 {self.grid.describe(target)} 칸 헤더 `{include}` 를 include 한다 — "
                                    "격자는 높이 · 종류가 같거나 낮은 칸만 본다. 필요한 것을 아래 칸으로 내리거나 인터페이스로 의존을 뒤집는다")
            else:
                list_problem.append(baseline.describe_lowered(path, include, limit, count, self.id))
        return list_problem + list_uncovered + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])

    def self_check(self) -> None:
        table = {"heights": ["Core", "Engine", "Game"], "kinds": ["Runtime", "Dev", "Editor"],
                 "cell": {"Core": ["Core", "Runtime"], "Core/Up.h": ["Engine", "Runtime"], "Engine": ["Engine", "Runtime"], "Dev/Engine": ["Engine", "Dev"],
                          "Editor": ["Engine", "Editor"], "Kits": ["Game", "Runtime"], "Engine/World/Scene": ["Engine", "Runtime"]}}
        dev_folders = {"_devFolderAllowed": {"Source/Kits/": "", "Source/Engine/World/Scene/Dev/": ""}, "_editorFolderAllowed": {"Source/Kits/": ""},
                       "_devModuleRoots": {"Source/Dev/Engine/": "", "Source/Editor/": ""}}
        grid = make_grid(table, dev_folders, Path(GRID_FILE))
        assert grid.find_cell("Core/Up.h") == (1, 0), "더 긴 파일 키가 칸을 정한다"
        assert grid.find_cell("Kits/A/B/Dev/x.h") == (2, 1) and grid.find_cell("Kits/A/Editor/y.h") == (2, 2), "키트 아래 어느 Dev/ · Editor/ 든 종류를 올린다"
        assert grid.find_cell("Kits/A/Dev.h") == (2, 0), "파일 이름은 폴더가 아니다"
        assert grid.find_cell("Engine/World/Scene/Dev/z.h") == (1, 1) and grid.find_cell("Engine/World/Scene/Other/Dev/z.h") == (1, 0), "`Dev/` 로 끝나는 값은 그 폴더 하나"
        assert grid.find_cell("Game/Samples/g.h") is None
        assert find_runtime_dev_roots(grid, dev_folders) == []
        assert len(find_runtime_dev_roots(grid, {"_devModuleRoots": {"Source/Engine/": ""}})) == 1, "개발 전용 모듈이 Runtime 칸이면 진다"
        set_repo = {f"{SOURCE_ROOT}{path}" for path in ("Core/a.h", "Core/Up.h", "Engine/e.h", "Dev/Engine/d.h", "Editor/ed.h", "Kits/A/Dev/k.h")}
        found = {"Source/Core/a.cpp": ["Core/a.h", "Core/Up.h", "Engine/Gen.gen.h", "Engine/e.h"],
                 "Source/Engine/e.cpp": ["Core/a.h", "Dev/Engine/d.h", "Editor/ed.h"],
                 "Source/Dev/Engine/d.cpp": ["Engine/e.h", "Editor/ed.h"],
                 "Source/Kits/A/Dev/k.cpp": ["Dev/Engine/d.h", "Engine/e.h"],
                 "Source/Game/Samples/g.cpp": []}
        actual, list_uncovered = _find_grid_violations(grid, found, set_repo)
        assert actual == {"Source/Core/a.cpp": {"Core/Up.h": 1, "Engine/e.h": 1}, "Source/Engine/e.cpp": {"Dev/Engine/d.h": 1, "Editor/ed.h": 1},
                          "Source/Dev/Engine/d.cpp": {"Editor/ed.h": 1}}, actual
        assert len(list_uncovered) == 1 and "Game/Samples/g.cpp" in list_uncovered[0], "칸이 없는 파일은 진다"
        baseline = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/Core/a.cpp": {"Core/Up.h": 1, "Engine/e.h": 1, "Engine/gone.h": 1}}})
        list_change = baseline.find_changes(actual, ["Source/Core/a.cpp", "Source/Engine/e.cpp"], {})
        assert ("Source/Core/a.cpp", "Engine/gone.h", 1, 0) in list_change and ("Source/Engine/e.cpp", "Editor/ed.h", 0, 1) in list_change, "고친 줄은 줄고 새 줄은 는다"
        assert ("Source/Core/a.cpp", "Core/Up.h", 1, 1) not in list_change, "기준선의 줄은 통과한다"


class LayersRule(LintRule):
    id = "layers"
    group = "경계"
    blocks = ("아래 층 파일이 위 층 헤더에 include 를 따라 닿음(Core · Engine · GameFramework · Editor 층 표) · 에디터 Model ↔ View 경계 · [folderGuard] · 폴더 기준 include · 같은 엔진 층의 폴더끼리 서로 include(층 안 순환) · "
              "타깃 · 모듈 의존(_listDependency) · 개발 전용 · 서버 / 클라이언트 구성이 볼 수 없는 헤더에 include 를 따라 닿음(타깃 가드 표) · "
              "Core · Engine · GameFramework 런타임 · DevTools · Editor 가 위 타깃 클래스를 friend · 전방 선언으로 받음(타깃 가드 표) · "
              "높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가 더 높은 격자 칸의 헤더를 include 함(지금 어긋남은 기준선)")
    why_not_type = ("include 는 글자라 컴파일러가 방향을 모른다 — Source 가 모든 타깃의 include 루트라 컴파일 · 링크가 지난다. 헤더 자리마다 #error 파일을 쓰던 가드는 "
                    "빌드 폴더마다 파일 수천 개였고 구성 시간을 늘렸으며, 그 부분을 컴파일할 때에야 드러났다. friend · 전방 선언은 헤더를 읽지 않는다. "
                    "같은 층은 폴더마다 부분을 나누면 층 번호가 폴더 순서를 흉내 낼 뿐이다. 격자의 칸은 아직 타깃 · 폴더와 맞지 않는다")
    exceptions = "Config/Build/Layers/EngineLayers.toml [sameLayerCycle]"
    tables = ("Baseline",)
    # 읽는 표만 적는다. 폴더(`Config/Build/Layers/`)로 적으면 읽지 않는 표가 바뀌어도 저장소 전체를 돈다.
    inputs = tuple(f"Config/Build/Layers/{module}Layers.toml" for module in ("Core", "Engine", "GameFramework", "Editor")) + (TARGET_LAYERS_FILE, TARGET_FOLDER_FILE, GRID_FILE, DEV_FOLDERS_FILE)
    parts = (RelativeIncludePart, SameLayerCyclePart, UpwardNamePart, TargetIncludePart, LayerGridPart)
    caches_inspect = True
    baseline_comment = ("층 격자 기준선(layers 의 grid) — 파일 → 격자를 어긴 include → 수. 고친 줄은 `py -3 -m Scripts lint layers --ratchet` 이 뺀다. "
                        "새 어긋남은 받지 않는다(층 격자는 Config/Build/Layers/LayerGrid.toml).")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """기준선은 격자 갈래의 것만 센다."""
        part = next(part for part in self.list_part if isinstance(part, LayerGridPart))
        return part.count(scope, {path: value[part.key] for path, value in found.items() if part.key in value})
