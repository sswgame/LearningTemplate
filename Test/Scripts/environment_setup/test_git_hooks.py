"""
git_hooks 회귀 검사: 워크트리(`.git` 이 파일이다)에서 돌린 setup 도 공통 .git 의 hooks 에 훅을 깔고, git 밖 폴더는 깔지 않는다.

실행: python -X utf8 Test/Scripts/environment_setup/test_git_hooks.py. 임시 저장소와 그 워크트리만 쓴다(이 저장소의 .git 은 건드리지 않는다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import HOOK_GIT_ENVIRONMENT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from environment_setup.git_hooks import install_pre_commit_hook  # noqa: E402

HOOK_NAMES = ("pre-commit", "pre-merge-commit", "commit-msg", "pre-push", "post-checkout")


class GitHooksTest(unittest.TestCase):
    def test_worktree_hooks_go_to_the_common_hooks_folder(self) -> None:
        with tempfile.TemporaryDirectory() as name, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):   # 커밋 훅 안에서 돌아도 임시 저장소를 본다
            main = Path(name) / "main"
            main.mkdir()

            run_fixture_git(main, "init", "-q", "-b", "main")
            write_fixture_file(main / "a.txt", "a\n")
            run_fixture_git(main, "add", ".")
            run_fixture_git(main, "commit", "-qm", "base")
            worktree = Path(name) / "wt"
            run_fixture_git(main, "worktree", "add", "-q", "-b", "side", str(worktree))
            self.assertTrue((worktree / ".git").is_file())
            self.assertTrue(install_pre_commit_hook(worktree))
            for hook in HOOK_NAMES:
                with self.subTest(hook=hook):
                    self.assertTrue((main / ".git" / "hooks" / hook).is_file())
            self.assertFalse(install_pre_commit_hook(Path(name) / "outside"))


if __name__ == "__main__":
    unittest.main()
