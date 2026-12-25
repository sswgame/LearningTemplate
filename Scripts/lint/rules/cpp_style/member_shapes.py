"""
Scripts/lint/rules/cpp_style/member_shapes.py

cpp-style 의 클래스 멤버 선언 판정 — 선언 순서(규칙 1) · 깃발 칸(2) · 끊긴 비트필드 묶음(6) · PROPERTY 칸의 상수 기본값 자리(20). 규칙 설명은 `cpp_style.py` 머리에 있다.
"""

from __future__ import annotations

import re
from typing import Iterable, Iterator, Mapping

from common.project_paths import is_test_path
from common.cpp_text import find_param_list_end, get_line_of, match_brace, STATE_ONLY_PROPERTY, strip_code
from lint.class_members import ClassInfo, collect_classes
from lint.rules.cpp_style.finding import Finding


BOOL_FLAG_EXEMPT = "NOLINT(sw-bool-flag)"


def find_declaration_order_problems(info: ClassInfo) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    first_function = None
    for kind, access, line, _ in info.items:
        if kind in ("ctor", "func") and first_function is None:
            first_function = line
        if kind == "var" and access == "public" and first_function is not None:
            problems.append((line, f"`{info.name}` 의 public 멤버 변수가 함수 뒤에 있다(public 변수는 맨 앞 — {first_function} 줄의 함수보다 먼저)"))
    first_hidden_variable = None
    for kind, access, line, _ in info.items:
        if kind == "var" and access != "public" and first_hidden_variable is None:
            first_hidden_variable = line
        elif kind in ("ctor", "func") and first_hidden_variable is not None:
            problems.append((line, f"`{info.name}` 의 함수가 private/protected 멤버 변수({first_hidden_variable} 줄) 뒤에 있다(멤버 변수는 맨 끝)"))
            break
    section = None
    kinds: set[str] = set()
    section_line = info.line
    for kind, access, line, _ in info.items + [("access", "", 0, "")]:
        if kind == "access":
            if section in ("private", "protected") and {"func", "var"} <= kinds:
                problems.append((section_line, f"`{info.name}` 의 {section} 구역에 함수와 멤버 변수가 섞였다(함수 구역 · 변수 구역을 따로 연다)"))
            section, kinds, section_line = access, set(), line
            continue
        if section is None:
            section = access
        kinds.add("func" if kind == "ctor" else kind)
    return problems


BOOL_MEMBER = re.compile(r"^\s*(?:mutable\s+)?(?:std::)?bool\s+(_b\w+)\s*(?:\{[^{};]*\}|=\s*[^;]+)?\s*;")
MEMBER_PREFIX = re.compile(r"^(?:(?:\[\[[^\]]*\]\]|[A-Z][A-Z0-9_]+\b(?:\s*\((?:[^()]|\([^()]*\))*\))?)\s*)*")


def _strip_member_prefix(statement: str) -> str:
    """칸 선언 앞의 속성 · 매크로(`PROPERTY( … )` · `SW_API` · `[[maybe_unused]]`)를 벗긴 한 줄 꼴. 매크로 인자의 `=` 가 선언의 초기식으로 읽히지 않게 한다."""
    return MEMBER_PREFIX.sub("", re.sub(r"\s+", " ", statement).strip())


def _has_constructor(info: ClassInfo) -> bool:
    """형식이 생성자를 선언했는가(소멸자는 세지 않는다). 없으면 칸의 기본값은 선언 자리의 초기화뿐이다."""
    return any(kind == "ctor" and "~" not in statement.split("(", 1)[0] for kind, _, _, statement in info.items)


def find_bool_flag_problems(info: ClassInfo, raw_lines: list[str]) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    if not _has_constructor(info):
        return problems   # 생성자가 없으면 비트필드에 기본값을 줄 자리가 없다(C++17) — `bool _bX{ false }` 가 맞다
    for kind, _, line, statement in info.items:
        if kind != "var":
            continue
        match = BOOL_MEMBER.match(" " + _strip_member_prefix(statement) + ";")
        if match is None:
            continue
        source_line = raw_lines[line - 1] if 0 < line <= len(raw_lines) else ""
        if BOOL_FLAG_EXEMPT in source_line:
            continue
        problems.append((line, f"`{info.name}::{match.group(1)}` 는 깃발 칸이다 — `uint8 {match.group(1)} : 1`(값은 SW_TRUE / SW_FALSE, 생성자에서). 주소를 써야 하면 그 줄에 `{BOOL_FLAG_EXEMPT}: <이유>`"))
    return problems


