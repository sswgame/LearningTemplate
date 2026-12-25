"""
부하 예산 비교기(`load_budget.py`) — 예산 대비 비율 · 절대 여유 · 엔진 예산 판정, 표 · 보고 결함, fill 의 중앙값, 저장소의 표와 부하 시나리오 목록이 맞는지.

실행: python -X utf8 Scripts/verify/preflight/tests/test_load_budget.py. 게임 · 빌드를 띄우지 않는다.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from common.config_file import require_table  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from common.script_read_keys import ScriptMember  # noqa: E402
from verify.preflight.load_budget import (  # noqa: E402
    BUDGETS_PATH, LoadScenario, LoadSample, collect_samples, find_budget_problems, list_load_scenarios, make_filled_table, read_engine_tags,
)
from common.project_paths import get_project_root  # noqa: E402

REPO_ROOT = get_project_root()
TAGS = ["Mesh", "Texture"]
ReportField = ScriptMember.FrameProfileReport
TagField = ScriptMember.FrameProfileMemoryTag
CONDITION = ("Release", "Windows", "DX12")
SCENARIO = LoadScenario("game.testbed.load.characters", "characters")


def _make_table(p95: float | None = 10.0, peak: dict[str, float] | None = None, measured_on: list[str] | None = None) -> dict:
    return {"_regressionRatio": 0.1, "_minFrameMilliseconds": 0.5, "_minMegabytes": 2.0, "_fillRuns": 3,
            "_measuredOn": list(CONDITION) if measured_on is None else measured_on,
            "_scenarios": {SCENARIO.name: {"_p95FrameMilliseconds": p95, "_peakMegabytes": {"Mesh": 100.0, "Texture": 10.0} if peak is None else peak}}}


def _make_sample(p95: float = 10.0, mesh: float = 100.0, texture: float = 10.0, texture_budget: float = 0.0) -> LoadSample:
    return LoadSample(CONDITION, p95, {"Mesh": mesh, "Texture": texture}, {"Mesh": 0.0, "Texture": texture_budget})


def _make_report(p95_micro: int, mesh_bytes: int, tracked: int = 1) -> dict:
    """`FrameProfileReport` 가 쓰는 칸 가운데 비교기가 읽는 것."""
    rows = [{TagField._name: tag, TagField._peakBytes: peak, TagField._budgetBytes: 0} for tag, peak in (("Mesh", mesh_bytes), ("Texture", 1024 * 1024))]
    return {ReportField._build: CONDITION[0], ReportField._platform: CONDITION[1], ReportField._rhiBackend: CONDITION[2], ReportField._allocationTracked: tracked,
            ReportField._p95FrameMicro: p95_micro, ReportField._listMemoryTag: rows}


class FindBudgetProblemsTest(unittest.TestCase):
    def find(self, table: dict, *list_sample: LoadSample) -> list[tuple[str, bool]]:
        """(문제 글의 첫 낱말, 퇴행인가) 목록."""
        measured = {SCENARIO.name: list(list_sample)} if list_sample else {}
        return [(problem.text.split(" ")[0], problem.regressed) for problem in find_budget_problems(table, [SCENARIO], measured, TAGS)]

    def test_within_ratio_passes(self) -> None:
        self.assertEqual(self.find(_make_table(), _make_sample(p95=10.9, mesh=109.0)), [], "예산의 10 % 안")

    def test_ratio_regression(self) -> None:
        self.assertEqual(self.find(_make_table(), _make_sample(p95=11.2, mesh=111.0)), [("p95", True), ("Mesh", True)])

    def test_small_values_use_absolute_margin(self) -> None:
        """10 MB 의 10 % 는 1 MB 라 흔들림에 진다. 절대 여유 2 MB 가 덮고, 그보다 넘으면 진다."""
        self.assertEqual(self.find(_make_table(), _make_sample(texture=11.9)), [])
        self.assertEqual(self.find(_make_table(), _make_sample(texture=12.1)), [("Texture", True)])

    def test_engine_budget_overrun_always_fails(self) -> None:
        table = _make_table(peak={"Mesh": 100.0, "Texture": 30.0})
        self.assertEqual(self.find(table, _make_sample(texture=30.0, texture_budget=25.0)), [("Texture", True)])

    def test_median_ignores_one_spike(self) -> None:
        self.assertEqual(self.find(_make_table(), _make_sample(p95=20.0), _make_sample(p95=10.1), _make_sample(p95=10.2)), [])

    def test_table_and_report_errors_are_not_over_budget(self) -> None:
        """다시 돌려도 같은 결함이라 다시 돌릴 줄기를 내지 않는다."""
        cases = (
            (_make_table(p95=None), (_make_sample(),), "예산"),
            (_make_table(peak={"Mesh": 100.0}), (_make_sample(),), "예산"),
            (_make_table(), (), "이번"),
            (_make_table(measured_on=["Release", "Linux", "Vulkan"]), (_make_sample(),), "잰"),
            ({**_make_table(), "_measuredOn": None}, (_make_sample(),), "잰"),
        )
        for table, list_sample, word in cases:
            with self.subTest(word=word, table=table["_scenarios"]):
                self.assertEqual(self.find(table, *list_sample), [(word, False)])

    def test_table_rows_must_match_scenarios(self) -> None:
        table = _make_table()
        table["_scenarios"]["game.testbed.load.removed"] = table["_scenarios"][SCENARIO.name]
        problems = find_budget_problems(table, [SCENARIO, LoadScenario("game.testbed.load.added", "added")], {SCENARIO.name: [_make_sample()]}, TAGS)
        self.assertEqual(sorted((problem.scenario, problem.regressed) for problem in problems), [("game.testbed.load.added", False), ("game.testbed.load.removed", False)])


class FillTest(unittest.TestCase):
    def test_fill_writes_rounded_median_and_condition(self) -> None:
        measured = {SCENARIO.name: [_make_sample(p95=10.004), _make_sample(p95=12.0), _make_sample(p95=11.0, mesh=99.96)]}
        filled = make_filled_table(_make_table(p95=None, measured_on=[]), [SCENARIO], measured, TAGS, 3)
        self.assertEqual(filled["_measuredOn"], list(CONDITION))
        self.assertEqual(filled["_scenarios"], {SCENARIO.name: {"_p95FrameMilliseconds": 11.0, "_peakMegabytes": {"Mesh": 100.0, "Texture": 10.0}}})
        self.assertEqual(find_budget_problems(filled, [SCENARIO], measured, TAGS), [], "채운 표는 같은 보고로 통과한다")

    def test_fill_refuses_partial_table(self) -> None:
        with self.assertRaisesRegex(CommandError, "보고가 2 개다"):
            make_filled_table(_make_table(), [SCENARIO], {SCENARIO.name: [_make_sample()] * 2}, TAGS, 3)
        mixed = [_make_sample(), _make_sample(), LoadSample(("Release", "Linux", "Vulkan"), 10.0, {"Mesh": 1.0, "Texture": 1.0}, {})]
        with self.assertRaisesRegex(CommandError, "조건이 섞였다"):
            make_filled_table(_make_table(), [SCENARIO], {SCENARIO.name: mixed}, TAGS, 3)


class CollectTest(unittest.TestCase):
    def test_reads_only_reports_after_marker(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            reports = {"1": (_make_report(9000, 0), 100.0), "2": (_make_report(16650, 300 * 1024 * 1024), 200.0), "3": (_make_report(1, 0, tracked=0), 300.0)}
            for pid, (report, mtime) in reports.items():
                path = root / SCENARIO.name / pid / "profile.report.json"
                path.parent.mkdir(parents=True)
                path.write_text(json.dumps(report), encoding="utf-8")
                os.utime(path, (mtime, mtime))
            measured, problems = collect_samples(root, [SCENARIO], 150.0)
            self.assertEqual([(item.p95_frame_ms, item.peak_megabytes["Mesh"]) for item in measured[SCENARIO.name]], [(16.65, 300.0)], "표지 앞 보고는 손 실행이다")
            self.assertEqual([problem.regressed for problem in problems], [False], "할당을 세지 않은 실행은 읽기 결함이다")


class RepositoryTableTest(unittest.TestCase):
    """저장소의 예산 표가 Content_Dev 의 부하 시나리오 · 엔진 설정 태그와 맞는가. 시나리오를 더하거나 지우고 표를 고치지 않으면 여기서 진다."""

    def test_table_rows_match_load_scenarios(self) -> None:
        table = require_table(REPO_ROOT / BUDGETS_PATH)
        names = [scenario.name for scenario in list_load_scenarios(REPO_ROOT)]
        self.assertEqual(sorted(table["_scenarios"]), names)
        tags = read_engine_tags(REPO_ROOT)
        for name, budget in table["_scenarios"].items():
            with self.subTest(name=name):
                self.assertEqual(sorted(budget), ["_p95FrameMilliseconds", "_peakMegabytes"])
                if budget["_peakMegabytes"] is not None:
                    self.assertEqual(sorted(budget["_peakMegabytes"]), tags)


if __name__ == "__main__":
    unittest.main()
