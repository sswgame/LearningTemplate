"""
Scripts/lint/rules/layers.py

층 표(`Config/Rules/Layers/{Core,Engine,GameFramework,Editor}Layers.toml`)와 타깃 표(`TargetLayers.toml`)로 include 의 방향을 본다. 갈래는 같은 include 글을 읽는다.

1. 위 층 include(`includes`): 아래 층 파일이 위 층 헤더를 include 한다. 막는 것은 빌드다 — 층마다 부분을 짓고 위 층 헤더 자리에 `#error` 가드를 둔다.
   그런데 가드는 그 부분을 컴파일할 때만 드러나서, 층 위반이 커밋을 지나 Debug 빌드에서야 멈췄다(아무도 include 하지 않는 헤더는 빌드도 보지 않는다).
   헤더마다 자기 층에서 검사되므로 직접 include 만 보아도 전이 include 가 덮인다 — 예외는 어느 층에서나 쓰는 에디터 `[prelude]` 헤더라, 그 헤더를 거친 include 는 따라간다.
   같은 갈래가 Source 전체에서 폴더 기준으로 풀리는 include(`"Foo.h"`)도 막는다. 컴파일러가 그 파일의 폴더를 먼저 찾아 Source 기준 자리의 가드를 지나치기 때문이다.
2. 같은 층 순환(`cycles`): 엔진 층 표의 같은 층 두 폴더(표의 키)가 서로 include 한다. 같은 층은 한 부분이라 가드가 없다 — 폴더마다 부분을 나누면 층이 수십 개가
   되고 층 번호가 폴더 순서를 흉내 낼 뿐이다. 한 방향 include 는 두고 두 방향만 막는다. 아직 순환이 남은 층은 표의 `[sameLayerCycle]`("층 번호" = "까닭")에 적는다.
   순환은 두 방향이 모두 있어야 보이므로 저장소 전체 색인(`index_cache` — 바뀐 파일만 다시 뽑는다)으로 판정한다.
3. 층 격자(`grid`, `Config/Rules/Layers/LayerGrid.toml`): Source 의 C++ 파일이 높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가
   더 높은 칸의 헤더를 include 한다. 층 표는 모듈 안 폴더 순서를, 타깃 가드는 타깃마다 막을 접두를 본다. 격자는 그 위의 상한이다(칸 판정은 `common/layer_table.py`).
   include 는 Source 기준 경로로만 푼다(같은 폴더 기준 include 는 1 이 막는다). 지금 어긋남은 기준선(`LayersBaseline.json`, 파일 → include → 수)에 두고,
   기준선에 없는 어긋남은 지고, 고친 줄은 `--ratchet` 으로 뺀다. shortcut: 단위 테스트(`Test/`)는 보지 않는다. 테스트 짝을 모듈 칸으로 읽을지는 Foundation 폴더를 세울 때 정한다.

4. 타깃 경계(`targets`, `common/target_rules.py`): 타깃 · 모듈이 볼 수 없는 헤더에 include 를 따라 닿는다(타깃 · 모듈 의존 · 개발 전용 · 서버 / 클라이언트 구성).
   빌드 가드가 없어 이 갈래가 유일한 검사다. 전이 include 도 잡으므로 Source · Test 의 include 그래프 전체를 본다. `#if` 로 막힌 include 도 센다.

파일의 층은 생성기와 같은 함수(`common/layer_table.py`)로 정한다(가장 긴 키가 이긴다):
- Core: `[layer]` · `[sublayer]` 키. 단위 테스트(`Test/Unit/Core`)와 `Source/Core` 바로 아래 파일은 맨 위 층 부분이 짓는다(헤더는 가드가 없다).
- 단위 테스트 짝(`Test/Unit/<모듈 경로>`)은 `to_source_form` 으로 모듈 폴더 꼴로 읽어 그 모듈의 층 표를 따른다(생성기 `module_layer_guards` 가 짝을 같은 층 부분에 넣는다).
- Engine · GameFramework(`Runtime`): `[layer]` 키(파일 또는 폴더 접두어).
- Editor: 층 이름(`Common/<하위>` · `Common` · 최상위 폴더 · `<root>`)의 `[layer]`.

  py -3 -m Scripts lint layers [--self-check | --ratchet | --accept <파일…>]
"""

