"""
Scripts/lint/rules/shaders/shaders.py

셰이더(`.hlsl` · `.hlsli`, Content · Source)의 모양 — 1 · 2 번 갈래는 같은 셰이더 글(주석 · 전처리 줄을 같은 길이의 공백으로 지운 코드, `common/cpp_text.strip_code`)을 본다.

1. 겹친 조건 사슬(`branchChains`): `if ( a && b ) { … } else if ( a ) { … }` 처럼 앞 갈래의 `&&` 조건과 같은 항을 뒤 `else if` 가 다시 묻는 사슬.
   NVIDIA GL(ARB_gl_spirv)은 DXC 가 낸 이 모양의 SPIR-V 를 잘못 컴파일해 a 가 거짓인 점도 a 쪽 갈래를 탔다 — 캐스케이드 상자 밖 바닥이 어두웠고 같은 SPIR-V 의
   Vulkan 은 맞았다(커밋 46c0d6ad17). 고치는 모양은 겹친 분기다: `if ( a ) { if ( b ) { … } else { … } }`. 조건은 맨 바깥 `&&` 로 나눈 항으로 본다.
2. 버린 뒤 미분(`killOrder`): 픽셀 버리기(`clip` · `discard` · `SW_APPEARANCE_CLIP`) 뒤에 미분을 쓰는 읽기(암묵 밉 `Sample` · `SampleBias` · `SampleCmp`, `ddx` · `ddy` ·
   `fwidth`)가 오는 함수. Vulkan 1.2 타깃의 `clip` 은 OpKill 이라 버린 픽셀이 쿼드 이웃의 미분에서 빠져 이웃의 밉 선택이 틀린다(binding.hlsli 8-1 절).
   1.3 의 demote 를 요구하지 않으려고 순서로 막는다. 미분 · 버리기를 부르는 함수는 셰이더 전체의 호출 닫힘이라 저장소 전체 색인(바뀐 파일만 다시 뽑는다)으로 판정한다.
   이름은 `::` 뒤의 마지막 이름으로 본다 — 같은 이름의 정의가 여럿(`#if` 갈래)이면 하나라도 쓰면 쓴다고 본다. 전처리 갈래는 보지 않는다(보수적).

3. C++ · 셰이더 경계(`includeBoundary`): C++ 와 함께 컴파일하는 셰이더 헤더는 `Content/engine/resource/shaders/shared/` 에만 둔다(언리얼의 Shaders/Shared 와 같은 자리).
   C++ 는 `"shared/…"` 의 .hlsli 만 include 하고, shared 의 파일은 shared 만 include 하며, .h 를 include 하는 셰이더 파일은 바닥 파일(`shader_shared.hlsli`) 하나다.
4. 이름 꼴(`names`): 구조체 · 필드 · 함수 · include 가드의 철자(docs/agents/NamingCpp.md "HLSL"). C++ 이름은 린트 `naming-words` 가 보지만 셰이더는 읽지 않는다.
5. 바인딩 갈래(`bindingBranch`): 바인딩 방식 · 단계 텍스처 한도의 매크로(`SW_NATIVE_BINDLESS` · `SW_STAGE_TEXTURE_UNIT_LIMIT`)로 가르는 전처리 줄은 `binding/` 과 `common/common.hlsli` 에만 둔다.
   기능 셰이더가 그 매크로로 갈라 `return 1` 을 적으면 그 백엔드에서 기능이 아무 말 없이 꺼진다(가상 그림자 · 물 잔물결이 DX11 · GL 에서 그랬다). 기능 셰이더는 기능 이름(`SW_SURFACE_READS_*`)을 본다.

왜 형식이 아니라 린트인가. HLSL 에는 분기 모양 · "이 함수는 미분을 쓴다" 를 형식으로 적을 자리가 없고, C++ 와 셰이더가 include 디렉터리 하나를 함께 써 컴파일러는 경계를 모른다.
매크로는 include 한 파일 모두에 보이고, 끝에서 `#undef` 하면 밖의 `defined( … )` 가 오류 없이 거짓이 되어 5 번을 오히려 숨긴다.

  py -3 -m Scripts lint shaders [--self-check]
"""

from __future__ import annotations

import hashlib
import json
import re
from dataclasses import dataclass
from typing import Callable, Iterable, Mapping, Sequence

from common.config_file import read_json
from common.cpp_text import get_line_of, match_brace, match_paren, strip_code
from common.project_constants import SHADER_SOURCE_EXTENSIONS
from common.project_paths import SKIP_THIRD_PARTY, THIRD_PARTY_FOLDER
from common.shared_file_update import lock_shared_file
from lint.index_cache import Facts, compute_version, get_cache_root, open_facts, write_json
from lint.lint_rule import LintRule, RulePart, SourceFile
from lint.lint_scope import LintScope, list_repo_files

