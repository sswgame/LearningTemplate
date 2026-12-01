"""
Scripts/lint/rules/layers.py

층 표(`Config/Rules/Layers/{Core,Engine,GameFramework,Editor}Layers.toml`)로 include 의 방향을 본다. 두 갈래는 같은 include 글과 같은 층 표를 읽는다.

1. 위 층 include(`includes`): 아래 층 파일이 위 층 헤더를 include 한다. 막는 것은 빌드다 — 층마다 부분을 짓고 위 층 헤더 자리에 `#error` 가드를 둔다.
   그런데 가드는 그 부분을 컴파일할 때만 드러나서, 층 위반이 커밋을 지나 Debug 빌드에서야 멈췄다(아무도 include 하지 않는 헤더는 빌드도 보지 않는다).
   헤더마다 자기 층에서 검사되므로 직접 include 만 보아도 전이 include 가 덮인다 — 예외는 어느 층에서나 쓰는 에디터 `[prelude]` 헤더라, 그 헤더를 거친 include 는 따라간다.
   같은 갈래가 Source 전체에서 폴더 기준으로 풀리는 include(`"Foo.h"`)도 막는다. 컴파일러가 그 파일의 폴더를 먼저 찾아 Source 기준 자리의 가드를 지나치기 때문이다.
2. 같은 층 순환(`cycles`): 엔진 층 표의 같은 층 두 폴더(표의 키)가 서로 include 한다. 같은 층은 한 부분이라 가드가 없다 — 폴더마다 부분을 나누면 층이 수십 개가
   되고 층 번호가 폴더 순서를 흉내 낼 뿐이다. 한 방향 include 는 두고 두 방향만 막는다. 아직 순환이 남은 층은 표의 `[sameLayerCycle]`("층 번호" = "까닭")에 적는다.
   순환은 두 방향이 모두 있어야 보이므로 저장소 전체 색인(`index_cache` — 바뀐 파일만 다시 뽑는다)으로 판정한다.

파일의 층은 생성기와 같은 함수(`common/layer_table.py`)로 정한다(가장 긴 키가 이긴다):
- Core: `[layer]` · `[sublayer]` 키. 단위 테스트(`is_test_path`)와 `Source/Core` 바로 아래 파일은 맨 위 층 부분이 짓는다(헤더는 가드가 없다).
- Engine · GameFramework(`Runtime`): `[layer]` 키(파일 또는 폴더 접두어).
- Editor: 층 이름(`Common/<하위>` · `Common` · 최상위 폴더 · `<root>`)의 `[layer]`.

  py -3 -m Scripts lint layers [--self-check]
"""

from __future__ import annotations

import functools
import posixpath
import re
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable, Mapping, Sequence

from common.compile_database import QUOTED_INCLUDE
from common.config_file import require_config, require_value
from common.layer_table import (EDITOR_ROOT_LAYER, find_core_layer, find_layer, find_layer_key, get_editor_layer_name, get_layer_table_path, read_core_layer_map,
                                read_layer_table)
from common.project_constants import CPP_LAYERED_SUFFIXES
from common.cpp_text import strip_comments_and_strings
from lint.cpp_code import blank_preprocessor
from lint.index_cache import open_facts
from lint.lint_rule import LintRule, RulePart, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_text


@dataclass(frozen=True)
class LayerModule:
    """층 표 하나 — include 줄 머리(`Source/` 기준 폴더)와 파일 → 층 함수(`Source/<root>` 기준 경로, 없으면 None)."""
    _name: str
    _root: str
    _find_layer: Callable[[str, bool], int | None]
    _set_prelude: frozenset[str]


def make_core_layer(table: dict) -> Callable[[str, bool], int | None]:
    map_layer = read_core_layer_map(table)
    return lambda relative, is_includer: find_core_layer(map_layer, relative, is_includer)


def make_module_layer(table: dict) -> Callable[[str, bool], int | None]:
    map_layer: dict[str, int] = table["layer"]
    return lambda relative, is_includer: find_layer(map_layer, relative)


