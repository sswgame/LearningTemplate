"""
Scripts/lint/forward_declarations.py

전방 선언으로 충분한 헤더 include 판정(cpp-style 규칙 28, `docs/agents/CppStyle.md` "Includes and layers"). 헤더 H 가 `#include "P"` 를 하는데
P 가 주는 이름을 포인터 · 참조 · 함수 선언의 인자 · 반환으로만 쓰면 그 include 는 `class X;` 로 바꿀 수 있다.

거짓 후보가 커밋을 막지 않게 보수적으로 판정한다. 하나라도 걸리면 후보에서 뺀다.
- P 가 주는 이름 가운데 클래스 정의(이름공간 자리, 템플릿 아님)가 아닌 것(매크로 · 열거 · 별칭 · 함수 · 변수 · 템플릿 · 안쪽 형식 · 앞 선언만 한 이름)을 H 가 쓴다.
- 클래스 이름을 인라인 본문 · 템플릿 인자 · `X::` · 값 멤버 · 기본 인자 · 매크로 인자 · 리플렉션 매크로가 붙은 선언에서 쓴다.
- 그 형식으로 선언한 멤버 · 변수가 인라인 본문에 나온다(`(void)x` 만 뺀다). 매개변수는 그 함수 본문만 본다. 공변 반환(`override`)도 완전한 형식이 필요하다.
- H 가 `.x` · `->x` 로 부르는 이름이 그 클래스 몸통에 있다(다른 헤더의 함수가 돌려준 참조로 멤버를 부르는 꼴).
- P 가 거쳐서 끌어오는 헤더의 이름을 H 가 쓰는데 H 의 다른 include 로는 닿지 않는다(전이 include 에 기댄다). pch 는 세지 않는다.

뽑기(`collect_provided_names` · `collect_header_uses`)는 파일 하나의 글만 보고 JSON 으로 쓸 수 있는 사실을 낸다. 주는 이름은 `index_cache` 요약에 둔다.
판정(`find_forward_declared_names` · `find_candidates`)은 그 사실과 include 그래프로 낸다.
"""

from __future__ import annotations

import bisect
import re
from typing import Callable, Iterable, Mapping

from common.cpp_text import strip_code, strip_comments_and_strings
from lint.rules.header_include_limits import compute_closure

IDENTIFIER = re.compile(r"\b[A-Za-z_]\w*\b")
MACRO_NAME = re.compile(r"^[A-Z][A-Z0-9_]*$")
DEFINE_LINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)((?:[^\n]*\\\n)*[^\n]*)", re.M)
TYPE_HEAD = re.compile(r"(?<![\w<,(])(class|struct|union|enum)\b([^(){};=]*)$")
ATTRIBUTE = re.compile(r"\[\[[^\]]*\]\]|\balignas\s*\([^()]*\)")
REFLECTION_MACRO = re.compile(r"\b(?:PROPERTY|FUNCTION|EVENT|REFLECT\w*|ENUMERATOR)\s*\(")
TEMPLATE_HEAD = re.compile(r"\btemplate\s*<")
VOID_CAST = r"\(\s*void\s*\)\s*{}\b"
SEMICOLON_NEXT = re.compile(r"\s*;")
OWN_FORWARD = re.compile(r"(?<!\bfriend )\b(?:class|struct|union)\s+(\w+)\s*;")   # friend 선언은 이름공간 찾기에 이름을 내지 않는다
MACRO_CALL_END = re.compile(r"\b[A-Z][A-Z0-9_]*\s*$")
POINTER_TAIL = re.compile(r"\s*(?:const\s*)?(?:\*|&&?)(?:\s*(?:const\b|\*|&))*\s*(\w*)\s*(.?)")
NULL_DEFAULT = re.compile(r"=\s*nullptr\b")
VALUE_TAIL = re.compile(r"\s*(\w+)?\s*([(,)])")
CLASS_LIKE = re.compile(r"[A-Z](?![A-Z0-9_]*\b)\w*")   # 클래스 이름 꼴(파스칼). 대문자 매크로는 아니다
DECLARATION_TAIL = re.compile(r"\s*(?:const\b|noexcept\b|override\b|final\b|&&?|\s)*(?:=\s*(?:0|default|delete)\s*)?;")
KEYWORDS = frozenset("""alignas alignof and asm auto bool break case catch char char16_t char32_t class const constexpr const_cast continue decltype default
    delete do double dynamic_cast else enum explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not
    nullptr operator or private protected public register reinterpret_cast return short signed sizeof static static_assert static_cast struct switch
    template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while override final""".split())


