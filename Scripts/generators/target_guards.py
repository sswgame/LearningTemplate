#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/generators/target_guards.py

타깃 경계 가드를 만든다. `Source/` 가 모든 타깃의 include 루트라 Core 가 `Engine/...` 을, 키트가 매니페스트에 적지 않은 키트를 include 해도 헤더만 쓰면
컴파일 · 링크가 된다. 표(`Config/Rules/Layers/TargetLayers.toml`)의 가드마다, 그리고 모듈(키트 · 에디터 확장 · 게임)마다 보면 안 되는 헤더와 같은 경로의 `#error`
파일을 두고, CMake(`sw_apply_target_layer_guard`)가 그 폴더들을 타깃의 include 자리 맨 앞에 둔다.
위반하면(헤더를 거쳐 닿는 전이 include 도) 컴파일이 멈춘다. `module_layer_guards.py` · `editor_layer_guards.py` 와 같은 틀이고, 그쪽은 폴더 층을, 이쪽은 타깃 경계를 본다.

가드 파일은 가드마다 쓰지 않고 막는 단위(unit)마다 한 벌만 쓴다(`<빌드>/guards/<단위>/`). 가드는 단위 목록이고(`SW_TARGET_LAYER_GUARD_UNITS_<가드>`), 막는 헤더는 그 단위들의 합이다.
가드마다 복사하면 서로 다른 헤더 2,841 개가 파일 8 만 3 천여 개가 되어 처음 configure 의 생성기가 30 초 가까이 걸렸다. 단위는 둘이다.
- 표 줄 단위: `[guard]` 접두어 · `[guardFolder]` 이름 하나(그 가드의 `[allow]` 로 연 헤더를 뺀 것). 가드 둘 이상이 같은 줄을 쓰면 `path/<접두어>` · `folder/<이름>` 하나를 나눠 쓰고,
  한 가드만 쓰는 줄은 모아 그 가드 이름의 폴더 하나(`serverbuild` · `clientbuild` 류)가 된다.
- 모듈 단위: 모듈별 가드(`module/<이름>`, 매니페스트 전이 폐쇄 밖 모듈의 헤더)는 모듈 폴더를 `MODULE_BUCKET_COUNT` 묶음으로 나눠 묶음마다 "그 가드가 보는 모듈을 뺀 나머지" 를 쓴다
  (`module/<묶음>`, 보는 모듈이 묶음 안에 있으면 `module/<묶음>-<해시>`). 모듈 폴더마다 단위를 두면 include 자리가 타깃마다 120 개까지 늘어 헤더 찾기가 느려진다.

`[guardFolder]` 는 경로 접두어 대신 폴더 이름으로 막는다 — 서버 구성이 짓지 않는 `Client/`, 클라이언트 구성이 짓지 않는 `Server/` 가 모듈 · 게임마다 있어서다.
`serverbuild` 가 막는 엔진 폴더는 층 표에 적지 않는다. 서버가 짓지 않는 엔진 폴더(`Config/Rules/Build/TargetFolders.json` 의 `_serverExcludedEngineFolders`, CMake 도 같은 칸을 읽는다)를 `read_guard_rules` 가 더한다.

`[devAllow]` 는 가드가 막는 접두어를 그 타깃의 개발 전용 `Dev/` · `Tests/` 소스에만 연다 — 진짜 헤더를 잇는 파일을 `<빌드>/guards/devallow/<가드>/` 에 놓고 CMake(`sw_allow_dev_headers`)가 그 소스의
include 자리 맨 앞에 둔다. 런타임 타깃(Engine · GameFramework · 키트)은 여는 것이 없다 — 트리에 `Dev/` 가 없고 개발 칸(`Dev`) 전체를 막는다.

파일 수가 많아 CMake 대신 여기서 쓴다. 단위마다 목록 스탬프가 같으면 파일을 건드리지 않아 configure 가 스탬프만 읽는다.

