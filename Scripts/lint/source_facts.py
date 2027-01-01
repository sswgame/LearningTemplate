"""
Scripts/lint/source_facts.py

여러 규칙 · 도구가 함께 쓰는 소스 읽기 — C++ 클래스 멤버 선언, include 간선, 선언 · 경로 이름 모으기.
"""

from __future__ import annotations

import functools
import io
import re
import tokenize
from pathlib import Path
from typing import Iterator, NamedTuple, Sequence

from common.content_layout import LAYOUT
from common.comment_text import CMAKE_SUFFIXES
from common.cpp_text import CPP_IDENTIFIER, NAMESPACE_HEAD, find_param_list_end, get_line_of, match_brace, strip_comments_and_strings
from common.include_graph import QUOTED_INCLUDE
from common.project_constants import CPP_TEXT_SUFFIXES, ENGINE_CPP_SUFFIXES, is_shader_source
from common.project_paths import CODE_ROOTS, SCRIPT_TEST_ROOT, SOURCE_FOLDER, SOURCE_ROOT, TEST_FOLDER, THIRD_PARTY_FOLDER
from common.repo_index import Facts, LintScope, list_folder_files, open_facts, read_texts


# ------------------------------------------------------------------------------
# 클래스 몸통을 문장으로 나눠 종류(생성자 · 함수 · 칸)를 붙이고 함수 선언의 반환 형식 · 인자 · 꼬리를 읽는 공용 도우미다. `cpp-style`(선언 순서 · 깃발 칸)과
# `naming-contracts`(이름과 선언의 약속)가 같은 것을 쓴다.
# ------------------------------------------------------------------------------
def get_previous_token(text: str, index: int) -> str:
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
MEMBER_ANNOTATION = re.compile(r"\s+SW_[A-Z_]+\s*\((?:[^()]|\([^()]*\))*\)")   # 칸 · 함수 이름 뒤에 붙는 매크로(`SW_GUARDED_BY( … )`)
REFLECT_HEAD = re.compile(r"\bREFLECT\s*\((?:[^()]|\([^()]*\))*\)")   # 클래스 머리의 리플렉션 표지. 괄호가 있어도 함수 머리가 아니다


def get_type_head(head: str) -> str:
    """`{` 앞 글에서 타입 머리를 판정할 꼴. `REFLECT( … )` 와 템플릿 인자(`class T` 는 타입 정의가 아니다)를 지운다."""
    return remove_angle_groups(REFLECT_HEAD.sub(" ", head))


def remove_angle_groups(text: str, replacement: str = "") -> str:
    """`<…>` 를 안쪽부터 @p replacement 로 바꿉니다(템플릿 인자의 괄호 · 쉼표가 함수 · 기반 구분으로 읽히지 않게). `operator<` 같은 것은 대상이 아니다(함수로 이미 갈린다)."""
    previous = None
    while previous != text:
        previous = text
        text = re.sub(r"<[^<>]*>", replacement, text)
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
    if re.match(r"friend\b", body) and not re.match(r"friend\s+(class|struct|union)\b", body) and "(" in remove_angle_groups(body):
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
    text = MEMBER_ANNOTATION.sub("", text)
    flat = remove_angle_groups(text)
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
            token = get_previous_token(code, index)
            type_head = get_type_head(head)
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
            category = _classify_statement(head, info.name)
            if category:
                # 칸으로 읽힌 중괄호는 본문이 아니라 초기식이다(`_b SW_GUARDED_BY( m ){ false }` — 앞 글자가 `)` 라 여기로 온다)
                statement = code[statement_start:close + 1] if category == "var" else head
                info.items.append((category, access, get_line_of(code, index), statement))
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
            category = _classify_statement(code[statement_start:index], info.name)
            if category:
                info.items.append((category, access, get_line_of(code, index), code[statement_start:index]))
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
            type_head = get_type_head(head)
            match = TYPE_HEAD.search(type_head)
            close = match_brace(code, index)
            if match and match.group(1).startswith(("class", "struct", "union")) and "(" not in type_head[:match.start()] and "=" not in type_head[match.end():] and match.group(2):
                info = ClassInfo(match.group(2), match.group(1) == "struct", get_line_of(code, index), _parse_bases(type_head[match.end():]), _find_export_macro(match))
                _parse_class(code, index + 1, close, info, out_classes)
                out_classes.append(info)
            elif NAMESPACE_HEAD.search(head):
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
    flat = remove_angle_groups(text)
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
                  for line, statement in [*((line, statement) for category, _, line, statement in info.items if category == "func"), *info.static_statements]]
    return [function for function in list_found if function is not None] + collect_free_functions(code)