class BraceMap:
    """중괄호 몸통의 종류 — `code`(함수 · 람다 · 초기값), 형식(`class` · `struct` · `union` · `enum`), `namespace`. 코드 몸통 안은 모두 코드다."""

    def __init__(self, code: str) -> None:
        self.code_spans: list[tuple[int, int]] = []                        # 가장 바깥 코드 몸통
        self.type_spans: list[tuple[int, int, str, str, bool, int]] = []   # (열림, 닫힘, 낱말, 이름, 템플릿인가, 감싼 형식 수)
        self.namespace_spans: list[tuple[int, int, str]] = []
        stack: list[tuple[int, str, str, str, bool]] = []
        boundary = 0
        for match in re.finditer(r"[{};]", code):
            index = match.start()
            char = match.group()
            if char == "{":
                if stack and stack[-1][1] == "code":
                    stack.append((index, "code", "", "", False))
                else:
                    stack.append((index, *self.classify(code[boundary:index])))
            elif char == "}" and stack:
                open_index, kind, keyword, name, is_template = stack.pop()
                if kind == "code" and all(entry[1] != "code" for entry in stack):
                    self.code_spans.append((open_index, index))
                elif kind == "type":
                    self.type_spans.append((open_index, index, keyword, name, is_template, sum(entry[1] == "type" for entry in stack)))
                elif kind == "namespace":
                    self.namespace_spans.append((open_index, index, name))
            boundary = index + 1
        self.code_spans.sort()
        self._code_starts = [start for start, _ in self.code_spans]

    @staticmethod
    def classify(head: str) -> tuple[str, str, str, bool]:
        """`{` 앞 글(앞 `;` · `{` · `}` 뒤부터)로 몸통 종류를 정한다 — (종류, 형식 낱말, 이름, 템플릿인가)."""
        head = ATTRIBUTE.sub(" ", head)
        if re.search(r"\bnamespace\b", head) and "(" not in head:
            names = re.findall(r"\bnamespace\s+([\w:]+)", head)
            return "namespace", "", names[-1] if names else "", False
        if re.search(r"\bextern\s*$", head):
            return "namespace", "", "", False   # extern "C" { (문자열은 지워져 있다)
        match = TYPE_HEAD.search(head)
        if match is None:
            return "code", "", "", False
        before_base = re.split(r"(?<!:):(?!:)", match.group(2), maxsplit=1)[0]
        names = [word for word in IDENTIFIER.findall(before_base) if word not in ("final", "class", "struct") and MACRO_NAME.match(word) is None]
        return "type", match.group(1), names[-1] if names else "", TEMPLATE_HEAD.search(head[:match.start()]) is not None

    def in_code(self, index: int) -> bool:
        position = bisect.bisect_right(self._code_starts, index) - 1
        return position >= 0 and self.code_spans[position][0] < index < self.code_spans[position][1]

    def code_span_after(self, index: int) -> tuple[int, int] | None:
        """@p index 뒤에 바로 열리는 코드 몸통(매개변수 목록 `)` 뒤의 `{`)."""
        position = bisect.bisect_left(self._code_starts, index)
        return self.code_spans[position] if position < len(self.code_spans) else None

    def enclosing_type(self, index: int) -> tuple[int, int, str, str, bool, int] | None:
        best = None
        for span in self.type_spans:
            if span[0] < index < span[1] and (best is None or span[0] > best[0]):
                best = span
        return best

    def namespace_of(self, index: int) -> str:
        return "::".join(name for start, end, name in sorted(self.namespace_spans) if start < index < end and name)


