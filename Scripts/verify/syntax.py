#!/usr/bin/env python3
"""
Scripts/verify/syntax.py

TU 마다 구문만 확인한다(clang-cl `-fsyntax-only`) — 빌드하지 않고, 유니티 묶음을 풀어 파일 하나씩 본다. 앞 파일이 끌어온 헤더에 기댄 TU 와, 병합 뒤 어긋난 선언을 빌드 전에 찾는다
(언리얼 UBT 의 `-SingleFile` · `-DisableUnity` 컴파일, 크로미움의 IWYU 검사와 같은 자리).

  py -3 -m Scripts syntax --changed [기준]   # 기준(기본 origin/main)과 다른 .cpp 와, 다른 헤더를 거쳐서라도 포함하는 TU
  py -3 -m Scripts syntax --all              # 컴파일 DB 의 Source TU 전부
  py -3 -m Scripts syntax --files a.cpp b.h  # 지정한 파일(헤더는 포함하는 TU 로)
  py -3 -m Scripts syntax --changed main --rest   # 위 고르기의 나머지(한 번 다 본 뒤 남은 몫)
  py -3 -m Scripts syntax --files A.cpp --changed --direct --define SW_ENABLE_STL_CONTAINER   # 다른 구성의 매크로를 더해(preflight 의 std 컨테이너 갈래)
  py -3 -m Scripts syntax --headers --changed [기준]   # 헤더 단독: 바뀐 헤더마다 `#include` 한 줄짜리 TU 를 그 모듈 명령(PCH 강제 포함 뺌)으로 본다
  py -3 -m Scripts syntax --headers Source/Core      # 폴더 아래 헤더 모두(--all 이면 Source 전부)
  … --jobs 4

헤더 모드는 ezEngine 의 헤더 단독 컴파일 점검 자리다. 유니티 묶음에서는 앞 TU 가 끌어온 형식이 헤더의 빠진 include 를 가려 준다.

컴파일 DB 는 본 트리 `build/<프리셋>/compile_commands.json` 을 읽기만 한다(`Scripts/lint/tidy.py` 와 같은 경로 바꾸기). 낮은 우선순위로 돌아 겹쳐 도는 빌드가 CPU 를 먼저 받는다.

보지 못하는 것: 생성 코드(`.gen.cpp`)와 생성 헤더는 본 트리 것이다. 워크트리에서는 모듈 의존 가드(`build/…/guards`, 본 트리의 모듈 그래프로 만든 금지 헤더)를 뺀다:
이 트리가 더한 의존을 옛 가드가 거절한다. 링크 · 다른 구성(서버 · Shipping · 웹)은 실제 빌드가 본다.

종료 코드: 오류가 난 TU 가 있으면 FAILURE.
"""

from __future__ import annotations

import argparse
import json
import re
import tempfile
import time
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, replace
from pathlib import Path

from common.command import Command, ScriptContext
from common.compile_database import DEFAULT_BASE, HEADER_EXTENSIONS, SOURCE_EXTENSIONS, IncludeIndex, changed_files, lower_priority, rewrite_command
from common.exit_code import ExitCode
from common.host_platform import is_windows_host, list_platform_folders
from common.run_process import run_process
from common.verify_config import MemoryAdmission

