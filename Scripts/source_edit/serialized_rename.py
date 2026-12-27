"""
Scripts/source_edit/serialized_rename.py

데이터에 적힌 리플렉션 이름 고치기 — 글자 자리를 지닌 데이터 문서 읽기, C++ 선언에서 읽는 리플렉션 스키마, 그것으로 찾는 데이터 속 이름의 개명 이전.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from functools import cached_property
from pathlib import Path
from typing import Callable, Collection, Iterable, Iterator, Mapping, Sequence

from common.cpp_text import CPP_COMMENT, STATE_ONLY_PROPERTY, match_brace, match_paren, strip_comments_and_strings
from common.project_paths import CODE_ROOTS


# ------------------------------------------------------------------------------
# 데이터 문서(XML · JSON)를 글자 자리를 지닌 나무로 읽는다. 고칠 때 이름 글자만 바꿔 주석 · 서식 · 상속 표기를 그대로 둔다.
#
# 파서로 읽어 다시 쓰면 주석 · 속성 줄 맞춤이 사라지므로 자리만 적는다. JSON 객체도 같은 나무다. 키는 속성이고 객체 값은 그 키 이름의 자식이다.
# ------------------------------------------------------------------------------
Span = tuple[int, int]

XML_TOKEN = re.compile(r"<!--.*?-->|<!\[CDATA\[.*?\]\]>|<\?.*?\?>|<!DOCTYPE[^>]*>"
                       r"|<(?P<close>/)?(?P<tag>[A-Za-z_][\w.:-]*)(?P<attrs>(?:\s+[\w.:-]+\s*=\s*(?:\"[^\"]*\"|'[^']*'))*)\s*(?P<empty>/)?>", re.S)
XML_ATTRIBUTE = re.compile(r"(?P<name>[\w.:-]+)\s*=\s*(?:\"(?P<value>[^\"]*)\"|'(?P<single>[^']*)')")
JSON_TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|(?P<string>"(?:\\.|[^"\\])*")|(?P<punct>[{}\[\]:,])|(?P<scalar>[^\s{}\[\]:,"/\ufeff]+)', re.S)


@dataclass
class Attribute:
    name: str
    name_span: Span
    value_spans: list[Span] = field(default_factory=list)


@dataclass
class Element:
    tag: str
    tag_spans: list[Span]
    position: int
    attributes: list[Attribute] = field(default_factory=list)
    children: list[Element] = field(default_factory=list)
    text_spans: list[Span] = field(default_factory=list)
    parent: Element | None = field(default=None, repr=False, compare=False)

    def iterate(self) -> Iterator[Element]:
        yield self
        for child in self.children:
            yield from child.iterate()


def _parse_xml(text: str) -> Element | None:
    """@p text 의 루트 원소. 원소가 없거나 짝이 맞지 않으면 None 이다."""
    root: Element | None = None
    list_open: list[Element] = []
    text_start = 0
    for match in XML_TOKEN.finditer(text):
        if list_open and text[text_start:match.start()].strip():
            list_open[-1].text_spans.append((text_start, match.start()))
        text_start = match.end()
        if match.group("tag") is None:
            continue
        if match.group("close"):
            if not list_open or list_open[-1].tag != match.group("tag"):
                return None
            list_open.pop().tag_spans.append(match.span("tag"))
            continue
        element = Element(match.group("tag"), [match.span("tag")], match.start())
        start = match.start("attrs")
        for attribute in XML_ATTRIBUTE.finditer(match.group("attrs")):
            group = "value" if attribute.group("value") is not None else "single"
            element.attributes.append(Attribute(attribute.group("name"), (start + attribute.start("name"), start + attribute.end("name")),
                                                [(start + attribute.start(group), start + attribute.end(group))]))
        if list_open:
            element.parent = list_open[-1]
            list_open[-1].children.append(element)
        elif root is None:
            root = element
        if not match.group("empty"):
            list_open.append(element)
    return None if list_open else root


def _parse_json(text: str, root_tag: str) -> Element | None:
    """@p text 의 루트 객체를 원소 @p root_tag 로. 객체 · 배열이 아니거나 깨졌으면 None 이다."""
    list_token = [match for match in JSON_TOKEN.finditer(text) if match.lastgroup is not None]
    index = 0

    def read_value(element: Element, attribute: Attribute | None, key: str) -> None:
        nonlocal index
        token = list_token[index]
        index += 1
        value = token.group()
        if value == "{":
            child = element
            if attribute is not None:   # 루트가 아닌 객체는 그 키 이름의 자식이다
                child = Element(key, [], token.start(), parent=element)
                element.children.append(child)
            while list_token[index].group() != "}":
                name = list_token[index]
                item = Attribute(name.group()[1:-1], (name.start() + 1, name.end() - 1))
                child.attributes.append(item)
                index += 2   # 키와 `:`
                read_value(child, item, item.name)
                if list_token[index].group() == ",":
                    index += 1
            index += 1
        elif value == "[":
            while list_token[index].group() != "]":
                read_value(element, attribute or Attribute(key, (0, 0)), key)
                if list_token[index].group() == ",":
                    index += 1
            index += 1
        elif attribute is not None:
            attribute.value_spans.append((token.start() + 1, token.end() - 1) if value.startswith('"') else token.span())

    root = Element(root_tag, [], 0)
    if not list_token or list_token[0].group() not in "{[":
        return None
    try:
        read_value(root, None, root_tag)
    except IndexError:
        return None
    return root


def _apply_edits(text: str, list_edit: list[tuple[Span, str]]) -> str:
    for (start, end), replacement in sorted(set(list_edit), reverse=True):
        text = text[:start] + replacement + text[end:]
    return text


# ------------------------------------------------------------------------------
# C++ 선언에서 리플렉션 스키마(형식 · 바탕 · 칸 · 열거형)를 읽는다. 빌드 산출물 없이 개명 · 데이터 이전 · 데이터 이름 검사가 쓴다.
#
# ReflectionParser 의 산출물은 빌드해야 생기고 고치는 중인 선언과 어긋나므로 글을 직접 읽는다. 아는 꼴은 `REFLECT` · `ENUM` 다음의 형식 머리와
# `PROPERTY(...)` 다음의 멤버 선언(`Name = "x"` 를 적은 접근자 함수 포함), 목록 매크로가 낸 열거자 · 칸(`<목록>( <줄 매크로> )`)이다.
# ------------------------------------------------------------------------------
MARKER = re.compile(r"^[ \t]*(?:REFLECT|ENUM)\s*\(", re.M)
TYPE_HEAD = re.compile(r"\s*(?:template\s*<[^>]*>\s*)?(struct|class|enum(?:\s+class|\s+struct)?)\s+"
                       r"(?:(?:SW_\w+|alignas\s*\([^()]*\)|\[\[[^\]]*\]\])\s+)*(\w+)\s*(?:final\s*)?(?::(?!:)\s*([^{;]+?))?\s*\{")
PROPERTY_OPEN = re.compile(r"\bPROPERTY\s*\(")
LIST_MACRO_USE = re.compile(r"\b([A-Z][A-Z0-9_]*)\s*\(\s*([A-Z][A-Z0-9_]*)\s*\)")   # `<목록>( <줄 매크로> )`
MACRO_PARAMETER = re.compile(r"((?<!#)#(?!#)\s*)?\b([A-Za-z_]\w*)\b")   # 앞의 `#` 하나는 글로 만들기다(`##` 는 잇기)
FIELD_DECL = re.compile(r"\s*([\w:<>,\s*&()]+?[\s*&>])\s*([A-Za-z_]\w*)\s*(?=[{=;\[:]|SW_)")   # `타입 이름` 뒤에 초기값 · 배열 · 비트필드 · 스레드 주석 · 끝
ACCESSOR_DECL = re.compile(r"\s*([\w:<>,\s*&]+?[\s*&>])\s*([A-Za-z_]\w*)\s*\(")   # `Name = "x"` 를 적은 접근자 함수 칸
EXPLICIT_NAME = re.compile(r'\bName\s*=\s*"([^"]+)"')
ALIAS_NAME = re.compile(r'\bAlias\s*=\s*"([^"]+)"')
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
        for marker in MARKER.finditer(code):
            head = TYPE_HEAD.match(code, match_paren(code, marker.end() - 1) + 1)
            if head is None:
                continue
            kind, name, bases = head.group(1), head.group(2), head.group(3) or ""
            body = (head.end() - 1, match_brace(code, head.end() - 1))
            if kind.startswith("enum"):
                expanded, list_use = _expand_list_macros(code[body[0] + 1:body[1]], code, find_shared_list)
                schema.enums.setdefault(name, ReflectedEnum(name, path, _read_values(expanded), body, tuple(list_use)))
                continue
            list_base = [re.sub(r"<.*", "", part.split()[-1]).split("::")[-1] for part in bases.split(",") if part.strip()]
            schema.types.setdefault(name, ReflectedType(name, path, list_base, _read_members(raw, code, body), body))
    return schema


def _find_macro_match(code: str, name: str) -> re.Match[str] | None:
    """`#define <name>( 매개변수 … ) 몸통`(줄 이음 포함). 묶음 1 은 매개변수 글, 묶음 2 는 몸통이다."""
    return re.search(r"^[ \t]*#[ \t]*define[ \t]+" + re.escape(name) + r"[ \t]*\(([^()]*)\)((?:\\\r?\n|[^\r\n])*)", code, re.M)


def _find_macro(code: str, name: str) -> tuple[list[str], str] | None:
    """`#define <name>( 매개변수 … ) 몸통`(줄 이음 포함)의 매개변수 이름들과 몸통. 그 파일에 없으면 None."""
    match = _find_macro_match(code, name)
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
        macro = _find_macro_match(code, name) if name in code else None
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


def _split_macro_arguments(raw: str, code: str) -> list[str]:
    """매크로 호출의 인자 글 @p raw 를 쉼표로 가른다. 괄호 안의 쉼표는 가르지 않고, 글 안의 쉼표 · 괄호는 @p code(글을 지운 같은 길이의 글)로 건너뛴다."""
    depth, start, parts = 0, 0, []
    for index, char in enumerate(code):
        depth += (char in "([{") - (char in ")]}")
        if char == "," and depth == 0:
            parts.append(raw[start:index].strip())
            start = index + 1
    return [*parts, raw[start:].strip()]


def _expand_member_macros(raw: str, code: str, body: tuple[int, int]) -> str:
    """형식 몸통의 목록 매크로 호출 `<목록>( <줄 매크로> )` 가운데 줄 매크로가 `PROPERTY` 칸을 내는 것을 줄마다 편 선언 글.

    열거자와 그 값을 든 칸을 한 목록에서 내는 형식(`AutomationExpectParams` 의 비교 칸)은 몸통에 칸 선언 글자가 없다. 펴지 않으면 데이터가 적은
    그 칸이 모두 "선언에 없는 이름" 으로 걸린다. 목록 · 줄 매크로는 같은 파일에서 찾는다. 줄 매크로의 `##`(잇기) · `#`(글로 만들기)만 안다.
    """
    list_text = []
    for use in LIST_MACRO_USE.finditer(code, body[0], body[1]):
        rows, entry = _find_macro_match(code, use.group(1)), _find_macro_match(code, use.group(2))
        if rows is None or entry is None or "PROPERTY" not in entry.group(2):
            continue
        list_parameter = [parameter.strip() for parameter in entry.group(1).split(",")]
        row_name = rows.group(1).strip()
        template = re.sub(r"\s*##\s*", "##", raw[entry.start(2):entry.end(2)].replace("\\\n", " ").replace("\\\r\n", " "))
        for row in re.finditer(r"\b" + re.escape(row_name) + r"\s*\(", code[rows.start(2):rows.end(2)]):
            open_index = rows.start(2) + row.end() - 1
            close_index = match_paren(code, open_index)
            list_argument = _split_macro_arguments(raw[open_index + 1:close_index], code[open_index + 1:close_index])
            map_argument = dict(zip(list_parameter, list_argument))
            list_text.append(MACRO_PARAMETER.sub(
                lambda found: found.group() if found.group(2) not in map_argument
                else (f'"{map_argument[found.group(2)]}"' if found.group(1) else map_argument[found.group(2)]), template).replace("##", ""))
    return "\n".join(list_text)


def _read_members(raw: str, code: str, body: tuple[int, int]) -> list[Field]:
    list_field = _read_declared_members(raw, code, body)
    expanded = _expand_member_macros(raw, code, body)
    if expanded:
        list_field += _read_declared_members(expanded, strip_comments_and_strings(expanded), (0, len(expanded)))
    return list_field


def _read_declared_members(raw: str, code: str, body: tuple[int, int]) -> list[Field]:
    list_field = []
    for match in PROPERTY_OPEN.finditer(code, body[0], body[1]):
        if STATE_ONLY_PROPERTY.match(code, match.start()):
            continue
        close = match_paren(code, match.end() - 1)
        arguments = raw[match.end():close]
        named = EXPLICIT_NAME.search(arguments)
        declaration = FIELD_DECL.match(code, close + 1) or (ACCESSOR_DECL.match(code, close + 1) if named else None)
        if declaration is None:
            continue
        member = declaration.group(2)
        list_field.append(Field(member, named.group(1) if named else member, " ".join(declaration.group(1).split()),
                                tuple(ALIAS_NAME.findall(arguments)), named is not None))
    return list_field


# ------------------------------------------------------------------------------
# 리플렉션 이름이 데이터에 적힌 자리를 형식 정보로 찾아 고치고(개명 이전), 읽는 곳이 없는 이름을 찾는다. 언리얼 CoreRedirects + ResavePackages 자리다.
#
# 이 저장소는 옛 이름을 런타임에 남기지 않으므로 `타입.옛칸 → 새칸` 은 도구 입력일 뿐이다. 원소의 형식은 차례대로 정한다.
# 1. 구조: 원소 이름이 형식 이름이거나, 형식이 정해진 부모의 칸 · 목록 원소다(`XMLSerializer` 문서).
# 2. 선언: 카탈로그 참조 규칙 표의 `<Element>` · `<Struct>` 줄.
# 3. 손 읽기: 그 원소를 읽는 C++ 파일이 아는 형식 가운데 원소의 이름이 모두 칸인 것(`list_reader_scope`). 갈리면 고치지 않고 자리를 알린다(`--bind`).
# ------------------------------------------------------------------------------
#: 리플렉션 데이터 문서. `Test/` 는 이전 대상이지만 이름 검사 대상은 아니다(일부러 깨진 픽스처가 있다).
DATA_SUFFIXES = (".xml", ".material", ".json")
DATA_ROOTS = ("Content/", "Config/", "Test/")
#: 손 읽기 원소의 읽기를 판정할 때 보는 코드.
READER_SUFFIXES = (".h", ".cpp", ".xxx", ".inl")
#: 파이썬 도구도 읽는 설정. 키를 조립해 읽는 것이 있어 형식이 안 정해진 원소의 `_` 이름은 읽는 곳을 판정할 수 없다.
RULE_CONFIG_ROOTS = ("Config/Build/", "Config/Verify/")
TOOL_CONFIG_ROOTS = ("Config/Dev/", *RULE_CONFIG_ROOTS)
#: 값 속의 `형식._칸` (에디터 시나리오의 `inspector.property.<형식>._칸` · 참조 규칙의 태그.속성).
QUALIFIED_MEMBER = re.compile(r"(?<![\w])([A-Za-z]\w*)\.(_[A-Za-z]\w*)")
#: 어느 형식의 칸도 아닌 공용 머리 — `XMLFields::isCommonHeaderName` · `DataInheritance` 의 속성 · 판 번호.
COMMON_NAMES = frozenset({"id", "type", "_base", "formatversion", "_schemaversion", "_op", "_before", "_after", "_if", "_when", "_comment"})
CONTAINER_ITEMS = ("item", "entry")
REFERENCE_TABLE = "data_catalog_references.xml"
INHERITANCE_TABLE = "data_catalog_inheritance.xml"
#: 값이 칸 이름인 속성 · 키(`Config/Engine/PackConfig.json` · `Config/Dev/*.json`). 상속 규칙 표는 `name` · `key` 도 그렇다.
FIELD_VALUE_KEYS = frozenset({"_field", "_keyPath", "_withinKey"})
BINDING = re.compile(r"\{\s*(?:bind|poll)\s*:")
BOUND_EXPRESSION = re.compile(BINDING.pattern + r"[^{}]*\}")
BOUND_NAME = re.compile(r"(?<![\w.])_[A-Za-z]\w*")
STRING_LITERAL = re.compile(r"""["']([A-Za-z_][\w.\-]*)["']""")
QUOTED_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.M)
#: 값 속의 `이름=값` 토큰(`_params="speed=3"`). 주소의 질의(`?a=b&c=d`)는 뺀다.
VALUE_TOKEN = re.compile(r"(?<![\w.\-?&/])([a-z]\w*)=(?=[^=])")
LOCALIZATION_FOLDER = "/localization/"   # 화면 글에는 `이름=값` 꼴의 말이 든다


