"""
Scripts/refactor/error_text.py

`Error` 를 문장 · 대상 둘로 펼쳐 서식에 넘긴 자리(`"%# (%#)", e.message(), e.detail()`)를 `"%#", e` 로 바꾼다. 서식 글의 두 자리와 그 사이 글
(` (…)` · `: ` · ` '…'` · ` - ` …)은 `%#` 하나가 된다 — `formatString` 이 Error 를 `문장: 대상`(대상이 비면 문장만)으로 쓴다.
옛 바닥에서 갈라진 갈래를 합친 뒤에도 다시 돌린다. 저절로 못 바꾸는 자리(서식 글이 리터럴이 아님 · 자리 수와 인자 수가 어긋남 · 모르는 사이 글 ·
두 인자의 받는 식이 다름)는 줄과 까닭을 찍고 손으로 고친다.

  py -3 -m Scripts error-text [--dry-run] [경로 …]   # 경로가 없으면 Source · Test
"""

from __future__ import annotations

import argparse
import re
from dataclasses import dataclass
from pathlib import Path

from common.cpp_text import CPP_TOKEN, get_line_of, strip_code
from common.exit_code import ExitCode
from common.script_command import Command, ScriptContext
from lint.rules.code_patterns.hand_written_patterns import ERROR_TEXT_PATTERN

#: 받는 식(이름 · 멤버 · 부르기 · 첨자 사슬)과 `.message(), <같은 식>.detail()`. 두 받는 식은 글자까지 같아야 한다.
RECEIVER = r"[A-Za-z_]\w*(?:\s*(?:\.|->|::)\s*[A-Za-z_]\w*|\s*\(\s*\)|\s*\[[^\[\]\n]*\])*"
PAIR = re.compile(rf"(?<![\w.>:])(?P<recv>{RECEIVER})\s*(?P<op>\.|->)\s*message\s*\(\s*\)\s*,\s*(?P=recv)\s*(?P=op)\s*detail\s*\(\s*\)")
#: 받는 식을 가리지 않고 센다(전 · 후 수와 손으로 고칠 자리). 린트 `_errorText` 와 같은 판정이다.
LOOSE_PAIR = ERROR_TEXT_PATTERN
#: `formatString` 이 인자 하나를 먹는 자리: `%#` 와 printf 변환(`%%` 는 자리가 아니다).
PLACEHOLDER = re.compile(r"%%|%#|%[-+0]*\d*(?:\.\d+)?(?:ll|l|z|h|j|t)?[diuxXoeEfFgGscp]")
#: 두 자리 사이 글 → 둘째 자리 뒤에 와야 할 닫는 글. 닫는 글이 빈 것은 사이 글만 지운다.
SEPARATORS = {" (": ")", " '": "'", " [": "]", " \\\"": "\\\"", ": ": "", " - ": "", " — ": "", " ": "", ", ": ""}


@dataclass(frozen=True)
class Edit:
    start: int
    end: int
    text: str


def _find_call_open(code: str, index: int) -> int | None:
    """@p index 를 감싼 부르기의 `(` 자리(없으면 None)."""
    depth = 0
    for position in range(index - 1, -1, -1):
        char = code[position]
        if char in ")]}":
            depth += 1
        elif char in "([{":
            if depth == 0:
                return position if char == "(" else None
            depth -= 1
        elif char == ";" and depth == 0:
            return None
    return None


def _split_arguments(code: str, open_index: int) -> list[tuple[int, int]]:
    """`(` 에서 닫는 `)` 까지 맨 바깥 쉼표로 나눈 인자의 (시작, 끝) 목록."""
    list_span: list[tuple[int, int]] = []
    depth = 0
    start = open_index + 1
    for position in range(open_index + 1, len(code)):
        char = code[position]
        if char in "([{":
            depth += 1
        elif char in ")]}":
            if depth == 0:
                list_span.append((start, position))
                return list_span
            depth -= 1
        elif char == "," and depth == 0:
            list_span.append((start, position))
            start = position + 1
    return list_span


def _find_literals(text: str, start: int, end: int) -> list[tuple[int, int]]:
    """@p text 의 [start, end) 안 문자열 리터럴 몸통(따옴표 안)의 (시작, 끝) 목록."""
    return [(match.start("body"), match.end("body")) for match in CPP_TOKEN.finditer(text, start, end) if match.group("body") is not None]


