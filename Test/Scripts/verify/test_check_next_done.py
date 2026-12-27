"""
check-next-done 회귀 검사 — 꼬리말이 가리킨 줄이 그대로면 남은 것이고, 지웠거나 고쳐 쓴 줄은 지나간다. 맞는 줄이 하나가 아니면 알리기만 한다.

실행: python -X utf8 Test/Scripts/verify/test_check_next_done.py (CTest `Scripts.CheckNextDone`). git 은 읽기 실패 케이스 하나만 임시 저장소에 띄운다.
"""

from __future__ import annotations

import argparse
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.script_command import CommandError, ScriptContext  # noqa: E402
from verify.check_next_done import NextDoneCommand, find_remaining, keep_written_lines, remove_lines  # noqa: E402
from environment_setup.commit_message import find_problems  # noqa: E402

BASE = """# 할 일
렌더러 규격 설명 글은 목록이 아니다
- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리.
- `[코드]` 물리: 캐릭터 쌍 전부 훑기.
- `[코드]` 물리: 공간 색인.
"""
MESSAGE = "요약\n\n원인: a\n조치: b\n결과: c\n같은 결함: 해당 없음\n\nNEXT: {} 끝\nCo-Authored-By: x <x@y>\n"


class NextDoneTest(unittest.TestCase):
    def test_unchanged_line_is_remaining(self) -> None:
        remaining, warning = find_remaining([MESSAGE.format("렌더러 규격")], BASE, BASE)
        self.assertEqual(remaining, ["- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리."])
        self.assertEqual(warning, [])

    def test_removed_or_rewritten_line_passes(self) -> None:
        removed = BASE.replace("- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리.\n", "")
        rewritten = BASE.replace("일시 버퍼, 뷰 히스토리", "뷰 히스토리")
        for head in (removed, rewritten):
            self.assertEqual(find_remaining([MESSAGE.format("렌더러 규격")], BASE, head), ([], []))

    def test_words_matching_no_line_or_many_are_only_reported(self) -> None:
        remaining, warning = find_remaining([MESSAGE.format("물리"), MESSAGE.format("없는 줄"), "NEXT 줄 이야기 — 꼬리말이 아니다 끝"], BASE, BASE)
        self.assertEqual(remaining, [])
        self.assertEqual(len(warning), 2)

    def test_line_added_after_the_base_is_also_found(self) -> None:
        head = BASE + "- **[코드] 보안:** 압축 풀기 검사.\n"
        remaining, warning = find_remaining([MESSAGE.format("보안")], BASE, head)
        self.assertEqual(remaining, ["- **[코드] 보안:** 압축 풀기 검사."])
        self.assertEqual(warning, [])

    def test_line_written_after_the_commit_passes(self) -> None:
        line = "- 서버 배포 쿠킹을 고친다."
        commits = [("old", MESSAGE.format("서버"))]
        self.assertEqual(keep_written_lines([line], commits, lambda sha: BASE), [])
        self.assertEqual(keep_written_lines([line], commits, lambda sha: BASE + line + "\n"), [line])

    def test_remove_lines_drops_only_the_remaining_line(self) -> None:
        remaining, _ = find_remaining([MESSAGE.format("렌더러 규격")], BASE, BASE)
        self.assertEqual(remove_lines(BASE, remaining), BASE.replace("- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리.\n", ""))

    def test_words_end_at_a_word_boundary(self) -> None:
        """앞말은 낱말 경계에서 끝나야 맞는다 — `물리` 꼬리말이 `물리학` 줄을 끝난 줄로 잡지 않는다."""
        base = "- `[코드]` 물리학 강의: 교재 고르기.\n"
        self.assertEqual(find_remaining([MESSAGE.format("물리")], base, base), ([], ["'NEXT: 물리 끝' 이 기준 문서의 줄 0 개에 맞는다 — 손으로 본다"]))
        self.assertEqual(find_remaining([MESSAGE.format("물리학 강의")], base, base)[0], ["- `[코드]` 물리학 강의: 교재 고르기."])

    def test_unreadable_next_stops(self) -> None:
        """기준 · HEAD 의 NEXT 를 읽지 못하면 멈춘다(빈 글로 보면 남은 줄 없이 통과했다). 이 테스트만 임시 저장소에 git 을 띄운다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            write_fixture_file(root / "a.txt", "a")
            for arguments in (["init", "-q"], ["add", "."], ["commit", "-q", "-m", "a"]):
                run_fixture_git(root, *arguments)
            with self.assertRaises(CommandError):
                NextDoneCommand().run(ScriptContext(root), argparse.Namespace(base="HEAD", fix=False))

    def test_the_trailer_is_accepted_by_the_commit_message_hook(self) -> None:
        self.assertEqual(find_problems(MESSAGE.format("렌더러 규격")), [])


if __name__ == "__main__":
    unittest.main()