def is_data_path(path: str) -> bool:
    return path.startswith(DATA_ROOTS) and path.lower().endswith(DATA_SUFFIXES)


def make_serialized_pattern(name: str, xml: bool = False) -> re.Pattern[str]:
    """코드 · 문서 글에서 직렬화 이름이 적히는 꼴만 — `이름=값` 토큰, 요소(`<name>` · `</name>`), 따옴표로 감싼 키(`"name"`). 글 속 낱말은 건드리지 않는다.
    @p xml 이면 `name = "x"` 처럼 `=` 둘레를 띄운 속성도 본다 — 코드의 `string name = "x"` 는 변수라 XML 파일에만 건다."""
    word = re.escape(name)
    spaced = rf'|(?<![\w.-]){word}(?=\s+=\s*["\'])' if xml else ""
    return re.compile(rf'(?<![\w.-]){word}(?==[^=])|(?<=<){word}(?=[\s/>])|(?<=</){word}(?=>)|(?<="){word}(?=\\?")' + spaced)


def replace_serialized_name(text: str, serialized_old: str, serialized_new: str, path: str = "") -> tuple[str, int]:
    """코드 · 문서 글의 직렬화 이름을 바꾼다. 데이터 문서는 형식을 아는 `migrate_texts` 가 고친다."""
    if serialized_old not in text:
        return text, 0
    return make_serialized_pattern(serialized_old, path.lower().endswith(".xml")).subn(lambda _: serialized_new, text)


