"""
Scripts/assets/import_assets.py

App 으로 원본을 임포트한다(`--import-textures` · `--import-models` · `--import-heightfields`, `-unattended`). 임포트가 손 에셋을 덮게 되면 사람에게 묻는다.

  py -3 -m Scripts import-assets              # 세 종류 모두
  py -3 -m Scripts import-assets --models     # 고른 종류만

App 은 묻지 않는다. 언리얼 ImportAssets 커맨드릿 · Godot `--import` 처럼 명령줄 임포트에는 대화가 없고, Windows App 은 GUI 서브시스템이라 콘솔 입력도 없다.
App 은 덮게 될 파일(자기 정체성을 든 손 에셋)을 로그 id `AssetImportEntry.OverwriteTarget` 줄로 남기고(본문은 절대 경로) 그 원본을 임포트하지 않는다.
이 명령이 그 목록을 보이고 덮을지 묻는다. 허락하면 보인 파일과 곁 `.meta` 만 지우고 한 번 더 돌린다. 그 실행에서 새로 겹친 파일은 묻지 않고 실패로 남긴다.
표준 입력이 터미널이 아니면(답할 사람이 없다) 목록만 대고 실패한다. 기다리지 않는다. Git Bash(mintty)는 터미널로 보이지 않아 PowerShell · cmd 에서 돌리거나 `winpty` 를 붙인다.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path
from typing import Callable, Sequence

from common.app_arguments import flag, option
from common.content_roots import AUTHORED, DEVELOPMENT
from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.host_platform import executable_name
from common.log_lines import parse_log, read_log
from common.project_paths import get_bin_dir
from common.project_constants import RELEASE_PRESET
from common.run_process import run_process
from assets.asset_guid import LAYOUT
from assets.import_outputs import ask

OVERWRITE_TARGET_ID = "AssetImportEntry.OverwriteTarget"
KINDS = ("textures", "models", "heightfields")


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


def import_with_question(run_import: Callable[[], tuple[int, list[str]]], interactive: bool, list_allowed_root: Sequence[Path], answer: Callable[[str], bool] = ask) -> int:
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
    name = "import-assets"
    help = "App 으로 원본을 임포트하고, 손 에셋을 덮게 되면 목록을 보이고 덮을지 묻는다(터미널이 아니면 목록만 대고 실패한다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        for kind in KINDS:
            parser.add_argument(f"--{kind}", action="store_true", help=f"--import-{kind} 만 돈다(아무것도 고르지 않으면 세 종류 모두)")
        parser.add_argument("--preset", default=RELEASE_PRESET, help=f"App 을 찾을 빌드 프리셋(기본 {RELEASE_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        bin_dir = get_bin_dir(args.preset, context.root)
        app = bin_dir / executable_name("App")
        if not app.is_file():
            print(f"[import-assets] {app} 가 없다 — 빌드한 뒤 돌린다(이 명령은 빌드하지 않는다)")
            return ExitCode.USAGE_ERROR
        list_argument = [flag(f"import-{kind}", "--") for kind in KINDS if getattr(args, kind)] or [flag(f"import-{kind}", "--") for kind in KINDS]
        log_path = bin_dir.parent / "Testing" / "Logs" / "ImportAssets.log"
        log_path.parent.mkdir(parents=True, exist_ok=True)

        def run_import() -> tuple[int, list[str]]:
            log_path.unlink(missing_ok=True)   # 다시 돈 실행이 앞 실행의 줄을 읽지 않게
            result = run_process([app, *list_argument, flag("unattended"), option("log-file", log_path)], cwd=context.root)
            if not result.succeeded:
                print(f"[import-assets] App 종료 코드 {result.return_code} — 로그 {log_path}")
            return (ExitCode.PASSED if result.succeeded else ExitCode.FAILURE), read_overwrite_targets(read_log(log_path) if log_path.is_file() else "")

        # 임포트 산출물과 그것이 덮는 손 에셋은 배포 · 개발 전용 폴더에 있다(원본 폴더 `raw` 는 임포트가 쓰지 않는다)
        list_allowed_root = [context.root / folder for folder in LAYOUT.list_kind_folders(context.root, AUTHORED, DEVELOPMENT)]
        return import_with_question(run_import, sys.stdin.isatty(), list_allowed_root)
