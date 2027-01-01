"""
Scripts/lint/rules/cpp_types.py

cpp-style 규칙의 형식 쪽 판정 — 멤버 모양, 형식 모양, 전방 선언. 규칙 클래스는 `cpp_statements.py` 의 `CppStyleRule` 이다.
"""

from __future__ import annotations

import bisect
import re
from typing import Callable, Iterable, Iterator, Mapping

from common.cpp_text import (CPP_IDENTIFIER, EXTERN_BLOCK_HEAD, STATE_ONLY_PROPERTY, find_param_list_end, get_line_of, iter_property_list_macros, match_body_open, match_brace, match_paren, strip_code,
                             strip_comments_and_strings)
from common.project_paths import SOURCE_ROOT, is_test_path
from lint.source_facts import MEMBER_ANNOTATION, ClassInfo, collect_classes, collect_free_functions, compute_closure, is_constructor_head
from lint.lint_rule import get_table_path


# ------------------------------------------------------------------------------
# cpp-style 의 inspect 가 내는 자리의 꼴과 예외 안내 — 규칙 모듈과 판정 모듈(`member_shapes` · `type_shapes` · `statement_shapes`)이 함께 쓴다.
# ------------------------------------------------------------------------------
RULE_ID = "cpp-style"
HINT = get_table_path(RULE_ID) + " 의 {} 에 까닭과 함께"   # 예외를 어디에 적는가
Finding = tuple[int, str, str, str]   # 줄 · 글 · 예외 칸 · 예외 열쇠(칸이 빈 것은 예외가 없는 판정)


# ------------------------------------------------------------------------------
# cpp-style 의 클래스 멤버 선언 판정 — 선언 순서(규칙 1) · 깃발 칸(2) · 끊긴 비트필드 묶음(6) · PROPERTY 칸의 상수 기본값 자리(20). 규칙 설명은 `cpp_statements.py` 머리에 있다.
# ------------------------------------------------------------------------------
BOOL_FLAG_EXEMPT = "NOLINT(sw-bool-flag)"


def find_declaration_order_problems(info: ClassInfo) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    first_function = None
    for category, access, line, _ in info.items:
        if category in ("ctor", "func") and first_function is None:
            first_function = line
        if category == "var" and access == "public" and first_function is not None:
            problems.append((line, f"`{info.name}` 의 public 멤버 변수가 함수 뒤에 있다(public 변수는 맨 앞 — {first_function} 줄의 함수보다 먼저)"))
    first_hidden_variable = None
    for category, access, line, _ in info.items:
        if category == "var" and access != "public" and first_hidden_variable is None:
            first_hidden_variable = line
        elif category in ("ctor", "func") and first_hidden_variable is not None:
            problems.append((line, f"`{info.name}` 의 함수가 private/protected 멤버 변수({first_hidden_variable} 줄) 뒤에 있다(멤버 변수는 맨 끝)"))
            break
    section = None
    categories: set[str] = set()
    section_line = info.line
    for category, access, line, _ in info.items + [("access", "", 0, "")]:
        if category == "access":
            if section in ("private", "protected") and {"func", "var"} <= categories:
                problems.append((section_line, f"`{info.name}` 의 {section} 구역에 함수와 멤버 변수가 섞였다(함수 구역 · 변수 구역을 따로 연다)"))
            section, categories, section_line = access, set(), line
            continue
        if section is None:
            section = access
        categories.add("func" if category == "ctor" else category)
    return problems


BOOL_MEMBER = re.compile(r"^\s*(?:mutable\s+)?(?:std::)?bool\s+(_b\w+)\s*(?:\{[^{};]*\}|=\s*[^;]+)?\s*;")
MEMBER_PREFIX = re.compile(r"^(?:(?:\[\[[^\]]*\]\]|[A-Z][A-Z0-9_]+\b(?:\s*\((?:[^()]|\([^()]*\))*\))?)\s*)*")


def _strip_member_macros(statement: str) -> str:
    """
    칸 선언의 속성 · 매크로를 벗긴 한 줄 꼴 — 앞의 것(`PROPERTY( … )` · `SW_API` · `[[maybe_unused]]`)과 이름 뒤의 것(`SW_GUARDED_BY( … )`).
    매크로 인자의 `=` 가 선언의 초기식으로 읽히지 않게 하고, 이름 뒤 매크로가 있는 칸도 판정이 보게 한다. 초기식 안의 `SW_…( … )` 는 값이라 둔다.
    """
    text = MEMBER_PREFIX.sub("", re.sub(r"\s+", " ", statement).strip())
    head = re.split(r"[={]", text, maxsplit=1)[0]
    return MEMBER_ANNOTATION.sub("", head) + text[len(head):]


def _has_constructor(info: ClassInfo) -> bool:
    """형식이 생성자를 선언했는가(소멸자는 세지 않는다). 없으면 칸의 기본값은 선언 자리의 초기화뿐이다."""
    return any(category == "ctor" and "~" not in statement.split("(", 1)[0] for category, _, _, statement in info.items)


