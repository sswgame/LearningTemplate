"""
Scripts/refactor/merge_namespaces.py

한 파일에 여러 번 연 `namespace sw` 블록을 하나로 합친다(판정 · 합치기는 `common/namespace_blocks.py`). 뜻이 바뀌지 않는 틈만 합치고,
남는 틈은 까닭별로 센다. 옛 바닥에서 갈라진 갈래를 합친 뒤에도 다시 돌린다. 줄 끝(CRLF)은 지킨다.

  py -3 -m Scripts merge-namespaces [--dry-run] [--list] [경로 …]   # 경로가 없으면 Source · Test
"""

from __future__ import annotations

import argparse
import collections
from pathlib import Path

from common.cpp_text import is_our_cpp
from common.exit_code import ExitCode
from common.namespace_blocks import find_gap_list, merge_text
from common.script_command import Command, CommandError, ScriptContext

BRACE_MISMATCH = "괄호 짝을 못 찾음(전처리 갈래)"


class MergeNamespacesCommand(Command):
    name = "merge-namespaces"
    help = "한 파일의 여러 `namespace sw` 블록을 하나로 합친다([--dry-run] [--list] [경로 …]) — 뜻이 바뀌는 틈은 두고 까닭별로 센다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("paths", nargs="*", help="볼 파일 · 폴더(없으면 Source · Test)")
        parser.add_argument("--dry-run", action="store_true", help="고치지 않고 수만 찍는다")
        parser.add_argument("--list", action="store_true", help="합치는 파일과 남는 틈의 파일 · 까닭을 모두 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root.resolve()
        list_root = [(root / path).resolve() for path in args.paths] or [root / "Source", root / "Test"]
        list_file = sorted({file for start in list_root for file in ([start] if start.is_file() else start.rglob("*"))})
        counts: collections.Counter[str] = collections.Counter()
        gap_reasons: collections.Counter[str] = collections.Counter()
        file_reasons: collections.Counter[str] = collections.Counter()
        merged_gaps = 0
        for file in list_file:
            relative = file.relative_to(root).as_posix()
            if is_our_cpp(relative) is False:
                continue
            raw = file.read_bytes().decode("utf-8")
            text = raw.replace("\r\n", "\n")
            list_gap = find_gap_list(text)
            if list_gap is None:
                if text.count("namespace sw") > 2:   # 블록 하나는 여는 줄 · 닫는 주석 둘이다
                    counts["못 합침"] += 1
                    file_reasons[BRACE_MISMATCH] += 1
                    if args.list:
                        print(f"  못 합침: {relative}: {BRACE_MISMATCH}")
                continue
            if not list_gap:
                continue
            try:
                merged, merged_count = merge_text(text)
            except ValueError as error:
                raise CommandError(f"{relative}: {error}") from error
            left = [gap.reason for gap in find_gap_list(merged) or []]
            merged_gaps += merged_count
            gap_reasons.update(left)
            file_reasons.update(set(left))
            state = "못 합침" if merged_count == 0 else "일부" if left else "전부"
            counts[state] += 1
            if args.list:
                print(f"  {state}: {relative}: 합침 {merged_count}, 남음 {dict(collections.Counter(left))}")
            if merged_count and args.dry_run is False:
                file.write_bytes((merged.replace("\n", "\r\n") if "\r\n" in raw else merged).encode("utf-8"))
        print(f"[merge-namespaces] 블록이 여럿인 파일 {sum(counts.values())}: 전부 합침 {counts['전부']}, 일부 {counts['일부']}, 못 합침 {counts['못 합침']}"
              f" — 합친 틈 {merged_gaps}{' (dry-run)' if args.dry_run else ''}")
        for reason, count in file_reasons.most_common():
            print(f"  남는 까닭 '{reason}': 파일 {count}, 틈 {gap_reasons[reason]}")
        return ExitCode.PASSED
