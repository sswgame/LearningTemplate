"""
load 단계가 돌 부하 항목 고르기(`load_scope.py`) — 첫 측정 몫에 드는 시나리오만 돌고 나머지는 미룬다. 차례 · 규모 묶음 · 걸린 초 어림, 진 것과 미룬 것의 기록.

실행: python -X utf8 Test/Scripts/verify/test_load_scope.py. git · 빌드 폴더를 읽지 않는다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from verify.changed_tests import CtestItem  # noqa: E402
from verify.gpu_scope import ContentReach  # noqa: E402
from verify.load_scope import CTEST_COST_FILE, LoadPlan, add_seconds, decide_load_plan, find_group, mark_failed, mark_passed, read_ctest_costs  # noqa: E402
from verify.stage_context import list_unfinished_ctest, read_ctest_seconds  # noqa: E402
from verify.verify_record import LoadGroupRecord  # noqa: E402

MAX_DEFERRED = 3


def _make_items(*list_stem: str) -> list[CtestItem]:
    """시나리오마다 규모 둘(x1 · x4)."""
    return [CtestItem(f"Scenario.testbed.load.{stem}.x{scale}", ("App", f"-scenario=dev/game/automation/testbed/load/{stem}.scenario.xml", f"-scenario-scale={scale}"), "", labels=("load",))
            for stem in list_stem for scale in (1, 4)]


def _name(stem: str, scale: int) -> str:
    return f"Scenario.testbed.load.{stem}.x{scale}"


def _stems(list_name: tuple[str, ...]) -> list[str]:
    return [name.removeprefix("Scenario.testbed.load.") for name in list_name]


def _group(stem: str) -> str:
    return f"Scenario.testbed.load.{stem}"


def _make_record(stem: str, seconds: float, **options: object) -> dict[str, LoadGroupRecord]:
    """규모마다 @p seconds 초 걸린 시나리오의 기록. 앞 실행이 판정까지 통과시켰다(미룬 수 0)."""
    return {_group(stem): LoadGroupRecord(**{"deferred": 0, "seconds": {_name(stem, 1): seconds, _name(stem, 4): seconds}, **options})}


def _run_groups(plan: LoadPlan) -> list[str]:
    return list(dict.fromkeys(find_group(name).rpartition(".")[2] for name in plan.list_run))


class DecideLoadPlanTest(unittest.TestCase):
    ITEMS = _make_items("a", "b", "c")
    RECORD = {**_make_record("a", 20.0), **_make_record("b", 20.0), **_make_record("c", 20.0)}

    def decide(self, seconds: float, record: dict[str, LoadGroupRecord] | None = None, reach: ContentReach | None = None, items: list[CtestItem] | None = None) -> LoadPlan:
        return decide_load_plan(self.ITEMS if items is None else items, self.RECORD if record is None else record, seconds, MAX_DEFERRED, reach)

    def test_everything_fits(self) -> None:
        plan = self.decide(120.0)
        self.assertEqual((plan.list_run, plan.list_deferred), (tuple(item.name for item in self.ITEMS), ()))
        self.assertIn("6 개 전부(어림 120 초", plan.reason)

    def test_scales_of_one_scenario_stay_together(self) -> None:
        plan = self.decide(119.0)
        self.assertEqual((_stems(plan.list_run), _stems(plan.list_deferred)), (["a.x1", "a.x4", "b.x1", "b.x4"], ["c.x1", "c.x4"]), "증가율이 두 규모를 함께 본다")
        self.assertIn("미룬 항목 2 개", plan.reason)

    def test_first_scenario_runs_even_when_over(self) -> None:
        plan = self.decide(1.0)
        self.assertEqual((_run_groups(plan), len(plan.list_deferred)), (["a"], 4), "아무것도 돌지 않는 실행을 만들지 않는다")

    def test_new_and_deferred_items_go_first(self) -> None:
        """판정받은 적이 없는 묶음(새것)과 미룬 묶음이 앞에 선다. 모르는 초는 아는 값의 중앙값으로 친다."""
        record = {group: value for group, value in self.RECORD.items() if group != _group("c")}
        plan = self.decide(80.0, record)
        self.assertEqual((_run_groups(plan), _stems(plan.list_deferred)), (["c", "a"], ["b.x1", "b.x4"]))
        self.assertEqual(_run_groups(self.decide(40.0, {**self.RECORD, **_make_record("b", 20.0, deferred=1)})), ["b"])

    def test_changed_scenarios_go_before_deferred(self) -> None:
        reach = ContentReach(frozenset({"dev/game/automation/testbed/load/b.scenario.xml"}), frozenset(), ())
        record = {**self.RECORD, **_make_record("c", 20.0, deferred=MAX_DEFERRED)}
        self.assertEqual(_run_groups(self.decide(40.0, record, reach)), ["b"])
        asset = ContentReach(frozenset(), frozenset({"dev/game/automation/testbed/load/c.scenario.xml"}), ())
        self.assertEqual(_run_groups(self.decide(40.0, reach=asset)), ["c"], "명령줄로 여는 에셋이 바뀌어도 닿는다")

    def test_smaller_scenarios_fill_the_rest(self) -> None:
        plan = self.decide(100.0, {**self.RECORD, **_make_record("b", 260.0)})
        self.assertEqual((_run_groups(plan), _stems(plan.list_deferred)), (["a", "c"], ["b.x1", "b.x4"]))

    def test_first_run_has_no_seconds_and_runs_all(self) -> None:
        self.assertEqual(self.decide(1.0, {}).list_deferred, (), "잰 적이 없으면 어림할 수 없다 — 단계 시한이 막는다")

    def test_ctest_costs_stand_in_for_missing_records(self) -> None:
        """기록이 없는 기계의 첫 실행도 ctest 가 쌓은 초로 몫을 지킨다(없으면 전부 돌아 부하만 십여 분이다). 기록이 있으면 기록이 먼저다."""
        with tempfile.TemporaryDirectory() as folder:
            self.assertEqual(read_ctest_costs(Path(folder)), {})
            path = Path(folder) / CTEST_COST_FILE
            path.parent.mkdir(parents=True)
            list_line = [f"{item.name} 3 20.5" for item in self.ITEMS[:-1]] + [f"{self.ITEMS[-1].name} 0 0", "---", "Scenario.failed"]
            path.write_text("\n".join(list_line) + "\n", encoding="utf-8")
            map_cost = read_ctest_costs(Path(folder))
        self.assertEqual(map_cost, {item.name: 20.5 for item in self.ITEMS[:-1]}, "돈 적 없는 항목의 0 초는 값이 아니다")
        plan = decide_load_plan(self.ITEMS, {}, 90.0, MAX_DEFERRED, map_cost=map_cost)
        self.assertEqual((_run_groups(plan), len(plan.list_deferred)), (["a", "b"], 2))
        recorded = decide_load_plan(self.ITEMS, self.RECORD, 80.0, MAX_DEFERRED, map_cost=map_cost)
        self.assertEqual(_run_groups(recorded), ["a", "b"])

    def test_online_items_group_by_bot_count(self) -> None:
        items = [CtestItem(f"OnlineLoadBot.load.chat.x{scale}", ("OnlineLoadBot", "--clients", str(scale)), "", labels=("load",)) for scale in (100, 400)]
        online = {"OnlineLoadBot.load.chat": LoadGroupRecord(0, False, {item.name: 30.0 for item in items})}
        plan = self.decide(60.0, {**online, **_make_record("a", 30.0)}, items=[*items, *_make_items("a")])
        self.assertEqual((plan.list_run, _stems(plan.list_deferred)), (("OnlineLoadBot.load.chat.x100", "OnlineLoadBot.load.chat.x400"), ["a.x1", "a.x4"]))

    def test_online_command_with_absolute_scenario_path(self) -> None:
        """온라인 항목은 콘텐츠 밖의 시나리오 JSON 을 절대 경로로 받는다. 콘텐츠가 바뀐 판정에서도 읽히고, 바뀐 것이 닿은 묶음 뒤에 선다."""
        items = [CtestItem(f"OnlineLoadBot.load.chat.x{scale}", ("OnlineLoadBot", "--scenario=D:/repo/Source/Programs/OnlineLoadBot/Scenarios/chat.json", "--local-server=0",
                                                                f"--clients={scale}", "--automation-report"), "", labels=("load",)) for scale in (100, 400)]
        online = {"OnlineLoadBot.load.chat": LoadGroupRecord(0, False, {item.name: 30.0 for item in items})}
        reach = ContentReach(frozenset({"dev/game/automation/testbed/load/a.scenario.xml"}), frozenset(), ())
        plan = self.decide(60.0, {**online, **_make_record("a", 30.0)}, reach, [*items, *_make_items("a")])
        self.assertEqual((_run_groups(plan), len(plan.list_deferred)), (["a"], 2))


class RepeatedRunTest(unittest.TestCase):
    """기록을 이어 여러 번 도는 load — 진 것은 미루지 않고, 통과한 실행이 이어지면 모두 돈다."""

    ITEMS = _make_items("a", "b", "c")
    SHARE = 2400.0

    def setUp(self) -> None:
        self.record = {**_make_record("a", 1000.0), **_make_record("b", 1000.0), **_make_record("c", 1000.0)}   # 묶음 하나가 2000 초 — 한 번에 하나만 든다

    def plan(self, reach: ContentReach | None = None) -> LoadPlan:
        return decide_load_plan(self.ITEMS, self.record, self.SHARE, MAX_DEFERRED, reach)

    def test_failed_scenario_is_never_deferred(self) -> None:
        """진 것을 고치지 않고 다시 돌리면 다시 돈다(미루면 load 가 통과하고 push 게이트가 열렸다). 바뀐 것이 다른 시나리오에 닿아도, 몫보다 오래 걸려도 같다."""
        other = ContentReach(frozenset({"dev/game/automation/testbed/load/b.scenario.xml"}), frozenset(), ())
        for label, failed in (("항목 이름", _name("a", 4)), ("묶음 이름", _group("a"))):
            for reach in (None, ContentReach(frozenset(), frozenset(), ()), other):
                with self.subTest(label, reach=reach):
                    self.setUp()
                    mark_failed(self.record, [failed])
                    add_seconds(self.record, {_name("a", 1): 5000.0})
                    self.assertEqual(_run_groups(self.plan(reach)), ["a"])
                    self.assertIn("앞에서 진 묶음 1 개", self.plan(reach).reason)
        mark_failed(self.record, [_group("c")])
        self.assertEqual(self.plan().list_failed_left, (_group("c"),), "몫에 들지 않은 진 것은 남았다고 알린다")
        mark_passed(self.record, self.plan())
        self.assertEqual((_run_groups(self.plan()), self.plan().list_failed_left), (["c"], ()), "통과한 것은 지워지고 남은 것이 돈다")
        mark_passed(self.record, self.plan())
        self.assertEqual(_run_groups(self.plan()), ["b"], "진 것이 없으면 미룬 것이 앞에 선다")

    def test_items_beside_a_failure_are_not_counted_as_run(self) -> None:
        """진 실행은 함께 돈 묶음의 미룬 수를 지우지 않는다 — 예산 판정을 받지 못했다."""
        self.record = {**_make_record("a", 1000.0, deferred=2), **_make_record("b", 100.0, deferred=2), **_make_record("c", 1000.0)}
        self.assertEqual(_run_groups(self.plan()), ["a", "b"])
        mark_failed(self.record, [_name("a", 1)])
        self.assertEqual((self.record[_group("b")].deferred, self.record[_group("b")].failed), (2, False))

    def test_three_batches_run_in_turn(self) -> None:
        list_run = []
        for _ in range(6):
            plan = self.plan()
            list_run += _run_groups(plan)
            mark_passed(self.record, plan)
        self.assertEqual(list_run, ["a", "b", "c", "a", "b", "c"])

    def test_scenario_reached_every_time_leaves_room_for_others(self) -> None:
        reach = ContentReach(frozenset({"dev/game/automation/testbed/load/a.scenario.xml"}), frozenset(), ())
        list_run = []
        for _ in range(12):
            plan = self.plan(reach)
            list_run += _run_groups(plan)
            mark_passed(self.record, plan)
        self.assertLessEqual({"b", "c"}, set(list_run))
        self.assertGreater(list_run.count("a"), list_run.count("b") + list_run.count("c"), "바뀐 것이 닿는 묶음이 대개 앞에 선다")

    def test_interrupted_first_run_does_not_force_everything(self) -> None:
        """첫 실행은 어림할 초가 없어 모두 돈다. 시한이 끊으면 돌던 것만 진 것이고, 다음 실행은 몫만큼만 돈다."""
        self.record = {}
        self.assertEqual(self.plan().list_deferred, ())
        add_seconds(self.record, {_name("a", 1): 1000.0, _name("a", 4): 1000.0})
        mark_failed(self.record, [_name("b", 1)])
        self.assertEqual(_run_groups(self.plan()), ["b"])

    def test_removed_scenario_is_dropped(self) -> None:
        self.record["Scenario.testbed.load.removed"] = LoadGroupRecord(failed=True)
        plan = self.plan()
        self.assertNotIn("앞에서 진", plan.reason)
        mark_passed(self.record, plan)
        self.assertEqual(sorted(self.record), [_group("a"), _group("b"), _group("c")])


class CtestSecondsTest(unittest.TestCase):
    def test_reads_seconds_of_finished_items(self) -> None:
        lines = ["      Start 12: Scenario.testbed.load.a.x1", " 1/4 Test #12: Scenario.testbed.load.a.x1 .........   Passed   19.25 sec",
                 " 2/4 Test #13: Scenario.testbed.load.a.x4 .........***Failed   40.50 sec", " 3/4 Test #12: Scenario.testbed.load.a.x1 .........   Passed   21.00 sec",
                 "      Start 14: Scenario.testbed.load.b.x1"]
        self.assertEqual(read_ctest_seconds(lines), {"Scenario.testbed.load.a.x1": 21.0}, "되풀이한 항목은 마지막 것, 진 항목은 뺀다")
        self.assertEqual(list_unfinished_ctest(lines), ["Scenario.testbed.load.b.x1"], "시한이 끊은 항목")


if __name__ == "__main__":
    unittest.main()
