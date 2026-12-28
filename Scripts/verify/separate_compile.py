"""
유니티 묶음에 든 바뀐 소스를 하나씩 컴파일해 보는 ninja 파일을 쓴다(`StageContext.compile_separate_sources` 가 돈다).

묶은 TU 는 앞 소스의 include · using · 매크로를 빌려, 제 include 가 빠진 소스도 컴파일된다. 파일 범위의 안 쓰는 상수 · 함수 경고도 주 파일이 아니라서 나지 않는다.
그 결함은 TU 를 하나씩 짓는 구성(Linux)에서야 드러났다(2026-12-25 한 번에 35 TU, 그 가운데 20 은 전날 만든 파일). 언리얼 UBT 의 adaptive unity 도 작업 중인 파일을 묶음 밖에서 컴파일한다.
구성이 바뀐 소스를 묶음에서 빼던 때는 뺀 구성과 묶은 구성을 번갈아 지어, 바뀐 소스가 든 묶음 · 링크 · 리플렉션 생성 · 쿠킹이 실행마다 두 번 돌았다(2026-12-28 묶음 검증의 build 53 분 · 27 분).
여기서는 구성을 건드리지 않고 의미 검사만 한다(`/Zs` — 목적 파일을 만들지 않아 PCH · 생성 헤더 말고는 빌드와 나눠 쓰는 것이 없다). ninja 가 의존과 명령을 기억해 통과한 소스는 다시 보지 않는다.
"""

from __future__ import annotations

import re
from pathlib import Path

from common.file_store import replace_text_atomically
from common.git import list_changed_files
from common.include_graph import BUILT_CXX_FOLDERS, PCH_USE_PATTERN, SOURCE_EXTENSIONS, expand_unity_entries, read_database, unquote_argument

SEPARATE_FOLDER = "Intermediate/SeparateCompile"   # 빌드 폴더 기준 — ninja 파일 · 기록 · 통과 표지
SEPARATE_BUILD_FILE = f"{SEPARATE_FOLDER}/build.ninja"
COMPILER_PATTERN = re.compile(r'\s*("[^"]+"|\S+)')
# 명령은 응답 파일로 넘긴다(한 줄이 28,639 글자까지 간다 — Windows 명령줄 한도는 32,767, cmd 는 8,191). `/showIncludes` 는 ninja 가 의존으로 읽고 지운다.
NINJA_HEADER = f"""ninja_required_version = 1.13
builddir = {SEPARATE_FOLDER}
rule separate
  command = cmd /c "$compiler @$out.rsp && type nul > "$out""
  description = $in
  deps = msvc
  rspfile = $out.rsp
  rspfile_content = /Zs /showIncludes -Wno-unused-command-line-argument $arguments
"""


def _escape_path(path: str) -> str:
    """ninja 의 build 줄에 적는 경로."""
    return path.replace("$", "$$").replace(" ", "$ ").replace(":", "$:")


def _make_separate_rule(source: str, entry: dict) -> str:
    """원본 @p source(저장소 기준) 하나의 build 줄. @p entry 는 그 원본의 컴파일 DB 항목이다(`expand_unity_entries`). PCH 는 `/showIncludes` 에 나오지 않아 의존으로 따로 적는다."""
    command = entry["command"]
    compiler = COMPILER_PATTERN.match(command)
    pch_list = [_escape_path(unquote_argument(path)) for flag, path in PCH_USE_PATTERN.findall(command) if flag == "Fp"]
    return (f"build {_escape_path(f'{SEPARATE_FOLDER}/{source}.ok')}: separate {_escape_path(entry['file'])}{''.join(f' | {path}' for path in pch_list)}\n"
            f"  compiler = {compiler.group(1).replace('$', '$$')}\n"
            f"  arguments = {command[compiler.end():].strip().replace('$', '$$')}\n")


def write_separate_build(root: Path, preset: str, base: str) -> int:
    """
    @p base 뒤에(작업 트리까지) 더하거나 고친 소스 가운데 @p preset 이 묶음 안에서 짓는 것의 ninja 파일을 `build/<preset>/` 에 쓰고 그 수를 돌려준다.
    따로 컴파일되는 소스(묶음에서 뺀 것)는 빌드가 이미 보았고, 이 구성이 짓지 않는 소스는 컴파일 DB 에 없다.
    """
    changed_map = {(root / path).as_posix().lower(): path for path in list_changed_files(root, base, pathspec=BUILT_CXX_FOLDERS, diff_filter="ACM")
                   if Path(path).suffix.lower() in SOURCE_EXTENSIONS}
    database = read_database(root, preset) if changed_map else []
    built_set = {entry["file"].replace("\\", "/").lower() for entry in database}
    rule_map = {changed_map[key]: entry for entry in expand_unity_entries(database) if (key := entry["file"].replace("\\", "/").lower()) in changed_map and key not in built_set}
    build_file = root / "build" / preset / SEPARATE_BUILD_FILE
    build_file.parent.mkdir(parents=True, exist_ok=True)
    replace_text_atomically(build_file, NINJA_HEADER + "".join(_make_separate_rule(source, entry) for source, entry in sorted(rule_map.items())))
    return len(rule_map)
