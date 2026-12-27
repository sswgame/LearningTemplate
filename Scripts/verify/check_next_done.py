#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/check_next_done.py

커밋이 끝냈다고 적은 할 일 줄이 `docs/NEXT.md` 에 그대로 남아 있는지 본다.

작업자는 NEXT 를 고치지 않고 통합이 지운다. 병합이 많으면 지우는 일만 빠져 끝난 줄이 며칠치 쌓였고, 다음 작업자가 이미 끝난 줄을 다시 맡았다.
끝낸 커밋이 꼬리말을 적는다(줄마다 하나, commit-msg 훅은 꼬리말을 보지 않는다):

  NEXT: <줄 앞말> 끝

앞말은 목록 머리 · `[코드]` · 굵은 글씨를 뺀 줄의 처음 낱말들이다(`NEXT: 렌더러 규격 끝`). 기준(`origin/main`)의 줄과 HEAD 의 줄이 글자까지 같을 때만 남은 것이다 —
통합이 지웠거나 남은 몫으로 고쳐 쓴 줄은 지나가고, 꼬리말을 적은 커밋 뒤에 생긴 줄도 지나간다. 앞말이 기준 문서의 두 줄 이상에 맞거나 어디에도 맞지 않으면 알리기만 한다(이미 적힌 커밋은 고칠 수 없다).
묶음 검증이 시작할 때 본다 — 끝에서 보면 줄을 지운 커밋이 검증한 sha 가 아니게 된다.

  py -3 -m Scripts check-next-done [--base origin/main]     # 남은 줄이 있으면 1
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path
from typing import Callable, Iterable

from common.script_command import Command, CommandError, ScriptContext
from common.run_process import ExitCode
from common.git import run_git, run_git_or_raise
from common.project_constants import NEXT_DOCUMENT, PUSHED_BASE

DONE_LINE = re.compile(r"^NEXT:\s*(\S.*?)\s*끝\.?\s*$", re.M)
LIST_HEAD = re.compile(r"^\s*(?:[-*]|\d+\.)\s+")


def _normalize(text: str) -> str:
    """견줄 글 — 목록 머리 · `[코드]` 표 · 굵은 글씨 · 코드 표시를 뺀다."""
    return LIST_HEAD.sub("", text).replace("`[코드]`", "").replace("[코드]", "").replace("**", "").replace("`", "").strip()


def _list_items(next_text: str) -> list[str]:
    """할 일 줄(목록 줄)만."""
    return [line.rstrip() for line in next_text.splitlines() if LIST_HEAD.match(line)]


def _is_line_head(line: str, words: str) -> bool:
    """정규화한 줄이 정규화한 앞말 @p words 로 시작하고 그 뒤가 낱말 경계인가(`물리` 가 `물리학:` 줄에 맞지 않게). 한글도 낱말 글자다."""
    text, head = _normalize(line), _normalize(words)
    if not text.startswith(head):
        return False
    rest = text[len(head):]
    return rest == "" or not (rest[0].isalnum() or rest[0] == "_")


def find_remaining(messages: Iterable[str], base_text: str, head_text: str) -> tuple[list[str], list[str]]:
    """(남은 줄, 알림). `base_text` · `head_text` 는 기준과 HEAD 의 NEXT 글이다."""
    list_base = _list_items(base_text)
    set_head = set(_list_items(head_text))
    list_remaining: list[str] = []
    list_warning: list[str] = []
    for words in dict.fromkeys(match for message in messages for match in DONE_LINE.findall(message)):
        list_match = [line for line in list_base if _is_line_head(line, words)]
        if not list_match:
            # 기준 뒤에 더한 줄을 같은 묶음에서 끝낸 경우 — 기준 문서에는 없고 HEAD 에만 있다(2026-11-28 0.2 여섯 줄이 이렇게 남았다).
            list_match = [line for line in set_head if _is_line_head(line, words)]
        if len(list_match) != 1:
            list_warning.append(f"'NEXT: {words} 끝' 이 기준 문서의 줄 {len(list_match)} 개에 맞는다 — 손으로 본다")
        elif list_match[0] in set_head:
            list_remaining.append(list_match[0])
    return list_remaining, list_warning


def keep_written_lines(list_remaining: list[str], commits: list[tuple[str, str]], read_next: Callable[[str], str]) -> list[str]:
    """꼬리말을 적은 커밋의 NEXT 에 이미 있던 줄만 남긴다. `commits` 는 (sha, 메시지), `read_next` 는 sha → 그 커밋의 NEXT 글이다.

    커밋 뒤에 적은 줄은 그 커밋이 끝낸 줄이 아니다. 첫 낱말만 같은 새 줄이 옛 꼬리말에 걸렸다(2026-12-27 `NEXT: 서버 끝`).
    """
    return [line for line in list_remaining
            if any(line in _list_items(read_next(sha)) for sha, message in commits
                   if any(_is_line_head(line, words) for words in DONE_LINE.findall(message)))]


def remove_lines(head_text: str, list_remove: list[str]) -> str:
    """HEAD 의 NEXT 글에서 `list_remove` 줄(글자까지 같은 것)을 한 번씩 뺀다."""
    list_left = list(list_remove)
    list_kept: list[str] = []
    for line in head_text.splitlines(keepends=True):
        if line.rstrip() in list_left:
            list_left.remove(line.rstrip())
            continue
        list_kept.append(line)
    return "".join(list_kept)


def _read_next_text(root: Path, revision: str) -> str:
    """@p revision 의 NEXT 글. 읽지 못하면(모르는 기준 · 문서가 없는 커밋) 멈춘다 — 빈 글로 보면 남은 줄이 없다고 통과했다."""
    result = run_git(["show", f"{revision}:{NEXT_DOCUMENT}"], cwd=root)
    if not result.succeeded:
        raise CommandError(f"git show {revision}:{NEXT_DOCUMENT} 실패: {(result.stderr or result.stdout).strip()}")
    return result.stdout


class NextDoneCommand(Command):
    name = "check-next-done"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--base", default=PUSHED_BASE, help="기준 커밋(검증해 push 한 것)")
        parser.add_argument("--fix", action="store_true", help="남은 줄을 작업 폴더의 docs/NEXT.md 에서 지운다(커밋은 직접). 검증 앞에서는 쓰지 않는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        fields = run_git_or_raise(["log", "--format=%H%x00%B%x00", f"{args.base}..HEAD"], cwd=root).split("\x00")
        commits = [(sha.strip(), message) for sha, message in zip(fields[0::2], fields[1::2])]
        base_text, head_text = _read_next_text(root, args.base), _read_next_text(root, "HEAD")
        list_remaining, list_warning = find_remaining([message for _, message in commits], base_text, head_text)
        list_remaining = keep_written_lines(list_remaining, commits, lambda sha: _read_next_text(root, sha))
        for warning in list_warning:
            print(f"[check-next-done] 알림: {warning}")
        if args.fix and list_remaining:
            path = root / NEXT_DOCUMENT
            path.write_text(remove_lines(head_text, list_remaining), encoding="utf-8", newline="")
            for line in list_remaining:
                print(f"[check-next-done] 지움: {line}")
            print(f"[check-next-done] {NEXT_DOCUMENT} 에서 {len(list_remaining)} 줄을 지웠다 — 커밋한다")
            return ExitCode.PASSED
        for line in list_remaining:
            print(f"[check-next-done] 끝났다고 적힌 줄이 {NEXT_DOCUMENT} 에 그대로다 — 지우거나 남은 몫으로 고친다: {line}")
        return ExitCode.FAILURE if list_remaining else ExitCode.PASSED
