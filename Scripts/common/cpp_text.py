"""
Scripts/common/cpp_text.py

C++ · HLSL 글을 보는 도구가 함께 쓰는 것. 주석 · 문자열 · 문자 상수 · 전처리 줄을 같은 길이의 공백으로 지우는 렉서(줄 번호 · 자리를 지킨다),
중괄호 · 인자 목록 짝, 줄 번호, 우리 소스 · 리플렉션 입력 판정, 개발 등록 줄(감시 값 · 개발 명령 · 자동화 단계 · 디버그 HUD) 읽기. 린트 규칙 · 개명 · 테스트 고르기 · 배포 검사가 쓴다.
"""

from __future__ import annotations

import re
from dataclasses import dataclass

from common.project_paths import CODE_ROOTS
from common.project_constants import REFLECTION_INPUT_EXTENSIONS, REFLECTION_MACRO_LINE_PATTERN

STRIP_START = re.compile(r'//|/\*|R"|["\']')   # 지울 것이 시작할 수 있는 자리 — 그 사이 글자는 그대로 둔다
RAW_STRING_HEAD = re.compile(r'R"([^(]*)\(')
CHAR_PREFIX = re.compile(r"(?<!\w)(?:L|u8|u|U)$")   # `L'"'` 의 L 은 숫자 구분자(1'000)가 아니라 문자 상수 접두사다


#: C++ 글에서 코드가 아닌 토큰 — 주석, 원시 문자열, 문자 상수, 문자열(`body` 그룹이 따옴표 안). 앞의 것을 먼저 먹어 그 안의 따옴표를 문자열로 읽지 않는다.
#: 자리를 지키며 지우는 일은 `strip_comments_and_strings` 가 하고, 이 정규식은 문자열 글을 꺼내거나 그 자리만 고칠 때 쓴다(`CPP_TOKEN`).
#: 접두사(`u8` · `L`)는 넣지 않는다. 넣으면 첫 글자 후보에 흔한 u · L 이 들어 저장소 전체 훑기가 약 4 배 느려진다. 접두사까지 지켜야 하는 개명만 제 정규식에서 덧붙인다.
#: `CPP_COMMENT` 는 주석만 지우고 문자열은 둔다. `strip_comments_and_strings(fingerprint=True)` 와 같은 일이지만 약 9 배 빠르다(대신 문자열 안의 `//` 도 주석으로 읽는다).
CPP_COMMENT_PATTERN = r"//[^\n]*|/\*.*?\*/"
CPP_LITERAL_PATTERN = (r'R"(?P<delim>[^()\\\s]{0,16})\(.*?\)(?P=delim)"'
                       r"|'(?:\\.|[^'\\\n])+'"
                       r'|"(?P<body>(?:\\.|[^"\\\n])*)"')
CPP_COMMENT = re.compile(CPP_COMMENT_PATTERN, re.S)
CPP_TOKEN = re.compile(f"{CPP_COMMENT_PATTERN}|{CPP_LITERAL_PATTERN}", re.S)