# ------------------------------------------------------------------------------
# Source 의 include 그래프 — 헤더 포함 상한(`header-include-limits`)과 전방 선언 판정(`cpp-style`)이 함께 쓴다. `#include "..."` 만 보고 조건부 포함은 모두 포함한 것으로 센다.
# ------------------------------------------------------------------------------
def _find_includes(text: str) -> list[str]:
    """`#include "..."` 의 글(경로를 풀기 전)."""
    return QUOTED_INCLUDE.findall(text)


def _resolve_edges(map_include: dict[str, list[str]]) -> dict[str, list[str]]:
    """Source 기준 상대 경로 → include 글 목록을 저장소 파일 목록으로 푼다(Source 기준 경로, 없으면 같은 폴더 기준 — 저장소 밖 헤더는 뺀다)."""
    edges: dict[str, list[str]] = {}
    for relative, list_include in map_include.items():
        targets = []
        folder = relative.rpartition("/")[0]   # Path 를 include 마다 만들면 커밋 훅마다 수만 개라 글로 잇는다(`Path(relative).parent / include` 와 같은 답)
        for include in list_include:
            sibling = f"{folder}/{include}" if folder else include
            if include in map_include:
                targets.append(include)
            elif sibling in map_include:
                targets.append(sibling)
        edges[relative] = targets
    return edges


def compute_closure(edges: dict[str, list[str]], start: str) -> set[str]:
    """@p start 가 전이적으로 포함하는 파일 집합(자신은 뺀다). 묻는 헤더만 걷는다 — 저장소의 모든 파일을 걷던 닫힘이 커밋 훅의 이 규칙 시간 대부분이었다."""
    result: set[str] = set()
    list_pending = [start]
    while list_pending:
        for target in edges.get(list_pending.pop(), ()):
            if target not in result:
                result.add(target)
                list_pending.append(target)
    result.discard(start)
    return result


_PCH_HEADERS = ("Engine/pch.h", "Core/pch.h")


def collect_pch_closure(edges: dict[str, list[str]]) -> set[str]:
    """pch 가 끄는 헤더(pch 자신 포함) — TU 마다 이미 읽힌다."""
    pch_closure: set[str] = set()
    for pch in _PCH_HEADERS:
        if pch in edges:
            pch_closure |= compute_closure(edges, pch) | {pch}
    return pch_closure


def list_sources(project_root: Path) -> list[str]:
    # 마디로 나누는 것은 그 글이 든 경로만 — 경로마다 나누면 C++ 커밋 훅이 이 목록에 9 ms 를 썼다
    return [path for path in list_folder_files(project_root, SOURCE_ROOT) if path.endswith(CPP_TEXT_SUFFIXES)
            and (THIRD_PARTY_FOLDER not in path or THIRD_PARTY_FOLDER not in path.split("/"))]


@functools.cache   # 한 번의 린트에 세 규칙(layers · cpp-style · header-include-limits)이 묻는다. 작업 트리 키(`get_working_tree_key`)도 프로세스마다 한 번 낸다
def open_include_facts(project_root: Path) -> Facts:
    """Source 파일마다의 include 글 요약((파일, include) 토큰). 그래프는 `resolve_edges` 가 푼다 — 지문(`Facts.digest`)만 필요한 쪽은 풀지 않는다."""
    return open_facts(project_root, "include-edges", [__file__], list_sources(project_root),
                      lambda _, text: _find_includes(text), errors="replace", contribute=lambda path, list_include: [f"{path[len(SOURCE_ROOT):]}	{include}" for include in list_include])


def resolve_edges(project_root: Path, facts: Facts) -> dict[str, list[str]]:
    """`open_include_facts` 의 요약을 include 그래프(Source 기준 경로 → 그 파일이 include 하는 저장소 파일)로 푼다."""
    map_include: dict[str, list[str]] = {path[len(SOURCE_ROOT):]: [] for path in list_sources(project_root)}
    for token in facts.summary:
        relative, _, include = token.partition("	")
        if relative in map_include:
            map_include[relative].append(include)
    return _resolve_edges(map_include)


