"""
커밋 훅 범위(`lint_scope`) — 일부만 스테이지한 파일을 찾는다(`list_staged_with_unstaged_changes`). 병합 중이면 손으로 푼 충돌만 본다.
표가 바뀌면 바뀐 줄이 닿는 파일만 더한다(`LintRule.find_table_reach`).

실행: python -X utf8 Scripts/lint/tests/test_lint_scope.py (CTest `Scripts.LintScope`). 임시 저장소에서 git 을 띄운다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import HOOK_GIT_ENVIRONMENT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from lint.lint_rule import LintRule  # noqa: E402
from lint.lint_scope import (clear_read_cache, get_repo_digest, list_repo_files, list_repo_folders, list_staged_with_unstaged_changes, make_staged_scope,  # noqa: E402
                             read_checkout_changes)
from lint.rules.naming_words.naming_words import NamingWordsRule  # noqa: E402


class StagedWithUnstagedChangesTest(unittest.TestCase):
    def test_finds_staged_file_with_more_working_tree_changes(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def git(*list_argument: str) -> None:
                run_fixture_git(root, *list_argument)

            git("init", "-q", "-b", "main")
            for name in ("a.txt", "b.txt", "c.txt"):
                (root / name).write_text("1\n", encoding="utf-8")
            git("add", ".")
            git("commit", "-qm", "base")
            (root / "a.txt").write_text("2\n", encoding="utf-8")
            (root / "b.txt").write_text("2\n", encoding="utf-8")
            git("add", "a.txt", "b.txt")
            (root / "b.txt").write_text("3\n", encoding="utf-8")   # 스테이지 뒤 또 고친 파일
            (root / "c.txt").write_text("2\n", encoding="utf-8")   # 스테이지하지 않은 파일은 커밋에 들지 않아 상관없다
            scope = make_staged_scope(root)
            self.assertEqual(scope.list_file, ("a.txt", "b.txt"))
            self.assertEqual(list_staged_with_unstaged_changes(root, scope), ["b.txt"])
            git("add", "b.txt")
            self.assertEqual(list_staged_with_unstaged_changes(root, make_staged_scope(root)), [])

    def test_repo_folders_and_digest_follow_the_file_list(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            run_fixture_git(root, "init", "-q", "-b", "main")
            for name in ("top.txt", "a/b/c/deep.txt", "a/b/near.txt", "a/side.txt"):
                write_fixture_file(root / name, "1\n")
            make_staged_scope(root)   # 목록 캐시를 지금 트리로
            self.assertEqual(list_repo_folders(root), {"a", "a/b", "a/b/c"})
            digest = get_repo_digest(root)
            write_fixture_file(root / "d/new.txt", "1\n")
            make_staged_scope(root)
            self.assertEqual(list_repo_folders(root), {"a", "a/b", "a/b/c", "d"})
            self.assertNotEqual(get_repo_digest(root), digest, "파일이 늘면 목록 지문이 바뀐다")


class MergeScopeTest(unittest.TestCase):
    def test_only_hand_resolved_files_remain(self) -> None:
        """임시 저장소에서 양쪽이 고친 파일 · 한쪽만 고친 파일 · 한쪽이 지운 파일 · 새 파일을 섞어 병합하고, 손으로 푼 충돌만 남는지 본다."""
        def git(root: Path, *list_argument: str) -> None:
            run_fixture_git(root, *list_argument, check=list_argument[0] != "merge")   # 충돌 난 병합은 0 이 아니다

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            git(root, "init", "-q", "-b", "main")
            for name in ("a", "b", "c"):
                (root / f"{name}.txt").write_text(f"{name}\n", encoding="utf-8")
            git(root, "add", ".")
            git(root, "commit", "-qm", "base")
            git(root, "checkout", "-qb", "side")
            (root / "b.txt").write_text("b side\n", encoding="utf-8")
            (root / "c.txt").write_text("c side\n", encoding="utf-8")
            (root / "n.txt").write_text("n\n", encoding="utf-8")
            git(root, "add", ".")
            git(root, "commit", "-qm", "side")
            git(root, "checkout", "-q", "main")
            (root / "c.txt").write_text("c main\n", encoding="utf-8")
            git(root, "rm", "-q", "a.txt")
            git(root, "commit", "-qam", "main")
            git(root, "merge", "-q", "side")
            (root / "c.txt").write_text("c merged\n", encoding="utf-8")
            git(root, "add", "c.txt")
            with mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):   # 커밋 훅 안에서 돌아도 임시 저장소를 본다
                scope = make_staged_scope(root)
        self.assertEqual((scope.list_file, scope.list_removed), (("c.txt",), ()))


class ProbeRule(LintRule):
    id = "probe-rule"
    group = "래칫"
    blocks = why_not_type = "테스트"
    tables = ("Baseline",)


class ProbeExceptionRule(LintRule):
    id = "probe-exception"
    group = "모양"
    blocks = why_not_type = "테스트"
    tables = ("",)


class TableReachTest(unittest.TestCase):
    def test_changed_table_rows_reach_only_their_files(self) -> None:
        """기준선 줄 · 이름 이력의 옛 이름이 바뀌면 그 줄이 닿는 파일만, 가를 수 없으면 None(저장소 전체)."""
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)

            def git(*list_argument: str) -> None:
                run_fixture_git(root, *list_argument)

            def write(relative: str, value: object) -> None:
                write_fixture_file(root / relative, value if isinstance(value, str) else json.dumps(value))
                for cached in (list_repo_files, read_checkout_changes):
                    cached.cache_clear()
                clear_read_cache()

            baseline = "Scripts/lint/rules/probe_rule/ProbeRuleBaseline.json"
            banned = "Config/Lint/NamingWordsBannedNames.json"
            git("init", "-q", "-b", "main")
            write(baseline, {"_comment": "t", "_files": {"a.h": {"k": 1}, "b.h": {"k": 1}, "gone.h": {"k": 1}}})
            write(banned, {"_comment": "t", "_bannedNames": {"OldA": "NewA", "OldB": "NewB"}})
            write("a.h", "int x;\n")
            write("b.h", "int OldC;\n")
            write("Old/OldD.h", "int y;\n")
            git("add", ".")
            git("commit", "-qm", "base")
            rule = ProbeRule(root)
            write(baseline, {"_comment": "t", "_files": {"a.h": {"k": 0}, "b.h": {"k": 1}}})
            self.assertEqual(rule.find_table_reach(baseline), ["a.h"], "낮춘 줄의 파일만, 지운 없는 파일의 줄은 닿지 않는다")
            write(baseline, {"_comment": "t", "_files": {"a.h": {"k": 1}, "b.h": {"k": 1}, "new.h": {"k": 1}}})
            self.assertIsNone(rule.find_table_reach(baseline), "없는 파일의 줄이 생기면 저장소 전체")

            names = NamingWordsRule(root)
            write("c.h", "int OldC;\n")   # 새 파일(스테이지 밖 작업 트리)도 찾는다
            write(banned, {"_comment": "t", "_bannedNames": {"OldA": "NewA", "OldC": "NewC", "OldD": "NewD", "OldB": "NewB"}})
            self.assertEqual(names.find_table_reach(banned), [banned, "Old/OldD.h", "b.h", "c.h"], "더한 옛 이름이 글 · 경로에 든 파일(표 자신은 규칙이 고르지 않는다)")
            write(banned, {"_comment": "t", "_bannedNames": {"OldB": "NewB", "OldA": "NewA"}})
            self.assertIsNone(names.find_table_reach(banned), "남은 이름의 차례가 바뀌면 저장소 전체")

            exceptions = ProbeExceptionRule(root)
            table = exceptions.get_table()
            write(table, {"_comment": "t", "_names": {"OldName": "까닭"}, "_paths": {"a.h": "까닭", "gone/x.h": "까닭"}})
            git("add", ".")
            git("commit", "-qm", "exceptions")
            write(table, {"_comment": "t", "_names": {"OldName": "까닭"}, "_paths": {"a.h": "까닭"}})
            self.assertEqual(exceptions.find_table_reach(table), [], "지운 파일의 경로 줄은 닿을 파일이 없다")
            write(table, {"_comment": "t", "_names": {}, "_paths": {"a.h": "까닭", "gone/x.h": "까닭"}})
            self.assertIsNone(exceptions.find_table_reach(table), "지운 이름 줄은 그 이름을 쓰던 파일을 모르니 저장소 전체")


if __name__ == "__main__":
    unittest.main()