#: C++ · HLSL 식별자 한 낱말(ASCII). `\b` 로 숫자 상수 꼬리(`0x1F` 의 x1F)를 낱말로 읽지 않는다.
CPP_IDENTIFIER = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
PREPROCESSOR_LINE = re.compile(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*$", re.M)


def blank_preprocessor(text: str) -> str:
    """전처리 줄(이어 쓴 줄 포함)을 같은 길이의 공백으로 바꾼다."""
    return PREPROCESSOR_LINE.sub(lambda m: _blank_text(m.group(0)), text)


def strip_code(text: str) -> str:
    """주석 · 문자열 · 문자 상수 · 전처리 줄을 같은 길이의 공백으로 바꾼다."""
    return blank_preprocessor(strip_comments_and_strings(text))


BRACE = re.compile(r"[{}]")   # 짝 찾기는 괄호 글자만 건너 본다. 글자마다 파이썬으로 돌면 cpp-style 시간의 1 할이 넘었다
PAREN = re.compile(r"[()]")


def _match_pair(text: str, open_index: int, pair: re.Pattern[str], opener: str) -> int:
    depth = 0
    for match in pair.finditer(text, open_index):
        if match.group() == opener:
            depth += 1
        else:
            depth -= 1
            if depth == 0:
                return match.start()
    return len(text)


def match_brace(text: str, open_index: int) -> int:
    """@p open_index 의 `{` 를 닫는 `}` 자리. 닫히지 않으면 글 길이다(자르기 `text[open:close]` 가 끝까지 간다)."""
    return _match_pair(text, open_index, BRACE, "{")


def match_paren(text: str, open_index: int) -> int:
    """@p open_index 의 `(` 를 닫는 `)` 자리. 약속은 `match_brace` 와 같다. 안쪽에서 시작하는 인자 목록 끝은 `find_param_list_end`."""
    return _match_pair(text, open_index, PAREN, "(")


def get_line_of(text: str, index: int) -> int:
    return text.count("\n", 0, index) + 1


BODY_OPEN = re.compile(r"\s*(?:const\s*|noexcept\s*|override\s*|final\s*|->\s*[\w:<>]+\s*)*\{")  # 인자 목록 `)` 뒤의 함수 본문 시작


def find_param_list_end(code: str, index: int) -> int:
    """인자 목록 안의 @p index 에서 그 목록을 닫는 `)` 위치입니다(없으면 글 끝)."""
    depth = 0
    for match in PAREN.finditer(code, index):
        if match.group() == "(":
            depth += 1
        elif depth == 0:
            return match.start()
        else:
            depth -= 1
    return len(code)


SKIP_FOLDERS = ("ThirdParty", "Generated", ".gen.")


def is_our_cpp(relative: str) -> bool:
    return relative.startswith(CODE_ROOTS) and relative.endswith((".h", ".cpp")) and not any(skip in relative for skip in SKIP_FOLDERS)


REFLECTION_MACRO_LINE = re.compile(REFLECTION_MACRO_LINE_PATTERN, re.M)


def is_reflection_input(relative: str, text: str) -> bool:
    """리플렉션 생성 단계의 입력(헤더 · .cpp)이면 True — CMake 훑기(`sw_filter_files_with_line`)와 같은 판정이다(`project_constants` 의 확장자 · 줄 머리 매크로)."""
    return relative.endswith(REFLECTION_INPUT_EXTENSIONS) and REFLECTION_MACRO_LINE.search(text) is not None


#: 개발 등록 줄의 종류(`DevRegistration.kind`) — 감시 값 · 개발 명령 · 자동화 단계 · 디버그 HUD 섹션과 분류.
DEV_WATCH = "watch"
DEV_COMMAND = "command"
DEV_STEP = "step"
DEV_HUD = "hud"
DEV_REGISTRATION_KINDS = (DEV_WATCH, DEV_COMMAND, DEV_STEP, DEV_HUD)
#: 등록 줄의 머리. 매크로 이름은 접두로 받아 종류가 늘어도 따라온다(`SW_DEV_SCENE_COMMAND` · `SW_AUTOMATION_PANEL_FIELD_WATCH`).
#: 둘째 인자(이름)가 문자열 하나인 줄만 읽는다 — 이어 붙인 글 · 상수는 이름이 정해지지 않고, 매크로 정의(`#define SW_DEV_COMMAND( varName, pName, …)`)는 맞지 않는다.
DEV_REGISTRATION_HEAD = re.compile(r'\b(?:(?P<watch>SW_AUTOMATION_\w*WATCH)|(?P<command>SW_DEV_\w*COMMAND)|(?P<step>SW_AUTOMATION_STEP)|(?P<hud>SW_DEBUG_HUD_(?:CATEGORY|SECTION)))'
                                   r'\(\s*\w+\s*,\s*"(?P<name>[^"\\\n]+)"\s*[,)]')
#: 인자 목록을 건너 볼 때의 토큰 — 글자 리터럴 안의 괄호 · `;` 는 세지 않는다(설명 글 `"… shows; -1 when closed"`).
DEV_REGISTRATION_ARGUMENT = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'|[()]')
DEV_REGISTRATION_TAIL = re.compile(r"\s*;")
#: 반사 메타데이터 한 덩이(`PROPERTY | FUNCTION( … )`, 글 안의 괄호는 건너뛴다)와 그 안의 `Watch = "이름"` · `DevCommand = "이름"`(설명의 자리 글 `"..."` 은 이름이 아니다).
REFLECTED_ENTRY = re.compile(r'\b(?:PROPERTY|FUNCTION)\((?:[^()"]|"(?:[^"\\\n]|\\.)*")*\)')
REFLECTED_DEV_KEY = re.compile(r'\b(Watch|DevCommand)\s*=\s*"([A-Za-z][\w.]*)"')