#: 유니티 빌드 구성이어도 된다 — 묶음 TU 는 담은 파일로 푼다. 개발 중 늘 짓는 구성이라 생성 헤더가 가장 새것이다.
DEFAULT_PRESET = "Ninja-Release"
DEFAULT_JOBS = 4
PROGRESS_STEP = 100
#: 묶음 TU(`…/Unity/unity_3_cxx.cxx`)가 담은 파일.
UNITY_INCLUDE_PATTERN = re.compile(r'^#include "([^"]+)"', re.MULTILINE)
#: 명령 끝의 원본 파일(` -c -- X.cpp` · ` -c X.cpp`) — 떼고 이 트리의 파일을 붙인다.
SOURCE_ARGUMENT_PATTERN = re.compile(r"\s-c(\s+--)?\s+\S+\s*$")
OUTPUT_ARGUMENT_PATTERN = re.compile(r"\s/F[od]\S+")
#: 모듈 의존 가드 포함 폴더(`cmake/Modules` 가 만든 금지 헤더).
MODULE_GUARD_INCLUDE_PATTERN = re.compile(r"\s-I\S*[/\\]guards[/\\]\S+")
ERROR_PATTERN = re.compile(r"(?::| )(?:fatal )?error: ")
MAX_ERRORS_PER_UNIT = 5
#: PCH 강제 포함: 본 트리의 `cmake_pch.hxx`, 워크트리면 그것을 푼 Source 헤더(`rewrite_command`). 모듈 전체 강제 포함(build 의 `FlagOps.gen.h`)은 남긴다.
FORCED_INCLUDE_PATTERN = re.compile(r'\s/FI("[^"]*"|\S+)')
#: 모듈 안 층 가드(`generated/sw/CoreLayerGuards/layer3` 류). 빌린 TU 의 층이 헤더의 층과 다를 수 있어 헤더 모드에서 뺀다. 층 검사는 TU 모드가 한다.
LAYER_GUARD_INCLUDE_PATTERN = re.compile(r"\s-I\S*[/\\]generated[/\\]sw[/\\]\w*Guards\b\S*")
#: 빠진 선언 오류에서 그 이름(`unknown type name 'Foo'` 의 Foo).
MISSING_NAME_PATTERN = re.compile(r"error: (?:unknown type name|use of undeclared identifier|no (?:template|type|member) named|"
                                  r"variable has incomplete type|member access into incomplete type|incomplete type) '(?:const )?([^']+)'")
#: 오류 줄 앞의 파일(`D:\…\Source\Engine/X.h(98,9): error:`). 빠진 include 는 고른 헤더가 아니라 그것이 끌어온 헤더에 있을 수 있다.
ERROR_FILE_PATTERN = re.compile(r"^\s*(.+?)\((\d+),\d+\): (?:fatal )?error: ")
#: 플랫폼 폴더 목록이 든 표(플랫폼 사슬 린트와 함께 쓴다).
HOST_PLATFORM_FOLDER = "Windows"


@dataclass(frozen=True)
class SyntaxUnit:
    """TU 하나 — @p arguments 는 원본 파일을 뺀 컴파일 명령이다."""
    file: Path
    directory: str
    arguments: str


def expand_entry(entry: dict) -> list[str]:
    """컴파일 DB 항목이 담은 원본 파일들(본 트리 경로) — 묶음 TU 면 담은 파일, 아니면 자기 자신."""
    file_path = entry["file"].replace("\\", "/")
    if "/unity/" not in file_path.lower():
        return [file_path]
    text = Path(file_path).read_text(encoding="utf-8", errors="replace") if Path(file_path).is_file() else ""
    return [included.replace("\\", "/") for included in UNITY_INCLUDE_PATTERN.findall(text)]


def strip_arguments(command: str, keep_module_guards: bool) -> str:
    """원본 · 산출물 자리와(@p keep_module_guards 가 거짓이면) 가드를 뺀 명령."""
    command = OUTPUT_ARGUMENT_PATTERN.sub("", SOURCE_ARGUMENT_PATTERN.sub("", command))
    return command if keep_module_guards else MODULE_GUARD_INCLUDE_PATTERN.sub("", command)


def make_units(database: list[dict], main_root: Path, tree_root: Path) -> dict[str, SyntaxUnit]:
    """컴파일 DB 의 Source TU 를 이 트리의 파일로 푼다(열쇠는 `Source/…` 소문자). 따로 짓는 항목이 묶음에 든 것보다 앞선다. 이 트리에 없는 파일은 뺀다."""
    source_prefix = main_root.as_posix().lower() + "/source/"
    keep_module_guards = main_root.resolve() == tree_root.resolve()
    units: dict[str, SyntaxUnit] = {}
    for entry in sorted(database, key=lambda item: "/unity/" in item["file"].replace("\\", "/").lower()):
        arguments = strip_arguments(rewrite_command(entry["command"], main_root, tree_root), keep_module_guards)
        for file_path in expand_entry(entry):
            if not file_path.lower().startswith(source_prefix) or Path(file_path).suffix.lower() not in SOURCE_EXTENSIONS:
                continue
            relative = file_path[len(source_prefix) - len("source/"):]
            tree_file = tree_root / relative
            if relative.lower() not in units and tree_file.is_file():
                units[relative.lower()] = SyntaxUnit(tree_file, entry["directory"], arguments)
    return units


