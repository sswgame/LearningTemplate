"""
Scripts/generators/source_scan.py

`Source/` · `Test/` 를 한 번 훑어 CMake 표 둘과 C++ 헤더 하나를 쓴다.

- `SourceTreeIndex.cmake`: 폴더마다의 파일 · 하위 폴더(cmake/Modules/Build/SourceTree.cmake 의 색인). CMake 에서 파일마다 돌며 만들던 것이다.
- `SourceLineMatches.cmake`: "이 소스에 규칙에 맞는 줄이 있는가" 판정(리플렉션 입력 · 플래그 열거 · X11 include).
  읽는 쪽은 cmake/Modules/Build/SourceLineScan.cmake 의 `sw_filter_files_with_line` 이다. 바뀐 파일만 읽는다(`os.scandir` 이 시각 · 크기를 함께 준다).
- `XMLCatalogRoots.gen.h`: `Source/` 가 선언한 `XMLCatalog` 루트 이름(`kXMLRootName`). 팩 쿠커와 카탈로그 읽기가 이 표의 루트를 이진 쿠킹본으로 본다
  (`DataCatalogReferenceRules`). 쿠킹은 게임 모듈을 올리기 전에 돌아 카탈로그 코드를 볼 수 없으므로 선언을 빌드가 엔진에 굽는다(`ClientOnlyTypeNames.gen.h` 와 같은 자리).
  선언 줄이 있는 파일은 줄 판정이 고르고 그 파일만 다시 읽는다. 다른 줄 판정처럼 configure 의존으로 올리지 않는다 — 파일을 더하지 않고 있던 파일의 루트 이름만
  바꾸거나 더하면 다음 configure 까지 표가 낡고, 그 카탈로그의 첫 읽기가 `XMLCatalog.RootNotCooked` 로 다시 configure 하라고 알린다(묶음 검증은 늘 configure 부터 돈다).
"""

from __future__ import annotations

import json
import os
import re
from pathlib import Path
from typing import Callable, Iterable, Mapping

from common.cpp_text import read_xml_catalog_roots
from common.project_constants import FLAG_ENUM_LINE_PATTERN, REFLECTION_MACRO_LINE_PATTERN, X11_INCLUDE_LINE_PATTERN, XML_CATALOG_ROOT_LINE_PATTERN
from common.project_paths import get_project_root, list_file_entries_under, scan_file_entries_under
from generators.generator_output import CodeGenerator, GeneratorError, make_generated_cmake_banner, make_generated_header, skip_read_record, write_generated_file

XML_CATALOG_ROOT_RULE = "XML_CATALOG_ROOT_LINE_PATTERN"
#: 규칙 이름(CMake 변수 `SW_<이름>` 과 같다) → 줄 정규식. CMake 정규식과 같은 뜻으로 읽히는 꼴만 쓴다.
RULES: Mapping[str, str] = {
    "REFLECTION_MACRO_LINE_PATTERN": REFLECTION_MACRO_LINE_PATTERN,
    "FLAG_ENUM_LINE_PATTERN": FLAG_ENUM_LINE_PATTERN,
    "X11_INCLUDE_LINE_PATTERN": X11_INCLUDE_LINE_PATTERN,
    XML_CATALOG_ROOT_RULE: XML_CATALOG_ROOT_LINE_PATTERN,
}
ROOTS = ("Source", "Test")
SUFFIXES = (".h", ".hpp", ".cpp", ".c")
XML_CATALOG_ROOT_HEADER = "XMLCatalogRoots.gen.h"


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


def collect_xml_catalog_roots(root: Path, list_path: Iterable[str]) -> list[str]:
    """
    저장소 기준 파일 @p list_path(선언 줄이 있는 것) 가운데 `Source/` 의 것이 선언한 `XMLCatalog` 루트 이름(이름 순, 겹침 없음). 테스트의 카탈로그는 팩에 없다.

    선언 줄에서 이름을 읽지 못하면 멈춘다 — 조용히 빼면 그 카탈로그만 팩에 글로 담기고 첫 읽기(`XMLCatalog.RootNotCooked`)에서야 드러난다.
    """
    set_root: set[str] = set()
    for relative in list_path:
        if not relative.startswith("Source/"):
            continue
        list_name = read_xml_catalog_roots((root / relative).read_text(encoding="utf-8", errors="replace"))
        if list_name is None:
            raise GeneratorError(root / relative, 'kXMLRootName 선언에서 루트 이름을 읽지 못했다 — `static constexpr const utf8* kXMLRootName = "<이름>";` 한 줄로 적는다')
        set_root.update(list_name)
    return sorted(set_root)


def make_xml_catalog_root_header_text(list_root: list[str]) -> str:
    """루트마다 한 줄, 끝은 nullptr(빈 표도 배열이 서도록) — 읽는 쪽은 `DataCatalogReferenceRules` 의 생성자다."""
    rows = "".join(f'        "{name}",\n' for name in list_root)
    return make_generated_header("source_scan", "Source/ 의 `static constexpr const utf8* kXMLRootName = \"…\";` 선언(project_constants.py 의 XML_CATALOG_ROOT_LINE_PATTERN)", f"""
#include "Core/Base/TypeAliases.h"

namespace sw::config
{{
    /** @brief `XMLCatalog` 프레임의 루트 원소 이름입니다(이름 순, 끝은 nullptr). 팩 쿠커가 이 루트의 글을 이진 쿠킹본으로 담는다. */
    inline constexpr const utf8* kArrXMLCatalogRoot[] = {{
{rows}        nullptr
    }};
}} // namespace sw::config
""")


def _generate_source_tables(header_dir: Path, table_dir: Path, root: Path) -> None:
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
    with skip_read_record():   # 카탈로그 헤더는 정의(`*Def`)를 고칠 때마다 바뀐다 — configure 의존으로 올리면 그때마다 configure 가 다시 돈다
        list_root = collect_xml_catalog_roots(root, matches[XML_CATALOG_ROOT_RULE])
    write_generated_file(header_dir / XML_CATALOG_ROOT_HEADER, make_xml_catalog_root_header_text(list_root), tag="XMLCatalogRoots", summary=f"{len(list_root)} roots")
    if updated != cache:
        write_generated_file(cache_path, json.dumps({"signature": signature, "files": updated}), tag="SourceLineMatches", quiet=True)


class SourceScanGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_source_tables(header_dir, table_dir, get_project_root())
