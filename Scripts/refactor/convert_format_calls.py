#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/refactor/convert_format_calls.py

결과를 버리는 옛 `formatstring` 호출을 정본(`fixed_string::assignFormat` · `appendFormat`)으로 옮기는 일괄 변환이다(물결 1S).

문장 하나로 선 호출에서 다음 꼴만 기계로 바꾼다. 용량 짝이 맞지 않거나 식 안에 든 호출은 "손으로" 목록에 낸다.

  formatstring( x.data(), x.capacity(), … );                    →  x.assignFormat( … );
  formatstring( x.data() + x.size(), x.capacity() - x.size(), … );  →  x.appendFormat( … );

용량에 `+ 1` 이 붙은 꼴과 `->` 도 같다. 옛 꼴은 `+ 1` 이 없으면 한 칸 덜 썼고 넘치면 잘랐다. 정본은 N 칸을 다 쓰고 넘치면 멈춘다.
서식 인자가 쓰는 중인 버퍼를 읽는 호출은 정본이 멈추므로 손으로 한다. 맨 버퍼(`char buf[N]`)는 잘림을 다루는 법이 자리마다 달라(경로 · 키는 실패, 표시 글은 자름) 손으로 한다.

  py -3 -m Scripts convert-format-calls            # 바꿀 곳 · 손으로 할 곳만 센다
  py -3 -m Scripts convert-format-calls --list     # 손으로 할 곳을 하나씩 찍는다
  py -3 -m Scripts convert-format-calls --write    # 고친다
