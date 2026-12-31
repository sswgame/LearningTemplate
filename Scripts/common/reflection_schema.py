"""
Scripts/common/reflection_schema.py

C++ 선언의 글에서 읽는 리플렉션 스키마 — 형식 · 바탕 · 칸 · 열거형. 개명 · 데이터 이전 · 데이터 이름 검사(`source_edit`)와 카탈로그 키 표 생성(`generators`)이 쓴다.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from functools import cached_property
from typing import Callable, Iterator, Mapping, Sequence

from common.cpp_text import STATE_ONLY_PROPERTY, find_macro_match, iter_property_list_macros, match_brace, match_paren, strip_comments_and_strings


# ------------------------------------------------------------------------------
# C++ 선언에서 리플렉션 스키마(형식 · 바탕 · 칸 · 열거형)를 읽는다. 빌드 산출물 없이 개명 · 데이터 이전 · 데이터 이름 검사가 쓴다.
#
# ReflectionParser 의 산출물은 빌드해야 생기고 고치는 중인 선언과 어긋나므로 글을 직접 읽는다. 아는 꼴은 `REFLECT` · `ENUM` 다음의 형식 머리와
# `PROPERTY(...)` 다음의 멤버 선언(`Name = "x"` 를 적은 접근자 함수 포함), 목록 매크로가 낸 열거자 · 칸(`<목록>( <줄 매크로> )`)이다.
# ------------------------------------------------------------------------------
MARKER = re.compile(r"^[ \t]*(?:REFLECT|ENUM)\s*\(", re.M)
NOT_DATA_TYPE = re.compile(r"(?:^|,)\s*(?:DevReflect|Value)\s*(?:[,=]|$)")   # 표지 괄호 안의 지정자 — 데이터에 원소로 적히지 않는 형식
TYPE_HEAD = re.compile(r"\s*(?:template\s*<[^>]*>\s*)?(struct|class|enum(?:\s+class|\s+struct)?)\s+"
                       r"(?:(?:SW_\w+|alignas\s*\([^()]*\)|\[\[[^\]]*\]\])\s+)*(\w+)\s*(?:final\s*)?(?::(?!:)\s*([^{;]+?))?\s*\{")
PROPERTY_OPEN = re.compile(r"\bPROPERTY\s*\(")
FLATTEN_PROPERTY = re.compile(r"\bPROPERTY\s*\(\s*Flatten\s*\)\s*(?:\w+::)*(\w+)\s+\w+")   # 안에 선언한 구조체의 칸을 이 형식의 칸으로 펼치는 멤버
FIELD_DECL = re.compile(r"\s*([\w:<>,\s*&()]+?[\s*&>])\s*([A-Za-z_]\w*)\s*(?=[{=;\[:]|SW_)")   # `타입 이름` 뒤에 초기값 · 배열 · 비트필드 · 스레드 주석 · 끝
ACCESSOR_DECL = re.compile(r"\s*([\w:<>,\s*&]+?[\s*&>])\s*([A-Za-z_]\w*)\s*\(")   # `Name = "x"` 를 적은 접근자 함수 칸
EXPLICIT_NAME = re.compile(r'\bName\s*=\s*"([^"]+)"')
ALIAS_NAME = re.compile(r'\bAlias\s*=\s*"([^"]+)"')
REPEATED_FORM = re.compile(r"\bXMLForm\s*=\s*Repeated\b")
ITEM_ELEMENT = re.compile(r'\bItemElement\s*=\s*"([^"]+)"')
INHERIT_KEY = re.compile(r"\bInheritKey\b")
FLAG_USE = re.compile(r'\bFlagUse\s*=\s*"([^"]*)"')
PAREN_GROUP = re.compile(r"\([^()]*\)")
CONTAINER_TYPE = re.compile(r"\b(?:vector|array|deque|list|set|map|unordered_set|unordered_map|\w+Vector|\w+Map)\s*<")


def make_serialized_name(member: str) -> str:
    """멤버 이름의 XML 속성 · JSON 키 이름 — `XMLFields::getAttributeName`(Source/Engine/Data/Serialization/XML/XMLFields.cpp) ·
    `ReflectionNameUtil::makePropertyAttributeName`(Core/ReflectionSchema/ReflectionConstants.h)과 같은 규칙이다. 규칙을 바꾸면 그 함수와 여기를 함께 고친다."""
    if not member.startswith("_"):
        return member
    name = member[1:]
    if len(name) > 1 and name[0] == "b" and "A" <= name[1] <= "Z":
        return name[1].lower() + name[2:]
    return name


@dataclass(frozen=True)
class Field:
    """`PROPERTY` 칸 하나. `member` 는 C++ 식별자, `name` 은 리플렉션 이름(`Name = "x"` 를 적었으면 그것)이다."""

    member: str
    name: str
    cpp_type: str
    alias: tuple[str, ...] = ()
    explicit: bool = False
    item_element: str = "item"   # 감싼 목록의 줄 이름(`ItemElement`). 부모 아래 바로 되풀이하는 목록(`XMLForm = Repeated`)은 빈 글이다
    inherit_key: bool = False   # `PROPERTY( InheritKey )` — 파일 상속이 목록 원소를 짝짓는 열쇠
    is_array: bool = False   # C 배열 칸(`T _arr[N]`) — `cpp_type` 은 원소 형식이다
    flag_use: str = ""   # `PROPERTY( FlagUse = "Read" )` — `FlagName` 칸이 코드에서 하는 일(플래그 짝 검사)

    @property
    def data_names(self) -> tuple[str, ...]:
        """데이터에 적힐 수 있는 이름 — 리플렉션 직렬화기(`XMLSerializer`)는 `name`, 속성 스키마 읽기(`XMLFields`)는 머리를 뗀 이름이다."""
        return (self.name, self.name if self.explicit else make_serialized_name(self.member), *self.alias)

    @cached_property
    def is_container(self) -> bool:
        return CONTAINER_TYPE.search(self.cpp_type) is not None

    @cached_property
    def item_type(self) -> str:
        """값의 형식 이름(이름공간 · `const` · 포인터를 뗀 것). 컨테이너 · `optional` 이면 마지막 형식 인자의 것이다."""
        text = self.cpp_type
        while "<" in text and (CONTAINER_TYPE.search(text) or re.match(r"\s*(?:\w+::)*optional\s*<", text)):
            text = re.split(r",(?![^<]*>)", text[text.find("<") + 1:text.rfind(">")])[-1]
        if "<" in text and not re.match(r"\s*(?:\w+::)*(?:unique_ptr|shared_ptr)\s*<", text):
            return ""   # `AssetRef<T>` · `CatalogKey<T>` 는 참조 글이지 T 를 품지 않는다
        words = re.findall(r"[A-Za-z_]\w*", text)
        return next((word for word in reversed(words) if word != "const"), "")


@dataclass
class ReflectedType:
    name: str
    path: str
    bases: list[str]
    fields: list[Field] = field(default_factory=list)
    body: tuple[int, int] = (0, 0)   # 선언 글에서 `{` 와 `}` 의 자리(형식 안만 고치는 개명용)
    flattened: list[str] = field(default_factory=list)   # `PROPERTY( Flatten )` 멤버의 형식 — 그 칸은 `fields` 에 이 형식의 칸으로도 들어 있다(리플렉션과 같다)


@dataclass
class ReflectedEnum:
    name: str
    path: str
    values: list[str]
    body: tuple[int, int] = (0, 0)
    lists: tuple[tuple[str, int], ...] = ()   # 열거자를 내는 목록 매크로(이름, 열거자 칸의 번호) — 값 개명이 목록 줄을 고친다


class Schema:
    def __init__(self) -> None:
        self.types: dict[str, ReflectedType] = {}
        self.enums: dict[str, ReflectedEnum] = {}
        self._field_cache: dict[tuple[str, str, bool], tuple[ReflectedType, Field] | None] = {}   # 다 읽은 뒤에만 묻는다

    @cached_property
    def field_names(self) -> frozenset[str]:
        """어느 형식이든 칸이 데이터에 적힐 수 있는 이름(소문자)."""
        return frozenset(name.lower() for reflected in self.types.values() for item in reflected.fields for name in item.data_names)

    @cached_property
    def member_names(self) -> frozenset[str]:
        """어느 형식이든 칸의 리플렉션 이름."""
        return frozenset(item.name for reflected in self.types.values() for item in reflected.fields)

    def chain(self, type_name: str) -> Iterator[ReflectedType]:
        """@p type_name 과 그 바탕 형식(가까운 것부터)."""
        list_pending, set_seen = [type_name], set()
        while list_pending:
            name = list_pending.pop(0)
            if name in set_seen or name not in self.types:
                continue
            set_seen.add(name)
            yield self.types[name]
            list_pending += self.types[name].bases

    def find_field(self, type_name: str, data_name: str, ignore_case: bool = True) -> tuple[ReflectedType, Field] | None:
        """데이터 이름 @p data_name 의 칸과 그것을 선언한 형식. 런타임의 이름 대조(`XMLNode::isSameName`)는 대소문자를 가리지 않는다."""
        key = (type_name, data_name, ignore_case)
        if key not in self._field_cache:
            wanted = data_name.lower() if ignore_case else data_name
            self._field_cache[key] = next(((owner, item) for owner in self.chain(type_name) for item in owner.fields
                                           if any((name.lower() if ignore_case else name) == wanted for name in item.data_names)), None)
        return self._field_cache[key]


def read_schema(map_source: Mapping[str, str], map_shared_list: Mapping[str, str] | None = None) -> Schema:
    """소스 글(저장소 기준 경로 → 글)에서 스키마를 읽는다. 같은 형식 이름이 둘이면 먼저 읽은 것이다(데이터의 원소 이름이 그 둘을 못 가른다).

    개발 전용 반사(`REFLECT( DevReflect )`)와 값 하나로 싣는 형식(`REFLECT( Value )`)은 칸을 가진 데이터 형식이 아니라 넣지 않는다. 앞의 것은 런타임도 이름으로 찾지 않고(`TypeDescFlag::DevReflect`),
    뒤의 것은 내장 형식처럼 글 하나로 적힌다(`TypeInfo::isStruct`).

    `map_shared_list` 는 C++ 와 셰이더가 함께 읽는 목록 파일(.hlsli)의 글이다. 열거자를 그 목록으로 내는 열거형(엔진 상수 · 텍스처 역할)을 편다.
    """
    schema = Schema()
    list_shared_code: list[str] | None = None

    def find_shared_list(name: str) -> tuple[list[str], str] | None:
        nonlocal list_shared_code
        if list_shared_code is None:   # 목록이 같은 파일에 없는 열거형을 처음 만났을 때만 지운다
            list_shared_code = [strip_comments_and_strings(text) for text in (map_shared_list or {}).values()]
        return next((found for code in list_shared_code if name in code and (found := _find_macro(code, name))), None)

    for path in sorted(map_source):
        raw = map_source[path]
        if "REFLECT" not in raw and "ENUM" not in raw:
            continue
        code = strip_comments_and_strings(raw)
        list_marked = []   # (표지 괄호, 형식 머리, 몸통)
        for marker in MARKER.finditer(code):
            close = match_paren(code, marker.end() - 1)
            head = TYPE_HEAD.match(code, close + 1)
            if head is not None:
                list_marked.append(((marker.end(), close), head, (head.end() - 1, match_brace(code, head.end() - 1))))
        for marker_span, head, body in list_marked:
            if NOT_DATA_TYPE.search(code[marker_span[0]:marker_span[1]]):
                continue
            category, name, bases = head.group(1), head.group(2), head.group(3) or ""
            if category.startswith("enum"):
                expanded, list_use = _expand_list_macros(code[body[0] + 1:body[1]], code, find_shared_list)
                schema.enums.setdefault(name, ReflectedEnum(name, path, _read_values(expanded), body, tuple(list_use)))
                continue
            list_base = [re.sub(r"<.*", "", part.split()[-1]).split("::")[-1] for part in bases.split(",") if part.strip()]
            map_nested = {nested.group(2): other for _, nested, other in list_marked if body[0] < other[0] and other[1] < body[1]}   # 안에 선언한 형식의 칸은 그 형식의 것이다
            list_flattened = [match.group(1) for match in FLATTEN_PROPERTY.finditer(code, *body) if not _is_nested(match.start(), map_nested)]
            schema.types.setdefault(name, ReflectedType(name, path, list_base, _read_members(raw, code, body, map_nested), body, list_flattened))
    return schema


def _find_macro(code: str, name: str) -> tuple[list[str], str] | None:
    """`#define <name>( 매개변수 … ) 몸통`(줄 이음 포함)의 매개변수 이름들과 몸통. 그 파일에 없으면 None."""
    match = find_macro_match(code, name)
    return None if match is None else ([parameter.strip() for parameter in match.group(1).split(",")], match.group(2))


def _split_row_columns(code: str, start: int, end: int) -> list[tuple[int, int]]:
    """목록 줄 `X( 칸, 칸, … )` 의 괄호 안 [@p start, @p end) 를 칸마다의 구간으로 가른다. 칸 안의 괄호(값 식) 속 쉼표는 칸을 가르지 않는다."""
    depth, list_span, column_start = 0, [], start
    for index in range(start, end):
        char = code[index]
        depth += (char == "(") - (char == ")")
        if char == "," and depth == 0:
            list_span.append((column_start, index))
            column_start = index + 1
    return [*list_span, (column_start, end)]


def _expand_list_macros(body: str, code: str, find_shared_list: Callable[[str], tuple[list[str], str] | None]) -> tuple[str, list[tuple[str, int]]]:
    """열거 몸통의 목록 매크로 호출 `<목록>( <줄 매크로> )` 를 열거자 이름으로 편다. (편 글, 편 목록마다 (목록 이름, 열거자 칸의 번호)).

    열거 옆 목록 매크로 하나에서 열거자와 표를 함께 내는 꼴(목록 `#define <목록>( X ) X( 이름, … ) …` 과 줄 매크로 `#define <줄 매크로>( id, … ) id,`)은
    몸통에 열거자 글자가 없다. 펴지 않으면 데이터가 적은 값이 모두 "그 열거형의 값이 아니다" 로 걸린다. 줄 매크로는 같은 파일에서,
    목록은 같은 파일이나 셰이더와 함께 읽는 목록 파일(`find_shared_list`)에서 찾는다. 못 찾으면 펴지 않는다.
    """
    def expand(use: re.Match[str]) -> str:
        rows, entry = _find_macro(code, use.group(1)) or find_shared_list(use.group(1)), _find_macro(code, use.group(2))
        emitted = re.match(r"\s*([A-Za-z_]\w*)", entry[1]) if entry else None
        if rows is None or entry is None or emitted is None or emitted.group(1) not in entry[0] or len(rows[0]) != 1:
            return use.group()
        index = entry[0].index(emitted.group(1))   # 줄 매크로가 열거자로 내는 칸
        list_use.append((use.group(1), index))
        list_name = []
        for row in re.finditer(r"\b" + re.escape(rows[0][0]) + r"\s*\(", rows[1]):
            list_column = _split_row_columns(rows[1], row.end(), match_paren(rows[1], row.end() - 1))
            if index < len(list_column):
                list_name.append(rows[1][slice(*list_column[index])].strip())
        return ", ".join(list_name) + ","
    list_use: list[tuple[str, int]] = []
    return re.sub(r"\b([A-Z][A-Z0-9_]*)\s*\(\s*([A-Z][A-Z0-9_]*)\s*\)", expand, body), list_use


def rename_list_macro_enumerator(text: str, list_use: Sequence[tuple[str, int]], old: str, new: str) -> str:
    """목록 매크로로 낸 열거자 @p old 를 @p new 로 바꾼다 — @p text 가 정의한 목록(`#define <목록>( X ) X( 이름, … )`)의 열거자 칸만 고친다.

    열거 몸통에는 열거자 글자가 없어(`<목록>( <줄 매크로> )`) 몸통만 고치는 값 개명이 목록 줄을 남겼다. 목록은 열거형의 헤더나 셰이더와 함께 읽는 목록 파일에 있다.
    다른 칸에 적힌 같은 낱말(다른 열거형의 값 · 형식 이름)은 건드리지 않는다. @p list_use 는 `ReflectedEnum.lists` 다.
    """
    code = strip_comments_and_strings(text)   # 같은 길이다 — 주석 · 글 안의 괄호 · 쉼표를 건너뛴다
    list_span: list[tuple[int, int]] = []
    for name, index in list_use:
        macro = find_macro_match(code, name) if name in code else None
        if macro is None or "," in macro.group(1):
            continue
        for row in re.finditer(r"\b" + re.escape(macro.group(1).strip()) + r"\s*\(", code[macro.start(2):macro.end(2)]):
            open_index = macro.start(2) + row.end() - 1
            list_column = _split_row_columns(code, open_index + 1, match_paren(code, open_index))
            if index < len(list_column) and (found := re.fullmatch(r"(\s*)" + re.escape(old) + r"\s*", code[slice(*list_column[index])])):
                start = list_column[index][0] + len(found.group(1))
                list_span.append((start, start + len(old)))
    for start, end in sorted(list_span, reverse=True):
        text = text[:start] + new + text[end:]
    return text


def _read_values(body: str) -> list[str]:
    """열거자 이름. 전처리 줄을 지우고, `ENUMERATOR( … )` 같은 괄호 안(쉼표 · `=` 가 든다)을 먼저 지운다."""
    body = re.sub(r"^[ \t]*#(?:\\\r?\n|[^\r\n])*", " ", body, flags=re.M)
    count = 1
    while count:
        body, count = PAREN_GROUP.subn(" ", body)
    return [match.group(1) for part in body.split(",") if (match := re.match(r"\s*([A-Za-z_]\w*)", part))]


def _is_nested(position: int, map_nested: Mapping[str, tuple[int, int]]) -> bool:
    return any(start < position < end for start, end in map_nested.values())


def _read_members(raw: str, code: str, body: tuple[int, int], map_nested: Mapping[str, tuple[int, int]]) -> list[Field]:
    list_field = _read_declared_members(raw, code, body, map_nested)
    # 열거자와 그 값을 든 칸을 한 목록에서 내는 형식(`AutomationExpectParams` 의 비교 칸)은 펴야 데이터가 적은 그 칸이 선언에 있다.
    expanded = "\n".join(rows for _, _, rows in iter_property_list_macros(raw, code, *body))
    if expanded:
        list_field += _read_declared_members(expanded, strip_comments_and_strings(expanded), (0, len(expanded)))
    return list_field


def _read_declared_members(raw: str, code: str, body: tuple[int, int], map_nested: Mapping[str, tuple[int, int]] = {}) -> list[Field]:
    """몸통 @p body 의 칸. @p map_nested 는 그 안에 선언한 형식의 이름 → 몸통이다. 펼친 구조체(`PROPERTY( Flatten )`)의 칸은 그 멤버 자리에 들어간다."""
    list_field = []
    for match in PROPERTY_OPEN.finditer(code, body[0], body[1]):
        if STATE_ONLY_PROPERTY.match(code, match.start()) or _is_nested(match.start(), map_nested):
            continue
        if flattened := FLATTEN_PROPERTY.match(code, match.start()):   # 안에 선언하지 않은 형식은 ReflectionParser 가 거절한다(ERRORFlattenNotOwnStruct)
            inner = map_nested.get(flattened.group(1))
            if inner is not None:
                list_field += _read_members(raw, code, inner, {name: other for name, other in map_nested.items() if inner[0] < other[0] and other[1] < inner[1]})
            continue
        close = match_paren(code, match.end() - 1)
        arguments = raw[match.end():close]
        named = EXPLICIT_NAME.search(arguments)
        item_element = ITEM_ELEMENT.search(arguments)
        declaration = FIELD_DECL.match(code, close + 1) or (ACCESSOR_DECL.match(code, close + 1) if named else None)
        if declaration is None:
            continue
        member = declaration.group(2)
        flag_use = FLAG_USE.search(arguments)
        list_field.append(Field(member, named.group(1) if named else member, " ".join(declaration.group(1).split()),
                                tuple(ALIAS_NAME.findall(arguments)), named is not None,
                                "" if REPEATED_FORM.search(arguments) else item_element.group(1) if item_element else Field.item_element,
                                INHERIT_KEY.search(code, match.end(), close) is not None, code.startswith("[", declaration.end()),
                                flag_use.group(1) if flag_use else ""))
    return list_field
