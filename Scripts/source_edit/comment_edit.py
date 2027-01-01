"""
Scripts/source_edit/comment_edit.py

주석을 JSON 으로 모으고(`comment-edit collect`), 고친 JSON 을 소스에 되돌려 쓴다(`comment-edit apply`). 대상은 C++ · HLSL · CMake · Python 이다.
"""

from __future__ import annotations

import argparse
import codecs
import collections
import functools
import hashlib
import io
import itertools
import json
import os
import re
import tokenize
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath
from typing import Mapping, Sequence

from common.command_output import Problem, output
from common.comment_text import C_SUFFIXES, CMAKE_SUFFIXES, CMAKE_TOKEN, CODE_SPAN, PYTHON_SUFFIX, blank_spans, find_comment_spans
from common.config_file import read_json
from common.cpp_text import CPP_LITERAL_PATTERN, SKIP_FOLDERS, get_line_of, match_brace, strip_comments_and_strings
from common.file_store import replace_bytes_atomically
from common.git import run_git_bytes, run_git_or_raise
from common.repo_index import ResultStore, compute_blob_id, get_cache_root, list_repo_files
from common.run_process import ExitCode, flat_map_in_interpreters, map_in_threads
from common.script_command import Command, CommandError, ScriptContext
from lint.lint_rule import read_rule_table
from lint.rules.comment_refs import KEEP_MARKER, find_claim_lines, find_missing, is_vocabulary_path, open_vocabulary

SIGNAL_TABLE = Path(__file__).with_name("CommentSignals.json")
EDIT_SUFFIXES = (*(suffix for suffix in C_SUFFIXES if suffix not in (".js", ".ts", ".in")), *CMAKE_SUFFIXES, PYTHON_SUFFIX)
ROOT_SKIP = ("ThirdParty/",)
GENERATED_HEAD = re.compile(r"\A\ufeff?(?:[^\n]*\n)?[^\n]*(?:Generated from |가 지었다\. 손으로 고치지 않는다)")   # 도구가 다시 쓰는 커밋된 파일의 첫 두 줄
HISTORY_WORKERS = 16

TYPE_FILE = "file"
TYPE_DOC = "doc"
TYPE_PLAIN = "plain"
PLACE_OWN = "own"             # 주석만 있는 줄
PLACE_TRAILING = "trailing"   # 코드 뒤
PLACE_INLINE = "inline"       # 코드 사이(`f( /*이름*/ 값 )`)

C_TOKEN = re.compile(rf"(?P<splice>\\\r?\n)|(?P<newline>\n)|(?P<literal>{CPP_LITERAL_PATTERN})|\w+|[^\w\s]", re.S)
CMAKE_CODE = re.compile(rf"{CMAKE_TOKEN.pattern}|\w+|[^\w\s]", re.S)
DOC_MARKER = re.compile(r"///|//!|/\*[*!](?!/)|#:")
FILE_TAG = re.compile(r"@file\b")
BLANK_LINE = re.compile(r"\n[ \t\r]*\n")
STATEMENT_END = re.compile(r"[;{]")
PYTHON_DEFINITION = re.compile(r"@|(?:async\s+def|def|class)\b")
DECLARATION_LENGTH = 200


# ------------------------------------------------------------------------------
# 글 하나의 주석 블록 — 이어진 줄 주석은 한 블록이다. 자리와 들여쓰기를 지켜, 떼어 낸 줄을 그대로 다시 쓰면 바이트가 같다(`render_lines`).
# ------------------------------------------------------------------------------
@dataclass
class CommentBlock:
    """주석 블록 하나 — 글 안의 자리와 JSON 에 적을 것."""

    start: int
    end: int
    line: int
    type: str
    placement: str
    indent: str            # 둘째 줄부터 앞에 붙는 공백
    newline: str
    lines: list[str]       # 들여쓰기를 뗀 줄(주석 기호 포함)
    declaration: str = ""
    code_lines: tuple[int, int] = (0, 0)   # 설명하는 코드의 [첫 줄, 끝 줄]. 모르면 (0, 0)
    signals: dict[str, object] = field(default_factory=dict)


@dataclass
class _SpanGroup:
    """한 블록이 될 이어진 주석들."""

    start: int
    end: int
    family: str
    placement: str
    indent: str
    first_line: int
    last_line: int


def _get_family(comment: str) -> str:
    """이어 붙일 수 있는 줄 주석의 기호. 여러 줄 주석 · 독스트링은 빈 글(늘 홀로 한 블록)."""
    match = re.match(r"///|//!|//|#:|#(?!\[=*\[)", comment)
    return match.group() if match else ""


def _find_line_end(text: str, index: int) -> int:
    """@p index 가 든 줄의 끝(다음 줄의 시작). 마지막 줄이면 글 길이다."""
    end = text.find("\n", index)
    return len(text) if end < 0 else end + 1


def _make_indent(head: str) -> str:
    """주석 앞 글과 같은 너비의 공백(탭은 탭으로 둔다)."""
    return re.sub(r"[^\t]", " ", head)


