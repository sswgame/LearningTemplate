#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/refactor/dev_command_reply.py

개발 명령 본문의 옛 문자열 성공(`return string( … );` · `return "…";`)을 `return DevCommandReply::ok( … );` 로 바꾼다.
실패 문구를 성공으로 돌려주던 곳(표 `FAILURE_RULES`)은 먼저 `DevCommandFailure::make` 로 바꾼다.

고르는 범위: 반환 형식이 `DevCommandResult`(또는 `expected<DevCommandReply, DevCommandFailure>`)인 함수와 `-> DevCommandResult` 람다의 `return` 문.
그 안의 다른 람다 몸통은 건너뛴다. 실패(`DevCommandFailure::` · `unexpected`) · 이미 바꾼 답 · 다른 결과를 그대로 넘기는 호출(같은 형식을 돌려주는 함수 이름)은 두고 나머지를 감싼다.
가르는 일은 글 모양으로 한다. 잘못 가른 곳은 옛 문자열 생성자(`DevCommandReply( U&& )`)를 지운 뒤 컴파일이 잡는다.

  py -3 -m Scripts dev-command-reply            # 바꿀 수만 센다(파일마다)
  py -3 -m Scripts dev-command-reply --write    # 쓴다. 실패 규칙 하나라도 원문이 어긋나면 아무것도 쓰지 않는다
