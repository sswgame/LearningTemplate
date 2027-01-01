"""
Scripts/common/cpp_text.py

C++ · HLSL 글을 읽는 자리 — 주석 · 문자열 지우기와 짝 찾기, 이름공간 블록, 함수 본문 범위.
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from typing import Iterator

from common.project_constants import REFLECTION_INPUT_EXTENSIONS, REFLECTION_MACRO_LINE_PATTERN, XML_CATALOG_ROOT_LINE_PATTERN
from common.project_paths import CODE_ROOTS


# ------------------------------------------------------------------------------
# C++ · HLSL 글을 보는 도구가 함께 쓰는 것. 주석 · 문자열 · 문자 상수 · 전처리 줄을 같은 길이의 공백으로 지우는 렉서(줄 번호 · 자리를 지킨다),
# 중괄호 · 인자 목록 짝, 줄 번호, 우리 소스 · 리플렉션 입력 판정, 개발 등록 줄(감시 값 · 개발 명령 · 자동화 단계 · 디버그 HUD) 읽기. 린트 규칙 · 개명 · 테스트 고르기 · 배포 검사가 쓴다.
# ------------------------------------------------------------------------------
STRIP_START = re.compile(r'//|/\*|R"|["\']')   # 지울 것이 시작할 수 있는 자리 — 그 사이 글자는 그대로 둔다
RAW_STRING_HEAD = re.compile(r'R"([^(]*)\(')
CHAR_PREFIX = re.compile(r"(?<!\w)(?:L|u8|u|U)$")   # `L'"'` 의 L 은 숫자 구분자(1'000)가 아니라 문자 상수 접두사다


#: C++ 글에서 코드가 아닌 토큰 — 주석, 원시 문자열, 문자 상수, 문자열(`body` 그룹이 따옴표 안). 앞의 것을 먼저 먹어 그 안의 따옴표를 문자열로 읽지 않는다.
#: 자리를 지키며 지우는 일은 `strip_comments_and_strings` 가 하고, 이 정규식은 문자열 글을 꺼내거나 그 자리만 고칠 때 쓴다(`CPP_TOKEN`).
#: 접두사(`u8` · `L`)는 넣지 않는다. 넣으면 첫 글자 후보에 흔한 u · L 이 들어 저장소 전체 훑기가 약 4 배 느려진다. 접두사까지 지켜야 하는 개명만 제 정규식에서 덧붙인다.
#: `CPP_COMMENT` 는 주석만 지우고 문자열은 둔다. `strip_comments_and_strings(fingerprint=True)` 와 같은 일이지만 약 9 배 빠르다(대신 문자열 안의 `//` 도 주석으로 읽는다).
CPP_COMMENT_PATTERN = r"//[^\n]*|/\*.*?\*/"
CPP_LITERAL_PATTERN = (r'R"(?P<delim>[^()\\\s]{0,16})\(.*?\)(?P=delim)"'
                       r"|(?:(?<!\w)|(?<=\bL)|(?<=\bu8)|(?<=\b[uU]))'(?:\\.|[^'\\\n])+'"   # 낱말에 붙은 `'` 는 접두사가 아니면 숫자 구분자(1'000)다
                       r'|"(?P<body>(?:\\.|[^"\\\n])*)"')
CPP_COMMENT = re.compile(CPP_COMMENT_PATTERN, re.S)
CPP_TOKEN = re.compile(f"{CPP_COMMENT_PATTERN}|{CPP_LITERAL_PATTERN}", re.S)


#: C++ · HLSL 식별자 한 낱말(ASCII). `\b` 로 숫자 상수 꼬리(`0x1F` 의 x1F)를 낱말로 읽지 않는다.
CPP_IDENTIFIER = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
PREPROCESSOR_LINE = re.compile(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*$", re.M)


def blank_text(text: str) -> str:
    """줄 바꿈만 남기고 같은 길이의 공백으로(자리와 줄 번호를 지킨다)."""
    return "\n".join(" " * len(part) for part in text.split("\n"))


def blank_preprocessor(text: str) -> str:
    """전처리 줄(이어 쓴 줄 포함)을 같은 길이의 공백으로 바꾼다."""
    return PREPROCESSOR_LINE.sub(lambda m: blank_text(m.group(0)), text)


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


#: `{` 앞 글이 링크 지정 블록(`extern "C" {`)이나 이름공간 범위를 여는지. `strip_code` 는 따옴표를 남긴다(`extern " "`).
EXTERN_BLOCK_HEAD = re.compile(r'\bextern\s*(?:"[^"\n]*"\s*)?$')
NAMESPACE_HEAD = re.compile(r"\bnamespace\b[^;{}()]*$|" + EXTERN_BLOCK_HEAD.pattern)
ANONYMOUS_NAMESPACE = re.compile(r"\bnamespace\s*\{")


def find_anonymous_namespaces(code: str) -> list[tuple[int, int, int]]:
    """익명 네임스페이스마다 (`namespace` 자리, 여는 `{`, 닫는 `}`)."""
    return [(match.start(), match.end() - 1, match_brace(code, match.end() - 1)) for match in ANONYMOUS_NAMESPACE.finditer(code)]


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


def match_body_open(code: str, index: int) -> re.Match[str] | None:
    """인자 목록 안의 @p index 에서 그 목록을 닫는 `)` 뒤의 함수 본문 `{` 를 잇는다. 본문이 없는 선언 · 호출이면 None."""
    return BODY_OPEN.match(code, find_param_list_end(code, index) + 1)


SKIP_FOLDERS = ("ThirdParty", "Generated", ".gen.")


def is_our_cpp(relative: str) -> bool:
    return relative.startswith(CODE_ROOTS) and relative.endswith((".h", ".cpp")) and not any(skip in relative for skip in SKIP_FOLDERS)


REFLECTION_MACRO_LINE = re.compile(REFLECTION_MACRO_LINE_PATTERN, re.M)


def is_reflection_input(relative: str, text: str) -> bool:
    """리플렉션 생성 단계의 입력(헤더 · .cpp)이면 True — CMake 훑기(`sw_filter_files_with_line`)와 같은 판정이다(`project_constants` 의 확장자 · 줄 머리 매크로)."""
    return relative.endswith(REFLECTION_INPUT_EXTENSIONS) and REFLECTION_MACRO_LINE.search(text) is not None


XML_CATALOG_ROOT_LINE = re.compile(XML_CATALOG_ROOT_LINE_PATTERN, re.M)
XML_CATALOG_ROOT_NAME = re.compile(XML_CATALOG_ROOT_LINE_PATTERN + r'[ \t]*"(\w+)"[ \t]*;', re.M)


def read_xml_catalog_roots(text: str) -> list[str] | None:
    """C++ 글이 선언한 `XMLCatalog` 루트 이름들(선언 순). 선언 줄이 있는데 이름을 읽지 못한 줄이 있으면 None 이다 — 읽은 것만 돌려주면 그 카탈로그만 조용히 빠진다."""
    list_name = XML_CATALOG_ROOT_NAME.findall(text)
    return list_name if len(list_name) == len(XML_CATALOG_ROOT_LINE.findall(text)) else None


#: 개발 등록 줄의 종류(`DevRegistration.type`) — 감시 값 · 개발 명령 · 자동화 단계 · 디버그 HUD 섹션과 분류.
DEV_WATCH = "watch"
DEV_COMMAND = "command"
DEV_STEP = "step"
DEV_HUD = "hud"
DEV_REGISTRATION_TYPES = (DEV_WATCH, DEV_COMMAND, DEV_STEP, DEV_HUD)
#: 등록 줄의 머리. 매크로 이름은 접두로 받아 종류가 늘어도 따라온다(`SW_AUTOMATION_WALL_WATCH` · `SW_AUTOMATION_PANEL_WATCH`).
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

    category: str
    name: str
    start: int
    end: int


def find_dev_registrations(text: str) -> list[DevRegistration]:
    """
    글 안의 개발 등록 줄(`SW_AUTOMATION_*WATCH` · `SW_DEV_*COMMAND` · `SW_AUTOMATION_STEP` · `SW_DEBUG_HUD_CATEGORY | SECTION`)을 차례로 찾는다.
    참조 0 린트(feature-refs) · 바뀐 소스가 닿는 시나리오(affected_tests) · 배포 이름 검사(shipping_check)가 같은 읽기를 쓴다 —
    저마다 정규식을 두었을 때 린트는 설명 글의 `;` 에서 끊겨 등록 줄 35 개를 놓쳤고 씬 명령의 등록 매크로를 보지 않았다.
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
                    category = next(category for category in DEV_REGISTRATION_TYPES if match.group(category))
                    list_registration.append(DevRegistration(category, match.group("name"), match.start(), tail.end() if tail else token.end()))
                    break
    return list_registration


