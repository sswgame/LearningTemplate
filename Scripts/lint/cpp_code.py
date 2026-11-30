"""
Scripts/lint/cpp_code.py

C++ 글을 보는 규칙이 함께 쓰는 것 — 전처리 줄 지우기(자리를 지킨다), 중괄호 · 인자 목록의 짝, 줄 번호, 리플렉션 입력 판정.
"""

from __future__ import annotations

import re

from common.cpp_text import blank_text, strip_comments_and_strings
from common.project_constants import REFLECTION_INPUT_EXTENSIONS, REFLECTION_MACRO_LINE_PATTERN

PREPROCESSOR_LINE = re.compile(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*$", re.M)


def blank_preprocessor(text: str) -> str:
    """전처리 줄(이어 쓴 줄 포함)을 같은 길이의 공백으로 바꿉니다."""
    return PREPROCESSOR_LINE.sub(lambda m: blank_text(m.group(0)), text)


def strip_code(text: str) -> str:
    """주석 · 문자열 · 문자 상수 · 전처리 줄을 같은 길이의 공백으로 바꿉니다."""
    return blank_preprocessor(strip_comments_and_strings(text))


def match_brace(text: str, open_index: int) -> int:
    depth = 0
    for index in range(open_index, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return index
    return len(text) - 1


BODY_OPEN = re.compile(r"\s*(?:const\s*|noexcept\s*|override\s*|final\s*|->\s*[\w:<>]+\s*)*\{")  # 인자 목록 `)` 뒤의 함수 본문 시작


def find_param_list_end(code: str, index: int) -> int:
    """인자 목록 안의 @p index 에서 그 목록을 닫는 `)` 위치입니다(없으면 글 끝)."""
    depth = 0
    for position in range(index, len(code)):
        if code[position] == "(":
            depth += 1
        elif code[position] == ")":
            if depth == 0:
                return position
            depth -= 1
    return len(code)


def get_line_of(text: str, index: int) -> int:
    return text.count("\n", 0, index) + 1


SKIP_FOLDERS = ("ThirdParty", "Generated", ".gen.")


def is_our_cpp(relative: str) -> bool:
    return relative.startswith("Source/") and relative.endswith((".h", ".cpp")) and not any(skip in relative for skip in SKIP_FOLDERS)




REFLECTION_MACRO_LINE = re.compile(REFLECTION_MACRO_LINE_PATTERN, re.M)


def is_reflection_input(relative: str, text: str) -> bool:
    """리플렉션 생성 단계의 입력(헤더 · .cpp)이면 True — CMake 훑기(`sw_is_reflection_input`)와 같은 판정이다(`project_constants` 의 확장자 · 줄 머리 매크로)."""
    return relative.endswith(REFLECTION_INPUT_EXTENSIONS) and REFLECTION_MACRO_LINE.search(text) is not None
