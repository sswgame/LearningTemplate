"""
Scripts/common/xml_text.py

C++ 직렬화기(pugixml · `XMLDocument`)와 바이트까지 같은 XML 글을 짓는 도우미 — 현지화 표(`rewrite-localization`)와 `.meta`(`asset_guid`)가 함께 쓴다.
"""

from __future__ import annotations

WRAP_COLUMN = 120   # `XMLDocument.cpp` 의 kXMLWrapColumn


def escape_xml(text: str, attribute: bool) -> str:
    """pugixml `text_output_escaped` 과 같다: 속성은 `"` 와 32 미만 글자를, 본문은 `>` 와 탭 · 줄바꿈 밖의 32 미만 글자를 더 바꾼다."""
    list_part = []
    for character in text:
        code = ord(character)
        if character == "&":
            list_part.append("&amp;")
        elif character == "<":
            list_part.append("&lt;")
        elif character == ">" and not attribute:
            list_part.append("&gt;")
        elif character == '"' and attribute:
            list_part.append("&quot;")
        elif code < 32 and (attribute or character not in "\t\r\n"):
            list_part.append(f"&#{code // 10}{code % 10};")
        else:
            list_part.append(character)
    return "".join(list_part)


def wrap_long_line(line: str) -> str:
    """`wrapLongElementLines` 의 한 줄: 120 바이트를 넘고 속성이 둘 이상인 여는 태그는 첫 속성 뒤의 속성을 한 줄에 하나씩, 첫 속성 열에 맞춰 내린다."""
    indent_length = len(line) - len(line.lstrip("\t "))
    is_open_tag = line[indent_length:indent_length + 1] == "<" and line[indent_length + 1:indent_length + 2] not in ("/", "!", "?", "")
    first_space = line.find(" ", indent_length)
    if len(line.encode("utf-8")) <= WRAP_COLUMN or not is_open_tag or first_space < 0:
        return line
    tag_end, in_quotes = -1, False
    for index in range(indent_length, len(line)):
        if line[index] == '"':
            in_quotes = not in_quotes
        elif line[index] == ">" and not in_quotes:
            tag_end = index
            break
    if tag_end < 0 or first_space >= tag_end:
        return line
    list_end, in_quotes = [], False
    for index in range(first_space, tag_end):
        if line[index] == '"':
            in_quotes = not in_quotes
            if not in_quotes:
                list_end.append(index + 1)
    if len(list_end) < 2:
        return line
    padding = line[:indent_length] + " " * (first_space + 1 - indent_length)
    list_line = [line[:list_end[0]]]
    for start, end in zip(list_end, list_end[1:]):
        list_line.append(padding + line[start:end].lstrip(" "))
    return "\n".join(list_line) + line[list_end[-1]:]
