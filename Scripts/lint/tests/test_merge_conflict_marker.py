"""
merge-conflict-marker 회귀 검사 — 커밋된 병합 충돌 표지를 잡고 Markdown 제목 밑줄은 잡지 않는가.

실행: python -X utf8 Scripts/lint/tests/test_merge_conflict_marker.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from lint.rules.merge_conflict_marker.merge_conflict_marker import MergeConflictMarkerRule, find_marker_lines  # noqa: E402

OPEN, MIDDLE, CLOSE = "<" * 7, "=" * 7, ">" * 7   # 이 파일에 표지가 줄 맨 앞에 오지 않게 조립한다


class MergeConflictMarkerTest(unittest.TestCase):
    def test_full_conflict_reports_all_three_lines(self) -> None:
        self.assertEqual(find_marker_lines(f"a\n{OPEN} HEAD\nx\n{MIDDLE}\ny\n{CLOSE} branch\n"), [2, 4, 6])

    def test_heading_underline_is_not_a_conflict(self) -> None:
        self.assertEqual(find_marker_lines(f"제목\n{MIDDLE}\n본문\n"), [])

    def test_leftover_edge_is_still_a_conflict(self) -> None:
        self.assertEqual(find_marker_lines(f"x\n{CLOSE} branch\n"), [2])

    def test_only_line_start_counts(self) -> None:
        self.assertEqual(find_marker_lines(f" {OPEN} a\nx {CLOSE} b\n{OPEN}<\n"), [])

    def test_rule_selects_text_files_only(self) -> None:
        rule = MergeConflictMarkerRule(Path("."))
        for path in ("docs/a.md", "Source/A.h", "Scripts/a.py", "Content/a.xml", "Config/a.toml", "Content/a.hlsl", "Source/CMakeLists.txt"):
            self.assertTrue(rule.selects(path), path)
        self.assertFalse(rule.selects("Content/a.png"))


if __name__ == "__main__":
    unittest.main()
