"""
git 고정 커밋(`common/git.py` 의 `require_commit_sha` · `checkout_pin_commit`) 회귀 검사 — 태그 · 빈 값은 받지 않고, 받은 뒤 HEAD 가 고정 커밋이 아니면 멈춘다.

실행: python -X utf8 Scripts/common/tests/test_git_pin.py (CTest `Scripts.GitPin`). 임시 폴더에 원본 저장소를 만들고 네트워크는 쓰지 않는다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.fixture_files import run_fixture_git  # noqa: E402
from common.git import checkout_pin_commit, require_commit_sha, run_git_or_raise  # noqa: E402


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