def find_reflected_dev_entries(text: str, key: str) -> list[str]:
    """반사 메타데이터 `PROPERTY | FUNCTION( <key> = "이름" )` 의 이름들(@p key 는 `Watch` · `DevCommand`) — `ReflectedDevEntrySubsystem` 이 올리는 감시 값 · 개발 명령."""
    return [name for match in REFLECTED_ENTRY.finditer(text) for found, name in REFLECTED_DEV_KEY.findall(match.group(0)) if found == key]


# 인자가 `NoSave` · `CustomSave` 하나뿐인 PROPERTY 는 리플렉션 칸을 만들지 않는 상태 선언이다(ReflectionParser 의 `annotation::kNoSaveKey` · `kCustomSaveKey`).
# 리플렉션 칸을 보는 규칙 · 도구(선언 자리 기본값 · 직렬화 이름 개명 · 새 이름 목록)는 이 꼴을 칸으로 세지 않는다. `PROPERTY` 가 시작하는 자리에서 `match` 한다.
STATE_ONLY_PROPERTY = re.compile(r"\s*PROPERTY\s*\(\s*(?:NoSave|CustomSave)\s*\)")


# 목록 매크로가 낸 칸 — `<목록>( <줄 매크로> )` 의 줄 매크로가 `PROPERTY` 칸을 내면(`SW_AUTOMATION_WATCH_RULE_LIST`) 몸통에 칸 선언 글자가 없다.
# 글로 칸을 읽는 도구는 `iter_property_list_macros` 로 편 글을 읽는다(C++ 파서는 전개를 그대로 본다).
LIST_MACRO_USE = re.compile(r"\b([A-Z][A-Z0-9_]*)\s*\(\s*([A-Z][A-Z0-9_]*)\s*\)")
_MACRO_PARAMETER = re.compile(r"((?<!#)#(?!#)\s*)?\b([A-Za-z_]\w*)\b")   # 앞의 `#` 하나는 글로 만들기다(`##` 는 잇기)