def _parse_data(path: str, text: str) -> Element | None:
    return _parse_json(text, Path(path).stem) if path.lower().endswith(".json") else _parse_xml(text)


def _list_values(root: Element) -> Iterator[tuple[Element, str, Span]]:
    """(원소, 속성 이름 — 원소의 글이면 빈 글, 값의 자리)."""
    for element in root.iterate():
        for attribute in element.attributes:
            for span in attribute.value_spans:
                yield element, attribute.name, span
        for span in element.text_spans:
            yield element, "", span


@dataclass(frozen=True)
class Binding:
    """원소의 형식. `item_of` 가 있으면 목록 칸이고 자식이 그 형식의 원소다."""

    type_name: str = ""
    item_of: Field | None = None
    is_foreign: bool = False   # `--bind =-` — 어느 형식의 칸도 아니다


@dataclass(frozen=True)
class Rename:
    """이전 하나. `targets` 는 그 칸을 선언한 형식(열거형 값 개명이면 열거형)이고 `names` 는 데이터의 옛 이름 → 새 이름이다.
    `member` 는 옛 C++ 멤버 이름이고, `sole` 은 그 이름을 가진 칸이 모두 대상이라 값으로 적은 칸 이름(바인딩 식 등)도 바꿔도 된다는 뜻이다."""

    targets: frozenset[str]
    names: Mapping[str, str]
    enum: bool = False
    member: str = ""
    sole: bool = False


