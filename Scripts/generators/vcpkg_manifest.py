"""
vcpkg 매니페스트(`vcpkg.json`)의 의존을 트리플릿으로 거르는 한 곳 — 서드파티 고지(`third_party_notices`)와 쿠커 도구 판(`cook_code_digest`)이 함께 읽는다.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Sequence

#: 플랫폼 식의 낱말 → 트리플릿에서 참인지. vcpkg 의 플랫폼 식(`windows & !uwp`, `!linux`, `linux & x64`)에 쓰이는 것만.
MAP_TRIPLET_WORD_TEST = {
    "windows": lambda triplet: "windows" in triplet,
    "linux": lambda triplet: "linux" in triplet,
    "osx": lambda triplet: "osx" in triplet,
    "uwp": lambda triplet: "uwp" in triplet,
    "android": lambda triplet: "android" in triplet,
    "emscripten": lambda triplet: "emscripten" in triplet,
    "x64": lambda triplet: triplet.startswith("x64"),
    "x86": lambda triplet: triplet.startswith("x86"),
    "arm64": lambda triplet: triplet.startswith("arm64"),
    "static": lambda triplet: "static" in triplet,
    "native": lambda triplet: False,
}


def _evaluate_platform(expression: str, triplet: str) -> bool:
    """vcpkg 플랫폼 식(`!` · `&` · `|` · `,` · 괄호)을 @p triplet 으로 풉니다. 모르는 낱말은 거짓입니다."""
    list_token = re.findall(r"[A-Za-z0-9_-]+|[!&|,()]", expression)
    position = [0]

    def _peek() -> str:
        return list_token[position[0]] if position[0] < len(list_token) else ""

    def _take() -> str:
        token = _peek()
        position[0] += 1
        return token

    def _parse_primary() -> bool:
        token = _take()
        if token == "!":
            return not _parse_primary()
        if token == "(":
            value = _parse_or()
            _take()   # ")"
            return value
        test = MAP_TRIPLET_WORD_TEST.get(token)
        return test(triplet) if test is not None else False

    def _parse_and() -> bool:
        value = _parse_primary()
        while _peek() == "&":
            _take()
            value = _parse_primary() and value
        return value

    def _parse_or() -> bool:
        value = _parse_and()
        while _peek() in ("|", ","):
            _take()
            value = _parse_and() or value
        return value

    return _parse_or() if list_token else True


def read_manifest_ports(manifest_path: str | Path, triplet: str, list_feature: Sequence[str] = ()) -> set[str]:
    """매니페스트의 직접 의존과 켠 선택 기능(@p list_feature — `VCPKG_MANIFEST_FEATURES`)의 의존 가운데 이 트리플릿에 해당하는 포트 이름입니다.

    켠 기능의 포트도 배포물에 들어간다(복합 문자) — 직접 의존만 보면 고지에서 빠진다. 매니페스트에 없는 기능 이름은 오류다.
    """
    with open(manifest_path, "r", encoding="utf-8") as handle:
        manifest = json.load(handle)
    map_feature = manifest.get("features", {})   # features 는 vcpkg 형식의 선택 칸(선택 기능이 없는 매니페스트에는 없다)
    list_dependency = list(manifest["dependencies"])
    for feature in list_feature:
        if feature not in map_feature:
            raise KeyError(f"vcpkg manifest has no feature '{feature}': {manifest_path}")
        list_dependency += map_feature[feature]["dependencies"]
    set_port: set[str] = set()
    for dependency in list_dependency:
        if isinstance(dependency, str):
            set_port.add(dependency)
        elif _evaluate_platform(dependency.get("platform") or "", triplet):   # platform 은 vcpkg 형식의 선택 칸(없으면 모든 플랫폼)
            set_port.add(dependency["name"])
    return set_port