"""

from __future__ import annotations

import functools
import hashlib
import shutil
from collections.abc import Sequence
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from common.compile_database import QUOTED_INCLUDE
from common.config_file import require_config, require_table, require_value
from common.project_paths import list_files_under
from common.host_platform import is_windows_host
from common.module_manifest import ModuleManifest, read_module_manifests, collect_dependency_closure
from common.project_paths import get_project_root
from common.project_constants import CPP_HEADER_SUFFIXES
from generators.generator_output import CodeGenerator, GeneratorError, require_build_output_dir, write_generated_file

TAG = "TargetLayers"
RULE_FILE = Path(__file__).resolve().parents[2] / "Config" / "Rules" / "Layers" / "TargetLayers.toml"
TARGET_FOLDER_FILE = Path(__file__).resolve().parents[2] / "Config" / "Rules" / "Build" / "TargetFolders.json"
SOURCE_PREFIX = "Source/"
MODULE_KINDS = {"Kit", "EditorExtension", "Game", "DevFeature"}   # 모듈별 가드를 받는 종류
GUARD_FOLDER_NAME = "guards"   # 빌드 루트 바로 밑 — 가드 파일 경로가 키트 헤더의 깊은 경로를 그대로 이어 받아 워크트리에서 260 자를 넘었다
WRITE_THREADS = 16   # 가드 파일 쓰기를 겹치는 수(6,000 개 표본: 1 스레드 1.1 ms/파일, 16 스레드 0.2 ms/파일)
WINDOWS_MAX_PATH = 260  # LongPathsEnabled 가 꺼진 Windows 의 컴파일러는 이보다 긴 include 후보를 못 열어 가드 파일을 건너뛴다(가드가 조용히 풀린다)
SERVER_GUARD_NAME = "serverbuild"
CLIENT_GUARD_NAME = "clientbuild"
DEV_ALLOW_FOLDER_NAME = "devallow"   # `[devAllow]` 의 잇는 파일이 사는 가드 하위 폴더
DEV_PREFIX = "Dev"   # 개발 칸(`Source/Dev/` — 개발 모듈 · 개발 기능 DLL). 이 접두어를 막는 가드의 오류 문구에 개발 쪽으로 옮기는 길을 더한다
HEADER_TOKEN = "@HEADER@"   # 가드 파일 내용 안에서 헤더 경로가 들어갈 자리
MONOTONIC_CLOCK_HEADER = "Core/Time/MonotonicClock.h"   # 게임 층 가드가 막는 OS 시계 — 오류 문구에 IClock 길을 더한다
PATH_UNIT_GROUP = "path"   # 가드 여럿이 나눠 쓰는 `[guard]` 접두어 단위의 폴더
FOLDER_UNIT_GROUP = "folder"   # 가드 여럿이 나눠 쓰는 `[guardFolder]` 이름 단위의 폴더
MODULE_UNIT_GROUP = "module"   # 모듈별 가드(`module/<이름>`)와 그 묶음 단위의 폴더
# 모듈 단위 묶음 수. 모듈 122 개(2026-12-15)에서 4 · 8 · 12 · 16 묶음이 가드 파일 1 만 3 천 · 7 천 · 4 천 9 백 · 3 천 8 백 개, 타깃마다 include 자리 4 · 8 · 12 · 16 개였다.
# 자리 하나가 헤더 찾기마다 빈 경로 열기 하나(clang-cl 2 µs 쯤)를 더해, 파일 쓰기(파일당 0.2 ms)보다 자리 수를 줄이는 쪽을 골랐다.
MODULE_BUCKET_COUNT = 8
MODULE_ROLE_FOLDERS = {"Runtime", "Client", "Server", "Editor"}   # 키트 하나가 모듈을 가르는 역할 폴더 — 떼면 같은 키트의 모듈이 한 묶음에 든다


def read_guard_rules(table: dict) -> dict[str, list[str]]:
    """`[guard]` 가드 이름 → 막는 접두어. 서버 가드에는 서버가 짓지 않는 엔진 폴더(CMake 가 소스를 빼는 표의 칸)를 더한다. 가드와 빼기가 따로 적은 목록을 읽어 어긋나면 서버가 짓지 않는 헤더를 읽어 링크에서야 드러났다."""
    map_rule: dict[str, list[str]] = dict(require_value(table, "guard", dict, RULE_FILE))
    list_server_prefix = require_value(map_rule, SERVER_GUARD_NAME, list, RULE_FILE)
    require_value(map_rule, CLIENT_GUARD_NAME, list, RULE_FILE)   # CMake(`sw_apply_target_layer_guard`)가 Client 구성에 거는 가드
    map_engine_folder = require_value(require_table(TARGET_FOLDER_FILE), "_serverExcludedEngineFolders", dict, TARGET_FOLDER_FILE)
    if not map_engine_folder or not all(prefix.startswith(SOURCE_PREFIX + "Engine/") and prefix.endswith("/") for prefix in map_engine_folder):
        raise GeneratorError(TARGET_FOLDER_FILE, "_serverExcludedEngineFolders 는 비지 않은 `Source/Engine/<폴더>/` 목록이어야 한다")
    map_rule[SERVER_GUARD_NAME] = [*list_server_prefix, *(prefix[len(SOURCE_PREFIX):-1] for prefix in map_engine_folder)]
    return map_rule


def is_under_prefix(header: str, prefix: str) -> bool:
    """@p header 가 @p prefix 폴더 안이거나 @p prefix 그 파일이면 참이다(`[guard]` 줄은 폴더도, 헤더 한 장도 된다)."""
    return header == prefix or header.startswith(prefix + "/")


def is_under_folder_name(header: str, set_folder_name: set[str]) -> bool:
    """@p header 의 폴더 마디 중 하나가 @p set_folder_name 에 있으면 참이다(파일 이름은 보지 않는다)."""
    return any(segment in set_folder_name for segment in header.split("/")[:-1])


def get_guard_name(module: ModuleManifest) -> str:
    """모듈별 가드 이름 — 게임은 이름이 모두 SWGame 이라 `Game/Samples/<폴더>` 의 폴더 이름으로 가른다."""
    return f"SWGame_{module.folder.rsplit('/', 1)[-1]}" if module.kind == "Game" else module.name


def compute_closure(module: ModuleManifest, map_by_name: dict[str, ModuleManifest]) -> set[str]:
    """@p module 이 볼 수 있는 모듈 폴더 — 자기와 `_listDependency` 의 전이 폐쇄. 없는 모듈은 매니페스트 해석(`sw_resolve_module_manifests`)이 멈추므로 여기서는 건너뛴다."""
    set_name = collect_dependency_closure(module.list_dependency, map_by_name, include_kit_pairs=False)
    return {module.folder} | {map_by_name[name].folder for name in set_name if name in map_by_name}


def find_owner(header: str, list_folder: list[str]) -> str | None:
    """헤더를 가진 모듈 폴더 — 가장 긴 접두어가 이긴다(`NetSimulation/Editor` 는 `NetSimulation` 안이지만 따로다). @p listFolder 는 긴 것부터 정렬돼 있다."""
    for folder in list_folder:
        if header.startswith(folder + "/"):
            return folder
    return None


def write_guard_files(guard_dir: Path, guard_name: str, list_header: list[str], content: str) -> None:
    """가드 하나의 파일을 맞춘다. 파일 내용은 @p content 이고, 안의 `HEADER_TOKEN` 은 그 헤더 경로가 된다. 폴더에 있는 파일과 대조해 바뀐 파일만 더하고 지운다.

    헤더 하나가 늘거나 옮겨질 때마다 그 폴더를 막는 가드 전부를 폴더째 지우고 다시 쓰면(가드 101 개 · 파일 5 만여 개) 재구성 46 초 중 31 초가
    이 생성기였다. 그래서 문구가 바뀌었거나 스탬프 · 폴더가 없을 때만 통째로 다시 쓴다. 지울 파일은 스탬프의 지난 목록 대신 폴더를 훑어 정한다.
    목록이 폴더와 어긋나면(쓰다 멈춘 configure · 다른 커밋의 생성) 규칙에서 빠진 `#error` 가드가 남아 다시 configure 해도 빌드가 졌다.

    지울 파일은 스탬프에 적은 지난 목록(문구 해시, 수, 헤더 줄)으로 정하고 폴더를 훑지 않는다. 가드 파일 8 만여 개를 매번 훑으면 run-generators 가
    바뀐 것 없는 configure 에서 75 초, 헤더 하나를 더한 configure 에서 59 초였다. 목록과 폴더가 어긋나는 길은 쓰다 멈춘 실행뿐이다(이 함수 말고는 가드 폴더를
    쓰지 않는다). 그래서 폴더를 고치기 전에 스탬프부터 지운다. 쓰다 멈춘 폴더는 스탬프가 없어 다음 실행이 폴더째 다시 쓴다.
    """
    guard_root = guard_dir / guard_name
    stamp_path = guard_dir / f"{guard_name}.stamp"
    content_digest = hashlib.sha256(content.encode("utf-8")).hexdigest()
    set_current = set(list_header)
    set_previous: set[str] | None = None
    if stamp_path.is_file() and guard_root.is_dir():
        list_stamp_line = stamp_path.read_text(encoding="utf-8").splitlines()
        # 수가 줄 수와 다르면(옛 꼴 · 잘린 스탬프) 지난 목록을 모르는 것이다
        if len(list_stamp_line) >= 2 and list_stamp_line[0] == content_digest and list_stamp_line[1].isdigit() and int(list_stamp_line[1]) == len(list_stamp_line) - 2:
            set_previous = set(list_stamp_line[2:])
            if set_previous == set_current:
                return
        stamp_path.unlink()
    if set_previous is None:
        if guard_root.exists():
            shutil.rmtree(guard_root)
        guard_root.mkdir(parents=True)
        set_previous = set()
    if is_windows_host():
        list_long = [header for header in set_current if len(str(guard_root / header)) >= WINDOWS_MAX_PATH]
        if list_long:
            raise GeneratorError(guard_root, f"가드 파일 경로가 {WINDOWS_MAX_PATH} 자를 넘는다({len(list_long)} 개, 예: {guard_root / max(list_long, key=len)}) — "
                                 "컴파일러가 못 열어 가드가 풀린다. 빌드 폴더를 얕은 경로에 두거나 헤더 경로를 줄이세요")
    for header in set_previous - set_current:
        (guard_root / header).unlink(missing_ok=True)
    set_folder: set[Path] = set()
    list_new = sorted(set_current - set_previous)
    for header in list_new:
        folder = (guard_root / header).parent
        if folder not in set_folder:
            folder.mkdir(parents=True, exist_ok=True)
            set_folder.add(folder)
    # 처음 구성은 빌드 폴더마다 8 만 개를 쓴다. Windows 의 파일 만들기는 대부분 대기라 스레드로 겹치면 파일당 1.1 ms 가 0.2 ms 가 된다(2026-12-15).
    with ThreadPoolExecutor(WRITE_THREADS) as pool:
        list(pool.map(lambda header: (guard_root / header).write_text(content.replace(HEADER_TOKEN, header), encoding="utf-8"), list_new))
    stamp_path.parent.mkdir(parents=True, exist_ok=True)
    list_sorted = sorted(set_current)
    stamp_path.write_text("\n".join([content_digest, str(len(list_sorted)), *list_sorted]) + "\n", encoding="utf-8")


def write_guard_set(guard_dir: Path, map_guard: dict[str, tuple[list[str], str]], prune_root: bool = False) -> None:
    """가드 묶음(가드 이름 → (막는 헤더, 파일 내용))을 쓰고, 규칙에서 빠진 가드 폴더 · 스탬프를 지운다.

    지우는 자리는 이름에 `/` 가 있는 가드의 부모 폴더(`EditorLayerGuards` · `module` 류)다. @p guard_dir 바로 밑은 @p prune_root 일 때만 본다.
    `generated/sw` 처럼 다른 생성물과 함께 쓰는 폴더가 있어서다.
    """
    for guard_name, (list_header, content) in map_guard.items():
        write_guard_files(guard_dir, guard_name, list_header, content)
    map_keep: dict[str, set[str]] = {"": set()} if prune_root else {}
    for guard_name in map_guard:
        parent, _, child = guard_name.rpartition("/")
        if parent == "" and not prune_root:
            continue   # 바로 밑 가드(EditorModelViewGuards)는 지울 자리를 열지 않는다 — 열면 같은 폴더의 다른 생성물(config)을 지운다
        map_keep.setdefault(parent, set()).add(child)
        if prune_root and parent:
            map_keep[""].add(guard_name.split("/", 1)[0])
    for parent, set_keep in map_keep.items():
        if not (guard_dir / parent).is_dir():
            continue
        for path in (guard_dir / parent).iterdir():
            name = path.name.removesuffix(".stamp") if path.is_file() and path.suffix == ".stamp" else path.name
            if name in set_keep or not (path.is_dir() or path.suffix == ".stamp"):
                continue
            if path.is_dir():
                shutil.rmtree(path)
            else:
                path.unlink()


def require_allow_closure(source_dir: Path, guard_name: str, list_allowed: list[str], set_denied: set[str]) -> None:
    """연 헤더가 막힌 헤더를 include 하면 멈춘다 — 컴파일 오류가 아니라 표를 고칠 자리로 알린다. 연 헤더마다 보므로 전이도 잡힌다."""
    list_problem: list[str] = []
    for header in list_allowed:
        for included in QUOTED_INCLUDE.findall((source_dir / header).read_text(encoding="utf-8")):
            if included in set_denied:
                list_problem.append(f"{header} -> {included}")
    if list_problem:
        raise GeneratorError(RULE_FILE, f"[allow] {guard_name}: 연 헤더가 막힌 헤더를 include 한다 — 그 헤더도 [allow] 에 더하거나 include 를 끊으세요: {'; '.join(list_problem)}")


@functools.cache
def read_header_list(source_dir: Path) -> tuple[str, ...]:
    """@p source_dir 아래 헤더(`Source/` 기준 경로, 정렬). 훑은 목록(`list_files_under`)처럼 프로세스에 한 번만 만든다 — 가드와 단위가 같은 목록을 두 번 읽는다."""
    return tuple(sorted(path.relative_to(source_dir).as_posix() for path in list_files_under(source_dir) if path.suffix in CPP_HEADER_SUFFIXES))


def collect_header_owners(list_header: Sequence[str], list_module: list[ModuleManifest]) -> dict[str, str]:
    """헤더 → 그것을 가진 모듈별 가드 대상 모듈의 폴더. 그런 모듈 밖 헤더는 없다."""
    list_folder = sorted((module.folder for module in list_module if module.kind in MODULE_KINDS), key=len, reverse=True)
    return {header: owner for header in list_header if (owner := find_owner(header, list_folder)) is not None}


def collect_module_closures(list_module: list[ModuleManifest]) -> dict[str, set[str]]:
    """모듈별 가드 이름(`module/<이름>`) → 그 모듈이 보는 모듈 폴더."""
    map_by_name = {module.name: module for module in list_module if module.kind != "Game"}
    return {f"{MODULE_UNIT_GROUP}/{get_guard_name(module)}": compute_closure(module, map_by_name) for module in list_module if module.kind in MODULE_KINDS}


def get_module_bucket(folder: str) -> int:
    """모듈 폴더의 묶음 번호. 역할 폴더를 떼고 해시하므로 같은 키트의 모듈(의존 폐쇄가 서로 닿는 모듈)이 한 묶음에 들어 보는 모듈을 뺀 단위가 작다.
    폴더 글만 보므로 모듈을 더하거나 빼도 다른 모듈의 묶음은 그대로다. 목록 순서로 나누면 경계가 밀려 모든 모듈 타깃의 include 자리 글이 바뀌고 Ninja 가 그 TU 를 모두 다시 짓는다."""
    list_segment = folder.split("/")
    while len(list_segment) > 1 and list_segment[-1] in MODULE_ROLE_FOLDERS:
        list_segment.pop()
    return int(hashlib.sha256("/".join(list_segment).encode("utf-8")).hexdigest(), 16) % MODULE_BUCKET_COUNT


def make_digest(set_text: set[str] | frozenset[str]) -> str:
    """글 묶음의 짧은 해시 — 단위 이름에 붙여 같은 줄 · 묶음의 다른 변형을 가른다."""
    return hashlib.sha256("\n".join(sorted(set_text)).encode("utf-8")).hexdigest()[:8]


def make_rule_message(list_guard: list[str], list_prefix: list[str], list_folder_name: list[str]) -> str:
    """표 줄 단위 하나의 `#error` 글. 단위를 여러 타깃이 나눠 쓰므로 include 한 타깃 대신 그 단위를 쓰는 가드와 막는 표 줄, 고치는 길을 적는다."""
    list_row = [*list_prefix, *(f"{name}/ folders" for name in list_folder_name)]
    list_quoted = [f"'{guard_name}'" for guard_name in list_guard]
    who = f"Target guard {list_quoted[0]} forbids" if len(list_quoted) == 1 else f"Target guards {', '.join(list_quoted)} forbid"
    message = f"{who} this header ({', '.join(list_row)} in Config/Rules/Layers/TargetLayers.toml): "
    if set(list_guard) == {SERVER_GUARD_NAME}:
        return message + "a dedicated server does not build client-only code (Engine Audio/Renderer/UI, Client/ folders). Call it through a seam (GameSound, IHUDViewModelBinder, IGameClientPart, IEngineRenderer ...) or move the caller into a Client/ folder."
    if set(list_guard) == {CLIENT_GUARD_NAME}:
        return message + "a client build does not build server-only code (Server/ folders). Call it through a seam (IOnlineLocalServerFactory ...), move a shared type out of the Server/ folder, or move the caller into a Server/ folder."
    message += "a lower target must not see an upper one. Move what you need down, or invert the dependency."
    if MONOTONIC_CLOCK_HEADER in list_prefix:
        message += f" Game code does not read the OS clock ({MONOTONIC_CLOCK_HEADER}): take an IClock (Core/Time/IClock.h — DeterministicRunSubsystem::getClock, or one passed in) so tests and deterministic runs can pin the time."
    if DEV_PREFIX in list_prefix:
        message += f" Runtime code does not include development-only headers under Source/{DEV_PREFIX}/ (shipping does not build them). Call through a seam the development module registers, or move the caller into a development module (Source/{DEV_PREFIX}/Features/<name> for a kit)."
    return message


MODULE_MESSAGE = (f"Module header {HEADER_TOKEN} belongs to a module outside the _listDependency closure of the including module (module guard, Config/Rules/Layers/TargetLayers.toml). "
                  "Add its owner module to _listDependency in the including module's *.module.json, or move the shared type down.")


def plan_guard_units(map_rule: dict[str, list[str]], map_allow: dict[str, list[str]], map_folder: dict[str, list[str]], list_module: list[ModuleManifest]
                     ) -> tuple[dict[str, list[str]], dict[str, tuple[list[str], list[str], list[str], set[str]]], dict[str, tuple[int, frozenset[str]]]]:
    """(가드 → 단위 이름, 표 줄 단위 → (쓰는 가드, 접두어, 폴더 이름, `[allow]` 로 연 헤더), 모듈 단위 → (묶음, 묶음 안에서 보는 모듈 폴더)).
    헤더를 훑지 않고 표 · 매니페스트만 본다. `cpp-syntax-check` 가 빌린 명령의 가드를 바꿀 때도 이 함수로 단위를 고른다."""
    list_reserved = [guard_name for guard_name in map_rule if guard_name in (PATH_UNIT_GROUP, FOLDER_UNIT_GROUP, MODULE_UNIT_GROUP, DEV_ALLOW_FOLDER_NAME)]
    if list_reserved:
        raise GeneratorError(RULE_FILE, f"가드 이름이 단위 폴더 묶음 이름과 같다: {', '.join(list_reserved)} — 가드 이름을 바꾸세요")
    # 표 줄 하나 = (접두어인가, 값, 그 줄 안에서 그 가드의 [allow] 가 연 헤더). 연 헤더가 다르면 같은 접두어라도 다른 단위다.
    map_row_guard: dict[tuple[bool, str, frozenset[str]], list[str]] = {}
    for guard_name, list_prefix in map_rule.items():
        set_allowed = set(map_allow.get(guard_name, []))
        for prefix in list_prefix:
            map_row_guard.setdefault((True, prefix, frozenset(header for header in set_allowed if is_under_prefix(header, prefix))), []).append(guard_name)
        for name in map_folder.get(guard_name, []):
            map_row_guard.setdefault((False, name, frozenset(header for header in set_allowed if is_under_folder_name(header, {name}))), []).append(guard_name)
    map_guard_unit: dict[str, list[str]] = {guard_name: [] for guard_name in map_rule}
    map_rule_unit: dict[str, tuple[list[str], list[str], list[str], set[str]]] = {}
    for (is_prefix, value, set_opened), list_guard in map_row_guard.items():
        if len(list_guard) == 1:
            unit = list_guard[0]   # 한 가드만 쓰는 줄은 모아 그 가드 이름의 단위 하나로 둔다 — 나눠 쓸 일이 없는데 include 자리만 는다
        else:
            unit = f"{PATH_UNIT_GROUP if is_prefix else FOLDER_UNIT_GROUP}/{value.replace('/', '.')}" + (f"-{make_digest(set_opened)}" if set_opened else "")
        _, list_unit_prefix, list_unit_folder_name, set_unit_opened = map_rule_unit.setdefault(unit, (list_guard, [], [], set()))
        (list_unit_prefix if is_prefix else list_unit_folder_name).append(value)
        set_unit_opened |= set_opened
        for guard_name in list_guard:
            if unit not in map_guard_unit[guard_name]:
                map_guard_unit[guard_name].append(unit)
    map_folder_bucket = {module.folder: get_module_bucket(module.folder) for module in list_module if module.kind in MODULE_KINDS}
    map_module_unit: dict[str, tuple[int, frozenset[str]]] = {}
    for guard_name, set_visible in collect_module_closures(list_module).items():
        map_guard_unit[guard_name] = []
        for bucket in range(MODULE_BUCKET_COUNT):
            list_folder = [folder for folder, folder_bucket in map_folder_bucket.items() if folder_bucket == bucket]
            if all(folder in set_visible for folder in list_folder):
                continue
            set_seen = frozenset(folder for folder in list_folder if folder in set_visible)
            unit = f"{MODULE_UNIT_GROUP}/{bucket}" + (f"-{make_digest(set_seen)}" if set_seen else "")
            map_module_unit[unit] = (bucket, set_seen)
            map_guard_unit[guard_name].append(unit)
    return map_guard_unit, map_rule_unit, map_module_unit


def collect_guard_units(source_dir: Path, map_rule: dict[str, list[str]], map_allow: dict[str, list[str]], map_folder: dict[str, list[str]]
                        ) -> tuple[dict[str, tuple[list[str], str]], dict[str, list[str]], dict[str, list[str]]]:
    """(단위 → (막는 헤더, 오류 문구), 가드 → 단위 이름, 가드 → 막는 헤더). 파일을 쓰지 않는다.
    가드마다 단위의 합이 `collect_guards` 와 다르면 멈춘다. 어긋나면 막던 헤더가 조용히 풀리거나 열던 헤더가 막힌다."""
    list_module = read_module_manifests(source_dir)
    map_guard = collect_guards(source_dir, map_rule, map_allow, map_folder, list_module)
    list_header = read_header_list(source_dir)
    map_guard_unit, map_rule_unit, map_module_unit = plan_guard_units(map_rule, map_allow, map_folder, list_module)
    map_unit: dict[str, tuple[list[str], str]] = {}
    for unit, (list_guard, list_prefix, list_folder_name, set_opened) in map_rule_unit.items():
        set_folder_name = set(list_folder_name)
        list_denied = [header for header in list_header
                       if (any(is_under_prefix(header, prefix) for prefix in list_prefix) or is_under_folder_name(header, set_folder_name)) and header not in set_opened]
        map_unit[unit] = (list_denied, make_rule_message(list_guard, list_prefix, list_folder_name))
    map_owner = collect_header_owners(list_header, list_module)
    map_owner_bucket = {folder: get_module_bucket(folder) for folder in set(map_owner.values())}
    for unit, (bucket, set_seen) in map_module_unit.items():
        map_unit[unit] = (sorted(header for header, owner in map_owner.items() if map_owner_bucket[owner] == bucket and owner not in set_seen), MODULE_MESSAGE)
    list_mismatch = [guard_name for guard_name, list_denied in map_guard.items()
                     if set(list_denied) != {header for unit in map_guard_unit[guard_name] for header in map_unit[unit][0]}]
    if list_mismatch:
        raise GeneratorError(RULE_FILE, f"단위로 나눈 가드가 막는 헤더가 가드와 다르다(생성기 결함): {', '.join(sorted(list_mismatch))}")
    return map_unit, map_guard_unit, map_guard


def collect_guards(source_dir: Path, map_rule: dict[str, list[str]], map_allow: dict[str, list[str]], map_folder: dict[str, list[str]],
                   list_module: list[ModuleManifest] | None = None) -> dict[str, list[str]]:
    """
    가드 이름 → 막는 헤더(가드의 뜻). 파일을 쓰지 않는다. 표를 코드와 대조하는 쪽과, 단위로 나눈 결과를 대조하는 `collect_guard_units` 가 쓴다.
    @p list_module 은 이미 읽은 매니페스트(없으면 여기서 읽는다) — configure 한 번에 매니페스트 수백 개를 두 번 파싱하지 않는다.
    """
    list_header = read_header_list(source_dir)
    list_stale = [prefix for list_prefix in map_rule.values() for prefix in list_prefix if not (source_dir / prefix).exists()]
    if list_stale:
        raise GeneratorError(RULE_FILE, f"폴더가 없는 가드 줄: {', '.join(sorted(set(list_stale)))} — 표에서 지우세요")
    list_unknown_allow = [guard_name for guard_name in map_allow if guard_name not in map_rule]
    if list_unknown_allow:
        raise GeneratorError(RULE_FILE, f"[allow] 에 [guard] 에 없는 가드: {', '.join(sorted(list_unknown_allow))}")
    list_missing_allow = [header for list_allowed in map_allow.values() for header in list_allowed if not (source_dir / header).is_file()]
    if list_missing_allow:
        raise GeneratorError(RULE_FILE, f"[allow] 의 헤더가 없다: {', '.join(sorted(set(list_missing_allow)))} — 표를 고치세요")
    list_unknown_folder_guard = [guard_name for guard_name in map_folder if guard_name not in map_rule]
    if list_unknown_folder_guard:
        raise GeneratorError(RULE_FILE, f"[guardFolder] 에 [guard] 에 없는 가드: {', '.join(sorted(list_unknown_folder_guard))}")
    set_present_folder = {segment for header in list_header for segment in header.split("/")[:-1]}
    list_stale_folder = [name for list_name in map_folder.values() for name in list_name if name not in set_present_folder]
    if list_stale_folder:
        raise GeneratorError(RULE_FILE, f"[guardFolder] 의 폴더 이름을 가진 헤더가 없다: {', '.join(sorted(set(list_stale_folder)))} — 표에서 지우세요")
    map_guard: dict[str, list[str]] = {}
    for guard_name, list_prefix in map_rule.items():
        set_allowed = set(map_allow.get(guard_name, []))
        set_folder_name = set(map_folder.get(guard_name, []))
        list_denied = [header for header in list_header
                       if (any(is_under_prefix(header, prefix) for prefix in list_prefix) or is_under_folder_name(header, set_folder_name)) and header not in set_allowed]
        if set_allowed:
            require_allow_closure(source_dir, guard_name, sorted(set_allowed), set(list_denied))
        map_guard[guard_name] = list_denied
    if list_module is None:
        list_module = read_module_manifests(source_dir)
    map_owner = collect_header_owners(list_header, list_module)
    for guard_name, set_visible in collect_module_closures(list_module).items():
        map_guard[guard_name] = sorted(header for header, owner in map_owner.items() if owner not in set_visible)
    return map_guard


def collect_dev_allow_headers(map_rule: dict[str, list[str]], map_dev_allow: dict[str, list[str]], map_guard: dict[str, list[str]]) -> dict[str, list[str]]:
    """가드 이름 → `Dev/` · `Tests/` 소스에 여는 헤더(`[devAllow]` 접두어 아래 막힌 헤더). 가드가 막지 않는 접두어는 낡은 줄이라 멈춘다."""
    list_stale = [f"{guard_name}: {prefix}" for guard_name, list_prefix in map_dev_allow.items() for prefix in list_prefix if prefix not in map_rule.get(guard_name, [])]
    if list_stale:
        raise GeneratorError(RULE_FILE, f"[devAllow] 에 가드가 막지 않는 접두어: {', '.join(sorted(list_stale))} — 표에서 지우세요")
    return {guard_name: [header for header in map_guard[guard_name] if any(is_under_prefix(header, prefix) for prefix in list_prefix)]
            for guard_name, list_prefix in sorted(map_dev_allow.items())}


def read_target_rules() -> tuple[dict[str, list[str]], dict[str, list[str]], dict[str, list[str]], dict[str, list[str]]]:
    """표의 (`[guard]` — 서버 가드에 엔진 폴더를 더한 것, `[allow]`, `[guardFolder]`, `[devAllow]`)."""
    table = require_config(RULE_FILE)
    return (read_guard_rules(table), require_value(table, "allow", dict, RULE_FILE), require_value(table, "guardFolder", dict, RULE_FILE),
            require_value(table, "devAllow", dict, RULE_FILE))


def read_guard_units(source_dir: Path) -> dict[str, list[str]]:
    """가드 이름 → 단위 이름(`sw_apply_target_layer_guard` 가 include 자리에 두는 폴더). 표 · 매니페스트만 읽는다."""
    map_rule, map_allow, map_folder, _ = read_target_rules()
    return plan_guard_units(map_rule, map_allow, map_folder, read_module_manifests(source_dir))[0]


def write_target_guard_folders(guard_dir: Path) -> tuple[dict[str, list[str]], dict[str, list[str]], dict[str, list[str]], int]:
    """표대로 @p guard_dir 에 단위 가드 · `Dev/` 소스의 잇는 파일을 맞춘다. (가드 → 단위, 가드 → `Dev/` 소스에 여는 헤더, `[allow]`, 가드 파일 수) 를 돌려준다.
    `cpp-syntax-check` 는 워크트리 전용 폴더에 같은 것을 쓴다."""
    map_rule, map_allow, map_folder, map_dev_allow = read_target_rules()
    source_dir = get_project_root() / "Source"
    map_unit, map_guard_unit, map_guard = collect_guard_units(source_dir, map_rule, map_allow, map_folder)
    map_file = {unit: (list_denied, f"#error \"{message}\"\n") for unit, (list_denied, message) in map_unit.items()}
    map_dev_header = collect_dev_allow_headers(map_rule, map_dev_allow, map_guard)
    map_file.update(make_dev_allow_files(source_dir, map_dev_header))
    write_guard_set(guard_dir, map_file, prune_root=True)   # guards/ 는 이 생성기 혼자 쓴다
    return map_guard_unit, map_dev_header, map_allow, sum(len(list_header) for list_header, _ in map_file.values())


def make_dev_allow_files(source_dir: Path, map_dev_header: dict[str, list[str]]) -> dict[str, tuple[list[str], str]]:
    """`devallow/<가드>` → (여는 헤더, @p source_dir 의 그 헤더를 include 하는 잇는 파일 내용)."""
    return {f"{DEV_ALLOW_FOLDER_NAME}/{guard_name}": (list_header, f"#include \"{source_dir.as_posix()}/{HEADER_TOKEN}\"\n") for guard_name, list_header in map_dev_header.items()}


def write_dev_allow_folders(guard_dir: Path) -> None:
    """`Dev/` 소스의 잇는 파일만 @p guard_dir 에 쓴다(이 트리의 Source 를 가리킨다). 단위 가드는 쓰지 않는다.
    타깃 표가 main 과 같은 워크트리의 `cpp-syntax-check` 가 쓴다. 본 트리 잇는 파일은 본 트리 Source 절대 경로라 워크트리가 고친 헤더 대신 main 의 것을 읽혔다."""
    map_rule, map_allow, map_folder, map_dev_allow = read_target_rules()
    source_dir = get_project_root() / "Source"
    map_guard = collect_guard_units(source_dir, map_rule, map_allow, map_folder)[2]
    write_guard_set(guard_dir, make_dev_allow_files(source_dir, collect_dev_allow_headers(map_rule, map_dev_allow, map_guard)))


def generate_target_guards(output_path: Path) -> None:
    guard_dir = output_path.parents[3] / GUARD_FOLDER_NAME   # <빌드>/generated/sw/config/TargetLayers.cmake → <빌드>/guards
    require_build_output_dir(guard_dir)   # 가드 파일 수천 장을 저장소 추적 경로에 쓰지 않는다 — 읽기 전에 거절한다
    map_guard_unit, map_dev_allow, map_allow, file_count = write_target_guard_folders(guard_dir)
    list_line = [
        "# AUTO-GENERATED by Scripts/generators/target_guards.py — do not edit. 쓰는 곳: sw_apply_target_layer_guard(cmake/Modules/Build/TargetCompileRules.cmake).",
        f'set(SW_TARGET_LAYER_GUARD_DIR "{guard_dir.as_posix()}")',
        f'set(SW_TARGET_LAYER_GUARDS "{";".join(sorted(map_guard_unit))}")',
        *(f'set(SW_TARGET_LAYER_GUARD_UNITS_{guard_name} "{";".join(list_unit)}")' for guard_name, list_unit in sorted(map_guard_unit.items())),
        f'set(SW_TARGET_LAYER_DEV_ALLOW_GUARDS "{";".join(sorted(map_dev_allow))}")',
        *(f'set(SW_TARGET_LAYER_ALLOW_{guard_name} "{";".join(sorted(list_allowed))}")' for guard_name, list_allowed in sorted(map_allow.items())),
        "",
    ]
    unit_count = len({unit for list_unit in map_guard_unit.values() for unit in list_unit})
    write_generated_file(output_path, "\n".join(list_line), tag=TAG, summary=f"{len(map_guard_unit)} guards · {unit_count} units · {file_count} files")


class TargetGuardsGenerator(CodeGenerator):
    def generate(self, output_dir: Path) -> None:
        generate_target_guards(output_dir / "TargetLayers.cmake")