EXTENSIONS = tuple(sorted(SHADER_SOURCE_EXTENSIONS))   # `str.endswith` 는 튜플을 받는다

IF_PATTERN = re.compile(r"\bif\s*\(")
ELSE_PATTERN = re.compile(r"\s*else\b")
ELSE_IF_PATTERN = re.compile(r"\s*else\s+(?:SW_\w+\s+)?if\s*\(")
FUNCTION_PATTERN = re.compile(r"(?:^|[;}\n])[ \t]*(?:static[ \t]+|inline[ \t]+|precise[ \t]+)*[\w:<>,]+[ \t]+([A-Za-z_][\w:]*)[ \t]*\(([^;{}()]|\([^;{}()]*\))*\)\s*(?::\s*\w+\s*|SW_RETURN_SEMANTIC\s*\(\s*\w+\s*\)\s*)?\{")
DERIVATIVE_PATTERN = re.compile(r"\.(?:Sample|SampleBias|SampleCmp)\s*\(|\b(?:ddx|ddy|ddx_coarse|ddy_coarse|ddx_fine|ddy_fine|fwidth)\s*\(")
KILL_PATTERN = re.compile(r"\bclip\s*\(|\bdiscard\b|\bSW_APPEARANCE_CLIP\s*\(")
CALL_PATTERN = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
KEYWORDS = {"if", "for", "while", "switch", "return", "clip", "discard"}


def _skip_statement(code: str, index: int) -> int:
    """@p index 에서 시작하는 문장(블록 · 한 줄 · 겹친 if 사슬)의 끝 다음 자리를 돌려준다."""
    while index < len(code) and code[index].isspace():
        index += 1
    if index < len(code) and code[index] == "{":
        return match_brace(code, index) + 1
    match = re.compile(r"(?:SW_\w+\s+)?if\s*\(").match(code, index)
    if match:
        index = _skip_statement(code, match_paren(code, match.end() - 1) + 1)
        if ELSE_PATTERN.match(code, index):
            return _skip_statement(code, ELSE_PATTERN.match(code, index).end())
        return index
    depth = 0
    while index < len(code):
        if code[index] in "([":
            depth += 1
        elif code[index] in ")]":
            depth -= 1
        elif code[index] == ";" and depth == 0:
            return index + 1
        index += 1
    return index


def _strip_outer(term: str) -> str:
    term = re.sub(r"\s+", "", term)
    while term.startswith("(") and match_paren(term, 0) == len(term) - 1:
        term = term[1:-1]
    return term


def _split_conjuncts(condition: str) -> list[str]:
    condition = _strip_outer(condition)
    list_term: list[str] = []
    depth = 0
    start = 0
    for index, char in enumerate(condition):
        if char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        elif depth == 0 and condition.startswith("&&", index):
            list_term.append(condition[start:index])
            start = index + 2
    list_term.append(condition[start:])
    if any("||" in term and _strip_outer(term) == term for term in list_term):
        return [condition]  # 맨 바깥에 || 가 있으면 && 항으로 나누지 않는다
    return [_strip_outer(term) for term in list_term]


def _find_problems_in_text(path: str, text: str) -> list[str]:
    code = strip_code(text)
    list_problem: list[str] = []
    set_else_if_start: set[int] = set()
    for match in IF_PATTERN.finditer(code):
        if match.start() in set_else_if_start:
            continue
        list_condition: list[list[str]] = []
        open_index = match.end() - 1
        while True:
            close_index = match_paren(code, open_index)
            list_term = _split_conjuncts(code[open_index + 1:close_index])
            shared = next((term for earlier in list_condition if len(earlier) > 1 for term in list_term if term in earlier), None)
            if shared is not None:
                line = get_line_of(code, open_index)
                list_problem.append(f"{path}:{line}: else if 가 앞 갈래의 && 항 `{shared}` 를 다시 묻는다 — NVIDIA GL(ARB_gl_spirv)이 이 모양을 잘못 컴파일한다(46c0d6ad17). "
                                   f"`if ( {shared} ) {{ if ( 나머지 ) … else … }}` 로 겹친다")
            list_condition.append(list_term)
            next_match = ELSE_IF_PATTERN.match(code, _skip_statement(code, close_index + 1))
            if not next_match:
                break
            if_start = IF_PATTERN.search(code, next_match.start())
            set_else_if_start.add(if_start.start())
            open_index = next_match.end() - 1
    return list_problem


