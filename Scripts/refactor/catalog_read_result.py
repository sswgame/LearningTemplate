#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/refactor/catalog_read_result.py

카탈로그 루트 읽기(`loadRoot`)를 읽은 수(`uint32`)에서 표의 결과(`CatalogReadResult`)로 옮기는 일괄 변환이다(물결 1S, 계획 G6 ②).
읽은 수만 돌려주면 로더(`XMLCatalogLoader::isLoaded( uint32 )`)가 틀린 행 수를 보지 못해 틀린 행을 뺀 채 로드가 성공한다.

`.cpp` 의 `uint32 X::loadRoot( const XMLCatalogRoot& …` 몸통에서 다음 꼴만 기계로 바꾼다.

  return XMLCatalogReadResult::readIn…Order( … )._loadedCount;   →  return XMLCatalogReadResult::readIn…Order( … );
  const XMLCatalogReadResult result = …;                          →  const CatalogReadResult result = …;
  return result._loadedCount;                                     →  return result;
  return result.isClean() ? result._loadedCount : 0;              →  return result;
  return 0;                                                       →  return CatalogReadResult::makeFailed();

몸통의 `return` 이 모두 바뀌고 남은 `_loadedCount` 가 없을 때만 반환 형식(`.cpp` 정의와 헤더 선언)을 `CatalogReadResult` 로 바꾼다.
아니면(`return loadedCount;` · 람다 안의 반환 · 손으로 센 수) 그 loadRoot 를 건드리지 않고 까닭과 함께 "손으로" 목록에 낸다.
`_rulesCount` 로 `<Rules>` 를 세는 카탈로그는 바뀐 뒤에도 그 검사가 남는다 — 표 줄을 `.required()` 로 바꾸고 칸을 지우는 일은 손으로 한다.

  py -3 -m Scripts catalog-read-result            # 바꿀 곳 · 손으로 할 곳만 센다
  py -3 -m Scripts catalog-read-result --write    # 고친다. 뒤에 손 목록을 옮기고 `isLoaded( uint32 )` 를 지운다