def read_edges(project_root: Path) -> dict[str, list[str]]:
    """Source 의 include 그래프 — 파일마다의 include 글은 색인(`repo_index`)에 두고, 판정은 저장소 전체 (파일, include) 요약으로 푼다."""
    return resolve_edges(project_root, open_include_facts(project_root))


# ------------------------------------------------------------------------------
# 이름 모으기 — 이름 린트(`naming_rules.py`)와 전수 집계(`naming-census` 명령)가 같은 것을 본다: C++ 선언, 스크립트 선언, 파일 · 폴더 이름과 그 낱말.
# ------------------------------------------------------------------------------
#: 약어 복수(`IDs` · `JSONs`)는 한 낱말이다. 약어가 `A` · `I` 로 끝나면 뒤 낱말 `As` · `Is` 와 갈리지 않아(`usesPSOAsIs` · `TIsActive`) 이름 끝에서만 복수로 읽는다
ANY_WORD = re.compile(r"[A-Z]+[B-HJ-Z]s(?![a-z])|[A-Z]{2,}s(?![A-Za-z])|[A-Z]+(?![a-z])|[A-Z]?[a-z0-9]+")


def split_words(name: str, function: bool = False) -> list[str]:
    """식별자 하나의 단어들 — 앞 `_` 과 머리(`k` 상수 · `b` 불 · `s` 정적, 변수면 `arr` · `list` · `map` · `set` 컬렉션)를 떼고 낙타 · 밑줄로 가른다.
    함수 이름은 컬렉션 머리를 떼지 않는다(`setAxisTags` 의 `set` 은 동사다)."""
    words: list[str] = []
    for part in name.strip("_").split("_"):
        words.extend(ANY_WORD.findall(part))
    prefixes = ("k", "b", "s", "g", "m", "p") if function else ("k", "b", "s", "g", "m", "p", "arr", "list", "map", "set")
    if len(words) > 1 and words[0] in prefixes:
        words = words[1:]
    return words


# 선언 모으기 — 낱말 표(`_words`)와 전수 집계(`py -3 -m Scripts naming-census`)가 같은 것을 본다. 쓰는 자리(호출 · 참조)가 아니라 선언만 본다:
# 우리가 짓지 않은 바깥 이름(Win32 · Vulkan · ImGui)은 쓰기만 하므로 대부분 빠지고, 바깥 가상 함수를 덮어쓰는 자리는 `_externalPatterns` 가 가린다.
NOT_NAME = {"return", "else", "new", "delete", "throw", "case", "goto", "co_return", "co_yield", "co_await", "and", "or", "not", "typename", "class", "struct",
            "enum", "union", "using", "namespace", "operator", "sizeof", "if", "while", "for", "switch", "do", "catch", "decltype", "alignof", "alignas", "static_assert",
            "public", "private", "protected", "const", "constexpr", "override", "final", "noexcept", "volatile", "default", "mutable", "static", "inline", "virtual",
            "explicit", "friend", "template", "typedef", "extern", "auto", "void", "defined", "this", "nullptr", "true", "false", "requires", "export", "import"}
