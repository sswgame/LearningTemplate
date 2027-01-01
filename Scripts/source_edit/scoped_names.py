"""
Scripts/source_edit/scoped_names.py

C++ 이름을 선언한 범위(담은 형식 · 담은 함수)와 함께 모으고, 개명이 한 범위의 두 이름을 하나로 합치는 자리를 찾는다 — 이름 조사(`naming-census`)와 개명 표(`rename-symbol --pairs`)가 함께 쓴다.
"""

from __future__ import annotations

import bisect
import re
from collections import defaultdict
from dataclasses import dataclass
from typing import Iterable, Mapping, NamedTuple, Sequence

from common.cpp_text import strip_code
from lint.source_facts import (BODY_PREVIOUS_KEYWORDS, MACRO_NAME, NOT_BEFORE_VARIABLE, NOT_NAME, TYPE_HEAD, VARIABLE_DECLARATION, collect_classes,
                               collect_declarations, collect_functions, get_previous_token, get_type_head)


class ScopedName(NamedTuple):
    """선언 하나. 열거자 · 별칭은 줄이 0 이고 주인이 없다(`collect_declarations` 가 자리를 주지 않는다)."""

    category: str   # type · enumerator · alias · function · member · global · parameter · local
    name: str
    owner: str      # 담은 형식, 없으면 빈 글
    function: str   # 매개변수 · 지역이 든 함수(`이름:줄`), 그 밖은 빈 글
    cpp_type: str   # 변수의 형식, 함수의 반환 형식
    line: int


@dataclass
class _Scope:
    category: str    # namespace · type · enum · function · declaration(본문 없는 함수 선언) · other
    name: str
    start: int       # 머리의 시작
    open_index: int  # `{`
    close_index: int


_SCOPE_TOKEN = re.compile(r"[{}();]")
_NAMESPACE_HEAD = re.compile(r"\bnamespace\b[^()]*$|\bextern\s*$")
_TRAILING_RETURN = re.compile(r"\)[\w\s]*->[^()=;]*$")
_OPERATOR_SYMBOL = re.compile(r"\boperator\s*[^\w\s]+\s*(?=\()")   # `operator=(` 의 `=` 는 초기식이 아니고 `operator()(` 의 첫 괄호는 인자가 아니다
_FUNCTION_NAME = re.compile(r"((?:[A-Za-z_]\w*(?:<[^<>]*>)?::)*~?[A-Za-z_]\w*|\boperator\b[^(]*)\s*\(")
#: 선언에 붙는 매크로 부름(`PROPERTY( … )` · `SW_GUARDED_BY( … )`)과 `alignas( … )`. 본문이 따라오는 것(테스트 매크로)은 함수의 머리라 둔다
_MACRO_CALL = re.compile(r"\b(?:[A-Z][A-Z0-9_]{2,}|alignas)\s*\((?:[^(){};]|\{[^(){};]*\}|\((?:[^(){};]|\{[^(){};]*\}|\([^(){};]*\))*\))*\)(?!\s*\{)")
_TRAILING_MACRO = re.compile(r"(\)|\bconst|\bnoexcept|\boverride)(?:\s*\b[A-Z][A-Z0-9_]{2,}\b(?:\s*\([^()]*\))?)+\s*$")   # `void lock() SW_NO_THREAD_SAFETY_ANALYSIS {`
#: 형식 인자로 적은 함수 형식의 인자 목록(`Delegate<void( string_view newLanguage )> _onChanged;`)
_FUNCTION_TYPE_PARAMETERS = re.compile(r"<([^<>;{}()]*)(\((?:[^(){};]|\([^(){};]*\))*\))(?=[^<>;{}()]*[>,])")
_ANGLE_ARGUMENT = re.compile(r"<(?:[^<>()]|\([^()]*\))*>")
_TYPE_ALIAS = re.compile(r"\busing\s+\w+\s*=")
_TYPE_QUALIFIER = re.compile(r"\b(?:const|volatile|typename|struct|class|enum)\b|\bsw::|\bstd::|\bSW_\w*API\b")


def _blank(text: str) -> str:
    """줄 번호와 자리가 그대로인 빈칸."""
    return re.sub(r"[^\n]", " ", text)


def _remove_angle_arguments(text: str) -> str:
    while (shorter := _ANGLE_ARGUMENT.sub("", text)) != text:
        text = shorter
    return text