@dataclass(frozen=True)
class DevRegistration:
    """개발 등록 줄 하나 — 종류, 등록 이름, 글 안의 자리(매크로 이름부터 닫는 괄호와 뒤의 `;` 까지)."""

    kind: str
    name: str
    start: int
    end: int


def find_dev_registrations(text: str) -> list[DevRegistration]:
    """
    글 안의 개발 등록 줄(`SW_AUTOMATION_*WATCH` · `SW_DEV_*COMMAND` · `SW_AUTOMATION_STEP` · `SW_DEBUG_HUD_CATEGORY | SECTION`)을 차례로 찾는다.
    참조 0 린트(feature-refs) · 바뀐 소스가 닿는 시나리오(affected_scenarios) · 배포 이름 검사(shipping_check)가 같은 읽기를 쓴다 —
    저마다 정규식을 두었을 때 린트는 설명 글의 `;` 에서 끊겨 등록 줄 35 개를 놓쳤고 `SW_DEV_SCENE_COMMAND` 를 보지 않았다.
    닫는 괄호가 없는 머리(글이 잘린 자리)는 등록으로 세지 않는다.
    """
    list_registration: list[DevRegistration] = []
    for match in DEV_REGISTRATION_HEAD.finditer(text):
        depth = 0
        for token in DEV_REGISTRATION_ARGUMENT.finditer(text, text.index("(", match.start())):
            char = token.group()
            if char == "(":
                depth += 1
            elif char == ")":
                depth -= 1
                if depth == 0:
                    tail = DEV_REGISTRATION_TAIL.match(text, token.end())
                    kind = next(kind for kind in DEV_REGISTRATION_KINDS if match.group(kind))
                    list_registration.append(DevRegistration(kind, match.group("name"), match.start(), tail.end() if tail else token.end()))
                    break
    return list_registration


def find_reflected_dev_entries(text: str, key: str) -> list[str]:
    """반사 메타데이터 `PROPERTY | FUNCTION( <key> = "이름" )` 의 이름들(@p key 는 `Watch` · `DevCommand`) — `ReflectedDevEntrySubsystem` 이 올리는 감시 값 · 개발 명령."""
    return [name for match in REFLECTED_ENTRY.finditer(text) for found, name in REFLECTED_DEV_KEY.findall(match.group(0)) if found == key]


# 인자가 `Transient` · `CustomState` 하나뿐인 PROPERTY 는 리플렉션 칸을 만들지 않는 상태 선언이다(ReflectionParser 의 `annotation::kTransientKey` · `kCustomStateKey`).
# 리플렉션 칸을 보는 규칙 · 도구(선언 자리 기본값 · 직렬화 이름 개명 · 새 이름 목록)는 이 꼴을 칸으로 세지 않는다. `PROPERTY` 가 시작하는 자리에서 `match` 한다.
STATE_ONLY_PROPERTY = re.compile(r"\s*PROPERTY\s*\(\s*(?:Transient|CustomState)\s*\)")


def _blank_text(text: str) -> str:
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
        list_piece.append(" " if fingerprint else _blank_text(text[start:end]))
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
