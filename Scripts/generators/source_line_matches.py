"""
Scripts/generators/source_line_matches.py

configure 가 "이 소스에 규칙에 맞는 줄이 있는가" 를 묻는 판정(리플렉션 입력 · 플래그 열거 · X11 include)을 `Source/` · `Test/` 전체에 한 번에 내
CMake 표(`SourceLineMatches.cmake`)로 쓴다. 읽는 쪽은 cmake/Modules/Build/SourceLineScan.cmake 의 `sw_file_has_line` 이다.

CMake 에서 파일마다 시각 · 크기를 묻고 캐시를 조회하면 입력 수천 개에 초 단위가 들었다. 여기서는 `os.scandir` 한 번이 시각 · 크기를 함께 주고, 바뀐 파일만 읽는다.
"""

from __future__ import annotations

import json
import os
import re
from pathlib import Path
from typing import Iterator, Mapping

from common.project_constants import FLAG_ENUM_LINE_PATTERN, REFLECTION_MACRO_LINE_PATTERN, X11_INCLUDE_LINE_PATTERN
from common.project_paths import get_project_root
from generators.generator_output import CodeGenerator, make_generated_cmake_banner, skip_read_record, write_generated_file

#: 규칙 이름(CMake 변수 `SW_<이름>` 과 같다) → 줄 정규식. CMake 정규식과 같은 뜻으로 읽히는 꼴만 쓴다.
RULES: Mapping[str, str] = {
    "REFLECTION_MACRO_LINE_PATTERN": REFLECTION_MACRO_LINE_PATTERN,
    "FLAG_ENUM_LINE_PATTERN": FLAG_ENUM_LINE_PATTERN,
    "X11_INCLUDE_LINE_PATTERN": X11_INCLUDE_LINE_PATTERN,
}
ROOTS = ("Source", "Test")
SUFFIXES = (".h", ".hpp", ".cpp", ".c")


def iterate_sources(root: Path, folder: str) -> Iterator[tuple[str, int, int]]:
    """`folder` 아래 소스의 (저장소 기준 경로, 고친 시각 ns, 크기)."""
    pending = [folder]
    while pending:
        current = pending.pop()
        if not (root / current).is_dir():
            continue
        with os.scandir(root / current) as entries:
            for entry in entries:
                relative = f"{current}/{entry.name}"
                if entry.is_dir():
                    pending.append(relative)
                elif entry.name.endswith(SUFFIXES):
                    status = entry.stat()
                    yield relative, status.st_mtime_ns, status.st_size


def scan(root: Path, cache: dict[str, list]) -> tuple[dict[str, list], dict[str, list[str]]]:
    """(새 캐시, 규칙 이름 → 맞는 파일). 시각 · 크기가 캐시와 같은 파일은 읽지 않는다."""
    compiled = {name: re.compile(pattern, re.M) for name, pattern in RULES.items()}
    updated: dict[str, list] = {}
    matches: dict[str, list[str]] = {name: [] for name in RULES}
    for folder in ROOTS:
        for relative, modified, size in sorted(iterate_sources(root, folder)):
            entry = cache.get(relative)
            if entry is None or entry[:2] != [modified, size]:
                text = (root / relative).read_text(encoding="utf-8", errors="replace")
                entry = [modified, size, [name for name, pattern in compiled.items() if pattern.search(text)]]
            updated[relative] = entry
            for name in entry[2]:
                matches[name].append(relative)
    return updated, matches


def make_table_text(matches: Mapping[str, list[str]]) -> str:
    """경로는 `${CMAKE_SOURCE_DIR}` 로 적는다 — 드라이브 글자의 대소문자가 CMake 가 쓰는 경로와 같아야 속성 이름이 맞는다."""
    lines = [make_generated_cmake_banner("source_line_matches", "Source/ · Test/ 의 줄 판정").rstrip("\n"),
             f'set_property(GLOBAL PROPERTY SW_LINE_SCAN_SUFFIX_REGEX [==[\\.({"|".join(suffix[1:] for suffix in SUFFIXES)})$]==])',
             f'set_property(GLOBAL PROPERTY SW_LINE_SCAN_ROOTS {" ".join(f"${{CMAKE_SOURCE_DIR}}/{folder}/" for folder in ROOTS)})']
    lines += [f'set_property(GLOBAL PROPERTY "SW_LINE_MATCH:{name}:${{CMAKE_SOURCE_DIR}}/{relative}" ON)' for name, list_path in matches.items() for relative in list_path]
    return "\n".join(lines) + "\n"


def generate_source_line_matches(table_dir: Path, root: Path) -> None:
    cache_path = table_dir / "SourceLineMatches.cache.json"
    signature = json.dumps(dict(RULES), sort_keys=True)
    cache: dict[str, list] = {}
    if cache_path.is_file():
        data = json.loads(cache_path.read_text(encoding="utf-8"))
        cache = data["files"] if data["signature"] == signature else {}
    with skip_read_record():
        updated, matches = scan(root, cache)
    write_generated_file(table_dir / "SourceLineMatches.cmake", make_table_text(matches), tag="SourceLineMatches")
    if updated != cache:
        write_generated_file(cache_path, json.dumps({"signature": signature, "files": updated}), tag="SourceLineMatches", quiet=True)


class SourceLineMatchesGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        generate_source_line_matches(table_dir, get_project_root())
