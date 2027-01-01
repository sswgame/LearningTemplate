"""
Scripts/lint/tool_checks.py

바깥 도구로 도는 검사 명령 — clang-tidy(`tidy`), dxc · fxc 셰이더 컴파일(`shader-syntax-check`). 둘 다 본 트리의 빌드 산출물을 읽기만 하고 결과를 `build/Cache/` 에 기억한다.
"""

from __future__ import annotations

import argparse
import hashlib
import inspect
import json
import os
import re
import tempfile
import time
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

from common.command_output import Problem, Severity, format_duration, output
from common.app_run import flag, option
from common.config_file import read_json, require_table, require_value
from common.file_store import ResultCache, file_sha256, to_cache_key
from common.git import list_changed_files, list_tracked_files
from common.host_platform import executable_name, is_windows_host
from common.include_graph import (FORCED_INCLUDE_PATTERN, HEADER_EXTENSIONS, INCLUDE_DIR_PATTERN, INCLUDE_INDEX_FOLDER_NAME, IncludeClosure, IncludeIndex, SOURCE_EXTENSIONS, added_files,
                                  changed_files, expand_pch_headers, find_change_base, list_carried_inputs, lower_priority, read_database, read_other_platform_folders, require_current_build,
                                  rewrite_command, split_unity_entry, unquote_argument, validate_skipped)
from common.key_tables import DevConfigSection, ScriptMember, ShaderPlanKey
from common.project_constants import DEV_CONFIG_FILE, DIR_CACHE, KEY_LLVM_TOOLS_SUBDIR, PUSHED_BASE, RELEASE_PRESET, is_shader_source
from common.project_paths import BIN_THIRD_PARTY_FOLDER, SOURCE_FOLDER, get_bin_dir, get_build_dir
from common.run_process import ExitCode, map_in_threads, run_process
from common.script_command import Command, CommandError, ScriptContext
from common.tool_download import load_search_paths
from common.verify_config import MemoryAdmission, OUT_OF_MEMORY_PATTERN, VERIFY_CONFIG_PATH, get_machine_slots
from environment_setup.tool_install import clang_tidy_file_name
from assets.asset_guid import CONTENT_FOLDER, make_source_disk_path


# ------------------------------------------------------------------------------
# clang-tidy 를 병렬로 돌리고 진단을 검사 이름별로 모아 센다(`TidyCommand`)
# ------------------------------------------------------------------------------


#: 묶음 검증이 늘 짓는 구성. DB 의 유니티 묶음 항목은 `split_unity_entry` 가 원본 TU 로 펼친다.
DEFAULT_PRESET = RELEASE_PRESET
#: 결과 캐시 — 본 트리 기준(`common.file_store`).
TIDY_CACHE_DIR = Path(DIR_CACHE) / "TidyCache"
#: `-###` 이 찍는 cc1 인자에서 시스템 포함 폴더와 대상(MSVC 판이 든다).
SYSTEM_INCLUDE_PATTERN = re.compile(r'"-(?:internal-isystem|internal-externc-isystem|triple)" "([^"]+)"')


def _clang_tidy_path(main_root: Path) -> Path:
    """본 트리 LLVM 키트의 clang-tidy. 없으면 오류 — 다른 판으로 대신하지 않는다(판마다 검사 목록 · 결과가 다르다)."""
    path = main_root / load_search_paths()[KEY_LLVM_TOOLS_SUBDIR] / "bin" / clang_tidy_file_name()
    if not path.is_file():
        raise RuntimeError(f"{path} 가 없다 — `py -3 -m Scripts setup --install` 이 이미 깐 키트에도 clang-tidy 를 더한다")
    return path


def load_database(main_root: Path, tree_root: Path, preset: str) -> list[dict]:
    """본 트리 컴파일 DB 의 Source TU 를 이 트리 경로로 바꿔 돌려준다(빌드가 만든 생성 소스는 뺀다)."""
    list_carried = list_carried_inputs(main_root, tree_root, preset)
    source_root = (main_root / SOURCE_FOLDER).as_posix().lower() + "/"
    list_entry = []
    for entry in (split for unity in read_database(main_root, preset) for split in split_unity_entry(unity)):
        file_path = entry["file"].replace("\\", "/")
        if not file_path.lower().startswith(source_root):
            continue
        relative = file_path[len(str(main_root)) + 1:]
        # 본 트리에서도 PCH 강제 포함을 푼다. 워크트리는 `rewrite_command` 가 풀어서, 두 트리의 명령 꼴이 같아야 캐시 키가 같다.
        list_entry.append({
            "directory": entry["directory"],
            "file": (tree_root / relative).as_posix(),
            "command": expand_pch_headers(rewrite_command(entry["command"], main_root, tree_root, list_carried)),
        })
    require_current_build([entry["command"] for entry in list_entry], main_root, tree_root, preset)
    return list_entry


def _find_including_unit(header: Path, entry_by_file: dict[str, dict], index: IncludeIndex, source_root: Path) -> dict | None:
    """@p header 를 (헤더를 거쳐서라도) 포함하는 TU 가운데 컴파일 DB 에 있는 가장 가까운 것의 항목. 없으면 None.
    역 포함 표 훑기는 정본 `IncludeIndex.find_including_units` 하나다(닿는 테스트 고르기와 같은 거리)."""
    tree_root = source_root.resolve().parent
    try:
        start = header.resolve().relative_to(tree_root).as_posix()
    except ValueError:
        return None
    map_unit = index.find_including_units({start: (0, start)}, tree_root)
    for relative, _ in sorted(map_unit.items(), key=lambda item: (item[1][0], item[0])):
        hit = entry_by_file.get((tree_root / relative).resolve().as_posix().lower())
        if hit is not None:
            return hit
    return None


def select_entries(list_entry: list[dict], list_file: list[Path], source_root: Path, index_cache: Path | None = None) -> tuple[list[dict], list[Path]]:
    """
    파일 목록을 TU 로 바꾼다. 헤더는 같은 폴더 · 같은 이름의 .cpp 로 보고, 짝이 없으면 그 헤더를 포함하는 가장 가까운 TU 로 본다(`_find_including_unit`).
    @p index_cache 는 역 포함 표 캐시 폴더다(`IncludeIndex` 의 cache_folder).
    """
    entry_by_file = {entry["file"].lower(): entry for entry in list_entry}
    index = IncludeIndex(source_root, cache_folder=index_cache)
    selected: dict[str, dict] = {}
    list_skipped: list[Path] = []
    for path in list_file:
        candidates = [path] if path.suffix.lower() in SOURCE_EXTENSIONS else [path.with_suffix(ext) for ext in sorted(SOURCE_EXTENSIONS)]
        hit = next((entry_by_file[c.resolve().as_posix().lower()] for c in candidates if c.resolve().as_posix().lower() in entry_by_file), None)
        if hit is None and path.suffix.lower() in HEADER_EXTENSIONS:
            hit = _find_including_unit(path, entry_by_file, index, source_root)
        if hit is None:
            list_skipped.append(path)
        else:
            selected[hit["file"].lower()] = hit
    return list(selected.values()), list_skipped