"""

from __future__ import annotations

import argparse
import re
from dataclasses import dataclass, field
from pathlib import Path

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode

CALL = re.compile(r"(?<![\w.:>])(?:sw::)?formatstring\s*\(")
OBJECT = r"(?P<object>.+?)(?P<access>\.|->)"
ASSIGN_BUFFER = re.compile(rf"^{OBJECT}data\(\s*\)$", re.S)
ASSIGN_CAPACITY = re.compile(r"^(?P<object>.+?)(?:\.|->)(?:capacity|max_size)\(\s*\)(?:\s*\+\s*1)?$", re.S)
APPEND_BUFFER = re.compile(rf"^{OBJECT}data\(\s*\)\s*\+\s*(?P<offset>.+)$", re.S)
APPEND_CAPACITY = re.compile(r"^(?P<object>.+?)(?:\.|->)(?:capacity|max_size)\(\s*\)(?:\s*\+\s*1)?\s*-\s*(?P<offset>.+)$", re.S)


@dataclass
class Plan:
    """변환 계획 — 바꿀 파일의 새 글, 바꾼 수, 손으로 옮길 곳(경로 · 줄 · 까닭)."""

    map_text: dict[Path, str] = field(default_factory=dict)
    list_manual: list[tuple[Path, int, str]] = field(default_factory=list)
    converted: int = 0


def skip_literal(text: str, index: int) -> int:
    """@p index 의 따옴표로 연 글자 · 문자 상수의 닫는 따옴표 자리다."""
    quote = text[index]
    index += 1
    while text[index] != quote:
        index += 2 if text[index] == "\\" else 1
    return index


def find_close(text: str, open_index: int) -> int:
    """@p open_index 의 `(` 와 짝인 `)` 의 자리다. 상수 안의 괄호는 세지 않는다."""
    depth, index = 0, open_index
    while index < len(text):
        char = text[index]
        if char in "\"'":
            index = skip_literal(text, index)
        elif char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
            if depth == 0:
                return index
        index += 1
    raise ValueError("unbalanced parentheses")


def split_arguments(text: str) -> list[tuple[int, int]]:
    """괄호 안 글 @p text 를 맨 바깥 쉼표로 가른 인자 범위다(앞뒤 공백은 뺀다)."""
    list_range, depth, start, index = [], 0, 0, 0
    while index < len(text):
        char = text[index]
        if char in "\"'":
            index = skip_literal(text, index)
        elif char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
        elif char == "," and depth == 0:
            list_range.append((start, index))
            start = index + 1
        index += 1
    list_range.append((start, len(text)))
    trimmed = []
    for begin, end in list_range:
        piece = text[begin:end]
        trimmed.append((begin + len(piece) - len(piece.lstrip()), end - (len(piece) - len(piece.rstrip()))))
    return trimmed


def same_text(left: str, right: str) -> bool:
    return re.sub(r"\s+", "", left) == re.sub(r"\s+", "", right)


def convert_call(text: str, match: re.Match[str]) -> tuple[int, int, str] | str:
    """호출 하나를 바꾼 (시작, 끝, 새 글)이다. 바꾸지 못하면 까닭이다."""
    open_index = match.end() - 1
    close_index = find_close(text, open_index)
    line_start = text.rfind("\n", 0, match.start()) + 1
    after = text[close_index + 1:].lstrip(" \t")
    if text[line_start:match.start()].strip() or not after.startswith(";"):
        return "식 안에 든 호출"
    inner = text[open_index + 1:close_index]
    list_range = split_arguments(inner)
    if len(list_range) < 3:
        return "인자가 셋보다 적다"
    buffer, capacity = (inner[begin:end] for begin, end in list_range[:2])
    assign_buffer, assign_capacity = ASSIGN_BUFFER.match(buffer), ASSIGN_CAPACITY.match(capacity)
    if assign_buffer and assign_capacity and same_text(assign_buffer.group("object"), assign_capacity.group("object")):
        method, target = "assignFormat", assign_buffer
    else:
        append_buffer, append_capacity = APPEND_BUFFER.match(buffer), APPEND_CAPACITY.match(capacity)
        if not (append_buffer and append_capacity):
            return "맨 버퍼"
        object_text, access = append_buffer.group("object"), append_buffer.group("access")
        if not same_text(object_text, append_capacity.group("object")) or not same_text(append_buffer.group("offset"), append_capacity.group("offset")):
            return "용량 짝이 다르다"
        if not same_text(append_buffer.group("offset"), f"{object_text}{access}size()"):
            return "이어 쓰는 자리가 size() 가 아니다"
        method, target = "appendFormat", append_buffer
    # 서식 인자가 쓰는 중인 버퍼를 읽으면 정본은 멈춘다(글이 섞인다). 어떻게 고칠지는 자리마다 다르다.
    if re.search(rf"(?<![\w.>]){re.escape(target.group('object').strip())}\b", inner[list_range[2][0]:]):
        return "서식 인자가 같은 버퍼를 읽는다"
    # 서식 인자의 줄 바꿈 · 들여쓰기는 그대로 두고 앞 두 인자만 뺀다.
    head = f"{target.group('object')}{target.group('access')}{method}("
    return match.start(), close_index + 1, f"{head}{inner[:list_range[0][0]]}{inner[list_range[2][0]:]})"


def plan_conversion(map_source: dict[Path, str]) -> Plan:
    """@p map_source(경로 → 글)의 변환 계획이다. 글은 고치지 않는다."""
    plan = Plan()
    for path, text in map_source.items():
        list_edit: list[tuple[int, int, str]] = []
        for match in CALL.finditer(text):
            if text[:match.start()].rstrip().endswith("void"):   # 옛 판의 정의
                continue
            result = convert_call(text, match)
            if isinstance(result, str):
                plan.list_manual.append((path, text.count("\n", 0, match.start()) + 1, result))
            else:
                list_edit.append(result)
        if not list_edit:
            continue
        new_text = text
        for begin, end, replacement in reversed(list_edit):
            new_text = new_text[:begin] + replacement + new_text[end:]
        plan.map_text[path] = new_text
        plan.converted += len(list_edit)
    return plan


class FormatIntoCommand(Command):
    name = "convert-format-calls"
    help = "옛 formatstring 호출을 fixed_string::assignFormat · appendFormat 으로 옮기는 일괄 변환(기본은 세기만, --write 로 고친다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--write", action="store_true", help="파일을 고친다(없으면 세기만)")
        parser.add_argument("--list", action="store_true", help="손으로 할 곳을 하나씩 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        map_source = {
            path: path.read_bytes().decode("utf-8")   # 줄 끝(CRLF · LF)을 그대로 둔다
            for folder in ("Source", "Test")
            for pattern in ("*.h", "*.cpp", "*.inl")
            for path in (context.root / folder).rglob(pattern)
        }
        plan = plan_conversion({path: text for path, text in map_source.items() if "formatstring" in text})
        if args.list:
            for path, line, reason in plan.list_manual:
                print(f"[convert-format-calls] 손으로: {path.relative_to(context.root).as_posix()}:{line} — {reason}")
        map_reason: dict[str, int] = {}
        for _, _, reason in plan.list_manual:
            map_reason[reason] = map_reason.get(reason, 0) + 1
        print(f"[convert-format-calls] 바꿀 호출 {plan.converted} 곳 · 파일 {len(plan.map_text)} 개 · 손으로 {len(plan.list_manual)} 곳 {map_reason}")
        if args.write:
            for path, text in plan.map_text.items():
                path.write_bytes(text.encode("utf-8"))
        return ExitCode.PASSED
