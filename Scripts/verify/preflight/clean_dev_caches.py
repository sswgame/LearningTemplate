#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/preflight/clean_dev_caches.py

개발 캐시를 정리한다. 대상은 DDC 쓰기 가능 층의 버킷(`build/DerivedData/DDC/<버킷>`)과 결과 캐시(`build/DerivedData/TidyCache` · `build/DerivedData/ShaderSyntaxCache` · `build/DerivedData/IncludeIndexCache`)다.
정책(폴더마다 정리 나이 · 크기 상한)은 `Config/Dev/DevConfig.json:_cacheEviction` 이고, DDC 층 자리는 엔진이 읽는 `_derivedData._listLayer` 를 같이 읽는다. 칸이 없거나 틀리면 멈춘다.

폴더마다 파일을 쓰기 시각이 오래된 것부터 지운다. 나이를 넘었거나 합계가 상한을 넘는 동안 지우고, 둘 다 아니면 멈춘다. 찾기 히트가 쓰기 시각을 올리므로
(엔진 `DerivedDataCache` 의 touch, `ResultCache` 의 적중) 시각 순이 곧 LRU 이고, 지문이 바뀐 옛 항목이 먼저 지워진다. 다른 프로세스가 연 파일은 지우기가 져서
건너뛴다(다음 정리가 지운다). `DerivedData` 아래 DDC 층 루트에서 버킷이 없던 때의 항목 폴더(키 앞 두 글자, 소문자 16진)는 통째로 지운다. 그 밖의 모르는 폴더와
환경 변수 층(사람이 고른 폴더)의 버킷 밖은 남기고 알리기만 한다. 지워서 빈 폴더도 지운다.
언리얼 Zen 캐시처럼 정리는 엔진 밖 프로세스가 맡는다. 엔진은 쿠킹 시작에서만 정리해서 셰이더 · 임포트만 쓰는 날에는 아무도 지우지 않았다(2026-12-05 DDC 36.9 GB).
preflight 의 build 단계 시작과 사람이 부른 `setup` 이 부른다.

  py -3 -m Scripts clean-dev-caches             # 정리한다
  py -3 -m Scripts clean-dev-caches --dry-run   # 지울 수 · 바이트만 찍는다