def _make_base_digest(clang_tidy: Path, compiler: str, tree_root: Path, main_root: Path, list_extra: list[str]) -> str:
    """모든 TU 가 나누는 키 재료: clang-tidy 실행 파일 · `.clang-tidy` · 검사 인자 · vcpkg 설치 상태 · STL · SDK 판(꺾쇠 시스템 헤더)."""
    digest = hashlib.sha256()
    for path in (clang_tidy, tree_root / ".clang-tidy", main_root / "build" / "vcpkg_installed" / "vcpkg" / "status"):
        digest.update(file_sha256(path).encode() if path.is_file() else b"-")
    digest.update(json.dumps(list_extra).encode())
    digest.update(json.dumps(_list_system_include(compiler)).encode())
    return digest.hexdigest()


def _list_system_include(compiler: str) -> list[str]:
    """컴파일러 드라이버가 정한 시스템 포함 폴더와 대상 — MSVC STL · Windows SDK · libstdc++ 의 판이 폴더 이름에 든다(`14.51.36231` · `10.0.26100.0`).

    꺾쇠 시스템 헤더는 빌드 폴더 밖이라 포함 닫힘에 들지 않아, 판이 올라도 키가 같았다. `-###` 은 컴파일하지 않고 cc1 명령줄만 찍는다."""
    result = run_process([compiler, "-###", "-c", "-x", "c++", os.devnull])
    list_found = SYSTEM_INCLUDE_PATTERN.findall(result.stdout + result.stderr)
    if not list_found:
        raise RuntimeError(f"{compiler} -### 가 시스템 포함 폴더를 찍지 않았다(종료 코드 {result.return_code})")
    return list_found


def find_compiler(entry: dict) -> str:
    """컴파일 DB 항목의 컴파일러 경로(명령의 첫 낱말)."""
    match = re.match(r'\s*(?:"([^"]+)"|(\S+))', entry["command"])
    if match is None:
        raise RuntimeError(f"컴파일 DB 의 명령에서 컴파일러를 찾지 못했다: {entry['command'][:200]}")
    return match.group(1) or match.group(2)


def _make_cache_material(entry: dict, closure: IncludeClosure, cache: ResultCache) -> str | None:
    """TU 하나의 키 재료(명령 · 포함 닫힘의 경로와 해시)를 경로 자리표시자 꼴로. 같은 내용의 두 트리는 같은 글을 낸다. 닫힘을 풀 수 없으면 None."""
    command, directory = entry["command"], entry["directory"]
    include_dirs = tuple(to_cache_key(str(Path(directory, unquote_argument(d)))) for d in INCLUDE_DIR_PATTERN.findall(command))
    list_forced = [str(Path(directory, unquote_argument(f))) for f in FORCED_INCLUDE_PATTERN.findall(command)]
    list_file = closure.collect(entry["file"], list_forced, include_dirs)
    if list_file is None:
        return None
    # 자리표시자로 바꾼 뒤에 줄을 세운다. 날 경로로 세우면 두 트리의 줄 순서가 다르다.
    list_line = sorted(cache.to_placeholder("\n".join(f"{path}={file_digest}" for path, file_digest in list_file)).split("\n"))
    return "\n".join([cache.to_placeholder(command), *list_line])


def make_cache_key(base_digest: str, entry: dict, closure: IncludeClosure, cache: ResultCache) -> str | None:
    """TU 하나의 캐시 키(`_make_base_digest` + `_make_cache_material`). 포함 닫힘을 풀 수 없으면 None(캐시하지 않는다)."""
    material = _make_cache_material(entry, closure, cache)
    return None if material is None else hashlib.sha256(f"{base_digest}\n{material}".encode()).hexdigest()


def select_check_args(unit_count: int, changed_only: bool, unit_limit: int) -> list[str]:
    """이 실행에 덧붙일 검사 인자. `.clang-tidy` 의 목록 뒤에 붙는다(clang-tidy `--checks`)."""
    return ["--checks=-clang-analyzer-*"] if changed_only and unit_count > unit_limit else []


def _run_one(clang_tidy: Path, database_dir: Path, file_path: str, list_extra: list[str]) -> tuple[str, int, str]:
    result = run_process([clang_tidy, "-p", database_dir, "--quiet", *list_extra, file_path])
    return file_path, result.return_code, result.stdout + result.stderr