from __future__ import annotations

import functools
import json
import posixpath
import re
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Iterable, Mapping, Sequence

from common.compile_database import QUOTED_INCLUDE
from common.config_file import require_config, require_value
from common.layer_table import (EDITOR_ROOT_LAYER, GRID_FILE, MODULE_ROOT_FOLDER, LayerGrid, find_core_layer, find_layer, find_layer_key,
                                find_runtime_dev_roots, get_editor_layer_name, get_layer_table_path, make_grid, read_core_layer_map, read_layer_table)
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT, is_test_path, to_source_form
from common.project_constants import CPP_LAYERED_SUFFIXES, DEV_FOLDERS_FILE
from common.cpp_text import strip_code
from common.target_rules import TARGET_FOLDER_FILE, TARGET_LAYERS_FILE, extract_manifest, find_target_problems, make_manifest, read_target_rules
from common.module_manifest import MANIFEST_SUFFIX
from lint.index_cache import open_facts
from lint.lint_rule import LintRule, RulePart, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_staged_renames, read_text
from lint.rule_tables import Baseline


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


def find_upward_includes(module: LayerModule, found: Mapping[str, Sequence[str]], read_includes: Callable[[str], Sequence[str] | None],
                         map_display: Mapping[str, str] | None = None) -> list[str]:
    """@p found 는 볼 파일(`Source/<root>` 기준 경로) → include 글이다. 있는 헤더인지 · 거쳐 가는 prelude 헤더가 무엇을 include 하는지는 @p read_includes(없는 파일이면 None)로 묻는다.
    @p map_display 는 모듈 기준 경로 → 실제 저장소 경로(단위 테스트 짝)다. 없으면 `Source/<root>/…` 로 적는다."""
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
                display = (map_display or {}).get(relative, f"Source/{module._root}/{relative}")
                list_problem.append(f"{display}: {module._name} 층 {layer} 파일이 층 {target_layer} 헤더 `{include}` 를 include 한다{route} — 빌드의 #error 가드가 멈춘다. 필요한 것을 아래로 내리거나 의존을 뒤집는다")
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
        LayerModule("Core", MODULE_ROOT_FOLDER["Core"], make_core_layer(read_layer_table("Core", project_root)), frozenset()),
        LayerModule("Engine", MODULE_ROOT_FOLDER["Engine"], make_module_layer(read_layer_table("Engine", project_root)), frozenset()),
        LayerModule("GameFramework", MODULE_ROOT_FOLDER["GameFramework"], make_module_layer(read_layer_table("GameFramework", project_root)), frozenset()),
        LayerModule("Editor", MODULE_ROOT_FOLDER["Editor"], make_editor_layer(editor), frozenset(editor["prelude"])),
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
        # 단위 테스트 짝(`Test/Unit/<모듈 경로>`)은 그 모듈의 층 부분에서 지어지므로 모듈 폴더 꼴로 읽는다.
        source_form = to_source_form(path)
        return path.endswith(CPP_LAYERED_SUFFIXES) and source_form.startswith(SOURCE_ROOT) and not source_form.startswith(SOURCE_ROOT + "Programs/")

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

            # Core 테스트는 CMake 가 맨 위 층 부분에 짓는다(Source/Core/CMakeLists.txt) — 위 층이 없다
            map_module = {to_source_form(path): path for path in found if not (module._name == "Core" and is_test_path(path))}
            list_problem += find_upward_includes(module, {source[len(head):]: found[path] for source, path in map_module.items() if source.startswith(head)}, read_includes,
                                                 {source[len(head):]: path for source, path in map_module.items() if source != path})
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

        core = LayerModule("Core", "Core", make_core_layer({"layer": {"Math": 1, "Log": 10}, "sublayer": {}}), frozenset())
        core_source = {"Run.cpp": '#include "Core/Log/L.h"\n', "Log/L.h": "", "pch.h": "", "Math/m.h": '#include "Core/pch.h"\n'}
        assert find_case_problems(core, core_source) == [], "Core 바로 아래 .cpp 는 맨 위 부분, 바로 아래 헤더는 가드가 없다"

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