@dataclass
class Result:
    list_edit: list[tuple[Span, str]] = field(default_factory=list)
    list_unresolved: list[tuple[int, str]] = field(default_factory=list)   # (자리, 설명)
    list_mention: list[tuple[int, str]] = field(default_factory=list)      # 바꾸지 않고 알리는 옛 이름
    skipped: int = 0


def make_field_rename(schema: Schema, old: str, new: str, owners: Collection[str] | None = None) -> Rename | None:
    """멤버 개명 @p old → @p new 가 데이터에서 바꿀 이름. 옛 이름을 선언한 형식이 대상이고, 그런 형식이 없으면(선언을 이미 고친 뒤 — 병합 · 손 개명)
    새 이름을 선언한 형식이다. @p owners 를 주면 그 안에서만 고른다. 데이터 이름이 없는 개명(칸이 아니거나 `Name =` 을 적음)은 None 이다."""
    members = {type_name: {item.member for item in reflected.fields if not item.explicit}
               for type_name, reflected in schema.types.items() if owners is None or type_name in owners}
    targets = {type_name for type_name, declared in members.items() if old in declared}
    if not targets:
        targets = {type_name for type_name, declared in members.items()
                   if new in declared and all(make_serialized_name(member) != make_serialized_name(old) for member in declared - {new})}
    names = {old: new, make_serialized_name(old): make_serialized_name(new)}
    names = {key: value for key, value in names.items() if key != value}
    if not targets or not names:
        return None
    sole = all(type_name in targets for type_name, reflected in schema.types.items() if any(set(item.data_names) & names.keys() for item in reflected.fields))
    return Rename(frozenset(targets), names, member=old, sole=sole)