class TidyCommand(Command):
    """
    clang-tidy 를 병렬로 돌리고 진단을 검사 이름별로 모아 센다. 검사 목록은 루트 `.clang-tidy` 하나다.

      py -3 -m Scripts tidy                      # Source 의 모든 TU
      py -3 -m Scripts tidy --changed [기준]     # 기준(기본 origin/main)과 작업 트리가 다른 파일만 — 묶음 검증이 부른다
      py -3 -m Scripts tidy --files a.cpp b.h    # 지정한 파일만
      py -3 -m Scripts tidy --out 진단.json      # 진단 전체를 JSON 으로
      py -3 -m Scripts tidy --files a.cpp -- --fix                       # `--` 뒤는 clang-tidy 에 그대로

    컴파일 DB 는 본 트리 `build/<프리셋>/compile_commands.json` 을 읽기만 한다 — 빌드하지 않고 빌드 폴더에 쓰지도 않는다.
    워크트리에서 돌리면 DB 의 본 트리 경로(build · Tools 밖)를 이 트리로 바꾼 사본을 임시 폴더에 두고 그것을 쓴다(헤더도 이 트리 것을 본다).
    PCH 사용 플래그(/Yu · /Fp)는 뺀다 — clang-tidy 가 남이 짓는 중인 .pch 를 읽지 않게. 강제 포함(/FI)은 둔다(TU 가 그 헤더에 기댄다).
    tidy 전용 PCH(임시 폴더에 clang-cl /Yc)는 2026-12-02 재 보고 넣지 않았다. 헤더 파싱이 TU 당 CPU 1~3 초로 전체(17~68 초)의 2~4% 라 잡음 안이었다.
    TU 시간의 대부분은 검사 자체이고 clang-analyzer 가 59% 다(2026-12-27 무작위 16 TU: CPU 196 초 가운데 analyzer 를 빼면 81 초, 파싱 29 초).
    `--changed` 의 TU 가 `_tidyAnalyzerUnitLimit`(Verify.json)를 넘으면 analyzer 를 빼고 돈다 — 밀린 묶음이 전체 트리가 되면 몇 시간이 걸린다. 빠진 몫은 인자 없는 전체 실행이 본다
    (상용 엔진도 정적 분석기는 일상 빌드와 따로 돈다 — UE `-StaticAnalyzer`).

    헤더 하나가 바뀌면 그 헤더를 포함하는 TU 를 모두 돌지 않고 하나만 돈다(같은 폴더 · 같은 이름 .cpp, 없으면 가장 가까운 포함 TU — `select_entries`).
    바뀐 줄만 보는 진단 필터(clang-tidy-diff 의 -line-filter)는 두지 않는다 — 분석은 TU 전체를 그대로 해 시간이 줄지 않고, 판정은 진단이 아니라 실패한 TU 수다.

    결과 캐시(ccache direct 모드 꼴): 통과한 TU 의 출력을 본 트리 `build/Cache/TidyCache/` 에 둔다(본 트리 · 워크트리가 나눈다). 키는 clang-tidy 실행 파일 ·
    `.clang-tidy` · 검사 인자 · 컴파일 명령 · vcpkg 설치 상태 · 컴파일러의 시스템 포함 폴더(MSVC STL · Windows SDK 판) · TU 와 그 포함 닫힘(-I · /FI 로 찾은 모든 헤더의 경로와 내용 해시 — 조건부 포함도 넣어
    넘치게 잡는다)이다. 하나라도 바뀌면 다시 돈다. 오래 쓰지 않은 항목은 `clean-dev-caches` 가 DevConfig `_cacheEviction` 의 나이 · 상한으로 지운다. 풀지 못하는 매크로 포함(`#include MACRO`)이 닫힘에 있는 TU 는 캐시하지 않는다.
    clang-tidy 는 낮은 우선순위로 돈다 — 묶음 검증이 changed · cpu 단계와 겹쳐 띄운다(Scripts/verify/preflight.sh).

    종료 코드: clang-tidy 오류(WarningsAsErrors 로 오른 검사 · 컴파일 오류)가 하나라도 있으면 FAILURE.
    """

    name = "tidy"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        mode = parser.add_mutually_exclusive_group()
        mode.add_argument("--changed", nargs="?", const=PUSHED_BASE, metavar="기준", help=f"기준(기본 {PUSHED_BASE})과 다른 파일만")
        mode.add_argument("--files", nargs="+", type=Path, help="지정한 파일만")
        parser.add_argument("--out", type=Path, help="중복을 뺀 진단 전체를 JSON 으로 쓴다")
        parser.add_argument("extra", nargs="*", help="`--` 뒤는 clang-tidy 에 그대로")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_extra: list[str] = args.extra
        tree_root = context.root
        main_root = context.main_root
        clang_tidy = _clang_tidy_path(main_root)
        list_entry = load_database(main_root, tree_root, DEFAULT_PRESET)
        compiler = find_compiler(list_entry[0])

        list_skip_line: list[str] = []
        skip_failed = False
        if args.changed is not None or args.files:
            list_file = changed_files(tree_root, args.changed) if args.changed is not None else [path if path.is_absolute() else tree_root / path for path in args.files]
            list_entry, list_skipped = select_entries(list_entry, list_file, tree_root / SOURCE_FOLDER, main_root / TIDY_CACHE_DIR / INCLUDE_INDEX_FOLDER_NAME)
            for path in list_skipped:
                output.detail(f"[tidy] 건너뜀(컴파일 DB 에 TU 가 없다): {path}")

            def to_relative(path: Path) -> str:
                resolved = path.resolve()
                return resolved.relative_to(tree_root.resolve()).as_posix() if resolved.is_relative_to(tree_root.resolve()) else resolved.as_posix()

            list_skip_line, skip_failed = validate_skipped("tidy", list(map(to_relative, list_file)), list(map(to_relative, list_skipped)), len(list_entry),
                                                        added_files(tree_root, args.changed) if args.changed is not None else set(),
                                                        read_other_platform_folders(tree_root))
        # `--` 뒤 인자(--fix 등)는 부작용이 있어 캐시를 쓰지 않는다.
        use_cache = not list_extra

        lower_priority(idle=True)
        config_path = tree_root / VERIFY_CONFIG_PATH
        unit_limit = require_value(require_table(config_path), "_tidyAnalyzerUnitLimit", int, config_path)
        list_check = select_check_args(len(list_entry), args.changed is not None, unit_limit)
        if list_check:
            output.detail(f"[tidy] TU {len(list_entry)} > {unit_limit}: clang-analyzer 를 빼고 돈다 — 전체 검사는 `py -3 -m Scripts tidy`")
        started = time.monotonic()
        cache = ResultCache(main_root / TIDY_CACHE_DIR, tree_root, main_root)
        cache.set_carried(list_carried_inputs(main_root, tree_root, DEFAULT_PRESET))
        base_digest = _make_base_digest(clang_tidy, compiler, tree_root, main_root, [*list_check, *list_extra]) if use_cache else ""
        closure = IncludeClosure()
        list_result: list[tuple[str, int, str]] = []
        list_run: list[tuple[dict, str | None]] = []
        for entry in list_entry:
            key = make_cache_key(base_digest, entry, closure, cache) if use_cache else None
            cached = cache.read(key) if key else None
            if cached is None:
                list_run.append((entry, key))
            else:
                list_result.append((entry["file"], 0, cached))
        output.detail(f"[tidy] 캐시 적중 {len(list_result)}/{len(list_entry)} TU ({format_duration(time.monotonic() - started)})")
        with tempfile.TemporaryDirectory(prefix="sw-tidy-") as database_dir:
            (Path(database_dir) / "compile_commands.json").write_text(json.dumps([entry for entry, _ in list_run]), encoding="utf-8")
            admission = MemoryAdmission("tidy", (os.cpu_count() or 2) - 2, tree_root)
            output.detail(f"[tidy] 동시 상한 {admission.cpu_limit}(남은 커밋 메모리로 TU 마다 다시 잰다)")
            list_done = map_in_threads(lambda run: admission.run(_run_one, clang_tidy, Path(database_dir), run[0]["file"], [*list_check, *list_extra]), list_run, admission.cpu_limit)
            for index, ((_, key), result) in enumerate(zip(list_run, list_done), 1):
                if key and result[1] == 0:   # 진 TU 는 적지 않는다 — 고친 뒤 다시 돌아야 한다
                    cache.write(key, result[2])
                list_result.append(result)
                output.progress(index, len(list_run), f"tidy TU (동시 최대 {admission.peak})")
            if list_run:
                output.detail(f"[tidy] 돈 TU {len(list_run)} · 동시 최대 {admission.peak}")

        map_diagnostic: dict[tuple[str, int, int, str], Problem] = {}
        error_count = 0
        out_of_memory_count = 0
        for file_path, return_code, printed in list_result:
            list_found = [problem for line in printed.splitlines() if (problem := Problem.parse(line.strip())) is not None and problem.path and problem.code]
            for problem in list_found:
                # 시스템 헤더(MSVC STL 등)에 찍힌 것은 우리 코드의 매크로 · 템플릿이 끌고 들어간 것이라 그 자리를 고칠 수 없다 — 이 트리 밖은 세지 않는다.
                path = Path(problem.path).resolve()
                if path.is_relative_to(tree_root.resolve()):
                    map_diagnostic.setdefault((str(path).lower(), problem.line, problem.column, problem.code),
                                              problem._replace(path=str(path), code=problem.code.split(",")[0]))
            if return_code != 0:
                error_count += 1
                out_of_memory_count += bool(OUT_OF_MEMORY_PATTERN.search(printed))
                if not list_found:
                    output.problem(Problem(f"clang-tidy 종료 코드 {return_code}\n{printed.strip()[:2000]}", file_path))

        list_diagnostic = sorted(map_diagnostic.values(), key=lambda problem: (problem.code, problem.path, problem.line))
        for problem in list_diagnostic:
            output.problem(problem)
        if args.out:
            args.out.write_text(json.dumps([{"path": problem.path, "line": problem.line, "column": problem.column, "level": problem.severity, "check": problem.code, "message": problem.message}
                                            for problem in list_diagnostic], ensure_ascii=False, indent=1), encoding="utf-8")
        counts = Counter(problem.code for problem in list_diagnostic)
        errors = Counter(problem.code for problem in list_diagnostic if problem.severity == Severity.ERROR)
        for check, count in counts.most_common():
            output.detail(f"{count:6d}  {check}{'  (오류 ' + str(errors[check]) + ')' if errors[check] else ''}")
        out_of_memory = f"(메모리 부족 {out_of_memory_count} - 겹친 일 탓일 수 있다, --files 로 다시 돌려 가른다)" if out_of_memory_count else ""
        output.result(f"[tidy] TU {len(list_entry)}, 진단 {len(list_diagnostic)}(오류 {sum(errors.values())}), 실패한 TU {error_count}{out_of_memory}, "
              f"{format_duration(time.monotonic() - started)}")
        for line in list_skip_line:
            output.detail(line)
        return ExitCode.FAILURE if error_count or skip_failed else ExitCode.PASSED