def _split_block_lines(raw: str, indent: str) -> tuple[list[str], str, str]:
    """블록 원문의 (들여쓰기를 뗀 줄, 줄끝, 뗀 들여쓰기). 그대로 되돌릴 수 없는 블록은 떼지 않는다."""
    newline = "\r\n" if raw.count("\r\n") == raw.count("\n") > 0 else "\n"
    first, *rest = raw.split(newline)
    if not all(line == "" or (line.startswith(indent) and line != indent) for line in rest):
        return [first, *rest], newline, ""
    return [first, *(line[len(indent):] for line in rest)], newline, indent


def render_lines(block: CommentBlock, lines: Sequence[str]) -> str:
    """@p lines 를 @p block 자리에 쓸 글로 바꾼다(`_split_block_lines` 의 반대)."""
    return block.newline.join([lines[0], *(block.indent + line if line else "" for line in lines[1:])])


def _read_python_owners(text: str) -> dict[int, tuple[int, int, str]]:
    """독스트링의 첫 줄 → 그 정의의 (첫 줄, 끝 줄, 선언 글). 모듈 독스트링은 선언 글이 빈 글이다. 문법 오류인 글은 빈 표다(오류는 파이썬이 말한다)."""
    import ast
    try:
        tree = ast.parse(text)
    except SyntaxError:
        return {}
    map_owner: dict[int, tuple[int, int, str]] = {}
    list_row = text.split("\n")
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)) and node.body and ast.get_docstring(node, clean=False) is not None:
            doc = node.body[0]
            if isinstance(node, ast.Module):
                map_owner[doc.lineno] = (0, 0, "")
            else:
                map_owner[doc.lineno] = (doc.end_lineno + 1, node.end_lineno, _make_declaration("\n".join(list_row[node.lineno - 1:doc.lineno - 1])))
    return map_owner


def _make_declaration(code: str) -> str:
    return " ".join(code.split())[:DECLARATION_LENGTH]


def _find_declaration(path: str, text: str, code: str, bare: str, end: int) -> tuple[str, tuple[int, int]]:
    """@p end 에서 끝난 블록 바로 아래(빈 줄 없이) 선언과 그것이 차지하는 줄. @p code 는 주석을, @p bare 는 글까지 지운 같은 길이의 글이다."""
    start = end + len(code[end:]) - len(code[end:].lstrip())
    if start >= len(code) or BLANK_LINE.search(text, end, start) or code[start] == "}":
        return "", (0, 0)
    stop = line_end = len(code[:_find_line_end(code, start)].rstrip("\n"))
    paragraph = BLANK_LINE.search(text, start)
    last = paragraph.start() if paragraph else len(text)
    if path.endswith(C_SUFFIXES) and code[start] != "#":
        terminator = STATEMENT_END.search(bare, start)
        stop = terminator.start() if terminator else line_end
        if terminator and terminator.group() == "{":
            last = match_brace(bare, stop)
    elif path.endswith(PYTHON_SUFFIX) and PYTHON_DEFINITION.match(code, start):
        column = start - (code.rfind("\n", 0, start) + 1)
        head_end = code.find(":\n", start)
        outside = re.compile(rf"\n[ \t]{{0,{column}}}[^ \t\n)]").search(code, max(head_end, start) + 1)
        last = len(code[:outside.start() if outside else len(text)].rstrip())
    return _make_declaration(code[start:stop]), (get_line_of(text, start), get_line_of(text, last))


def read_blocks(path: str, text: str) -> list[CommentBlock]:
    """@p text(BOM 을 뗀 글)의 주석 블록을 나온 차례로. 코드 쪽 정보(선언 · 차지한 줄)도 채운다."""
    list_span = find_comment_spans(path, text)
    if not list_span:
        return []
    code = blank_spans(text, list_span)
    bare = strip_comments_and_strings(text) if path.endswith(C_SUFFIXES) else code
    map_owner = _read_python_owners(text) if path.endswith(PYTHON_SUFFIX) else {}
    list_group: list[_SpanGroup] = []
    line, counted = 1, 0
    for start, end in list_span:
        if text[start:end].endswith("\r"):   # CRLF 글의 줄 주석
            end -= 1
        line += text.count("\n", counted, start)
        counted = start
        head = text[text.rfind("\n", 0, start) + 1:start]
        tail = text[end:_find_line_end(text, end)].strip()
        placement = PLACE_INLINE if tail not in ("", "\\") else PLACE_TRAILING if head.strip() else PLACE_OWN
        group = _SpanGroup(start, end, _get_family(text[start:end]), placement, _make_indent(head), line, line + text.count("\n", start, end))
        previous = list_group[-1] if list_group else None
        if (previous is not None and group.family and placement == PLACE_OWN and not tail and previous.placement != PLACE_INLINE
                and (previous.family, previous.indent, previous.last_line + 1) == (group.family, group.indent, line)):
            previous.end, previous.last_line = end, line
        else:
            list_group.append(group)
    list_block: list[CommentBlock] = []
    for group in list_group:
        start, end = group.start, group.end
        raw = text[start:end]
        lines, newline, indent = _split_block_lines(raw, group.indent)
        if "\n" not in raw and "\r\n" in text[end:end + 2]:
            newline = "\r\n"
        is_docstring = path.endswith(PYTHON_SUFFIX) and not raw.startswith("#")
        owner = map_owner.get(group.first_line) if is_docstring else None
        is_head = not code[:start].replace("#pragma once", "").strip()
        if owner is not None and not owner[2] or not is_docstring and (FILE_TAG.search(raw) or is_head and re.match(r"\r?\n[ \t]*(?:\r?\n|#)|\Z", text[end:])):
            category = TYPE_FILE
        else:
            category = TYPE_DOC if is_docstring or DOC_MARKER.match(raw) else TYPE_PLAIN
        block = CommentBlock(start, end, group.first_line, category, group.placement, indent, newline, lines)
        if owner is not None:
            block.declaration, block.code_lines = owner[2], owner[:2]
        elif group.placement != PLACE_OWN:
            block.declaration = _make_declaration(code[text.rfind("\n", 0, start) + 1:_find_line_end(text, start)])
        elif category != TYPE_FILE:
            block.declaration, block.code_lines = _find_declaration(path, text, code, bare, end)
        list_block.append(block)
    return list_block