def find_macro_match(code: str, name: str) -> re.Match[str] | None:
    """`#define <name>( 매개변수 … ) 몸통`(줄 이음 포함). 묶음 1 은 매개변수 글, 묶음 2 는 몸통이다."""
    return re.search(r"^[ \t]*#[ \t]*define[ \t]+" + re.escape(name) + r"[ \t]*\(([^()]*)\)((?:\\\r?\n|[^\r\n])*)", code, re.M)


def _split_macro_arguments(raw: str, code: str) -> list[str]:
    """매크로 호출의 인자 글 @p raw 를 쉼표로 가른다. 괄호 안의 쉼표는 가르지 않고, 글 안의 쉼표 · 괄호는 @p code(글을 지운 같은 길이의 글)로 건너뛴다."""
    depth, start, parts = 0, 0, []
    for index, char in enumerate(code):
        depth += (char in "([{") - (char in ")]}")
        if char == "," and depth == 0:
            parts.append(raw[start:index].strip())
            start = index + 1
    return [*parts, raw[start:].strip()]


def iter_property_list_macros(raw: str, code: str, start: int, end: int) -> Iterator[tuple[int, int, str]]:
    """[@p start, @p end) 의 목록 매크로 호출 가운데 줄 매크로가 `PROPERTY` 칸을 내는 것마다 (호출 시작, 호출 끝, 줄마다 편 선언을 한 줄로 이은 글).

    @p code 는 @p raw 의 주석 · 글을 지운 같은 길이의 글이다. 목록 · 줄 매크로는 같은 파일에서 찾는다. 줄 매크로의 `##`(잇기) · `#`(글로 만들기)만 안다.
    """
    for use in LIST_MACRO_USE.finditer(code, start, end):
        rows, entry = find_macro_match(code, use.group(1)), find_macro_match(code, use.group(2))
        if rows is None or entry is None or "PROPERTY" not in entry.group(2):
            continue
        list_parameter = [parameter.strip() for parameter in entry.group(1).split(",")]
        row_name = rows.group(1).strip()
        template = re.sub(r"\s*##\s*", "##", re.sub(r"\\\r?\n", " ", raw[entry.start(2):entry.end(2)]))
        list_text = []
        for row in re.finditer(r"\b" + re.escape(row_name) + r"\s*\(", code[rows.start(2):rows.end(2)]):
            open_index = rows.start(2) + row.end() - 1
            close_index = match_paren(code, open_index)
            list_argument = _split_macro_arguments(raw[open_index + 1:close_index], code[open_index + 1:close_index])
            map_argument = dict(zip(list_parameter, list_argument))
            list_text.append(_MACRO_PARAMETER.sub(
                lambda found: found.group() if found.group(2) not in map_argument
                else (f'"{map_argument[found.group(2)]}"' if found.group(1) else map_argument[found.group(2)]), template).replace("##", ""))
        yield use.start(), use.end(), " ".join(list_text)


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


