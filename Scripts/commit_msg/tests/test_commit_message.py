"""
commit_message 회귀 검사 — 커밋 메시지는 첫 줄 요약 + 본문 `원인:` → `조치:` → `결과:` → `같은 결함:` 네 단락(병합 · 되돌리기 예외).

실행: python -X utf8 Scripts/commit_msg/tests/test_commit_message.py (CTest `Scripts.CommitMessage`). 이 저장소를 읽지 않는다(경로 실행 사례는 임시 저장소에서 돈다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import HOOK_GIT_ENVIRONMENT  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.run_process import run_process  # noqa: E402
from commit_msg.commit_message import find_problems  # noqa: E402

COMMAND_FILE = Path(__file__).resolve().parents[1] / "commit_message.py"

GOOD = """HZB 전이를 그래프로 옮긴다

원인: 손 전이라 그래프가 상태를 몰랐다.
조치: XML 에 출력으로 적고 손 전이 6 곳을 지웠다.
결과: 레벨 콜백이 한 번에 낸다.
같은 결함: 손 전이 모양을 전수 검색해 0 곳.

Co-Authored-By: Someone <a@b.c>
"""


class CommitMessageTest(unittest.TestCase):
    def test_four_sections_in_order_pass(self) -> None:
        self.assertEqual([], find_problems(GOOD))

    def test_multi_line_sections_pass(self) -> None:
        message = "요약\n\n- 원인:\n  여러 줄 원인\n- 조치: 하나\n  둘\n- 결과: 됨\n- 같은 결함: 해당 없음(기능 추가)\n"
        self.assertEqual([], find_problems(message))

    def test_missing_section_is_reported(self) -> None:
        problems = find_problems("요약\n\n원인: a\n조치: b\n결과: c\n")
        self.assertTrue(any("`같은 결함:`" in problem for problem in problems))

    def test_sweep_without_count_is_reported(self) -> None:
        problems = find_problems("요약\n\n원인: a\n조치: b\n결과: c\n같은 결함: 다른 곳도 봤다\n")
        self.assertTrue(any("검색한 수" in problem for problem in problems))

    def test_unchecked_sweep_is_reported(self) -> None:
        for sweep in ("같은 결함: 다른 곳에도 있을 수 있다. 3 곳", "같은 결함: 0 곳, 나머지는 확인하지 못했다"):
            problems = find_problems(f"요약\n\n원인: a\n조치: b\n결과: c\n{sweep}\n")
            self.assertTrue(any("얼버무" in problem or "있을 수 있다" in problem for problem in problems), sweep)

    def test_subject_only_is_reported(self) -> None:
        self.assertEqual(1, len(find_problems("요약만 있다\n")))

    def test_wrong_order_is_reported(self) -> None:
        problems = find_problems("요약\n\n조치: b\n원인: a\n결과: c\n같은 결함: 0 곳\n")
        self.assertTrue(any("차례" in problem for problem in problems))

    def test_empty_section_is_reported(self) -> None:
        problems = find_problems("요약\n\n원인:\n조치: b\n결과: c\n같은 결함: 0 곳\n")
        self.assertTrue(any("빈 단락" in problem for problem in problems))

    def test_duplicated_section_is_reported(self) -> None:
        problems = find_problems("요약\n\n원인: a\n원인: a2\n조치: b\n결과: c\n같은 결함: 0 곳\n")
        self.assertTrue(any("두 번" in problem for problem in problems))

    def test_footer_and_comment_lines_do_not_count(self) -> None:
        message = "요약\n\nCo-Authored-By: x <y>\n# 원인: 주석\n"
        problems = find_problems(message)
        self.assertTrue(any("없는 단락" in problem for problem in problems))

    def test_merge_and_revert_are_exempt(self) -> None:
        for subject in ("Merge branch 'w-x'", "Revert \"y\"", "fixup! z", "squash! z"):
            self.assertEqual([], find_problems(subject + "\n"), subject)

    def test_empty_message_is_reported(self) -> None:
        self.assertEqual(["첫 줄(요약)이 비었다"], find_problems("\n\n# 주석\n"))

    def test_running_the_file_by_path_still_checks(self) -> None:
        """옛 훅은 파일 경로로 부른다. import 가 Scripts 를 찾아 검사가 돌고(맞는 글 0, 틀린 글 1), 훅은 임시 저장소에 다시 깔린다(이 저장소의 .git 은 건드리지 않는다)."""
        with tempfile.TemporaryDirectory() as name, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            repository = Path(name) / "repo"
            repository.mkdir()
            run_git_or_raise(["init", "-q"], cwd=repository)
            message = Path(name) / "message.txt"
            for text, code in ((GOOD, 0), ("요약만 있다\n", 1)):
                with self.subTest(code=code):
                    message.write_text(text, encoding="utf-8")
                    result = run_process([sys.executable, "-X", "utf8", COMMAND_FILE, message], cwd=repository)
                    self.assertEqual(result.return_code, code, result.stdout + result.stderr)
            self.assertTrue((repository / ".git" / "hooks" / "commit-msg").is_file())


if __name__ == "__main__":
    unittest.main()
