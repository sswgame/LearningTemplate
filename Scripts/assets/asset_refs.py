"""
Scripts/assets/asset_refs.py

작업 트리의 에셋 참조를 보는 명령 — 칸 읽기 · 풀기는 `asset_reference_scan.py`, 린트 갈래는 `lint/rules/assets.py` 의 `references` 다.
"""

from __future__ import annotations

import argparse

from common.command import Command, ScriptContext
from common.exit_code import ExitCode
from assets.asset_reference_scan import find_working_tree_reference_problems


class AssetRefsCommand(Command):
    name = "asset-refs"
    help = "작업 트리의 에셋 참조가 모두 있는지 본다(커밋 전 검사 · App --check-asset-refs 와 같은 칸 목록)"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_problem = find_working_tree_reference_problems(context.root)
        for problem in list_problem:
            print(f"  - {problem}")
        print(f"[AssetReferences] {'FAIL' if list_problem else 'OK'} — 끊어진 참조 {len(list_problem)}건")
        return ExitCode.FAILURE if list_problem else ExitCode.PASSED