# ------------------------------------------------------------------------------
# 바뀐 셰이더를 쿠커와 같은 인자로 dxc · fxc 실행 파일에 넣어 컴파일만 해 본다(`ShaderSyntaxCommand`)
# ------------------------------------------------------------------------------


DEFAULT_JOBS = 8
ERROR_PATTERN = re.compile(r"error", re.IGNORECASE)
MAX_ERRORS_PER_VARIANT = 6
#: vcpkg 가 dxc · tint 를 두는 자리(본 트리 `build/vcpkg_installed/<트리플릿>/tools/…`). 엔진이 싣는 dxcompiler 와 같은 판이다.
DXC_TOOL_PATH = Path("tools/directx-dxc") / executable_name("dxc")
FXC_SDK_GLOB = "Windows Kits/10/bin/*/x64/fxc.exe"
PLAN_TIMEOUT_SECONDS = 600
#: 통과한 변형의 결과 캐시(`common.file_store`, 본 트리 기준). 키는 도구 판(실행 파일과 옆 DLL 의 해시) · 명령 · Tint 인자, 항목은 읽은 셰이더 파일의 내용 해시다.
#: dxc 는 `-M`(의존 파일만 찍고 컴파일하지 않는다)을 한 번 더 돌려 읽은 파일을 얻는다. fxc 는 의존 파일을 내는 옵션이 없어 `_include_search_folders` 차례로 푼 `IncludeClosure`(조건부 include 까지 넘치게 잡는다)로 대신한다.
SHADER_SYNTAX_CACHE_DIR = Path(DIR_CACHE) / "ShaderSyntaxCache"
TEMPORARY_FOLDER_PLACEHOLDER = "<SW_TEMPORARY>"
#: 엔진이 받아 주는 경고 목록(`ShaderWarningPolicy`). 목록 밖 경고는 엔진에서 컴파일 실패라 여기서도 실패다.
DEV_CONFIG_PATH = Path(DEV_CONFIG_FILE)


def find_disallowed_warnings(text: str, list_pattern: list[str]) -> list[str]:
    """목록 밖 경고 줄. 경고 줄 판정은 엔진 `ShaderWarningPolicy::findDisallowedWarnings` 와 같다(DXC `: warning:` · FXC `: warning X…` · Tint `warning:`)."""
    list_line = []
    for line in text.splitlines():
        if (": warning" in line or " warning:" in line or line.startswith("warning:")) and not any(pattern in line for pattern in list_pattern):
            list_line.append(line.strip())
    return list_line


#: 컴파일러 실행 파일 옆에서 함께 싣는 라이브러리 — 판이 오르면 키가 바뀌어야 한다.
TOOL_LIBRARY_NAMES = ("dxcompiler.dll", "dxil.dll", "libdxcompiler.so", "libdxil.so", "d3dcompiler_47.dll")


@dataclass(frozen=True)
class ShaderVariant:
    """계획의 요청 하나. 형식 인자는 계획의 `formats` 칸이고, @p formats 는 쿠커가 이 요청을 굽는 형식 폴더다(`findBinarySlot`)."""
    source: str
    entry: str
    stage: str
    defines: tuple[str, ...]
    formats: tuple[str, ...]


def read_variants(plan: dict) -> list[ShaderVariant]:
    """계획의 요청. 진입점이 비었으면 스테이지 기본 진입점이다(쿠커 `ShaderStageInfo::resolveEntryPoint` 와 같은 규칙)."""
    if plan[ShaderPlanKey.requests] and ShaderPlanKey.formats not in plan[ShaderPlanKey.requests][0]:
        raise CommandError(f"계획의 요청에 {ShaderPlanKey.formats} 칸이 없다 — App 을 다시 지어 계획을 새로 쓴다")
    list_variant = []
    for request in plan[ShaderPlanKey.requests]:
        entry = request[ShaderPlanKey.entry] or plan[ShaderPlanKey.stages][request[ShaderPlanKey.stage]][ShaderPlanKey.entry]
        list_variant.append(ShaderVariant(request[ShaderPlanKey.source].lower(), entry, request[ShaderPlanKey.stage], tuple(request[ShaderPlanKey.defines]), tuple(request[ShaderPlanKey.formats])))
    return list_variant


def _find_source_path(project_root: Path, variant: ShaderVariant) -> Path:
    """변형의 소스 파일 — 계획의 에셋 id(`engine/…` · `dev/…`)는 그 뿌리 폴더, 헤더 검사가 쓴 소스는 절대 경로 그대로다."""
    source = Path(variant.source)
    return source if source.is_absolute() else project_root / make_source_disk_path(variant.source)


def find_include_roots(plan: dict, project_root: Path) -> list[Path]:
    """계획의 include 루트 폴더. 요청의 소스와 달리 에셋 id 가 아니라 콘텐츠 루트 기준 디스크 경로다(`ShaderBatchCooker::writeCompilePlan`)."""
    return [project_root / CONTENT_FOLDER / folder for folder in plan[ShaderPlanKey.includeRoots]]


def _include_search_folders(source: Path, list_root: list[Path]) -> list[Path]:
    """셰이더 include 를 찾는 폴더 차례: 주 소스 폴더, include 루트(엔진 해석기와 같은 차례에 DXC 의 상대 찾기를 더한 것). 따옴표 include 는 그 앞에 포함한 파일의 폴더를 본다."""
    return [source.parent, *list_root]


def select_variants(list_variant: list[ShaderVariant], list_changed: list[Path], project_root: Path, list_root: list[Path]) -> tuple[list[ShaderVariant], list[Path]]:
    """바뀐 파일을 (거쳐서라도) include 하는 진입점 셰이더의 변형. 둘째는 어느 요청에도 닿지 않은 바뀐 파일이다. 디스크에 없는 소스(생성 셰이더)는 뺀다.
    닫힘을 풀 수 없는 소스(매크로 include)는 무엇이 바뀌어도 고른다."""
    map_changed = {to_cache_key(str(path.resolve())): path.resolve() for path in list_changed}
    closure = IncludeClosure()
    map_closure: dict[str, set[str] | None] = {}
    selected: list[ShaderVariant] = []
    reached: set[str] = set()
    for variant in list_variant:
        if variant.source not in map_closure:
            source = _find_source_path(project_root, variant)
            map_closure[variant.source] = closure.collect_paths(source, _include_search_folders(source, list_root)) if source.is_file() else set()
        set_path = map_closure[variant.source]
        touched = set(map_changed) if set_path is None else set_path & map_changed.keys()
        if touched:
            selected.append(variant)
            reached |= touched
    return selected, sorted(path for key, path in map_changed.items() if key not in reached)