def blank_spans(code: str, spans: Iterable[tuple[int, int]]) -> str:
    """몸통(여는 · 닫는 중괄호 사이)을 공백으로 지운다. 줄 바꿈은 둔다."""
    pieces = list(code)
    for start, end in spans:
        for index in range(start + 1, end):
            if pieces[index] != "\n":
                pieces[index] = " "
    return "".join(pieces)


def collect_provided_names(text: str) -> dict:
    """
    파일이 주는 이름(색인 사실). `classes`: 이름공간 자리의 템플릿 아닌 클래스 정의 → [낱말, 이름공간], `others`: 그 밖에 이 파일이 선언하는 이름
    (매크로 · 열거와 열거자 · 별칭 · 함수 · 변수 · 템플릿 · 안쪽 형식 · 정의 없이 앞 선언만 한 형식), `members`: 클래스 → 몸통의 낱말.
    """
    code = strip_code(text)
    braces = BraceMap(code)
    classes: dict[str, list[str]] = {}
    others: set[str] = {match.group(1) for match in DEFINE_LINE.finditer(strip_comments_and_strings(text))}
    members: dict[str, list[str]] = {}
    for start, end, keyword, name, is_template, depth in braces.type_spans:
        if braces.in_code(start) or name == "":
            continue
        body = code[start + 1:end]
        if keyword == "enum":
            others.add(name)
            while True:
                stripped = re.sub(r"\([^()]*\)", " ", body)
                if stripped == body:
                    break
                body = stripped
            others.update(IDENTIFIER.findall(body))
        elif depth or is_template:
            others.add(name)
        else:
            classes[name] = [keyword, braces.namespace_of(start)]
            members[name] = sorted(set(IDENTIFIER.findall(body)) - KEYWORDS)
    flat = blank_spans(code, braces.code_spans + [(start, end) for start, end, *_ in braces.type_spans])
    forward: set[str] = set()
    for statement in re.split(r"[;{}]", flat):
        statement = statement.strip()
        if statement == "" or TYPE_HEAD.search(ATTRIBUTE.sub(" ", statement)) and re.search(r"\b(class|struct|union|enum)\s+[\w\s]*$", statement) is None:
            continue
        if re.match(r"^(?:using\s+namespace|namespace)\b", statement):
            continue
        declared = re.search(r"\b(?:class|struct|union)\s+(\w+)\s*$", statement)
        if declared:
            forward.add(declared.group(1))
            continue
        alias = re.search(r"\busing\s+(\w+)\s*=", statement)
        if alias:
            others.add(alias.group(1))
            continue
        names = [word for word in re.findall(r"(\w+)\s*\(", statement) if word not in KEYWORDS and MACRO_NAME.match(word) is None]
        if names:
            others.add(names[0])
            continue
        head = re.split(r"[=\[{]", statement, maxsplit=1)[0]
        words = [word for word in IDENTIFIER.findall(head) if word not in KEYWORDS]
        if words:
            others.add(words[-1])
    others |= forward - classes.keys()
    others -= classes.keys()
    return {"classes": classes, "others": sorted(others), "members": members}


def find_enclosing_paren(code: str, index: int, limit: int) -> int:
    """@p index 를 감싼 `(` 자리(문장 머리 @p limit 까지 찾는다). 없으면 -1."""
    depth = 0
    for position in range(index - 1, limit - 1, -1):
        char = code[position]
        if char == ")":
            depth += 1
        elif char == "(":
            if depth == 0:
                return position
            depth -= 1
        elif char in ";{}" and depth == 0:
            return -1
    return -1


def find_close_paren(code: str, open_index: int) -> int:
    depth = 0
    for position in range(open_index, len(code)):
        if code[position] == "(":
            depth += 1
        elif code[position] == ")":
            depth -= 1
            if depth == 0:
                return position
    return len(code)


def statement_start(code: str, index: int) -> int:
    position = max(code.rfind(";", 0, index), code.rfind("{", 0, index), code.rfind("}", 0, index))
    return position + 1


