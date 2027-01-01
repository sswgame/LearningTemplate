"""
Scripts/environment_setup/workspace_care.py

작업 폴더를 돌보는 명령 — clangd 컴파일 DB 만들기(`clangd-db`), 개발 캐시 정리(`clean-dev-caches`), 남은 git 잠금 찾기(`find-git-locks`).
"""

from __future__ import annotations

import argparse
import json
import os
import re
import time
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Mapping

from common.command_output import output
from common.config_file import ConfigError, require_table, require_value
from common.host_platform import is_windows_host
from common.include_graph import SOURCE_EXTENSIONS, expand_unity_entries, iterate_files, read_database, read_other_platform_folders
from common.key_tables import DevConfigSection, ScriptMember
from common.project_constants import DEBUG_PRESET, DEV_CONFIG_FILE, DIR_CACHE
from common.project_paths import SOURCE_FOLDER
from common.run_process import ExitCode
from common.script_command import Command, CommandError, ScriptContext
from generators.generator_output import write_generated_file


# ------------------------------------------------------------------------------
# clangd 가 읽는 컴파일 DB(`ClangdDbCommand`)
# ------------------------------------------------------------------------------
def _write_database(tree_root: Path, list_entry: list[dict]) -> Path:
    """같으면 쓰지 않는다 — clangd 는 DB 가 바뀔 때마다 다시 읽는다."""
    path = tree_root / "build" / "compile_commands.json"
    write_generated_file(path, json.dumps(list_entry, indent=2, ensure_ascii=False) + "\n", tag="clangd-db", newline="\n", quiet=True)
    return path


def find_missing_sources(main_root: Path, list_entry: list[dict]) -> list[str]:
    """`Source/` 의 .cpp 가운데 @p list_entry 에 항목이 없는 것(`Source/…` 꼴). 이 호스트가 짓지 않는 다른 플랫폼 폴더는 뺀다."""
    other_platform_folders = read_other_platform_folders(main_root)
    set_file = {entry["file"].replace("\\", "/").lower() for entry in list_entry}
    list_missing = []
    for found in iterate_files(main_root / SOURCE_FOLDER, SOURCE_EXTENSIONS):
        relative = Path(found.path).relative_to(main_root)
        if other_platform_folders.isdisjoint(relative.parent.parts) and (main_root / relative).as_posix().lower() not in set_file:
            list_missing.append(relative.as_posix())
    return sorted(list_missing)


