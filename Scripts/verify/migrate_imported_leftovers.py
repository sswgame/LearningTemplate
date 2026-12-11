#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/migrate_imported_leftovers.py

임포트 산출물이 파생 뿌리(`Derived/Imported/`, id `imported/`)로 옮기기 전에 옛 자리에 쓴 것을 한 번 거둔다(일회용 이전 명령).
지금 임포터는 옛 자리에 쓰지 않는다. 그런데 이미 임포트한 체크아웃에는 옛 산출물이 추적 안 된 파일로 남는다. 쿠커는 그것을 사람이 적는 파일로 모아
정체성 없음(PackCookNoIdentity)으로 지고, 기동 색인은 MissingMeta · MissingHeader 를 남긴다. `.gitignore` 의 옛 무시 줄은 지워 남은 파일이 드러난다.

거두는 것(추적하지 않는 파일만, `git ls-files --others --exclude-standard`):
  Content/**/{models,textures,heightfields,outfitatlases,visemes}/**   옛 산출물 자리(손으로 두는 파일은 추적되어 있어 걸리지 않고, 곁 파일 .bonelod.xml · .mirrortable.xml 은 빼낸다)
  Content/**/voice/import.stamp                                     옛 립싱크 스탬프
  Content_Raw/**/import.stamp · Content_Raw/**/import.*.stamp       옛 임포트 스탬프(장부는 파생 뿌리로 옮겼다)

  py -3 -m Scripts migrate-imported-leftovers --plan   # 지울 것을 찍기만 한다
  py -3 -m Scripts migrate-imported-leftovers          # 지운다(지우지 못한 것이 있으면 1). 지운 뒤 `--import-*` 로 다시 임포트한다
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path, PurePosixPath

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.git import run_git_or_raise

OLD_OUTPUT_FOLDERS = frozenset({"models", "textures", "heightfields", "outfitatlases", "visemes"})
OLD_DIGEST_FILE = re.compile(r"import(\.[^/]+)?\.stamp")
# 옛 산출물 폴더에 손으로 쓰는 곁 파일(Skeleton::makeSidePath) — 아직 커밋하지 않았어도 사람이 쓴 것이라 지우지 않는다
HAND_WRITTEN_SUFFIXES = (".bonelod.xml", ".mirrortable.xml")


def is_old_output(path: str) -> bool:
    """@p path(저장소 기준 `/` 경로)가 옛 자리 산출물 · 스탬프 꼴인가."""
    parts = PurePosixPath(path).parts
    if len(parts) < 2:
        return False
    if parts[0] == "Content_Raw":
        return OLD_DIGEST_FILE.fullmatch(parts[-1]) is not None
    if parts[0] != "Content":
        return False
    if parts[-1] == "import.stamp" and len(parts) >= 3 and parts[-2] == "voice":
        return True
    return any(part in OLD_OUTPUT_FOLDERS for part in parts[1:-1]) and not parts[-1].endswith(HAND_WRITTEN_SUFFIXES)


def find_leftovers(root: Path) -> list[str]:
    """@p root(저장소 작업 트리)에서 추적하지 않는 옛 산출물 · 스탬프."""
    listed = run_git_or_raise(["ls-files", "-z", "--others", "--exclude-standard", "--", "Content", "Content_Raw"], cwd=root)
    return sorted(path for path in listed.split("\0") if path and is_old_output(path))


class MigrateImportedLeftoversCommand(Command):
    name = "migrate-imported-leftovers"
    help = "파생 뿌리 이전 전에 옛 자리(Content/**/models · textures …, Content_Raw/**/import.stamp)에 쓴 추적 안 된 임포트 산출물을 한 번 거둔다 — --plan 은 찍기만"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--plan", action="store_true", help="지울 것을 찍기만 한다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        failed = 0
        list_leftover = find_leftovers(root)
        for path in list_leftover:
            if args.plan:
                print(f"[{self.name}] 지울 것: {path}")
                continue
            try:
                (root / path).unlink(missing_ok=True)
            except OSError as error:
                failed += 1
                print(f"[{self.name}] 못 지웠다: {path} — {error}")
        print(f"[{self.name}] {'찾은' if args.plan else '지운'} 옛 산출물 {len(list_leftover) - failed} 개, 못 지운 것 {failed} 개")
        return ExitCode.FAILURE if failed else ExitCode.PASSED