def classify_use(code: str, braces: BraceMap, start: int, end: int) -> tuple[str, str, int, tuple[int, int] | None]:
    """
    낱말 하나의 쓰임 — (`light` · `heavy`, 그 형식으로 선언한 이름, 그 이름의 자리, 그 이름을 볼 범위). light 는 포인터 · 참조 · 함수 선언의 값 인자 · 값 반환 · 앞 선언이다.
    범위가 None 이면 파일 전체를 본다(멤버 · 반환 함수), (-1, -1) 이면 보지 않는다(본문 없는 선언의 매개변수), 아니면 그 함수 본문만.
    """
    heavy = ("heavy", "", -1, None)
    if braces.in_code(start):
        return heavy
    before = code[max(0, start - 80):start].rstrip()   # 앞 글은 짧은 창만 본다(낱말마다 파일 앞부분을 자르면 큰 헤더에서 느리다)
    if before.endswith("::"):
        qualifier = re.search(r"(\w*)\s*::$", before).group(1)
        if qualifier and qualifier[0].isupper():
            return heavy   # 클래스 안쪽 형식일 수 있다
    if re.search(r"\b(?:class|struct|union)$", before) and SEMICOLON_NEXT.match(code, end):
        return "light", "", -1, None   # 앞 선언 · friend
    head = statement_start(code, start)
    if REFLECTION_MACRO.search(code, head, start):
        return heavy
    paren = find_enclosing_paren(code, start, head)
    if paren >= 0 and MACRO_CALL_END.search(code[max(0, paren - 80):paren]):
        return heavy   # 매크로 인자
    pointer = POINTER_TAIL.match(code, end)
    if pointer:
        name, position, next_char = pointer.group(1), pointer.start(1), pointer.group(2)
        if next_char == "=" and NULL_DEFAULT.match(code, pointer.end() - 1) is None:
            return heavy   # 기본 인자 · 기본값이 값을 만든다(`const X& x = {}` · `= X()`)
        if next_char == "(" and name:
            close = find_close_paren(code, pointer.end() - 1)
            semicolon = code.find(";", close)
            tail = code[close + 1:semicolon if semicolon >= 0 else len(code)]
            if re.search(r"\b(?:override|final)\b", tail.split("{", 1)[0]):
                return heavy   # 공변 반환은 완전한 형식이 필요하다
            return "light", name, position, None
        if paren >= 0 and name:   # 매개변수 — 그 함수 본문(있으면)만 본다
            close = find_close_paren(code, paren)
            body = braces.code_span_after(close)
            gap = code[close + 1:body[0]] if body else ";"
            if ";" in gap:
                return "light", name, position, (-1, -1)
            if re.fullmatch(r"(?:\s|const\b|noexcept\b|override\b|final\b|->[\w\s:<>*&,]*)*", gap):
                return "light", name, position, body
            return "light", name, position, None   # 생성자 초기화 목록 — 파일 전체를 본다
        return "light", name, position, None
    value = VALUE_TAIL.match(code, end)
    if value is None:
        return heavy
    if value.group(2) == "(":
        if value.group(1) is None:
            return heavy   # 생성 · 함수 꼴 캐스트
        close = find_close_paren(code, value.end() - 1)
    elif paren >= 0:
        close = find_close_paren(code, paren)   # 값 인자
    else:
        return heavy
    return ("light", "", -1, None) if DECLARATION_TAIL.match(code, close + 1) else heavy