def cover_variants(list_variant: list[ShaderVariant]) -> list[ShaderVariant]:
    """(소스, 진입점, 스테이지, 형식)마다 첫 변형과, 앞 변형에 없던 define 을 가진 변형만 남긴다(쿠커 표본 굽기 `ShaderCookSampleAxis::PermutationDefine` 과 같은 덮기).
    형식이 열쇠에 드는 것은 일부 형식에만 굽는 변형(변위)이 모든 형식에 굽는 변형을 덮어 그 형식을 빠뜨리지 않게 하려는 것이다."""
    map_covered: dict[tuple[str, str, str, tuple[str, ...]], set[str]] = {}
    list_kept = []
    for variant in list_variant:
        key = (variant.source, variant.entry, variant.stage, variant.formats)
        covered = map_covered.get(key)
        if covered is None or not covered.issuperset(variant.defines):
            list_kept.append(variant)
            map_covered.setdefault(key, set()).update(variant.defines)
    return list_kept


def is_standalone_header(header: Path, marker: str) -> bool:
    """첫 줄에 @p marker 가 없으면 단독으로 컴파일해야 하는 헤더다."""
    with header.open(encoding="utf-8", errors="replace") as stream:
        return marker not in stream.readline()


def write_header_probes(plan: dict, list_header: list[Path], project_root: Path, work_folder: Path) -> list[ShaderVariant]:
    """헤더마다 그 헤더 하나만 include 하는 픽셀 진입점 소스를 쓰고 그 변형(요청 define 없음)을 돌려준다. 파일 이름은 헤더의 저장소 상대 경로라 오류 줄에서 헤더가 보인다."""
    entry = plan[ShaderPlanKey.stages][plan[ShaderPlanKey.pixelStage]][ShaderPlanKey.entry]
    probe_folder = work_folder / "headers"
    probe_folder.mkdir()
    list_variant = []
    for header in list_header:
        probe = probe_folder / (header.resolve().relative_to(project_root.resolve()).as_posix().replace("/", "~") + ".hlsl")
        probe.write_text(f'#include "{header.resolve().as_posix()}"\nfloat4 {entry}() : SV_Target {{ return 0; }}\n', encoding="utf-8")
        list_variant.append(ShaderVariant(str(probe), entry, plan[ShaderPlanKey.pixelStage], (), tuple(plan[ShaderPlanKey.formats])))   # 헤더 검사는 고른 형식(--formats)에서 돈다
    return list_variant


# 엔진은 전처리와 컴파일 사이에 `SW_GPU_TEXT_ID( 심각도, "글" )` 을 번호로 바꾼다(ShaderMessageText::resolveAll). 이 명령에는 그 단계가 없어 gpu_message_ids.h 가 이 정의를 보고 글을 버린다.
SYNTAX_CHECK_DEFINE = "SW_SHADER_SYNTAX_CHECK=1"


def make_compile_command(plan: dict, format_name: str, variant: ShaderVariant, project_root: Path, list_root: list[Path], compiler: Path, output: Path) -> list[str]:
    """변형 하나를 형식 @p format_name 으로 컴파일하는 명령. 계획의 인자 첫 칸이 도구(dxc · fxc)다 — 플래그 꼴(`-` · `/`)이 도구마다 다르다."""
    tool, *list_argument = plan[ShaderPlanKey.formats][format_name][variant.stage]
    flag = "/" if tool == "fxc" else "-"
    source = _find_source_path(project_root, variant)
    command = [str(compiler), *(["/nologo"] if tool == "fxc" else []), *list_argument, f"{flag}E", variant.entry]
    for folder in _include_search_folders(source, list_root):
        command += [f"{flag}I", str(folder)]
    stage_macro = plan[ShaderPlanKey.stages][variant.stage][ShaderPlanKey.macro]
    for define in [*variant.defines, *plan[ShaderPlanKey.engineDefines], f"{stage_macro}=1", *plan[ShaderPlanKey.formatDefines][format_name], SYNTAX_CHECK_DEFINE]:
        command += [f"{flag}D", define]
    return [*command, f"{flag}Fo", str(output), str(source)]


def _find_fxc() -> Path | None:
    """가장 새 Windows SDK 의 fxc.exe. 엔진의 FXC 는 System32 d3dcompiler_47 을 부르고 SDK 의 fxc 도 같은 라이브러리를 싣는다."""
    list_found = sorted(Path("C:/Program Files (x86)").glob(FXC_SDK_GLOB))
    return list_found[-1] if list_found else None


def _make_tool_digest(cache: ResultCache, tool: Path) -> str:
    """도구 판: 실행 파일과 옆에 있는 `TOOL_LIBRARY_NAMES` 의 내용 해시."""
    return " ".join(cache.digest(str(path)) or "-" for path in [tool, *(tool.parent / name for name in TOOL_LIBRARY_NAMES)])


def read_dependency_dump(output: str) -> list[str]:
    """dxc `-M` 출력(`대상: 원본 \\` 다음 줄마다 ` 파일 \\`)의 파일들. 경로의 공백은 이스케이프하지 않고 줄마다 하나다."""
    list_path = []
    for index, line in enumerate(output.splitlines()):
        line = line.rstrip().removesuffix("\\").strip()
        if index == 0:
            line = line.split(": ", 1)[1] if ": " in line else ""
        if line:
            list_path.append(line)
    return list_path


def read_problems(output: str) -> list[str]:
    """컴파일러 출력의 오류 줄(앞 몇 줄). 오류 줄이 없으면 끝 글."""
    list_line = [line for line in output.splitlines() if ERROR_PATTERN.search(line)]
    return list_line[:MAX_ERRORS_PER_VARIANT] or [output.strip()[-400:]]


@dataclass(frozen=True)
class ShaderDiagnostic:
    """컴파일러가 짚은 자리 하나. 줄 · 칸은 1 부터다."""
    path: Path
    line: int
    column: int
    severity: str   # error · warning
    message: str


#: 자리가 있는 진단 줄: DXC `파일:줄:칸: error: 글`, FXC `파일(줄,칸-칸): error X3004: 글`(칸 없이 `(줄)` 도 낸다).
LINE_DIAGNOSTIC_PATTERN = re.compile(r"(?P<path>.+?)(?::(?P<dxc_line>\d+):(?P<dxc_column>\d+)|\((?P<fxc_line>\d+)(?:,(?P<fxc_column>\d+))?[-,\d]*\)): (?:fatal )?(?P<severity>error|warning)(?P<message>\b.*)")
#: 자리가 없는 진단 줄: `error: validation errors` · `fatal error: generated SPIR-V is invalid: …` · `error X3501: 'PSMain': entrypoint not found`.
SOURCE_DIAGNOSTIC_PATTERN = re.compile(r"(?:fatal )?(?P<severity>error|warning)(?P<message>(?: X\d+)?: .*)")


def read_diagnostics(output: str, source: Path, list_allowed_warning: list[str]) -> list[ShaderDiagnostic]:
    """dxc · fxc 출력의 오류와 목록 밖 경고. 자리가 없는 진단은 @p source 의 첫 줄에 둔다."""
    list_diagnostic = []
    for line in output.splitlines():
        located = LINE_DIAGNOSTIC_PATTERN.fullmatch(line.strip())
        match = located or SOURCE_DIAGNOSTIC_PATTERN.fullmatch(line.strip())
        if match is None or (match["severity"] == "warning" and any(pattern in line for pattern in list_allowed_warning)):
            continue
        path, line_number, column = source, 1, 1
        if located is not None:
            path = Path(located["path"])
            line_number, column = int(located["dxc_line"] or located["fxc_line"]), int(located["dxc_column"] or located["fxc_column"] or 1)
        list_diagnostic.append(ShaderDiagnostic(path.resolve(), line_number, column, match["severity"], match["message"].removeprefix(":").strip()))
    return list_diagnostic


