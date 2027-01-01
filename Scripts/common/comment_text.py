"""
Scripts/common/comment_text.py

글에서 주석의 자리를 찾는다 — C++ · HLSL · JS · TS, CMake, 셸 · TOML, Python(독스트링 포함). 주석 참조 린트와 주석 고쳐 쓰기(`comment-edit`)가 같은 자리를 본다.
문서 글의 코드 표시(백틱 · 울타리)를 읽는 식도 여기 하나다.
"""

from __future__ import annotations

import io
import re
import tokenize
from typing import Iterator

from common.cpp_text import CPP_TOKEN, blank_text

C_SUFFIXES = (".h", ".cpp", ".inl", ".xxx", ".c", ".hlsl", ".hlsli", ".js", ".ts", ".in")
CMAKE_SUFFIXES = (".cmake", "CMakeLists.txt")
HASH_LINE_SUFFIXES = (".sh", ".toml")
PYTHON_SUFFIX = ".py"

CODE_SPAN = re.compile(r"`([^`\n]+)`")       # 마크다운의 백틱 안 글
CODE_FENCE = re.compile(r"^\s*(```|~~~)")   # 마크다운 코드 블록을 여닫는 줄
KEEP_OLD_NAME_MARKER = "keep-old-name"   # 옛 이름을 일부러 적은 줄(주석 참조 린트 · 주석 고치기 · 개명 · 옮기기가 건너뛴다)

#: CMake 의 주석(`#` 줄 · `#[[ … ]]`)과 그 안의 `#` 를 주석으로 읽으면 안 되는 것(따옴표 · 대괄호 인자, 이스케이프). 따옴표 인자는 줄을 넘는다.
CMAKE_TOKEN = re.compile(r'(?P<comment>#\[(?P<commentEquals>=*)\[.*?\](?P=commentEquals)\]|#[^\n]*)'
                         r'|"(?:\\.|[^"\\])*"|(?<![^\s(])\[(?P<equals>=*)\[.*?\](?P=equals)\]|\\.', re.S)
HASH_LINE = re.compile(r'(?:[^#"\\\n]|\\.|"(?:\\.|[^"\\\n])*")*(?P<comment>#[^\n]*)')


def iterate_python_tokens(text: str) -> Iterator[tuple[tokenize.TokenInfo, tuple[int, int]]]:
    """(토큰, 글에서의 [시작, 끝)). 줄 머리는 tokenize 가 읽는 readline 으로 센다 — splitlines 는 \\x0c · \\u2028 에서도 줄을 갈라 토큰 줄 번호와 어긋난다."""
    list_line_start = [0]
    for line in io.StringIO(text).readlines():
        list_line_start.append(list_line_start[-1] + len(line))
    for token in tokenize.generate_tokens(io.StringIO(text).readline):
        yield token, (list_line_start[token.start[0] - 1] + token.start[1], list_line_start[token.end[0] - 1] + token.end[1])


def _find_python_spans(text: str) -> list[tuple[int, int]]:
    """`#` 주석과 홀로 선 문자열 문장(독스트링). 토큰으로 나뉘지 않는 글은 빈 목록이다(문법 오류는 파이썬 자신이 말한다)."""
    list_span: list[tuple[int, int]] = []
    statement: list[tuple[int, tuple[int, int]]] = []   # 지금 문장의 (토큰 종류, 자리) — 들여쓰기 · 주석 제외
    try:
        for token, span in iterate_python_tokens(text):
            if token.type == tokenize.COMMENT:
                list_span.append(span)
            elif token.type in (tokenize.NEWLINE, tokenize.ENDMARKER):
                if len(statement) == 1 and statement[0][0] == tokenize.STRING:
                    list_span.append(statement[0][1])
                statement = []
            elif token.type not in (tokenize.NL, tokenize.INDENT, tokenize.DEDENT):
                statement.append((token.type, span))
    except (tokenize.TokenError, SyntaxError):
        return []
    return sorted(list_span)


def find_comment_spans(path: str, text: str) -> list[tuple[int, int]]:
    """@p text 의 주석마다 [시작, 끝). 줄 주석은 줄마다 하나이고 줄 끝 글자는 넣지 않는다. 언어는 @p path 의 끝으로 고르고, 모르는 것은 빈 목록이다."""
    if path.endswith(C_SUFFIXES):
        return [match.span() for match in CPP_TOKEN.finditer(text) if match.group(0).startswith(("//", "/*"))]
    if path.endswith(PYTHON_SUFFIX):
        return _find_python_spans(text)
    if path.endswith(CMAKE_SUFFIXES):
        return [match.span() for match in CMAKE_TOKEN.finditer(text) if match.group("comment") is not None]
    if path.endswith(HASH_LINE_SUFFIXES):
        return [match.span("comment") for line in re.finditer(r"[^\n]+", text) if (match := HASH_LINE.match(text, line.start(), line.end())) is not None]
    return []


def blank_spans(text: str, list_span: list[tuple[int, int]]) -> str:
    """@p list_span 을 줄바꿈만 남기고 같은 길이의 공백으로 바꾼 글(자리와 줄 번호를 지킨다)."""
    list_piece: list[str] = []
    copied = 0
    for start, end in list_span:
        list_piece += (text[copied:start], blank_text(text[start:end]))
        copied = end
    return "".join((*list_piece, text[copied:]))