def collect_header_uses(text: str) -> dict:
    """
    헤더가 낱말을 쓰는 꼴(색인 사실) — `light`: 쓰임이 모두 light 인 클래스 꼴 낱말, `heavy`: 그 밖에 쓴 낱말 전부, `access`: `.x` · `->x` 의 x.
    파스칼 꼴이 아닌 낱말은 쓰임을 가리지 않고 heavy 로 둔다(클래스 이름은 파스칼이다. 아니면 후보에서 빠질 뿐이다).
    """
    code = strip_code(text)
    braces = BraceMap(code)
    heavy: set[str] = set()
    light: set[str] = set()
    tracked: list[tuple[str, str, int, tuple[int, int] | None]] = []
    for match in IDENTIFIER.finditer(code):
        word = match.group()
        if word in heavy or word in KEYWORDS:
            continue
        if CLASS_LIKE.fullmatch(word) is None:
            heavy.add(word)
            continue
        kind, declared, position, scope = classify_use(code, braces, match.start(), match.end())
        if kind == "heavy":
            heavy.add(word)
            continue
        light.add(word)
        if declared:
            tracked.append((word, declared, position, scope))
    for word, declared, position, scope in tracked:
        if word in heavy or (scope is not None and scope[0] < 0):
            continue
        start, end = scope if scope is not None else (0, len(code))   # 멤버 · 반환 함수는 파일 전체(인라인 본문 · 생성자 초기화 목록)
        void_starts = {match.end() - len(declared) for match in re.finditer(VOID_CAST.format(declared), code[start:end])}
        if any(match.start() not in void_starts and start + match.start() != position for match in re.finditer(rf"\b{declared}\b", code[start:end])):
            heavy.add(word)
    for match in DEFINE_LINE.finditer(strip_comments_and_strings(text)):
        heavy.update(IDENTIFIER.findall(match.group(2)))
    own = {span[3] for span in braces.type_spans if span[3]} | set(OWN_FORWARD.findall(code))
    return {"light": sorted(light - heavy), "heavy": sorted(heavy - KEYWORDS), "access": sorted(set(re.findall(r"(?:\.|->)\s*([A-Za-z_]\w*)", code))),
            "own": sorted(own)}


def find_forward_declared_names(uses: Mapping, provided: Mapping, closure_names: Iterable[str]) -> list[str]:
    """
    헤더 사실 @p uses 와 include 한 파일 P 의 사실 @p provided 로, 앞 선언으로 바꿀 수 있으면 H 가 쓰는 P 의 클래스 이름들(정렬), 아니면 빈 목록.
    @p closure_names 는 P 가 거쳐서 끌어오되 H 의 다른 include 로는 닿지 않는 헤더들이 주는 이름이다.
    """
    light, heavy = set(uses["light"]), set(uses["heavy"])
    used_all = light | heavy
    classes = provided["classes"]
    used = sorted(name for name in classes if name in used_all)
    if not used or any(name in heavy for name in used):
        return []
    used_elsewhere = used_all - set(uses["own"]) - set(used)   # H 가 스스로 정의 · 앞 선언한 이름은 P 에 기대지 않는다
    if used_elsewhere & set(provided["others"]) or used_elsewhere & set(closure_names):
        return []
    access = set(uses["access"])
    if any(access & set(provided["members"].get(name, ())) for name in used):
        return []
    return used


def find_candidates(edges: Mapping[str, list[str]], list_pair: Iterable[tuple[str, str]], map_uses: Mapping[str, Mapping],
                    provided_of: Callable[[str], Mapping | None]) -> dict[tuple[str, str], list[str]]:
    """
    (헤더 H, H 가 include 한 헤더 P) 쌍마다, 앞 선언으로 바꿀 수 있으면 H 가 쓰는 P 의 클래스 이름들. 경로는 Source 기준이고 @p edges 는 `header_include_limits.read_edges` 다.
    @p map_uses 는 H 의 `collect_header_uses`, @p provided_of 는 파일의 `collect_provided_names`(없으면 None)다.
    P 의 닫힘 가운데 H 의 다른 include 로 닿지 않는 파일은 H · P 만으로 거른 쌍에만 걷는다.
    """
    first = [(header, include) for header, include in list_pair
             if header in map_uses and (provided := provided_of(include)) is not None and find_forward_declared_names(map_uses[header], provided, ())]
    map_closure: dict[str, set[str]] = {}

    def closure(path: str) -> set[str]:
        if path not in map_closure:
            map_closure[path] = compute_closure(edges, path) | {path}
        return map_closure[path]

    map_need: dict[tuple[str, str], set[str]] = {}
    for header, include in first:
        other: set[str] = set()
        for path in edges.get(header, ()):
            if path != include:
                other |= closure(path)
        map_need[(header, include)] = closure(include) - other - {include}
    result: dict[tuple[str, str], list[str]] = {}
    for (header, include), set_path in map_need.items():
        names: set[str] = set()
        for path in set_path:
            provided = provided_of(path)
            if provided:
                names |= set(provided["classes"]) | set(provided["others"])
        used = find_forward_declared_names(map_uses[header], provided_of(include), names)
        if used:
            result[(header, include)] = used
    return result