# ------------------------------------------------------------------------------
# 한 파일에 같은 이름(`sw` · `sw::…`)의 `namespace` 블록이 여럿이면 그 틈을 모두 찾고, 이어진 최상위 블록 둘을 하나로 합친다(`docs/agents/CppStyle.md` — 파일마다 `namespace sw` 블록 하나).
# 린트 `cpp-style` 은 틈을 모두 짚고, 도구 `merge-namespaces` 는 그 가운데 순서를 바꾸지 않아도 되는 틈(`Gap.reason` 이 빈 글)만 합친다. 나머지는 사람이 순서를 바꿔 합친다.
#
# 도구가 합치는 조건은 뜻이 그대로일 때뿐이다. 두 블록 사이(틈)에 주석 · 빈 줄 · include 가 아닌 전처리 줄(안에서 짝이 맞는 `#if … #endif`)만 있어야 한다.
# 코드가 있으면 이름공간 안으로 옮기면 뜻이 바뀌고 밖에 두려면 순서를 바꿔야 해서 도구는 손대지 않는다.
# ------------------------------------------------------------------------------
NAMESPACE_OPEN = re.compile(r"\bnamespace\s+(\w+(?:\s*::\s*\w+)*)\s*\{")
DIRECTIVE = re.compile(r"^[ \t]*#[ \t]*(\w+)", re.M)
CODE_TOKEN = re.compile(r"\w+|[^\w\s]")
#: 닫는 줄의 꼬리 가운데 합치면서 지워도 되는 것 — 빈 글과 `// namespace …`.
CLOSING_COMMENT = re.compile(r"[ \t]*(?://[ \t]*(?:end[ \t]+(?:of[ \t]+)?)?namespace\b[^\n]*)?")
INDENT = " " * 4


@dataclass(frozen=True)
class Block:
    name: str
    start: int   # `namespace` 의 자리
    open: int    # `{`
    close: int   # `}`
    depth: int = 0   # 감싼 이름 블록 수

@dataclass(frozen=True)
class Gap:
    first: Block
    second: Block
    reason: str   # 빈 글이면 도구가 합칠 수 있다


