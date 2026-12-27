#!/usr/bin/env python3
"""
Scripts/lint/tidy.py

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

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import tempfile
import time
from collections import Counter
from pathlib import Path

from common.script_command import Command, ScriptContext
from common.include_graph import (FORCED_INCLUDE_PATTERN, HEADER_EXTENSIONS, INCLUDE_INDEX_FOLDER_NAME, SOURCE_EXTENSIONS, IncludeClosure, IncludeIndex,
                                  added_files, changed_files, expand_pch_headers, lower_priority, read_database, read_other_platform_folders,
                                  require_current_build, rewrite_command, split_unity_entry, unquote_argument, validate_skipped)
from common.run_process import ExitCode, map_in_threads, run_process
from common.project_constants import DIR_CACHE, KEY_LLVM_TOOLS_SUBDIR, PUSHED_BASE, RELEASE_PRESET
from common.file_store import ResultCache, file_sha256, to_cache_key
from common.tool_download import load_search_paths
from common.config_file import require_table, require_value
from common.verify_config import OUT_OF_MEMORY_PATTERN, VERIFY_CONFIG_PATH, MemoryAdmission
from environment_setup.tool_install import clang_tidy_file_name

#: 묶음 검증이 늘 짓는 구성. DB 의 유니티 묶음 항목은 `split_unity_entry` 가 원본 TU 로 펼친다.
DEFAULT_PRESET = RELEASE_PRESET
#: `경로:줄:열: warning|error: 메시지 [검사,별칭]`
DIAGNOSTIC_PATTERN = re.compile(r"^(?P<path>.+?):(?P<line>\d+):(?P<column>\d+): (?P<level>warning|error): (?P<message>.*?) \[(?P<check>[^\]]+)\]$")
#: 명령의 포함 폴더(-I · /I) — 붙여 쓴 꼴(`-ID:\…`)이다. 강제 포함은 `FORCED_INCLUDE_PATTERN`. /imsvc 시스템 폴더는 vcpkg 설치 상태 해시로 대신한다.
INCLUDE_DIR_PATTERN = re.compile(r'(?:^|\s)[-/](?:external:)?I("[^"]+"|\S+)')
#: 결과 캐시 — 본 트리 기준(`common.file_store`).
CACHE_DIR = Path(DIR_CACHE) / "TidyCache"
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
    source_root = (main_root / "Source").as_posix().lower() + "/"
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
            "command": expand_pch_headers(rewrite_command(entry["command"], main_root, tree_root)),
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
            list_entry, list_skipped = select_entries(list_entry, list_file, tree_root / "Source", main_root / CACHE_DIR / INCLUDE_INDEX_FOLDER_NAME)
            for path in list_skipped:
                print(f"[tidy] 건너뜀(컴파일 DB 에 TU 가 없다): {path}")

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
            print(f"[tidy] TU {len(list_entry)} > {unit_limit}: clang-analyzer 를 빼고 돈다 — 전체 검사는 `py -3 -m Scripts tidy`", flush=True)
        started = time.monotonic()
        cache = ResultCache(main_root / CACHE_DIR, tree_root, main_root)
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
        print(f"[tidy] 캐시 적중 {len(list_result)}/{len(list_entry)} TU ({time.monotonic() - started:.0f} 초)", flush=True)
        with tempfile.TemporaryDirectory(prefix="sw-tidy-") as database_dir:
            (Path(database_dir) / "compile_commands.json").write_text(json.dumps([entry for entry, _ in list_run]), encoding="utf-8")
            admission = MemoryAdmission("tidy", (os.cpu_count() or 2) - 2, tree_root)
            print(f"[tidy] 동시 상한 {admission.cpu_limit}(남은 커밋 메모리로 TU 마다 다시 잰다)", flush=True)
            list_done = map_in_threads(lambda run: admission.run(_run_one, clang_tidy, Path(database_dir), run[0]["file"], [*list_check, *list_extra]), list_run, admission.cpu_limit)
            for index, ((_, key), result) in enumerate(zip(list_run, list_done), 1):
                if key and result[1] == 0:   # 진 TU 는 적지 않는다 — 고친 뒤 다시 돌아야 한다
                    cache.write(key, result[2])
                list_result.append(result)
                if index % 100 == 0:
                    print(f"[tidy] {index}/{len(list_run)} TU (동시 최대 {admission.peak})", flush=True)
            if list_run:
                print(f"[tidy] 돈 TU {len(list_run)} · 동시 최대 {admission.peak}", flush=True)

        diagnostics: dict[tuple[str, int, int, str], dict] = {}
        error_count = 0
        out_of_memory_count = 0
        for file_path, return_code, output in list_result:
            for line in output.splitlines():
                match = DIAGNOSTIC_PATTERN.match(line.strip())
                # 시스템 헤더(MSVC STL 등)에 찍힌 것은 우리 코드의 매크로 · 템플릿이 끌고 들어간 것이라 그 자리를 고칠 수 없다 — 이 트리 밖은 세지 않는다.
                if match and Path(match["path"]).resolve().is_relative_to(tree_root.resolve()):
                    key = (str(Path(match["path"]).resolve()).lower(), int(match["line"]), int(match["column"]), match["check"])
                    if key not in diagnostics:
                        diagnostics[key] = {"path": str(Path(match["path"]).resolve()), "line": int(match["line"]),
                                            "column": int(match["column"]), "level": match["level"],
                                            "check": match["check"].split(",")[0], "message": match["message"]}
            if return_code != 0:
                error_count += 1
                out_of_memory_count += bool(OUT_OF_MEMORY_PATTERN.search(output))
                if not any(DIAGNOSTIC_PATTERN.match(line.strip()) for line in output.splitlines()):
                    print(f"[tidy] {file_path}: clang-tidy {return_code}\n{output.strip()[:2000]}")

        list_diagnostic = sorted(diagnostics.values(), key=lambda d: (d["check"], d["path"], d["line"]))
        if args.out:
            args.out.write_text(json.dumps(list_diagnostic, ensure_ascii=False, indent=1), encoding="utf-8")
        counts = Counter(d["check"] for d in list_diagnostic)
        errors = Counter(d["check"] for d in list_diagnostic if d["level"] == "error")
        for check, count in counts.most_common():
            print(f"{count:6d}  {check}{'  (오류 ' + str(errors[check]) + ')' if errors[check] else ''}")
        out_of_memory = f"(메모리 부족 {out_of_memory_count} - 겹친 일 탓일 수 있다, --files 로 다시 돌려 가른다)" if out_of_memory_count else ""
        print(f"[tidy] TU {len(list_entry)}, 진단 {len(list_diagnostic)}(오류 {sum(errors.values())}), 실패한 TU {error_count}{out_of_memory}, "
              f"{time.monotonic() - started:.0f} 초")
        for line in list_skip_line:
            print(line)
        return ExitCode.FAILURE if error_count or skip_failed else ExitCode.PASSED