class TargetIncludePart(RulePart):
    """타깃 · 모듈 · 개발 전용 경계 — include 그래프를 끝까지 따라가 타깃 가드가 막는 헤더에 닿는 파일을 낸다(`common/target_rules.py`).
    한 파일만 바뀌어도 그 파일을 거치는 다른 파일이 걸리므로 저장소 전체 색인(`index_cache`)으로 판정한다."""
    key = "targets"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        if not scope.whole_repo and not (scope.touches(("Source", "Test"), CPP_LAYERED_SUFFIXES) or scope.touches(("Source",), (".module.json",))):
            return []
        # 판정은 요약(`contribute`)만 읽는다 — 커밋 훅은 스테이지 밖 파일도, 사실 조각 여럿도 열지 않는다.
        list_file = list_repo_files(self.root)
        list_path = [path for path in list_file if path.startswith((SOURCE_ROOT, "Test/")) and path.endswith(CPP_LAYERED_SUFFIXES)]
        includes = open_facts(self.root, "layers-targets", [__file__], list_path, lambda _, text: QUOTED_INCLUDE.findall(text), errors="replace",
                              contribute=lambda path, list_include: [json.dumps([path, list_include])])
        list_manifest = [path for path in list_file if path.startswith(SOURCE_ROOT) and path.endswith(MANIFEST_SUFFIX)]
        manifests = open_facts(self.root, "layers-target-manifests", [__file__], list_manifest, extract_manifest,
                               contribute=lambda path, fact: [] if fact is None else [json.dumps([path, *fact])])
        list_module = [make_manifest(*json.loads(token)) for token in sorted(manifests.summary)]
        return find_target_problems(dict(json.loads(token) for token in includes.summary), read_target_rules(self.root, list_module))


NAME_GUARDS = {"Core": "core", "Foundation": "foundation", "Engine": "engine", "Game/Framework/Runtime": "gameframework", "Dev/Tools": "devtools", "Editor": "editor"}   # 볼 타깃(`Source/` 기준 폴더) → 그 타깃의 [guard] 이름
# 밖에서 정의하는 안쪽 형식(`struct Owner::Event {`)은 끝 이름으로 센다 — 헤더의 안쪽 전방 선언(`struct Event;`)이 그 정의를 찾는다
TYPE_DEFINITION = re.compile(r"\b(?:class|struct)\s+(?:alignas\s*\([^)]*\)\s*)?(?:[A-Z][A-Z0-9_]*\s+)*(?:\w+\s*::\s*)*(\w+)\s*(?:final\s*)?(?::(?!:)|\{)")
TYPE_NAME_USE = re.compile(r"(?:\bfriend\s+(?:class|struct)\s+(?:\w+::)*(\w+)\s*;)|(?:(?:^|[;{}])[ \t]*(?:class|struct)\s+(?:[A-Z][A-Z0-9_]*\s+)*(\w+)\s*;)", re.MULTILINE)
# friend 함수 선언(`friend void Up::f();` · `friend R ns::f( … );`)의 한정 이름 — 함수 이름 앞의 `X::` 들(클래스 · 이름공간)
FRIEND_FUNCTION = re.compile(r"\bfriend\s+(?!class\b|struct\b)[^;{}()]*?((?:\w+\s*::\s*)+)(?:operator\s*[^\s(]+|~?\w+)\s*\(")
NAMESPACE_DEFINITION = re.compile(r"\bnamespace\s+(\w+(?:\s*::\s*\w+)*)\s*\{")


