"""
Scripts/generators/source_scan.py

`Source/` · `Test/` 를 한 번 훑어 CMake 표 둘을 쓴다.

- `SourceTreeIndex.cmake`: 폴더마다의 파일 · 하위 폴더(cmake/Modules/Build/SourceTree.cmake 의 색인). CMake 에서 파일마다 돌며 만들던 것이다.
- `SourceLineMatches.cmake`: "이 소스에 규칙에 맞는 줄이 있는가" 판정(리플렉션 입력 · 플래그 열거 · X11 include).
  읽는 쪽은 cmake/Modules/Build/SourceLineScan.cmake 의 `sw_file_has_line` 이다. 바뀐 파일만 읽는다(`os.scandir` 이 시각 · 크기를 함께 준다).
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


def iterate_files(root: Path, folder: str) -> Iterator[tuple[str, os.DirEntry]]:
    """`folder` 아래 모든 파일의 (저장소 기준 경로, 항목)."""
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
                else:
                    yield relative, entry


def make_tree_table_text(list_file: list[str]) -> str:
    """폴더마다의 파일 · 하위 폴더와 뿌리마다의 파일 수. 수는 CMake 가 자기 글롭과 견줘 빠진 파일이 없는지 본다."""
    files: dict[str, list[str]] = {}
    folders: dict[str, set[str]] = {}
    for relative in list_file:
        folder = relative.rsplit("/", 1)[0]
        files.setdefault(folder, []).append(relative)
        while "/" in folder:
            parent = folder.rsplit("/", 1)[0]
            folders.setdefault(parent, set()).add(folder)
            folder = parent

    def line(name: str, folder: str, items: list[str]) -> str:
        value = ";".join(f"${{CMAKE_SOURCE_DIR}}/{item}" for item in sorted(items))
        return f'set_property(GLOBAL PROPERTY "{name}:${{CMAKE_SOURCE_DIR}}/{folder}" "{value}")'

    lines = [make_generated_cmake_banner("source_scan", "Source/ · Test/ 의 파일 목록").rstrip("\n")]
    lines += [line("SW_TREE_FILES", folder, items) for folder, items in sorted(files.items())]
    lines += [line("SW_TREE_FOLDERS", folder, list(items)) for folder, items in sorted(folders.items())]
    lines += [f'set_property(GLOBAL PROPERTY "SW_TREE_TABLE_COUNT:${{CMAKE_SOURCE_DIR}}/{root}" {sum(1 for item in list_file if item.startswith(f"{root}/"))})'
              for root in ROOTS]
    return "\n".join(lines) + "\n"


def scan(root: Path, cache: dict[str, list]) -> tuple[list[str], dict[str, list], dict[str, list[str]]]:
    """(모든 파일, 새 캐시, 규칙 이름 → 맞는 파일). 시각 · 크기가 캐시와 같은 파일은 읽지 않는다."""
    compiled = {name: re.compile(pattern, re.M) for name, pattern in RULES.items()}
    list_file: list[str] = []
    updated: dict[str, list] = {}
    matches: dict[str, list[str]] = {name: [] for name in RULES}
    for folder in ROOTS:
        for relative, file_entry in sorted(iterate_files(root, folder), key=lambda item: item[0]):
            list_file.append(relative)
            if not relative.endswith(SUFFIXES):
                continue
            status = file_entry.stat()
            modified, size = status.st_mtime_ns, status.st_size
            entry = cache.get(relative)
            if entry is None or entry[:2] != [modified, size]:
                text = (root / relative).read_text(encoding="utf-8", errors="replace")
                entry = [modified, size, [name for name, pattern in compiled.items() if pattern.search(text)]]
            updated[relative] = entry
            for name in entry[2]:
                matches[name].append(relative)
    return list_file, updated, matches


def make_table_text(matches: Mapping[str, list[str]]) -> str:
    """경로는 `${CMAKE_SOURCE_DIR}` 로 적는다 — 드라이브 글자의 대소문자가 CMake 가 쓰는 경로와 같아야 속성 이름이 맞는다."""
    lines = [make_generated_cmake_banner("source_scan","Source/ · Test/ 의 줄 판정").rstrip("\n"),
             f'set_property(GLOBAL PROPERTY SW_LINE_SCAN_SUFFIX_REGEX [==[\\.({"|".join(suffix[1:] for suffix in SUFFIXES)})$]==])',
             f'set_property(GLOBAL PROPERTY SW_LINE_SCAN_ROOTS {" ".join(f"${{CMAKE_SOURCE_DIR}}/{folder}/" for folder in ROOTS)})']
    lines += [f'set_property(GLOBAL PROPERTY "SW_LINE_MATCH:{name}:${{CMAKE_SOURCE_DIR}}/{relative}" ON)' for name, list_path in matches.items() for relative in list_path]
    return "\n".join(lines) + "\n"


def generate_source_tables(table_dir: Path, root: Path) -> None:
    cache_path = table_dir / "SourceLineMatches.cache.json"
    signature = json.dumps(dict(RULES), sort_keys=True)
    cache: dict[str, list] = {}
    if cache_path.is_file():
        data = json.loads(cache_path.read_text(encoding="utf-8"))
        cache = data["files"] if data["signature"] == signature else {}
    with skip_read_record():
        list_file, updated, matches = scan(root, cache)
    write_generated_file(table_dir / "SourceTreeIndex.cmake", make_tree_table_text(list_file), tag="SourceTreeIndex")
    write_generated_file(table_dir / "SourceLineMatches.cmake", make_table_text(matches), tag="SourceLineMatches")
    if updated != cache:
        write_generated_file(cache_path, json.dumps({"signature": signature, "files": updated}), tag="SourceLineMatches", quiet=True)


class SourceScanGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        generate_source_tables(table_dir, get_project_root())
