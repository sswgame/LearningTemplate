"""
merge_branch · affected_unit_tests 의 회귀 검사: 바뀐 소스에서 그것을 포함하는 테스트 묶음까지의 닿음, 두 단계 링크, 가까운 차례와 상한, 에디터 케이스.

실행: python -X utf8 Scripts/verify/tests/test_merge_branch.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import argparse
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.run_process import ProcessResult  # noqa: E402
from verify.merge_branch import evaluate_run, select_suite_list  # noqa: E402
from common.compile_database import make_include_index  # noqa: E402


class EvaluateRunTest(unittest.TestCase):
    def test_timed_out_run_fails_with_its_limit_even_without_a_result_line(self) -> None:
        problem = evaluate_run(ProcessResult(return_code=-1, timed_out=True), ("PASSED",), 900)
        self.assertIsNotNone(problem)
        self.assertIn("timed out after 900 s", problem)

    def test_result_line_decides_a_finished_run(self) -> None:
        self.assertIsNone(evaluate_run(ProcessResult(return_code=0, stdout="x\nTEST_RESULT=PASSED run=3\n"), ("PASSED", "NO_TESTS"), 900))
        self.assertEqual("TEST_RESULT=FAILED run=3", evaluate_run(ProcessResult(return_code=1, stdout="TEST_RESULT=FAILED run=3\n"), ("PASSED",), 900))
        self.assertEqual("TEST_RESULT=?", evaluate_run(ProcessResult(return_code=0, stdout=""), ("PASSED",), 900))


class ChangedPathsTest(unittest.TestCase):
    def test_paths_with_spaces_and_hangul_reach_the_selection(self) -> None:
        """병합이 바꾼 파일은 -z 로 읽는다 — 빈칸으로 가르면 `Source/A B.h` 가 둘로, core.quotePath 는 한글 경로를 8진 인용으로 깼다."""
        from common.git import run_git
        from common.script_command import ScriptContext
        from verify import merge_branch
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "a.txt").write_text("a", encoding="utf-8")
            commit = ["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "x"]
            for arguments in (["init", "-q"], ["add", "."], commit):
                self.assertTrue(run_git(arguments, cwd=root).succeeded, arguments)
            first = run_git(["rev-parse", "HEAD"], cwd=root).stdout.strip()
            for name in ("A B.h", "한글.h"):
                (root / "Source" / name).parent.mkdir(exist_ok=True)
                (root / "Source" / name).write_text("", encoding="utf-8")
            for arguments in (["add", "."], commit):
                self.assertTrue(run_git(arguments, cwd=root).succeeded, arguments)
            seen: list[list[str]] = []

            def stop(list_changed: list[str], *_: object) -> None:
                seen.append(list_changed)
                raise StopIteration
            with mock.patch.object(merge_branch, "select_suite_list", side_effect=stop), mock.patch.object(merge_branch, "make_include_index", return_value=None), \
                    self.assertRaises(StopIteration):
                command = merge_branch.MergeBranchCommand()
                command.run(ScriptContext(root), argparse.Namespace(refs=[f"@since:{first}"], jobs=1))
        self.assertEqual(sorted(seen[0]), ["Source/A B.h", "Source/한글.h"])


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

    def test_limit_keeps_the_nearest_and_orders_equal_distance_by_name(self) -> None:
        self.write("Test/Unit/Core/TestBase.cpp", '#include "Core/Base.h"\nSW_TEST_CASE( ZetaSuite, Works )\n')
        self.write("Test/Unit/Core/TestBase2.cpp", '#include "Core/Base.h"\nSW_TEST_CASE( AlphaSuite, Works )\n')
        selection, _ = self.select(["Source/Core/Base.h"], limit=2)
        self.assertEqual(["AlphaSuite", "ZetaSuite", "MidSuite"], selection.dependent)   # 거리 1 · 1 · 2
        self.assertEqual((1, ["AlphaSuite", "ZetaSuite"]), (selection.count_dropped(), selection.list_run()))

    def test_header_reaches_tests_of_the_cpp_including_it_through_the_pair_header(self) -> None:
        # 바뀐 헤더 → 구현 .cpp → 그 짝 헤더를 포함하는 테스트(두 단계 링크): Base.h ← Widget.cpp, 짝 Widget.h ← TestWidget.cpp
        self.write("Source/Core/Widget.h")
        self.write("Source/Core/Widget.cpp", '#include "Core/Widget.h"\n#include "Core/Base.h"\n')
        self.write("Test/Unit/Core/TestWidget.cpp", '#include "Core/Widget.h"\nSW_TEST_CASE( WidgetSuite, Works )\n')
        selection, _ = self.select(["Source/Core/Base.h"])
        self.assertEqual(["MidSuite", "WidgetSuite"], selection.dependent)   # 거리 2 · 3

    def test_cpp_without_pair_header_reaches_through_the_headers_it_includes(self) -> None:
        self.write("Source/Core/Lonely.cpp", '#include "pch.h"\n#include "Core/Base.h"\n')
        selection, editor = self.select(["Source/Core/Lonely.cpp"])
        self.assertEqual(([], ["MidSuite"]), (selection.changed, selection.dependent))
        self.assertTrue(editor)
        # 짝 헤더로 닿은 것(거리 3)이 근사로 닿은 것(거리 2)보다 앞선다
        self.write("Source/Core/Lonely.h")
        self.write("Source/Core/Far.h", '#include "Core/Lonely.h"\n')
        self.write("Source/Core/Farther.h", '#include "Core/Far.h"\n')
        self.write("Test/Unit/Core/TestLonely.cpp", '#include "Core/Farther.h"\nSW_TEST_CASE( LonelySuite, Works )\n')
        selection, _ = self.select(["Source/Core/Lonely.cpp"])
        self.assertEqual(["LonelySuite", "MidSuite"], selection.dependent)
        selection, editor = self.select(["docs/NEXT.md"])
        self.assertEqual(([], [], False), (selection.changed, selection.dependent, editor))


if __name__ == "__main__":
    unittest.main()