def _find_blocks(code: str) -> list[Block] | None:
    """`sw` 블록(안쪽 이름 블록 포함, 이름은 전체 경로) — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글. 전처리 갈래마다 괄호를 따로 열어 짝이 맞지 않으면 None."""
    depth = 0
    for char in code:
        depth += 1 if char == "{" else -1 if char == "}" else 0
        if depth < 0:
            return None
    if depth != 0:
        return None
    list_block: list[Block] = []
    list_outer: list[Block] = []   # 이 자리를 감싼 이름 블록
    scanned = 0
    for match in NAMESPACE_OPEN.finditer(code):
        depth += code.count("{", scanned, match.start()) - code.count("}", scanned, match.start())
        scanned = match.start()
        while list_outer and list_outer[-1].close < match.start():
            list_outer.pop()
        name = re.sub(r"\s", "", match.group(1))
        # 익명 이름공간 · extern "C" 안은 보지 않는다(.cpp 의 익명 이름공간은 린트 규칙 3 의 몫)
        if depth != len(list_outer) or not (list_outer or name.split("::")[0] == "sw"):
            continue
        open_index = match.end() - 1
        full_name = f"{list_outer[-1].name}::{name}" if list_outer else name
        block = Block(full_name, match.start(), open_index, match_brace(code, open_index), depth)
        list_block.append(block)
        list_outer.append(block)
    return list_block


def _is_balanced_conditional(directives: list[str]) -> bool:
    depth = 0
    for word in directives:
        if word.startswith("if"):
            depth += 1
        elif word == "endif":
            depth -= 1
        elif word.startswith("el") and depth == 0:
            return False
        if depth < 0:
            return False
    return depth == 0


def _describe_gap(text: str, code_with_macros: str, code: str, first: Block, second: Block) -> str:
    """틈을 합칠 수 없는 까닭(합칠 수 있으면 빈 글)."""
    if first.depth or second.depth:
        return "안쪽 블록"
    span = slice(first.close + 1, second.start)
    directives = DIRECTIVE.findall(code_with_macros[span])
    if "include" in directives:
        return "include(.gen.inl)" if ".gen.inl" in text[span] else "include"
    if not _is_balanced_conditional(directives):
        return "#if 경계"
    rest = code[span].strip()
    if rest:
        for pattern, reason in ((r"\bnamespace\b", "다른 네임스페이스"), (r"\bextern\b", "extern"), (r"\btemplate\b", "템플릿 · 특수화"),
                                (r"\bSW_[A-Z0-9_]+\b", "전역 SW_ 매크로")):
            if re.search(pattern, rest):
                return reason
        return "그 밖의 전역 선언"
    for block in (first, second):
        head = text.rfind("\n", 0, block.close) + 1
        line_end = text.find("\n", block.open)
        if text[head:block.close].strip() or code[block.open + 1:line_end if line_end >= 0 else len(code)].strip():
            return "한 줄 블록"
    return ""


def find_gap_list(text: str) -> list[Gap] | None:
    """@p text(줄 끝 LF)의 같은 이름 블록 사이 틈 — 괄호 짝을 못 찾는 파일은 None."""
    code_with_macros = strip_comments_and_strings(text)
    code = blank_preprocessor(code_with_macros)
    list_block = _find_blocks(code)
    if list_block is None:
        return None
    map_previous: dict[str, Block] = {}
    list_gap: list[Gap] = []
    for block in list_block:
        first = map_previous.get(block.name)
        if first is not None:
            list_gap.append(Gap(first, block, _describe_gap(text, code_with_macros, code, first, block)))
        map_previous[block.name] = block
    return list_gap


def _indent_gap(lines: list[str]) -> list[str]:
    """틈의 줄을 블록 안 들여쓰기로 옮긴다 — 전처리 줄(이어 쓴 줄 포함)과 빈 줄은 그대로다."""
    list_result: list[str] = []
    continued = False
    for line in lines:
        preprocessor = continued or line.lstrip().startswith("#")
        continued = preprocessor and line.endswith("\\")
        list_result.append(line if preprocessor or not line.strip() or line.startswith(INDENT) else INDENT + line)
    return list_result


def _trim_blank_head(lines: list[str]) -> list[str]:
    index = 0
    while index < len(lines) and not lines[index].strip():
        index += 1
    return lines[index:]


