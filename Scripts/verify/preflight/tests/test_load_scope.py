"""
load 단계가 돌 부하 항목 고르기(`load_scope.py`) — 첫 측정 몫에 드는 시나리오만 돌고 나머지는 미룬다. 차례 · 규모 묶음 · 걸린 초 어림.

실행: python -X utf8 Scripts/verify/preflight/tests/test_load_scope.py. git · 빌드 폴더를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from verify.preflight.changed_tests import CtestItem  # noqa: E402
from verify.preflight.gpu_scope import ContentReach  # noqa: E402
from verify.preflight.load_scope import decide_load_plan  # noqa: E402
from verify.preflight.preflight_run import read_ctest_seconds  # noqa: E402


def _make_items(*list_stem: str) -> list[CtestItem]:
    """시나리오마다 규모 둘(x1 · x4)."""
    return [CtestItem(f"Scenario.testbed.load.{stem}.x{scale}", ("App", f"-scenario=dev/automation/testbed/load/{stem}.scenario.xml", f"-scenario-scale={scale}"), "", labels=("load",))
            for stem in list_stem for scale in (1, 4)]


def _name(stem: str, scale: int) -> str:
    return f"Scenario.testbed.load.{stem}.x{scale}"


def _stems(list_name: tuple[str, ...]) -> list[str]:
    return [name.removeprefix("Scenario.testbed.load.") for name in list_name]


class DecideLoadPlanTest(unittest.TestCase):
    ITEMS = _make_items("a", "b", "c")
    SECONDS = {name: 20.0 for name in (_name("a", 1), _name("a", 4), _name("b", 1), _name("b", 4), _name("c", 1), _name("c", 4))}

    def test_everything_fits(self) -> None:
        plan = decide_load_plan(self.ITEMS, self.SECONDS, 120.0)
        self.assertEqual((plan.list_run, plan.list_deferred), (None, ()), "몫 안이면 거르개 없이 전부 돈다")
        self.assertIn("6 개 전부(어림 120 초", plan.reason)

    def test_scales_of_one_scenario_stay_together(self) -> None:
        plan = decide_load_plan(self.ITEMS, self.SECONDS, 119.0)
        self.assertEqual((_stems(plan.list_run), _stems(plan.list_deferred)), (["a.x1", "a.x4", "b.x1", "b.x4"], ["c.x1", "c.x4"]), "증가율이 두 규모를 함께 본다")
        self.assertIn("미룬 항목 2 개", plan.reason)

    def test_first_scenario_runs_even_when_over(self) -> None:
        plan = decide_load_plan(self.ITEMS, self.SECONDS, 1.0)
        self.assertEqual((_stems(plan.list_run), len(plan.list_deferred)), (["a.x1", "a.x4"], 4), "아무것도 돌지 않는 묶음을 만들지 않는다")

    def test_items_not_run_last_time_go_first(self) -> None:
        """지난 실행의 로그에 없는 항목(미뤘거나 새것)이 앞에 선다 — 같은 꼬리가 계속 밀리지 않는다. 걸린 초는 아는 값의 중앙값으로 친다."""
        seconds = {name: value for name, value in self.SECONDS.items() if ".c." not in name}
        plan = decide_load_plan(self.ITEMS, seconds, 80.0)
        self.assertEqual((_stems(plan.list_run), _stems(plan.list_deferred)), (["c.x1", "c.x4", "a.x1", "a.x4"], ["b.x1", "b.x4"]))

    def test_changed_scenarios_go_before_everything(self) -> None:
        reach = ContentReach(frozenset({"dev/automation/testbed/load/b.scenario.xml"}), frozenset(), ())
        seconds = {name: value for name, value in self.SECONDS.items() if ".c." not in name}
        plan = decide_load_plan(self.ITEMS, seconds, 40.0, reach)
        self.assertEqual((_stems(plan.list_run), len(plan.list_deferred)), (["b.x1", "b.x4"], 4))
        asset = ContentReach(frozenset(), frozenset({"dev/automation/testbed/load/c.scenario.xml"}), ())
        self.assertEqual(_stems(decide_load_plan(self.ITEMS, self.SECONDS, 40.0, asset).list_run), ["c.x1", "c.x4"], "명령줄로 여는 에셋이 바뀌어도 닿는다")

    def test_smaller_scenarios_fill_the_rest(self) -> None:
        seconds = {**self.SECONDS, _name("b", 4): 500.0}
        plan = decide_load_plan(self.ITEMS, seconds, 100.0)
        self.assertEqual((_stems(plan.list_run), _stems(plan.list_deferred)), (["a.x1", "a.x4", "c.x1", "c.x4"], ["b.x1", "b.x4"]))

    def test_first_run_has_no_seconds_and_runs_all(self) -> None:
        self.assertIsNone(decide_load_plan(self.ITEMS, {}, 1.0).list_run, "잰 적이 없으면 어림할 수 없다 — 단계 시한이 막는다")

    def test_online_items_group_by_bot_count(self) -> None:
        items = [CtestItem(f"OnlineLoadBot.load.chat.x{scale}", ("OnlineLoadBot", "--clients", str(scale)), "", labels=("load",)) for scale in (100, 400)]
        plan = decide_load_plan([*items, *_make_items("a")], {item.name: 30.0 for item in items} | {_name("a", 1): 30.0, _name("a", 4): 30.0}, 60.0)
        self.assertEqual((plan.list_run, _stems(plan.list_deferred)), (("OnlineLoadBot.load.chat.x100", "OnlineLoadBot.load.chat.x400"), ["a.x1", "a.x4"]))


class CtestSecondsTest(unittest.TestCase):
    def test_reads_seconds_of_finished_items(self) -> None:
        lines = ["      Start 12: Scenario.testbed.load.a.x1", " 1/4 Test #12: Scenario.testbed.load.a.x1 .........   Passed   19.25 sec",
                 " 2/4 Test #13: Scenario.testbed.load.a.x4 .........***Failed   40.50 sec", " 3/4 Test #12: Scenario.testbed.load.a.x1 .........   Passed   21.00 sec",
                 "100% tests passed, 0 tests failed out of 4"]
        self.assertEqual(read_ctest_seconds(lines), {"Scenario.testbed.load.a.x1": 21.0, "Scenario.testbed.load.a.x4": 40.5}, "되풀이한 항목은 마지막 것")


if __name__ == "__main__":
    unittest.main()