def _classify_open(code: str, scope_start: int, open_index: int, in_function: bool, in_parens: bool) -> tuple[str, str]:
    """`{` 하나가 여는 범위의 (종류, 이름). 형식의 이름은 `A::B` 면 B 다. 초기식 · 블록 · 인자 속 람다는 other 다."""
    if in_parens:
        return "other", ""
    head = code[scope_start:open_index]
    type_head = get_type_head(head)
    match = TYPE_HEAD.search(type_head)
    if match is not None and "(" not in type_head[:match.start()] and "=" not in type_head[match.end():]:
        return ("enum" if match.group(1).startswith("enum") else "type"), match.group(2)
    if in_function:
        return "other", ""
    if _NAMESPACE_HEAD.search(head.strip()):
        return "namespace", ""
    token = get_previous_token(code, open_index)
    if _TRAILING_RETURN.search(head) is None and _TRAILING_MACRO.search(head) is None and (not token or token in (">", "]", "=", ",") or ((token[0].isalnum() or token[0] == "_") and token not in BODY_PREVIOUS_KEYWORDS)):
        return "other", ""
    return "function", _find_function_name(head)


def _find_function_name(head: str) -> str:
    return next((match.group(1).strip() for match in _FUNCTION_NAME.finditer(head) if MACRO_NAME.fullmatch(match.group(1)) is None), "")


def _find_scopes(code: str) -> list[_Scope]:
    """@p code 의 형식 · 함수 · 함수 선언 범위를 여는 차례대로."""
    list_scope: list[_Scope] = []
    list_open: list[tuple[_Scope, int, int]] = []   # (범위, 바깥의 괄호 깊이, 바깥 문장의 시작)
    paren_depth = start = 0

    def is_in_function() -> bool:
        """가장 안쪽의 형식 · 함수가 함수인가. 함수 안에서 정의한 형식의 멤버 함수는 다시 함수다."""
        return next((scope.category for scope, _, _ in reversed(list_open) if scope.category in ("type", "function")), "") == "function"

    for match in _SCOPE_TOKEN.finditer(code):
        token, position = match.group(), match.start()
        if token == "(":
            paren_depth += 1
        elif token == ")":
            paren_depth = max(0, paren_depth - 1)
        elif token == "{":
            category, name = _classify_open(code, start, position, is_in_function(), paren_depth > 0)
            scope = _Scope(category, name, start, position, len(code))
            list_scope.append(scope)
            list_open.append((scope, paren_depth, start))
            paren_depth, start = 0, position + 1
        elif token == "}":
            if not list_open:
                continue
            scope, paren_depth, outer_start = list_open.pop()
            scope.close_index = position
            is_expression = scope.category == "other" and (paren_depth > 0 or not is_in_function())   # 초기식 뒤에도 같은 문장이 이어진다
            start = outer_start if is_expression else position + 1
        elif paren_depth == 0:
            head = _remove_angle_arguments(_OPERATOR_SYMBOL.sub("operator", code[start:position]))   # `array<int32, size( kArrName )> _arrCount;` 는 변수다
            # 함수 형식 별칭(`using F = void ( * )( int32 value );`)의 인자도 매개변수다
            if "(" in head and not is_in_function() and ("=" not in head.split("(", 1)[0] or _TYPE_ALIAS.search(head) is not None):
                list_scope.append(_Scope("declaration", _find_function_name(head), start, position, position))
            start = position + 1
    return [scope for scope in list_scope if scope.category in ("type", "enum", "function", "declaration")]


def _read_type_before(code: str, name_start: int) -> str:
    """@p name_start 의 이름 앞에 적은 형식 글 — 같은 문장 · 같은 인자 안에서만."""
    depth = 0
    position = name_start - 1
    limit = max(-1, name_start - 400)
    while position > limit:
        char = code[position]
        if char in ">)]":
            if char == ">" and code[position - 1:position] == "-":
                break
            depth += 1
        elif char in "<([":
            if depth == 0:
                break
            depth -= 1
        elif char in ";{}=" or (char == "," and depth == 0):
            break
        elif char == ":" and depth == 0 and ":" not in (code[position - 1:position], code[position + 1:position + 2]):
            break
        position -= 1
    return re.sub(r"\s+", " ", code[position + 1:name_start]).strip()


def normalize_type(cpp_type: str) -> str:
    """형식 글에서 한정어 · 이름공간 · 빈칸을 뺀 것(`const sw::vector<int32>&` → `vector<int32>&`). 저장 지정어(`static` · `thread_local` · `constexpr`)는 남는다."""
    return re.sub(r"\s*([&*<>,])\s*", r"\1", re.sub(r"\s+", " ", _TYPE_QUALIFIER.sub(" ", cpp_type))).strip()