TYPE_DECLARATION = re.compile(r"\b(?:class|struct|union|enum(?:\s+class|\s+struct)?)\s+(?:(?:SW_\w+|alignas\s*\([^)]*\)|\[\[[^\]]*\]\])\s+)*([A-Za-z_]\w*)")
ENUM_BODY = re.compile(r"\benum\b[^;{()]*\{([^}]*)\}")
#: 열거자 옆 메타 — `Data = { … }` 의 `}` 에서 몸통이 끊기면 뒤 열거자를 보지 못한다. 괄호는 세 겹까지 맞춘다
ENUMERATOR_ANNOTATION = re.compile(r"\bENUMERATOR\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)")
ALIAS_DECLARATION = re.compile(r"\busing\s+([A-Za-z_]\w*)\s*=|\btypedef\b[^;{}]*?\b([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*;")
MACRO_DECLARATION = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)", re.M)
FUNCTION_DECLARATION = re.compile(r"\b([A-Za-z_]\w*)[\s\*&>]+((?:[A-Za-z_]\w*::)*)~?([A-Za-z_]\w*)\s*\(")
VARIABLE_DECLARATION = re.compile(r"\b([A-Za-z_]\w*)[\s\*&>]+([A-Za-z_]\w*)\s*(?=[;=\{\[,\)]|:(?!:))")
#: 구조적 바인딩 `auto& [ key, value ] = …` · `for ( auto [ a, b ] : … )` — 이름 앞이 형식이 아니라 `[` · `,` 라 `VARIABLE_DECLARATION` 이 놓친다
STRUCTURED_BINDING = re.compile(r"\bauto\s*(?:const\s*)?&{0,2}\s*\[([\w\s,]+)\]\s*(?=[=:{(])")
#: 함수형 매크로의 매개변수 목록(`#define SW_X( first, second )`) — `(` 가 이름에 붙은 것만 매개변수다(`#define A (x)` 는 값)
MACRO_PARAMETER_LIST = re.compile(r"^[ \t]*#[ \t]*define[ \t]+[A-Za-z_]\w*\(([^)]*)\)", re.M)
MACRO_NAME = re.compile(r"[A-Z0-9_]+")
LETTERS = re.compile(r"[A-Za-z]+")
# 선언 앞 낱말로 받지 않는 것 — `NOT_NAME` 에서 선언 앞에 올 수 있는 한정어를 뺀다
NOT_BEFORE_FUNCTION = NOT_NAME - {"const", "constexpr", "static", "inline", "virtual", "explicit", "friend", "auto", "void", "extern"}
NOT_BEFORE_VARIABLE = NOT_NAME - {"const", "constexpr", "static", "inline", "auto", "mutable", "volatile", "extern"}
PARAMETER_PREFIXES = ("out", "inout", "outb", "inoutb", "arr", "list", "map", "set")   # `pOutListItem` · `kArrRange` 는 `split_words` 가 `p` · `k` 를 뗀 뒤 여기서 뗀다
DECLARATION_TYPES = ("type", "enumerator", "alias", "function", "member", "constant", "variable", "macro", "command", "file", "folder")


def _classify_variable(name: str) -> str:
    if name.startswith(("_", "m_", "s_")) or re.match(r"m[A-Z]", name):
        return "member"
    if re.match(r"k[A-Z]", name):
        return "constant"
    return "variable"


def collect_declarations(code: str) -> list[tuple[str, str]]:
    """주석 · 문자열을 뺀 코드의 (종류, 이름) — 형식 · 열거자 · 별칭 · 함수 · 멤버 · 상수 · 변수(지역 · 인자 · 전역 · 매크로 매개변수) · 매크로.
    shortcut: 정규식이라 `Type value( args )` 직접 초기화는 함수로 센다 — 낱말 검사는 종류와 무관해 판정이 바뀌지 않는다, 종류별 수가 중요해지면 clang 색인으로 바꾼다."""
    list_declaration: list[tuple[str, str]] = []
    for match in TYPE_DECLARATION.finditer(code):
        if match.group(1) not in NOT_NAME:
            list_declaration.append(("type", match.group(1)))
    for match in ENUM_BODY.finditer(ENUMERATOR_ANNOTATION.sub(" ", code)):
        for item in match.group(1).split(","):
            found = re.match(r"\s*([A-Za-z_]\w*)", item)
            if found:
                list_declaration.append(("enumerator", found.group(1)))
    for match in ALIAS_DECLARATION.finditer(code):
        name = match.group(1) or match.group(2)
        if name not in NOT_NAME:
            list_declaration.append(("alias", name))
    for match in MACRO_DECLARATION.finditer(code):
        list_declaration.append(("macro", match.group(1)))
    for match in MACRO_PARAMETER_LIST.finditer(code):
        list_declaration += [("variable", name) for name in CPP_IDENTIFIER.findall(match.group(1))]
    for match in FUNCTION_DECLARATION.finditer(code):
        before, name = match.group(1), match.group(3)
        if before not in NOT_BEFORE_FUNCTION \
                and name not in NOT_NAME and MACRO_NAME.fullmatch(name) is None:
            list_declaration.append(("function", name))
    for match in VARIABLE_DECLARATION.finditer(code):
        before, name = match.group(1), match.group(2)
        if before not in NOT_BEFORE_VARIABLE and name not in NOT_NAME \
                and MACRO_NAME.fullmatch(name) is None:
            list_declaration.append((_classify_variable(name), name))
    for match in STRUCTURED_BINDING.finditer(code):
        list_declaration += [(_classify_variable(name), name) for name in CPP_IDENTIFIER.findall(match.group(1))]
    return list_declaration