def find_bit_field_run_problems(info: ClassInfo, raw_lines: list[str], relative: str) -> list[tuple[int, str]]:
    """
    같은 접근 구역의 비트필드가 다른 칸으로 끊기면 묶음마다 바이트(와 다음 칸의 정렬)를 따로 먹는다. 사이에 전처리 갈래가 있으면 구성마다 칸이 달라 보지 않는다.
    테스트는 보지 않는다. 직렬화 · 리플렉션 표본이 끊긴 묶음을 일부러 만든다(`StateIOReflectedTestFlags` · `WideBitfieldTestSubject`).
    """
    problems: list[tuple[int, str]] = []
    if is_test_path(relative):
        return problems
    last_bit_line: dict[str, int] = {}
    broken_after: dict[str, int] = {}
    for kind, access, line, statement in info.items:
        if kind != "var" or re.search(r"\bstatic\b|\bconstexpr\b", statement):
            continue
        declaration = re.sub(r"\{.*|=.*", "", _strip_member_prefix(statement)).strip()
        is_bit = re.search(r":\s*\d+\s*$", declaration) is not None
        if is_bit:
            previous = last_bit_line.get(access)
            if previous is not None and access in broken_after:
                between = raw_lines[previous:line - 1]
                if not any(text.lstrip().startswith("#") for text in between):
                    problems.append((line, f"`{info.name}` 의 비트필드 묶음이 {broken_after[access]} 줄의 칸으로 끊겼다 — 같은 접근 구역의 비트필드는 붙여 둔다(생성자 초기화 목록도 같은 순서로)"))
            last_bit_line[access] = line
            broken_after.pop(access, None)
        elif access in last_bit_line:
            broken_after.setdefault(access, line)
    return problems


def _find_after_word(text: str, word: str, tail: re.Pattern[str], excluded_before: str = "") -> Iterator[re.Match[str]]:
    """
    @p text 에서 낱말 머리의 @p word(앞 글자가 낱말 글자도 @p excluded_before 도 아니다) 바로 뒤에 @p tail 이 맞는 자리마다 tail 의 매치를 앞에서부터 겹치지 않게 낸다.
    `re.finditer(r"\b" + re.escape(word) + 꼬리)` 와 같은 자리다. 이름마다 정규식을 지으면 파일당 6 번쯤 컴파일한다.
    """
    start = text.find(word)
    while start >= 0:
        before = text[start - 1] if start > 0 else ""
        match = None if before and (before.isalnum() or before == "_" or before in excluded_before) else tail.match(text, start + len(word))
        if match is not None:
            yield match
        start = text.find(word, match.end() if match is not None else start + 1)


BIT_WIDTH_TAIL = re.compile(r"\s*:\s*\d")
DEFAULT_VALUE_TAIL = re.compile(r"\s*(?:\{(.*)\}|=(.*))\s*$")
CALL_TAIL = re.compile(r"\s*\(")
CONSTANT_PART = re.compile(r"\b\d[\w.']*|\"[^\"\n]*\"|\b(?:\w+::)+\w+\b|\b(?:static_cast|reinterpret_cast)\s*<[^<>]*>|\b(?:true|false|nullptr|SW_TRUE|SW_FALSE)\b")
INIT_ENTRY = re.compile(r"\s*([\w:]+(?:<[^<>;{}]*>)?)\s*([{(])")


def _is_constant_expression(expression: str) -> bool:
    """초기식이 상수인가(숫자 · 문자열 · `A::kB` 같은 한정 이름 · true/false/nullptr, 빈 `{}` 도). 인자 · 칸 · 호출이 들면 아니다."""
    rest = CONSTANT_PART.sub(" ", expression)
    return re.search(r"[A-Za-z_(]", rest) is None


def _find_property_defaults(info: ClassInfo) -> dict[str, str | None]:
    """PROPERTY 칸 이름 → 선언 자리 기본값(괄호 속 글, 없으면 None). 비트필드는 C++17 에서 선언에 기본값을 둘 수 없어 뺀다.
    칸 없는 상태 선언(`STATE_ONLY_PROPERTY`)은 데이터가 아니라 생성자가 값을 준다."""
    fields: dict[str, str | None] = {}
    for kind, _, _, statement in info.items:
        if kind != "var" or re.match(r"\s*PROPERTY\b", statement) is None or STATE_ONLY_PROPERTY.match(statement):
            continue
        declaration = _strip_member_prefix(statement)
        name = public_field_name(declaration)
        if name is None or next(_find_after_word(declaration, name, BIT_WIDTH_TAIL), None):
            continue
        default = next(_find_after_word(declaration, name, DEFAULT_VALUE_TAIL), None)
        fields[name] = None if default is None else (default.group(1) if default.group(1) is not None else default.group(2))
    return fields


def _parse_init_list(code: str, colon: int) -> list[tuple[str, str, int]]:
    """생성자 초기화 목록(@p colon 의 `:` 뒤)의 (칸 이름, 초기식, 자리) 목록. 모양이 낯설면 거기서 멈춘다."""
    entries: list[tuple[str, str, int]] = []
    index = colon + 1
    while True:
        match = INIT_ENTRY.match(code, index)
        if match is None:
            return entries
        open_index = match.end() - 1
        close = match_brace(code, open_index) if match.group(2) == "{" else find_param_list_end(code, open_index + 1)
        entries.append((match.group(1), code[open_index + 1:close].strip(), match.start(1)))
        after = re.compile(r"\s*,").match(code, close + 1)
        if after is None:
            return entries
        index = after.end()