class ClangdDbCommand(Command):
    """
    clangd 가 읽는 컴파일 DB(`build/compile_commands.json`, `.clangd` 의 `CompilationDatabase: build`)를 만든다.

      py -3 -m Scripts clangd-db                       # 본 트리 build/Ninja-Debug 의 DB
      py -3 -m Scripts clangd-db --preset Ninja-Release

    본 트리 `build/<프리셋>/compile_commands.json` 을 읽어 유니티 묶음 항목을 원본 .cpp 하나씩의 항목으로 펼쳐 쓴다(`expand_unity_entries`).
    유니티 구성의 DB 에는 묶음 TU 만 있어, clangd 가 항목이 없는 .cpp 에 이웃 파일의 명령을 빌려 쓰고 폴더 가드 -I 가 다른 폴더 것으로 붙었다.
    원본이 DB 에 없는 헤더는 clangd 가 같은 이름의 .cpp 에서 명령을 고른다.

    VS Code 는 CMake Tools 의 `cmake.postConfigureTask` 가 구성이 끝날 때마다 고른 프리셋으로 부른다(.vscode/settings.json · tasks.json).
    명령줄 구성은 Ninja-Debug 의 전체 빌드가 DB 가 바뀐 때만 부른다(cmake/Modules/Build/ClangdDatabase.cmake).
    CMake Tools 의 `cmake.copyCompileCommands` 는 묶음 DB 를 그대로 복사해 쓰지 않는다.
    """

    name = "clangd-db"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--preset", default=DEBUG_PRESET, help=f"읽을 구성 프리셋(기본 {DEBUG_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        # 고른 프리셋이 없으면 VS Code 가 `${command:cmake.activeConfigurePresetName}` 을 빈 글로 넘긴다. 그대로 두면 build/compile_commands.json(이 명령의 출력)을 다시 읽는다.
        if not args.preset.strip():
            raise CommandError("--preset 이 비었다 — CMake Tools 에서 구성 프리셋을 고른 뒤 다시 구성한다")
        main_root = context.main_root
        try:
            list_entry = read_database(main_root, args.preset)
            list_expanded = expand_unity_entries(list_entry)
        except RuntimeError as error:
            raise CommandError(str(error)) from error
        path = _write_database(main_root, list_expanded)
        list_missing = find_missing_sources(main_root, list_expanded)
        count_by_folder = Counter(Path(missing).parts[1] for missing in list_missing)
        output.add_summary(f"{args.preset}: 항목 {len(list_entry)} → {len(list_expanded)} → {path}")
        output.detail(f"[clangd-db] Source .cpp 가운데 DB 에 없는 것 {len(list_missing)} 개(다른 플랫폼 폴더 뺌)"
              + "".join(f" · {folder} {count}" for folder, count in sorted(count_by_folder.items())))
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 개발 캐시를 정리한다(`CacheEvictCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


DEV_CONFIG_PATH = Path(DEV_CONFIG_FILE)
CACHE_ROOT_FOLDER = DIR_CACHE   # 엔진 `ProcessRoots::_cache`(<본 트리>/build/Cache)
SECONDS_PER_DAY = 86400
BYTES_PER_GIGABYTE = 1 << 30
BYTES_PER_MEGABYTE = 1 << 20
REMOVE_ALL = None   # 버킷이 아닌 폴더 — 나이 · 상한 없이 모두 지운다
LEGACY_ENTRY_FOLDER = re.compile(r"[0-9a-f]{2}")   # 키(16 자리 소문자 16진)의 앞 두 글자 폴더


@dataclass(frozen=True)
class EvictionPolicy:
    unused_file_age_days: int
    max_size_bytes: int


@dataclass
class EvictionResult:
    removed_files: int = 0
    removed_bytes: int = 0
    kept_bytes: int = 0
    skipped_files: int = 0   # 다른 프로세스가 열어 지우지 못했다
    list_removed: list[str] = field(default_factory=list)   # 지운 것이 있는 폴더(이름 · 수 · 바이트)
    kept_foreign: list[str] = field(default_factory=list)   # 층 루트에 있지만 모양을 몰라 남긴 폴더(알리기만 한다)

    def add(self, name: str, other: EvictionResult) -> None:
        self.removed_files += other.removed_files
        self.removed_bytes += other.removed_bytes
        self.kept_bytes += other.kept_bytes
        self.skipped_files += other.skipped_files
        if other.removed_files:
            self.list_removed.append(f"{name} {other.removed_files} · {format_size(other.removed_bytes)}")


def format_size(size: int) -> str:
    return f"{size / BYTES_PER_GIGABYTE:.2f} GB" if size >= BYTES_PER_GIGABYTE else f"{size / BYTES_PER_MEGABYTE:,.1f} MB"


def _scan_folder(folder: Path) -> tuple[list[tuple[float, str, int]], list[str]]:
    """(파일 (쓰기 시각, 경로, 크기) 목록, 빈 하위 폴더 목록). 훑는 사이 사라진 것은 뺀다."""
    list_file: list[tuple[float, str, int]] = []
    list_empty: list[str] = []
    stack = [str(folder)]
    while stack:
        current = stack.pop()
        try:
            with os.scandir(current) as entries:
                count = 0
                for entry in entries:
                    count += 1
                    if entry.is_dir(follow_symlinks=False):
                        stack.append(entry.path)
                    elif entry.is_file(follow_symlinks=False):
                        info = entry.stat(follow_symlinks=False)
                        list_file.append((info.st_mtime, entry.path, info.st_size))
        except FileNotFoundError:
            continue
        if count == 0 and current != str(folder):
            list_empty.append(current)
    return list_file, list_empty


def _remove_empty_folders(root: Path, set_candidate: set[str], remove_root: bool) -> None:
    """후보(@p root 아래 경로 글)와 그 부모를 깊은 것부터 지운다. 비지 않았으면(OSError) 둔다. @p root 는 @p remove_root 일 때만 지운다."""
    shortest = len(str(root)) + (0 if remove_root else 1)   # 후보는 모두 str(root) 로 시작한다 — 길이로 root 위를 가른다
    pending = set(set_candidate)
    while pending:
        folder = max(pending, key=len)
        pending.discard(folder)
        if len(folder) < shortest:
            continue
        try:
            os.rmdir(folder)
        except OSError:
            continue
        pending.add(str(Path(folder).parent))


def evict_folder(folder: Path, policy: EvictionPolicy | None, now: float, dry_run: bool) -> EvictionResult:
    """@p folder 를 @p policy 로 정리한다. @p policy 가 `REMOVE_ALL` 이면 폴더째 지운다."""
    result = EvictionResult()
    if not folder.is_dir():
        return result
    list_file, list_empty = _scan_folder(folder)
    list_file.sort()   # 같은 시각은 경로 순이라 실행마다 같은 항목을 지운다
    total = sum(size for _, _, size in list_file)
    cutoff = now if policy is None else now - policy.unused_file_age_days * SECONDS_PER_DAY
    limit = 0 if policy is None else policy.max_size_bytes
    set_touched = set(list_empty)
    for modified, path, size in list_file:
        if policy is not None and modified >= cutoff and total <= limit:
            break
        if not dry_run:
            try:
                os.remove(path)
            except FileNotFoundError:
                total -= size   # 다른 실행이 먼저 지웠다
                continue
            except PermissionError:
                result.skipped_files += 1   # 다른 프로세스가 열었다
                continue
            set_touched.add(str(Path(path).parent))
        total -= size
        result.removed_files += 1
        result.removed_bytes += size
    result.kept_bytes = total
    if not dry_run:
        _remove_empty_folders(folder, set_touched | ({str(folder)} if policy is None else set()), remove_root=policy is None)
    return result


def _read_policy(entry: Mapping[str, Any]) -> EvictionPolicy:
    age = require_value(entry, "_unusedFileAgeDays", int, DEV_CONFIG_PATH)
    size = require_value(entry, "_maxSizeGB", int, DEV_CONFIG_PATH)
    if age < 1 or size < 1:
        raise ConfigError(DEV_CONFIG_PATH, f"_cacheEviction 의 `{entry.get('_name')}`: _unusedFileAgeDays · _maxSizeGB 는 1 이상이어야 한다")
    return EvictionPolicy(age, size * BYTES_PER_GIGABYTE)


def _read_policy_table(section: Mapping[str, Any], key: str) -> dict[str, EvictionPolicy]:
    map_policy: dict[str, EvictionPolicy] = {}
    for entry in require_value(section, key, list, DEV_CONFIG_PATH):
        name = require_value(entry, "_name", str, DEV_CONFIG_PATH)
        if not name or name in map_policy:
            raise ConfigError(DEV_CONFIG_PATH, f"_cacheEviction.{key}: `_name` 이 비었거나 겹친다({name!r})")
        map_policy[name] = _read_policy(entry)
    return map_policy


def _list_writable_layer_roots(config: Mapping[str, Any], derived_root: Path, environment: Mapping[str, str]) -> list[tuple[Path, bool]]:
    """`_derivedData._listLayer` 의 쓰기 가능 층 (루트, `Cache` 아래 층인가). 환경 변수 층은 변수가 비었으면 없는 층이다(엔진 `DerivedDataCache::open` 과 같다)."""
    layer_field = ScriptMember.DerivedDataLayerSettings
    list_root: list[tuple[Path, bool]] = []
    for entry in require_value(require_value(config, DevConfigSection._derivedData, dict, DEV_CONFIG_PATH), ScriptMember.DerivedDataSettings._listLayer, list, DEV_CONFIG_PATH):
        if require_value(entry, layer_field._access, str, DEV_CONFIG_PATH) != "ReadWrite":
            continue
        root = require_value(entry, layer_field._root, str, DEV_CONFIG_PATH)
        environment_root = environment.get(require_value(entry, layer_field._rootEnvironment, str, DEV_CONFIG_PATH), "") if not root else ""
        if root or environment_root:
            list_root.append((derived_root / root, True) if root else (Path(environment_root), False))
    return list_root


def _is_legacy_entry_folder(path: Path) -> bool:
    """버킷이 없던 때 층 루트에 바로 둔 항목 폴더인가 — 엔진 `DerivedDataCache::makePath` 의 키 앞 두 글자(소문자 16진) 모양이다."""
    return LEGACY_ENTRY_FOLDER.fullmatch(path.name) is not None


def evict_caches(config: Mapping[str, Any], derived_root: Path, now: float, dry_run: bool, environment: Mapping[str, str]) -> EvictionResult:
    section = require_value(config, "_cacheEviction", dict, DEV_CONFIG_PATH)
    map_bucket = _read_policy_table(section, "_listDerivedDataBucket")
    map_folder = _read_policy_table(section, "_listCacheFolder")
    total = EvictionResult()
    for layer_root, is_local_layer in _list_writable_layer_roots(config, derived_root, environment):
        # 통째로 지우는 것은 이 도구가 아는 옛 배치(`Cache` 아래 층의 키 앞 두 글자 폴더)뿐이다. 환경 변수 층은 사람이 고른 폴더라 다른 것이 들 수 있다 — 버킷만 정리한다.
        list_foreign = sorted(path for path in layer_root.iterdir() if path.is_dir() and path.name not in map_bucket) if layer_root.is_dir() else []
        for foreign in list_foreign:
            if is_local_layer and _is_legacy_entry_folder(foreign):
                total.add(f"{layer_root.name}/{foreign.name}(버킷 아님)", evict_folder(foreign, REMOVE_ALL, now, dry_run))
            else:
                total.kept_foreign.append(str(foreign))
        for name, policy in map_bucket.items():
            total.add(f"{layer_root.name}/{name}", evict_folder(layer_root / name, policy, now, dry_run))
    for name, policy in map_folder.items():
        total.add(name, evict_folder(derived_root / name, policy, now, dry_run))
    return total


class CacheEvictCommand(Command):
    """
    개발 캐시를 정리한다. 대상은 DDC 쓰기 가능 층의 버킷(`build/Cache/DDC/<버킷>`)과 결과 캐시(`build/Cache/TidyCache` · `build/Cache/ShaderSyntaxCache` · `build/Cache/IncludeIndexCache`)다.
    정책(폴더마다 정리 나이 · 크기 상한)은 `Config/Dev/DevConfig.json:_cacheEviction` 이고, DDC 층 자리는 엔진이 읽는 `_derivedData._listLayer` 를 같이 읽는다. 칸이 없거나 틀리면 멈춘다.

    폴더마다 파일을 쓰기 시각이 오래된 것부터 지운다. 나이를 넘었거나 합계가 상한을 넘는 동안 지우고, 둘 다 아니면 멈춘다. 찾기 히트가 쓰기 시각을 올리므로
    (엔진 `DerivedDataCache` 의 touch, `ResultCache` 의 적중) 시각 순이 곧 LRU 이고, 지문이 바뀐 옛 항목이 먼저 지워진다. 다른 프로세스가 연 파일은 지우기가 져서
    건너뛴다(다음 정리가 지운다). `Cache` 아래 DDC 층 루트에서 버킷이 없던 때의 항목 폴더(키 앞 두 글자, 소문자 16진)는 통째로 지운다. 그 밖의 모르는 폴더와
    환경 변수 층(사람이 고른 폴더)의 버킷 밖은 남기고 알리기만 한다. 지워서 빈 폴더도 지운다.
    언리얼 Zen 캐시처럼 정리는 엔진 밖 프로세스가 맡는다. 엔진은 쿠킹 시작에서만 정리해서 셰이더 · 임포트만 쓰는 날에는 아무도 지우지 않았다(2026-12-05 DDC 36.9 GB).
    preflight 의 build 단계 시작과 사람이 부른 `setup` 이 부른다.

      py -3 -m Scripts clean-dev-caches             # 정리한다
      py -3 -m Scripts clean-dev-caches --dry-run   # 지울 수 · 바이트만 찍는다
    """

    name = "clean-dev-caches"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--dry-run", action="store_true", help="지우지 않고 지울 수 · 바이트만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        config = require_table(context.root / DEV_CONFIG_PATH)
        result = evict_caches(config, context.main_root / CACHE_ROOT_FOLDER, time.time(), args.dry_run, os.environ)
        verb = "지울 것" if args.dry_run else "지웠다"
        detail = f" ({' · '.join(result.list_removed)})" if result.list_removed else ""
        skipped = f" · 연 파일 건너뜀 {result.skipped_files}" if result.skipped_files else ""
        output.add_summary(f"{verb} {result.removed_files} 파일 · {format_size(result.removed_bytes)}{skipped} · 남은 {format_size(result.kept_bytes)}{detail}")
        for folder in result.kept_foreign:
            output.detail(f"[clean-dev-caches] 남김: DDC 층 루트의 모르는 폴더 {folder} — 버킷도 옛 항목 폴더도 아니라 지우지 않는다")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 강제로 끝난 git 이 남긴 잠금 파일(`GitLocksCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


MIN_AGE_SECONDS = 10.0


def list_lock_files(git_directory: Path) -> list[Path]:
    """공통 git 폴더와 워크트리 폴더 바로 아래의 `*.lock`(index · HEAD · config · packed-refs)."""
    return sorted([*git_directory.glob("*.lock"), *git_directory.glob("worktrees/*/*.lock")])


def _is_open_in_any_process(path: Path) -> bool:
    """어느 프로세스든 이 파일을 열고 있는지. 알 수 없는 플랫폼은 열려 있는 것으로 본다(지우지 않는다)."""
    if is_windows_host():
        import ctypes
        from ctypes import wintypes

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.CreateFileW.restype = wintypes.HANDLE
        kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
        kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
        generic_read, open_existing, invalid_handle = 0x80000000, 3, wintypes.HANDLE(-1).value
        handle = kernel32.CreateFileW(str(path), generic_read, 0, None, open_existing, 0, None)   # 아무것도 나누지 않고 연다 — 다른 핸들이 있으면 진다
        if handle == invalid_handle:
            return True
        kernel32.CloseHandle(handle)
        return False
    process_root = Path("/proc")
    if not process_root.is_dir():
        return True
    target = str(path.resolve())
    for link in process_root.glob("[0-9]*/fd/*"):
        try:
            if os.readlink(link) == target:
                return True
        except OSError:
            continue   # 남의 프로세스 · 막 끝난 프로세스
    return False


def describe_lock(path: Path, now: float) -> tuple[bool, str]:
    """(찌꺼기인가, 까닭)."""
    info = path.stat()
    age = now - info.st_mtime
    if info.st_size != 0:
        return False, f"{info.st_size} 바이트 — 쓰던 git 이 남긴 것이다. 도는 git 이 없으면 손으로 지운다"
    if age < MIN_AGE_SECONDS:
        return False, f"만든 지 {age:.0f} 초 — 도는 git 일 수 있다"
    if _is_open_in_any_process(path):
        return False, "git 이 열고 있다(도는 중)"
    return True, f"0 바이트 · 연 프로세스 없음 · {age:.0f} 초 — 강제로 끝난 git 의 찌꺼기"


class GitLocksCommand(Command):
    """
    강제로 끝난 git 이 남긴 잠금 파일(`index.lock` 등)을 찾아 알린다. `--remove` 는 확실히 찌꺼기인 것만 지운다.

    왜 남는가. git 은 `index.lock` 을 빈 파일로 만들어 열어 둔 채 작업 트리를 훑고, 다 훑은 뒤에 쓴다. 그 사이 강제로 끝나면(도구 시한 · TaskStop · 훅 중단 — Windows 의
    TerminateProcess 는 정리를 부르지 않는다) 0 바이트 파일이 남아 다음 커밋 · 병합이 `Unable to create index.lock` 으로 멈춘다. 읽기만 하는 `git status` · `git diff` 도
    색인을 새로 쓰려고 같은 잠금을 잡는다(git 2.x, 잠금이 선 순간 끝내면 6 번 중 6 번 남았다). 그래서 Scripts 가 띄우는 git 은 `GIT_OPTIONAL_LOCKS=0` 으로 그 잠금을 잡지 않고
    (`common/__init__.py`), 쓰는 git(add · commit · merge)이 남긴 것은 이 명령이 찾는다.

    찌꺼기 판정. 빈 파일이고, 어느 프로세스도 열고 있지 않고, 만든 지 `MIN_AGE_SECONDS` 가 지났다. 살아 있는 git 은 빈 잠금을 늘 열고 있으므로 열린 빈 파일은 지우지 않는다.
    내용이 든 잠금(`git commit -a` 의 훅 구간처럼 닫아 두는 때가 있다)은 알리기만 한다.

      py -3 -m Scripts find-git-locks              # 찾아 알린다(남은 것이 있으면 1)
      py -3 -m Scripts find-git-locks --remove     # 찌꺼기를 지운다(지우지 않은 것이 남으면 1)
    """

    name = "find-git-locks"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--remove", action="store_true", help="찌꺼기(빈 파일 · 연 프로세스 없음)를 지운다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        left = 0
        for path in list_lock_files(context.main_root / ".git"):
            try:
                is_leftover, reason = describe_lock(path, time.time())
                if is_leftover and args.remove:
                    path.unlink()
            except FileNotFoundError:
                continue   # 그 사이 git 이 끝냈다
            removed = is_leftover and args.remove
            left += 0 if removed else 1
            output.step(f"{'지웠다' if removed else '남아 있다'}: {path} — {reason}{'' if removed or not is_leftover else ' (--remove 로 지운다)'}")
        return ExitCode.FAILURE if left else ExitCode.PASSED