class DataMigration:
    """스키마와 소스 글을 한 번 받아 문서마다 이전 · 검사를 한다."""

    def __init__(self, schema: Schema, map_source: Mapping[str, str], map_data: Mapping[str, str] | None = None,
                 map_bind: Mapping[str, str] | None = None) -> None:
        self.schema = schema
        self.map_bind = dict(map_bind or {})   # `루트/원소` → 형식 이름(`-` 면 리플렉션 칸이 아니다)
        self._map_source = {path: text for path, text in map_source.items() if path.endswith(READER_SUFFIXES)}
        self._map_data = map_data or {}
        self._root_cache: dict[str, Element | None] = {}
        self._file_types: dict[str, frozenset[str]] = {}
        self._scope_cache: dict[tuple[str, bool], frozenset[str]] = {}
        self._name_cache: dict[str, frozenset[str]] = {}
        self._fit_cache: dict[tuple[frozenset[str], frozenset[str]], list[str]] = {}
        self._map_element_row: dict[tuple[str, str], str] = {}
        self._map_struct_row: dict[tuple[str, str], str] = {}
        for path, text in (map_data or {}).items():
            if path.endswith(REFERENCE_TABLE) and (root := _parse_xml(text)) is not None:
                self._read_reference_table(text, root)

    def _read_reference_table(self, text: str, root: Element) -> None:
        for element in root.iterate():
            row = {attribute.name: text[slice(*attribute.value_spans[0])] for attribute in element.attributes}
            if element.tag == "Element" and {"catalog", "path", "type"} <= set(row):
                self._map_element_row[(row["catalog"], row["path"])] = row["type"]
            elif element.tag == "Struct" and {"owner", "field", "type"} <= set(row):
                self._map_struct_row[(row["owner"], row["field"])] = row["type"]

    def _parse(self, path: str, text: str) -> Element | None:
        """문서의 나무. 생성자가 받은 글이면 한 번만 읽는다(전수 검사는 열쇠를 모으며 한 번, 이름을 보며 한 번 쓴다)."""
        if text is not self._map_data.get(path):
            return _parse_data(path, text)
        if path not in self._root_cache:
            self._root_cache[path] = _parse_data(path, text)
        return self._root_cache[path]

    # ── 읽는 코드 ──

    @cached_property
    def literal_files(self) -> dict[str, set[str]]:
        """코드에 적힌 문자열 → 그것을 적은 파일."""
        found: dict[str, set[str]] = {}
        for path, text in self._map_source.items():
            for literal in STRING_LITERAL.findall(text):
                found.setdefault(literal, set()).add(path)
        return found

    @cached_property
    def _path_by_name(self) -> dict[str, list[str]]:
        found: dict[str, list[str]] = {}
        for path in self._map_source:
            found.setdefault(path.rsplit("/", 1)[-1], []).append(path)
        return found

    @cached_property
    def data_keys(self) -> frozenset[str]:
        """데이터가 값으로 적은 낱말(id · 참조). 속성 이름이 곧 열쇠인 원소(`<Drop iron_shard="1">` · 날씨 값 · 능력치)의 이름은 코드가 아니라 이것이 정한다."""
        found: set[str] = set()
        for path, text in self._map_data.items():
            if path.lower().endswith(".xml") and is_data_path(path) and (root := self._parse(path, text)) is not None:
                found.update(text[slice(*span)] for _, _, span in _list_values(root))
        return frozenset(found)

    def _types_in(self, path: str) -> frozenset[str]:
        """@p path 가 적은 리플렉션 형식."""
        if path not in self._file_types:
            words = set(re.findall(r"[A-Za-z_]\w*", CPP_COMMENT.sub(" ", self._map_source[path])))
            self._file_types[path] = frozenset(words & self.schema.types.keys())
        return self._file_types[path]

    def _list_included(self, path: str) -> Iterator[str]:
        for include in QUOTED_INCLUDE.findall(self._map_source[path]):
            yield from (item for item in self._path_by_name.get(include.rsplit("/", 1)[-1], ()) if item.endswith("/" + include))

    def scope(self, literal: str, with_includes: bool = False) -> frozenset[str]:
        """@p literal 을 적은 파일(짝 헤더 포함)이 아는 형식과, 그 형식의 칸이 품은 형식(`def._stats` 처럼 형식 이름 없이 읽는다).
        @p with_includes 면 그 파일이 include 한 헤더의 형식도 넣는다(원소 표 `Element::of<&Catalog::_curve>` 는 칸의 형식을 헤더에만 적는다)."""
        key = (literal, with_includes)
        if key not in self._scope_cache:
            list_file = [item for path in self.literal_files.get(literal, ())
                         for item in (path, path[:-4] + ".h" if path.endswith(".cpp") else path) if item in self._map_source]
            if with_includes:
                list_file += [included for path in set(list_file) for included in self._list_included(path)]
            found = set().union(*(self._types_in(path) for path in set(list_file)))
            found |= {item.item_type for name in found for owner in self.schema.chain(name) for item in owner.fields} & self.schema.types.keys()
            self._scope_cache[key] = frozenset(found)
        return self._scope_cache[key]

    def list_reader_scope(self, path: str, text: str, element: Element) -> Iterator[frozenset[str]]:
        """손 읽기 원소 @p element 를 읽을 수 있는 형식 — 가까운 것부터 넓혀 간다. 원소 이름을 적은 파일 → 조상 원소와 include 까지 → 값에 적힌 이름
        (`<Action task="X">` 의 처리기)까지. 뿌리가 형식 이름이 아닌 설정 JSON 은 끝으로 모든 형식이다(파일 이름을 적은 코드가 없다. 리플렉션이 읽는 키는 `_` 로 시작한다)."""
        yield self.scope(element.tag)
        list_ancestor = [element]
        while (parent := list_ancestor[-1].parent) is not None:
            list_ancestor.append(parent)
        wide = frozenset().union(*(self.scope(item.tag, with_includes=True) for item in list_ancestor))
        yield wide
        yield wide.union(*(self.scope(text[slice(*span)], with_includes=True) for attribute in element.attributes for span in attribute.value_spans))
        if path.lower().endswith(".json") and not path.startswith(TOOL_CONFIG_ROOTS) and any(attribute.name.startswith("_") for attribute in element.attributes):
            yield frozenset(self.schema.types)

    def _is_read_name(self, element: Element, text: str, name: str) -> bool:
        """손 읽기 원소의 속성 @p name 을 읽는 곳이 있는가 — 읽는 형식의 칸, 코드에 적힌 이름, 데이터가 정한 열쇠."""
        lowered = name.lower()
        item: Element | None = element
        while item is not None:
            if lowered in self._names_in_scope(item.tag):
                return True
            item = item.parent
        return name in self.literal_files or name in self.data_keys or any(
            lowered in self._names_in_scope(text[slice(*span)]) for attribute in element.attributes for span in attribute.value_spans)

    def _names_in_scope(self, literal: str) -> frozenset[str]:
        if literal not in self._name_cache:
            self._name_cache[literal] = frozenset(name.lower() for type_name in self.scope(literal, with_includes=True) for owner in self.schema.chain(type_name)
                                                  for item in owner.fields for name in item.data_names)
        return self._name_cache[literal]

    # ── 원소의 형식 ──

    def _fits_serializer(self, type_name: str, element: Element) -> bool:
        """`XMLSerializer` 가 쓴 원소인가 — 이름이 형식이어도 손 읽기 원소(`<Entry item="…">`)일 수 있다."""
        return all(attribute.name.lower() in COMMON_NAMES or attribute.name.startswith("_") or self.schema.find_field(type_name, attribute.name)
                   for attribute in element.attributes)

    def _bind(self, element: Element, parent: Binding, root_tag: str, path: str) -> Binding:
        override = self.map_bind.get(f"{root_tag}/{element.tag}")
        if override is not None:
            return Binding(is_foreign=True) if override == "-" else Binding(override)
        if parent.item_of is not None:
            if element.tag in self.schema.types:
                return Binding(element.tag)
            if element.tag in CONTAINER_ITEMS or path.lower().endswith(".json"):
                item = parent.item_of.item_type
                return Binding(item if item in self.schema.types else "")
        if parent.type_name:
            if (row := self._map_struct_row.get((parent.type_name, element.tag))) in self.schema.types:
                return Binding(row)
            found = self.schema.find_field(parent.type_name, element.tag, ignore_case=element.tag.startswith("_"))
            if found is not None:
                item = found[1]
                if item.is_container:
                    return Binding(item_of=item)
                return Binding(item.item_type if item.item_type in self.schema.types else "")
        if element.tag in self.schema.types and self._fits_serializer(element.tag, element):
            return Binding(element.tag)
        if element.parent is None and path.lower().endswith(".json") and not path.startswith(TOOL_CONFIG_ROOTS):
            return Binding(self._find_json_root_type(element))
        return Binding()

    def _find_json_root_type(self, root: Element) -> str:
        """파일 이름이 형식 이름이 아닌 설정 JSON(`Hub.online.json`)의 뿌리 형식 — 키의 반 넘게(둘 이상) 가진 형식이 하나뿐이면 그것이다."""
        names = [attribute.name for attribute in root.attributes if attribute.name.startswith("_") and attribute.name.lower() not in COMMON_NAMES]
        map_count = {type_name: sum(self.schema.find_field(type_name, name) is not None for name in names) for type_name in self.schema.types}
        best = max(map_count.values(), default=0)
        list_best = [type_name for type_name, count in map_count.items() if count == best]
        return list_best[0] if len(list_best) == 1 and best >= 2 and best * 2 > len(names) else ""

    def iterate(self, path: str, root: Element) -> Iterator[tuple[Element, Binding, Binding]]:
        """(원소, 그 형식, 부모의 형식)을 문서 차례로."""
        def visit(element: Element, parent: Binding, catalog_path: str) -> Iterator[tuple[Element, Binding, Binding]]:
            binding = self._bind(element, parent, root.tag, path)
            if not binding.type_name and binding.item_of is None and not binding.is_foreign:
                row = self._map_element_row.get((root.tag, catalog_path))
                binding = Binding(row) if row in self.schema.types else binding
            yield element, binding, parent
            for child in element.children:
                yield from visit(child, binding, f"{catalog_path}/{child.tag}" if catalog_path else child.tag)

        yield from visit(root, Binding(), "")

    def _find_fitting(self, scope: frozenset[str], names: frozenset[str]) -> list[str]:
        key = (scope, names)
        if key not in self._fit_cache:
            list_fitting = [type_name for type_name in sorted(scope) if all(self.schema.find_field(type_name, name) for name in names)]
            # 컴포넌트는 `XMLSerializer` 가 형식 이름의 원소로 읽는다 — 손 읽기 원소에 함께 맞는 다른 형식이 있으면 그쪽이다
            list_plain = [type_name for type_name in list_fitting
                          if all(owner.name != "Component" and "Component" not in owner.bases for owner in self.schema.chain(type_name))]
            self._fit_cache[key] = list_plain or list_fitting
        return self._fit_cache[key]

    def _find_declaring(self, list_type: Iterable[str], name: str) -> set[str]:
        return {found[0].name for type_name in list_type if (found := self.schema.find_field(type_name, name))}

    def _find_owners(self, path: str, text: str, element: Element, binding: Binding, name: str) -> tuple[set[str], set[str]]:
        """원소 @p element 의 이름 @p name 을 선언한 형식(가장 가까운 범위의 것)과, 가장 넓은 범위에서 그럴 수 있는 형식."""
        if binding.type_name or binding.is_foreign:
            found = self._find_declaring([binding.type_name], name)
            return found, found
        names = frozenset(attribute.name for attribute in element.attributes if attribute.name.lower() not in COMMON_NAMES) | {name}
        list_scope = list(self.list_reader_scope(path, text, element))
        nearest = next((fitting for scope in list_scope if (fitting := self._find_fitting(scope, names))), None)
        possible = self._find_fitting(list_scope[-1], names if nearest else frozenset({name}))
        if nearest is None:   # 손으로도 읽는 원소 — 그 이름을 가진 형식 가운데 원소의 이름을 가장 많이 가진 것
            nearest = next((fitting for scope in list_scope if (fitting := self._find_fitting(scope, frozenset({name})))), [])
            map_count = {type_name: sum(self.schema.find_field(type_name, item) is not None for item in names) for type_name in nearest}
            nearest = [type_name for type_name in nearest if map_count[type_name] == max(map_count.values())]
        return self._find_declaring(nearest, name), self._find_declaring(possible, name)

    # ── 이전 ──

    def migrate_document(self, path: str, text: str, rename: Rename) -> Result:
        result = Result()
        if not any(old in text for old in rename.names):
            return result
        root = self._parse(path, text)
        if root is None:
            result.list_unresolved.append((0, "문서를 읽지 못했다"))
            return result
        for element, binding, parent in self.iterate(path, root):
            if rename.enum:
                self._migrate_values(path, text, element, binding, parent, rename, result)
                continue
            for attribute in element.attributes:
                if attribute.name in rename.names:
                    self._migrate_name(path, text, element, binding, attribute.name, attribute.name_span, rename, result)
            # 칸이 자식 원소로 적힌 것(중첩 구조체 · 목록). JSON 은 키에서 고쳐 원소 이름 자리가 없다
            if element.tag in rename.names and not (parent.item_of is not None and element.tag in CONTAINER_ITEMS):
                for span in element.tag_spans:
                    self._migrate_name(path, text, element.parent or element, parent, element.tag, span, rename, result)
            if path.endswith(REFERENCE_TABLE):
                self._migrate_table_row(text, element, rename, result)
        if not rename.enum:
            if path.endswith(INHERITANCE_TABLE):
                self._migrate_inheritance_table(text, root, rename, result)
            self._migrate_value_names(path, text, root, rename, result)
        return result

    def _migrate_inheritance_table(self, text: str, root: Element, rename: Rename, result: Result) -> None:
        """상속 규칙 표의 `<Document root>` 아래 `<Field name key>` 는 형식을 따라 내려간다(`key` 는 목록 원소의 칸)."""
        def visit(element: Element, type_name: str) -> None:
            for child in element.children:
                row = {attribute.name: attribute for attribute in child.attributes}
                if "name" not in row:
                    continue
                found = self.schema.find_field(type_name, text[slice(*row["name"].value_spans[0])])
                item_type = found[1].item_type if found else ""
                for key, owner in (("name", found), ("key", self.schema.find_field(item_type, text[slice(*row["key"].value_spans[0])]) if "key" in row else None)):
                    if owner is not None and owner[0].name in rename.targets and (value := text[slice(*row[key].value_spans[0])]) in rename.names:
                        result.list_edit.append((row[key].value_spans[0], rename.names[value]))
                visit(child, item_type)

        for document in root.children:
            row = {attribute.name: text[slice(*attribute.value_spans[0])] for attribute in document.attributes}
            if document.tag == "Document":
                visit(document, row.get("root", ""))

    def _migrate_value_names(self, path: str, text: str, root: Element, rename: Rename, result: Result) -> None:
        """값에 적은 옛 이름. `형식._칸` 은 대상 형식이면 바꾸고, 바인딩 식 · 칸 이름 키 · `이름=값` 토큰은 그 이름의 칸이 모두 대상일 때만 바꾼다. 남은 것은 알린다."""
        for element, name, span in _list_values(root):
            for match in VALUE_TOKEN.finditer(text, *span):
                if match.group(1) not in rename.names or match.group(1) == rename.member:
                    continue
                if rename.sole:
                    result.list_edit.append((match.span(1), rename.names[match.group(1)]))
                else:
                    result.list_mention.append((match.start(), f"<{element.tag}> {name} 의 값 '{match.group()}…'"))
        if not rename.member.startswith("_") or rename.member not in text:
            return
        new = rename.names[rename.member]
        pattern = re.compile(rf"(?<!\w){re.escape(rename.member)}(?!\w)")
        field_keys = FIELD_VALUE_KEYS | ({"name", "key"} if path.endswith(INHERITANCE_TABLE) else frozenset())
        set_done = {span for span, _ in result.list_edit}
        for element, name, span in _list_values(root):
            value = text[slice(*span)]
            for match in pattern.finditer(value):
                place = (span[0] + match.start(), span[0] + match.end())
                if span in set_done or place in set_done:
                    continue
                before = re.search(r"(\w+)\.$", value[:match.start()])
                if before and before.group(1) in self.schema.types:   # `형식._칸` — 형식이 말해 준다
                    found = self.schema.find_field(before.group(1), rename.member, ignore_case=False) or self.schema.find_field(before.group(1), new, ignore_case=False)
                    is_target = found is not None and found[0].name in rename.targets
                    if found is not None and not is_target:
                        result.skipped += 1
                        continue
                else:
                    is_target = rename.sole and (name in field_keys or BINDING.search(value) is not None)
                if is_target:
                    result.list_edit.append((place, new))
                else:
                    result.list_mention.append((place[0], f"<{element.tag}> {name} 의 값 '{value[:60]}'"))

    def _migrate_name(self, path: str, text: str, element: Element, binding: Binding, name: str, span: Span, rename: Rename, result: Result) -> None:
        owners, possible = self._find_owners(path, text, element, binding, name)
        others = ", ".join(sorted(owners - rename.targets))
        if not owners & rename.targets:
            result.skipped += 1
            if possible & rename.targets:
                result.list_mention.append((span[0], f"<{element.tag}> 의 '{name}' — {others} 의 것으로 보고 두었다"))
        elif owners <= rename.targets:
            result.list_edit.append((span, rename.names[name]))
        else:
            result.list_unresolved.append((span[0], f"<{element.tag}> 의 '{name}' — 대상 형식의 칸인지 정할 수 없다(다른 후보: {others})"))

    def _migrate_values(self, path: str, text: str, element: Element, binding: Binding, parent: Binding, rename: Rename, result: Result) -> None:
        """열거형 값: 그 열거형 칸의 속성 값 · 목록 원소 글에서 그 낱말만."""
        list_slot = [(attribute.name, attribute.value_spans) for attribute in element.attributes]
        if parent.item_of is not None and parent.item_of.item_type in rename.targets:
            list_slot.append(("", element.text_spans))
        for name, list_span in list_slot:
            for span in (item for item in list_span if not BINDING.search(text[slice(*item)])):
                for old, new in rename.names.items():
                    for match in re.finditer(rf"(?<![\w.]){re.escape(old)}(?![\w.])", text[slice(*span)]):
                        place = (span[0] + match.start(), span[0] + match.end())
                        types = self._find_value_types(path, text, element, binding, name) if name else set(rename.targets)
                        if types is None:
                            result.list_unresolved.append((place[0], f"<{element.tag}> {name} 의 값 '{old}' — 칸의 형식을 정할 수 없다"))
                        elif types and types <= rename.targets:
                            result.list_edit.append((place, new))
                        else:
                            result.skipped += 1

    def _find_value_types(self, path: str, text: str, element: Element, binding: Binding, name: str) -> set[str] | None:
        """속성 @p name 칸의 열거형. 손 읽기 원소의 후보 열거형이 둘 이상이면 None 이다."""
        if binding.type_name or binding.is_foreign:
            found = self.schema.find_field(binding.type_name, name)
            return {found[1].item_type} if found else set()
        for scope in self.list_reader_scope(path, text, element):
            enums = {found[1].item_type for type_name in scope if (found := self.schema.find_field(type_name, name))} & self.schema.enums.keys()
            if enums:
                return None if len(enums) > 1 else enums
        return set()

    def _migrate_table_row(self, text: str, element: Element, rename: Rename, result: Result) -> None:
        """카탈로그 참조 규칙 표는 칸 이름을 값으로 적는다(`owner` + `field` · `attribute`)."""
        row = {attribute.name: attribute for attribute in element.attributes}
        if "owner" not in row or text[slice(*row["owner"].value_spans[0])] not in rename.targets:
            return
        for key in ("field", "attribute"):
            if key in row and (value := text[slice(*row[key].value_spans[0])]) in rename.names:
                result.list_edit.append((row[key].value_spans[0], rename.names[value]))

    # ── 읽는 곳이 없는 이름 ──

    def find_unknown_name_problems(self, path: str, text: str) -> list[tuple[int, str]]:
        """(자리, 설명). 형식이 정해진 `XMLSerializer` 원소는 그 형식의 칸 · 열거자인지, 손 읽기 원소는 읽는 코드가 아는 이름인지 본다(손으로 읽는 JSON 은 `_` 이름만).
        런타임의 소프트 읽기(씬 · 프리팹)는 모르는 이름을 경고만 하고 넘기므로 여기서 잡는다.
        shortcut: 손 읽기 원소의 옛 이름은 그 원소를 읽는 범위의 다른 형식 · 코드의 글에도 있으면 놓친다. 손 읽기(`XMLFields`)는 모르는 이름이 읽기 오류라
        콘텐츠 테스트가 잡는다. 그 길로도 새면 원소마다 읽는 형식을 코드에서 선언해 읽는다."""
        root = self._parse(path, text)
        if root is None:
            return [(0, "문서를 읽지 못했다")]
        list_problem: list[tuple[int, str]] = []
        is_xml = not path.lower().endswith(".json")
        for element, binding, parent in self.iterate(path, root):
            serializer = bool(binding.type_name) and any(attribute.name.startswith("_") for attribute in element.attributes)
            if parent.item_of is not None and element.tag[:1].isupper() and element.tag not in self.schema.types and is_xml:   # JSON 의 키는 맵 열쇠다
                list_problem.append((element.position, f"<{element.tag}> 는 리플렉션 형식이 아니다(목록 {parent.item_of.name})"))
            for child in element.children if serializer else ():
                if child.tag.startswith("_") and child.tag.lower() not in COMMON_NAMES and not self.schema.find_field(binding.type_name, child.tag):
                    list_problem.append((child.position, f"<{child.tag}> 는 {binding.type_name} 의 칸이 아니다"))
            for attribute in element.attributes:
                lowered = attribute.name.lower()
                if lowered in COMMON_NAMES:
                    continue
                if serializer:
                    found = self.schema.find_field(binding.type_name, attribute.name)
                    if found is None:
                        list_problem.append((attribute.name_span[0], f"<{element.tag}> 의 '{attribute.name}' 은 {binding.type_name} 의 칸이 아니다"))
                    else:
                        list_problem += self._find_enum_problems(text, element, attribute, found[1])
                elif not (self._is_read_name(element, text, attribute.name) if is_xml else
                          not attribute.name.startswith("_") or path.startswith(TOOL_CONFIG_ROOTS) or lowered in self.schema.field_names or attribute.name in self.literal_files):
                    list_problem.append((attribute.name_span[0], f"<{element.tag}> 의 '{attribute.name}' 을 읽는 칸 · 코드가 없다"))
        if not path.startswith(RULE_CONFIG_ROOTS):
            list_problem += [(match.start(), f"<{element.tag}> {name} 의 '{match.group()}' — {match.group(1)} 에 그 칸이 없다")
                             for element, name, span in _list_values(root) for match in QUALIFIED_MEMBER.finditer(text, *span)
                             if match.group(1) in self.schema.types and not self.schema.find_field(match.group(1), match.group(2), ignore_case=False)]
        list_problem += [(name.start(), f"<{element.tag}> {attribute} 의 바인딩 '{name.group()}' — 그 이름의 칸이 없다")
                         for element, attribute, span in _list_values(root) for match in BOUND_EXPRESSION.finditer(text, *span)
                         for name in BOUND_NAME.finditer(text, *match.span()) if name.group() not in self.schema.member_names]
        if LOCALIZATION_FOLDER not in path and is_xml:
            list_problem += [(match.start(), f"<{element.tag}> {name} 의 값 '{match.group()}…' — 그 이름을 읽는 칸 · 코드가 없다")
                             for element, name, span in _list_values(root) for match in VALUE_TOKEN.finditer(text, *span)
                             if match.group(1).lower() not in self.schema.field_names and match.group(1) not in self.literal_files]
        return list_problem

    def _find_enum_problems(self, text: str, element: Element, attribute: Attribute, item: Field) -> list[tuple[int, str]]:
        enum = self.schema.enums.get(item.item_type)
        if enum is None:
            return []
        known = {value.lower() for value in enum.values}
        return [(span[0], f"<{element.tag}> {attribute.name} 의 '{word}' 는 {enum.name} 의 값이 아니다")
                for span in attribute.value_spans if not BINDING.search(text[slice(*span)])   # 바인딩 식은 값이 아니다
                for word in re.findall(r"[A-Za-z_]\w*", text[slice(*span)]) if word.lower() not in known]