# 컨테이너 · bool 출력으로 선언한 이름 — 형식 접두어 판정(naming-words 의 prefix)이 본다. 꺾쇠는 세 겹까지 맞춘다(`map<K, vector<pair<A, B>>>`).
_ANGLE_GROUP = r"<(?:[^<>;{}]|<(?:[^<>;{}]|<(?:[^<>;{}]|<[^<>;{}]*>)*>)*>)*>"
CONTAINER_PREFIXES = {"vector": "list", "vector_reference": "list", "small_vector": "list", "span": "list", "deque": "list", "initializer_list": "list", "array": "arr", "EnumArray": "arr",
                      "FixedCountArray": "arr", "unordered_map": "map", "map": "map", "multimap": "map", "unordered_set": "unique", "set": "unique", "multiset": "unique"}   # 형식 머리 → 형식 접두어
BYTE_TYPES = {"uint8", "int8", "utf8", "char", "byte"}
BYTE_ELEMENT = re.compile(r"<\s*(?:const\s+)?(?:std::|sw::)?(?:uint8|int8|utf8|char|byte)\s*[,>]")   # 바이트 버퍼는 목록이 아니라 글 · 바이트 덩어리다
CONTAINER_DECLARATION = re.compile(r"\b(" + "|".join(CONTAINER_PREFIXES) + r")\s*(" + _ANGLE_GROUP + r")[\s>]*(?:const\s*)?[&*\s]*([A-Za-z_]\w*)\s*(?=[;=,{)\[]|SW_[A-Z_]+\s*\()")
ARRAY_DECLARATION = re.compile(r"([\w>])(?:\s*[&*]\s*|\s+)(?:const\s+)?([A-Za-z_]\w*)\s*\[[^\[\]]*\](?:\s*\[[^\[\]]*\])*\s*(?=[;={,)])")   # `float32 _arrCorner[4];` · `kArrRange[] = {`
ARRAY_REFERENCE = re.compile(r"[\w>]\s*\(\s*&\s*([A-Za-z_]\w*)\s*\)\s*\[[^\[\]]*\]")   # `FixedChange ( &outArrChange )[3]`
BOOL_OUTPUT = re.compile(r"\bbool\s*[&*]\s*(b(?:In)?Out(?!Of[A-Z])[A-Z]\w+)")


def collect_container_declarations(code: str) -> list[tuple[str, str, str]]:
    """주석 · 문자열을 뺀 코드에서 컨테이너 형식으로 선언한 (형식 접두어, 이름, 원소 형식 글) — 칸 · 지역 · 인자, 그리고 `bOut…` 꼴의 bool 출력. `expected<vector<…>>` · `shared_ptr<vector<…>>` 처럼 감싼 것도 본다. `auto` 로 받은 이름과 바이트 버퍼(`…List` 꼴은 본다)는 빠진다."""
    list_declaration = [(CONTAINER_PREFIXES[match.group(1)], match.group(3), match.group(2)) for match in CONTAINER_DECLARATION.finditer(code)
                        if match.group(3) not in NOT_NAME and (BYTE_ELEMENT.match(match.group(2)) is None or match.group(3).endswith(("List", "Map", "Set")))]
    for match in ARRAY_DECLARATION.finditer(code):
        before = re.search(r"[A-Za-z_]\w*$", code[max(0, match.start(1) - 60):match.end(1)])
        if match.group(2) not in NOT_NAME and (before is None or before.group(0) not in NOT_BEFORE_VARIABLE) \
                and (before is None or before.group(0) not in BYTE_TYPES or "*" in code[match.end(1):match.start(2)]):   # `const utf8* kArrName[]` 은 글의 배열이다
            list_declaration.append(("arr", match.group(2), _find_declared_type(code, match.start(2))))
    list_declaration += [("arr", match.group(1), _find_declared_type(code, match.start(1))) for match in ARRAY_REFERENCE.finditer(code)]
    return list_declaration + [("outb", match.group(1), "bool") for match in BOOL_OUTPUT.finditer(code)]