def _merge_one(text: str, gap: Gap) -> str:
    first, second = gap.first, gap.second
    close_line = text.rfind("\n", 0, first.close) + 1
    close_end = text.find("\n", first.close)
    tail = text[first.close + 1:close_end]
    head_end = text.find("\n", second.open)
    head_end = len(text) if head_end < 0 else head_end
    between = text[close_end + 1:text.rfind("\n", 0, second.start) + 1]
    list_gap_line = between.split("\n")
    if CLOSING_COMMENT.fullmatch(tail) is None:
        list_gap_line.insert(0, tail.strip())
    # `namespace sw` 와 `{` 사이 · `{` 뒤의 주석도 잃지 않는다
    for piece in (text[second.start:second.open], text[second.open + 1:head_end]):
        comment = re.search(r"/[/*].*", piece, re.S)
        if comment:
            list_gap_line.append(comment.group(0).rstrip())
    list_gap_line = _trim_blank_head(_trim_blank_head(list_gap_line)[::-1])[::-1]
    body = text[:close_line].rstrip()
    rest = "\n".join(_trim_blank_head(text[head_end + 1:].split("\n")))
    middle = ""
    if list_gap_line:
        # 원문에서 틈의 주석이 다음 블록에 붙어 있었으면(빈 줄 없음) 그대로 붙인다
        attached = between.endswith("\n") and not between.endswith("\n\n")
        middle = "\n".join(_indent_gap(list_gap_line)) + ("\n" if attached else "\n\n")
    if rest.startswith("}"):
        middle = middle.rstrip("\n") + "\n" if middle else ""
    separator = "\n" if body.endswith("{") or (not middle and rest.startswith("}")) else "\n\n"
    return body + separator + middle + rest


def _summarize(text: str) -> tuple[list[str], list[str], list[str]]:
    """(코드 낱말, 전처리 줄, 주석 줄) — 합치기 앞뒤를 견주는 요약."""
    code_with_macros = strip_comments_and_strings(text)
    list_token = CODE_TOKEN.findall(blank_preprocessor(code_with_macros))
    list_directive = [line.strip() for line, masked in zip(text.split("\n"), code_with_macros.split("\n")) if masked.lstrip().startswith("#")]
    list_comment = [line.strip() for match in CPP_TOKEN.finditer(text) if re.match(CPP_COMMENT_PATTERN, match.group(), re.S)
                    for line in match.group().split("\n")]
    return list_token, list_directive, sorted(list_comment)


def _verify_merge(old: str, new: str, gap: Gap) -> None:
    """지운 것이 앞 블록의 `}` · 뒤 블록의 머리 · 닫는 주석뿐인지 본다. 어긋나면 쓰지 않고 멈춘다(컴파일하지 않고 적용하는 도구다)."""
    old_token, old_directive, old_comment = _summarize(old)
    new_token, new_directive, new_comment = _summarize(new)
    code = blank_preprocessor(strip_comments_and_strings(old))
    expected = CODE_TOKEN.findall(code[:gap.first.close]) + CODE_TOKEN.findall(code[gap.second.open + 1:])
    dropped = old[gap.first.close + 1:old.find("\n", gap.first.close)]
    if dropped.strip() and CLOSING_COMMENT.fullmatch(dropped):
        old_comment.remove(dropped.strip())
    if new_token != expected or new_directive != old_directive or new_comment != old_comment:
        raise ValueError(f"{get_line_of(old, gap.second.start)} 줄: 합친 글의 코드 · 전처리 · 주석이 원문과 다르다")


def merge_text(text: str) -> tuple[str, int]:
    """합칠 수 있는 틈을 모두 합친 글(줄 끝 LF)과 합친 수."""
    count = 0
    while True:
        gap = next((gap for gap in find_gap_list(text) or [] if not gap.reason), None)
        if gap is None:
            return text, count
        merged = _merge_one(text, gap)
        _verify_merge(text, merged, gap)
        text = merged
        count += 1