def _collect_scope_names(code: str) -> list[ScopedName]:
    """형식 정의 · 멤버 · 전역 · 매개변수 · 지역.
    shortcut: 정규식이라 구조적 바인딩 · 함수 포인터 · 한 문장의 둘째 변수(`int32 a, b;`)는 빠진다. 그 이름이 조사에 필요해지면 libclang 으로 바꾼다."""
    code = _MACRO_CALL.sub(lambda match: _blank(match.group()), code)   # 그대로 두면 `PROPERTY( … ) int32 _count;` 가 함수 선언으로 읽힌다
    code = _FUNCTION_TYPE_PARAMETERS.sub(lambda match: f"<{_blank(match.group(2))}{match.group(1)}", code)   # 형식 글을 `>` 에 붙여 둔다(띄우면 `a > b` 로 읽힌다)
    list_scope = _find_scopes(code)
    list_open: list[_Scope] = []
    list_line_end = [match.start() for match in re.finditer("\n", code)]
    index = 0

    def get_line(position: int) -> int:
        return bisect.bisect_left(list_line_end, position) + 1

    list_name: list[ScopedName] = []
    for position, scope in enumerate(list_scope):
        if scope.category in ("type", "enum") and scope.name:
            outer = next((other for other in reversed(list_scope[:position]) if other.close_index > scope.open_index), None)
            owner = re.search(rf"\b(\w+)::{scope.name}\b[^;{{}}]*$", code[scope.start:scope.open_index])
            list_name.append(ScopedName("type", scope.name, owner.group(1) if owner else outer.name if outer is not None else "",
                                        f"{outer.name}:{get_line(outer.open_index)}" if outer is not None and outer.category == "function" else "", "", get_line(scope.open_index)))
    list_scope = [scope for scope in list_scope if scope.category != "enum"]
    for match in VARIABLE_DECLARATION.finditer(code):
        before, name, position = match.group(1), match.group(2), match.start(2)
        between = code[match.end(1):position]
        # clang-format 은 `*` · `&` · `>` 를 형식에 붙인다 — 앞을 띄운 것은 식이다(`a * b;`)
        if (before in NOT_BEFORE_VARIABLE and ">" not in between) or name in NOT_NAME or MACRO_NAME.fullmatch(name) is not None or (between[:1].isspace() and between.strip()):
            continue
        while index < len(list_scope) and list_scope[index].start <= position:
            list_open.append(list_scope[index])
            index += 1
        list_open = [scope for scope in list_open if scope.close_index >= position]
        owner = next((scope.name for scope in reversed(list_open) if scope.category == "type" and scope.name and scope.open_index < position), "")   # 이름 없는 union 의 칸은 바깥 형식의 것이다
        inner = next((scope for scope in reversed(list_open) if scope.category != "type" or scope.open_index < position), None)
        function = inner if inner is not None and inner.category != "type" else None
        cpp_type = _read_type_before(code, position)
        if cpp_type in ("", "const") or cpp_type.startswith(("return ", "using ", "typedef ", "friend ", "goto ")):
            continue
        if function is None:
            statement = re.split(r"[;{}]", code[max(0, position - 400):position])[-1]
            if statement.count("(") > statement.count(")"):   # shortcut: 초기화 목록에 람다가 든 생성자는 머리를 함수로 읽지 못한다. 그 매개변수는 조사에서 빠진다
                continue
            list_name.append(ScopedName("member" if owner else "global", name, owner, "", cpp_type, get_line(position)))
            continue
        if "::" in function.name:
            owner = function.name.rsplit("::", 2)[-2].split("<")[0]
        category = "local" if position > function.open_index else "parameter"
        if category == "parameter" and "(" not in code[function.start:position]:
            continue
        list_name.append(ScopedName(category, name, owner, f"{function.name}:{get_line(function.open_index)}", cpp_type, get_line(position)))
    return list_name


def collect_scoped_names(text: str) -> tuple[list[ScopedName], list[tuple[str, list[str]]]]:
    """C++ 글 하나의 (선언, 형식마다 (이름, 기반 이름))."""
    code = strip_code(text)
    list_name = [ScopedName(category, name, "", "", "", 0) for category, name in dict.fromkeys(collect_declarations(code))
                 if category in ("enumerator", "alias")]
    list_name += [ScopedName("function", function.name, function.owner, "", function.result, function.line) for function in collect_functions(code)]
    return list_name + _collect_scope_names(code), [(info.name, [base.split("::")[-1] for base in info.bases]) for info in collect_classes(code) if info.name]


