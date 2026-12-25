"""
커밋 훅 읽기 한도(`lint.find_read_bound_problems`)가 세는 git 블롭 읽기 — `cat-file --batch` 표준 입력의 `<판>:<경로>` 줄과 `show <판>:<경로>`.
판정을 기억하는 규칙(`LintRule.remember`)의 읽기와 사실 저장(`index_cache.FactsStore`)에서 읽은 줄도 센다.

실행: python -X utf8 Scripts/lint/tests/test_lint_blob_reads.py (CTest `Scripts.LintBlobReads`). 임시 저장소에서 규칙 하나를 돌린다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from typing import Mapping
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from lint import lint  # noqa: E402
from lint.index_cache import open_facts  # noqa: E402
from lint.lint import find_read_bound_problems, list_blob_reads  # noqa: E402
from lint.lint_rule import LintRule  # noqa: E402
from lint.lint_scope import LintScope  # noqa: E402


class OutsideReadRule(LintRule):
    """기억하는 판정 안에서 스테이지 밖 파일을 읽는다."""
    id, group, blocks, why_not_type = "outside-read", "모양", "x", "y"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        return self.remember(scope, "", (), lambda: [(self.root / "docs/other.md").read_text(encoding="utf-8")][:0])


class FactsReadRule(LintRule):
    """요약 대신 @p list_want 의 사실을 읽는다."""
    id, group, blocks, why_not_type = "facts-read", "모양", "x", "y"
    list_want: tuple[str, ...] = ()

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        open_facts(self.root, self.id, [], ["Source/a.h", "docs/other.md"], lambda _, text: text, want=self.list_want)
        return []


class BlobReadsTest(unittest.TestCase):
    def test_batch_input_lines_are_reads(self) -> None:
        self.assertEqual(list_blob_reads(["C:/Git/git.exe", "cat-file", "--batch"], b":Content/a.xml\nHEAD:Content/b.xml\n"),
                         [("", "Content/a.xml"), ("HEAD", "Content/b.xml")])

    def test_batch_check_and_other_commands_read_nothing(self) -> None:
        self.assertEqual(list_blob_reads(["git", "cat-file", "--batch-check"], b"HEAD:Content/a.xml\n"), [])
        self.assertEqual(list_blob_reads(["git", "ls-files", "-z"], None), [])
        self.assertEqual(list_blob_reads(["clang-format", "show"], None), [])

    def test_show_names_its_blob(self) -> None:
        self.assertEqual(list_blob_reads(["git", "show", "--no-patch", "HEAD:Scripts/lint/lint_rule.py"], None), [("HEAD", "Scripts/lint/lint_rule.py")])

    def test_remembered_result_does_not_hide_reads(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            for name in ("Source/a.h", "docs/other.md"):
                write_fixture_file(root / name, "1\n")
            rule = OutsideReadRule(root)
            rule.evaluate(LintScope(("Source/a.h",), (), False), {})   # 앞선 커밋 훅이 남긴 기억
            with mock.patch.object(lint, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint, "list_probe_files", return_value=["Source/a.h"]):
                list_problem = find_read_bound_problems(root)
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("docs/other.md", list_problem[0])

    def test_facts_rows_are_bounded(self) -> None:
        """사실 저장은 `open` 을 거치지 않으니 읽은 줄을 센다. 스테이지 파일(이나 그 짝) 하나까지다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            for name in ("Source/a.h", "docs/other.md"):
                write_fixture_file(root / name, "1\n")
            rule = FactsReadRule(root)
            for list_want, count in ((("Source/a.h",), 0), (("Source/a.h", "docs/other.md"), 1)):
                rule.list_want = list_want
                with mock.patch.object(lint, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint, "list_probe_files", return_value=["Source/a.h"]):
                    list_problem = find_read_bound_problems(root)
                self.assertEqual(len(list_problem), count, list_problem)
        self.assertIn("2 줄", list_problem[0])


if __name__ == "__main__":
    unittest.main()