class BranchChainPart(RulePart):
    key = "branchChains"
    roots = ("Content/", "Source/")
    suffixes = EXTENSIONS
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_problems_in_text(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        return [problem for list_found in found.values() for problem in list_found]

    def self_check(self) -> None:
        bad = "float f( bool a, bool b )\n{\n    float x = 0;\n    if ( a && b )\n    {\n        x = 1;\n    }\n    else if ( a )\n        x = 2;\n    return x;\n}\n"
        bad_branch = "void f() { SW_BRANCH if ( ( inside ) && usesSoft() ) { x = 1; } else if ( c ) { } else SW_BRANCH if ( inside ) { x = 2; } }"
        bad_nested = "void f() { if ( a && b ) { if ( c ) { x = 1; } else { x = 3; } } else if ( b && d ) { x = 2; } }"
        good = "void f() { SW_BRANCH if ( a ) { SW_BRANCH if ( b ) { x = 1; } else { x = 2; } } }"
        good_or = "void f() { if ( a || b && c ) { x = 1; } else if ( a ) { x = 2; } }"
        good_separate = "void f() { if ( a && b ) { x = 1; } if ( a ) { x = 2; } }"
        good_single = "void f() { if ( a ) { x = 1; } else if ( a && b ) { x = 2; } }"
        assert len(_find_problems_in_text("a.hlsl", bad)) == 1, _find_problems_in_text("a.hlsl", bad)
        assert ":8:" in _find_problems_in_text("a.hlsl", bad)[0]
        assert len(_find_problems_in_text("a.hlsl", bad_branch)) == 1, _find_problems_in_text("a.hlsl", bad_branch)
        assert len(_find_problems_in_text("a.hlsl", bad_nested)) == 1, _find_problems_in_text("a.hlsl", bad_nested)
        for text in (good, good_or, good_separate, good_single, "// if ( a && b ) {} else if ( a ) {}\n"):
            assert _find_problems_in_text("a.hlsl", text) == [], (text, _find_problems_in_text("a.hlsl", text))


def _collect_functions(path: str, text: str) -> list[tuple[str, str, str]]:
    """글 하나의 (경로, 마지막 이름, 본문) 들을 돌려준다. 전처리 줄은 지운다(갈래를 모두 본문으로 본다)."""
    code = strip_code(text)
    list_function: list[tuple[str, str, str]] = []
    for match in FUNCTION_PATTERN.finditer(code):
        name = match.group(1).split("::")[-1]
        if name in KEYWORDS:
            continue
        open_index = match.end() - 1
        list_function.append((path, name, code[open_index + 1:match_brace(code, open_index)]))
    return list_function


def _close_over(list_function: list[tuple[str, str, str]], pattern: re.Pattern) -> set[str]:
    """본문에 @p pattern 이 있거나 그런 함수를 부르는 함수 이름의 닫힘이다."""
    set_name = {name for _, name, body in list_function if pattern.search(body)}
    changed = True
    while changed:
        changed = False
        for _, name, body in list_function:
            if name in set_name:
                continue
            if any(call in set_name for call in CALL_PATTERN.findall(body)):
                set_name.add(name)
                changed = True
    return set_name


def _find_first_kill(body: str, set_kill: set[str]) -> int:
    first = len(body)
    match = KILL_PATTERN.search(body)
    if match:
        first = match.start()
    for call in CALL_PATTERN.finditer(body):
        if call.group(1) in set_kill and call.start() < first:
            first = call.start()
    return first if first < len(body) else -1


def _find_problems(list_source: Iterable[tuple[str, str]]) -> list[str]:
    return _find_problems_in_functions([function for path, text in list_source for function in _collect_functions(path, text)])


def _evaluate_function(path: str, name: str, body: str, set_kill: set[str], set_derivative: set[str]) -> str | None:
    """함수 하나의 위반 줄(없으면 None) — 버리기 · 미분 닫힘(`set_kill` · `set_derivative`)과 그 함수 본문만 본다."""
    kill_index = _find_first_kill(body, set_kill)
    if kill_index < 0:
        return None
    rest = body[kill_index:]
    # 버리기 자신은 건너뛴다. `discard` 는 괄호 없는 문장이라 낱말만 — 뒤의 첫 `(` 까지 건너뛰면 `discard; … .Sample(` 의 미분 읽기를 삼킨다
    rest = rest[len("discard"):] if re.match(r"discard\b", rest) else rest[rest.find("(") + 1:] if rest[:1].isalpha() else rest
    derivative = DERIVATIVE_PATTERN.search(rest)
    late_call = next((call.group(1) for call in CALL_PATTERN.finditer(rest) if call.group(1) in set_derivative and call.group(1) != name), None)
    if not (derivative or late_call):
        return None
    what = derivative.group(0).strip() if derivative else f"{late_call}()"
    return f"{path}: {name} 이 픽셀을 버린 뒤 미분을 쓰는 읽기({what})를 한다 — 버리기를 출력을 다 만든 뒤로 옮긴다(binding.hlsli 8-1 절)"


def _find_problems_in_functions(list_function: list[tuple[str, str, str]]) -> list[str]:
    """(경로, 이름, 몸) 목록 — 버리기 · 미분을 부르는 함수 닫힘은 파일을 건너므로 셰이더 전체를 넘긴다(자체 검사의 입구)."""
    set_derivative = _close_over(list_function, DERIVATIVE_PATTERN)
    set_kill = _close_over(list_function, KILL_PATTERN)
    return [problem for path, name, body in list_function if (problem := _evaluate_function(path, name, body, set_kill, set_derivative)) is not None]


def _fold_functions(path: str, list_function: list[list[str]]) -> list[str]:
    """파일 하나의 함수마다 요약 토큰 — (경로, 차례, 이름, 본문 해시, 직접 버리기, 직접 미분, 부르는 이름들). 본문은 사실에만 둔다."""
    return ["\t".join([path, str(index), name, hashlib.sha1(body.encode("utf-8")).hexdigest()[:16], "1" if KILL_PATTERN.search(body) else "0",
                       "1" if DERIVATIVE_PATTERN.search(body) else "0", ",".join(sorted(set(CALL_PATTERN.findall(body))))])
            for index, (name, body) in enumerate(list_function)]


@dataclass(frozen=True)
class FunctionRow:
    path: str
    index: int
    name: str
    body_hash: str
    has_kill: bool
    has_derivative: bool
    set_call: frozenset[str]


def _parse_row(token: str) -> FunctionRow:
    path, index, name, body_hash, kill, derivative, calls = token.split("\t")
    return FunctionRow(path, int(index), name, body_hash, kill == "1", derivative == "1", frozenset(calls.split(",")) - {""})


def _close_over_rows(list_row: list[FunctionRow], is_direct: Callable[[FunctionRow], bool]) -> set[str]:
    """`_close_over` 와 같은 닫힘을 역방향 간선(부르는 이름 → 그 이름을 부르는 함수 이름)으로 — 본문 없이 요약만으로."""
    map_caller: dict[str, set[str]] = {}
    for row in list_row:
        for call in row.set_call:
            map_caller.setdefault(call, set()).add(row.name)
    set_name = {row.name for row in list_row if is_direct(row)}
    list_pending = list(set_name)
    while list_pending:
        for caller in map_caller.get(list_pending.pop(), ()):
            if caller not in set_name:
                set_name.add(caller)
                list_pending.append(caller)
    return set_name


def _evaluate_incremental(list_row: list[FunctionRow], map_cached: dict[str, str], read_bodies: Callable[[list[str]], dict[str, list[list[str]]]],
                     list_path_order: Sequence[str]) -> tuple[list[str], dict[str, str]]:
    """
    요약(함수마다의 행)으로 닫힘을 내고, 버리기에 닿는 함수(직접 버리거나 버리는 이름을 부른다)만 판정한다. 판정은 (경로, 차례, 이름, 본문 해시, 부르는 이름 중 닫힘에 든 것)을
    열쇠로 `map_cached` 에서 꺼내고, 없을 때만 그 파일의 본문(`read_bodies`)을 읽는다 — 바뀐 파일의 함수와, 닫힘 소속이 바뀐 이름을 부르는 함수만 다시 판정한다.
    돌려주는 것은 (위반 줄, 새 판정 캐시).
    """
    set_kill = _close_over_rows(list_row, lambda row: row.has_kill)
    set_derivative = _close_over_rows(list_row, lambda row: row.has_derivative)
    map_key: dict[str, FunctionRow] = {}
    for row in list_row:
        if row.has_kill or row.set_call & set_kill:
            map_key[json.dumps([row.path, row.index, row.name, row.body_hash, sorted(row.set_call & set_kill), sorted(row.set_call & set_derivative)])] = row
    list_miss = sorted({row.path for key, row in map_key.items() if key not in map_cached})
    map_body = read_bodies(list_miss) if list_miss else {}
    map_result: dict[str, str] = {}
    for key, row in map_key.items():
        if key in map_cached:
            map_result[key] = map_cached[key]
        else:
            name, body = map_body[row.path][row.index]
            map_result[key] = _evaluate_function(row.path, name, body, set_kill, set_derivative) or ""
    map_order = {path: order for order, path in enumerate(list_path_order)}
    list_problem = [map_result[key] for key, row in sorted(map_key.items(), key=lambda item: (map_order.get(item[1].path, len(map_order)), item[1].path, item[1].index))
                   if map_result[key]]
    return list_problem, map_result


class KillOrderPart(RulePart):
    key = "killOrder"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """
        Content · Source 의 셰이더 함수 — 함수마다의 요약 행(`_fold_functions`)만 읽어 버리기 · 미분 닫힘을 내고(역방향 간선), 버리기에 닿는 함수의 판정은
        `result.json` 에 둔다. 본문(사실)은 판정이 없는(바뀐 파일 · 닫힘 소속이 바뀐 이름을 부르는) 함수의 파일만 읽는다(`_evaluate_incremental`).
        """
        if not scope.whole_repo and not scope.touches(("Content", "Source"), EXTENSIONS):
            return []
        list_path = [path for path in list_repo_files(self.root)
                    if path.startswith(("Content/", "Source/")) and path.endswith(EXTENSIONS) and THIRD_PARTY_FOLDER not in path.split("/")]

        def open_functions(want: Iterable[str]) -> Facts:
            return open_facts(self.root, "shaders-kill-order", [__file__], list_path, lambda path, text: [[name, body] for _, name, body in _collect_functions(path, text)],
                             want=want, contribute=_fold_functions)

        list_row = [_parse_row(token) for token in open_functions(()).summary]
        version = compute_version([__file__])   # 판정 글이 바뀌면 캐시한 판정을 버린다
        # 판 폴더 안에 둔다(사실과 같은 판). 판마다 한 파일이면 이 파일이 다른 워크트리와 판이 갈릴 때 서로 덮어써 매번 모두 다시 판정했다.
        result_path = get_cache_root(self.root) / "shaders-kill-order" / version / "results.cache"
        with lock_shared_file(result_path):   # 워크트리끼리 같은 파일을 읽고 고쳐 쓴다. 잠금 밖이면 겹친 실행이 서로 더한 판정을 지운다
            try:
                document = read_json(result_path)
                map_cached = document["results"] if document.get("version") == version else {}
            except (OSError, ValueError, KeyError):
                map_cached = {}
            list_problem, map_result = _evaluate_incremental(list_row, map_cached, lambda list_miss: open_functions(list_miss).map_fact, list_path)
            if map_result != map_cached:
                result_path.parent.mkdir(parents=True, exist_ok=True)
                write_json(result_path, {"version": version, "results": map_result})
        return list_problem

    def self_check(self) -> None:
        helper = "float4 readAlbedo( float2 uv )\n{\n    return g_Albedo.Sample( g_Sampler, uv );\n}\n"
        killer = "static void Appearance::clipDither( float a, float2 p )\n{\n    clip( a - 0.5f );\n}\n"
        bad = helper + killer + "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    Appearance::clipDither( 0.5f, uv );\n    return readAlbedo( uv );\n}\n"
        good = helper + killer + "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    const float4 albedo = readAlbedo( uv );\n    Appearance::clipDither( 0.5f, uv );\n    return albedo;\n}\n"
        direct = "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    clip( uv.x - 0.5f );\n    return float4( ddx( uv ), 0.0f, 1.0f );\n}\n"
        level = "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    discard;\n    return g_Albedo.SampleLevel( g_Sampler, uv, 0.0f );\n}\n"
        assert len(_find_problems([("a.hlsl", bad)])) == 1, _find_problems([("a.hlsl", bad)])
        assert _find_problems([("a.hlsl", good)]) == [], _find_problems([("a.hlsl", good)])
        assert len(_find_problems([("a.hlsl", direct)])) == 1
        assert _find_problems([("a.hlsl", level)]) == []  # 밉을 적은 읽기는 미분을 쓰지 않는다
        discard = level.replace("SampleLevel( g_Sampler, uv, 0.0f )", "Sample( g_Sampler, uv )")
        assert len(_find_problems([("a.hlsl", discard)])) == 1, "discard 뒤의 첫 괄호가 미분 읽기여도 잡는다"
        assert _find_problems([("a.hlsl", "// clip( x ); g.Sample( s, uv );\nfloat f() { return 1.0f; }\n")]) == []
        # 요약 + 판정 캐시(증분)가 전체 판정과 같다 — 처음(캐시 없음), 그대로(본문을 읽지 않는다), 버리기 함수를 고친 뒤(그 이름을 부르는 함수만 다시 판정).
        map_source = {"a.hlsl": helper + killer, "b.hlsl": "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    Appearance::clipDither( 0.5f, uv );\n    return readAlbedo( uv );\n}\n",
                     "c.hlsl": good.replace("PSMain", "PSGood"), "d.hlsl": direct}

        def incremental(map_text: dict[str, str], map_cached: dict[str, str]) -> tuple[list[str], dict[str, str], list[str]]:
            map_fact = {path: [[name, body] for _, name, body in _collect_functions(path, text)] for path, text in map_text.items()}
            list_read: list[str] = []
            list_row = [_parse_row(token) for path in sorted(map_fact) for token in _fold_functions(path, map_fact[path])]
            list_problem, map_result = _evaluate_incremental(list_row, map_cached, lambda list_miss: (list_read.extend(list_miss), {path: map_fact[path] for path in list_miss})[1], sorted(map_text))
            assert list_problem == _find_problems(sorted(map_text.items())), (list_problem, _find_problems(sorted(map_text.items())))
            return list_problem, map_result, list_read

        list_problem, map_cached, list_read = incremental(map_source, {})
        assert len(list_problem) == 2 and list_read, list_problem
        assert incremental(map_source, map_cached)[2] == [], "바뀐 것이 없으면 본문을 읽지 않는다"
        map_split = {"h.hlsl": helper, "k.hlsl": killer, "p.hlsl": map_source["b.hlsl"], "d.hlsl": direct}
        _, map_cached, _ = incremental(map_split, {})
        list_problem, _, list_read = incremental(dict(map_split, **{"h.hlsl": helper.replace("g_Albedo.Sample( g_Sampler, uv )", "float4( uv, 0.0f, 1.0f )")}), map_cached)
        assert list_read == ["p.hlsl"] and len(list_problem) == 1, (list_read, list_problem)   # 미분 닫힘에서 빠진 이름을 부르는 함수의 파일만 다시 읽는다


INCLUDE_PATTERN = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.M)
SHARED_FOLDER = "Content/engine/resource/shaders/shared/"
SHARED_FLOOR = SHARED_FOLDER + "common/shader_shared.hlsli"