def _split_bom(data: bytes) -> tuple[bytes, str]:
    """파일 바이트의 (BOM, 글). 줄 끝은 바꾸지 않는다."""
    bom = codecs.BOM_UTF8 if data.startswith(codecs.BOM_UTF8) else b""
    return bom, data[len(bom):].decode("utf-8")


# ------------------------------------------------------------------------------
# 의심 신호 — 고칠 주석을 고르는 근거일 뿐 판정이 아니다. 글 모양은 표(`CommentSignals.json`)의 정규식, 이름은 저장소 어휘(`comment-refs` 의 사실), 낡음은 git 이 준다.
# ------------------------------------------------------------------------------
SIGNAL_LONG = "long"
SIGNAL_MISSING = "missing_name"   # 우리 이름 꼴(`kX` · `_x` · `SW_X` · camelCase)이거나 개명 이력에 있는데 코드에 없다
SIGNAL_UNKNOWN = "unknown_name"   # 백틱 안 그 밖의 이름이 코드에 없다. 바깥 API 이름이 섞인다
SIGNAL_ANY = "any"                # `--signal any` — 신호가 하나라도 있는 것
SIGNAL_OUTDATED = "outdated"      # 설명하는 코드의 줄이 주석보다 나중에 많이 바뀌었다(문턱은 표의 `_outdated`)

NAME_WORD = re.compile(r"(?<![\w/.\-])[A-Za-z_]\w*(?![\w*<…])", re.A)
OUR_NAME = re.compile(r"SW_[A-Z0-9_]*[A-Z0-9]|gv_\w*[A-Za-z0-9]|_?[a-z][a-z0-9]*(?:[A-Z]+[a-z0-9]+)+|k(?:[A-Z]+[a-z0-9]+){2,}")
OTHER_NAME = re.compile(r"[A-Z][a-z0-9]+[A-Z]\w*")
HISTORY_LINE = re.compile(rb"^([0-9a-f]{40}) \d+ \d+", re.M)
HISTORY_TIME = re.compile(rb"^author-time (\d+)$", re.M)


@dataclass(frozen=True)
class NameTable:
    """주석이 가리킨 이름을 견주는 표 — 코드 · 경로의 낱말, 옛 이름 → 새 이름 안내, 규칙(`comment-refs`)이 이미 없다고 한 이름의 (파일, 줄)."""

    words: frozenset[str]
    renamed: Mapping[str, str]
    missing_by_line: Mapping[tuple[str, int], list[str]]


def _read_name_table(root: Path) -> NameTable:
    list_repo = list_repo_files(root)
    list_vocabulary = [path for path in list_repo if is_vocabulary_path(path)]
    summary = open_vocabulary(root, list_vocabulary).summary
    words = {token[5:] for token in summary if token.startswith("word\t")}
    words.update(re.findall(r"[A-Za-z_]\w*", "\n".join(list_repo)))
    list_missing = find_missing(summary, list_repo)
    missing_by_line: dict[tuple[str, int], list[str]] = collections.defaultdict(list)
    if list_missing:
        for path, line, _, owner, name in find_claim_lines(list_missing, open_vocabulary(root, list_vocabulary, {row[0] for row in list_missing}).map_fact):
            missing_by_line[(path, line)].append(f"{owner}::{name}" if owner else name)
    return NameTable(frozenset(words), read_rule_table(root, "naming-words", "BannedNames")["_bannedNames"], missing_by_line)


