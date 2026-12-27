"""데이터 문서(XML · JSON)를 글자 자리를 지닌 나무로 읽는다. 고칠 때 이름 글자만 바꿔 주석 · 서식 · 상속 표기를 그대로 둔다.

파서로 읽어 다시 쓰면 주석 · 속성 줄 맞춤이 사라지므로 자리만 적는다. JSON 객체도 같은 나무다. 키는 속성이고 객체 값은 그 키 이름의 자식이다.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from typing import Iterator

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


def parse_xml(text: str) -> Element | None:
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


def parse_json(text: str, root_tag: str) -> Element | None:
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


def apply_edits(text: str, list_edit: list[tuple[Span, str]]) -> str:
    for (start, end), replacement in sorted(set(list_edit), reverse=True):
        text = text[:start] + replacement + text[end:]
    return text