def _find_boundary_problems(path: str, text: str) -> list[str]:
    """include 줄 하나마다 경계를 본다. 주석 처리한 include 는 줄 머리가 `#` 이 아니라 걸리지 않는다."""
    is_shader = path.endswith(EXTENSIONS)
    list_problem: list[str] = []
    for match in INCLUDE_PATTERN.finditer(text):
        target = match.group(1)
        line = get_line_of(text, match.start())
        if target.endswith(".hlsli") and not target.startswith("shared/") and (not is_shader or path.startswith(SHARED_FOLDER)):
            who = "shared 헤더" if is_shader else "C++"
            list_problem.append(f'{path}:{line}: {who} 가 shared 밖의 셰이더 헤더 `{target}` 을 include 한다 — 함께 컴파일하는 선언 · 식은 {SHARED_FOLDER} 에 두고 "shared/…" 로 include 한다')
        elif is_shader and target.endswith(".h") and path != SHARED_FLOOR:
            list_problem.append(f"{path}:{line}: 셰이더가 C++ 헤더 `{target}` 를 include 한다 — C++ 판 형식 · 내장 함수는 ShaderInterop.h 에 두고 {SHARED_FLOOR} 만 include 한다")
    return list_problem


class IncludeBoundaryPart(RulePart):
    key = "includeBoundary"
    roots = ("Content/", "Source/", "Test/")
    suffixes = EXTENSIONS + (".h", ".cpp", ".inl")
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_boundary_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        return [problem for list_found in found.values() for problem in list_found]

    def self_check(self) -> None:
        include = '#include "{}"\n'.format
        for path, target in (("Source/a.cpp", "light_data.hlsli"), ("Test/a.h", "binding/binding.hlsli"), (SHARED_FOLDER + "a.hlsli", "common.hlsli"),
                             (SHARED_FOLDER + "a.hlsli", "Core/Math/VectorMath.h"), ("Content/engine/resource/shaders/a.hlsl", "Core/Base/TypeAliases.h")):
            assert len(_find_boundary_problems(path, include(target))) == 1, (path, target)
        for path, target in (("Source/a.cpp", "shared/lighting/light_data.hlsli"), ("Source/a.cpp", "Core/Math/VectorMath.h"), (SHARED_FOLDER + "a.hlsli", "shared/common/hash.hlsli"),
                             (SHARED_FLOOR, "Engine/Rendering/Graphics/Shader/ShaderInterop.h"), ("Content/engine/resource/shaders/a.hlsl", "common.hlsli")):
            assert _find_boundary_problems(path, include(target)) == [], (path, target)
        assert _find_boundary_problems("Source/a.cpp", '// #include "light_data.hlsli"\n') == []