def borrow_unit(relative: str, units: dict[str, SyntaxUnit], tree_root: Path) -> SyntaxUnit | None:
    """DB 에 없는 새 파일은 가장 가까운 폴더의 TU 명령을 빌린다(층 가드가 폴더마다 다르다) — 같은 폴더 안에서는 테스트 · 서버 · 클라이언트 갈래가 같은 것이 앞선다. 없으면 None."""
    def make_branch(path: str) -> tuple[bool, ...]:
        return tuple(f"/{name}/" in path.lower() for name in ("tests", "server", "client"))

    wanted = make_branch(relative)
    folder = Path(relative).parent
    while len(folder.parts) > 1:
        prefix = folder.as_posix().lower() + "/"
        list_key = [key for key in units if key.startswith(prefix)]
        if list_key:
            unit = units[next((key for key in list_key if make_branch(key) == wanted), list_key[0])]
            return SyntaxUnit(tree_root / relative, unit.directory, unit.arguments)
        folder = folder.parent
    return None


def select_units(list_file: list[Path], units: dict[str, SyntaxUnit], main_root: Path, tree_root: Path) -> tuple[dict[str, SyntaxUnit], list[str]]:
    """@p list_file 의 .cpp 와, 헤더를 (다른 헤더를 거쳐서라도) 포함하는 TU 모두. 둘째는 이 구성이 짓지 않는 파일(본 트리에도 있는데 DB 에 없다)."""
    selected: dict[str, SyntaxUnit] = {}
    list_unbuilt: list[str] = []
    source_root = (tree_root / "Source").resolve()
    list_pending: list[str] = []
    for path in list_file:
        relative = path.resolve().relative_to(tree_root.resolve()).as_posix()
        if path.suffix.lower() in HEADER_EXTENSIONS | {".inl"}:
            list_pending.append(relative)
            continue
        unit = units.get(relative.lower())
        if unit is None and not (main_root / relative).is_file():
            unit = borrow_unit(relative, units, tree_root)
        if unit is None:
            list_unbuilt.append(relative)
        else:
            selected[relative.lower()] = unit
    index = IncludeIndex(source_root)
    visited: set[str] = set()
    while list_pending:
        header = list_pending.pop()
        if header.lower() in visited:
            continue
        visited.add(header.lower())
        for includer in index.get_including_files(header[len("Source/"):]):
            relative = "Source/" + includer.resolve().relative_to(source_root).as_posix()
            if includer.suffix.lower() not in SOURCE_EXTENSIONS:
                list_pending.append(relative)
            elif relative.lower() in units:
                selected[relative.lower()] = units[relative.lower()]
    return selected, list_unbuilt


def strip_header_arguments(arguments: str, tree_root: Path) -> str:
    """PCH 강제 포함(`cmake_pch.hxx` 와 Source 아래 헤더)과 층 가드를 뺀 명령. PCH 가 헤더의 빠진 include 를 가리기 때문이다."""
    source_prefix = (tree_root / "Source").as_posix().lower() + "/"

    def keep(match: re.Match[str]) -> str:
        path = match.group(1).strip('"').replace("\\", "/").lower()
        return "" if path.endswith("cmake_pch.hxx") or path.startswith(source_prefix) else match.group(0)

    return LAYER_GUARD_INCLUDE_PATTERN.sub("", FORCED_INCLUDE_PATTERN.sub(keep, arguments))


