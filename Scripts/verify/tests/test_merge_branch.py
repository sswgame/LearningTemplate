"""
merge_branch 의 회귀 검사: 바뀐 소스에서 그것을 포함하는 테스트 묶음까지의 닿음, 상한, 에디터 케이스.

실행: python -X utf8 Scripts/verify/tests/test_merge_branch.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.merge_branch import select_suite_list  # noqa: E402
from verify.syntax import make_include_index  # noqa: E402


class SelectSuiteListTest(unittest.TestCase):
    def setUp(self) -> None:
        self._temp = tempfile.TemporaryDirectory()
        self.root = Path(self._temp.name)
        # Base.h ← Mid.h ← TestMid.cpp(MidSuite), Base.h ← Base.cpp, Other.h ← TestOther.cpp(OtherSuite), Mid.h ← 에디터 테스트
        self.write("Source/Core/Base.h")
        self.write("Source/Core/Base.cpp", '#include "Core/Base.h"\n')
        self.write("Source/Core/Mid.h", '#include "Core/Base.h"\n')
        self.write("Source/Core/Other.h")
        self.write("Test/Unit/Core/TestMid.cpp", '#include "Core/Mid.h"\nSW_TEST_CASE( MidSuite, Works )\n')
        self.write("Test/Unit/Core/TestOther.cpp", '#include "Core/Other.h"\nSW_TEST_CASE_F( OtherSuite, Fixture, Works )\n')
        self.write("Test/Unit/Editor/TestMidPanel.cpp", '#include "Core/Mid.h"\nSW_TEST_CASE( MidPanelSuite, Works )\n')

    def tearDown(self) -> None:
        self._temp.cleanup()

    def write(self, relative: str, text: str = "") -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def select(self, list_changed: list[str], limit: int = 60):
        return select_suite_list(list_changed, self.root, make_include_index(self.root), limit)

    def test_cpp_reaches_tests_through_its_pair_header_and_nested_include(self) -> None:
        selection, editor = self.select(["Source/Core/Base.cpp"])
        self.assertEqual(([], ["MidSuite"]), (selection.changed, selection.dependent))
        self.assertTrue(editor)   # 에디터 테스트도 Mid.h 를 포함한다 — 묶음이 아니라 에디터 실행으로 센다

    def test_changed_test_is_not_counted_again_and_unrelated_header_reaches_only_its_test(self) -> None:
        selection, editor = self.select(["Source/Core/Other.h", "Test/Unit/Core/TestOther.cpp"])
        self.assertEqual((["OtherSuite"], []), (selection.changed, selection.dependent))
        self.assertFalse(editor)

    def test_limit_drops_the_rest(self) -> None:
        self.write("Test/Unit/Core/TestBase.cpp", '#include "Core/Base.h"\nSW_TEST_CASE( BaseSuite, Works )\n')
        selection, _ = self.select(["Source/Core/Base.h"], limit=1)
        self.assertEqual(2, len(selection.dependent))
        self.assertEqual(1, selection.count_dropped())
        self.assertEqual(1, len(selection.list_run()))

    def test_cpp_without_pair_header_and_non_code_reach_nothing(self) -> None:
        self.write("Source/Core/Lonely.cpp", '#include "Core/Base.h"\n')
        selection, editor = self.select(["Source/Core/Lonely.cpp", "docs/NEXT.md"])
        self.assertEqual(([], []), (selection.changed, selection.dependent))
        self.assertFalse(editor)


if __name__ == "__main__":
    unittest.main()