CtorConstant = tuple[int, str, str, str]   # 줄 · 클래스 · 칸 · 공백을 뺀 초기식
CTOR_COLON = re.compile(r"\s*(?:noexcept\s*)?:(?!:)")
QUALIFIED_CTOR = re.compile(r"\b(\w+)\s*::\s*\1\s*\(")
PROPERTY_CTOR_PENDING = "_propertyCtorPending"   # `.cpp` 의 생성자가 짝 헤더의 클래스를 채운다 — 판정은 `evaluate` 가 헤더 색인으로


def _find_ctor_constants(code: str, class_names: Iterable[str]) -> list[CtorConstant]:
    """생성자 초기화 목록이 칸에 상수를 넣는 자리. `.cpp` 의 `X::X(` 와 @p class_names(이 파일의 클래스)의 `X(` 를 본다."""
    list_open = [(match.group(1), match.end()) for match in QUALIFIED_CTOR.finditer(code)]
    for name in class_names:
        list_open += [(name, match.end()) for match in _find_after_word(code, name, CALL_TAIL, "~.>:")]
    result: list[CtorConstant] = []
    for name, open_end in list_open:
        colon = CTOR_COLON.match(code, find_param_list_end(code, open_end) + 1)
        if colon is None:
            continue
        for field, expression, position in _parse_init_list(code, colon.end() - 1):
            if field.startswith("_") and _is_constant_expression(expression):
                result.append((get_line_of(code, position), name, field, re.sub(r"\s+", "", expression)))
    return result


def find_property_ctor_problems(list_constant: Iterable[CtorConstant], classes: Mapping[str, Mapping[str, str | None]]) -> list[tuple[int, str]]:
    """
    PROPERTY 칸의 상수 기본값은 선언 자리에 둔다(CppStyle.md Constants "조절 값은 데이터다"). 생성자 초기화 목록이 PROPERTY 칸에 상수를 넣으면 짚는다.
    선언 기본값이 없는 칸과 선언 기본값을 되풀이하는 칸만 본다. 선언 기본값과 다른 상수는 생성자가 여럿일 때 그 생성자만의 값이다.
    @p classes 는 클래스 이름 → `_find_property_defaults` 결과.
    """
    problems: list[tuple[int, str]] = []
    for line, name, field, expression in list_constant:
        fields = classes.get(name, {})
        if field not in fields:
            continue
        declared = fields[field]
        if declared is not None and re.sub(r"\s+", "", declared) != expression:
            continue
        problems.append((line, f"`{name}::{field}` 는 PROPERTY 칸이다. 상수 기본값은 생성자 초기화 목록 대신 선언(`{field}{{ … }}`)에 둔다"
                               "(생성자는 비트필드와 인자로 계산한 값만, CppStyle.md Constants)"))
    return problems


def _find_property_defaults_by_class(code: str) -> dict[str, dict[str, str | None]]:
    """이 파일의 클래스 → PROPERTY 칸의 선언 기본값."""
    return {info.name: _find_property_defaults(info) for info in collect_classes(code) if info.name}


def inspect_property_ctor_constants(relative: str, code: str) -> tuple[list[tuple[int, str]], list[Finding]]:
    """(이 파일만으로 난 판정, 짝 헤더를 봐야 하는 `.cpp` 의 자리 — `evaluate` 가 판정한다)."""
    classes = _find_property_defaults_by_class(code)
    list_constant = _find_ctor_constants(code, classes)
    list_pending = [(line, f"{name}|{field}|{expression}", PROPERTY_CTOR_PENDING, "") for line, name, field, expression in list_constant
                    if name not in classes and relative.endswith(".cpp")]
    return find_property_ctor_problems(list_constant, classes), list_pending


def extract_header_property_defaults(relative: str, text: str) -> dict[str, dict[str, str | None]]:
    """헤더 색인(`index_cache`)의 사실 — 클래스 → PROPERTY 칸의 선언 기본값(칸이 있는 클래스만)."""
    return {name: fields for name, fields in _find_property_defaults_by_class(strip_code(text)).items() if fields}


def public_field_name(statement: str) -> str | None:
    """칸 문장(`vector<int32> _listX{};` · `uint8 _b<이름> : 1;` · `float32 _arr[4];`)의 이름입니다."""
    text = re.split(r"[={]", re.sub(r"\s+", " ", statement).strip(), maxsplit=1)[0]
    text = re.sub(r"\[[^\]]*\]", "", re.sub(r":\s*\d+\s*$", "", text)).strip()
    match = re.search(r"(\w+)$", text)
    return match.group(1) if match else None