def _find_declared_type(code: str, name_start: int) -> str:
    """@p name_start 의 이름 앞에 적은 형식 글 — 같은 문장 안에서만 본다."""
    return re.split(r"[;{}=]", code[max(0, name_start - 160):name_start])[-1]


def collect_path_names(relative: str, root_depth: int = 1) -> list[tuple[str, str]]:
    """경로의 (file, 파일 줄기) 와 (folder, 폴더 이름)들 — 뿌리 마디(`Source` · `Scripts` · `.claude/hooks` …, @p root_depth 개)는 뺀다."""
    parts = relative.split("/")[root_depth:]
    return [("folder", part) for part in parts[:-1]] + [("file", parts[-1].split(".")[0])] if parts else []


# 스크립트 · 빌드 이름 — Python(Scripts · 훅 · 스킬 스크립트) · 셸 · CMake. 파이썬은 PEP 8(docs/agents/NamingCpp.md: 모듈 · 함수 snake_case ·
# 클래스 PascalCase · 상수 UPPER_CASE)의 꼴도 보고, CMake 는 함수 꼴(sw_snake_case)과 낱말을 본다(옵션 SW_ 는 낱말만). CLI 명령(`Command` 의 `name`)과 린트 규칙 id(`LintRule` 의 `id`)도 이름이다.
SCRIPT_ROOTS = ("Scripts", ".claude/hooks", ".claude/skills", "cmake")
SCRIPT_EXTENSIONS = (".py", ".sh", ".cmake")
TOOL_ROOT = "Tools/DCC/"   # Blender 애드온 — 함수 · 상수의 꼴만 본다. 클래스는 Blender 가 정한 `SW_OT_…` 꼴이다
PYTHON_FUNCTION = re.compile(r"^[ \t]*def[ \t]+([A-Za-z_]\w*)", re.M)
PYTHON_CLASS = re.compile(r"^[ \t]*class[ \t]+([A-Za-z_]\w*)", re.M)
PYTHON_CONSTANT = re.compile(r"^(_?[A-Z][A-Z0-9_]*|_?k[A-Z]\w*)[ \t]*[:=]", re.M)   # 옛 kPascalCase 도 모아 꼴 검사가 막는다
PYTHON_SHAPES = {"function": (re.compile(r"_*[a-z0-9_]+"), "함수는 snake_case"), "type": (re.compile(r"_?[A-Z][A-Za-z0-9]*"), "클래스는 PascalCase"),
               "constant": (re.compile(r"_?[A-Z][A-Z0-9_]*"), "모듈 상수는 UPPER_CASE"), "file": (re.compile(r"_*[a-z0-9_]+"), "모듈 파일은 snake_case"),
               "folder": (re.compile(r"[a-z0-9_]+"), "패키지 폴더는 snake_case")}
COMMAND_NAME = re.compile(r"^    (?:name|id) = \"([a-z][a-z0-9-]*)\"", re.M)
SHELL_FUNCTION = re.compile(r"^[ \t]*(?:function[ \t]+)?([A-Za-z_]\w*)[ \t]*\(\)", re.M)
CMAKE_FUNCTION = re.compile(r"\b(?:function|macro)\s*\(\s*([A-Za-z_]\w*)", re.I)
CMAKE_OPTION = re.compile(r"\boption\s*\(\s*([A-Za-z_]\w*)", re.I)
CMAKE_FUNCTION_SHAPE = re.compile(r"sw_[a-z0-9]+(?:_[a-z0-9]+)*")
CMAKE_OUTSIDE_ROOTS = (SOURCE_FOLDER, TEST_FOLDER, THIRD_PARTY_FOLDER)   # cmake/ 밖의 CMake — 함수 꼴만 본다(파일 · 폴더 이름은 그 뿌리의 규칙이 본다)
FOREIGN_CMAKE_PART = "vcpkg-port"                        # 받아 온 vcpkg 포트는 남의 코드다
GENERATED_SHADER_HASH = re.compile(r"_[0-9a-f]{8}$")     # `<줄기>_<내용 해시>.hlsl`(`MaterialGraphCooker::makeShaderPath`)