def _plan_site(text: str, code: str, pair: re.Match[str]) -> tuple[list[Edit], str] | str:
    """자리 하나를 바꾸는 고침과 사이 글, 못 바꾸면 까닭."""
    open_index = _find_call_open(code, pair.start())
    if open_index is None:
        return "감싼 부르기를 못 찾음"
    list_argument = _split_arguments(code, open_index)
    message_index = next((index for index, (start, end) in enumerate(list_argument) if start <= pair.start() < end), None)
    if message_index is None or message_index + 1 >= len(list_argument) or list_argument[message_index + 1][1] < pair.end():
        return "두 인자가 한 부르기의 이웃 인자가 아님"
    format_index = None
    for index in range(message_index - 1, -1, -1):
        start, end = list_argument[index]
        if code[start:end].replace('"', "").strip() == "" and "%" in text[start:end]:   # strip_code 는 따옴표를 남기고 몸통만 지운다
            format_index = index
            break
    if format_index is None:
        return "서식 글이 리터럴이 아님"
    list_literal = _find_literals(text, *list_argument[format_index])
    list_placeholder = [(match.start(), match.end(), match.group(0)) for start, end in list_literal for match in PLACEHOLDER.finditer(text, start, end) if match.group(0) != "%%"]
    if len(list_placeholder) != len(list_argument) - format_index - 1:
        return "서식 자리 수와 인자 수가 어긋남"
    slot = message_index - format_index - 1
    (first_start, first_end, first), (second_start, second_end, second) = list_placeholder[slot], list_placeholder[slot + 1]
    literal_end = next(end for start, end in list_literal if start <= first_start < end)
    if first != "%#" or second != "%#" or second_end > literal_end:
        return "두 자리가 한 리터럴의 `%#` 둘이 아님"
    separator = text[first_end:second_start]
    if separator not in SEPARATORS:
        return f"모르는 사이 글 '{separator}'"
    closer = SEPARATORS[separator]
    if text[second_end:second_end + len(closer)] != closer:
        return f"사이 글 '{separator}' 의 닫는 글 '{closer}' 가 없음"
    receiver = pair.group("recv")
    argument = f"*{receiver}" if pair.group("op") == "->" else receiver
    return [Edit(first_start, second_end + len(closer), "%#"), Edit(pair.start(), pair.end(), argument)], separator + closer


def rewrite_text(text: str) -> tuple[str, list[str], list[tuple[int, str]]]:
    """바꾼 글, 바꾼 자리의 사이 글 목록, 못 바꾼 자리의 (줄, 까닭) 목록."""
    code = strip_code(text)
    list_edit: list[Edit] = []
    list_separator: list[str] = []
    list_left: list[tuple[int, str]] = []
    list_pair_span: list[tuple[int, int]] = []
    for pair in PAIR.finditer(code):
        list_pair_span.append((pair.start(), pair.end()))
        planned = _plan_site(text, code, pair)
        if isinstance(planned, str):
            list_left.append((get_line_of(text, pair.start()), planned))
            continue
        list_edit.extend(planned[0])
        list_separator.append(planned[1])
    for loose in LOOSE_PAIR.finditer(code):
        if not any(start <= loose.start() < end for start, end in list_pair_span):
            list_left.append((get_line_of(text, loose.start()), "받는 식이 둘이 다르거나 모양을 못 읽음"))
    for edit in sorted(list_edit, key=lambda item: item.start, reverse=True):
        text = text[:edit.start] + edit.text + text[edit.end:]
    return text, list_separator, list_left


def _count_sites(text: str) -> int:
    """주석 · 문자열 밖의 `message(), … detail()` 수."""
    return len(LOOSE_PAIR.findall(strip_code(text)))


class ErrorTextCommand(Command):
    name = "error-text"
    help = "Error 를 문장 · 대상으로 펼친 서식(`\"%# (%#)\", e.message(), e.detail()`)을 `\"%#\", e` 로 바꾼다([--dry-run] [경로 …]) — 못 바꾼 자리는 줄과 까닭을 찍는다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("paths", nargs="*", help="볼 파일 · 폴더(없으면 Source · Test)")
        parser.add_argument("--dry-run", action="store_true", help="고치지 않고 수 · 사이 글 · 못 바꾼 자리만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_root = [Path(path) if Path(path).is_absolute() else context.root / path for path in args.paths] or [context.root / "Source", context.root / "Test"]
        list_file = sorted({file for root in list_root for file in ([root] if root.is_file() else root.rglob("*")) if file.suffix in (".h", ".cpp", ".inl")})
        before = after = 0
        map_separator: dict[str, int] = {}
        list_left: list[str] = []
        changed = 0
        for file in list_file:
            text = file.read_bytes().decode("utf-8")   # 줄 끝(CRLF)을 그대로 둔다
            count = _count_sites(text)
            if count == 0:
                continue
            before += count
            rewritten, list_file_separator, list_file_left = rewrite_text(text)
            for separator in list_file_separator:
                map_separator[separator] = map_separator.get(separator, 0) + 1
            relative = file.relative_to(context.root).as_posix()
            list_left.extend(f"{relative}:{line}: {reason}" for line, reason in list_file_left)
            after += _count_sites(rewritten)
            if rewritten != text:
                changed += 1
                if not args.dry_run:
                    file.write_bytes(rewritten.encode("utf-8"))
        print(f"[error-text] 펼친 자리 {before} → {after}, 바꾼 파일 {changed}{' (dry-run)' if args.dry_run else ''}")
        for separator, count in sorted(map_separator.items(), key=lambda item: -item[1]):
            print(f"  사이 글 '{separator}': {count}")
        for line in list_left:
            print(f"  손으로: {line}")
        return ExitCode.PASSED