def find_type_definitions(text: str) -> list[str]:
    """형식 정의와 이름공간 이름이다 — 이름공간은 friend 함수의 한정 이름(`friend void editor::f();`)이 어느 층 것인지 가르는 데 쓴다."""
    code = strip_code(text)
    set_namespace = {part.strip() for chain in NAMESPACE_DEFINITION.findall(code) for part in chain.split("::")}
    return sorted(set(TYPE_DEFINITION.findall(code)) | set_namespace)


def find_type_name_uses(code: str) -> list[str]:
    """friend 선언 · 전방 선언이 받는 형식 이름과 friend 함수의 한정 이름 — include 없이 위 층 이름을 아는 길이다."""
    set_name = {friend or forward for friend, forward in TYPE_NAME_USE.findall(code)}
    set_name.update(part.strip() for chain in FRIEND_FUNCTION.findall(code) for part in chain.split("::") if part.strip())
    return sorted(set_name)


def find_upward_names(found: Mapping[str, Sequence[str]], map_definition: Mapping[str, Sequence[str]], map_guard: Mapping[str, Sequence[str]],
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
                                    "아래 층 열쇠는 `friend class KeyIssuer<열쇠>;` 만 두고, 위 층 접근 형식이 `KeyIssuer<열쇠>` 를 물려받아 자기 친구에게 낸다(`EngineThreadAccess` 꼴)")
    return list_problem


class UpwardNamePart(RulePart):
    """include 가드가 못 보는 길 — 아래 타깃 헤더가 위 타깃 클래스를 friend · 전방 선언으로 이름만 받는다(열쇠 형식의 친구 목록). 막는 접두어는 타깃 가드 표를 그대로 쓴다."""
    key = "names"

    def selects(self, path: str) -> bool:
        return path.endswith(CPP_LAYERED_SUFFIXES) and to_source_form(path).startswith(tuple(f"Source/{target}/" for target in NAME_GUARDS))

    def inspect(self, file: SourceFile) -> list[str]:
        return find_type_name_uses(file.code)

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
        facts = open_facts(self.root, "layers-names", [__file__], list_path, lambda _, text: find_type_definitions(text), errors="replace",
                          contribute=lambda path, list_name: [f"{name}\t{path[len(SOURCE_ROOT):]}" for name in list_name])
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
        assert find_type_definitions("struct Owner::Inner\n{\n};\n") == ["Inner"], "밖에서 정의하는 안쪽 형식"
        assert find_type_definitions("namespace sw::editor {\nnamespace inner { }\n}") == ["editor", "inner", "sw"], "이름공간도 정의로 센다"
        map_space = {"editor": ["Editor/E.cpp"], "sw": ["Core/C.h", "Editor/E.cpp"]}
        list_space = find_upward_names({"Source/Engine/k.h": find_type_name_uses("friend void sw::editor::open();\n")}, map_space, {"Engine": ["Editor"]})
        assert len(list_space) == 1 and "`editor`" in list_space[0], "위 층에만 있는 이름공간의 friend 함수"
        map_definition = {"Up": ["Editor/Up.h"], "Low": ["Core/Low.h"], "Twin": ["Editor/Twin.h", "Engine/Twin.h"]}
        map_guard = {"Core": ["Engine", "Editor"], "Engine": ["Editor"]}
        found = {"Source/Core/a.h": ["Up", "Low", "Twin", "ThirdParty"], "Source/Engine/b.h": ["Twin"]}
        list_problem = find_upward_names(found, map_definition, map_guard)
        assert len(list_problem) == 2 and "`Up`" in list_problem[0] and "Core/a.h: Core" in list_problem[1] and "`Twin`" in list_problem[1], list_problem
        assert find_upward_names({"Source/Editor/c.h": ["Up"]}, map_definition, map_guard) == [], "표에 없는 타깃은 보지 않는다"
        assert find_upward_names({"Source/Core/a.h": ["Up"]}, map_definition, map_guard, {"Core": ["Editor/Up.h"]}) == [], "[allow] 가 연 헤더의 이름은 볼 수 있다"