def _find_names(path: str, block: CommentBlock, text: str, names: NameTable) -> dict[str, list[str]]:
    missing = {name for line in range(block.line, block.line + len(block.lines)) for name in names.missing_by_line.get((path, line), ())}
    unknown: set[str] = set()
    if KEEP_MARKER not in text:
        for name in set(NAME_WORD.findall(text)) - names.words:
            if name in names.renamed:
                missing.add(f"{name} → {names.renamed[name]}")
            elif OUR_NAME.fullmatch(name):
                missing.add(name)
        unknown = {name for part in CODE_SPAN.findall(text) for name in NAME_WORD.findall(part) if OTHER_NAME.fullmatch(name)} - names.words - set(names.renamed)
    return {signal: sorted(found) for signal, found in ((SIGNAL_MISSING, missing), (SIGNAL_UNKNOWN, unknown)) if found}


def _write_bulk_commits(root: Path, path: Path, file_limit: int) -> None:
    """파일을 @p file_limit 개 넘게 바꾼 커밋(일괄 개명 · 옮기기 · 서식)을 blame 이 건너뛸 목록으로 쓴다. 그런 줄 바뀜은 뜻이 바뀐 것이 아니다."""
    log = run_git_or_raise(["log", "--no-merges", "--no-renames", "--format=%x00%H", "--name-only"], cwd=root)
    list_commit = [entry[:40] for entry in log.split("\0") if entry.count("\n") - 2 > file_limit]
    path.write_text("".join(f"{commit}\n" for commit in list_commit), encoding="utf-8", newline="\n")


def _load_line_times(root: Path, bulk_path: Path, path: str) -> list[int]:
    """줄마다 마지막으로 고친 때(초). git 이 모르는 파일은 빈 목록이다."""
    return_code, blame, _ = run_git_bytes(["blame", "-w", "--ignore-revs-file", str(bulk_path), "--porcelain", "--", path], cwd=root, input_bytes=b"", hook_repository=False)
    if return_code != 0:
        return []
    map_time: dict[bytes, int] = {}
    list_time: list[int] = []
    position = 0
    while (head := HISTORY_LINE.match(blame, position)) is not None:
        content = blame.index(b"\n\t", head.start())   # 머리 줄들 뒤의 코드 줄은 탭으로 시작한다
        if (found := HISTORY_TIME.search(blame, head.end(), content + 1)) is not None:
            map_time[head.group(1)] = int(found.group(1))
        list_time.append(map_time[head.group(1)])
        position = blame.index(b"\n", content + 1) + 1
    return list_time


def _read_line_times(root: Path, list_path: Sequence[str], file_limit: int, *, whole_repo: bool) -> dict[str, list[int]]:
    """파일마다 줄의 때. 저장소 전체는 몇 분이 걸려 내용(블롭 id)이 같은 파일은 지난번 것을 쓴다."""
    store = ResultStore(get_cache_root(root) / "comment-blame", f"bulk{file_limit}")
    map_key = {path: compute_blob_id((root / path).read_bytes()) for path in list_path}
    map_time = {path: found[0] for path, key in map_key.items() if (found := store.find(path, key)) is not None}
    list_left = [path for path in list_path if path not in map_time]
    if list_left:
        store.path.parent.mkdir(parents=True, exist_ok=True)
        bulk_path = store.path.with_suffix(".revs")
        _write_bulk_commits(root, bulk_path, file_limit)
        for path, list_time in zip(list_left, map_in_threads(functools.partial(_load_line_times, root, bulk_path), list_left, HISTORY_WORKERS)):
            map_time[path] = list_time
            store.record(path, map_key[path], list_time)
    if whole_repo:   # 저장은 이번에 물은 파일만 남긴다 — 일부만 본 실행이 나머지를 지우지 않게
        store.save()
    return map_time


def _find_outdated(block: CommentBlock, list_time: Sequence[int], limits: Mapping[str, float]) -> str:
    """주석보다 나중에 고친 코드 줄의 몫과 날 수가 @p limits 를 넘으면 `<나중 줄>/<코드 줄>줄, <며칠>일`. 아니면 빈 글이다."""
    first, last = block.code_lines
    code_time = list_time[first - 1:last] if first else []
    comment_time = max(list_time[block.line - 1:block.line - 1 + len(block.lines)], default=0)
    list_newer = [time for time in code_time if time > comment_time]
    if len(list_newer) <= len(code_time) * limits["lineRatio"]:
        return ""
    days = (max(list_newer) - comment_time) // 86400
    return f"{len(list_newer)}/{len(code_time)}줄, {days}일" if days >= limits["days"] else ""


def find_text_signals(block: CommentBlock, table: Mapping[str, object]) -> dict[str, object]:
    """글만 보고 아는 신호 — 길이와 표의 정규식."""
    text = "\n".join(block.lines)
    signals: dict[str, object] = {}
    if len(text) > table["_longCharacters"][block.type]:
        signals[SIGNAL_LONG] = f"{len(block.lines)}줄 {len(text)}자"
    for name, pattern in table["_patterns"].items():
        if found := sorted({match.group().strip() for match in _compile(pattern).finditer(text)}):
            signals[name] = found
    return signals


@functools.cache
def _compile(pattern: str) -> re.Pattern[str]:
    return re.compile(pattern, re.M)


