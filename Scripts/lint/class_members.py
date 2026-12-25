"""
Scripts/lint/class_members.py

클래스 몸통을 문장으로 나눠 종류(생성자 · 함수 · 칸)를 붙이고 함수 선언의 반환 형식 · 인자 · 꼬리를 읽는 공용 도우미다. `cpp-style`(선언 순서 · 깃발 칸)과
`naming-contracts`(이름과 선언의 약속)가 같은 것을 쓴다.
"""

from __future__ import annotations

import functools
import re
from typing import NamedTuple

from common.cpp_text import find_param_list_end, get_line_of, match_brace


def _previous_token(text: str, index: int) -> str:
    position = index - 1
    while position >= 0 and text[position].isspace():
        position -= 1
    if position < 0:
        return ""
    if text[position].isalnum() or text[position] == "_":
        start = position
        while start >= 0 and (text[start].isalnum() or text[start] == "_"):
            start -= 1
        return text[start + 1:position + 1]
    return text[position]


TYPE_HEAD = re.compile(r"(?:^|[\s;{}])(?:template\s*<.*>\s*)?(class|struct|union|enum(?:\s+class|\s+struct)?)\b\s*(?:alignas\s*\([^)]*\)\s*)?(?:(?:SW_\w+|\[\[[^\]]*\]\])\s*)*(?:\w+::)*(\w*)", re.S)
BODY_PREVIOUS_KEYWORDS = ("const", "override", "final", "noexcept", "try", "mutable")
REFLECT_HEAD = re.compile(r"\bREFLECT\s*\((?:[^()]|\([^()]*\))*\)")   # 클래스 머리의 리플렉션 표지. 괄호가 있어도 함수 머리가 아니다


def _get_type_head(head: str) -> str:
    """`{` 앞 글에서 타입 머리를 판정할 꼴. `REFLECT( … )` 와 템플릿 인자(`class T` 는 타입 정의가 아니다)를 지운다."""
    return _remove_angle_groups(REFLECT_HEAD.sub(" ", head))


def _remove_angle_groups(text: str) -> str:
    """`<…>` 를 지웁니다(템플릿 인자의 괄호가 함수로 읽히지 않게). `operator<` 같은 것은 대상이 아니다(함수로 이미 갈린다)."""
    previous = None
    while previous != text:
        previous = text
        text = re.sub(r"<[^<>]*>", "", text)
    return text


def _strip_template_head(text: str) -> str:
    """앞의 `template < … >` 를 짝 맞춰 벗깁니다(기본 인자 `typename = enable_if_t<…>` 의 `=` · 괄호가 문장 본체로 읽히지 않게)."""
    match = re.match(r"template\s*<", text)
    if match is None:
        return text
    depth = 0
    paren = 0  # 괄호 안(`decltype( a << b )`)의 꺾쇠는 세지 않는다
    for index in range(match.end() - 1, len(text)):
        char = text[index]
        if char == "(":
            paren += 1
        elif char == ")":
            paren -= 1
        elif paren == 0 and char == "<":
            depth += 1
        elif paren == 0 and char == ">":
            depth -= 1
            if depth == 0:
                return text[index + 1:].lstrip()
    return text


MEMBER_CTOR_PREFIX = re.compile(r"(?:explicit\s+|constexpr\s+|inline\s+|virtual\s+)*~?")
CALL_OPEN = re.compile(r"\s*\(")


def is_constructor_head(text: str, class_name: str, prefix: re.Pattern[str]) -> bool:
    """@p text 가 지정어(@p prefix) 뒤 `~?<class_name>(` 로 여는가. 클래스 이름마다 정규식을 짓지 않는다(지정어는 키워드라 이름의 앞머리가 될 수 없다)."""
    start = prefix.match(text).end()
    return text.startswith(class_name, start) and CALL_OPEN.match(text, start + len(class_name)) is not None


