"""
Scripts/generators/source_scan.py

`Source/` · `Test/` 를 한 번 훑어 CMake 표 둘을 쓴다.

- `SourceTreeIndex.cmake`: 폴더마다의 파일 · 하위 폴더(cmake/Modules/Build/SourceTree.cmake 의 색인). CMake 에서 파일마다 돌며 만들던 것이다.
- `SourceLineMatches.cmake`: "이 소스에 규칙에 맞는 줄이 있는가" 판정(리플렉션 입력 · 플래그 열거 · X11 include).
  읽는 쪽은 cmake/Modules/Build/SourceLineScan.cmake 의 `sw_filter_files_with_line` 이다. 바뀐 파일만 읽는다(`os.scandir` 이 시각 · 크기를 함께 준다).
"""

from __future__ import annotations

import json
import os
import re
from pathlib import Path
from typing import Callable, Iterable, Mapping

from common.project_constants import FLAG_ENUM_LINE_PATTERN, REFLECTION_MACRO_LINE_PATTERN, X11_INCLUDE_LINE_PATTERN
from common.project_paths import get_project_root, list_file_entries_under, scan_file_entries_under
from generators.generator_output import CodeGenerator, make_generated_cmake_banner, skip_read_record, write_generated_file

#: 규칙 이름(CMake 변수 `SW_<이름>` 과 같다) → 줄 정규식. CMake 정규식과 같은 뜻으로 읽히는 꼴만 쓴다.
RULES: Mapping[str, str] = {
    "REFLECTION_MACRO_LINE_PATTERN": REFLECTION_MACRO_LINE_PATTERN,
    "FLAG_ENUM_LINE_PATTERN": FLAG_ENUM_LINE_PATTERN,
    "X11_INCLUDE_LINE_PATTERN": X11_INCLUDE_LINE_PATTERN,
}
ROOTS = ("Source", "Test")
SUFFIXES = (".h", ".hpp", ".cpp", ".c")


def make_tree_table_text(list_file: list[str]) -> str:
    """폴더마다의 파일 · 하위 폴더와 뿌리마다의 파일 수. 수는 CMake 가 자기 글롭과 견줘 빠진 파일이 없는지 본다."""
    files: dict[str, list[str]] = {}
    folders: dict[str, set[str]] = {}
    for relative in list_file:
        folder = relative.rsplit("/", 1)[0]
        if folder in files:   # 이 폴더는 이미 부모들에 달았다 — 파일마다 뿌리까지 다시 오르지 않는다
            files[folder].append(relative)
            continue
        files[folder] = [relative]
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


def scan(root: Path, cache: dict[str, list],
         list_entries: Callable[[Path], Iterable[os.DirEntry[str]]] = scan_file_entries_under) -> tuple[list[str], dict[str, list], dict[str, list[str]]]:
    """
    (모든 파일, 새 캐시, 규칙 이름 → 맞는 파일). 시각 · 크기가 캐시와 같은 파일은 읽지 않는다.

    @p list_entries 는 폴더 아래 파일 항목을 내는 함수다. 기본은 지금 디스크를 읽고, configure 생성기는 같은 프로세스의 층 표 생성기와 훑기를 나눠 쓰는
    `list_file_entries_under` 를 준다.
    """
    compiled = {name: re.compile(pattern, re.M) for name, pattern in RULES.items()}
    list_file: list[str] = []
    updated: dict[str, list] = {}
    matches: dict[str, list[str]] = {name: [] for name in RULES}
    for folder in ROOTS:
        prefix_length = len(str(root / folder)) - len(folder)   # 저장소 기준 경로는 뿌리 폴더 이름부터다
        list_item = [(entry.path[prefix_length:].replace(os.sep, "/"), entry) for entry in list_entries(root / folder)]
        for relative, file_entry in sorted(list_item, key=lambda item: item[0]):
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
    """저장소 뿌리는 `//` 로 적는다 — 읽는 쪽이 자기 `CMAKE_SOURCE_DIR` 를 글자 치환해 견준다(드라이브 글자 · 정규식 이스케이프와 무관하다)."""
    scanned_regex = f'^//({"|".join(ROOTS)})/.*\\.({"|".join(suffix[1:] for suffix in SUFFIXES)})$'
    lines = [make_generated_cmake_banner("source_scan","Source/ · Test/ 의 줄 판정").rstrip("\n"),
             f"set_property(GLOBAL PROPERTY SW_LINE_SCAN_PATH_REGEX [==[{scanned_regex}]==])"]
    lines += [f'set_property(GLOBAL PROPERTY "SW_LINE_MATCHES:{name}" "{";".join(f"//{relative}" for relative in list_path)}")' for name, list_path in matches.items()]
    return "\n".join(lines) + "\n"


def _generate_source_tables(table_dir: Path, root: Path) -> None:
    cache_path = table_dir / "SourceLineMatches.cache.json"
    signature = json.dumps(dict(RULES), sort_keys=True)
    cache: dict[str, list] = {}
    if cache_path.is_file():
        data = json.loads(cache_path.read_text(encoding="utf-8"))
        cache = data["files"] if data["signature"] == signature else {}
    with skip_read_record():
        list_file, updated, matches = scan(root, cache, list_file_entries_under)
    write_generated_file(table_dir / "SourceTreeIndex.cmake", make_tree_table_text(list_file), tag="SourceTreeIndex")
    write_generated_file(table_dir / "SourceLineMatches.cmake", make_table_text(matches), tag="SourceLineMatches")
    if updated != cache:
        write_generated_file(cache_path, json.dumps({"signature": signature, "files": updated}), tag="SourceLineMatches", quiet=True)


class SourceScanGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_source_tables(table_dir, get_project_root())