_STRUCT_RE = re.compile(r"\bstruct\s+(\w+)[^{;()]*\{")
_FIELD_RE = re.compile(r"[\w>]\s+(\w+)\s*(?:\[[^\]]*\]\s*)*(?::\s*\w+\s*)?$")
_MACRO_USE_RE = re.compile(r"\bSW_\w+")   # 필드 뒤의 초깃값 매크로(`SW_SHADER_SHARED_VALUE_INIT`)
_FUNCTION_RE = re.compile(r"^[ \t]*(?:(?:static|inline|precise)\s+)*[A-Za-z_]\w*(?:<[^<>;]*>)?\s+(?:\w+::)?(\w+)\s*\([^;{}]*\)\s*(?::\s*\w+\s*)?\{", re.MULTILINE)
_GUARD_RE = re.compile(r"#\s*ifndef\s+(\w+)\s*\n\s*#\s*define\s+\1\b")
_TYPE_NAME_RE = re.compile(r"[A-Z][A-Za-z0-9]*")
_FIELD_NAME_RE = re.compile(r"_[a-z]\w*")
_FUNCTION_NAME_RE = re.compile(r"[a-z][A-Za-z0-9]*|[VHDGPCAM]S[A-Z]\w*|[A-Z]\w*Main|SW_[A-Z0-9_]+")   # 진입점은 파이프라인 XML 이 문자열로 부르고, `SW_NUMTHREADS( … )` 줄은 매크로다
_GUARD_NAME_RE = re.compile(r"SW_[A-Z0-9_]+_HLSLI")


