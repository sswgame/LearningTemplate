#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/generators/asset_reference_field_list.py

리플렉션 파서가 대상마다 쓴 칸 목록(`AssetReferenceFields.list`, `<이름>\\t<대상>\\t<쓰임>` 줄)을 경로 칸 표(`common.project_constants.FILE_ASSET_REFERENCE_FIELD_TABLE`, `build/` 아래)로 모은다.

- 표는 빌드 생성물이라 커밋하지 않는다. 커밋 전 린트(`Scripts/assets/asset_reference_scan.py`)와 `move-asset` 은 마지막 빌드의 표를 읽고, 워크트리는 메인 작업 폴더의 것을 읽는다.
- 표는 주인(`CONTENT_OWNER` — 엔진은 빈 글, 게임은 `game:<폴더>`)별이다. 한 구성은 게임 하나만 지으므로 이 구성이 짓는 주인의 줄만 갈아 끼우고 나머지는 그대로 둔다.
  저장소에서 지운 게임(`Source/Game/Samples/<폴더>` 없음)의 줄은 아무 구성도 다시 짓지 않으므로 여기서 뺀다.
- 낡음은 `App --check-asset-refs` 가 리플렉션과 표를 대조해 잡는다. 내용이 같으면 쓰지 않는다.
- 칸을 일부만 짓는 구성(서버 · Client · 정적)은 `--add-only` 로 있던 줄에 더하기만 한다(서버만 지은 새 체크아웃도 표가 있고, 다른 구성이 쓴 칸은 지우지 않는다).
- 여러 빌드 폴더가 동시에 갱신한다(구성 · 게임마다). 읽기 → 합치기 → 쓰기를 프로세스 사이 잠금 하나로 묶고 원자 교체로 쓴다(`common.shared_file_update`) —
  예전에는 둘이 같은 옛 표를 읽고 차례로 덮어 앞 빌드의 주인 줄을 잃었다. 회귀 검사: `Scripts/generators/tests/test_asset_reference_field_list.py`(CTest `Scripts.AssetReferenceFieldList`).
