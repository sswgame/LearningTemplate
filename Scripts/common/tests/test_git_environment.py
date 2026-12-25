"""
git 저장소 환경 변수 떼기(`common/__init__.py`) — 떼는 이름이 git 의 `rev-parse --local-env-vars` 와 같고, 커밋 훅 환경은 떼어 둔 값을 되돌린다.
`common.git` 의 질문 함수(sha · 추적 파일 · 바뀐 파일 · grep · mv)는 임시 저장소에서 본다.

실행: python -X utf8 Scripts/common/tests/test_git_environment.py (CTest `Scripts.GitEnvironment`).
"""

from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

import common  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import (list_changed_files, list_tracked_files, list_tree_changes, make_hook_environment, move_tracked_file, read_head_commit,  # noqa: E402
                        run_git_or_raise, search_tracked_files)


class GitEnvironmentTest(unittest.TestCase):
    def test_names_match_git(self) -> None:
        self.assertEqual(set(run_git_or_raise(["rev-parse", "--local-env-vars"]).split()), set(common.REPOSITORY_ENVIRONMENT_NAMES))

    def test_read_only_git_takes_no_index_lock(self) -> None:
        self.assertEqual(os.environ["GIT_OPTIONAL_LOCKS"], "0")
        self.assertEqual(make_hook_environment()["GIT_OPTIONAL_LOCKS"], "0")

    def test_hook_environment_keeps_removed_names(self) -> None:
        self.assertFalse(any(name in os.environ for name in common.REPOSITORY_ENVIRONMENT_NAMES))
        common.HOOK_GIT_ENVIRONMENT["GIT_INDEX_FILE"] = "x/index"
        try:
            self.assertEqual(make_hook_environment()["GIT_INDEX_FILE"], "x/index")
            self.assertNotIn("GIT_INDEX_FILE", os.environ)
        finally:
            del common.HOOK_GIT_ENVIRONMENT["GIT_INDEX_FILE"]


class GitQueryTest(unittest.TestCase):
    """`common.git` 의 질문 함수 — 한글 경로가 따옴표 없이 나오고, 맞는 줄 없는 grep 은 빈 글이다."""

    def test_queries_on_a_scratch_repository(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            write_fixture_file(root / "가.txt", "a\n")
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "-m", "a")
            first = read_head_commit(root)
            self.assertEqual(list_tracked_files(root), ["가.txt"])
            self.assertEqual(search_tracked_files(root, "-l", "없는글"), "")
            move_tracked_file(root, "가.txt", "새/나.txt")
            run_fixture_git(root, "commit", "-q", "-m", "b")
            self.assertEqual(sorted(list_changed_files(root, first, "HEAD")), ["가.txt", "새/나.txt"])
            self.assertEqual(list_changed_files(root, first, "HEAD", diff_filter="A"), ["새/나.txt"])
            self.assertEqual(list_tree_changes(root), [])
            write_fixture_file(root / "새/나.txt", "b\n")
            write_fixture_file(root / "notes/new.txt", "c\n")
            self.assertEqual(len(list_tree_changes(root)), 2)   # 고친 파일과 새 파일
            self.assertEqual(list_tree_changes(root, "notes", "없는 폴더"), ["?? notes/"])
            with self.assertRaises(RuntimeError):
                search_tracked_files(root, "--없는-옵션")


if __name__ == "__main__":
    unittest.main()