def _find_name_problems(path: str, text: str) -> list[str]:
    """이름 꼴이 어긋난 선언을 "파일:줄: 까닭" 줄로 돌려준다."""
    code = strip_code(text)
    list_problem: list[str] = []

    def require_shape(shape: re.Pattern, name: str, index: int, reason: str) -> None:
        if shape.fullmatch(name) is None:
            list_problem.append(f"{path}:{get_line_of(text, index)}: '{name}' — {reason}")

    for found in _STRUCT_RE.finditer(code):
        require_shape(_TYPE_NAME_RE, found[1], found.start(1), "형식은 PascalCase 다")
        offset, end = found.end(), match_brace(code, found.end() - 1)
        for statement in _blank_nested(code[offset:end]).split(";")[:-1]:
            field = _FIELD_RE.search(_MACRO_USE_RE.sub(lambda macro: " " * len(macro[0]), statement).rstrip())
            if field is not None:
                require_shape(_FIELD_NAME_RE, field[1], offset + field.start(1), "구조체 필드는 _camelCase 다")
            offset += len(statement) + 1
    for found in _FUNCTION_RE.finditer(code):
        if found[1] not in ("if", "for", "while", "switch"):
            require_shape(_FUNCTION_NAME_RE, found[1], found.start(1), "함수는 camelCase, 진입점은 단계 이름(`VSMain`)이다")
    if path.endswith(".hlsli"):
        guard = _GUARD_RE.search(text)
        require_shape(_GUARD_NAME_RE, guard[1] if guard is not None else "", guard.start(1) if guard is not None else 0, "include 가드는 SW_<분야>_<파일>_HLSLI 다")
    return list_problem


