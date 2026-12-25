"""
Scripts/assets/sort_pack_manifest.py

팩 매니페스트(`<도메인>.pack.xml`)의 `<Data>` 줄을 owner(없으면 앞) · kind 순으로 맞춘다. 차례는 `assets/pack_manifest.py` 가 정한다.

  py -3 -m Scripts sort-pack-manifest     # Content 의 매니페스트 모두를 제자리에서(병합으로 섞인 줄도 이것으로 고친다)
"""

from __future__ import annotations

import argparse
from pathlib import Path

from assets.pack_manifest import MANIFEST_SUFFIX, sort_data_lines
from common.git import list_tracked_files
from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode


class SortPackManifestCommand(Command):
    name = "sort-pack-manifest"
    help = "팩 매니페스트(*.pack.xml)의 <Data> 줄을 owner(없으면 앞) · kind 순으로 다시 놓는다"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        for path in list_tracked_files(context.root, "Content"):
            if not path.endswith(MANIFEST_SUFFIX):
                continue
            file = Path(context.root) / path
            text = file.read_bytes().decode("utf-8")
            if (result := sort_data_lines(text)) != text:
                file.write_bytes(result.encode("utf-8"))
                print(f"[sort-pack-manifest] {path}")
        return ExitCode.PASSED