def read_other_platform_folders(tree_root: Path) -> set[str]:
    """호스트(Windows, 이 명령은 Windows 의 컴파일 DB 만 읽는다)가 아닌 플랫폼 폴더 이름. 목록은 빌드 규칙(`PlatformFolders.cmake`)에서 읽는다."""
    return {name for name in list_platform_folders(tree_root) if name != HOST_PLATFORM_FOLDER}


def make_header_units(list_header: list[Path], units: dict[str, SyntaxUnit], tree_root: Path, work_folder: Path,
                      other_platform_folders: set[str]) -> tuple[dict[str, SyntaxUnit], list[str], list[str]]:
    """헤더마다 `#include` 한 줄짜리 TU(@p work_folder 에 쓴다)와, 가장 가까운 폴더 TU 의 명령에서 PCH 강제 포함을 뺀 것.
    둘째는 빌릴 명령이 없는 헤더, 셋째는 @p other_platform_folders 아래라 건너뛴 헤더."""
    selected: dict[str, SyntaxUnit] = {}
    list_unbuilt: list[str] = []
    list_other_platform: list[str] = []
    for index, header in enumerate(list_header):
        relative = header.resolve().relative_to(tree_root.resolve()).as_posix()
        if other_platform_folders.intersection(Path(relative).parent.parts):
            list_other_platform.append(relative)
            continue
        unit = borrow_unit(relative, units, tree_root)
        if unit is None:
            list_unbuilt.append(relative)
            continue
        source = work_folder / f"{index}_{header.stem}.cpp"
        source.write_text(f'#include "{header.resolve().as_posix()}"\n', encoding="utf-8")
        selected[relative] = SyntaxUnit(source, unit.directory, strip_header_arguments(unit.arguments, tree_root))
    return selected, list_unbuilt, list_other_platform


def is_configuration_guard(header: Path, list_error: list[str]) -> bool:
    """첫 오류가 @p header 자신의 `#error` 줄이면 참이다. 구성 전용 헤더(`Std/` 저장 등)가 다른 구성에서 스스로 멈춘 것이라 빠진 include 가 아니다."""
    file_match = ERROR_FILE_PATTERN.match(list_error[0])
    if file_match is None or Path(file_match.group(1)).resolve() != header.resolve():
        return False
    lines = header.read_text(encoding="utf-8", errors="replace").splitlines()
    line_index = int(file_match.group(2)) - 1
    return line_index < len(lines) and lines[line_index].lstrip().startswith("#error")


def describe_header_problem(header: str, list_error: list[str]) -> list[str]:
    """헤더 단독 TU 의 오류를 "헤더 X 가 Y 를 스스로 include 하지 않는다" 꼴 첫 줄과 오류 줄로 바꾼다. 빠진 선언이 아닌 오류(재정의 등)는 단독 컴파일 실패로 낸다."""
    line = next((line for line in list_error if MISSING_NAME_PATTERN.search(line)), None)
    if line is None:
        return [f"헤더 {header} 가 단독으로 컴파일되지 않는다", *(f"  {line}" for line in list_error)]
    culprit = header
    file_match = ERROR_FILE_PATTERN.match(line)
    path = file_match.group(1).replace("\\", "/") if file_match else ""
    if "/Source/" in path:
        culprit = path[path.rfind("/Source/") + 1:]
    via = "" if culprit.lower() == header.lower() else f" ({header} 를 거쳐)"
    return [f"헤더 {culprit} 가 '{MISSING_NAME_PATTERN.search(line).group(1)}' 의 선언을 스스로 include 하지 않는다{via}", *(f"  {line}" for line in list_error)]


def find_unit_problems(unit: SyntaxUnit) -> list[str]:
    """TU 하나의 오류 줄(앞 몇 줄). 통과면 빈 목록이다."""
    # 경고는 보지 않되 DB 가 오류로 올린 것(-Werror=…)은 그대로 오류다.
    result = run_process([*split_command(unit.arguments), "-fsyntax-only", "--", str(unit.file)], cwd=Path(unit.directory))
    if result.return_code == 0:
        return []
    list_line = [line for line in (result.stdout + result.stderr).splitlines() if ERROR_PATTERN.search(line)]
    return list_line[:MAX_ERRORS_PER_UNIT] or [(result.stdout + result.stderr).strip()[-400:]]