# ------------------------------------------------------------------------------
# 되돌려 쓰기 — 블록을 지문으로 다시 찾아 갈아 끼우고, 주석을 뺀 토큰이 그대로일 때만 파일을 쓴다.
# ------------------------------------------------------------------------------
def compute_digest(lines: Sequence[str]) -> str:
    """수집할 때의 주석 글 지문. 적용할 때 원문이 그대로인지 본다."""
    return hashlib.sha1("\n".join(lines).encode("utf-8")).hexdigest()[:12]


def _list_python_tokens(text: str) -> list[tuple[int, str]]:
    set_doc = {start for start, _ in find_comment_spans(PYTHON_SUFFIX, text)}
    list_line_start = [0]
    for line in io.StringIO(text).readlines():
        list_line_start.append(list_line_start[-1] + len(line))
    list_token: list[tuple[int, str]] = []
    skip_newline = False
    for token in tokenize.generate_tokens(io.StringIO(text).readline):
        if token.type in (tokenize.COMMENT, tokenize.NL):
            continue
        if token.type == tokenize.STRING and list_line_start[token.start[0] - 1] + token.start[1] in set_doc:
            skip_newline = True   # 독스트링 문장의 줄 끝도 함께 뺀다
            continue
        if not (skip_newline and token.type == tokenize.NEWLINE):
            list_token.append((token.type, token.string.replace("\r\n", "\n") if token.type == tokenize.NEWLINE else token.string))
        skip_newline = False
    return list_token


def list_code_tokens(path: str, text: str) -> list:
    """주석을 뺀 코드 토큰. C 계열은 전처리 줄의 끝도 토큰이다(줄이 이어지거나 끊기면 뜻이 바뀐다)."""
    if path.endswith(PYTHON_SUFFIX):
        return _list_python_tokens(text)
    list_piece: list[str] = []
    copied = 0
    for start, end in find_comment_spans(path, text):
        list_piece.append(text[copied:start])
        copied = end
    code = " ".join((*list_piece, text[copied:]))
    if path.endswith(CMAKE_SUFFIXES):
        return [match.group() for match in CMAKE_CODE.finditer(code)]
    list_token: list[str] = []
    is_directive = False
    is_line_start = True
    for match in C_TOKEN.finditer(code):
        if match.group("splice") is not None:
            continue
        if match.group("newline") is not None:
            if is_directive:
                list_token.append("\n")
            is_directive, is_line_start = False, True
            continue
        if is_line_start and match.group() == "#":
            is_directive = True
        is_line_start = False
        list_token.append(match.group())
    return list_token


def _find_text_problem(path: str, block: CommentBlock, lines: Sequence[str], keep_markers: Sequence[str]) -> str:
    """고친 글을 쓸 수 없는 까닭(쓸 수 있으면 빈 글)."""
    old, new = "\n".join(block.lines), "\n".join(lines)
    lost = sum((collections.Counter(_compile(pattern).findall(old)) - collections.Counter(_compile(pattern).findall(new)) for pattern in keep_markers), collections.Counter())
    if lost:
        return f"도구가 읽는 표지 {', '.join(sorted(lost))} 가 빠졌다"
    if block.start == 0 and old.startswith("#!") and not new.startswith(block.lines[0]):
        return "첫 줄의 `#!` 가 빠졌다"
    if not new:
        return ""
    if blank_spans(new, find_comment_spans(path, new)).strip():
        return "고친 글에 주석이 아닌 것이 있다"
    if path.endswith(PYTHON_SUFFIX) and old.startswith("#") != new.startswith("#"):
        return "독스트링과 `#` 주석은 서로 바꾸지 않는다"
    if path.endswith(C_SUFFIXES) and any(line.lstrip().startswith("//") and line.endswith("\\") for line in lines):
        return "`//` 줄이 `\\` 로 끝나 다음 줄까지 주석이 된다"
    return ""


def _is_blank_line(text: str, start: int) -> bool:
    """@p start 에서 시작하는 줄이 있고 비었는가."""
    return start < len(text) and not text[start:_find_line_end(text, start)].strip()


def _make_removal(text: str, block: CommentBlock) -> tuple[int, int, str]:
    """블록을 지우는 고침(시작, 끝, 새 글). 홀로 선 주석은 줄째, 지운 뒤 겹치는 빈 줄도 지운다."""
    start, end = block.start, block.end
    line_start = text.rfind("\n", 0, start) + 1
    if block.placement == PLACE_TRAILING:
        return line_start + len(text[line_start:start].rstrip()), end, ""
    if block.placement == PLACE_INLINE:
        if text[start - 1:start].strip() == "":
            return start, end + len(text[end:]) - len(text[end:].lstrip(" \t")), ""
        return start, end, " " if re.match(r"[\w\"']{2}|[^\w\s(){}\[\],;]{2}", text[start - 1] + text[end]) else ""
    line_end = _find_line_end(text, end)
    before = text[:line_start].rstrip("\r\n")
    if line_start and before.endswith("\\") and not text[end:line_end].strip():
        return line_start, end, ""   # 매크로의 마지막 줄 — 줄째 지우면 앞줄의 `\` 가 다음 코드를 잇는다
    is_after_gap = not text[:line_start].strip() or before.endswith("{") or not text[text.rfind("\n", 0, line_start - 1) + 1:line_start].strip()
    while is_after_gap and _is_blank_line(text, line_end):
        line_end = _find_line_end(text, line_end)
    if line_end == len(text):
        line_start = len(text[:line_start].rstrip()) + len(block.newline) if text[:line_start].strip() else 0
    return line_start, line_end, ""