def _blank_nested(body: str) -> str:
    """구조체 몸통에서 안쪽 중괄호(멤버 함수 몸통)를 같은 길이로 지우고, 닫는 자리는 문장 끝(`;`)으로 바꾼다."""
    list_character: list[str] = []
    depth = 0
    for character in body:
        depth += character == "{"
        depth -= character == "}"
        is_close = character == "}" and depth == 0
        list_character.append(";" if is_close else " " if depth > 0 and character != "\n" else character)
    return "".join(list_character)


class NamePart(RulePart):
    key = "names"
    roots = ("Content/", "Source/")
    suffixes = EXTENSIONS
    skip_parts = SKIP_THIRD_PARTY | {"matgraph"}   # 머티리얼 그래프가 짓는 생성물이다

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_name_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        return [problem for list_problem in found.values() for problem in list_problem]

    def self_check(self) -> None:
        clean = ("#ifndef SW_COMMON_A_HLSLI\n#define SW_COMMON_A_HLSLI\nstruct InstanceData : Base\n{\n    float3 _position : POSITION;\n    float _arrWeight[4];\n    uint _slot SW_VALUE_INIT;\n"
                 "    static InstanceData load( uint slot );\n    float get()\n    {\n        float value = 1.0;\n        return value;\n    }\n    uint _count;\n};\n"
                 "InstanceData InstanceData::load( uint slot )\n{\n    if ( slot )\n    {\n    }\n}\nfloat4 PSMain( Varyings input ) : SV_Target\n{\n}\n#endif\n")
        assert _find_name_problems("a.hlsli", clean) == [], _find_name_problems("a.hlsli", clean)
        for bad, word in (("struct instance_t\n{\n};\n", "PascalCase"), ("struct A\n{\n    float get()\n    {\n    }\n    float position;\n};\n", "_camelCase"),
                          ("float LoadDepth( float2 uv )\n{\n}\n", "진입점")):
            list_problem = _find_name_problems("a.hlsl", bad)
            assert len(list_problem) == 1 and word in list_problem[0], (bad, list_problem)
        assert len(_find_name_problems("a.hlsli", "float get()\n{\n}\n")) == 1


