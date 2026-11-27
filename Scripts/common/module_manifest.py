"""
Scripts/common/module_manifest.py

모듈 매니페스트(`Source/**/<이름>.module.json`) 읽기와 `_listDependency` 따라가기 — 모듈별 include 가드 생성기(`generate/target_guards.py`)와 콘텐츠 모듈 검사
(`verify/content_modules.py`)가 함께 쓴다. 파이썬 쪽 매니페스트 모델은 이것 하나다(언리얼 UBT 가 `.Build.cs` 한 모델에서 링크와 include 경로를 함께 내는 자리).
CMake 는 매니페스트를 다시 읽지 않는다 — 생성기 `generate/module_manifests.py` 가 검사해 쓴 `ModuleManifests.cmake` 로 켜짐 · 대상 · 구성을 정한다(`cmake/Modules/Build/ModuleManifest.cmake`).
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable

from .command import CommandError
from .paths import list_files_under

MANIFEST_SUFFIX = ".module.json"
# 키트 공유 모듈(`GF_<X>`)을 쓰면 서버 · 클라이언트 짝(`GF_Server_<X>` · `GF_Client_<X>`)도 켜진다 — CMake 의 활성 닫힘(`ModuleManifest.cmake`)과 같은 규칙이다.
KIT_SHARED_MODULE = re.compile(r"GF_(?!(?:Server|Client|EditorPlugin)_)(.+)")


@dataclass(frozen=True)
class ModuleManifest:
    """매니페스트 하나 — 이름 · 종류 · 모듈 폴더(`Source/` 기준) · 직접 의존 · 켠 오버라이드."""
    name: str
    kind: str
    folder: str
    list_dependency: tuple[str, ...]
    list_enabled_override: tuple[str, ...]


def read_module_manifest(path: Path, source_dir: Path) -> ModuleManifest:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return ModuleManifest(data["_name"], data["_kind"], path.parent.relative_to(source_dir).as_posix(),
                              tuple(entry["_name"] for entry in data.get("_listDependency", [])),
                              tuple(entry["_name"] for entry in data.get("_listModuleOverride", []) if entry.get("_bEnabled")))
    except (OSError, ValueError, KeyError, TypeError) as exception:
        raise CommandError(f"{path}: 매니페스트를 읽지 못했다 ({exception!r})") from exception


def read_module_manifests(source_dir: Path) -> list[ModuleManifest]:
    """`Source/` 의 매니페스트를 모두 읽는다(경로 순)."""
    return [read_module_manifest(path, source_dir) for path in sorted(list_files_under(source_dir)) if path.name.endswith(MANIFEST_SUFFIX)]


def find_kit_target_pairs(name: str, map_by_name: dict[str, ModuleManifest]) -> list[str]:
    match = KIT_SHARED_MODULE.fullmatch(name)
    if match is None:
        return []
    return [pair for pair in (f"GF_Server_{match.group(1)}", f"GF_Client_{match.group(1)}") if pair in map_by_name]


def collect_dependency_closure(list_start: Iterable[str], map_by_name: dict[str, ModuleManifest], include_kit_pairs: bool,
                      on_missing: Callable[[str], None] | None = None) -> set[str]:
    """@p list_start 에서 `_listDependency` 를 따라 닿는 모듈 이름(시작 포함). 없는 모듈은 @p on_missing 에 알리고(없으면 건너뛴다) 더 따라가지 않는다."""
    set_reached: set[str] = set()
    list_pending = list(list_start)
    while list_pending:
        name = list_pending.pop()
        if name in set_reached:
            continue
        set_reached.add(name)
        manifest = map_by_name.get(name)
        if manifest is None:
            if on_missing is not None:
                on_missing(name)
            continue
        list_pending.extend(manifest.list_dependency)
        if include_kit_pairs:
            list_pending.extend(find_kit_target_pairs(name, map_by_name))
    return set_reached