def split_command(command: str) -> list[str]:
    """컴파일 DB 의 Windows 명령 글을 인자로 가른다 — 따옴표로 묶은 낱말은 하나이고, `\\"` 는 글자 그대로의 따옴표다."""
    list_argument: list[str] = []
    for match in re.finditer(r'(?:[^\s"\\]|\\+"|\\|"(?:[^"\\]|\\.)*")+', command):
        word = re.sub(r'(?<!\\)"', "", match.group(0))
        list_argument.append(word.replace('\\"', '"'))
    return list_argument


class SyntaxCommand(Command):
    name = "syntax"
    help = "유니티를 푼 구문 확인(clang-cl -fsyntax-only, 본 트리 컴파일 DB 를 읽기만 한다) — --changed [기준]: 바뀐 파일이 닿는 TU, --all: 전부, --files: 지정 파일, --direct: 헤더를 넓히지 않음, --define: 더할 매크로, --jobs: 동시 수, --headers [폴더]: 헤더 단독 TU(PCH 뺌)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        mode = parser.add_argument_group("고르기(하나 이상)")
        mode.add_argument("--changed", nargs="?", const=DEFAULT_BASE, metavar="기준", help=f"기준(기본 {DEFAULT_BASE})과 다른 파일이 닿는 TU")
        mode.add_argument("--all", action="store_true", help="컴파일 DB 의 Source TU 전부")
        mode.add_argument("--files", nargs="+", type=Path, help="지정한 파일(헤더는 포함하는 TU 로)")
        mode.add_argument("--headers", nargs="*", type=Path, metavar="폴더", help="헤더 단독 모드: 폴더 아래 헤더(--changed · --files 면 그 가운데 헤더, --all 이면 Source 전부)마다 한 줄짜리 TU")
        parser.add_argument("--direct", action="store_true", help="고른 .cpp 만 — 고른 헤더를 포함하는 TU 로 넓히지 않는다")
        parser.add_argument("--define", action="append", default=[], metavar="이름", help="모든 TU 에 더할 매크로(되풀이해 준다)")
        parser.add_argument("--rest", action="store_true", help="고른 것의 나머지 TU")
        parser.add_argument("--jobs", type=int, default=DEFAULT_JOBS, help=f"동시 수 상한(기본 {DEFAULT_JOBS}, 남은 커밋 메모리가 모자라면 줄인다)")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help=f"읽을 컴파일 DB 의 프리셋(기본 {DEFAULT_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.all == (args.changed is not None or args.files is not None or bool(args.headers)):
            self.parser.error("--all 하나 또는 --changed · --files · --headers <폴더> 를 준다")
        if args.rest and args.all:
            self.parser.error("--rest 는 --changed · --files 와 쓴다")
        if args.headers is not None and (args.rest or args.direct):
            self.parser.error("--headers 는 --rest · --direct 와 쓰지 않는다")
        if not is_windows_host():
            print("[syntax] Windows 의 clang-cl 컴파일 DB 만 읽는다")
            return ExitCode.USAGE_ERROR

        tree_root = context.root
        main_root = context.main_root
        admission = MemoryAdmission("syntax", args.jobs, tree_root)   # --jobs 는 상한 — 다른 작업자 · 묶음 검증과 겹쳐도 커밋 한도 안에서 돈다
        database_path = main_root / "build" / args.preset / "compile_commands.json"
        if not database_path.is_file():
            print(f"[syntax] {database_path} 가 없다 — 본 트리를 구성한 뒤 돌린다(이 명령은 빌드하지 않는다)")
            return ExitCode.USAGE_ERROR
        units = make_units(json.loads(database_path.read_text(encoding="utf-8")), main_root, tree_root)
        if args.headers is not None:
            with tempfile.TemporaryDirectory(prefix="sw-headers-") as work_folder:
                return self._run_headers(args, units, tree_root, Path(work_folder), admission)
        selected, list_unbuilt = units, []
        if not args.all:
            list_file = [path if path.is_absolute() else tree_root / path for path in args.files or []]
            if args.changed is not None:
                list_file += changed_files(tree_root, args.changed)
            if args.direct:
                list_file = [path for path in list_file if path.suffix.lower() in SOURCE_EXTENSIONS]
            selected, list_unbuilt = select_units(list_file, units, main_root, tree_root)
        for relative in list_unbuilt:
            print(f"[syntax] 건너뜀({args.preset} 이 짓지 않는 파일): {relative}")
        if args.rest:
            selected = {key: unit for key, unit in units.items() if key not in selected}

        return run_units(selected, args, admission, lambda key, list_error: [key, *(f"  {line}" for line in list_error)])

    def _run_headers(self, args: argparse.Namespace, units: dict[str, SyntaxUnit], tree_root: Path, work_folder: Path, admission: MemoryAdmission) -> int:
        list_path = [tree_root / "Source"] if args.all else [path if path.is_absolute() else tree_root / path for path in [*args.headers, *(args.files or [])]]
        if args.changed is not None:
            list_path += changed_files(tree_root, args.changed)
        list_header = sorted({header for path in list_path for header in (path.rglob("*") if path.is_dir() else [path])
                              if header.suffix.lower() in HEADER_EXTENSIONS and header.is_file()})
        selected, list_unbuilt, list_other_platform = make_header_units(list_header, units, tree_root, work_folder, read_other_platform_folders(tree_root))
        for relative in list_unbuilt:
            print(f"[syntax] 건너뜀(빌릴 {args.preset} 명령이 없는 헤더): {relative}")
        if list_other_platform:
            print(f"[syntax] 건너뜀(다른 플랫폼 폴더의 헤더) {len(list_other_platform)}개")

        def describe(key: str, list_error: list[str]) -> list[str] | None:
            return None if is_configuration_guard(tree_root / key, list_error) else describe_header_problem(key, list_error)

        return run_units(selected, args, admission, describe)