# ------------------------------------------------------------------------------
# 개명이 만드는 겹침
# ------------------------------------------------------------------------------
class Rename(NamedTuple):
    old: str
    new: str
    set_path: frozenset[str] | None   # 바꿀 파일. None 이면 저장소 전체


def find_rename_clashes(map_file: Mapping[str, tuple[Sequence[ScopedName], Sequence[tuple[str, Sequence[str]]]]], list_rename: Iterable[Rename]) -> list[tuple[str, str, str]]:
    """
    (옛 이름, 새 이름, `파일:줄: 까닭`) — 한 범위의 다른 두 이름이 개명 뒤 같아지는 자리.
    범위는 형식과 그 기반(멤버 · 함수), 함수 하나(매개변수 · 지역), 이름공간(형식 · 별칭 · 자유 함수)이다. 다른 형식이 같은 이름을 쓰는 것은 겹침이 아니다.
    """
    map_rename: dict[str, list[Rename]] = defaultdict(list)
    for rename in list_rename:
        map_rename[rename.old].append(rename)

    def find_final(name: str, path: str) -> str:
        return next((rename.new for rename in sorted(map_rename.get(name, ()), key=lambda item: item.set_path is None) if rename.set_path is None or path in rename.set_path), name)

    map_defining_file: dict[str, set[str]] = defaultdict(set)
    for path, (_, list_type) in map_file.items():
        for name, _ in list_type:
            map_defining_file[name].add(path.rpartition(".")[0])

    def make_type_key(name: str, path: str) -> str:
        """같은 이름의 형식이 여러 파일에 있으면(`Pool::Slot` · `Cache::Slot`) 파일 줄기로 가른다 — 한 형식으로 보면 남의 칸과 겹친다고 한다."""
        return f"{name} {path.rpartition('.')[0]}" if len(map_defining_file.get(name, ())) > 1 else name

    map_base: dict[str, set[str]] = defaultdict(set)
    for path, (_, list_type) in map_file.items():
        for name, bases in list_type:
            map_base[make_type_key(name, path)].update(make_type_key(base, path) for base in bases)
    Place = tuple[str, str]   # (원래 이름, 파일:줄)
    map_member: dict[str, dict[str, set[Place]]] = defaultdict(lambda: defaultdict(set))
    map_scope: dict[str, dict[str, set[Place]]] = defaultdict(lambda: defaultdict(set))
    for path, (list_name, _) in map_file.items():
        for item in list_name:
            final, place = find_final(item.name, path), (item.name, f"{path}:{item.line or 1}")
            if item.function:
                map_scope[f"{path} {item.function}"][final].add(place)
            elif item.owner:
                map_member[make_type_key(item.owner, path)][final].add(place)
            elif item.category in ("type", "function"):   # .cpp 의 형식 · 자유 함수는 그 파일만 안다. 별칭은 담은 형식을 몰라 보지 않는다
                map_scope[f"{path} 파일" if path.endswith(".cpp") else "- 이름공간"][final].add(place)
    map_found: dict[tuple[str, str], str] = {}

    def record(final: str, set_place: set[Place], where: str) -> None:
        if len({name for name, _ in set_place}) < 2:
            return
        kept = min((place for name, place in set_place if name == final), default=None)
        for name, place in sorted(set_place):
            if name != final:
                map_found.setdefault((name, final), f"{place}: {where} 에 '{final}' 이 이미 있다({kept or ' · '.join(sorted({other for other, _ in set_place} - {name})) + ' 도 같은 이름으로 바뀐다'})")

    for scope, names in map_scope.items():
        for final, set_place in names.items():
            record(final, set_place, scope.split(" ", 1)[-1])
    for owner in map_member:
        list_chain, index = [owner], 0
        while index < len(list_chain):
            list_chain += [base for base in sorted(map_base.get(list_chain[index], ())) if base not in list_chain]
            index += 1
        for final in {final for item in list_chain for final in map_member.get(item, ())}:
            set_place = set().union(*(map_member[item].get(final, set()) for item in list_chain if item in map_member))
            record(final, set_place, owner.split(" ", 1)[0])
    return [(old, new, why) for (old, new), why in sorted(map_found.items())]