def group_places(list_place: Sequence[str]) -> list[str]:
    """`파일:줄: 설명` 목록을 설명마다 한 줄로 — 첫 자리와 나머지 수."""
    map_group: dict[str, list[str]] = {}
    for line in list_place:
        place, _, why = line.partition(": ")
        map_group.setdefault(why, []).append(place)
    return [f"{places[0]}{f'(외 {len(places) - 1} 곳)' if len(places) > 1 else ''}: {why}" for why, places in map_group.items()]


def _format_place(path: str, text: str, position: int, why: str) -> str:
    return f"{path}:{text.count(chr(10), 0, position) + 1}: {why}"


@dataclass
class MigrationResult:
    """문서들에 이전 하나를 적용한 결과. 자리는 `파일:줄: 설명` 이다."""

    changed: dict[str, str] = field(default_factory=dict)
    list_unresolved: list[str] = field(default_factory=list)
    list_mention: list[str] = field(default_factory=list)
    skipped: int = 0   # 다른 형식의 것이라 둔 자리 수


def migrate_texts(data_migration: DataMigration, map_data: Mapping[str, str], list_rename: Sequence[Rename]) -> MigrationResult:
    """개명들을 원래 글에 함께 적용한다 — 하나를 적용한 글로 다음 것의 형식을 찾으면 이름이 바뀐 부모 아래를 못 찾는다."""
    migration = MigrationResult()
    for path, text in map_data.items():
        map_edit: dict[Span, str] = {}
        for rename in list_rename:
            result = data_migration.migrate_document(path, text, rename)
            migration.skipped += result.skipped
            migration.list_unresolved += [_format_place(path, text, position, why) for position, why in result.list_unresolved]
            migration.list_mention += [_format_place(path, text, position, why) for position, why in result.list_mention]
            for span, new in result.list_edit:
                if map_edit.setdefault(span, new) != new:
                    migration.list_unresolved.append(_format_place(path, text, span[0], f"두 개명이 같은 이름을 '{map_edit[span]}' 와 '{new}' 로 바꾼다"))
        if map_edit:
            migration.changed[path] = _apply_edits(text, list(map_edit.items()))
    return migration


def find_data_name_problems(schema: Schema, map_text: Mapping[str, str]) -> list[str]:
    """데이터 문서 전부의 이름을 선언과 견준 결과(`파일:줄: 설명`). @p map_text 는 코드와 데이터(저장소 기준 경로 → 글)다."""
    data_migration = DataMigration(schema, {path: text for path, text in map_text.items() if path.startswith(CODE_ROOTS)}, map_text)
    return [_format_place(path, text, position, why) for path, text in sorted(map_text.items()) if is_data_path(path) and not path.startswith("Test/")
            for position, why in data_migration.find_unknown_name_problems(path, text)]