def _replace_blocks(text: str, list_edit: Sequence[tuple[CommentBlock, list[str]]]) -> str:
    list_piece: list[str] = []
    copied = 0
    for block, lines in sorted(list_edit, key=lambda edit: edit[0].start):
        start, end, new = (block.start, block.end, render_lines(block, lines)) if lines else _make_removal(text, block)
        list_piece += (text[copied:max(start, copied)], new)
        copied = max(end, copied)
    return "".join((*list_piece, text[copied:]))


@dataclass
class ApplyResult:
    """파일 하나에 적용한 결과 — 새 글, 바꾼 · 지운 블록 수, 적용하지 않은 (줄, 까닭)."""

    text: str
    changed: int = 0
    removed: int = 0
    problems: list[tuple[int, str]] = field(default_factory=list)


def _find_block(list_same: Sequence[CommentBlock], entry: Mapping[str, object]) -> CommentBlock | str:
    """지문이 같은 블록 @p list_same 가운데 수집한 항목의 것. 선언이 같은 것에서 줄로 고르고, 못 고르면 까닭이다."""
    if not list_same:
        return "수집한 뒤 원문이 바뀌었다"
    list_declared = [block for block in list_same if block.declaration == entry["declaration"]] or list_same
    if (found := next((block for block in list_declared if block.line == entry["line"]), None)) is not None:
        return found
    return list_declared[0] if len(list_declared) == 1 else f"줄이 밀렸고 같은 글이 {len(list_declared)} 곳이라 고를 수 없다"


def apply_entries(path: str, text: str, list_entry: Sequence[Mapping[str, object]], keep_markers: Sequence[str]) -> ApplyResult:
    """@p list_entry(수집 JSON 의 한 파일 몫)를 @p text 에 적용한다. 코드 토큰이 바뀌는 고침은 빼고 까닭을 남긴다."""
    result = ApplyResult(text)
    map_block: dict[str, list[CommentBlock]] = collections.defaultdict(list)
    for block in read_blocks(path, text):
        map_block[compute_digest(block.lines)].append(block)
    list_edit: list[tuple[CommentBlock, list[str]]] = []
    set_used: set[int] = set()
    for entry in list_entry:
        block = _find_block(map_block.get(entry["digest"], ()), entry)
        if isinstance(block, str):
            result.problems.append((entry["line"], block))
            continue
        lines = list(entry["text"])
        if lines != block.lines:
            lines = "\n".join(lines).rstrip().split("\n") if "".join(lines).strip() else []
            if problem := _find_text_problem(path, block, lines, keep_markers):
                result.problems.append((entry["line"], problem))
                continue
        if block.start in set_used:
            result.problems.append((entry["line"], "같은 주석을 두 항목이 가리킨다"))
            continue
        set_used.add(block.start)
        list_edit.append((block, lines))
    if all(lines == block.lines for block, lines in list_edit):
        result.text = _replace_blocks(text, list_edit)
        return result
    list_token = list_code_tokens(path, text)

    def keeps_code(edits: Sequence[tuple[CommentBlock, list[str]]]) -> bool:
        try:
            return list_code_tokens(path, _replace_blocks(text, edits)) == list_token
        except (tokenize.TokenError, SyntaxError):
            return False

    if not keeps_code(list_edit):
        list_kept = [edit for edit in list_edit if edit[1] == edit[0].lines or keeps_code([edit])]
        set_kept = {block.start for block, _ in list_kept} if keeps_code(list_kept) else set()   # 하나씩은 맞는데 함께면 어긋나면 파일째 둔다
        result.problems += [(block.line, "적용하면 코드 토큰이 바뀐다") for block, _ in list_edit if block.start not in set_kept]
        list_edit = [edit for edit in list_edit if edit[0].start in set_kept]
    result.text = _replace_blocks(text, list_edit)
    result.removed = sum(not lines for _, lines in list_edit)
    result.changed = sum(bool(lines) and lines != block.lines for block, lines in list_edit)
    return result


# ------------------------------------------------------------------------------
# 명령(`CommentEditCommand`)
# ------------------------------------------------------------------------------
def is_editable(path: str) -> bool:
    return path.endswith(EDIT_SUFFIXES) and not path.startswith(ROOT_SKIP) and not any(skip in path for skip in SKIP_FOLDERS)


def _collect_file(root: Path, path: str) -> list[tuple[str, list[CommentBlock]]]:
    _, text = _split_bom((root / path).read_bytes())
    return [] if GENERATED_HEAD.match(text) else [(path, read_blocks(path, text))]