def make_editor_layer(table: dict) -> Callable[[str, bool], int | None]:
    map_layer: dict[str, int] = table["layer"]
    return lambda relative, is_includer: map_layer.get(get_editor_layer_name(relative))


def find_upward_includes(module: LayerModule, found: Mapping[str, Sequence[str]], read_includes: Callable[[str], Sequence[str] | None]) -> list[str]:
    """@p found 는 볼 파일(`Source/<root>` 기준 경로) → include 글이다. 있는 헤더인지 · 거쳐 가는 prelude 헤더가 무엇을 include 하는지는 @p read_includes(없는 파일이면 None)로 묻는다."""
    head = module._root + "/"
    list_problem: list[str] = []
    for relative, list_include in found.items():
        layer = module._find_layer(relative, True)
        if layer is None:
            continue
        list_pending = [(include, None) for include in list_include]
        set_seen: set[str] = set()
        while list_pending:
            include, via = list_pending.pop()
            if include in set_seen or not include.startswith(head):
                continue
            set_seen.add(include)
            target = include[len(head):]
            if include in module._set_prelude:
                list_pending.extend((nested, include) for nested in read_includes(target) or ())
                continue
            target_layer = module._find_layer(target, False)
            if target_layer is not None and target_layer > layer and read_includes(target) is not None:
                route = f" (`{via}` 를 거쳐)" if via else ""
                list_problem.append(f"Source/{module._root}/{relative}: {module._name} 층 {layer} 파일이 층 {target_layer} 헤더 `{include}` 를 include 한다{route} — 빌드의 #error 가드가 멈춘다. 필요한 것을 아래로 내리거나 의존을 뒤집는다")
    return list_problem


def find_relative_includes(found: Mapping[str, Sequence[str]], set_repo: set[str]) -> list[str]:
    """@p found 는 저장소 기준 경로 → include 글이다. 같은 폴더 기준으로 풀리는 include(`"Foo.h"` · `"../Foo.h"` · `"Model/Foo.h"`)를 찾는다.

    `#include "…"` 는 컴파일러가 그 파일의 폴더를 include 자리보다 먼저 찾는다. 빌드 가드(층 · View · Model 헤더 자리의 `#error`)는 `Source` 기준
    경로에 놓이므로 상대 include 는 가드를 지나친다. 생성 파일 · 셰이더처럼 include 자리로만 풀리는 글은 폴더 기준으로 파일이 없어 걸리지 않는다.
    """
    list_problem: list[str] = []
    for path, list_include in found.items():
        folder = path.rpartition("/")[0]
        for include in list_include:
            if include == "pch.h":   # 미리 컴파일 머리 — 모듈 자리의 pch.h 를 뜻하는 관례다
                continue
            if posixpath.normpath(f"{folder}/{include}") in set_repo and f"Source/{include}" not in set_repo:
                list_problem.append(f"{path}: `#include \"{include}\"` 는 같은 폴더 기준으로 풀려 빌드 가드(층 · MVVM View · Model)를 지나친다 — Source 기준 전체 경로로 쓴다")
    return list_problem


def list_modules(project_root: Path) -> list[LayerModule]:
    editor = read_layer_table("Editor", project_root)
    return [
        LayerModule("Core", "Core", make_core_layer(read_layer_table("Core", project_root)), frozenset()),
        LayerModule("Engine", "Engine", make_module_layer(read_layer_table("Engine", project_root)), frozenset()),
        LayerModule("GameFramework", "GameFramework/Runtime", make_module_layer(read_layer_table("GameFramework", project_root)), frozenset()),
        LayerModule("Editor", "Editor", make_editor_layer(editor), frozenset(editor["prelude"])),
    ]