"""

from __future__ import annotations

import argparse
import os
import re
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Mapping

from common.script_command import Command, ScriptContext
from common.config_file import ConfigError, require_table, require_value
from common.exit_code import ExitCode
from common.project_constants import DEV_CONFIG_FILE, DIR_DERIVED_DATA
from common.script_read_keys import DevConfigSection, ScriptMember

DEV_CONFIG_PATH = Path(DEV_CONFIG_FILE)
DERIVED_DATA_FOLDER = DIR_DERIVED_DATA   # 엔진 `ProcessRoots::_derivedData`(<본 트리>/build/DerivedData)
SECONDS_PER_DAY = 86400
BYTES_PER_GIGABYTE = 1 << 30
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
    return f"{size / BYTES_PER_GIGABYTE:.2f} GB"


def scan_folder(folder: Path) -> tuple[list[tuple[float, str, int]], list[str]]:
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


def remove_empty_folders(root: Path, set_candidate: set[str], remove_root: bool) -> None:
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
    list_file, list_empty = scan_folder(folder)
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
        remove_empty_folders(folder, set_touched | ({str(folder)} if policy is None else set()), remove_root=policy is None)
    return result


def read_policy(entry: Mapping[str, Any]) -> EvictionPolicy:
    age = require_value(entry, "_unusedFileAgeDays", int, DEV_CONFIG_PATH)
    size = require_value(entry, "_maxSizeGB", int, DEV_CONFIG_PATH)
    if age < 1 or size < 1:
        raise ConfigError(DEV_CONFIG_PATH, f"_cacheEviction 의 `{entry.get('_name')}`: _unusedFileAgeDays · _maxSizeGB 는 1 이상이어야 한다")
    return EvictionPolicy(age, size * BYTES_PER_GIGABYTE)


def read_policy_table(section: Mapping[str, Any], key: str) -> dict[str, EvictionPolicy]:
    map_policy: dict[str, EvictionPolicy] = {}
    for entry in require_value(section, key, list, DEV_CONFIG_PATH):
        name = require_value(entry, "_name", str, DEV_CONFIG_PATH)
        if not name or name in map_policy:
            raise ConfigError(DEV_CONFIG_PATH, f"_cacheEviction.{key}: `_name` 이 비었거나 겹친다({name!r})")
        map_policy[name] = read_policy(entry)
    return map_policy


def list_writable_layer_roots(config: Mapping[str, Any], derived_root: Path, environment: Mapping[str, str]) -> list[tuple[Path, bool]]:
    """`_derivedData._listLayer` 의 쓰기 가능 층 (루트, `DerivedData` 아래 층인가). 환경 변수 층은 변수가 비었으면 없는 층이다(엔진 `DerivedDataCache::open` 과 같다)."""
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


def is_legacy_entry_folder(path: Path) -> bool:
    """버킷이 없던 때 층 루트에 바로 둔 항목 폴더인가 — 엔진 `DerivedDataCache::makePath` 의 키 앞 두 글자(소문자 16진) 모양이다."""
    return LEGACY_ENTRY_FOLDER.fullmatch(path.name) is not None


def evict_caches(config: Mapping[str, Any], derived_root: Path, now: float, dry_run: bool, environment: Mapping[str, str]) -> EvictionResult:
    section = require_value(config, "_cacheEviction", dict, DEV_CONFIG_PATH)
    map_bucket = read_policy_table(section, "_listDerivedDataBucket")
    map_folder = read_policy_table(section, "_listCacheFolder")
    total = EvictionResult()
    for layer_root, is_local_layer in list_writable_layer_roots(config, derived_root, environment):
        # 통째로 지우는 것은 이 도구가 아는 옛 배치(`DerivedData` 아래 층의 키 앞 두 글자 폴더)뿐이다. 환경 변수 층은 사람이 고른 폴더라 다른 것이 들 수 있다 — 버킷만 정리한다.
        list_foreign = sorted(path for path in layer_root.iterdir() if path.is_dir() and path.name not in map_bucket) if layer_root.is_dir() else []
        for foreign in list_foreign:
            if is_local_layer and is_legacy_entry_folder(foreign):
                total.add(f"{layer_root.name}/{foreign.name}(버킷 아님)", evict_folder(foreign, REMOVE_ALL, now, dry_run))
            else:
                total.kept_foreign.append(str(foreign))
        for name, policy in map_bucket.items():
            total.add(f"{layer_root.name}/{name}", evict_folder(layer_root / name, policy, now, dry_run))
    for name, policy in map_folder.items():
        total.add(name, evict_folder(derived_root / name, policy, now, dry_run))
    return total


class CacheEvictCommand(Command):
    name = "clean-dev-caches"
    help = "개발 캐시(DDC 버킷 · TidyCache · ShaderSyntaxCache · IncludeIndexCache)를 DevConfig._cacheEviction 의 나이 · 상한으로 정리한다(LRU, 연 파일은 건너뜀) — --dry-run 은 셈만"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--dry-run", action="store_true", help="지우지 않고 지울 수 · 바이트만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        config = require_table(context.root / DEV_CONFIG_PATH)
        result = evict_caches(config, context.main_root / DERIVED_DATA_FOLDER, time.time(), args.dry_run, os.environ)
        verb = "지울 것" if args.dry_run else "지웠다"
        detail = f" ({' · '.join(result.list_removed)})" if result.list_removed else ""
        skipped = f" · 연 파일 건너뜀 {result.skipped_files}" if result.skipped_files else ""
        print(f"[clean-dev-caches] {verb} {result.removed_files} 파일 · {format_size(result.removed_bytes)}{skipped} · 남은 {format_size(result.kept_bytes)}{detail}", flush=True)
        for folder in result.kept_foreign:
            print(f"[clean-dev-caches] 남김: DDC 층 루트의 모르는 폴더 {folder} — 버킷도 옛 항목 폴더도 아니라 지우지 않는다", flush=True)
        return ExitCode.PASSED
