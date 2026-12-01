"""
Scripts/common/cpp_text.py

C++ 글에서 주석 · 문자열 · 문자 상수를 지우는 렉서 하나 — 린트 규칙과 구문 검사(`verify/syntax.py`)가 함께 쓴다.
"""

from __future__ import annotations

import re

STRIP_START = re.compile(r'//|/\*|R"|["\']')   # 지울 것이 시작할 수 있는 자리 — 그 사이 글자는 그대로 둔다
RAW_STRING_HEAD = re.compile(r'R"([^(]*)\(')
CHAR_PREFIX = re.compile(r"(?<!\w)(?:L|u8|u|U)$")   # `L'"'` 의 L 은 숫자 구분자(1'000)가 아니라 문자 상수 접두사다


def blank_text(text: str) -> str:
    """줄 바꿈만 남기고 같은 길이의 공백으로."""
    return "\n".join(" " * len(part) for part in text.split("\n"))


def strip_comments_and_strings(text: str, fingerprint: bool = False) -> str:
    """
    주석 · 문자열 · 문자 상수를 같은 길이의 공백으로 바꿉니다(줄 번호를 지킨다).
    지울 것이 시작할 수 있는 자리(`STRIP_START`)로 건너뛴다 — 글자마다 파이썬으로 돌던 것보다 약 5 배 빠르다.
    @p fingerprint 는 지문용이다 — 문자열 · 문자 상수는 남기고(그 안의 글자는 코드 뜻이다) 주석은 길이와 상관없이 빈칸 하나로 바꾼다(C++ 번역 단계 3 과 같다).
    """
    list_piece: list[str] = []
    copied = 0
    size = len(text)

    def blank(start: int, end: int, is_comment: bool = False) -> None:
        nonlocal copied
        end = min(end, size)
        if fingerprint and not is_comment:
            return
        list_piece.append(text[copied:start])
        list_piece.append(" " if fingerprint else blank_text(text[start:end]))
        copied = max(end, start)

    index = 0
    while True:
        match = STRIP_START.search(text, index)
        if match is None:
            break
        index = match.start()
        char = text[index]
        if text.startswith("//", index):
            end = text.find("\n", index)
            end = size if end < 0 else end
            blank(index, end, True)
            index = end
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            end = size if end < 0 else end + 2
            blank(index, end, True)
            index = end
        elif char == "R" and text.startswith('R"', index) and (index == 0 or not (text[index - 1].isalnum() or text[index - 1] == "_")):
            head = RAW_STRING_HEAD.match(text, index)
            if head is None:
                index += 1
                continue
            end = text.find(")" + head.group(1) + '"', index)
            end = size if end < 0 else end + len(head.group(1)) + 2
            blank(index + 1, end)
            index = end
        elif char == '"' or (char == "'" and (CHAR_PREFIX.search(text, max(0, index - 2), index) or not (index > 0 and (text[index - 1].isalnum() or text[index - 1] == "_")))):
            end = index + 1
            while end < size and text[end] != char and text[end] != "\n":
                end += 2 if text[end] == "\\" else 1
            blank(index + 1, end)
            index = end + 1
        else:
            index += 1
    list_piece.append(text[copied:])
    return "".join(list_piece)
