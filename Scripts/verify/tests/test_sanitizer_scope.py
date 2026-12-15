"""
cpu 의 ASan nogpu 범위 판정(`sanitizer_scope.py`) — 좁힌 단위 실행 · 닿음 상한을 넘을 때의 몫 실행 · 앞 실행의 두 칸(진 ctest 이름 · 진 실행을 고른 파일)으로 잇기.

실행: python -X utf8 Scripts/verify/tests/test_sanitizer_scope.py (CTest `Scripts.SanitizerScope`). git · ctest 를 띄우지 않는다(App 인자 표만 읽는다).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.app_arguments import read_value  # noqa: E402
from verify import sanitizer_scope  # noqa: E402
from verify.affected_unit_tests import select_nearest  # noqa: E402
from verify.changed_tests import ChangedFile, CtestItem, UnitScope  # noqa: E402
from verify.sanitizer_scope import SanitizerPlan, decide_sanitizer_plan, read_sanitizer_plan  # noqa: E402

OUTPUT = Path("O")
SHARDS = [CtestItem(f"UnitTests.{index}", ("App.exe", "--test", f"--test-shard={index}/2", "-log-file=L/U.log", "--test-report=R/U.json"), "B/Bin", 600, ("nogpu", "unit"))
          for index in range(2)]
EDITOR = CtestItem("UnitTests.Editor", ("App.exe", "--test-editor", "-unattended", "-log-file=L/E.log", "--test-report=R/E.json"), "B/Bin", 600, ("nogpu", "unit-editor"))
PARSER = CtestItem("ReflectionParser.Basic", ("cmake", "-P", "RunParserFixture.cmake"), "", 120, ("nogpu",))
ITEMS = [*SHARDS, EDITOR, PARSER]
CHANGED = ChangedFile("M", "Test/Unit/Engine/A/TestA.cpp")


def make_scope(dependent: int = 0, editor: bool = False) -> UnitScope:
    """바뀐 테스트 하나와 닿는 테스트 @p dependent 개(상한 1)인 범위."""
    map_rank = {f"Source/Engine/D{index}/TestD.cpp": (False, 1) for index in range(dependent)}
    return UnitScope({"Source/Engine/A/TestA.cpp": [CHANGED]}, select_nearest(["Source/Engine/A/TestA.cpp"], map_rank, 1), [CHANGED] if editor else [])


class SanitizerScopeTest(unittest.TestCase):
    def test_scoped_units_run_one_process_without_shards_or_snapshots(self) -> None:
        plan = decide_sanitizer_plan(make_scope(editor=True), ITEMS, ("UnitTests.Editor",), OUTPUT, "범위")
        self.assertEqual(plan.list_ctest, ("UnitTests.Editor",), "앞 실행의 진 ctest 이름은 그대로 -R 로 다시 돈다")
        self.assertEqual([run.item for run in plan.list_run], ["UnitTests", "UnitTests.Editor"], "몫은 첫 몫 하나로 합치고 에디터 단위는 통째로")
        unit = plan.list_run[0].command
        self.assertEqual(read_value(unit, "test-source"), "Source/Engine/A/TestA.cpp")
        self.assertIsNone(read_value(unit, "test-shard"), "좁힌 실행은 몫 인자를 뺀다")
        self.assertEqual(plan.list_run[0].output, OUTPUT / "UnitTests.json")
        for run in plan.list_run:
            self.assertNotIn("--record-missing-snapshots", run.command, "ASan 은 기준 파일을 쓰지 않는다(changed 몫)")
            self.assertEqual(run.files, [CHANGED])

    def test_over_the_limit_runs_every_unit_item_in_shards(self) -> None:
        """닿는 테스트가 상한을 넘으면 좁히지 않고 단위 ctest 항목(몫 · 에디터)을 모두 -R 로 돈다. 단위 밖 nogpu 항목(파서)은 넣지 않는다."""
        plan = decide_sanitizer_plan(make_scope(dependent=3), ITEMS, ("ReflectionParser.Basic",), OUTPUT, "범위")
        self.assertEqual(plan.list_ctest, ("ReflectionParser.Basic", "UnitTests.0", "UnitTests.1", "UnitTests.Editor"))
        self.assertEqual(plan.list_run, ())
        self.assertIn("상한 1 을 넘어", plan.reason)

    def test_within_the_limit_keeps_dependents_narrow(self) -> None:
        plan = decide_sanitizer_plan(make_scope(dependent=1), ITEMS, (), OUTPUT, "범위")
        self.assertEqual(plan.list_ctest, ())
        self.assertEqual(sorted(read_value(plan.list_run[0].command, "test-source").split(",")), ["Source/Engine/A/TestA.cpp"],
                         "map_folder 에 든 것만 싣는다(닿는 테스트는 select_unit_tests 가 map_folder 에 넣는다)")


class ReadSanitizerPlanTest(unittest.TestCase):
    """앞 실행의 두 칸(진 ctest 이름 · 진 실행을 고른 파일)을 범위에 어떻게 싣는가 — git · 포함 표 · ctest 는 가짜로 바꾼다."""

    BASE, FAILED, HEAD = "b" * 40, "f" * 40, "h" * 40
    NAME_STATUS = "M\tTest/Unit/Engine/A/TestA.cpp\nM\tSource/Engine/B/B.h\nM\tdocs/NEXT.md\n"

    def plan(self, resume_names: tuple[str, tuple[str, ...]] | None, resume_files: tuple[str, tuple[str, ...]] | None, since: str,
             empty: bool = False) -> tuple[SanitizerPlan, list[str]]:
        """(범위, select_unit_scope 가 받은 바뀐 파일)."""
        list_seen: list[str] = []

        def run_git(arguments: list[str], cwd: Path) -> str:
            return self.NAME_STATUS if arguments[1] == "--name-status" else since

        def select(project_root: Path, list_changed: list[ChangedFile]) -> UnitScope:
            list_seen.extend(changed.path for changed in list_changed)
            return UnitScope({}, select_nearest([], {}, 1), []) if empty else make_scope()

        with mock.patch.object(sanitizer_scope, "run_git_or_raise", side_effect=run_git), mock.patch.object(sanitizer_scope, "select_unit_scope", side_effect=select), \
                mock.patch.object(sanitizer_scope, "read_ctest_items", return_value=ITEMS), mock.patch.object(sanitizer_scope, "read_verify_list", return_value=["docs/"]), \
                mock.patch.object(sanitizer_scope, "get_main_working_tree", return_value=Path("R")):
            return read_sanitizer_plan(Path("R"), "Ninja-Release-ASan", self.HEAD, self.BASE, resume_names, resume_files), list_seen

    def test_full_does_not_touch_git(self) -> None:
        with mock.patch.object(sanitizer_scope, "run_git_or_raise", side_effect=AssertionError("git 을 묻지 않는다")):
            plan = read_sanitizer_plan(Path("R"), "P", self.HEAD, None, (self.FAILED, ("UnitTests.0",)), None)
        self.assertEqual((plan.list_ctest, plan.list_run), (None, ()))

    def test_without_resume_reads_every_input_change_since_base(self) -> None:
        plan, list_seen = self.plan(None, None, "")
        self.assertEqual(list_seen, ["Test/Unit/Engine/A/TestA.cpp", "Source/Engine/B/B.h"], "입력이 아닌 경로(_nonInputPaths)는 뺀다")
        self.assertEqual((plan.list_ctest, [run.item for run in plan.list_run]), ((), ["UnitTests"]))

    def test_failed_names_narrow_to_changes_since_the_failure_and_run_again(self) -> None:
        plan, list_seen = self.plan((self.FAILED, ("UnitTests.1",)), None, "Source/Engine/B/B.h\n")
        self.assertEqual(list_seen, ["Source/Engine/B/B.h"], "진 커밋 뒤 바뀐 것만 본다(진 커밋까지는 그 실행이 봤다)")
        self.assertEqual(plan.list_ctest, ("UnitTests.1",))

    def test_failed_files_stay_in_scope_without_later_changes(self) -> None:
        plan, list_seen = self.plan(None, (self.FAILED, ("Test/Unit/Engine/A/TestA.cpp",)), "")
        self.assertEqual(list_seen, ["Test/Unit/Engine/A/TestA.cpp"], "진 실행을 고른 파일은 그 뒤 바뀌지 않아도 다시 고른다")
        self.assertEqual(plan.list_ctest, ())

    def test_failed_names_run_even_when_nothing_is_in_scope(self) -> None:
        plan, _ = self.plan((self.FAILED, ("UnitTests.1",)), None, "", empty=True)
        self.assertEqual((plan.list_ctest, plan.list_run), (("UnitTests.1",), ()), "범위가 비어도 진 이름은 버리지 않는다")


if __name__ == "__main__":
    unittest.main()