def collect_script_declarations(path: str, text: str) -> list[tuple[str, str]]:
    """스크립트 파일 하나의 (종류, 이름) — 함수 · 클래스 · 모듈 상수 · CLI 명령(파이썬), 함수(셸), 함수 · 매크로 · 옵션(CMake)."""
    if path.endswith(".py"):
        return ([("function", name) for name in PYTHON_FUNCTION.findall(text) if not name.startswith("__")] + [("type", name) for name in PYTHON_CLASS.findall(text)]
                + [("constant", name) for name in PYTHON_CONSTANT.findall(text)] + [("command", name) for name in COMMAND_NAME.findall(text)])
    if path.endswith(".sh"):
        return [("function", name) for name in SHELL_FUNCTION.findall(text)]
    return [("function", name) for name in CMAKE_FUNCTION.findall(text)] + [("macro", name) for name in CMAKE_OPTION.findall(text)]


def is_cmake_path(path: str) -> bool:
    return path.endswith(CMAKE_SUFFIXES)


TOOL_SOURCE_SUFFIXES = (".ts", ".js", ".mjs")   # `Tools/` 의 VS Code 확장 — 선언 이름은 보지 않고 식별자만 본다(`collect_identifiers`)
#: 셸 · CMake 의 주석 · 따옴표 글
SCRIPT_SKIPPED = re.compile(r"""(?<![\w$\\])#[^\n]*|"(?:\\.|[^"\\])*"|'[^'\n]*'""", re.S)
#: JS · TS 의 주석 · 문자열 · 템플릿 · 정규식 글자
JS_SKIPPED = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|`(?:\\.|[^`\\])*`"""
                        r"""|(?:(?<=[(,=:\[!&|?{};>])|(?<=return))[ \t]*/(?![/*])(?:\\.|\[(?:\\.|[^\]\\\n])*\]|[^/\\\[\n])+/""", re.S)
JS_TOKEN = re.compile(r"[A-Za-z_$][\w$]*|\?\.|\.\.\.|\S")


def _iterate_python_identifiers(text: str) -> Iterator[str]:
    list_token = [token for token in tokenize.generate_tokens(io.StringIO(text).readline) if token.type in (tokenize.NAME, tokenize.OP)]
    for index, token in enumerate(list_token):
        if token.type != tokenize.NAME:
            continue
        if index == 0 or list_token[index - 1].string != "." or (index + 1 < len(list_token) and list_token[index + 1].string in ("=", ":")):
            yield token.string


def _iterate_js_identifiers(text: str) -> Iterator[str]:
    list_token = JS_TOKEN.findall(JS_SKIPPED.sub(" ", text))
    list_open: list[str] = []
    for index, token in enumerate(list_token):
        if token in ("(", "[", "{"):
            list_open.append(token)
        elif token in (")", "]", "}") and list_open:
            list_open.pop()
        if not (token[0].isalpha() or token[0] in "_$"):
            continue
        previous = list_token[index - 1] if index else ""
        following = "".join(list_token[index + 1:index + 3])
        member = previous in (".", "?.")
        key = list_open[-1:] == ["{"] and previous in ("{", ",", ";", "}", "readonly") and following.startswith((":", "?:"))
        if not (member or key):
            yield token


def collect_identifiers(path: str, text: str) -> list[str]:
    """스크립트 · 도구 파일의 식별자(나온 차례, 겹침 없음) — 주석 · 문자열 글은 뺀다. 남의 칸 이름이 오는 자리(`x.name` 접근, JS 의 `{ name: … }` 속성 이름)는
    바깥 API(VS Code · LSP · clang AST · libclang)의 철자라 뺀다(그 자리의 대입 `self.name = …` 은 본다)."""
    if path.endswith(".py"):
        return list(dict.fromkeys(_iterate_python_identifiers(text)))
    if path.endswith(TOOL_SOURCE_SUFFIXES):
        return list(dict.fromkeys(_iterate_js_identifiers(text)))
    return list(dict.fromkeys(re.findall(r"[A-Za-z_]\w*", SCRIPT_SKIPPED.sub(" ", text))))


def split_lower_words(name: str, category: str) -> list[str]:
    """낱말 표의 열쇠 — `split_words` 의 낱말을 숫자에서 다시 가르고(`Vector3D` → vector · d) 소문자로, 숫자만인 마디와 한 글자는 뺀다."""
    words: list[str] = []
    for word in split_words(name, function=category == "function"):
        words.extend(piece.lower() for piece in LETTERS.findall(word) if len(piece) > 1)
    while category != "function" and len(words) > 1 and words[0] in PARAMETER_PREFIXES:   # 출력 인자 머리(`outbChanged` · `inoutListCrumb`)
        words = words[1:]
    return words


def is_external_name(name: str, patterns: Sequence[re.Pattern]) -> bool:
    return any(pattern.match(name) for pattern in patterns)


def list_file_names(path: str, text: str) -> list[tuple[str, str]]:
    """파일 하나가 선언한 (종류, 이름) — C++ 은 @p text 가 주석 · 문자열을 지운 글(전처리 줄은 둔 것)이다."""
    if path.startswith(CODE_ROOTS) and path.endswith(ENGINE_CPP_SUFFIXES):
        return collect_declarations(text)
    if _is_script(path):
        return collect_script_declarations(path, text)
    if _is_tool_script(path):
        return [(category, name) for category, name in collect_script_declarations(path, text) if category != "type"]
    return [("function", name) for name in CMAKE_FUNCTION.findall(text)]


def declares_names(path: str) -> bool:
    """`list_file_names` 로 볼 파일 — Source C++, 스크립트, cmake 밖의 CMake(받아 온 포트 제외)."""
    return ((path.startswith(CODE_ROOTS) and path.endswith(ENGINE_CPP_SUFFIXES)) or _is_script(path) or _is_tool_script(path) or path == "CMakeLists.txt"
            or (is_cmake_path(path) and path.startswith(tuple(root + "/" for root in CMAKE_OUTSIDE_ROOTS)) and FOREIGN_CMAKE_PART not in path.split("/")))


def _is_script(path: str) -> bool:
    return path.startswith(tuple(root + "/" for root in SCRIPT_ROOTS)) and (path.endswith(SCRIPT_EXTENSIONS) or path.endswith("CMakeLists.txt"))


def _is_tool_script(path: str) -> bool:
    return path.startswith(TOOL_ROOT) and path.endswith(".py")


def is_shader_path(path: str) -> bool:
    return path.startswith(("Content/", SOURCE_ROOT)) and is_shader_source(path)


def list_path_names(path: str) -> list[tuple[str, str]]:
    """경로의 (file · folder, 이름) — Source 의 모든 파일, 셰이더, 스크립트, 애드온의 패키지 폴더 · 모듈 파일.
    콘텐츠 셰이더는 에셋 id 의 마디를 본다(종류 폴더 `resource` 와 게임 폴더는 배치 표가 정한 이름이다). 생성 셰이더의 파일 이름 끝 내용 해시는 낱말이 아니라 뗀다."""
    if is_shader_path(path):
        asset_id = LAYOUT.find_asset_id(path)
        list_name = collect_path_names(asset_id, 0) if asset_id is not None else collect_path_names(path)
        return [(category, GENERATED_SHADER_HASH.sub("", name) if category == "file" else name) for category, name in list_name]
    if path.startswith(CODE_ROOTS):
        return collect_path_names(path)
    if _is_tool_script(path):
        return collect_path_names(path, 3)   # `Tools/DCC/<프로그램>/` 아래만 — 프로그램 폴더 이름(Blender)은 바깥 것이다
    if _is_script(path):
        return [(category, name) for category, name in collect_path_names(path, 2 if path.startswith((".claude/", SCRIPT_TEST_ROOT)) else 1) if name != "CMakeLists"]
    return []


def iterate_names(project_root: Path, scope: LintScope) -> Iterator[tuple[str, str, str]]:
    """범위 안의 (종류, 이름, 파일) — 선언과 경로 이름."""
    for path, text in read_texts(project_root, [path for path in scope.list_file if declares_names(path)]):
        code = strip_comments_and_strings(text) if path.endswith(ENGINE_CPP_SUFFIXES) else text
        for category, name in list_file_names(path, code):
            yield category, name, path
    for path in scope.list_file:
        for category, name in list_path_names(path):
            yield category, name, path