def _classify_statement(statement: str, class_name: str) -> str | None:
    """클래스 깊이 문장의 종류 — ctor · func · var · None(타입 별칭 · friend · static · 매크로 등 순서 밖)."""
    text = re.sub(r"\s+", " ", statement).strip()
    if re.match(r"PROPERTY\s*\(", text):
        return "var"  # PROPERTY 접근자(`float3& getRef()`)도 리플렉션에는 칸이다. 칸 순서가 프로퍼티 순서라 옮기지 않는다
    # 앞에 붙는 매크로 · 속성(PROPERTY( … ) · SW_API · [[nodiscard]])을 벗긴다
    while True:
        match = re.match(r"(?:\[\[[^\]]*\]\]|[A-Z][A-Z0-9_]+\b(?:\s*\((?:[^()]|\([^()]*\))*\))?)\s*", text)
        if match is None or match.end() == 0:
            break
        rest = text[match.end():]
        if re.match(r"[A-Z][A-Z0-9_]+\b\s*\(", text) and not rest:
            return None  # 매크로 한 줄(REFLECT_BODY() · SW_DECLARE_… )
        text = rest
    if not text:
        return None
    body = _strip_template_head(text)
    if re.match(r"friend\b", body) and not re.match(r"friend\s+(class|struct|union)\b", body) and "(" in _remove_angle_groups(body):
        return "func"  # friend 함수(연산자 · 스트림 출력) — 공개 함수 무리
    if re.match(r"(using|typedef|friend|static_assert|namespace|template\s*<[^>]*>\s*(class|struct|using))\b", text) or re.match(r"friend\b", body):
        return None  # 템플릿 friend(`template <typename...> friend class X;`)도 순서 밖이다
    if re.match(r"(class|struct|union|enum(\s+class|\s+struct)?)\s+\w+(\s*:\s*[\w:]+)?$", text):
        return None  # 전방 선언(`struct Entry;`) — 순서 밖(뒤의 선언이 쓴다)
    text = _strip_template_head(text)
    text = re.sub(r"^alignas\s*\((?:[^()]|\([^()]*\))*\)\s*", "", text)  # `alignas( … )` 의 괄호는 함수 인자가 아니다
    if re.match(r"(static|inline\s+static|constexpr\s+static)\b", text) or re.match(r"(constexpr|inline)\s+static\b", text):
        return None  # 정적 멤버는 순서 규칙 밖(상수 · 정적 함수)
    if is_constructor_head(text, class_name, MEMBER_CTOR_PREFIX):
        return "ctor"
    # 변수 이름 뒤에 붙는 매크로(SW_GUARDED_BY( … ))를 지운다
    text = re.sub(r"\s+SW_[A-Z_]+\s*\((?:[^()]|\([^()]*\))*\)", "", text)
    flat = _remove_angle_groups(text)
    flat = re.sub(r"\[[^\[\]]*\]", "[]", flat)  # 배열 크기 안의 괄호(`_arr[static_cast<int32>( … )]`)는 함수 인자가 아니다
    first_paren = flat.find("(")
    if first_paren >= 0 and re.match(r"\(\s*(?:[\w:]+::)?[*&]\s*\w+\s*\)\s*[\(\[]", flat[first_paren:]):
        return "var"  # 함수 포인터 · 멤버 함수 포인터 · 배열 참조 멤버 — 문장의 첫 괄호가 `( *name )` · `( Type::*name )` 이다
    if "(" in flat:
        head = flat.split("(")[0]
        if "operator" in head or ("=" not in head and "{" not in head):
            return "func"
    return "var"


class ClassInfo:
    def __init__(self, name: str, is_struct: bool, line: int, bases: list[str] | None = None, export_macro: str = "") -> None:
        self.name = name
        self.is_struct = is_struct
        self.line = line
        self.bases = bases or []  # 기반 클래스 이름(꺾쇠 인자를 지운 것)
        self.export_macro = export_macro  # 머리의 내보내기 매크로(`SW_API` · `SW_GAME_API` …), 없으면 빈 글
        self.items: list[tuple[str, str, int, str]] = []  # (종류, 접근, 줄, 문장)
        self.static_statements: list[tuple[int, str]] = []  # (줄, 문장) — 정적 멤버. 순서 규칙 밖이라 items 에 없다
        self.body_lines: set[int] = set()  # 클래스 안에서 본문을 연 함수의 줄(items · static_statements 의 줄과 같다)
        self.has_friend = False  # 몸통에 friend 선언이 있다(패스키 꼴 판정)


def _parse_bases(after_name: str) -> list[str]:
    """클래스 이름 뒤 글(`final : public A, private B`)에서 기반 이름 목록을 꺼냅니다. 꺾쇠 인자는 이미 지워져 있다."""
    match = re.search(r"(?<!:):(?!:)(.*)$", after_name, re.S)
    if match is None:
        return []
    list_base = []
    for part in match.group(1).split(","):
        name = re.sub(r"\b(public|protected|private|virtual)\b", "", part).strip()
        if name:
            list_base.append(name)
    return list_base