@dataclass(frozen=True)
class VariantResult:
    """변형 하나의 결과. @p problems 는 사람이 읽는 줄(비면 통과), @p diagnostics 는 같은 실패의 자리다."""
    problems: list[str] = field(default_factory=list)
    diagnostics: list[ShaderDiagnostic] = field(default_factory=list)
    is_cached: bool = False


@dataclass
class CheckReport:
    """`--report` 의 내용. 검사가 끝까지 돌았을 때만 쓴다(계획이 없는 등 시작하지 못하면 파일이 없고 까닭은 표준 출력에 있다)."""
    sources: list[Path] = field(default_factory=list)      # 컴파일한 진입점 셰이더
    unreached: list[Path] = field(default_factory=list)    # 어느 쿠킹 요청도 include 하지 않아 보지 않은 파일
    map_variant: dict[tuple[Path, ShaderDiagnostic], list[str]] = field(default_factory=dict)   # (진입점 셰이더, 진단) → 그 진단을 낸 변형

    def add_failure(self, source: Path, variant_label: str, list_diagnostic: list[ShaderDiagnostic]) -> None:
        for diagnostic in dict.fromkeys(list_diagnostic):
            self.map_variant.setdefault((source, diagnostic), []).append(variant_label)

    def write(self, path: Path) -> None:
        list_row = [{"source": str(source), "path": str(diagnostic.path), "line": diagnostic.line, "column": diagnostic.column, "severity": diagnostic.severity,
                     "message": diagnostic.message, "variants": list_label} for (source, diagnostic), list_label in self.map_variant.items()]
        path.write_text(json.dumps({"sources": [str(source) for source in self.sources], "unreached": [str(source) for source in self.unreached], "diagnostics": list_row},
                                   ensure_ascii=False), encoding="utf-8")


