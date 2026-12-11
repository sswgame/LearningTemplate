"""
Scripts/assets/asset_ids.py

에셋 정체성(GUID) 명령 — 판정 · 고치기는 `asset_guid.py`, 린트 갈래는 `lint/rules/assets.py` 의 `identity` 다.

  py -3 -m Scripts asset-ids              # 작업 트리 검사(결함을 찍는다)
  py -3 -m Scripts asset-ids --fix        # 없는 GUID 를 만들고, 짝 잃은 .meta 를 다시 붙이고, 복사본에 새 GUID 를 준다
  py -3 -m Scripts asset-ids --redirect <지울 id> <남길 id>  # 두 에셋을 합친다 — 지울 쪽 참조가 남길 쪽으로 풀리는 줄을 리다이렉트 표에 적는다
"""

from __future__ import annotations

import argparse

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from assets.asset_guid import CONTENT_FOLDER, collect_issues, fix_worktree, list_worktree_ids, load_rules, read_worktree_texts, redirect_identity


class AssetIdsCommand(Command):
    name = "asset-ids"
    help = "에셋 정체성(GUID — 우리 형식 글의 머리 <?asset guid?> · 원본 곁 .meta) 검사, --fix 로 없는 GUID 만들기 · 짝 잃은 .meta 다시 붙이기 · 복사본 새 GUID"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--fix", action="store_true", help="없는 GUID 를 만들고, 짝 잃은 .meta 를 다시 붙이고, 복사본에 새 GUID 를 준다")
        parser.add_argument("--redirect", nargs=2, metavar=("지울_id", "남길_id"), help="지울 에셋을 가리키던 참조가 남길 에셋으로 풀리는 줄을 리다이렉트 표에 적는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        project_root = context.root
        if args.redirect:
            table_id = redirect_identity(project_root, *args.redirect)
            print(f"[asset-ids] {CONTENT_FOLDER}/{table_id} 에 정체성 대체 줄을 적었다 — 이제 '{args.redirect[0]}' 를 지운다")
            return ExitCode.PASSED
        if args.fix:
            left = fix_worktree(project_root)
            print(f"[asset-ids] {'FAIL' if left else 'OK'} — 남은 결함 {left}건")
            return ExitCode.FAILURE if left else ExitCode.PASSED
        rules = load_rules(project_root)
        list_issue, map_guid = collect_issues(read_worktree_texts(project_root, list_worktree_ids(project_root), rules), rules)
        for issue in list_issue:
            print(f"  - {issue}")
        print(f"[asset-ids] {'FAIL' if list_issue else 'OK'} — 정체성 {len(map_guid)}개, 결함 {len(list_issue)}건")
        return ExitCode.FAILURE if list_issue else ExitCode.PASSED