def find_module_includes(module: str, text: str) -> list[str]:
    """글 하나가 include 하는 `<module>/` 아래 경로(모듈 기준) — 위 층 갈래와 같은 include 글(`QUOTED_INCLUDE`)에서 고른다."""
    head = module + "/"
    return [include[len(head):] for include in QUOTED_INCLUDE.findall(text) if include.startswith(head)]


def count_include_pairs(map_layer: dict[str, int], map_include: dict[str, list[str]]) -> Counter[tuple[str, str]]:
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


def find_cycles(map_layer: dict[str, int], counter: Counter[tuple[str, str]], set_allowed_layer: set[int]) -> list[str]:
    list_problem: list[str] = []
    for (source, target), count in sorted(counter.items()):
        back = counter.get((target, source), 0)
        if back and source < target and map_layer[source] not in set_allowed_layer:
            list_problem.append(f"층 {map_layer[source]}: {source} ↔ {target} ({count}/{back}) — 같은 층 폴더가 서로 include 한다. 한쪽을 위 층으로 올리거나 창구를 아래로 내려 방향을 하나로")
    return list_problem


def count_pairs(map_layer: dict[str, int], module: str, list_source: Iterable[tuple[str, str]]) -> Counter[tuple[str, str]]:
    return count_include_pairs(map_layer, {relative: find_module_includes(module, text) for relative, text in list_source})


def read_pairs(project_root: Path, module: str, map_layer: dict[str, int]) -> Counter[tuple[str, str]]:
    """같은 층 키 사이 include 수 — 파일마다의 include 는 색인(`index_cache`)에 두고(바뀐 파일만 다시 뽑는다), 판정은 파일마다 접은 쌍의 수(요약)만 읽는다."""
    head = f"Source/{module}/"
    list_path = [path for path in list_repo_files(project_root) if path.startswith(head) and path.endswith(CPP_LAYERED_SUFFIXES)]
    facts = open_facts(project_root, f"layers-{module}", [__file__, str(get_layer_table_path(module, project_root))], list_path,
                      lambda _, text: find_module_includes(module, text), errors="replace",
                      contribute=lambda path, list_include: [f"{source}\t{target}" for (source, target), count in count_include_pairs(map_layer, {path[len(head):]: list_include}).items()
                                                            for _ in range(count)])
    return Counter({tuple(token.split("\t")): count for token, count in facts.summary.items()})