def find_grid_violations(grid: LayerGrid, found: Mapping[str, Sequence[str]], set_repo: set[str]) -> tuple[dict[str, dict[str, int]], list[str]]:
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
        return find_grid_violations(self.grid, found, set(list_repo_files(self.root)))[0]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = find_runtime_dev_roots(self.grid, self.dev_folders) if scope.whole_repo else []
        if not list_path:
            return list_problem
        actual, list_uncovered = find_grid_violations(self.grid, {path: found.get(path, []) for path in list_path}, set(list_repo_files(self.root)))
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
        actual, list_uncovered = find_grid_violations(grid, found, set_repo)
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
    blocks = ("아래 층 파일이 위 층 헤더를 include(Core · Engine · GameFramework · Editor 층 표) · 빌드 가드를 지나치는 폴더 기준 include · 같은 엔진 층의 폴더끼리 서로 include(층 안 순환) · "
              "타깃 · 모듈 의존(_listDependency) · 개발 전용 · 서버 / 클라이언트 구성이 볼 수 없는 헤더에 include 를 따라 닿음(타깃 가드 표) · "
              "Core · Engine · GameFramework 런타임 · DevTools · Editor 가 위 타깃 클래스를 friend · 전방 선언으로 받음(타깃 가드 표) · "
              "높이(Core → Foundation → Engine → Game → Host)나 종류(Runtime → Dev → Editor)가 더 높은 격자 칸의 헤더를 include 함(지금 어긋남은 기준선)")
    why_not_type = ("위 층 include 는 빌드의 #error 가드가 막지만 그 부분을 컴파일할 때(Debug 빌드)에야 드러나고 아무도 include 하지 않는 헤더는 보지 않는다. "
                    "같은 층은 한 부분이라 가드가 없다 — 폴더마다 부분을 나누면 층 번호가 폴더 순서를 흉내 낼 뿐이다. "
                    "friend · 전방 선언은 헤더를 읽지 않아 가드에 걸리지 않는다. "
                    "타깃 경계는 Source 가 모든 타깃의 include 루트라 컴파일 · 링크가 지나고, 타깃마다 #error 파일을 쓰던 가드는 빌드 폴더마다 파일 1 만 3 천 개였다. "
                    "격자의 칸은 아직 타깃 · 폴더와 맞지 않는다")
    exceptions = "Config/Rules/Layers/EngineLayers.toml [sameLayerCycle]"
    tables = ("Baseline",)
    # 읽는 표만 적는다. 폴더(`Config/Rules/Layers/`)로 적으면 읽지 않는 표가 바뀌어도 저장소 전체를 돈다.
    inputs = tuple(f"Config/Rules/Layers/{module}Layers.toml" for module in ("Core", "GameFramework", "Editor")) + (TARGET_LAYERS_FILE, TARGET_FOLDER_FILE, GRID_FILE, DEV_FOLDERS_FILE)
    parts = (UpwardIncludePart, SameLayerCyclePart, UpwardNamePart, TargetIncludePart, LayerGridPart)
    caches_inspect = True
    baseline_comment = ("층 격자 기준선(layers 의 grid) — 파일 → 격자를 어긴 include → 수. 고친 줄은 `py -3 -m Scripts lint layers --ratchet` 이 뺀다. "
                        "새 어긋남은 받지 않는다(층 격자는 Config/Rules/Layers/LayerGrid.toml).")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """기준선은 격자 갈래의 것만 센다."""
        part = next(part for part in self.list_part if isinstance(part, LayerGridPart))
        return part.count(scope, {path: value[part.key] for path, value in found.items() if part.key in value})