class ShaderSyntaxCommand(Command):
    """
    바뀐 셰이더를 쿠커와 같은 인자로 dxc · fxc 실행 파일에 넣어 컴파일만 해 본다. 엔진을 짓지 못하는 워크트리에서 셰이더를 고친 뒤 통합 쿠킹 전에 오류를 본다
    (언리얼 `ShaderCompileWorker` 가 작업 파일을 받아 컴파일하는 자리).

      py -3 -m Scripts shader-syntax-check --changed [기준]              # 기준(기본 origin/main)과 다른 셰이더 소스가 닿는 진입점 셰이더
      py -3 -m Scripts shader-syntax-check --files Content/engine/resource/shaders/post/post_bloom.hlsl
      … --formats dx11,web        # 형식 폴더 이름(계획의 `formats` 열쇠 — dx11 · dx12 · vk · gl · web 꼴), 기본은 계획의 모든 형식
      … --variants all            # 변형을 모두(기본 cover: 진입점마다 define 하나하나가 한 번은 들게 고른 변형만)
      … --plan <파일>             # 앞서 쓴 계획을 다시 쓴다(없으면 본 트리 App 으로 새로 쓴다)
      … --report <파일>           # 결과를 JSON 으로도 쓴다(편집기 확장 Tools/vscode-extension 이 읽는다). 꼴은 `CheckReport`
      py -3 -m Scripts shader-syntax-check --headers [--changed [기준] | --files …]   # 헤더 단독: 셰이더 헤더(.hlsli · shared 의 .h)마다 그 헤더 하나만 include 하는 빈 진입점(없으면 Content 의 것 모두)
      py -3 -m Scripts shader-syntax-check --write-plan <파일>          # 컴파일하지 않고 계획만 쓴다(Tools/vscode-extension 이 HLSL 언어 서버 설정을 만든다)

    헤더 단독 모드는 ezEngine 의 헤더 단독 컴파일 점검 자리다. 진입점 셰이더는 앞서 include 한 헤더가 뒤 헤더의 빠진 include 를 가려 준다. 계획의 첫 DXC 형식(--formats 로 바꾼다) ·
    픽셀 스테이지 · 엔진 define 만 쓰고 요청 define 은 넣지 않는다. 진입점이 먼저 정의할 매크로를 요구해 단독으로 못 쓰는 헤더는 첫 줄 주석에
    `Scripts/verify/Verify.json` `_shaderHeaderStandaloneMarker` 표지와 까닭을 적어 뺀다.

    무엇을 컴파일하는가는 손으로 적지 않는다. 본 트리가 지은 App 의 `--cook-shaders -shader-plan=<파일>`(ShaderBatchCooker::writeCompilePlan)이
    쿠킹 요청 · 엔진 define(엔진 텍스처 칸 · 빛 종류 마스크 · 렌더 정책) · 스테이지 매크로 · 형식마다의 명령줄 인자와 define(단계 바인딩 한도) · Tint 인자를 JSON 으로 쓰고, 이 명령은 그 계획을
    이 트리의 `Content/` 소스로 돌린다. 컴파일러는 본 트리의 것이다(dxc 는 엔진이 싣는 vcpkg 판, tint 는 `Bin/ThirdParty`, fxc 는 Windows SDK).

    보지 못하는 것: 계획은 본 트리 바이너리 · 콘텐츠의 것이라 이 트리가 C++ 표(엔진 텍스처 칸 · 인자)나 요청(패스 표 · 머티리얼)을 바꿨으면 그 몫은 통합 쿠킹이 본다.
    머티리얼 그래프가 만드는 소스(디스크에 없는 셰이더)와 GL SPIR-V 패치(바이트 고치기라 실패하지 않는다)는 건너뛴다. 리플렉션 · 바인딩 계약 검사는 쿠킹이 한다.

    통과한 변형은 본 트리 `build/Cache/ShaderSyntaxCache/` 에 읽은 파일 목록과 함께 적고, 다음 실행에서 그 파일이 모두 같으면 돌지 않는다(`SHADER_SYNTAX_CACHE_DIR`). 끝 줄에 적중 수를 낸다.

    종료 코드: 컴파일이 진 변형이 있으면 FAILURE.
    """

    name = "shader-syntax-check"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--changed", nargs="?", const=PUSHED_BASE, metavar="기준", help=f"기준(기본 {PUSHED_BASE})과 다른 Content 의 셰이더 소스")
        parser.add_argument("--files", nargs="+", type=Path, default=[], help="지정한 셰이더 파일(헤더는 include 하는 진입점으로)")
        parser.add_argument("--formats", help="쉼표로 가른 형식 폴더 이름(계획의 formats 열쇠). 기본은 계획의 모든 형식")
        parser.add_argument("--variants", choices=("cover", "all"), default="cover", help="cover: 진입점마다 define 마다 한 번은 드는 변형만(기본), all: 모두")
        parser.add_argument("--plan", type=Path, help="앞서 쓴 컴파일 계획(JSON). 없으면 본 트리 App 으로 새로 쓴다")
        parser.add_argument("--jobs", type=int, default=DEFAULT_JOBS, help=f"동시 컴파일 수(기본 {DEFAULT_JOBS})")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help=f"계획을 쓸 App 과 tint 의 프리셋(기본 {DEFAULT_PRESET})")
        parser.add_argument("--report", type=Path, help="결과를 이 파일에 JSON 으로도 쓴다. 중간 산출물도 이 파일의 폴더에 두어, 부르는 쪽이 실행을 끊어도 폴더째 지울 수 있다")
        parser.add_argument("--write-plan", type=Path, help="컴파일하지 않고 본 트리 App 의 컴파일 계획만 이 파일에 쓴다")
        parser.add_argument("--headers", action="store_true", help="헤더 단독 모드: 셰이더 헤더마다 그 헤더 하나만 include 하는 빈 진입점(--changed · --files 가 없으면 Content 의 것 모두)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.write_plan is not None:
            with tempfile.TemporaryDirectory(prefix="sw-shader-syntax-") as work:
                return ExitCode.PASSED if self._read_plan(args, context.main_root, Path(work)) is not None else ExitCode.USAGE_ERROR
        report = CheckReport()
        code = self._compile_changed(context, args, report)
        if args.report is not None and code != ExitCode.USAGE_ERROR:
            report.write(args.report)
        return code

    def _compile_changed(self, context: ScriptContext, args: argparse.Namespace, report: CheckReport) -> int:
        if args.changed is None and not args.files and not args.headers:
            self.parser.error("--changed [기준] 또는 --files 를 준다")
        tree_root, main_root = context.root, context.main_root
        list_changed = [path if path.is_absolute() else tree_root / path for path in args.files]
        if args.changed is not None:
            list_changed += [tree_root / path for path in list_changed_files(tree_root, find_change_base(tree_root, args.changed), pathspec=[CONTENT_FOLDER], diff_filter="ACM")]
        elif args.headers and not args.files:
            list_changed = [tree_root / path for path in list_tracked_files(tree_root, CONTENT_FOLDER)]
        list_changed = [path for path in list_changed if is_shader_source(path.as_posix()) and not (args.headers and path.suffix == ".hlsl")]
        if args.headers:
            marker = require_value(require_table(tree_root / VERIFY_CONFIG_PATH), "_shaderHeaderStandaloneMarker", str, VERIFY_CONFIG_PATH)
            list_skipped = [path for path in list_changed if not is_standalone_header(path, marker)]
            for path in list_skipped:
                output.detail(f"[shader-syntax-check] 건너뜀(첫 줄 표지 `{marker}`): {path.relative_to(tree_root).as_posix()}")
            list_changed = [path for path in list_changed if path not in list_skipped]
        if not list_changed:
            output.add_summary("바뀐 셰이더가 없다")
            return ExitCode.PASSED

        with tempfile.TemporaryDirectory(prefix="sw-shader-syntax-", dir=args.report.parent if args.report is not None else None) as work:
            work_folder = Path(work)
            plan = self._read_plan(args, main_root, work_folder)
            if plan is None:
                return ExitCode.USAGE_ERROR
            list_root = find_include_roots(plan, tree_root)
            if args.headers:
                selected = write_header_probes(plan, list_changed, tree_root, work_folder)
                default_format = [next(name for name, stages in plan[ShaderPlanKey.formats].items() if stages[plan[ShaderPlanKey.pixelStage]][0] == "dxc")]
            else:
                selected, list_unreached = select_variants(read_variants(plan), list_changed, tree_root, list_root)
                report.unreached = list_unreached
                for path in list_unreached:
                    output.detail(f"[shader-syntax-check] 건너뜀(어느 쿠킹 요청도 include 하지 않는다): {path.relative_to(tree_root).as_posix()}")
                if args.variants == "cover":
                    selected = cover_variants(selected)
                default_format = list(plan[ShaderPlanKey.formats])
            list_format = args.formats.split(",") if args.formats else default_format
            unknown = [name for name in list_format if name not in plan[ShaderPlanKey.formats]]
            if unknown:
                output.problem(Problem(f"계획에 없는 형식: {', '.join(unknown)} (있는 것: {', '.join(plan[ShaderPlanKey.formats])})"))
                return ExitCode.USAGE_ERROR
            return self._compile(plan, selected, list_format, tree_root, list_root, main_root, args, work_folder, report)

    def _read_plan(self, args: argparse.Namespace, main_root: Path, work_folder: Path) -> dict | None:
        """--plan 을 읽거나 본 트리 App 으로 새로 쓴다. 못 하면 까닭을 찍고 None."""
        plan_file = args.plan
        if plan_file is None:
            app = get_bin_dir(args.preset, main_root) / executable_name("App")
            if not app.is_file():
                output.problem(Problem(f"{app} 가 없다 — 본 트리를 지은 뒤 돌린다(이 명령은 빌드하지 않는다)"))
                return None
            plan_file = args.write_plan or work_folder / "plan.json"
            result = run_process([app, flag("cook-shaders", "--"), option("shader-plan", plan_file), flag("unattended"), option("log-file", work_folder / "plan.log")], cwd=main_root,
                                 timeout_seconds=PLAN_TIMEOUT_SECONDS)
            if not result.succeeded or not plan_file.is_file():
                reason = f"{PLAN_TIMEOUT_SECONDS} 초 안에 끝나지 않아 끊었다" if result.timed_out else f"App 종료 코드 {result.return_code}"
                # 끝 글은 종료 로그뿐이라 까닭이 묻힌다. 오류 줄을 먼저 찍는다.
                output.problem(Problem("\n".join([f"본 트리 App({app})이 컴파일 계획을 쓰지 못했다({reason}, 코드의 뜻은 Config/Build/ProcessExitCodes.json). 이 명령은 빌드하지 않는다",
                                                  *read_problems(result.stdout)]), fix="본 트리를 짓는 중이거나 App 이 옛 판이면 빌드가 끝난 뒤 다시 돈다"))
                return None
        plan = read_json(plan_file)
        missing = [key for key in (ShaderPlanKey.formatDefines, ShaderPlanKey.pixelStage) if key not in plan]
        if missing:
            output.problem(Problem(f"계획 {plan_file} 에 {', '.join(missing)} 칸이 없다. 이 App 은 옛 판이고 이 명령은 빌드하지 않는다(통합 담당이 본 트리를 지은 뒤 다시 돈다)"))
            return None
        return plan

    def _compile(self, plan: dict, selected: list[ShaderVariant], list_format: list[str], tree_root: Path, list_root: list[Path], main_root: Path,
                 args: argparse.Namespace, work_folder: Path, report: CheckReport) -> int:
        triplet = "x64-windows" if is_windows_host() else "x64-linux"
        map_compiler = {"dxc": get_build_dir("vcpkg_installed", main_root) / triplet / DXC_TOOL_PATH, "fxc": _find_fxc()}
        tint = get_bin_dir(args.preset, main_root) / BIN_THIRD_PARTY_FOLDER / executable_name("tint")
        # 계획에 칸이 없는 스테이지는 그 형식이 굽지 않는다(ShaderTargetFormatTable::Info::hasStage — WebGPU 의 헐 · 도메인 · 지오메트리). 쿠커와 같이 뺀다.
        list_job = [(format_name, variant) for format_name in list_format for variant in selected if format_name in variant.formats]
        for tool in {plan[ShaderPlanKey.formats][format_name][variant.stage][0] for format_name, variant in list_job}:
            if map_compiler[tool] is None or not map_compiler[tool].is_file():
                output.problem(Problem(f"{tool} 실행 파일을 찾지 못했다: {map_compiler[tool]}"))
                return ExitCode.USAGE_ERROR

        cache = ResultCache(main_root / SHADER_SYNTAX_CACHE_DIR, tree_root, main_root)
        cache.set_root(TEMPORARY_FOLDER_PLACEHOLDER, work_folder)
        map_tool_digest = {tool: _make_tool_digest(cache, path) for tool, path in map_compiler.items() if path is not None}
        tint_digest = _make_tool_digest(cache, tint)
        # fxc 변형의 의존 목록은 파이썬 IncludeClosure 가 푼다. 푸는 규칙이 바뀌면 옛 목록(파일을 덜 담았을 수 있다)을 믿지 않게 그 소스 해시를 키에 넣는다.
        closure_digest = cache.digest(inspect.getfile(IncludeClosure)) or "-"
        closure = IncludeClosure()
        warning_policy = require_value(require_table(tree_root / DEV_CONFIG_PATH), DevConfigSection._shaderWarning, dict, DEV_CONFIG_PATH)
        list_allowed_warning = [require_value(entry, ScriptMember.ShaderAllowedWarning._pattern, str, DEV_CONFIG_PATH) for entry in require_value(warning_policy, ScriptMember.ShaderWarningPolicy._listAllowed, list, DEV_CONFIG_PATH)]

        def find_dependencies(tool: str, command: list[str]) -> list[str] | None:
            """통과한 변형이 읽은 셰이더 파일. 의존 목록을 얻지 못하면 None(적지 않는다)."""
            source = command[-1]
            if tool == "fxc":
                set_path = closure.collect_paths(Path(source), _include_search_folders(Path(source), list_root))
                return None if set_path is None else sorted(set_path)
            dumped = run_process([*command[:-3], "-M", source])   # 끝의 `-Fo <산출> <원본>` 대신
            return read_dependency_dump(dumped.stdout) if dumped.return_code == 0 else None

        def compile_job(index: int) -> VariantResult:
            format_name, variant = list_job[index]
            tool = plan[ShaderPlanKey.formats][format_name][variant.stage][0]
            is_wgsl = format_name == plan[ShaderPlanKey.wgslFormat]
            extension = "spv" if is_wgsl else "bin"   # Tint 는 확장자로 입력 형식을 고른다
            output = work_folder / f"{index}.{extension}"
            command = make_compile_command(plan, format_name, variant, tree_root, list_root, map_compiler[tool], output)
            key_command = make_compile_command(plan, format_name, variant, tree_root, list_root, map_compiler[tool], work_folder / f"key.{extension}")
            key = cache.make_key("shader-syntax-check", map_tool_digest[tool], closure_digest if tool == "fxc" else "", f"{tint_digest} {json.dumps(plan[ShaderPlanKey.tint])}" if is_wgsl else "",
                                 json.dumps(list_allowed_warning), *key_command)
            if cache.is_passed(key):
                return VariantResult(is_cached=True)
            with get_machine_slots().hold():   # 다른 작업자의 셰이더 검사 · tidy 와 기계 코어 수를 나눈다
                return compile_variant(index, tool, command, is_wgsl, output, key)

        def compile_variant(index: int, tool: str, command: list[str], is_wgsl: bool, output: Path, key: str) -> VariantResult:
            """캐시에 없는 변형 하나를 컴파일하고, 통과하면 읽은 파일과 함께 적는다."""
            source = Path(command[-1]).resolve()

            def fail_at_source(severity: str, list_problem: list[str]) -> VariantResult:
                """HLSL 자리를 모르는 실패(Tint 는 SPIR-V 를 읽는다). 진입점 셰이더의 첫 줄에 둔다."""
                return VariantResult(list_problem, [ShaderDiagnostic(source, 1, 1, severity, "\n".join(list_problem))])

            result = run_process(command)
            text = result.stdout + result.stderr
            list_diagnostic = read_diagnostics(text, source, list_allowed_warning)
            if result.return_code != 0:
                list_problem = read_problems(text)
                return VariantResult(list_problem, list_diagnostic) if any(item.severity == "error" for item in list_diagnostic) else fail_at_source("error", list_problem)
            list_warning = find_disallowed_warnings(text, list_allowed_warning)
            if list_warning:
                list_problem = [f"경고(목록 {DEV_CONFIG_PATH.as_posix()}:{DevConfigSection._shaderWarning} 밖 — 엔진에서 컴파일 실패): {line}" for line in list_warning[:MAX_ERRORS_PER_VARIANT]]
                return VariantResult(list_problem, list_diagnostic) if list_diagnostic else fail_at_source("warning", list_problem)
            if is_wgsl:
                # WGSL 은 쿠커처럼 SPIR-V 를 Tint 로 옮겨 본다(Dawn 의 WGSL 규칙은 SPIR-V 에 없다).
                translated = run_process([tint, *plan[ShaderPlanKey.tint], "-o", work_folder / f"{index}.wgsl", output])
                if translated.return_code != 0:
                    return fail_at_source("error", ["tint: " + line for line in read_problems(translated.stdout + translated.stderr)])
                list_warning = find_disallowed_warnings(translated.stdout + translated.stderr, list_allowed_warning)
                if list_warning:
                    return fail_at_source("warning", [f"tint 경고(목록 밖): {line}" for line in list_warning[:MAX_ERRORS_PER_VARIANT]])
            list_dependency = find_dependencies(tool, command)
            if list_dependency is not None:
                cache.record_passed(key, list_dependency)
            return VariantResult()

        lower_priority()
        started = time.monotonic()
        output.detail(f"[shader-syntax-check] 변형 {len(selected)}개 × 형식 {len(list_format)}개 = {len(list_job)}개 · 동시 {args.jobs}")
        failed_count = 0
        hit_count = 0
        report.sources = list(dict.fromkeys(_find_source_path(tree_root, variant).resolve() for _, variant in list_job))
        for (format_name, variant), result in zip(list_job, map_in_threads(compile_job, range(len(list_job)), args.jobs)):
            hit_count += result.is_cached
            if not result.problems:
                continue
            failed_count += 1
            variant_label = f"{variant.entry} ({variant.stage}) {' '.join(variant.defines)}".rstrip()
            report.add_failure(_find_source_path(tree_root, variant).resolve(), f"[{format_name}] {variant_label}", result.diagnostics)
            output.detail("\n    ".join([f"  [{format_name}] {variant.source} {variant_label}", *result.problems]))
            if not result.diagnostics:
                output.problem(Problem("\n".join(result.problems), variant.source, code=f"[{format_name}] {variant_label}"))
        for (_, diagnostic), list_label in report.map_variant.items():
            output.problem(Problem(f"{diagnostic.message} — {list_label[0]}{f' 외 변형 {len(list_label) - 1} 개' if len(list_label) > 1 else ''}", diagnostic.path.as_posix(),
                                   diagnostic.line, diagnostic.column, Severity(diagnostic.severity)))
        output.add_summary(f"{len(list_job)}개 가운데 오류 {failed_count}개 · 캐시 적중 {hit_count}/{len(list_job)} ({format_duration(time.monotonic() - started)})")
        return ExitCode.FAILURE if failed_count else ExitCode.PASSED