class UpwardIncludePart(RulePart):
    key = "includes"

    @functools.cached_property
    def modules(self) -> list[LayerModule]:
        return list_modules(self.root)

    def selects(self, path: str) -> bool:
        # 상대 include 는 층 표 밖 모듈(에디터 확장 · 키트)에서도 View · Model 가드를 지나치므로 가드가 놓이는 모듈 전체를 본다. 위 층 판정은 모듈 머리로 거른다.
        # Programs(리플렉션 파서 같은 따로 짓는 도구)는 가드를 받지 않아 뺀다.
        return path.endswith(CPP_LAYERED_SUFFIXES) and path.startswith("Source/") and not path.startswith("Source/Programs/")

    def inspect(self, file: SourceFile) -> list[str]:
        return QUOTED_INCLUDE.findall(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        if not found:
            return []   # 볼 C++ 파일이 없으면 저장소 목록(git ls-files, 약 500 ms)을 만들지 않는다
        set_repo = set(list_repo_files(self.root))
        list_problem: list[str] = []
        for module in self.modules:
            head = f"Source/{module._root}/"

            def read_includes(target: str) -> Sequence[str] | None:
                path = head + target
                if path not in set_repo:
                    return None
                if path in found or target not in {include[len(module._root) + 1:] for include in module._set_prelude}:
                    return found.get(path, ())   # prelude 가 아닌 헤더는 있는지만 본다
                return QUOTED_INCLUDE.findall(read_text(self.root / path, errors="replace") or "")

            list_problem += find_upward_includes(module, {path[len(head):]: list_include for path, list_include in found.items() if path.startswith(head)}, read_includes)
        return list_problem + find_relative_includes(found, set_repo)

    def self_check(self) -> None:
        def find_case_problems(module: LayerModule, map_text: Mapping[str, str]) -> list[str]:
            map_include = {path: QUOTED_INCLUDE.findall(text) for path, text in sorted(map_text.items())}
            return find_upward_includes(module, map_include, map_include.get)

        engine = LayerModule("Engine", "Engine", make_module_layer({"layer": {"Low": 0, "High": 2, "Low/Up.h": 3}}), frozenset())
        map_source = {
            "Low/a.cpp": '#include "Engine/Low/b.h"\n#include "Core/x.h"\n',
            "Low/b.h": "",
            "High/c.h": '#include "Engine/Low/b.h"\n',
            "Low/Up.h": "",
        }
        assert find_case_problems(engine, map_source) == [], "아래 · 같은 층 · 다른 모듈은 통과한다"
        upward = dict(map_source, **{"Low/a.cpp": '#include "Engine/High/c.h"\n'})
        assert len(find_case_problems(engine, upward)) == 1, "위 층 include"
        file_key = dict(map_source, **{"Low/b.h": '#include "Engine/Low/Up.h"\n'})
        assert len(find_case_problems(engine, file_key)) == 1, "더 긴 파일 키가 층을 정한다"

        core = LayerModule("Core", "Core", make_core_layer({"layer": {"Math": 1, "TestFramework": 10}, "sublayer": {}}), frozenset())
        core_source = {"Math/Tests/TestX.cpp": '#include "Core/TestFramework/T.h"\n', "TestFramework/T.h": "", "pch.h": "", "Math/m.h": '#include "Core/pch.h"\n'}
        assert find_case_problems(core, core_source) == [], "Core 테스트는 맨 위 부분, 바로 아래 헤더는 가드가 없다"

        editor = LayerModule("Editor", "Editor", make_editor_layer({"layer": {"Common": 0, "Common/Workspace": 2, "Panels": 6}}),
                             frozenset({"Editor/Common/Workspace/Leaf.h"}))
        editor_source = {"Common/u.cpp": '#include "Editor/Common/Workspace/Leaf.h"\n', "Common/Workspace/Leaf.h": "", "Common/Workspace/W.h": "", "Panels/P.h": ""}
        assert find_case_problems(editor, editor_source) == [], "prelude 헤더는 어느 층에서나"
        via_prelude = dict(editor_source, **{"Common/Workspace/Leaf.h": '#include "Editor/Common/Workspace/W.h"\n'})
        list_via_prelude = find_case_problems(editor, via_prelude)
        assert len(list_via_prelude) == 1 and "Leaf.h" in list_via_prelude[0], "prelude 를 거친 위 층 include"
        assert len(find_case_problems(editor, dict(editor_source, **{"Common/u.cpp": '#include "Editor/Panels/P.h"\n'}))) == 1, "에디터 위 층"

        set_repo = {"Source/Editor/Panels/P.h", "Source/Editor/Panels/Model/M.cpp", "Source/Editor/Panels/Model/N.h", "Source/Editor/Panels/pch.h"}
        for path, include in (("Source/Editor/Panels/x.cpp", "P.h"), ("Source/Editor/Panels/Model/M.cpp", "../P.h"), ("Source/Editor/Panels/Model/M.cpp", "N.h")):
            assert len(find_relative_includes({path: [include]}, set_repo)) == 1, f"폴더 기준 include {include}"
        full = {"Source/Editor/Panels/Model/M.cpp": ["Editor/Panels/P.h", "pch.h", "Gen/Shader.hlsli", "M.cpp.gen.inl"], "Source/Editor/Panels/x.cpp": ["pch.h"]}
        assert find_relative_includes(full, set_repo) == [], "Source 기준 경로 · pch.h · include 자리로만 풀리는 글은 통과한다"


class SameLayerCyclePart(RulePart):
    key = "cycles"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """커밋 훅은 Engine C++ 이 바뀌었을 때만 돈다."""
        if not scope.whole_repo and not scope.touches(("Source/Engine",), CPP_LAYERED_SUFFIXES):
            return []
        table = read_layer_table("Engine", self.root)
        map_layer: dict[str, int] = table["layer"]
        set_allowed_layer = {int(layer) for layer in table.get("sameLayerCycle", {})}
        return find_cycles(map_layer, read_pairs(self.root, "Engine", map_layer), set_allowed_layer)

    def self_check(self) -> None:
        map_layer = {"A": 6, "B": 6, "C": 7, "A/Low": 5}
        list_source = [("A/x.cpp", '#include "Engine/B/y.h"\n'), ("B/y.cpp", '#include "Engine/A/x.h"\n'),
                      ("C/z.cpp", '#include "Engine/A/x.h"\n'), ("A/Low/w.cpp", '#include "Engine/B/y.h"\n')]
        counter = count_pairs(map_layer, "Engine", list_source)
        assert counter == Counter({("A", "B"): 1, ("B", "A"): 1}), "다른 층 · 더 긴 키(A/Low)는 세지 않는다"
        assert len(find_cycles(map_layer, counter, set())) == 1, "A ↔ B 는 하나로 낸다"
        assert find_cycles(map_layer, counter, {6}) == [], "적은 층은 두고 본다"
        assert find_cycles(map_layer, count_pairs(map_layer, "Engine", list_source[:1]), set()) == [], "한 방향은 통과한다"


TARGET_LAYERS_FILE = "Config/Rules/Layers/TargetLayers.toml"
NAME_GUARDS = {"Core": "core", "Engine": "engine", "GameFramework/Runtime": "gameframework", "DevTools": "devtools", "Editor": "editor"}   # 볼 타깃(`Source/` 기준 폴더) → 그 타깃의 [guard] 이름
TYPE_DEFINITION = re.compile(r"\b(?:class|struct)\s+(?:alignas\s*\([^)]*\)\s*)?(?:[A-Z][A-Z0-9_]*\s+)*(\w+)\s*(?:final\s*)?(?::(?!:)|\{)")
TYPE_NAME_USE = re.compile(r"(?:\bfriend\s+(?:class|struct)\s+(?:\w+::)*(\w+)\s*;)|(?:(?:^|[;{}])[ \t]*(?:class|struct)\s+(?:[A-Z][A-Z0-9_]*\s+)*(\w+)\s*;)", re.MULTILINE)
# friend 함수 선언(`friend void Up::f();` · `friend R ns::f( … );`)의 한정 이름 — 함수 이름 앞의 `X::` 들(클래스 · 이름공간)
FRIEND_FUNCTION = re.compile(r"\bfriend\s+(?!class\b|struct\b)[^;{}()]*?((?:\w+\s*::\s*)+)(?:operator\s*[^\s(]+|~?\w+)\s*\(")
NAMESPACE_DEFINITION = re.compile(r"\bnamespace\s+(\w+(?:\s*::\s*\w+)*)\s*\{")


def find_type_definitions(text: str) -> list[str]:
    """형식 정의와 이름공간 이름이다 — 이름공간은 friend 함수의 한정 이름(`friend void editor::f();`)이 어느 층 것인지 가르는 데 쓴다."""
    code = blank_preprocessor(strip_comments_and_strings(text))
    set_namespace = {part.strip() for chain in NAMESPACE_DEFINITION.findall(code) for part in chain.split("::")}
    return sorted(set(TYPE_DEFINITION.findall(code)) | set_namespace)


def find_type_name_uses(code: str) -> list[str]:
    """friend 선언 · 전방 선언이 받는 형식 이름과 friend 함수의 한정 이름 — include 없이 위 층 이름을 아는 길이다."""
    set_name = {friend or forward for friend, forward in TYPE_NAME_USE.findall(code)}
    set_name.update(part.strip() for chain in FRIEND_FUNCTION.findall(code) for part in chain.split("::") if part.strip())
    return sorted(set_name)


def find_upward_names(found: Mapping[str, Sequence[str]], map_definition: Mapping[str, Sequence[str]], map_guard: Mapping[str, Sequence[str]],
                      map_allow: Mapping[str, Sequence[str]]) -> list[str]:
    """@p found 는 볼 파일(저장소 기준) → 받는 형식 이름, @p map_definition 은 이름 → 그 이름을 정의하는 파일(`Source/` 기준)이다.
    정의가 모두 그 타깃이 볼 수 없는 접두어 아래면 위 층 이름이다. 같은 이름이 볼 수 있는 곳에도 있으면 어느 쪽인지 모르므로 넘긴다(정의가 없는 서드파티 이름도).
    @p map_allow(타깃 → 이름)는 받아도 되는 위 층 접근 형식이다. 정의가 없는 이름이 남아 있으면 낡은 줄이다."""
    list_problem = [f"{TARGET_LAYERS_FILE} [friendallow] {target}: `{name}` 를 정의하는 곳이 없다. 표에서 지우세요"
                    for target, list_name in sorted(map_allow.items()) for name in list_name if name not in map_definition]
    for path, list_name in found.items():
        target = next((target for target in sorted(map_guard, key=len, reverse=True) if path.startswith(f"Source/{target}/")), None)
        if target is None:
            continue
        tuple_denied = tuple(prefix + "/" for prefix in map_guard[target])
        set_allowed = set(map_allow.get(target, ()))
        for name in list_name:
            list_owner = map_definition.get(name, ())
            if name not in set_allowed and list_owner and all(owner.startswith(tuple_denied) for owner in list_owner):
                list_problem.append(f"{path}: {target} 가 위 타깃 형식 `{name}`({list_owner[0]}) 를 friend · 전방 선언으로 안다 — 층 가드는 include 만 막는다. "
                                    "그 층의 접근 형식(`EngineThreadAccess` 꼴: private getKey + 친구)을 위 층에 두고 아래 층은 그 형식 하나만 친구로 받는다")
    return list_problem


class UpwardNamePart(RulePart):
    """include 가드가 못 보는 길 — 아래 타깃 헤더가 위 타깃 클래스를 friend · 전방 선언으로 이름만 받는다(열쇠 형식의 친구 목록). 막는 접두어는 타깃 가드 표를 그대로 쓴다."""
    key = "names"

    def selects(self, path: str) -> bool:
        return path.endswith(CPP_LAYERED_SUFFIXES) and path.startswith(tuple(f"Source/{target}/" for target in NAME_GUARDS))

    def inspect(self, file: SourceFile) -> list[str]:
        return find_type_name_uses(file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        found = {path: list_name for path, list_name in found.items() if list_name}
        if not found:
            return []
        table_path = self.root / TARGET_LAYERS_FILE
        table = require_config(table_path)
        map_rule = require_value(table, "guard", dict, table_path)
        map_friend_allow = require_value(table, "friendallow", dict, table_path)
        map_guard = {target: map_rule[guard] for target, guard in NAME_GUARDS.items()}
        map_allow = {target: map_friend_allow.get(guard, []) for target, guard in NAME_GUARDS.items()}
        list_path = [path for path in list_repo_files(self.root) if path.startswith("Source/") and path.endswith(CPP_LAYERED_SUFFIXES)]
        facts = open_facts(self.root, "layers-names", [__file__], list_path, lambda _, text: find_type_definitions(text), errors="replace",
                          contribute=lambda path, list_name: [f"{name}\t{path[len('Source/'):]}" for name in list_name])
        map_definition: dict[str, list[str]] = {}
        for token in sorted(facts.summary):
            name, owner = token.split("\t")
            map_definition.setdefault(name, []).append(owner)
        return find_upward_names(found, map_definition, map_guard, map_allow)

    def self_check(self) -> None:
        code = "namespace sw { class Up; }\nclass Low;\n struct SW_API Gap;\nfriend class sw::Up;\nfriend struct Same;\nclass Def : public Base {};\n"
        assert find_type_name_uses(code) == ["Gap", "Low", "Same", "Up"], "friend · 전방 선언만 고르고 정의는 넘긴다"
        functions = "friend void Up::run();\nfriend sw::string editor::Panel::name( int ) const;\nfriend bool Op::operator==( const A& );\nfriend void local( Up& );\n"
        assert find_type_name_uses(functions) == ["Op", "Panel", "Up", "editor"], "friend 함수는 함수 이름 앞의 한정 이름만(반환 형식 · 한정 없는 함수는 넘긴다)"
        assert find_type_definitions("class SW_API Up final : public X {};\nstruct Low{};\nclass Fwd;\nstd::a::b c;") == ["Low", "Up"]
        assert find_type_definitions("namespace sw::editor {\nnamespace inner { }\n}") == ["editor", "inner", "sw"], "이름공간도 정의로 센다"
        map_space = {"editor": ["Editor/E.cpp"], "sw": ["Core/C.h", "Editor/E.cpp"]}
        list_space = find_upward_names({"Source/Engine/k.h": find_type_name_uses("friend void sw::editor::open();\n")}, map_space, {"Engine": ["Editor"]}, {})
        assert len(list_space) == 1 and "`editor`" in list_space[0], "위 층에만 있는 이름공간의 friend 함수"
        map_definition = {"Up": ["Editor/Up.h"], "Low": ["Core/Low.h"], "Twin": ["Editor/Twin.h", "Engine/Twin.h"]}
        map_guard = {"Core": ["Engine", "Editor"], "Engine": ["Editor"]}
        found = {"Source/Core/a.h": ["Up", "Low", "Twin", "ThirdParty"], "Source/Engine/b.h": ["Twin"]}
        list_problem = find_upward_names(found, map_definition, map_guard, {})
        assert len(list_problem) == 2 and "`Up`" in list_problem[0] and "Core/a.h: Core" in list_problem[1] and "`Twin`" in list_problem[1], list_problem
        assert find_upward_names({"Source/Editor/c.h": ["Up"]}, map_definition, map_guard, {}) == [], "표에 없는 타깃은 보지 않는다"
        assert len(find_upward_names(found, map_definition, map_guard, {"Core": ["Up"]})) == 1, "연 접근 형식은 넘긴다"
        assert len(find_upward_names({}, map_definition, map_guard, {"Core": ["Gone"]})) == 1, "정의가 없는 연 이름은 낡은 줄이다"


class LayersRule(LintRule):
    id = "layers"
    group = "경계"
    blocks = ("아래 층 파일이 위 층 헤더를 include(Core · Engine · GameFramework · Editor 층 표) · 빌드 가드를 지나치는 폴더 기준 include · 같은 엔진 층의 폴더끼리 서로 include(층 안 순환) · "
              "Core · Engine · GameFramework 런타임 · DevTools · Editor 가 위 타깃 클래스를 friend · 전방 선언으로 받음(타깃 가드 표)")
    why_not_type = ("위 층 include 는 빌드의 #error 가드가 막지만 그 부분을 컴파일할 때(Debug 빌드)에야 드러나고 아무도 include 하지 않는 헤더는 보지 않는다. "
                    "같은 층은 한 부분이라 가드가 없다 — 폴더마다 부분을 나누면 층 번호가 폴더 순서를 흉내 낼 뿐이다. "
                    "friend · 전방 선언은 헤더를 읽지 않아 가드에 걸리지 않는다")
    exceptions = "Config/Rules/Layers/EngineLayers.toml [sameLayerCycle] · Config/Rules/Layers/TargetLayers.toml [friendallow]"
    inputs = ("Config/Rules/Layers/",)
    parts = (UpwardIncludePart, SameLayerCyclePart, UpwardNamePart)