EXPORT_MACRO = re.compile(r"\bSW_\w*API\b")


def _find_export_macro(match: re.Match[str]) -> str:
    """타입 머리(`TYPE_HEAD`) 안의 내보내기 매크로 이름, 없으면 빈 글."""
    found = EXPORT_MACRO.search(match.group(0))
    return found.group(0) if found else ""


def _parse_class(code: str, start: int, end: int, info: ClassInfo, out_classes: list[ClassInfo]) -> None:
    access = "public" if info.is_struct else "private"
    index = start
    statement_start = start
    while index < end:
        char = code[index]
        if char == "{":
            head = code[statement_start:index]
            token = _previous_token(code, index)
            type_head = _get_type_head(head)
            match = TYPE_HEAD.search(type_head)
            if match and "(" not in type_head[:match.start()] and match.group(1).startswith(("class", "struct", "union")) and "=" not in type_head[match.end():]:
                close = match_brace(code, index)
                nested = ClassInfo(match.group(2), match.group(1) == "struct", get_line_of(code, index), _parse_bases(type_head[match.end():]), _find_export_macro(match))
                _parse_class(code, index + 1, close, nested, out_classes)
                out_classes.append(nested)
                index = close + 1
                while index < end and code[index] in " \t\r\n":
                    index += 1
                if index < end and code[index] == ";":
                    index += 1
                else:
                    # `struct { … } _member;` — 칸이다
                    semi = code.find(";", index)
                    info.items.append(("var", access, get_line_of(code, index), code[index:semi]))
                    index = semi + 1
                statement_start = index
                continue
            if match and match.group(1).startswith("enum"):
                close = match_brace(code, index)
                index = code.find(";", close) + 1
                statement_start = index
                continue
            if (token and (token[0].isalnum() or token[0] == "_") and token not in BODY_PREVIOUS_KEYWORDS) or token in (">", "]", "=", ","):
                index = match_brace(code, index) + 1  # 중괄호 초기화 — 문장을 잇는다
                continue
            close = match_brace(code, index)  # 함수 본문
            info.body_lines.add(get_line_of(code, index))
            kind = _classify_statement(head, info.name)
            if kind:
                info.items.append((kind, access, get_line_of(code, index), head))
            else:
                info.static_statements.append((get_line_of(code, index), head))
            index = close + 1
            probe = index
            while probe < end and code[probe].isspace():
                probe += 1
            if probe < end and code[probe] == ";":
                index = probe + 1
            statement_start = index
            continue
        if char == ";":
            kind = _classify_statement(code[statement_start:index], info.name)
            if kind:
                info.items.append((kind, access, get_line_of(code, index), code[statement_start:index]))
            elif re.match(r"\s*friend\b", code[statement_start:index]):
                info.has_friend = True
            else:
                info.static_statements.append((get_line_of(code, index), code[statement_start:index]))
            statement_start = index + 1
        elif char == ":" and code[index + 1:index + 2] != ":" and code[index - 1:index] != ":":
            match = re.search(r"\b(public|private|protected)\s*$", code[statement_start:index])
            if match:
                access = match.group(1)
                info.items.append(("access", access, get_line_of(code, index), ""))
                statement_start = index + 1
        index += 1


def _parse_scope(code: str, start: int, end: int, out_classes: list[ClassInfo], out_statements: list[tuple[int, str]]) -> None:
    """이름공간 범위를 훑어 클래스는 @p out_classes 에, 나머지 문장(자유 함수 선언 · 정의의 머리)은 (줄, 문장)으로 @p out_statements 에 담습니다."""
    index = start
    statement_start = start
    while index < end:
        char = code[index]
        if char == "{":
            head = code[statement_start:index]
            type_head = _get_type_head(head)
            match = TYPE_HEAD.search(type_head)
            close = match_brace(code, index)
            if match and match.group(1).startswith(("class", "struct", "union")) and "(" not in type_head[:match.start()] and "=" not in type_head[match.end():] and match.group(2):
                info = ClassInfo(match.group(2), match.group(1) == "struct", get_line_of(code, index), _parse_bases(type_head[match.end():]), _find_export_macro(match))
                _parse_class(code, index + 1, close, info, out_classes)
                out_classes.append(info)
            elif re.search(r"\bnamespace\b[^()]*$|\bextern\s*$", head.strip() and head or ""):
                _parse_scope(code, index + 1, close, out_classes, out_statements)
            else:
                out_statements.append((get_line_of(code, index), head))
            index = close + 1
            statement_start = index
            continue
        if char == ";":
            out_statements.append((get_line_of(code, index), code[statement_start:index]))
            statement_start = index + 1
        index += 1


