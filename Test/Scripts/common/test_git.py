"""
git 부르기(`common/git.py`)와 환경 변수 떼기(`common/__init__.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_git.py (CTest `Scripts.Git`). 임시 폴더에 저장소를 만들고 네트워크는 쓰지 않는다.
"""

from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

import common  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import (checkout_pin_commit, list_changed_files, list_tracked_files, list_tree_changes, make_hook_environment, move_tracked_file,  # noqa: E402
                        read_head_commit, require_commit_sha, run_git_or_raise, search_tracked_files)


# git 저장소 환경 변수 떼기(`common/__init__.py`) — 떼는 이름이 git 의 `rev-parse --local-env-vars` 와 같고, 커밋 훅 환경은 떼어 둔 값을 되돌린다.
# `common.git` 의 질문 함수(sha · 추적 파일 · 바뀐 파일 · grep · mv)는 임시 저장소에서 본다.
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


# git 고정 커밋(`common/git.py` 의 `require_commit_sha` · `checkout_pin_commit`) 회귀 검사 — 태그 · 빈 값은 받지 않고, 받은 뒤 HEAD 가 고정 커밋이 아니면 멈춘다.
class GitPinTest(unittest.TestCase):
    def test_commit_must_be_a_full_sha(self) -> None:
        self.assertEqual(require_commit_sha("ABCDEF0123456789abcdef0123456789ABCDEF01 ", "Test"), "abcdef0123456789abcdef0123456789abcdef01")
        for value in (None, "", "6.0.13", "main", "abc123", "g" * 40):
            with self.assertRaises(RuntimeError, msg=repr(value)):
                require_commit_sha(value, "Test")

    def test_fetch_by_commit_and_check_head(self) -> None:
        with tempfile.TemporaryDirectory(prefix="swgitpin-") as folder:
            source, clone = Path(folder) / "source", Path(folder) / "clone"
            run_git_or_raise(["init", "-q", str(source)])
            run_git_or_raise(["-C", str(source), "config", "uploadpack.allowReachableSHA1InWant", "true"])
            list_commit = []
            for index in range(2):
                (source / "a.txt").write_text(str(index), encoding="utf-8")
                run_git_or_raise(["-C", str(source), "add", "a.txt"])
                run_fixture_git(source, "commit", "-q", "--no-verify", "-m", str(index))
                list_commit.append(run_git_or_raise(["-C", str(source), "rev-parse", "HEAD"]).strip())

            run_git_or_raise(["init", "-q", str(clone)])
            run_git_or_raise(["-C", str(clone), "remote", "add", "origin", source.as_uri()])
            checkout_pin_commit(clone, list_commit[0], shallow=True)   # 끝 커밋이 아닌 앞 커밋도 sha 로 받는다
            self.assertEqual((clone / "a.txt").read_text(encoding="utf-8"), "0")
            checkout_pin_commit(clone, list_commit[0], shallow=True)   # 이미 맞으면 그대로
            with self.assertRaises(RuntimeError):
                checkout_pin_commit(clone, "0" * 40, shallow=True)   # 원본에 없는 커밋

            run_git_or_raise(["-C", str(clone), "config", "core.autocrlf", "false"])
            (clone / "a.txt").write_bytes(b"line\n")
            run_git_or_raise(["-C", str(clone), "add", "a.txt"])
            run_fixture_git(clone, "commit", "-q", "--no-verify", "-m", "line")
            (clone / "a.txt").write_bytes(b"line\r\n")
            checkout_pin_commit(clone, list_commit[0], shallow=True)   # 줄 끝만 다른 파일은 옮기기를 막지 않는다
            self.assertEqual((clone / "a.txt").read_text(encoding="utf-8"), "0")
            run_git_or_raise(["-C", str(clone), "fetch", "-q", "origin", list_commit[1]])
            (clone / "a.txt").write_bytes(b"edited")
            with self.assertRaises(RuntimeError):
                checkout_pin_commit(clone, list_commit[1], shallow=True)   # 내용이 바뀐 파일은 덮어쓰지 않는다
            self.assertEqual((clone / "a.txt").read_text(encoding="utf-8"), "edited")


if __name__ == "__main__":
    unittest.main()