"""

from __future__ import annotations

import argparse
import json
from collections.abc import Iterable
from pathlib import Path

from common.script_command import Command, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.project_constants import DIR_SOURCE_GAMES  # noqa: E402
from common.shared_file_update import update_shared_text_file  # noqa: E402


GAME_OWNER_PREFIX = "game:"   # 게임 주인 `game:<폴더>`(CMake CONTENT_OWNER)
GENERATED_MARKER = "_generated"   # 생성물 표지 칸(값은 이 생성기). 편집기 · 훅이 파일 이름 대신 이 칸으로 읽기 전용을 정한다
GENERATOR_PATH = "Scripts/generators/asset_reference_field_list.py"
KEY_FIELD = "listField"                     # 경로 칸 이름 전부(검사 · 옮기기가 읽는다)
KEY_WRITE_TARGET = "listWriteTargetField"   # 그중 값이 쓰는 자리(PROPERTY(WriteTarget)). 참조 검사가 있는지 보지 않는다
USE_READ = "read"                           # 파서 목록 셋째 열(`ReflectionPipeline` 이 쓴다)
USE_WRITE = "write"


def read_built_owners(inputs_path: Path) -> dict[str, tuple[set[str], set[str]]]:
    """이 구성이 짓는 주인 → (경로 칸 이름들, 그중 쓰는 자리 이름들)입니다. `inputs_path` 의 줄은 `<주인>TAB<목록>`(CMake), 목록의 줄은 `<이름>TAB<대상>TAB<쓰임>`(파서)입니다.
    목록이 없거나 줄 꼴이 틀리면 예외입니다. 다른 판 파서의 줄을 짐작해 읽지 않는다(파서가 바뀌면 모든 스탬프가 무효가 되어 다시 쓴다)."""
    map_owner: dict[str, tuple[set[str], set[str]]] = {}
    for input_line in inputs_path.read_text(encoding="utf-8").splitlines():
        if not input_line.strip():
            continue
        owner, separator, list_path = input_line.partition("\t")
        if not separator or not list_path:
            raise ValueError(f"{inputs_path}: '<주인>TAB<목록>' 꼴이 아닌 줄: {input_line!r}")
        set_field, set_write = map_owner.setdefault(owner, (set(), set()))
        for field_line in Path(list_path).read_text(encoding="utf-8").splitlines():
            list_column = field_line.split("\t")
            if len(list_column) != 3 or not all(list_column) or list_column[2] not in (USE_READ, USE_WRITE):
                raise ValueError(f"{list_path}: '<이름>TAB<대상>TAB<{USE_READ}|{USE_WRITE}>' 꼴이 아닌 줄: {field_line!r}")
            set_field.add(list_column[0])
            if list_column[2] == USE_WRITE:
                set_write.add(list_column[0])
    return map_owner


def make_row(owner: str, list_field: Iterable[str], list_write: Iterable[str]) -> dict:
    """표의 주인 줄 하나입니다. 쓰는 자리가 없는 주인은 그 키를 적지 않는다."""
    row = {"owner": owner, KEY_FIELD: sorted(list_field)}
    if list_write:
        row[KEY_WRITE_TARGET] = sorted(list_write)
    return row


def merge_owners(list_existing: list[dict], map_built: dict[str, tuple[set[str], set[str]]], add_only: bool = False) -> list[dict]:
    """있던 표에 이 구성의 주인 줄을 갈아 끼웁니다. 주인 순으로 정렬합니다. 칸이 없는 주인은 적지 않고, 모르는 옛 키는 떨군다."""
    map_merged = {entry["owner"]: make_row(entry["owner"], entry[KEY_FIELD], entry.get(KEY_WRITE_TARGET, [])) for entry in list_existing}
    for owner, (set_field, set_write) in map_built.items():
        old = map_merged.get(owner, {}) if add_only else {}
        map_merged[owner] = make_row(owner, set_field | set(old.get(KEY_FIELD, [])), set_write | set(old.get(KEY_WRITE_TARGET, [])))
    return [row for _, row in sorted(map_merged.items()) if row[KEY_FIELD]]


def drop_removed_games(list_owner: list[dict], set_game: set[str]) -> list[dict]:
    """지운 게임의 주인 줄을 뺍니다(@p set_game 은 저장소에 있는 게임 폴더 이름)."""
    return [entry for entry in list_owner if not entry["owner"].startswith(GAME_OWNER_PREFIX) or entry["owner"][len(GAME_OWNER_PREFIX):] in set_game]


def format_table(list_owner: list[dict]) -> str:
    """표 글입니다. 머리 칸 `_generated` 가 이 파일이 생성물임을 적는다."""
    return json.dumps({GENERATED_MARKER: GENERATOR_PATH, "listOwner": list_owner}, ensure_ascii=False, indent=2) + "\n"


def update_table(output_path: Path, map_built: dict[str, tuple[set[str], set[str]]], set_game: set[str], add_only: bool = False) -> bool:
    """표에 이 구성의 주인 줄을 잠금 안에서 갈아 끼우고(@p add_only 면 더하기만) 지운 게임의 줄을 뺍니다. 표가 없으면 새로 만듭니다. 바뀌었으면 True."""
    def merge_text(current: str) -> str:
        list_existing = json.loads(current)["listOwner"] if current else []
        return format_table(drop_removed_games(merge_owners(list_existing, map_built, add_only), set_game))
    return update_shared_text_file(output_path, merge_text)


class AssetReferenceFieldListCommand(Command):
    name = "asset-reference-field-list"
    help = "파서가 쓴 경로 칸 목록을 경로 칸 표로 모은다(빌드 단계)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--inputs", type=Path, required=True, help="CMake 가 쓴 `<주인>\\t<목록>` 줄 파일")
        parser.add_argument("--output", type=Path, required=True, help="경로 칸 표")
        parser.add_argument("--add-only", action="store_true", help="있던 줄에 더하기만 한다(칸을 일부만 짓는 구성)")
        parser.add_argument("--stamp", type=Path, required=True, help="마치면 건드리는 파일(빌드 의존)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        game_folder = context.root / DIR_SOURCE_GAMES
        update_table(args.output, read_built_owners(args.inputs), {path.name for path in game_folder.iterdir() if path.is_dir()}, args.add_only)
        args.stamp.touch()
        return ExitCode.PASSED