@functools.lru_cache(maxsize=1)   # 규칙 둘이 같은 파일의 같은 글(`SourceFile.code`)을 이어서 묻는다
def _collect_members(code: str) -> tuple[list[ClassInfo], list[tuple[int, str]]]:
    """@p code 의 (클래스, 이름공간 범위의 문장)."""
    classes: list[ClassInfo] = []
    list_statement: list[tuple[int, str]] = []
    _parse_scope(code, 0, len(code), classes, list_statement)
    return classes, list_statement


def collect_classes(code: str) -> list[ClassInfo]:
    return _collect_members(code)[0]


class FunctionDeclaration(NamedTuple):
    name: str
    owner: str             # 담은 클래스(자유 함수면 빈 글)
    is_static: bool
    result: str            # 반환 형식(꺾쇠 인자 · 앞 지정어를 지운 것 — `bool` · `const Foo&` · `expected`)
    parameters: list[str]  # 인자마다 하나(꺾쇠 인자 · 기본값을 지운 것)
    tail: str              # `)` 뒤(`const override`)
    line: int


STATEMENT_PREFIX = re.compile(r"(?:(?:public|private|protected)\s*:(?!:)|\[\[[^\]]*\]\]|[A-Z][A-Z0-9_]+\b(?!\s*[:*&<])\s*(?:\((?:[^()]|\([^()]*\))*\))?|(?:static|virtual|inline|constexpr|explicit)\b)\s*")
FUNCTION_SIGNATURE = re.compile(r"(?P<result>[A-Za-z_][\w:\s*&]*?[\s*&])(?P<name>[a-z_]\w*)\s*\(")
ANY_CASE_SIGNATURE = re.compile(FUNCTION_SIGNATURE.pattern.replace("[a-z_]", "[A-Za-z_]"))   # 자유 함수는 이름 규칙을 어긴 대문자 이름도 본다


def _parse_function(statement: str, owner: str, line: int, signature: re.Pattern[str] = FUNCTION_SIGNATURE) -> FunctionDeclaration | None:
    """문장 하나가 함수 선언(정의면 본문 앞 머리)이면 그 선언. 생성자 · 연산자 · friend · 바깥 정의(`형식::함수` — 선언은 클래스 안에 있다)는 None."""
    text = _strip_template_head(re.sub(r"\s+", " ", statement).strip())
    is_static = False
    while (match := STATEMENT_PREFIX.match(text)) is not None:
        is_static = is_static or match.group(0).startswith("static")
        text = _strip_template_head(text[match.end():])
    flat = _remove_angle_groups(text)
    match = signature.match(flat)
    if match is None or re.match(r"(?:friend|using|typedef|return|else|namespace|class|struct|union|enum)\b", flat) or match.group("result").rstrip().endswith("::"):
        return None
    close = find_param_list_end(flat, match.end())
    list_parameter: list[str] = []
    depth = 0
    start = match.end()
    for index in range(match.end(), close + 1):
        char = flat[index:index + 1]
        if (char == "," or index == close) and depth == 0:
            if parameter := flat[start:index].split("=", 1)[0].strip():
                list_parameter.append(parameter)
            start = index + 1
        depth += {"(": 1, "{": 1, ")": -1, "}": -1}.get(char, 0)
    return FunctionDeclaration(match.group("name"), owner, is_static, match.group("result").strip(), list_parameter, flat[close + 1:].strip(), line)


def collect_free_functions(code: str) -> list[FunctionDeclaration]:
    """@p code 의 이름공간 범위 자유 함수 선언."""
    list_found = [_parse_function(statement, "", line, ANY_CASE_SIGNATURE) for line, statement in _collect_members(code)[1]]
    return [function for function in list_found if function is not None]


def collect_functions(code: str) -> list[FunctionDeclaration]:
    """@p code 의 함수 선언 — 클래스 멤버(정적 포함)와 이름공간 범위의 자유 함수."""
    classes, _ = _collect_members(code)
    list_found = [_parse_function(statement, info.name, line) for info in classes
                  for line, statement in [*((line, statement) for kind, _, line, statement in info.items if kind == "func"), *info.static_statements]]
    return [function for function in list_found if function is not None] + collect_free_functions(code)