_BINDING_BRANCH_RE = re.compile(r"^[ \t]*#[ \t]*(?:el)?if[^\n]*?\b(SW_NATIVE_BINDLESS|SW_STAGE_TEXTURE_UNIT_LIMIT)\b", re.M)
_BINDING_BRANCH_HOMES = ("Content/engine/resource/shaders/binding/", "Content/engine/resource/shaders/common/common.hlsli")


def _find_binding_branch_problems(path: str, text: str) -> list[str]:
    """바인딩 방식 · 텍스처 한도로 가르는 전처리 줄을 "파일:줄: 까닭" 으로 돌려준다. 줄 끝 주석은 보지 않는다."""
    if path.startswith(_BINDING_BRANCH_HOMES):
        return []
    code = re.sub(r"//[^\n]*", "", text)
    return [f"{path}:{get_line_of(code, found.start(1))}: `{found[1]}` 로 가른다 — 백엔드마다 다른 바인딩은 binding/ 의 함수가 풀고, 텍스처 한도로 빠지는 읽기는 common.hlsli 예산의 "
            "기능 이름(SW_SURFACE_READS_*)으로 가른다" for found in _BINDING_BRANCH_RE.finditer(code)]


class BindingBranchPart(RulePart):
    key = "bindingBranch"
    roots = ("Content/", "Source/")
    suffixes = EXTENSIONS
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> list[str]:
        return _find_binding_branch_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        return [problem for list_problem in found.values() for problem in list_problem]

    def self_check(self) -> None:
        shader = "Content/engine/resource/shaders/lighting/lighting.hlsli"
        for bad in ("#if defined( SW_NATIVE_BINDLESS )\n", "    #elif SW_STAGE_TEXTURE_UNIT_LIMIT <= 16\n", "#ifdef SW_NATIVE_BINDLESS\n", "# ifndef SW_NATIVE_BINDLESS\n"):
            assert len(_find_binding_branch_problems(shader, bad)) == 1, bad
            for home in _BINDING_BRANCH_HOMES:
                assert _find_binding_branch_problems(home if home.endswith(".hlsli") else home + "binding_texture.hlsli", bad) == [], (home, bad)
        assert _find_binding_branch_problems(shader, "#if defined( SW_SURFACE_READS_VIRTUAL_SHADOW ) // SW_NATIVE_BINDLESS 가 아니다\n") == []


class ShadersRule(LintRule):
    id = "shaders"
    caches_inspect = True   # inspect 하는 갈래(분기 사슬 · include 경계 · 이름 꼴 · 바인딩 갈래)는 파일 글만 본다. 저장소 전체 실행이 C++ · 셰이더 약 1.5 만 파일을 매번 다시 읽고 훑었다
    group = "셰이더"
    blocks = "`if ( a && b ) … else if ( a )` 사슬(NVIDIA GL 오컴파일) · 픽셀 버리기(clip · discard) 뒤의 미분 읽기 · shared 밖 셰이더 헤더의 C++ include · 바닥 파일 밖 셰이더의 .h include · 구조체 · 필드 · 함수 · include 가드의 이름 꼴 · binding/ 밖에서 바인딩 방식 · 텍스처 한도로 가르는 전처리 줄"
    why_not_type = "HLSL 에 분기 모양 · 미분을 쓰는 함수를 적을 형식이 없고, C++ 와 셰이더가 include 디렉터리를 함께 쓰며, 이름 꼴은 컴파일러가 보지 않고, 매크로는 include 한 파일 모두에 보인다"
    parts = (BranchChainPart, KillOrderPart, IncludeBoundaryPart, NamePart, BindingBranchPart)