# ------------------------------------------------------------------------------
# C++ 글에서 함수 정의와 람다의 본문 범위를 찾아 이름을 붙이는 공용 도우미다. 예외 표를 `경로|함수` 열쇠로 두는 규칙(code-patterns 의 `assetEntrance` ·
# `frameIntern`)이 모두 이것으로 "이 자리를 담은 함수" 를 정한다 — 규칙마다 정의 줄 패턴을 따로 두다 보니 한쪽만 고친 근사가 갈렸다.
#
# - 함수: 반환 형식 · 이름 · 인자 · `{` 꼴의 정의(`형식::함수` 는 적힌 그대로). 제어문(`else if` 등)은 함수가 아니다. 생성자(반환 형식 없음)는 보지 않는다.
# - 람다: `[캡처]( 인자 ) {` · `[캡처] {` 를 담은 함수(또는 람다) 이름 + `#lambda<순번>`(담은 것 안에서 나온 차례, 1 부터) — 예외 함수 안에 새 람다가 생기면
#   열쇠가 달라져 걸린다.
# - 근사다: 매크로가 만든 함수 · 여러 줄에 걸친 반환 형식은 이름을 얻지 못한다(그 자리는 `?`).
# ------------------------------------------------------------------------------
FUNCTION_HEAD = re.compile(
    r"^[ \t]*(?:template\s*<[^>]*>\s*)?(?:\[\[nodiscard\]\]\s*)?(?:[\w:<>,]+[ \t*&]+)+([\w:~]+)[ \t]*"
    r"\((?:[^;{}()]|\([^;{}()]*\)|\{[^;{}()]*\})*\)\s*(?:const\s*)?(?:(?:override|final|noexcept)\s*)*(?:->\s*[\w:<>*&]+\s*)?\{",
    re.M,
)
LAMBDA_HEAD = re.compile(r"(?<![\w\]\)>])\[[^\[\]\n;]*\]\s*(?:\((?:[^;{}()]|\([^;{}()]*\))*\)\s*)?(?:mutable\s*)?(?:->\s*[\w:<>*&]+\s*)?\{")
CONVERSION_HEAD = re.compile(r"(?:^|(?<=\s))((?:[\w:]+::)?operator)[ \t]+$")   # 이름 자리 앞 — 변환 연산자(`explicit operator bool(`)의 이름은 `operator bool` 이다
#: `FUNCTION_HEAD` 의 이름 자리에 와도 함수가 아닌 낱말 — 제어문(`if constexpr (` 는 `constexpr` 이 이름 자리다)과 멤버 뒤의 주석 매크로(`uint32 _n SW_GUARDED_BY( m ){ 0 };`).
NOT_FUNCTION_NAMES = frozenset({"if", "constexpr", "for", "while", "switch", "catch", "return", "else", "do", "sizeof", "decltype", "SW_GUARDED_BY"})
UNKNOWN = "?"


@dataclass(frozen=True)
class FunctionSpan:
    name: str
    open_index: int   # 여는 `{`
    close_index: int  # 닫는 `}`(없으면 글 끝)


def find_function_spans(code: str) -> list[FunctionSpan]:
    """주석을 지운 @p code 의 함수 · 람다 본문 범위를 여는 자리 순서로 돌려준다."""
    list_head: list[tuple[int, str | None]] = []   # (여는 자리, 함수 이름 — 람다면 None)
    for match in FUNCTION_HEAD.finditer(code):
        if match.group(1) not in NOT_FUNCTION_NAMES:
            conversion = CONVERSION_HEAD.search(code[match.start():match.start(1)])
            list_head.append((match.end() - 1, f"{conversion.group(1)} {match.group(1)}" if conversion is not None else match.group(1)))
    for match in LAMBDA_HEAD.finditer(code):
        list_head.append((match.end() - 1, None))
    list_head.sort()
    list_span: list[FunctionSpan] = []
    list_open: list[FunctionSpan] = []          # 지금 자리를 담은 범위들(바깥부터)
    lambda_count: dict[int, int] = {}           # 담은 범위의 여는 자리 → 그 안 람다 수
    for open_index, name in list_head:
        while list_open and list_open[-1].close_index < open_index:
            list_open.pop()
        if name is None:
            parent = list_open[-1] if list_open else None
            parent_key = parent.open_index if parent is not None else -1
            lambda_count[parent_key] = lambda_count.get(parent_key, 0) + 1
            name = f"{parent.name if parent is not None else UNKNOWN}#lambda{lambda_count[parent_key]}"
        span = FunctionSpan(name, open_index, match_brace(code, open_index))
        list_span.append(span)
        list_open.append(span)
    return list_span
