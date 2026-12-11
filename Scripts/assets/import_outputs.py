"""
Scripts/assets/import_outputs.py

임포트 산출물과 원본 `.meta` 산출물 표의 어긋남을 찾는다: 원본이 없는 산출물, 표에 있는데 파일이 없는 줄, 표에 없는 산출물.

  py -3 -m Scripts import-outputs     # 목록을 보이고 갈래마다 지울지 묻는다. 표준 입력이 터미널이 아니면(답할 사람이 없다) 알리기만 한다

임포터는 같은 원본을 다시 임포트할 때 제 옛 산출물을 거둔다. 이 명령은 그 밖의 어긋남을 본다: 원본을 지웠거나 옮겼다, 산출물이나 원본 `.meta` 를 손으로 지우거나 고쳤다,
산출물과 표 가운데 하나만 커밋했다. 산출물 판정은 `asset_guid.evaluate_identities` 와 같다(자기 정체성이 없고 `iterate_imported_sources` 의 원본 후보가 있는 파일).
묻지 않고는 지우지 않는다(언리얼 리디렉터 정리 · 유니티 고아 .meta 정리도 확인을 받는다).
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from assets.asset_guid import (HEADER, META_EXTENSION, MISSING, SIDECAR, SOURCE, Rules, classify, iterate_imported_sources, list_worktree_ids, load_rules,
                               make_meta_text, make_output_id, make_source_disk_path, parse_meta, read_header, read_worktree_texts)


@dataclass
class Mismatches:
    list_orphan: list[str] = field(default_factory=list)                    # 원본 후보가 하나도 없는 산출물 id
    map_missing_row: dict[str, list[str]] = field(default_factory=dict)     # 원본 id → 파일이 없는 산출물 표 줄 이름
    list_unlisted: list[str] = field(default_factory=list)                  # .meta 가 있는 가장 가까운 원본의 표에 이름이 없는 산출물 id


def has_own_identity(asset_id: str, text: str | None, set_present: set[str], rules: Rules) -> bool:
    """머리 · 곁 .meta 를 든 파일과 건너뛰는 파일이다. 산출물 후보가 아니다(읽지 못한 머리 · 틀린 머리는 `asset-ids` 가 본다)."""
    kind = classify(asset_id, rules)
    if kind == HEADER:
        return text is None or read_header(text)[0] != MISSING
    if kind == SOURCE:
        return (asset_id + META_EXTENSION).lower() in set_present
    return True


def find_mismatches(map_text: dict[str, str | None], rules: Rules) -> Mismatches:
    """`map_text` 는 작업 트리의 에셋 id → 글(머리 글 · .meta 만, 나머지는 빈 글)이다(`read_worktree_texts`)."""
    set_present = {asset_id.lower() for asset_id in map_text}
    map_meta = {}   # 원본 id(소문자) → (원본 id, 읽은 .meta)
    for asset_id, text in map_text.items():
        source_id = asset_id[:-len(META_EXTENSION)]
        if classify(asset_id, rules) == SIDECAR and classify(source_id, rules) == SOURCE and text and (meta := parse_meta(text)):
            map_meta[source_id.lower()] = (source_id, meta)
    found = Mismatches()
    for asset_id in sorted(map_text):
        list_source = [] if has_own_identity(asset_id, map_text[asset_id], set_present, rules) else list(iterate_imported_sources(asset_id, rules.list_imported))
        if not list_source:
            continue
        nearest = next(((map_meta[source_id][1], name) for source_id, name in list_source if source_id in map_meta), None)
        if nearest is not None:
            if nearest[1] not in {name.lower() for name, _ in nearest[0][3]}:
                found.list_unlisted.append(asset_id)
        elif not any(source_id in set_present for source_id, _ in list_source):   # 원본 파일만 있고 .meta 가 없으면 `asset-ids` 가 본다
            found.list_orphan.append(asset_id)
    for source_id, meta in sorted(map_meta.values()):
        list_name = [name for name, _ in meta[3] if (output_id := make_output_id(source_id, name, rules.list_imported)) is not None and output_id not in set_present]
        if list_name:
            found.map_missing_row[source_id] = list_name
    return found


def make_meta_without_rows(source_id: str, text: str, list_name: list[str]) -> str:
    """원본 .meta 글에서 산출물 표 줄 @p list_name 만 뺀 글. 정체성 · 내용 주소 · 임포트 예외 · 리맵은 그대로다."""
    meta = parse_meta(text)
    if meta is None:
        raise ValueError(f"{make_source_disk_path(source_id + META_EXTENSION)}: .meta 를 읽지 못했다")
    kept = tuple(row for row in meta[3] if row[0] not in list_name)
    return make_meta_text(source_id, meta[0], meta[2], meta[1], outputs=kept, remaps=meta[4])


def ask(question: str) -> bool:
    try:
        return input(f"{question} [y/N] ").strip().lower() in ("y", "yes")
    except EOFError:
        return False


class ImportOutputsCommand(Command):
    name = "import-outputs"
    help = "임포트 산출물과 원본 .meta 산출물 표의 어긋남(원본 없는 산출물 · 파일 없는 표 줄 · 표에 없는 산출물)을 보이고, 터미널이면 지울지 묻는다"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        rules = load_rules(root)
        map_text = read_worktree_texts(root, list_worktree_ids(root), rules)
        found = find_mismatches(map_text, rules)
        interactive = sys.stdin.isatty()

        def remove_files(list_id: list[str]) -> None:
            for asset_id in list_id:
                (root / make_source_disk_path(asset_id)).unlink()

        def remove_rows() -> None:
            for source_id, list_name in found.map_missing_row.items():
                meta_id = source_id + META_EXTENSION
                (root / make_source_disk_path(meta_id)).write_text(make_meta_without_rows(source_id, map_text[meta_id] or "", list_name), encoding="utf-8", newline="\n")

        list_group = [
            ("원본이 없는 산출물(원본을 지웠거나 옮겼다)", [make_source_disk_path(asset_id) for asset_id in found.list_orphan], lambda: remove_files(found.list_orphan)),
            ("표에 있는데 파일이 없는 산출물 줄(지우면 표에서 뺀다)",
             [f"{make_source_disk_path(source_id + META_EXTENSION)}: {name}" for source_id, list_name in found.map_missing_row.items() for name in list_name], remove_rows),
            ("원본 .meta 표에 없는 산출물(임포터가 더는 내지 않는 옛 산출물이면 지운다. 표만 빠졌으면 지우지 말고 App --import-* 로 표를 쓴다)",
             [make_source_disk_path(asset_id) for asset_id in found.list_unlisted], lambda: remove_files(found.list_unlisted)),
        ]
        left = 0
        for title, list_line, remove in list_group:
            if not list_line:
                continue
            print(f"[import-outputs] {title} {len(list_line)}건")
            for line in list_line:
                print(f"  - {line}")
            if interactive and ask("지울까?"):
                remove()
            else:
                left += len(list_line)
        print(f"[import-outputs] {'FAIL' if left else 'OK'} — 남은 어긋남 {left}건" + ("" if interactive or not left else " (터미널이 아니라 묻지 않았다)"))
        return ExitCode.FAILURE if left else ExitCode.PASSED