def find_bool_flag_problems(info: ClassInfo, raw_lines: list[str]) -> list[tuple[int, str]]:
    problems: list[tuple[int, str]] = []
    if not _has_constructor(info):
        return problems   # 생성자가 없으면 비트필드에 기본값을 줄 자리가 없다(C++17) — `bool _bX{ false }` 가 맞다
    for category, _, line, statement in info.items:
        if category != "var":
            continue
        match = BOOL_MEMBER.match(" " + _strip_member_macros(statement) + ";")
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
    접근 구역을 건넌 묶음은 보지 않는다. 앞 구역이 바이트를 꽉 채웠으면 이어 붙여도 줄지 않아 오탐이 난다(`GenericWindow` 의 8 비트 + 3 비트).
    테스트는 보지 않는다. 직렬화 · 리플렉션 표본이 끊긴 묶음을 일부러 만든다(`StateIOReflectedTestFlags` · `WideBitfieldTestSubject`).
    """
    problems: list[tuple[int, str]] = []
    if is_test_path(relative):
        return problems
    last_bit_line: dict[str, int] = {}
    broken_after: dict[str, int] = {}
    for category, access, line, statement in info.items:
        if category != "var" or re.search(r"\bstatic\b|\bconstexpr\b", statement):
            continue
        declaration = re.sub(r"\{.*|=.*", "", _strip_member_macros(statement)).strip()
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
    for category, _, _, statement in info.items:
        if category != "var" or re.match(r"\s*PROPERTY\b", statement) is None or STATE_ONLY_PROPERTY.match(statement):
            continue
        declaration = _strip_member_macros(statement)
        name = _public_field_name(declaration)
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


PAREN_INIT_SECTION = "_parenInit"


def find_paren_init_problems(code: str, class_names: Iterable[str], relative: str) -> list[Finding]:
    """생성자 초기화 목록이 칸(`_x`)을 소괄호로 초기화한 자리(규칙 35). 반복자 쌍(`x.begin()` 에서 시작)은 소괄호가 맞아 뺀다."""
    list_open = [match.end() for match in QUALIFIED_CTOR.finditer(code)]
    for name in set(class_names):
        list_open += [match.end() for match in _find_after_word(code, name, CALL_TAIL, "~.>:")]
    positions: dict[int, str] = {}
    for open_end in list_open:
        colon = CTOR_COLON.match(code, find_param_list_end(code, open_end) + 1)
        if colon is None:
            continue
        for field, expression, position in _parse_init_list(code, colon.end() - 1):
            is_paren = code[position + len(field):].lstrip().startswith("(")
            if field.startswith("_") and is_paren and "begin(" not in expression:
                positions[position] = field
    hint = f"반복자 쌍만 소괄호다(CppStyle.md Constructors and fields). 소괄호가 있어야 뜻이 맞으면 {HINT.format(PAREN_INIT_SECTION)} `경로|칸` 으로 적는다"
    return [(get_line_of(code, position), f"`{field}( … )` 는 중괄호로 초기화한다 — {hint}", PAREN_INIT_SECTION, f"{relative}|{field}")
            for position, field in sorted(positions.items())]


ENUM_SECTION = "_unmarkedEnum"
ENUM_HEAD = re.compile(r"\benum\b(?:\s+(?:class|struct)\b)?\s+(?P<name>\w+)\s*(?::\s*[\w:]+(?:\s+\w+)?)?\s*$")
ENUM_MARKER = re.compile(r"\bENUM\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)$")
# 열거를 담아도 반사할 수 있는 여는 중괄호의 머리 — 이름공간 · 형식. 함수 본문 · 블록 안의 열거는 반사하지 못한다
REFLECT_SCOPE = re.compile(r"(?:\bnamespace\b[^()]*|\b(?:class|struct|union)\b(?:\s+alignas\s*\([^)]*\))?(?:\s+[\w:]+)+(?:\s*<[^;()]*>)?(?:\s*:(?!:)[^;]*)?)$")
# 반사 단계가 볼 수 없는 자리 — Core · ReflectionParser 는 반사를 쓰지 않고, 몸통 헤더는 제 열거를 반사할 수 없고, RHI 백엔드는 반사 단계가 없다.
NOT_REFLECTED = re.compile(r"Source/(?:Core/|Programs/|Foundation/Reflection/|Engine/Rendering/Graphics/RHI/[^/]+/)")


def _find_conditional_lines(code_with_macros: str) -> set[int]:
    """`#if` 아래의 줄 번호."""
    depth = 0
    lines: set[int] = set()
    for number, line in enumerate(code_with_macros.split("\n"), 1):
        directive = line.lstrip()
        if directive.startswith("#"):
            directive = directive[1:].lstrip()
            depth += 1 if directive.startswith("if") else -1 if directive.startswith("endif") else 0
        elif depth > 0:
            lines.add(number)
    return lines


def find_unmarked_enum_problems(code: str, code_with_macros: str, relative: str) -> list[Finding]:
    """`ENUM()` 없는 열거 정의(규칙 38). 클래스 템플릿 · 함수 안 · `#if` 아래 · 이름 없는 열거는 파서가 받지 않거나 값 집합이 아니라 뺀다."""
    if "enum" not in code or not relative.startswith(SOURCE_ROOT) or NOT_REFLECTED.match(relative):
        return []
    found: list[tuple[int, str]] = []
    stack: list[bool] = []   # 겹친 범위마다 반사할 수 있는가
    start = 0
    for match in re.finditer(r"[;{}]", code):
        if match.group() == "{":
            head = code[start:match.start()].rstrip()
            enum = ENUM_HEAD.search(head)
            if enum and all(stack):
                position = start + enum.start()
                if ENUM_MARKER.search(code[max(0, position - 400):position].rstrip()) is None:
                    found.append((get_line_of(code, position), enum.group("name")))
            stack.append(REFLECT_SCOPE.search(head) is not None and "template" not in head)
        elif match.group() == "}" and stack:
            stack.pop()
        start = match.end()
    if not found:
        return []
    conditional = _find_conditional_lines(code_with_macros)
    hint = f"반사하지 않는 까닭이 있으면(불투명 id · 반사 단계 없는 타깃) {HINT.format(ENUM_SECTION)} `경로|이름` 으로 적는다"
    return [(line, f"`{name}` 에 `ENUM()` 이 없다(CppStyle.md Reflection) — {hint}", ENUM_SECTION, f"{relative}|{name}") for line, name in found if line not in conditional]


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


def _find_property_defaults_by_class(text: str) -> dict[str, dict[str, str | None]]:
    """이 파일의 클래스 → PROPERTY 칸의 선언 기본값. @p text 는 지우지 않은 글이다 — 목록 매크로가 낸 칸은 `#define` 을 읽어 편 뒤에 센다."""
    if "#define" in text and "PROPERTY" in text:
        for start, end, rows in reversed(list(iter_property_list_macros(text, strip_comments_and_strings(text), 0, len(text)))):
            text = text[:start] + rows + text[end:]
    return {info.name: _find_property_defaults(info) for info in collect_classes(strip_code(text)) if info.name}


def inspect_property_ctor_constants(relative: str, code: str, text: str) -> tuple[list[tuple[int, str]], list[Finding]]:
    """(이 파일만으로 난 판정, 짝 헤더를 봐야 하는 `.cpp` 의 자리 — `evaluate` 가 판정한다). @p code 는 @p text 의 주석 · 글 · 전처리 줄을 지운 글이다."""
    classes = _find_property_defaults_by_class(text)
    list_constant = _find_ctor_constants(code, classes)
    list_pending = [(line, f"{name}|{field}|{expression}", PROPERTY_CTOR_PENDING, "") for line, name, field, expression in list_constant
                    if name not in classes and relative.endswith(".cpp")]
    return find_property_ctor_problems(list_constant, classes), list_pending


def extract_header_property_defaults(relative: str, text: str) -> dict[str, dict[str, str | None]]:
    """헤더 색인(`repo_index`)의 사실 — 클래스 → PROPERTY 칸의 선언 기본값(칸이 있는 클래스만)."""
    return {name: fields for name, fields in _find_property_defaults_by_class(text).items() if fields}


def _public_field_name(statement: str) -> str | None:
    """칸 문장(`vector<int32> _listX{};` · `uint8 _b<이름> : 1;` · `float32 _arr[4];`)의 이름입니다."""
    text = re.split(r"[={]", _strip_member_macros(statement), maxsplit=1)[0]
    text = re.sub(r"\[[^\]]*\]", "", re.sub(r":\s*\d+\s*$", "", text)).strip()
    match = re.search(r"(\w+)$", text)
    return match.group(1) if match else None


# ------------------------------------------------------------------------------
# cpp-style 의 타입 하나를 보는 판정 — 주인 우선(규칙 4) · 기반 하나(9) · 상태와 논리는 한 타입(10) · 패스키 바탕(13) · 순수 인터페이스의 내보내기 매크로(30) · std 에 없는 컨테이너 멤버(31). 규칙 설명은 `cpp_statements.py` 머리에 있다.
# ------------------------------------------------------------------------------
STATIC_TYPE_CTOR_PREFIX = re.compile(r"(?:explicit\s+|constexpr\s+)*~?")
TYPE_OPEN = re.compile(r"(?<![\w<,])(class|struct)\s+(?:SW_\w+\s+)?(\w+)\s*(?:final\s*)?(?::(?!:)[^{;]*)?\{")


def _flatten_body(body: str) -> str:
    """중첩 중괄호 안(함수 본문 · 중첩 타입)을 지운 몸통 — 깊이 0 문장만 남는다."""
    out = []
    depth = 0
    for char in body:
        if char == "{":
            depth += 1
            if depth == 1:
                out.append("{")
            continue
        if char == "}":
            depth -= 1
            if depth == 0:
                out.append("};")
            continue
        if depth == 0:
            out.append(char)
    return "".join(out)


def _collect_static_only_types(code: str) -> tuple[dict[str, tuple[int, list[str]]], set[str]]:
    """헤더의 타입 중 static 함수만 든 것(칸 · 인스턴스 함수 없음) → (줄, static 서명 목록)과, 주인이 될 수 있는 같은 헤더의 타입 이름(열거 · 템플릿 · I 인터페이스 제외)."""
    enums = set(re.findall(r"\benum\s+(?:class|struct)?\s*(?:SW_\w+\s+)?(\w+)", code))
    owners: set[str] = set()
    static_only: dict[str, tuple[int, list[str]]] = {}
    for match in TYPE_OPEN.finditer(code):
        name = match.group(2)
        is_template = re.search(r"template\s*<[^;{}]*>\s*$", code[max(0, match.start() - 200):match.start()]) is not None
        if not is_template and name not in enums and re.match(r"I[A-Z]", name) is None:
            owners.add(name)
        open_index = match.end() - 1
        statements = [re.sub(r"\s+", " ", text).strip() for text in _flatten_body(code[open_index + 1:match_brace(code, open_index)]).split(";")]
        statics: list[str] = []
        is_static_only = True
        for statement in statements:
            text = re.sub(r"^(?:(?:public|private|protected)\s*:\s*)+", "", statement)
            text = re.sub(r"^(?:\[\[[^\]]*\]\]\s*|[A-Z][A-Z0-9_]+(?:\s*\([^()]*\))?\s+)*", "", text)
            if not text or text.startswith(("{", "}", "using ", "typedef ", "friend ", "static_assert", "enum ", "template<", "template <")) and "(" not in text:
                continue
            if re.match(r"(?:template\s*<[^>]*>\s*)?(?:\[\[[^\]]*\]\]\s*)?(?:inline\s+|constexpr\s+)*static\b", text):
                if "(" in text and re.search(r"=\s*[^=]", text.split("(")[0]) is None:
                    statics.append(text)
                continue
            if text.startswith(("constexpr", "inline constexpr", "struct ", "class ", "union ")):
                continue
            if is_constructor_head(text, name, STATIC_TYPE_CTOR_PREFIX) or "= delete" in text or re.match(r"[A-Z][A-Z0-9_]+\s*\(", text):
                continue
            is_static_only = False
            break
        if is_static_only and statics:
            static_only[name] = (get_line_of(code, match.start()), statics)
    return static_only, owners


def find_static_owner_problems(code: str, relative: str) -> list[Finding]:
    """
    주인 우선(`docs/agents/CppStyle.md Helpers`): 헤더의 static 함수만 든 타입이 같은 헤더의 타입 하나를 함수 서명 절반 이상에서 받으면 그 함수들은 그 타입의 (static) 멤버다.
    이름(`XUtil` · `XScanner` · `XRules` …)은 보지 않는다 — 2026-11-08 `MarkupTagScanner`(데이터 `MarkupToken` 옆)처럼 Util 이 아닌 이름으로 같은 모양이 남았다.
    형식으로는 막을 수 없다(어느 함수가 어느 타입의 일인지는 C++ 이 모른다). 여러 타입에 걸친 알고리즘 · 등록 목록처럼 주인이 정말 없는 것은
    `Scripts/lint/tables/CppStyle.json` 의 _staticOwner 에 까닭과 함께 적는다.
    """
    if not relative.endswith(".h"):
        return []
    static_only, owners = _collect_static_only_types(code)
    problems = []
    for name, (line, statics) in static_only.items():
        counts: dict[str, int] = {}
        for signature in statics:
            for owner in sorted(set(re.findall(r"\b([A-Z]\w*)\b", signature)) & owners - {name}):
                counts[owner] = counts.get(owner, 0) + 1
        if not counts:
            continue
        owner, count = max(sorted(counts.items()), key=lambda item: item[1])   # 같은 수면 이름 순 첫 것 — 집합 순서(해시)로 메시지가 실행마다 바뀌었다
        if count * 2 >= len(statics):
            problems.append((line, f"`{name}` 는 static 함수만 들고 그 함수 대부분({count}/{len(statics)})이 같은 헤더의 `{owner}` 를 다룬다 — `{owner}` 의 (static) 멤버로 합친다"
                                   f"(CppStyle.md Helpers 주인 우선). 주인이 정말 없으면 {HINT.format('_staticOwner')} 적는다", "_staticOwner", f"{relative}|{name}"))
    return problems


def find_multiple_base_problems(info: ClassInfo, relative: str) -> list[Finding]:
    """기반이 둘 이상인 클래스를 찾는다 — 서브시스템 · 구현은 창구를 멤버로 들어 건다(`exposeMember` · `SW_MODULE_PROVIDER`)."""
    counted = info.bases
    if len(counted) < 2:
        return []
    return [(info.line, f"`{info.name}` 의 기반이 {len(counted)} 개다({', '.join(counted)}) — 기반은 하나다. 창구 인터페이스는 구현을 멤버로 들어 건다"
                        f"(`SubsystemCollection::exposeMember` · `SW_MODULE_PROVIDER`). 불가피하면 {HINT.format('_multipleBase')} 적는다", "_multipleBase", f"{relative}|{info.name}")]


PASS_KEY_BASE = "PassKey"
PASS_KEY_NAME = re.compile(r"(?:Key|Token|Fence)$")


def _is_pass_key_shape(info: ClassInfo) -> bool:
    """
    빈 열쇠 꼴인가: 칸이 없고, 삭제한 연산 말고 함수가 없고, 인자 없는 생성자가 비공개 · protected 이며, friend 가 있거나 이름이 …Key · …Token · …Fence 다.
    값을 담은 증표(`RHICheckedBufferWrite` · `AutomationWatchQuery` — 복사가 계약이다)는 칸이 있어 여기서 빠진다.
    """
    if info.name == PASS_KEY_BASE or any(category == "var" for category, _, _, _ in info.items):
        return False
    if any(category == "func" and "= delete" not in re.sub(r"\s+", " ", statement) for category, _, _, statement in info.items):
        return False
    hidden_ctor = any(category == "ctor" and access != "public" and re.search(re.escape(info.name) + r"\s*\(\s*\)", statement)
                      for category, access, _, statement in info.items)
    return hidden_ctor and (info.has_friend or PASS_KEY_NAME.search(info.name) is not None)


def find_pass_key_base_problems(info: ClassInfo, relative: str) -> list[Finding]:
    """
    패스키는 `PassKey`(`Core/Base/PassKey.h`)를 물려받는다 — 바탕이 복사 · 이동 · 대입을 막아 받은 쪽이 열쇠를 멤버 · 람다 캡처에 들고 나가지 못한다.
    새 열쇠가 바탕을 빠뜨리는 것은 형식으로 막을 수 없다(어느 빈 형식이 열쇠인지 C++ 이 모른다).
    """
    if not _is_pass_key_shape(info) or any(re.sub(r"^(?:sw::)+", "", base) == PASS_KEY_BASE for base in info.bases):
        return []
    return [(info.line, f"`{info.name}` 는 패스키 꼴(비공개 인자 없는 생성자 · 빈 형식)인데 `PassKey` 를 물려받지 않는다 — `: public PassKey` 로 복사 · 보관을 막고"
                        f" 함수는 `const {info.name}&` 로 받는다. 열쇠가 아니면 {HINT.format('_passKey')} 적는다", "_passKey", f"{relative}|{info.name}")]


PURE_DECLARATION = re.compile(r"=\s*(?:0|default|delete)\s*$")
PURE_VIRTUAL = re.compile(r"=\s*0\s*$")
STATIC_MEMBER = re.compile(r"(?:\[\[[^\]]*\]\]\s*)*(?:template\s*<.*>\s*)?(?:(?:inline|constexpr)\s+)*static\b(?!_assert)", re.S)
BARE_MACRO = re.compile(r"[A-Z][A-Z0-9_]+\s*\(.*\)$", re.S)


def _is_pure_interface(info: ClassInfo) -> bool:
    """
    @p info 의 함수가 모두 순수 가상 · `= default` · `= delete` 이고 순수 가상이 하나 이상인가. 클래스 안 본문 · 본문 없는 선언 · inline · constexpr 아닌 static 멤버 ·
    무엇을 선언하는지 모르는 매크로 한 줄(`REFLECT_BODY()` · `SW_SUBSYSTEM_SLOT`)이 있으면 아니다.
    클래스 안 본문은 다른 DLL 에서 inline 으로 지으면 그 본문이 부르는 것도 내보내져 있어야 해, 빌드 없이는 매크로를 떼도 되는지 모른다.
    """
    list_function = [(line, statement.strip()) for category, _, line, statement in info.items if category in ("ctor", "func")]
    if any(line in info.body_lines or PURE_DECLARATION.search(statement) is None for line, statement in list_function):
        return False
    for line, statement in info.static_statements:
        text = re.sub(r"\s+", " ", statement).strip()
        if line in info.body_lines or BARE_MACRO.match(text) or (STATIC_MEMBER.match(text) and re.search(r"\bconstexpr\b", text) is None):
            return False
    return any(PURE_VIRTUAL.search(statement) for _, statement in list_function)


def find_pure_interface_export_problems(info: ClassInfo) -> list[tuple[int, str]]:
    """
    규칙 30: 순수 인터페이스에 내보내기 매크로를 붙이지 않는다. dllimport 쪽은 inline 소멸자 · vtable 을 가져오기 심볼로 찾는데, 내보내는 DLL 의 어느 TU 도
    그 헤더를 include 하지 않으면 그 심볼이 없어 Debug(인라인 없음)에서 링크가 진다(6dc328a348 의 IServerService · IAutomationStepContext).
    """
    if info.export_macro == "" or not _is_pure_interface(info):
        return []
    return [(info.line, f"`{info.name}` 은 순수 인터페이스다(순수 가상 · `= default` · `= delete` 만) — `{info.export_macro}` 를 뗀다. 내보내면 그 헤더를 include 하지 않는 "
                        f"DLL 에서 inline 소멸자 · vtable 의 가져오기 심볼이 비어 Debug 링크가 진다(CppStyle.md DLL 내보내기 매크로)")]


FIELD_MUTATION = (r"\s*(?:\.|->)\s*(?:{fields})\b\s*(?:\[[^\]]*\]\s*)*(?:[-+*/%|&^]?=(?!=)|\+\+|--|"
                  r"\.\s*(?:push_back|emplace_back|pop_back|clear|erase|insert|emplace|resize|reserve|append|assign|reset|swap)\s*\()")


def _find_state_mutators(code: str) -> dict[str, tuple[int, str, int]]:
    """
    `.cpp` 의 상태 타입(공개 칸이 있고 이름이 `…Internal` 이 아닌 것) → (줄, 그 공개 칸을 바꾸는 `…Internal` 타입, 바꾸는 static 함수 수).
    `const` 로 받거나 `outX` 로 받는 함수(한 번 채워 돌려주는 기록 — 파서 · 팩토리)는 세지 않는다.
    """
    states: dict[str, tuple[int, set[str]]] = {}
    for info in collect_classes(code):
        fields = {_public_field_name(statement) for category, access, _, statement in info.items if category == "var" and access == "public"} - {None}
        if info.name and not info.name.endswith("Internal") and fields:
            states[info.name] = (info.line, fields)
    if not states:
        return {}
    state_pattern = re.compile(r"(?<![\w:])(" + "|".join(map(re.escape, states)) + r")\s*[&*]\s*(\w+)\s*(?=[,)=])")
    functions_by_pair: dict[tuple[str, str], set[int]] = {}
    for match in TYPE_OPEN.finditer(code):
        helper = match.group(2)
        if not helper.endswith("Internal"):
            continue
        open_index = match.end() - 1
        body = code[open_index:match_brace(code, open_index)]
        for param in state_pattern.finditer(body):
            state, name = param.group(1), param.group(2)
            if re.search(r"\bconst\s*$", body[:param.start()]) or re.match(r"out[A-Z]", name):
                continue
            opening = match_body_open(body, param.end())
            if opening is None:
                continue
            function_body = body[opening.end() - 1:match_brace(body, opening.end() - 1)]
            if re.search(r"(?<![\w.>])" + re.escape(name) + FIELD_MUTATION.format(fields="|".join(map(re.escape, states[state][1]))), function_body):
                functions_by_pair.setdefault((state, helper), set()).add(open_index + opening.end())
    result: dict[str, tuple[int, str, int]] = {}
    for (state, helper), functions in functions_by_pair.items():
        if state not in result or len(functions) > result[state][2]:
            result[state] = (states[state][0], helper, len(functions))
    return result


def find_state_mutator_problems(code: str, relative: str, minimum: int) -> list[Finding]:
    """
    상태와 그것을 바꾸는 논리는 한 타입(`docs/agents/CppStyle.md Helpers` 주인 우선): `.cpp` 의 상태 구조체 공개 칸을 따로 선 `…Internal` 의 static 함수 여럿이
    차례로 바꾸면, 상태를 비공개 칸 + 그 함수들을 멤버로 든 클래스로 합친다(`TerrainBrushToolState`). 규칙 4 는 헤더만 보아 이 모양이 `.cpp` 에 남았다(2026-11-09).
    형식으로는 막을 수 없다(어느 함수가 어느 상태의 일인지 C++ 이 모른다). 문턱(`_stateMutatorMinFunctions` → @p minimum)과 예외(`_stateMutator`, `경로|타입` → 까닭)는 데이터다.
    """
    if not relative.endswith(".cpp"):
        return []
    problems = []
    for state, (line, helper, count) in _find_state_mutators(code).items():
        if count >= minimum:
            problems.append((line, f"`{state}` 의 공개 칸을 `{helper}` 의 static 함수 {count} 개가 바꾼다 — 상태와 그것을 바꾸는 논리는 한 타입이다: 칸을 비공개로, 그 함수들을 `{state}` 의 멤버로"
                                   f"(CppStyle.md Helpers). 불가피하면 {HINT.format('_stateMutator')} 적는다", "_stateMutator", f"{relative}|{state}"))
    return problems


#: std 로 바꿔 끼우는 컨테이너의 자체 구현 클래스(파일 이름 → 클래스). 기반 몸통의 공개 멤버도 그대로 컨테이너의 API 다.
STD_CONTAINER_CLASSES = {"array.h": {"array"}, "deque.h": {"deque"}, "string.h": {"basic_string"}, "vector.h": {"vector"}, "map.h": {"map"}, "set.h": {"set"},
                         "unordered_map.h": {"unordered_map"}, "unordered_set.h": {"unordered_set"}, "SortedContainerBase.h": {"SortedContainerBase"},
                         "DenseHashTable.h": {"DenseHashTable"}}
#: C++17 std 컨테이너 · basic_string 의 멤버 함수 이름.
STD_MEMBER_NAMES = frozenset("""
    append assign at back begin bucket bucket_count bucket_size c_str capacity cbegin cend clear compare copy count crbegin crend data emplace emplace_back emplace_front
    emplace_hint empty end equal_range erase extract fill find find_first_not_of find_first_of find_last_not_of find_last_of front get_allocator hash_function insert
    insert_or_assign key_comp key_eq length load_factor lower_bound max_bucket_count max_load_factor max_size merge pop_back pop_front push_back push_front rbegin rehash
    rend replace reserve resize rfind shrink_to_fit size substr swap try_emplace upper_bound value_comp
    """.split())


#: 다른 std 컨테이너에는 있어도 그 컨테이너의 std 짝에는 없는 이름(클래스 → 이름).
STD_ABSENT_MEMBERS = {"SortedContainerBase": {"capacity", "reserve", "shrink_to_fit"}, "map": {"capacity", "reserve", "shrink_to_fit"},
                      "set": {"capacity", "reserve", "shrink_to_fit"}, "DenseHashTable": {"capacity", "shrink_to_fit"},
                      "unordered_map": {"capacity", "shrink_to_fit"}, "unordered_set": {"capacity", "shrink_to_fit"}}


def find_std_member_problems(code: str, relative: str) -> list[Finding]:
    """
    규칙 31: std 로 바꿔 끼우는 컨테이너는 std 에 없는 공개 멤버 함수를 두지 않는다(`ContainerUtil` · `VectorUtil` 에 둔다). 두면 그것을 부른 코드는
    `SW_ENABLE_STL_CONTAINER` 구성에서만 컴파일되지 않는데 그 구성은 검증에서 짓지 않는다.
    """
    folder, _, name = relative.rpartition("/")
    class_names = STD_CONTAINER_CLASSES.get(name) if folder == "Source/Core/Container" else None
    if class_names is None:
        return []
    problems = []
    for info in collect_classes(code):
        if info.name not in class_names:
            continue
        for category, access, line, statement in info.items:
            match = re.search(r"(\w+)\s*\(", statement) if category == "func" and access == "public" else None
            member = match.group(1) if match else ""
            # 연산자 · 매크로 · static_assert 류는 이름 대조 대상이 아니다
            if not member or "operator" in statement or member.isupper() or member.startswith(("SW_", "static_", "noexcept", "decltype")):
                continue
            if member not in STD_MEMBER_NAMES or member in STD_ABSENT_MEMBERS.get(info.name, ()):
                problems.append((line, f"`{info.name}::{member}` 는 std 에 없는 공개 멤버다 — `ContainerUtil` · `VectorUtil` 로 옮긴다(CppStyle.md Core/Container). "
                                       f"불가피하면 {HINT.format('_stdMember')} 적는다", "_stdMember", f"{relative}|{member}"))
    return problems


FREE_FUNCTION = "_freeFunction"
STD_LOOKUP_NAMES = frozenset({"to_string", "swap", "begin", "end"})   # std 와 바꿔 끼우는 이름 — 부르는 쪽이 한정 없이 불러 인자의 이름공간에서 찾는다
EXTERN_BLOCK_OPEN = re.compile(r'\bextern\s*"[^"\n]*"\s*\{')


def find_free_function_problems(code: str, relative: str) -> list[Finding]:
    """규칙 33: 헤더의 이름공간 범위에 놓인 자유 함수. 연산자 · 바깥 정의는 `collect_functions` 가 내지 않는다."""
    if not relative.endswith((".h", ".inl")):
        return []
    # 링크 지정 블록(`extern "C" {`)의 함수는 모듈이 이름으로 찾는 C ABI 진입점이라 형식의 멤버가 될 수 없다.
    list_block = [(get_line_of(code, match.start()), get_line_of(code, match_brace(code, match.end() - 1))) for match in EXTERN_BLOCK_OPEN.finditer(code)]
    return [(function.line, f"헤더의 자유 함수 `{function.name}` — 이미 있는 주인 형식의 static 멤버로 옮긴다(CppStyle.md Helpers). "
                            f"연산자 · std 와 바꿔 끼우는 이름 · 셰이더와 같이 읽는 이름 · `formatstring` 만 남는다. 그런 자리면 {HINT.format(FREE_FUNCTION)} 적는다", FREE_FUNCTION, f"{relative}|{function.name}")
            for function in collect_free_functions(code)
            if function.name not in STD_LOOKUP_NAMES and not any(first <= function.line <= last for first, last in list_block)]


# ------------------------------------------------------------------------------
# 전방 선언으로 충분한 헤더 include 판정(cpp-style 규칙 28, `docs/agents/CppStyle.md` "Includes and layers"). 헤더 H 가 `#include "P"` 를 하는데
# P 가 주는 이름을 포인터 · 참조 · 함수 선언의 인자 · 반환으로만 쓰면 그 include 는 `class X;` 로 바꿀 수 있다.
#
# 거짓 후보가 커밋을 막지 않게 보수적으로 판정한다. 하나라도 걸리면 후보에서 뺀다.
# - P 가 주는 이름 가운데 클래스 정의(이름공간 자리, 템플릿 아님)가 아닌 것(매크로 · 열거 · 별칭 · 함수 · 변수 · 템플릿 · 안쪽 형식 · 앞 선언만 한 이름)을 H 가 쓴다.
# - 클래스 이름을 인라인 본문 · 템플릿 인자 · `X::` · 값 멤버 · 기본 인자 · 매크로 인자 · 리플렉션 매크로가 붙은 선언에서 쓴다.
# - 그 형식으로 선언한 멤버 · 변수가 인라인 본문에 나온다(`(void)x` 만 뺀다). 매개변수는 그 함수 본문만 본다. 공변 반환(`override`)도 완전한 형식이 필요하다.
# - H 가 `.x` · `->x` 로 부르는 이름이 그 클래스 몸통에 있다(다른 헤더의 함수가 돌려준 참조로 멤버를 부르는 꼴).
# - P 가 거쳐서 끌어오는 헤더의 이름을 H 가 쓰는데 H 의 다른 include 로는 닿지 않는다(전이 include 에 기댄다). pch 는 세지 않는다.
#
# 뽑기(`collect_provided_names` · `collect_header_uses`)는 파일 하나의 글만 보고 JSON 으로 쓸 수 있는 사실을 낸다. 주는 이름은 `repo_index` 요약에 둔다.
# 판정(`_find_forward_declared_names` · `find_candidates`)은 그 사실과 include 그래프로 낸다.
# ------------------------------------------------------------------------------
MACRO_NAME = re.compile(r"^[A-Z][A-Z0-9_]*$")
DEFINE_LINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)((?:[^\n]*\\\n)*[^\n]*)", re.M)
TYPE_HEAD = re.compile(r"(?<![\w<,(])(class|struct|union|enum)\b([^(){};=]*)$")
ATTRIBUTE = re.compile(r"\[\[[^\]]*\]\]|\balignas\s*\([^()]*\)")
REFLECTION_MACRO = re.compile(r"\b(?:PROPERTY|FUNCTION|EVENT|REFLECT\w*|ENUMERATOR)\s*\(")
TEMPLATE_HEAD = re.compile(r"\btemplate\s*<")
VOID_CAST = r"\(\s*void\s*\)\s*{}\b"
SEMICOLON_NEXT = re.compile(r"\s*;")
OWN_FORWARD = re.compile(r"(?<!\bfriend )\b(?:class|struct|union)\s+(\w+)\s*;")   # friend 선언은 이름공간 찾기에 이름을 내지 않는다
MACRO_CALL_END = re.compile(r"\b[A-Z][A-Z0-9_]*\s*$")
POINTER_TAIL = re.compile(r"\s*(?:const\s*)?(?:\*|&&?)(?:\s*(?:const\b|\*|&))*\s*(\w*)\s*(.?)")
NULL_DEFAULT = re.compile(r"=\s*nullptr\b")
VALUE_TAIL = re.compile(r"\s*(\w+)?\s*([(,)])")
CLASS_LIKE = re.compile(r"[A-Z](?![A-Z0-9_]*\b)\w*")   # 클래스 이름 꼴(파스칼). 대문자 매크로는 아니다
DECLARATION_TAIL = re.compile(r"\s*(?:const\b|noexcept\b|override\b|final\b|&&?|\s)*(?:=\s*(?:0|default|delete)\s*)?;")
KEYWORDS = frozenset("""alignas alignof and asm auto bool break case catch char char16_t char32_t class const constexpr const_cast continue decltype default
    delete do double dynamic_cast else enum explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not
    nullptr operator or private protected public register reinterpret_cast return short signed sizeof static static_assert static_cast struct switch
    template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while override final""".split())


class BraceMap:
    """중괄호 몸통의 종류 — `code`(함수 · 람다 · 초기값), 형식(`class` · `struct` · `union` · `enum`), `namespace`. 코드 몸통 안은 모두 코드다."""

    def __init__(self, code: str) -> None:
        self.code_spans: list[tuple[int, int]] = []                        # 가장 바깥 코드 몸통
        self.type_spans: list[tuple[int, int, str, str, bool, int]] = []   # (열림, 닫힘, 낱말, 이름, 템플릿인가, 감싼 형식 수)
        self.namespace_spans: list[tuple[int, int, str]] = []
        stack: list[tuple[int, str, str, str, bool]] = []
        boundary = 0
        for match in re.finditer(r"[{};]", code):
            index = match.start()
            char = match.group()
            if char == "{":
                if stack and stack[-1][1] == "code":
                    stack.append((index, "code", "", "", False))
                else:
                    stack.append((index, *self.classify(code[boundary:index])))
            elif char == "}" and stack:
                open_index, category, keyword, name, is_template = stack.pop()
                if category == "code" and all(entry[1] != "code" for entry in stack):
                    self.code_spans.append((open_index, index))
                elif category == "type":
                    self.type_spans.append((open_index, index, keyword, name, is_template, sum(entry[1] == "type" for entry in stack)))
                elif category == "namespace":
                    self.namespace_spans.append((open_index, index, name))
            boundary = index + 1
        self.code_spans.sort()
        self._code_starts = [start for start, _ in self.code_spans]

    @staticmethod
    def classify(head: str) -> tuple[str, str, str, bool]:
        """`{` 앞 글(앞 `;` · `{` · `}` 뒤부터)로 몸통 종류를 정한다 — (종류, 형식 낱말, 이름, 템플릿인가)."""
        head = ATTRIBUTE.sub(" ", head)
        if re.search(r"\bnamespace\b", head) and "(" not in head:
            names = re.findall(r"\bnamespace\s+([\w:]+)", head)
            return "namespace", "", names[-1] if names else "", False
        if EXTERN_BLOCK_HEAD.search(head):
            return "namespace", "", "", False
        match = TYPE_HEAD.search(head)
        if match is None:
            return "code", "", "", False
        before_base = re.split(r"(?<!:):(?!:)", match.group(2), maxsplit=1)[0]
        names = [word for word in CPP_IDENTIFIER.findall(before_base) if word not in ("final", "class", "struct") and MACRO_NAME.match(word) is None]
        return "type", match.group(1), names[-1] if names else "", TEMPLATE_HEAD.search(head[:match.start()]) is not None

    def in_code(self, index: int) -> bool:
        position = bisect.bisect_right(self._code_starts, index) - 1
        return position >= 0 and self.code_spans[position][0] < index < self.code_spans[position][1]

    def code_span_after(self, index: int) -> tuple[int, int] | None:
        """@p index 뒤에 바로 열리는 코드 몸통(매개변수 목록 `)` 뒤의 `{`)."""
        position = bisect.bisect_left(self._code_starts, index)
        return self.code_spans[position] if position < len(self.code_spans) else None

    def enclosing_type(self, index: int) -> tuple[int, int, str, str, bool, int] | None:
        best = None
        for span in self.type_spans:
            if span[0] < index < span[1] and (best is None or span[0] > best[0]):
                best = span
        return best

    def namespace_of(self, index: int) -> str:
        return "::".join(name for start, end, name in sorted(self.namespace_spans) if start < index < end and name)


def _blank_spans(code: str, spans: Iterable[tuple[int, int]]) -> str:
    """몸통(여는 · 닫는 중괄호 사이)을 공백으로 지운다. 줄 바꿈은 둔다."""
    pieces = list(code)
    for start, end in spans:
        for index in range(start + 1, end):
            if pieces[index] != "\n":
                pieces[index] = " "
    return "".join(pieces)


def collect_provided_names(text: str) -> dict:
    """
    파일이 주는 이름(색인 사실). `classes`: 이름공간 자리의 템플릿 아닌 클래스 정의 → [낱말, 이름공간], `others`: 그 밖에 이 파일이 선언하는 이름
    (매크로 · 열거와 열거자 · 별칭 · 함수 · 변수 · 템플릿 · 안쪽 형식 · 정의 없이 앞 선언만 한 형식), `members`: 이름공간 자리의 클래스(템플릿 포함) → 몸통의 낱말.
    """
    code = strip_code(text)
    braces = BraceMap(code)
    classes: dict[str, list[str]] = {}
    others: set[str] = {match.group(1) for match in DEFINE_LINE.finditer(strip_comments_and_strings(text))}
    members: dict[str, list[str]] = {}
    for start, end, keyword, name, is_template, depth in braces.type_spans:
        if braces.in_code(start) or name == "":
            continue
        body = code[start + 1:end]
        if keyword == "enum":
            others.add(name)
            while True:
                stripped = re.sub(r"\([^()]*\)", " ", body)
                if stripped == body:
                    break
                body = stripped
            others.update(CPP_IDENTIFIER.findall(body))
        elif depth:
            others.add(name)
        else:
            if is_template:
                others.add(name)
            else:
                classes[name] = [keyword, braces.namespace_of(start)]
            members[name] = sorted(set(CPP_IDENTIFIER.findall(body)) - KEYWORDS)
    flat = _blank_spans(code, braces.code_spans + [(start, end) for start, end, *_ in braces.type_spans])
    forward: set[str] = set()
    for statement in re.split(r"[;{}]", flat):
        statement = statement.strip()
        alias = re.search(r"\busing\s+(\w+)\s*=", statement)   # 형식 머리보다 먼저 본다 — `using VkDevice = struct VkDevice_T*` 도 별칭이다
        if alias:
            others.add(alias.group(1))
            continue
        if statement == "" or TYPE_HEAD.search(ATTRIBUTE.sub(" ", statement)) and re.search(r"\b(class|struct|union|enum)\s+[\w\s]*$", statement) is None:
            continue
        if re.match(r"^(?:using\s+namespace|namespace)\b", statement):
            continue
        declared = re.search(r"\b(?:class|struct|union)\s+(\w+)\s*$", statement)
        if declared:
            forward.add(declared.group(1))
            continue
        names = [word for word in re.findall(r"(\w+)\s*\(", statement) if word not in KEYWORDS and MACRO_NAME.match(word) is None]
        if names:
            others.add(names[0])
            continue
        head = re.split(r"[=\[{]", statement, maxsplit=1)[0]
        words = [word for word in CPP_IDENTIFIER.findall(head) if word not in KEYWORDS]
        if words:
            others.add(words[-1])
    others |= forward - classes.keys()
    others -= classes.keys()
    return {"classes": classes, "others": sorted(others), "members": members}


def _find_enclosing_paren(code: str, index: int, limit: int) -> int:
    """@p index 를 감싼 `(` 자리(문장 머리 @p limit 까지 찾는다). 없으면 -1."""
    depth = 0
    for position in range(index - 1, limit - 1, -1):
        char = code[position]
        if char == ")":
            depth += 1
        elif char == "(":
            if depth == 0:
                return position
            depth -= 1
        elif char in ";{}" and depth == 0:
            return -1
    return -1


def _statement_start(code: str, index: int) -> int:
    position = max(code.rfind(";", 0, index), code.rfind("{", 0, index), code.rfind("}", 0, index))
    return position + 1


def _classify_use(code: str, braces: BraceMap, start: int, end: int) -> tuple[str, str, int, tuple[int, int] | None]:
    """
    낱말 하나의 쓰임 — (`light` · `heavy`, 그 형식으로 선언한 이름, 그 이름의 자리, 그 이름을 볼 범위). light 는 포인터 · 참조 · 함수 선언의 값 인자 · 값 반환 · 앞 선언이다.
    범위가 None 이면 파일 전체를 본다(멤버 · 반환 함수), (-1, -1) 이면 보지 않는다(본문 없는 선언의 매개변수), 아니면 그 함수 본문만.
    """
    heavy = ("heavy", "", -1, None)
    if braces.in_code(start):
        return heavy
    before = code[max(0, start - 80):start].rstrip()   # 앞 글은 짧은 창만 본다(낱말마다 파일 앞부분을 자르면 큰 헤더에서 느리다)
    if before.endswith("::"):
        qualifier = re.search(r"(\w*)\s*::$", before).group(1)
        if qualifier and qualifier[0].isupper():
            return heavy   # 클래스 안쪽 형식일 수 있다
    if re.search(r"\b(?:class|struct|union)$", before) and SEMICOLON_NEXT.match(code, end):
        return "light", "", -1, None   # 앞 선언 · friend
    head = _statement_start(code, start)
    if REFLECTION_MACRO.search(code, head, start):
        return heavy
    paren = _find_enclosing_paren(code, start, head)
    if paren >= 0 and MACRO_CALL_END.search(code[max(0, paren - 80):paren]):
        return heavy   # 매크로 인자
    pointer = POINTER_TAIL.match(code, end)
    if pointer:
        name, position, next_char = pointer.group(1), pointer.start(1), pointer.group(2)
        if next_char == "=" and NULL_DEFAULT.match(code, pointer.end() - 1) is None:
            return heavy   # 기본 인자 · 기본값이 값을 만든다(`const X& x = {}` · `= X()`)
        if next_char == "(" and name:
            close = match_paren(code, pointer.end() - 1)
            semicolon = code.find(";", close)
            tail = code[close + 1:semicolon if semicolon >= 0 else len(code)]
            if re.search(r"\b(?:override|final)\b", tail.split("{", 1)[0]):
                return heavy   # 공변 반환은 완전한 형식이 필요하다
            return "light", name, position, None
        if paren >= 0 and name:   # 매개변수 — 그 함수 본문(있으면)만 본다
            close = match_paren(code, paren)
            body = braces.code_span_after(close)
            gap = code[close + 1:body[0]] if body else ";"
            if ";" in gap:
                return "light", name, position, (-1, -1)
            if re.fullmatch(r"(?:\s|const\b|noexcept\b|override\b|final\b|->[\w\s:<>*&,]*)*", gap):
                return "light", name, position, body
            return "light", name, position, None   # 생성자 초기화 목록 — 파일 전체를 본다
        return "light", name, position, None
    value = VALUE_TAIL.match(code, end)
    if value is None:
        return heavy
    if value.group(2) == "(":
        if value.group(1) is None:
            return heavy   # 생성 · 함수 꼴 캐스트
        close = match_paren(code, value.end() - 1)
    elif paren >= 0:
        close = match_paren(code, paren)   # 값 인자
    else:
        return heavy
    return ("light", "", -1, None) if DECLARATION_TAIL.match(code, close + 1) else heavy


def collect_header_uses(text: str) -> dict:
    """
    헤더가 낱말을 쓰는 꼴(색인 사실) — `light`: 쓰임이 모두 light 인 클래스 꼴 낱말, `heavy`: 그 밖에 쓴 낱말 전부, `access`: `.x` · `->x` 의 x.
    파스칼 꼴이 아닌 낱말은 쓰임을 가리지 않고 heavy 로 둔다(클래스 이름은 파스칼이다. 아니면 후보에서 빠질 뿐이다).
    """
    code = strip_code(text)
    braces = BraceMap(code)
    heavy: set[str] = set()
    light: set[str] = set()
    tracked: list[tuple[str, str, int, tuple[int, int] | None]] = []
    for match in CPP_IDENTIFIER.finditer(code):
        word = match.group()
        if word in heavy or word in KEYWORDS:
            continue
        if CLASS_LIKE.fullmatch(word) is None:
            heavy.add(word)
            continue
        category, declared, position, scope = _classify_use(code, braces, match.start(), match.end())
        if category == "heavy":
            heavy.add(word)
            continue
        light.add(word)
        if declared:
            tracked.append((word, declared, position, scope))
    for word, declared, position, scope in tracked:
        if word in heavy or (scope is not None and scope[0] < 0):
            continue
        start, end = scope if scope is not None else (0, len(code))   # 멤버 · 반환 함수는 파일 전체(인라인 본문 · 생성자 초기화 목록)
        void_starts = {match.end() - len(declared) for match in re.finditer(VOID_CAST.format(declared), code[start:end])}
        if any(match.start() not in void_starts and start + match.start() != position for match in re.finditer(rf"\b{declared}\b", code[start:end])):
            heavy.add(word)
    for match in DEFINE_LINE.finditer(strip_comments_and_strings(text)):
        heavy.update(CPP_IDENTIFIER.findall(match.group(2)))
    own = {span[3] for span in braces.type_spans if span[3]} | set(OWN_FORWARD.findall(code))
    return {"light": sorted(light - heavy), "heavy": sorted(heavy - KEYWORDS), "access": sorted(set(re.findall(r"(?:\.|->)\s*([A-Za-z_]\w*)", code))),
            "own": sorted(own)}


def _find_forward_declared_names(uses: Mapping, provided: Mapping, closure_names: Iterable[str]) -> list[str]:
    """
    헤더 사실 @p uses 와 include 한 파일 P 의 사실 @p provided 로, 앞 선언으로 바꿀 수 있으면 H 가 쓰는 P 의 클래스 이름들(정렬), 아니면 빈 목록.
    @p closure_names 는 P 가 거쳐서 끌어오되 H 의 다른 include 로는 닿지 않는 헤더들이 주는 이름이다.
    """
    light, heavy = set(uses["light"]), set(uses["heavy"])
    used_all = light | heavy
    classes = provided["classes"]
    used = sorted(name for name in classes if name in used_all)
    if not used or any(name in heavy for name in used):
        return []
    used_elsewhere = used_all - set(uses["own"]) - set(used)   # H 가 스스로 정의 · 앞 선언한 이름은 P 에 기대지 않는다
    if used_elsewhere & set(provided["others"]) or used_elsewhere & set(closure_names):
        return []
    access = set(uses["access"])
    if any(access & set(provided["members"].get(name, ())) for name in used):
        return []
    return used


UMBRELLA_HEADER_SUFFIXES = ("Minimal.h", "Fwd.h", "pch.h", "Includes.h")   # 이름을 모아 주는 것이 일인 헤더


def needs_include_graph(uses: Mapping, provided: Mapping | None) -> bool:
    """
    헤더 사실 @p uses 와 직접 include 한 파일의 사실 @p provided 만으로 문제가 없다고 정해지지 않는가 — `find_candidates` · `find_unused_includes` 가 그래프를 보기 전에 거르는 두 조건이다.
    클래스를 값으로 쓰는 include(거의 모두)는 여기서 끝나, 헤더를 고친 커밋이 저장소 include 그래프를 읽지 않는다.
    """
    if provided is None or _find_forward_declared_names(uses, provided, ()):
        return True
    return not (set(uses["light"]) | set(uses["heavy"])) & (set(provided["classes"]) | set(provided["others"]))


def find_unused_includes(edges: Mapping[str, list[str]], list_pair: Iterable[tuple[str, str]], map_uses: Mapping[str, Mapping],
                         provided_of: Callable[[str], Mapping | None], pch_closure: set[str]) -> list[tuple[str, str]]:
    """
    (헤더 H, H 가 include 한 헤더 P) 가운데 H 가 P 의 이름도, P 의 클래스가 가진 멤버(`T::StaticType()->_name` 처럼 형식 이름 없이 읽는 칸)도, P 만 끌어오는 헤더의
    이름도 쓰지 않는 쌍. 인자는 `find_candidates` 와 같다.
    판정은 저장소 파일이 주는 이름만 본다 — 시스템 헤더의 이름을 주는 P 와 부수 효과만 있는 P 는 예외 표에 적는다. PCH 가 이미 읽는 P, 우산 헤더 H,
    `.inl` 을 include 하는 H(그 몸통이 쓰는 이름을 H 의 쓰임에서 알 수 없다)는 보지 않는다.
    """
    def names_of(path: str) -> set[str]:
        provided = provided_of(path)
        return set(provided["classes"]) | set(provided["others"]) if provided else set()

    result: list[tuple[str, str]] = []
    for header, include in list_pair:
        if include in pch_closure or header.endswith(UMBRELLA_HEADER_SUFFIXES) or any(path.endswith(".inl") for path in edges.get(header, ())):
            continue
        used = set(map_uses[header]["light"]) | set(map_uses[header]["heavy"])
        if used & names_of(include):
            continue
        provided = provided_of(include)
        if provided and any(set(map_uses[header]["access"]) & set(words) for words in provided["members"].values()):
            continue
        other: set[str] = set()
        for path in edges.get(header, ()):
            if path != include:
                other |= compute_closure(edges, path) | {path}
        if not any(used & names_of(path) for path in compute_closure(edges, include) - other - pch_closure):
            result.append((header, include))
    return result


def find_candidates(edges: Mapping[str, list[str]], list_pair: Iterable[tuple[str, str]], map_uses: Mapping[str, Mapping],
                    provided_of: Callable[[str], Mapping | None]) -> dict[tuple[str, str], list[str]]:
    """
    (헤더 H, H 가 include 한 헤더 P) 쌍마다, 앞 선언으로 바꿀 수 있으면 H 가 쓰는 P 의 클래스 이름들. 경로는 Source 기준이고 @p edges 는 `include_edges.read_edges` 다.
    @p map_uses 는 H 의 `collect_header_uses`, @p provided_of 는 파일의 `collect_provided_names`(없으면 None)다.
    P 의 닫힘 가운데 H 의 다른 include 로 닿지 않는 파일은 H · P 만으로 거른 쌍에만 걷는다.
    """
    first = [(header, include) for header, include in list_pair
             if header in map_uses and (provided := provided_of(include)) is not None and _find_forward_declared_names(map_uses[header], provided, ())]
    map_closure: dict[str, set[str]] = {}

    def closure(path: str) -> set[str]:
        if path not in map_closure:
            map_closure[path] = compute_closure(edges, path) | {path}
        return map_closure[path]

    map_need: dict[tuple[str, str], set[str]] = {}
    for header, include in first:
        other: set[str] = set()
        for path in edges.get(header, ()):
            if path != include:
                other |= closure(path)
        map_need[(header, include)] = closure(include) - other - {include}
    result: dict[tuple[str, str], list[str]] = {}
    for (header, include), set_path in map_need.items():
        names: set[str] = set()
        for path in set_path:
            provided = provided_of(path)
            if provided:
                names |= set(provided["classes"]) | set(provided["others"])
        used = _find_forward_declared_names(map_uses[header], provided_of(include), names)
        if used:
            result[(header, include)] = used
    return result