"""

from __future__ import annotations

import argparse
import re
from dataclasses import dataclass
from pathlib import Path

from common.command import Command, CommandError, ScriptContext
from common.exit_code import ExitCode

SOURCE_FOLDERS = ("Source", "Test")
SOURCE_SUFFIXES = (".cpp", ".h", ".inl")
RESULT_TYPE = r"(?:DevCommandResult|expected<\s*DevCommandReply\s*,\s*DevCommandFailure\s*>)"
FUNCTION_HEAD = re.compile(RESULT_TYPE + r"\s+((?:[A-Za-z_]\w*::)*([A-Za-z_]\w*))\s*\(")
LAMBDA_HEAD = re.compile(r"->\s*DevCommandResult\s*\{")
# 여는 중괄호 앞이 람다 머리(`] (…) mutable -> T`)인지 본다. 무리 1 은 뒤따르는 반환 형식이다.
NESTED_LAMBDA_TAIL = re.compile(r"\]\s*(?:\([^{};]*\))?\s*(?:mutable\s*)?(?:->\s*([^{};]+?))?\s*$")
KEPT_PREFIXES = ("DevCommandFailure::", "unexpected", "DevCommandReply::", "DevCommandResult")
WRAP = "DevCommandReply::ok( {} )"


@dataclass(frozen=True)
class FailureRule:
    """실패 문구를 성공으로 돌려주던 자리 하나. `old` 는 원문 그대로(줄 끝은 `\\n`), `count` 는 그 파일에 나와야 할 수다."""

    path: str
    old: str
    new: str
    count: int = 1


FAILURE_RULES = (
    # camera.preset: 디렉터를 하나도 못 찾으면 틀린 화면으로 골든을 뜨지 않게 실패한다.
    FailureRule(
        "Source/Dev/Game/Character/Camera/CameraDirectorDevCommands.cpp",
        "                if ( applied == 0 )\n"
        "                    SW_LOG_ERROR_ID( \"Camera.UnknownPreset\", \"camera.preset '%#': no camera director in the active scene has that preset\", id.c_str() );\n",
        "                if ( applied == 0 )\n"
        "                {\n"
        "                    StringBuilder<constant::buffer::kMax256> failureBuilder;\n"
        "                    failureBuilder.appendFormat( \"camera.preset '%#': no camera director in the active scene has that preset\", id.c_str() );\n"
        "                    return DevCommandFailure::make( failureBuilder.view() );\n"
        "                }\n",
    ),
    # online.connect · online.local.start: 접속 · 서버 시작이 실패한 까닭을 답 글로 냈다.
    FailureRule(
        "Source/Dev/Game/Online/Service/OnlineSessionSubsystemDevCommands.cpp",
        "                reply.appendFormat( \"online: %# (%#)\", connected.error().message(), connected.error().detail() );\n"
        "                return string( reply.view() );\n",
        "                reply.appendFormat( \"online: %# (%#)\", connected.error().message(), connected.error().detail() );\n"
        "                return DevCommandFailure::make( reply.view() );\n",
    ),
    FailureRule(
        "Source/Dev/Game/Online/Service/OnlineSessionSubsystemDevCommands.cpp",
        "                    reply.appendFormat( \"online: %# (%#)\", started.error().message(), started.error().detail() );\n"
        "                    return string( reply.view() );\n",
        "                    reply.appendFormat( \"online: %# (%#)\", started.error().message(), started.error().detail() );\n"
        "                    return DevCommandFailure::make( reply.view() );\n",
    ),
    # surface.probe: 오브젝트가 없거나 발 아래 표면이 없다(두 곳이 같은 글이다).
    FailureRule(
        "Source/Dev/Tools/Automation/Watches/EnvironmentWatches.cpp",
        "                    reply.assign( missingReply.view() );\n"
        "                    return reply;\n",
        "                    return DevCommandFailure::make( missingReply.view() );\n",
        count=2,
    ),
    FailureRule(
        "Source/Dev/Tools/Automation/Watches/EnvironmentWatches.cpp",
        "                string     reply;\n"
        "                float32    length  = 1.0f;\n",
        "                float32    length  = 1.0f;\n",
    ),
    # audio.post: 모르는 이벤트는 재생 id 0 이다.
    FailureRule(
        "Source/Dev/Tools/Client/Audio/AudioDevCommands.cpp",
        "                StringBuilder<constant::buffer::kMax256> replyBuilder;\n"
        "                replyBuilder.appendFormat( \"audio.post '%#': playing id %#\", listArgument[0].c_str(), playingID.getValue() );\n",
        "                if ( playingID.getValue() == 0 )\n"
        "                    return DevCommandFailure::make( \"audio.post: the event did not play (unknown event - see the log)\" );\n"
        "                StringBuilder<constant::buffer::kMax256> replyBuilder;\n"
        "                replyBuilder.appendFormat( \"audio.post '%#': playing id %#\", listArgument[0].c_str(), playingID.getValue() );\n",
    ),
    # playground.online.shop: 설정이 비었다.
    FailureRule(
        "Source/Game/Samples/Playground/Online/Client/Dev/OnlineShopDevCommands.cpp",
        "                    return \"playground.online.shop: GameSettings onlineShopDocument is empty\";\n",
        "                    return DevCommandFailure::make( \"playground.online.shop: GameSettings onlineShopDocument is empty\" );\n",
    ),
    # cheat.shooter.aim: 겨눌 대상이 없다.
    FailureRule(
        "Source/Game/Samples/Playground/Shooter3D/Dev/ShooterDevCommands.cpp",
        "                        replyBuilder.appendFormat( \"cheat.shooter.aim: nothing named '%#' to aim at\", listArgument.front() );\n"
        "                        return string( replyBuilder.view() );\n",
        "                        replyBuilder.appendFormat( \"cheat.shooter.aim: nothing named '%#' to aim at\", listArgument.front() );\n"
        "                        return DevCommandFailure::make( replyBuilder.view() );\n",
    ),
    # social.friendlist: 모델이 없을 때 쓴 답 글을 버리고 "opened" 를 돌려줬다.
    FailureRule(
        "Source/Game/Framework/Kits/Feature/Online/Social/Client/Dev/FriendListScreenDevCommands.cpp",
        "                string reply;\n"
        "                if ( listArgument.size() != 1 )\n",
        "                if ( listArgument.size() != 1 )\n",
    ),
    FailureRule(
        "Source/Game/Framework/Kits/Feature/Online/Social/Client/Dev/FriendListScreenDevCommands.cpp",
        "                    reply = \"social.friendlist: no friend list model in the game scope\";\n",
        "                    return DevCommandFailure::make( \"social.friendlist: no friend list model in the game scope\" );\n",
    ),
)


def mask_code(text: str) -> str:
    """주석 · 문자열 · 글자 리터럴 안을 공백으로 덮은 같은 길이의 글. 줄바꿈은 둔다."""
    out = list(text)
    index = 0
    length = len(text)

    def blank(start: int, end: int) -> None:
        for position in range(start, end):
            if out[position] != "\n":
                out[position] = " "

    while index < length:
        char = text[index]
        if text.startswith("//", index):
            end = text.find("\n", index)
            end = length if end < 0 else end
            blank(index, end)
            index = end
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            end = length if end < 0 else end + 2
            blank(index, end)
            index = end
        elif char == "R" and text.startswith('R"', index) and (index == 0 or not (text[index - 1].isalnum() or text[index - 1] == "_")):
            open_paren = text.find("(", index + 2)
            delimiter = text[index + 2:open_paren]
            end = text.find(")" + delimiter + '"', open_paren)
            end = length if end < 0 else end + len(delimiter) + 2
            blank(index + 2, end - 1)
            index = end
        elif char in "\"'":
            end = index + 1
            while end < length and text[end] != char:
                end += 2 if text[end] == "\\" else 1
            blank(index + 1, end)
            index = end + 1
        else:
            index += 1
    return "".join(out)


def find_matching(masked: str, open_index: int) -> int:
    """`masked[open_index]` 의 괄호(`(` `{` `[`)와 짝인 닫는 괄호 자리."""
    pairs = {"(": ")", "{": "}", "[": "]"}
    opener = masked[open_index]
    closer = pairs[opener]
    depth = 0
    for index in range(open_index, len(masked)):
        if masked[index] == opener:
            depth += 1
        elif masked[index] == closer:
            depth -= 1
            if depth == 0:
                return index
    raise CommandError(f"짝이 없는 '{opener}' (글자 {open_index})")


def find_bodies(masked: str) -> list[tuple[int, int]]:
    """결과 형식을 돌려주는 함수 · 람다 몸통의 (여는 `{`, 닫는 `}`) 자리."""
    list_body: list[tuple[int, int]] = []
    for match in FUNCTION_HEAD.finditer(masked):
        close_paren = find_matching(masked, match.end() - 1)
        cursor = close_paren + 1
        tail = re.match(r"(?:\s|const\b|noexcept\b|override\b|final\b)*", masked[cursor:])
        cursor += tail.end() if tail else 0
        if cursor < len(masked) and masked[cursor] == "{":
            list_body.append((cursor, find_matching(masked, cursor)))
    for match in LAMBDA_HEAD.finditer(masked):
        open_brace = match.end() - 1
        list_body.append((open_brace, find_matching(masked, open_brace)))
    return list_body


def find_other_lambda_bodies(masked: str, start: int, end: int) -> list[tuple[int, int]]:
    """몸통 안에서 결과 형식이 아닌 람다의 몸통 자리(그 안의 `return` 은 그 람다의 것이다)."""
    list_range: list[tuple[int, int]] = []
    for index in range(start + 1, end):
        if masked[index] != "{":
            continue
        tail = NESTED_LAMBDA_TAIL.search(masked[max(start, index - 400):index])
        if tail is None:
            continue
        return_type = (tail.group(1) or "").strip()
        if return_type != "DevCommandResult":
            list_range.append((index, find_matching(masked, index)))
    return list_range


def collect_forward_names(list_text: list[str]) -> set[str]:
    """결과 형식을 돌려주는 함수 · 본문 포인터(`DevCommandFunc` 형식 멤버) 이름 — `return 그이름( … );` 은 결과를 그대로 넘긴다."""
    set_name: set[str] = set()
    for text in list_text:
        masked = mask_code(text)
        set_name.update(match.group(2) for match in FUNCTION_HEAD.finditer(masked))
        set_name.update(re.findall(r"\bDev(?:Scene|Bound)?CommandFunc\s+([A-Za-z_]\w*)", masked))
        set_name.update(re.findall(r"\bunexpected<\s*DevCommandFailure\s*>\s+(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\s*\(", masked))
    return set_name


def split_conditional(expression: str) -> tuple[str, str] | None:
    """맨 바깥 `조건 ? 갑 : 을` 이면 (갑, 을). 괄호 안의 `?` 와 `::` 는 보지 않는다."""
    depth = 0
    question = -1
    for index, char in enumerate(expression):
        if char in "({[":
            depth += 1
        elif char in ")}]":
            depth -= 1
        elif depth == 0 and char == "?" and question < 0:
            question = index
        elif depth == 0 and char == ":" and question >= 0 and expression[index - 1:index + 1] != "::" and expression[index:index + 2] != "::":
            return expression[question + 1:index].strip(), expression[index + 1:].strip()
    return None


def is_kept(expression: str, body_masked: str, forward_names: set[str]) -> bool:
    """`expression`(가린 글)이 이미 결과 형식인가(실패 · 새 답 · 결과 변수 · 결과를 돌려주는 호출)."""
    if expression.startswith(KEPT_PREFIXES):
        return True
    name = re.fullmatch(r"(?:std::move\(\s*)?([A-Za-z_]\w*)(?:\s*\))?", expression)
    if name is not None and re.search(RESULT_TYPE + r"\s*&?\s*" + re.escape(name.group(1)) + r"\b", body_masked):
        return True
    call = re.match(r"(?:[A-Za-z_][\w:]*(?:\.|->))*(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\s*\(", expression)
    return call is not None and call.group(1) in forward_names and find_matching(expression, call.end() - 1) == len(expression) - 1


def convert_returns(text: str, forward_names: set[str]) -> tuple[str, list[str], list[str]]:
    """결과 형식 함수의 성공 글 `return` 을 `DevCommandReply::ok` 로 감싼다. (새 글, 바꾼 문장, 손으로 볼 문장)."""
    masked = mask_code(text)
    map_edit: dict[int, tuple[int, str]] = {}
    list_manual: list[str] = []
    for start, end in find_bodies(masked):
        list_skip = find_other_lambda_bodies(masked, start, end)
        body_masked = masked[start:end]
        for match in re.finditer(r"\breturn\b", masked[start:end]):
            position = start + match.start()
            if position in map_edit or any(skip_start < position < skip_end for skip_start, skip_end in list_skip):
                continue
            expression_start = position + len("return")
            expression_end = expression_start
            depth = 0
            while masked[expression_end] != ";" or depth > 0:
                if masked[expression_end] in "({[":
                    depth += 1
                elif masked[expression_end] in ")}]":
                    depth -= 1
                expression_end += 1
            expression = text[expression_start:expression_end].strip()
            masked_expression = masked[expression_start:expression_end].strip()
            if is_kept(masked_expression, body_masked, forward_names):
                continue
            branches = split_conditional(masked_expression)
            if branches is not None:
                kept = [is_kept(branch, body_masked, forward_names) for branch in branches]
                if all(kept):
                    continue
                if any(kept):
                    list_manual.append(f"줄 {text.count(chr(10), 0, position) + 1}: return {expression};")
                    continue
            map_edit[position] = (expression_end, "return " + WRAP.format(expression))
    list_changed = []
    for position in sorted(map_edit, reverse=True):
        expression_end, replacement = map_edit[position]
        list_changed.append(f"줄 {text.count(chr(10), 0, position) + 1}: {replacement};")
        text = text[:position] + replacement + text[expression_end:]
    return text, list_changed[::-1], list_manual


def apply_failure_rules(map_text: dict[str, str]) -> list[str]:
    """`FAILURE_RULES` 를 글에 적용한다(줄 끝은 파일 것을 따른다). 어긋난 규칙의 알림 목록을 돌려준다."""
    list_problem: list[str] = []
    for rule in FAILURE_RULES:
        text = map_text.get(rule.path)
        if text is None:
            list_problem.append(f"{rule.path}: 파일이 없다")
            continue
        newline = "\r\n" if "\r\n" in text else "\n"
        old = rule.old.replace("\n", newline)
        found = text.count(old)
        if found != rule.count:
            list_problem.append(f"{rule.path}: 원문이 {rule.count} 번이 아니라 {found} 번 나온다 — 규칙을 코드와 다시 맞춘다: {rule.old.strip().splitlines()[0]}")
            continue
        map_text[rule.path] = text.replace(old, rule.new.replace("\n", newline))
    return list_problem


def list_source_files(root: Path) -> list[Path]:
    return sorted(path for folder in SOURCE_FOLDERS for path in (root / folder).rglob("*") if path.suffix in SOURCE_SUFFIXES and path.is_file())


class DevCommandReplyCommand(Command):
    name = "dev-command-reply"
    help = "개발 명령 본문의 옛 문자열 성공을 DevCommandReply::ok 로 바꾸고, 실패 문구를 성공으로 내던 곳(표)은 DevCommandFailure 로 바꾼다(--write 없으면 세기만)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--write", action="store_true", help="파일에 쓴다")
        parser.add_argument("--show", action="store_true", help="바꿀 문장을 줄마다 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        map_text: dict[str, str] = {}
        for path in list_source_files(root):
            with path.open(encoding="utf-8", newline="") as file:
                text = file.read()
            if "DevCommand" in text:
                map_text[path.relative_to(root).as_posix()] = text
        list_problem = apply_failure_rules(map_text)
        for problem in list_problem:
            print(f"[dev-command-reply] 실패 규칙: {problem}")
        forward_names = collect_forward_names(list(map_text.values()))
        map_new: dict[str, str] = {}
        total = 0
        manual = 0
        for relative, text in map_text.items():
            converted, list_changed, list_manual = convert_returns(text, forward_names)
            total += len(list_changed)
            manual += len(list_manual)
            if list_changed:
                print(f"[dev-command-reply] {relative}: {len(list_changed)}")
            for line in list_changed if args.show else []:
                print(f"    {line}")
            for line in list_manual:
                print(f"[dev-command-reply] 손으로 본다(갈래 하나만 결과 형식) {relative} {line}")
            map_new[relative] = converted
        print(f"[dev-command-reply] 성공 글 {total} 곳, 손으로 볼 곳 {manual}, 실패 규칙 {len(FAILURE_RULES) - len(list_problem)} / {len(FAILURE_RULES)}")
        if list_problem:
            return ExitCode.FAILURE
        if args.write:
            for relative, converted in map_new.items():
                path = root / relative
                with path.open(encoding="utf-8", newline="") as file:
                    if file.read() == converted:
                        continue
                with path.open("w", encoding="utf-8", newline="") as file:
                    file.write(converted)
        return ExitCode.PASSED