def _apply_file(root: Path, keep_markers: Sequence[str], dry_run: bool, item: tuple[str, list[dict[str, object]]]) -> list[tuple[str, ApplyResult, bool]]:
    """한 파일에 적용하고 바이트가 바뀌었으면 쓴다 — (경로, 결과, 바뀌었나)."""
    path, list_entry = item
    data = (root / path).read_bytes()
    bom, text = _split_bom(data)
    result = apply_entries(path, text, list_entry, keep_markers)
    new_data = bom + result.text.encode("utf-8")
    if new_data != data and not dry_run:
        replace_bytes_atomically(root / path, new_data)
    return [(path, result, new_data != data)]


def _make_entry(path: str, block: CommentBlock) -> dict[str, object]:
    return {"file": path, "line": block.line, "type": block.type, "placement": block.placement, "declaration": block.declaration, "signals": block.signals,
            "digest": compute_digest(block.lines), "text": block.lines}


def _write_chunks(folder: Path, list_entry: Sequence[dict[str, object]], limit: int) -> int:
    """항목을 @p limit 개쯤씩 파일로 나눈다. 소스 파일 하나의 항목은 가르지 않고, 파일 이름은 `<번호>_<함께 든 폴더>.json` 이다."""
    folder.mkdir(parents=True, exist_ok=True)
    list_chunk: list[list[dict[str, object]]] = []
    for _, group in itertools.groupby(list_entry, key=lambda entry: entry["file"]):
        list_group = list(group)
        if not list_chunk or len(list_chunk[-1]) + len(list_group) > limit:
            list_chunk.append([])
        list_chunk[-1] += list_group
    for index, chunk in enumerate(list_chunk, 1):
        common = os.path.commonpath([str(PurePosixPath(entry["file"]).parent) for entry in (chunk[0], chunk[-1])]).replace("\\", "/").replace("/", ".")
        (folder / f"{index:04}_{common or 'root'}.json").write_text(json.dumps(chunk, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    return len(list_chunk)


def _print_summary(list_entry: Sequence[dict[str, object]]) -> None:
    output.data("종류 " + " · ".join(f"{name} {count}" for name, count in collections.Counter(entry["type"] for entry in list_entry).most_common()))
    output.data("자리 " + " · ".join(f"{name} {count}" for name, count in collections.Counter(entry["placement"] for entry in list_entry).most_common()))
    counts = collections.Counter(signal for entry in list_entry for signal in entry["signals"])
    output.data("신호 " + (" · ".join(f"{name} {count}" for name, count in counts.most_common()) or "없음"))
    output.data(f"신호가 하나라도 있는 블록 {sum(bool(entry['signals']) for entry in list_entry)}")


class CommentEditCommand(Command):
    """
    주석을 JSON 으로 모아 고친 뒤 소스에 되돌려 쓴다. 대상은 저장소의 C++ · HLSL · CMake · Python 이고 ThirdParty 와 생성물은 뺀다.

      py -3 -m Scripts comment-edit collect [경로 …] --out <빈 폴더> [--signal long …] [--type file|doc|plain …] [--max-blocks N] [--no-outdated]
      py -3 -m Scripts comment-edit apply <JSON 파일 · 폴더 …> [--dry-run]

    JSON 항목 하나가 주석 블록 하나(이어진 줄 주석은 한 블록)다. `text` 는 주석 기호를 둔 채 들여쓰기만 뗀 줄 목록이고, 이것만 고친다. 지우려면 `[]` 로 둔다.
    `signals` 는 고칠 것을 고르는 근거이고 판정이 아니다(글 모양과 문턱은 CommentSignals.json). `--out` 이 없으면 수만 찍는다.

    apply 는 `digest` 로 블록을 다시 찾는다. 원문이 바뀐 블록, 도구가 읽는 표지(NOLINT 등)가 빠진 글, 적용하면 코드 토큰이 바뀌는 글은 쓰지 않고 줄과 까닭을 찍으며
    종료 코드가 실패다. 줄끝 · BOM · 들여쓰기는 그대로다. 적용한 뒤 `py -3 -m Scripts format` 과 `lint` 를 돌린다.
    """

    name = "comment-edit"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        commands = parser.add_subparsers(dest="action", required=True)
        collect = commands.add_parser("collect", help="주석을 JSON 으로 모은다")
        collect.add_argument("paths", nargs="*", help="볼 파일 · 폴더(저장소 기준, 없으면 전체)")
        collect.add_argument("--out", type=Path, help="JSON 을 쓸 빈 폴더(없으면 수만 찍는다)")
        collect.add_argument("--signal", action="append", default=[], help="이 신호가 있는 블록만(여럿이면 하나라도, any 는 아무 신호나)")
        collect.add_argument("--type", action="append", default=[], choices=(TYPE_FILE, TYPE_DOC, TYPE_PLAIN), help="이 종류만")
        collect.add_argument("--max-blocks", type=int, default=200, help="JSON 파일 하나의 블록 수(기본 200)")
        collect.add_argument("--no-outdated", action="store_true", help="git blame 이 필요한 outdated 신호를 뺀다")
        apply = commands.add_parser("apply", help="고친 JSON 을 소스에 쓴다")
        apply.add_argument("json_paths", nargs="+", type=Path, help="collect 가 쓴 JSON 파일 · 폴더")
        apply.add_argument("--dry-run", action="store_true", help="쓰지 않고 결과만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        table = read_json(SIGNAL_TABLE)
        return self._collect(context.root, args, table) if args.action == "collect" else self._apply(context.root, args, table)

    def _collect(self, root: Path, args: argparse.Namespace, table: Mapping[str, object]) -> int:
        known = {SIGNAL_ANY, SIGNAL_LONG, SIGNAL_MISSING, SIGNAL_UNKNOWN, SIGNAL_OUTDATED, *table["_patterns"]}
        if unknown := set(args.signal) - known:
            self.parser.error(f"모르는 신호 {', '.join(sorted(unknown))}(있는 것: {', '.join(sorted(known))})")
        if args.out is not None and args.out.is_dir() and any(args.out.iterdir()):
            raise CommandError(f"{args.out} 가 비어 있지 않다 — 고치던 JSON 을 덮지 않는다")
        list_prefix = [Path(os.path.normpath(root / path)).relative_to(root).as_posix() for path in args.paths]
        list_path = [path for path in list_repo_files(root) if is_editable(path)
                     and (not list_prefix or any(prefix in (path, ".") or path.startswith(f"{prefix}/") for prefix in list_prefix))]
        if not list_path:
            raise CommandError("볼 파일이 없다")
        list_found = flat_map_in_interpreters(functools.partial(_collect_file, root), list_path)
        names = _read_name_table(root)
        map_time = {} if args.no_outdated else _read_line_times(root, [path for path, _ in list_found], table["_outdated"]["bulkCommitFiles"], whole_repo=not list_prefix)
        list_entry: list[dict[str, object]] = []
        for path, list_block in list_found:
            for block in list_block:
                if args.type and block.type not in args.type:
                    continue
                block.signals = {**find_text_signals(block, table), **_find_names(path, block, "\n".join(block.lines), names)}
                if outdated := _find_outdated(block, map_time.get(path, ()), table["_outdated"]):
                    block.signals[SIGNAL_OUTDATED] = outdated
                if not args.signal or set(args.signal) & block.signals.keys() or (SIGNAL_ANY in args.signal and block.signals):
                    list_entry.append(_make_entry(path, block))
        output.add_summary(f"파일 {len(list_found)}, 주석 블록 {len(list_entry)}")
        _print_summary(list_entry)
        if args.out is not None and list_entry:
            output.add_summary(f"{args.out.as_posix()} 에 JSON {_write_chunks(args.out, list_entry, args.max_blocks)} 개")
        return ExitCode.PASSED

    def _apply(self, root: Path, args: argparse.Namespace, table: Mapping[str, object]) -> int:
        list_json = [file for path in args.json_paths for file in (sorted(path.glob("*.json")) if path.is_dir() else [path])]
        map_entry: dict[str, list[dict[str, object]]] = collections.defaultdict(list)
        for file in list_json:
            try:
                for entry in read_json(file):
                    if not isinstance(entry["text"], list) or not all(isinstance(line, str) and "\n" not in line for line in entry["text"]):
                        raise CommandError(f"{file}: {entry['file']}:{entry['line']} 의 text 가 줄 목록이 아니다")
                    if missing := {"declaration", "digest"} - entry.keys():
                        raise KeyError(*missing)
                    map_entry[entry["file"]].append(entry)
            except (OSError, ValueError, KeyError, TypeError) as error:
                raise CommandError(f"{file} 을 읽지 못했다: {error!r}") from error
        if not map_entry:
            raise CommandError("적용할 항목이 없다")
        set_repo = set(list_repo_files(root))
        list_item = [(path, list_entry) for path, list_entry in sorted(map_entry.items()) if path in set_repo and is_editable(path)]
        list_problem = [Problem(f"저장소의 대상 파일이 아니다({len(map_entry[path])} 개)", path) for path in sorted(map_entry.keys() - {path for path, _ in list_item})]   # JSON 이 저장소 밖을 쓰지 못한다
        list_result = flat_map_in_interpreters(functools.partial(_apply_file, root, table["_keepMarkers"], args.dry_run), list_item)
        list_problem += [Problem(reason, path, line) for path, result, _ in list_result for line, reason in sorted(result.problems)]
        changed, removed = sum(result.changed for _, result, _ in list_result), sum(result.removed for _, result, _ in list_result)
        written = sum(is_written for _, _, is_written in list_result)
        output.add_summary(f"항목 {sum(map(len, map_entry.values()))}: 고침 {changed}, 지움 {removed}, 적용 안 함 {len(list_problem)} — 바뀐 파일 {written}{' (dry-run)' if args.dry_run else ''}")
        for problem in list_problem:
            output.problem(problem)
        return ExitCode.FAILURE if list_problem else ExitCode.PASSED