def run_units(selected: dict[str, SyntaxUnit], args: argparse.Namespace, admission: MemoryAdmission, describe: Callable[[str, list[str]], list[str] | None]) -> int:
    """@p selected 를 동시에 본다(@p admission 이 TU 마다 남은 메모리를 다시 잰다). 진 TU 는 @p describe 가 만든 줄로 내고, @p describe 가 None 이면 구성 전용으로 건너뛴 것으로 센다."""
    defines = "".join(f" /D{name}" for name in args.define)
    selected = {key: replace(unit, arguments=unit.arguments + defines) for key, unit in selected.items()}

    lower_priority()
    started = time.monotonic()
    print(f"[syntax] TU {len(selected)}개 · 동시 상한 {admission.cpu_limit}", flush=True)
    failed_count = 0
    guarded_count = 0
    with ThreadPoolExecutor(admission.cpu_limit) as pool:
        for done_count, (key, list_error) in enumerate(zip(selected, pool.map(lambda unit: admission.run(find_unit_problems, unit), selected.values())), start=1):
            list_line = describe(key, list_error) if list_error else []
            if list_line is None:
                guarded_count += 1
            elif list_line:
                failed_count += 1
                print(*(f"  {line}" for line in list_line), sep="\n", flush=True)
            if done_count % PROGRESS_STEP == 0:
                print(f"[syntax] {done_count}/{len(selected)} ({time.monotonic() - started:.0f} s)", flush=True)
    guarded = f" · 구성 전용(스스로 #error) {guarded_count}개" if guarded_count else ""
    print(f"[syntax] {'FAIL' if failed_count else 'OK'} — TU {len(selected)}개 가운데 오류 {failed_count}개{guarded} ({time.monotonic() - started:.0f} s · 동시 최대 {admission.peak})")
    return ExitCode.FAILURE if failed_count else ExitCode.PASSED