"""

from __future__ import annotations

import argparse
import re
from dataclasses import dataclass, field
from pathlib import Path

from common.command import Command, ScriptContext
from common.exit_code import ExitCode

NEW_TYPE = "CatalogReadResult"
FAILED = f"return {NEW_TYPE}::makeFailed();"
DEFINITION = re.compile(r"^(?P<indent>[ \t]*)uint32(?P<space>\s+)(?P<owner>\w+)::loadRoot\(\s*const XMLCatalogRoot&", re.M)
DECLARATION = re.compile(r"^(?P<indent>[ \t]*)uint32(?P<space>[ \t]+)loadRoot\(\s*const XMLCatalogRoot&", re.M)
CLASS_HEAD = re.compile(r"^\s*(?:class|struct)\s+(?:\[\[\w+\]\]\s+)?(?:SW_\w+_API\s+)?(?P<name>\w+)\b[^;]*$", re.M)
CHAINED_RETURN = re.compile(r"(return\s+XMLCatalogReadResult::readIn(?:Document|Table)Order\((?:[^;]*?)\))\._loadedCount;")
RESULT_DECLARATION = re.compile(r"\bconst XMLCatalogReadResult(?P<space>\s+)(?P<name>\w+)(?P<rest>\s*=\s*XMLCatalogReadResult::readIn(?:Document|Table)Order\()")
RETURN = re.compile(r"\breturn\b[^;]*;")


@dataclass
class Plan:
    """변환 계획 — 바꿀 파일의 새 글과, 손으로 옮길 곳(경로 · 까닭)."""

    map_text: dict[Path, str] = field(default_factory=dict)
    list_manual: list[tuple[Path, str]] = field(default_factory=list)
    converted: int = 0


def find_body(text: str, start: int) -> tuple[int, int]:
    """@p start 뒤 첫 `{` 부터 짝 `}` 까지(둘 다 포함)의 범위다."""
    open_index = text.index("{", start)
    depth = 0
    for index in range(open_index, len(text)):
        depth += {"{": 1, "}": -1}.get(text[index], 0)
        if depth == 0:
            return open_index, index + 1
    raise ValueError("unbalanced braces")


def find_open_brace(text: str, position: int) -> int:
    """@p position 을 감싼 `{` 의 자리다(앞에 든 중첩 형식의 몸통은 건너뛴다). 없으면 0 이다."""
    depth = 0
    for index in range(position - 1, -1, -1):
        if text[index] == "}":
            depth += 1
        elif text[index] == "{":
            if depth == 0:
                return index
            depth -= 1
    return 0


def replace_type(indent: str, space: str) -> str:
    """`uint32` 을 새 형식으로 바꾸며 뒤 칸을 줄여 정렬을 지킨다(칸이 모자라면 한 칸)."""
    pad = space if "\n" in space else " " * max(1, len(space) - (len(NEW_TYPE) - len("uint32")))
    return f"{indent}{NEW_TYPE}{pad}"


def convert_body(body: str) -> tuple[str, str | None]:
    """몸통 하나를 바꾼다. 다 바꾸지 못하면 (원문, 까닭)이다."""
    converted = CHAINED_RETURN.sub(r"\1;", body)
    list_name = [match.group("name") for match in RESULT_DECLARATION.finditer(converted)]
    converted = RESULT_DECLARATION.sub(lambda match: f"const {NEW_TYPE}{match.group('space')}{match.group('name')}{match.group('rest')}", converted)
    for name in list_name:
        converted = converted.replace(f"return {name}.isClean() ? {name}._loadedCount : 0;", f"return {name};")
        converted = converted.replace(f"return {name}._loadedCount;", f"return {name};")
    converted = converted.replace("return 0;", FAILED)   # 0 은 옛 판에서도 실패였다(루트 속성 · 필수 섹션 검사)
    if "_loadedCount" in converted:
        return body, "`_loadedCount` 를 다른 데 쓴다"
    list_return = RETURN.findall(converted)
    allowed = {f"return {name};" for name in list_name} | {FAILED}
    stray = [line for line in list_return if line not in allowed and "XMLCatalogReadResult::readIn" not in line]
    if not list_return or stray:
        return body, f"표 결과가 아닌 반환: {stray[0] if stray else '없음'}"
    return converted, None


def plan_conversion(map_source: dict[Path, str]) -> Plan:
    """@p map_source(경로 → 글, `.h` · `.cpp`)의 변환 계획이다. 글은 고치지 않는다."""
    plan = Plan()
    list_owner: list[str] = []
    for path, text in map_source.items():
        if path.suffix != ".cpp":
            continue
        new_text, offset = text, 0
        for match in list(DEFINITION.finditer(text)):
            begin, end = find_body(text, match.end())
            body, reason = convert_body(text[begin:end])
            if reason is not None:
                plan.list_manual.append((path, f"{match.group('owner')}::loadRoot — {reason}"))
                continue
            head = replace_type(match.group("indent"), match.group("space")) + text[match.start("owner"):begin]
            new_text = new_text[: match.start() + offset] + head + body + new_text[end + offset:]
            offset += len(head) + len(body) - (end - match.start())
            list_owner.append(match.group("owner"))
            plan.converted += 1
        if new_text != text:
            plan.map_text[path] = new_text
    for owner in list_owner:
        if not convert_declaration(map_source, plan, owner):
            plan.list_manual.append((Path(owner), "헤더 선언 `uint32 loadRoot( const XMLCatalogRoot&` 를 찾지 못했다"))
    return plan


def convert_declaration(map_source: dict[Path, str], plan: Plan, owner: str) -> bool:
    """클래스 @p owner 안의 `uint32 loadRoot(` 선언 하나를 바꾼다."""
    for path, original in map_source.items():
        if path.suffix != ".h":
            continue
        text = plan.map_text.get(path, original)
        for match in DECLARATION.finditer(text):
            heads = list(CLASS_HEAD.finditer(text, 0, find_open_brace(text, match.start())))
            if heads and heads[-1].group("name") == owner:
                plan.map_text[path] = text[: match.start()] + replace_type(match.group("indent"), match.group("space")) + text[match.end("space"):]
                return True
    return False


class CatalogReadResultCommand(Command):
    name = "catalog-read-result"
    help = "카탈로그 loadRoot 를 읽은 수(uint32)에서 CatalogReadResult 로 옮기는 일괄 변환(기본은 세기만, --write 로 고친다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--write", action="store_true", help="파일을 고친다(없으면 세기만)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        source = context.root / "Source"
        map_source = {path: path.read_bytes().decode("utf-8") for pattern in ("*.h", "*.cpp") for path in source.rglob(pattern)}   # 줄 끝(CRLF · LF)을 그대로 둔다
        plan = plan_conversion({path: text for path, text in map_source.items() if "loadRoot" in text})
        for path, reason in plan.list_manual:
            print(f"[catalog-read-result] 손으로: {path} — {reason}")
        print(f"[catalog-read-result] 바꿀 loadRoot {plan.converted} 곳 · 파일 {len(plan.map_text)} 개 · 손으로 {len(plan.list_manual)} 곳")
        if args.write:
            for path, text in plan.map_text.items():
                path.write_bytes(text.encode("utf-8"))
        return ExitCode.PASSED
