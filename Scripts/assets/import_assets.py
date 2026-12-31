"""
Scripts/assets/import_assets.py

App 으로 원본을 임포트하는 명령(`import-assets`), 임포트 산출물 표의 어긋남 찾기(`import-outputs`), 압축해 둔 원본 되돌리기(`decompress-sources`). 앞의 둘은 지우거나 덮기 전에 터미널에서 묻는다.
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Sequence

from common.app_run import flag, option, parse_log, read_log
from common.content_layout import AUTHORED, DEVELOPMENT, SOURCE as SOURCE_FOLDER
from common.host_platform import executable_name
from common.project_constants import RELEASE_PRESET
from common.project_paths import get_bin_dir
from common.run_process import ExitCode, run_process
from common.script_command import Command, ScriptContext
from assets.asset_guid import (LAYOUT, META_EXTENSION, Rules, SIDECAR, SOURCE, classify, iterate_imported_sources, list_worktree_ids, load_rules, make_meta_text,
                               make_output_id, make_source_disk_path, parse_meta, read_worktree_texts, restore_source)
from assets.move_asset import GLTF_SUFFIXES, list_linked_files


# ------------------------------------------------------------------------------
# 터미널에서 예 · 아니오를 묻는다. 답할 사람이 있는지(`sys.stdin.isatty()`)는 부르는 쪽이 먼저 본다.
# ------------------------------------------------------------------------------
def _ask(question: str) -> bool:
    """`y` · `yes` 만 참이다. 입력이 닫혔으면 거짓."""
    try:
        return input(f"{question} [y/N] ").strip().lower() in ("y", "yes")
    except EOFError:
        return False


# ------------------------------------------------------------------------------
# App 으로 원본을 임포트한다(`ImportAssetsCommand`)
# ------------------------------------------------------------------------------
OVERWRITE_TARGET_ID = "AssetImportEntry.OverwriteTarget"
TYPES = ("textures", "models", "heightfields")


def read_overwrite_targets(log_text: str) -> list[str]:
    """App 로그에서 덮게 될 파일(겹치지 않게, 나온 차례)."""
    return list(dict.fromkeys(line.message.strip() for line in parse_log(log_text) if line.id == OVERWRITE_TARGET_ID))


def _find_outside_targets(list_target: list[str], list_allowed_root: Sequence[Path]) -> list[str]:
    """
    지울 수 없는 대상 — 링크를 푼 자리가 @p list_allowed_root(링크를 푼 것) 가운데 하나의 아래 파일이 아니다. 대상은 App 로그의 글이라 지우기 전에 자리를 본다:
    로그가 저장소 밖 · 뿌리 자신 · 폴더를 적으면 묻기 전에 멈춘다(`..` 를 품은 경로도 푼 자리로 본다).
    """
    list_root = [root.resolve() for root in list_allowed_root]
    list_outside: list[str] = []
    for target in list_target:
        resolved = Path(target).resolve()
        if not any(root in resolved.parents for root in list_root) or resolved.is_dir():
            list_outside.append(target)
    return list_outside


def _remove_targets(list_target: list[str]) -> None:
    """보인 파일과 곁 .meta 를 지운다. .meta 를 먼저 지운다(App 의 `AssetImportPipeline::removeOverwriteTargets` 와 같은 차례)."""
    for target in list_target:
        Path(target + ".meta").unlink(missing_ok=True)
        Path(target).unlink(missing_ok=True)


def import_with_question(run_import: Callable[[], tuple[int, list[str]]], interactive: bool, list_allowed_root: Sequence[Path], answer: Callable[[str], bool] = _ask) -> int:
    """
    임포트하고, 덮게 될 파일이 있으면 묻고 허락받은 파일만 지운 뒤 한 번 더 돈다. @p run_import 는 (종료 코드, 덮게 될 파일).
    덮게 될 파일이 하나라도 @p list_allowed_root(산출물이 놓이는 종류 폴더들) 밖이면 묻지도 지우지도 않고 실패한다.
    """
    code, list_target = run_import()
    if not list_target:
        return code
    print(f"[import-assets] 임포트가 제 산출물이 아닌 파일 {len(list_target)}개를 덮게 되어 그 원본을 임포트하지 않았다")
    for target in list_target:
        print(f"  - {target}")
    list_outside = _find_outside_targets(list_target, list_allowed_root)
    if list_outside:
        print(f"[import-assets] FAIL — {' · '.join(map(str, list_allowed_root))} 아래 파일이 아닌 대상이 있어 지우지 않는다: {', '.join(list_outside)}")
        return ExitCode.FAILURE
    if not interactive:
        print("[import-assets] FAIL — 터미널이 아니라 묻지 않았다. 그 파일을 move-asset 으로 비키거나 지운 뒤 다시 돌리거나, 터미널에서 이 명령을 돌려 답한다")
        return ExitCode.FAILURE
    if not answer("이 파일과 곁 .meta 를 지우고 덮어 임포트할까?"):
        print("[import-assets] FAIL — 덮지 않았다")
        return ExitCode.FAILURE
    _remove_targets(list_target)
    code, list_left = run_import()
    if list_left:
        print(f"[import-assets] FAIL — 다시 돈 임포트가 새로 겹친 파일 {len(list_left)}개를 남겼다(묻지 않고 덮지 않는다): {', '.join(list_left)}")
        return ExitCode.FAILURE
    return code


class ImportAssetsCommand(Command):
    """
    App 으로 원본을 임포트한다(`--import-textures` · `--import-models` · `--import-heightfields`, `-unattended`). 임포트가 손 에셋을 덮게 되면 사람에게 묻는다.

      py -3 -m Scripts import-assets              # 세 종류 모두
      py -3 -m Scripts import-assets --models     # 고른 종류만

    App 은 묻지 않는다. 언리얼 ImportAssets 커맨드릿 · Godot `--import` 처럼 명령줄 임포트에는 대화가 없고, Windows App 은 GUI 서브시스템이라 콘솔 입력도 없다.
    App 은 덮게 될 파일(자기 정체성을 든 손 에셋)을 로그 id `AssetImportEntry.OverwriteTarget` 줄로 남기고(본문은 절대 경로) 그 원본을 임포트하지 않는다.
    이 명령이 그 목록을 보이고 덮을지 묻는다. 허락하면 보인 파일과 곁 `.meta` 만 지우고 한 번 더 돌린다. 그 실행에서 새로 겹친 파일은 묻지 않고 실패로 남긴다.
    표준 입력이 터미널이 아니면(답할 사람이 없다) 목록만 대고 실패한다. 기다리지 않는다. Git Bash(mintty)는 터미널로 보이지 않아 PowerShell · cmd 에서 돌리거나 `winpty` 를 붙인다.
    """

    name = "import-assets"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        for category in TYPES:
            parser.add_argument(f"--{category}", action="store_true", help=f"--import-{category} 만 돈다(아무것도 고르지 않으면 세 종류 모두)")
        parser.add_argument("--preset", default=RELEASE_PRESET, help=f"App 을 찾을 빌드 프리셋(기본 {RELEASE_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        bin_dir = get_bin_dir(args.preset, context.root)
        app = bin_dir / executable_name("App")
        if not app.is_file():
            print(f"[import-assets] {app} 가 없다 — 빌드한 뒤 돌린다(이 명령은 빌드하지 않는다)")
            return ExitCode.USAGE_ERROR
        list_argument = [flag(f"import-{category}", "--") for category in TYPES if getattr(args, category)] or [flag(f"import-{category}", "--") for category in TYPES]
        log_path = bin_dir.parent / "Testing" / "Logs" / "ImportAssets.log"
        log_path.parent.mkdir(parents=True, exist_ok=True)

        def run_import() -> tuple[int, list[str]]:
            log_path.unlink(missing_ok=True)   # 다시 돈 실행이 앞 실행의 줄을 읽지 않게
            result = run_process([app, *list_argument, flag("unattended"), option("log-file", log_path)], cwd=context.root)
            if not result.succeeded:
                print(f"[import-assets] App 종료 코드 {result.return_code} — 로그 {log_path}")
            return (ExitCode.PASSED if result.succeeded else ExitCode.FAILURE), read_overwrite_targets(read_log(log_path) if log_path.is_file() else "")

        # 임포트 산출물과 그것이 덮는 손 에셋은 배포 · 개발 전용 폴더에 있다(원본 폴더 `raw` 는 임포트가 쓰지 않는다)
        list_allowed_root = [context.root / folder for folder in LAYOUT.list_type_folders(context.root, AUTHORED, DEVELOPMENT)]
        return import_with_question(run_import, sys.stdin.isatty(), list_allowed_root)


# ------------------------------------------------------------------------------
# 임포트 산출물과 원본 `.meta` 산출물 표의 어긋남을 찾는다: 원본이 없는 산출물, 표에 있는데 파일이 없는 줄, 표에 없는 산출물(`ImportOutputsCommand`)
# ------------------------------------------------------------------------------
@dataclass
class Mismatches:
    list_orphan: list[str] = field(default_factory=list)                    # 원본 후보가 하나도 없는 산출물 id
    map_missing_row: dict[str, list[str]] = field(default_factory=dict)     # 원본 id → 파일이 없는 산출물 표 줄 이름
    list_unlisted: list[str] = field(default_factory=list)                  # .meta 가 있는 가장 가까운 원본의 표에 이름이 없는 산출물 id


def _has_own_identity(asset_id: str, set_present: set[str], rules: Rules) -> bool:
    """곁 .meta 를 든 파일과 건너뛰는 파일이다. 산출물 후보가 아니다."""
    return classify(asset_id, rules) != SOURCE or (asset_id + META_EXTENSION).lower() in set_present


def find_mismatches(map_text: dict[str, str | None], rules: Rules) -> Mismatches:
    """`map_text` 는 작업 트리의 에셋 id → 글(.meta · 리다이렉트 표만, 나머지는 빈 글)이다(`read_worktree_texts`)."""
    set_present = {asset_id.lower() for asset_id in map_text}
    map_meta = {}   # 원본 id(소문자) → (원본 id, 읽은 .meta)
    for asset_id, text in map_text.items():
        source_id = asset_id[:-len(META_EXTENSION)]
        if classify(asset_id, rules) == SIDECAR and classify(source_id, rules) == SOURCE and text and (meta := parse_meta(text)):
            map_meta[source_id.lower()] = (source_id, meta)
    found = Mismatches()
    for asset_id in sorted(map_text):
        list_source = [] if _has_own_identity(asset_id, set_present, rules) else list(iterate_imported_sources(asset_id, rules.list_imported))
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


class ImportOutputsCommand(Command):
    """
    임포트 산출물과 원본 `.meta` 산출물 표의 어긋남을 찾는다: 원본이 없는 산출물, 표에 있는데 파일이 없는 줄, 표에 없는 산출물.

      py -3 -m Scripts import-outputs     # 목록을 보이고 갈래마다 지울지 묻는다. 표준 입력이 터미널이 아니면(답할 사람이 없다) 알리기만 한다

    임포터는 같은 원본을 다시 임포트할 때 제 옛 산출물을 거둔다. 이 명령은 그 밖의 어긋남을 본다: 원본을 지웠거나 옮겼다, 산출물이나 원본 `.meta` 를 손으로 지우거나 고쳤다,
    산출물과 표 가운데 하나만 커밋했다. 산출물 판정은 `asset_guid.evaluate_identities` 와 같다(자기 정체성이 없고 `iterate_imported_sources` 의 원본 후보가 있는 파일).
    묻지 않고는 지우지 않는다(언리얼 리디렉터 정리 · 유니티 고아 .meta 정리도 확인을 받는다).
    """

    name = "import-outputs"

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
            if interactive and _ask("지울까?"):
                remove()
            else:
                left += len(list_line)
        print(f"[import-outputs] {'FAIL' if left else 'OK'} — 남은 어긋남 {left}건" + ("" if interactive or not left else " (터미널이 아니라 묻지 않았다)"))
        return ExitCode.FAILURE if left else ExitCode.PASSED


# ------------------------------------------------------------------------------
# 압축해 둔 임포트 원본을 날 파일로 되돌린다(`DecompressSourcesCommand`)
# ------------------------------------------------------------------------------
def restore_sources(root: Path, list_argument: Sequence[Path]) -> tuple[list[str], list[str]]:
    """@p list_argument(파일 · 폴더, @p root 기준 또는 절대 경로) 아래 임포트 원본과 glTF 의 곁 파일을 날 파일로 되돌린다. 반환은 (되돌린 파일, 문제)이고 깨진 파일은 그대로 둔다."""
    root = root.resolve()
    list_restored: list[str] = []
    list_problem: list[str] = []

    def is_source_file(path: str) -> bool:
        return LAYOUT.find_path_type(path) == SOURCE_FOLDER and (root / path).is_file()

    list_pending: list[str] = []
    for argument in list_argument:
        target = (root / argument).resolve()
        list_file = sorted(target.rglob("*")) if target.is_dir() else [target]
        list_found = [path for file in list_file if file.is_relative_to(root) and is_source_file(path := file.relative_to(root).as_posix())]
        if not list_found:
            list_problem.append(f"{argument}: 임포트 원본(`raw/` 아래 파일)이 없다")
        list_pending += list_found
    set_seen: set[str] = set()
    while list_pending:
        path = list_pending.pop(0)
        if path in set_seen:
            continue
        set_seen.add(path)
        try:
            if restore_source(root / path):
                list_restored.append(path)
        except ValueError as error:
            list_problem.append(str(error))
            continue
        if path.lower().endswith(GLTF_SUFFIXES):
            list_pending += [linked for linked in list_linked_files(path, (root / path).read_bytes()) if is_source_file(linked)]
    return list_restored, list_problem


class DecompressSourcesCommand(Command):
    """
    `App --compress-sources` 가 압축해 둔 임포트 원본(이름은 그대로, 내용만 Zstd)을 제자리에서 날 파일로 되돌린다. Blender 같은 바깥 도구는 압축본을 열지 못한다.

      py -3 -m Scripts decompress-sources Content/common/raw/models/rock.gltf   # 이 원본과 그 곁 파일(.bin · 텍스처)
      py -3 -m Scripts decompress-sources Content                               # 모든 원본

    임포터는 압축한 원본과 날 원본을 같게 읽는다(해시도 푼 바이트로 잰다). 되돌려도 다시 임포트하지 않는다. 커밋하기 전에 `App --compress-sources` 로 다시 압축한다.
    푸는 데 Python 3.14 이상이 필요하다(표준 라이브러리 compression.zstd).
    """

    name = "decompress-sources"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("paths", nargs="+", type=Path, help="원본 파일 · 폴더(저장소 기준 또는 절대 경로)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_restored, list_problem = restore_sources(context.root, args.paths)
        for path in list_restored:
            print(f"  {path}")
        for problem in list_problem:
            print(f"  - {problem}")
        print(f"[decompress-sources] {'FAIL' if list_problem else 'OK'} — 되돌린 원본 {len(list_restored)}개 · 문제 {len(list_problem)}건"
              + (". 커밋하기 전에 App --compress-sources 로 다시 압축한다" if list_restored else ""))
        return ExitCode.FAILURE if list_problem else ExitCode.PASSED
