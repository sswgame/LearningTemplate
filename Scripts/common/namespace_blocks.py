"""
Scripts/common/namespace_blocks.py

한 파일에 같은 이름(`sw` · `sw::…`)의 `namespace` 블록이 여럿이면 그 틈을 모두 찾고, 이어진 최상위 블록 둘을 하나로 합친다(`docs/agents/CppStyle.md` — 파일마다 `namespace sw` 블록 하나).
린트 `cpp-style` 은 틈을 모두 짚고, 도구 `merge-namespaces` 는 그 가운데 순서를 바꾸지 않아도 되는 틈(`Gap.reason` 이 빈 글)만 합친다. 나머지는 사람이 순서를 바꿔 합친다.

도구가 합치는 조건은 뜻이 그대로일 때뿐이다. 두 블록 사이(틈)에 주석 · 빈 줄 · include 가 아닌 전처리 줄(안에서 짝이 맞는 `#if … #endif`)만 있어야 한다.
코드가 있으면 이름공간 안으로 옮기면 뜻이 바뀌고 밖에 두려면 순서를 바꿔야 해서 도구는 손대지 않는다.
"""

from __future__ import annotations

import re
from dataclasses import dataclass

from common.cpp_text import CPP_COMMENT_PATTERN, CPP_TOKEN, blank_preprocessor, get_line_of, match_brace, strip_comments_and_strings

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
