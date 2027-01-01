"""
부하 예산 비교기(`load_budget.py`) — 사양 층의 상한(평균 fps · 끊김 · 프로세스 메모리)과 층 실행의 인자, 규모마다의 예산 판정(시간은 다시 돌리고 수 · 메모리는 바로 진다), 증가율, 창 안의 메모리 기울기,
온라인 보고, 표 · 보고 결함, fill 의 중앙값, 측정 표와 두 측정의 비교(report), 시나리오 선언과 보고 읽기, 저장소 표의 문턱 칸.

실행: python -X utf8 Scripts/Test/verify/test_load_budget.py. 게임 · 빌드를 띄우지 않는다.
"""

from __future__ import annotations

import contextlib
import dataclasses
import io
import json
import os
import re
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError, require_table  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ProcessResult  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from verify import load_budget  # noqa: E402
from verify.ctest_items import CtestItem  # noqa: E402
from verify.load_budget import (  # noqa: E402
    BUDGETS_PATH, SETTINGS_SCHEMA_PATH, Limits, LoadBudgetCommand, Problem, collect_load_samples, collect_online_samples, find_budget_problems, find_measure_changes, find_online_problems, find_profile_problems, list_empty_budget_tests, list_profile_items, make_budget_row, make_filled_table,
    format_measure_table, make_measure_tables, make_preset_user_settings, make_report_lines, read_device_profile,
)
from verify.verify_record import read_marker_time  # noqa: E402
from verify.load_budget import (  # noqa: E402
    ONLINE_TEST_PREFIX, SEGMENT_FRAMES_KEY, SEGMENT_KEY, SEGMENT_WORST_KEY, ActionField, ConnectionField, LoadSample, LoadScenario, MemorySample, OnlineField, OnlineSample, ReportField, ScopeField, ScopeSample, SegmentSample, TagField,
    read_load_scenario,
)

REPO_ROOT = get_project_root()
TAGS = ["Mesh", "Texture"]
CONDITION = ("Release", "Windows", "Direct3D 12", "0")
SCOPE = "GT.Animation.evaluate"
SCENARIO = LoadScenario("game.testbed.load.characters", "Scenario.testbed.load.characters", (50, 200), (SCOPE,))
SEGMENT = "kit_shooter"
SCENARIO_WITH_SEGMENT = dataclasses.replace(SCENARIO, segments=(SEGMENT,))   # 구간 기록을 둔 시나리오
ONLINE = "online.chat_send_p99"
ONLINE_SMALL_TEST, ONLINE_LARGE_TEST = "OnlineLoadBot.load.chat_send_p99.x100", "OnlineLoadBot.load.chat_send_p99.x400"
# 문턱은 저장소 표와 따로 둔다 — 저장소 값을 고쳐도 판정 식의 테스트가 흔들리지 않는다(저장소 표는 RepositoryTableTest 가 본다).
HEADER = {
    "_allowed": {"_frameP50Milliseconds": {"_ratio": 1.15, "_margin": 0.5}, "_scopeP50Milliseconds": {"_ratio": 1.3, "_margin": 0.2},
                 "_p95FrameMilliseconds": {"_ratio": 1.5, "_margin": 2.0}, "_allocationsPerFrame": {"_ratio": 1.1, "_margin": 2.0},
                 "_peakMegabytes": {"_ratio": 1.1, "_margin": 2.0}, "_onlineP95Milliseconds": {"_ratio": 1.5, "_margin": 5.0}},
    "_growth": {"_maxTimeExponent": 1.3, "_minLargeMilliseconds": 0.2, "_listWaitScope": ["RT.wait"], "_minSmallMilliseconds": 0.02, "_maxCountExponent": 1.1, "_minLargeCount": 10.0, "_minLargeBytes": 65536,
                "_maxOnlineP95Ratio": 3.0, "_minOnlineP95Milliseconds": 50.0},
    "_memorySlope": {"_maxBytesPerRound": 28672, "_maxBlocksPerRound": 10},
    "_maxUnknownMemoryRatio": 0.001,
    "_slowScopeMilliseconds": 1.0, "_fillRuns": 3,
    "_systemReserveMegabytes": 1000, "_measuredDeviceProfile": "reference",
    "_deviceProfiles": {"minimum": {"_qualityPreset": "low", "_minFramesPerSecond": 25, "_hitchMilliseconds": 80.0, "_hitchMedianRatio": 1.5, "_maxHitchCount": 1, "_deviceMegabytes": 3000},
               "reference": {"_qualityPreset": "high", "_minFramesPerSecond": 20, "_hitchMilliseconds": 60.0, "_hitchMedianRatio": 1.5, "_maxHitchCount": 0, "_deviceMegabytes": 9000}},
}


def _make_sample(frame: float = 10.0, p95: float = 12.0, allocations: float = 100.0, scope: float = 1.0, calls: float = 50.0, mesh: float = 100.0, texture: float = 10.0,
                 texture_budget: float = 0.0, slope_bytes: float = 0.0, slope_blocks: float = 0.0, baseline: bool = True, condition: tuple[str, str, str, str] = CONDITION,
                 segment: SegmentSample | None = None, mean: float = 10.0, worst: tuple[float, ...] = (14.0, 13.0, 12.0), resident: float = 500.0, unknown: float = 0.0) -> LoadSample:
    """@p segment 를 주면 구간 `SEGMENT` 의 기록이 있는 표본이다."""
    return LoadSample(condition, frame, p95, mean, worst, resident, allocations, baseline, {SCOPE: ScopeSample(scope, calls)},
                      {"Mesh": MemorySample(mesh, 0.0, slope_bytes, slope_blocks), "Texture": MemorySample(texture, texture_budget), "Unknown": MemorySample(unknown)},
                      {SEGMENT: segment} if segment else {})


def _make_table(rows: dict[str, dict] | None = None, measured_on: list[str] | None = None) -> dict:
    """예산이 기본 표본과 같은 표. @p rows 는 `_scenarios` 를 통째로 바꾼다."""
    default = {SCENARIO.name: {str(scale): make_budget_row(SCENARIO, _make_sample(), TAGS) for scale in SCENARIO.scales}}
    return {**HEADER, "_measuredOn": list(CONDITION) if measured_on is None else measured_on, "_scenarios": default if rows is None else rows}


def _measure(small: LoadSample | None = None, large: LoadSample | None = None) -> dict[str, dict[int, list[LoadSample]]]:
    return {SCENARIO.name: {50: [small or _make_sample()], 200: [large or _make_sample()]}}


def _summarize(list_problem: list[Problem]) -> list[tuple[str, str, tuple[str, ...]]]:
    """(대상, 문제 글의 첫 낱말, 다시 돌릴 ctest 항목)."""
    return [(problem.subject.removeprefix(SCENARIO.name).strip(), problem.text.split(" ")[0], problem.rerun_tests) for problem in list_problem]


class BudgetRowTest(unittest.TestCase):
    """규모 하나를 예산 줄과 견준다."""

    def find(self, table: dict, small: LoadSample | None = None, large: LoadSample | None = None, scenario: LoadScenario = SCENARIO) -> list[tuple[str, str, tuple[str, ...]]]:
        return _summarize(find_budget_problems(table, [scenario], _measure(small, large), TAGS))

    def test_within_allowance_passes(self) -> None:
        sample = _make_sample(frame=11.4, p95=17.9, allocations=109.0, scope=1.29, mesh=109.0, texture=11.9)
        self.assertEqual(self.find(_make_table(), sample, sample), [], "칸마다 비율 · 절대 여유 가운데 큰 쪽 안")

    def test_time_over_budget_repeats_the_item(self) -> None:
        self.assertEqual(self.find(_make_table(), large=_make_sample(frame=11.6, p95=18.1, scope=1.31)),
                         [("x200", "프레임", (SCENARIO.test,)), ("x200", "p95", (SCENARIO.test,)), ("x200", "스코프", (SCENARIO.test,))])

    def test_counts_and_peaks_fail_without_rerun(self) -> None:
        """할당 수 · 태그 최고치는 다시 돌려도 같다."""
        self.assertEqual(self.find(_make_table(), small=_make_sample(allocations=110.1, mesh=110.1)), [("x50", "프레임당", ()), ("x50", "Mesh", ())])

    def test_small_values_use_absolute_margin(self) -> None:
        """10 MB 의 10 % 는 1 MB 라 흔들림에 진다. 절대 여유 2 MB 가 덮고, 그보다 넘으면 진다."""
        self.assertEqual(self.find(_make_table(), small=_make_sample(texture=12.1)), [("x50", "Texture", ())])

    def test_engine_budget_overrun_always_fails(self) -> None:
        rows = {SCENARIO.name: {str(scale): make_budget_row(SCENARIO, _make_sample(texture=30.0), TAGS) for scale in SCENARIO.scales}}
        sample = _make_sample(texture=30.0, texture_budget=25.0)
        self.assertEqual(self.find(_make_table(rows), sample, sample), [("x50", "Texture", ()), ("x200", "Texture", ())])

    def test_median_ignores_one_spike(self) -> None:
        measured = {SCENARIO.name: {50: [_make_sample(frame=30.0), _make_sample(frame=10.1), _make_sample(frame=10.2)], 200: [_make_sample()]}}
        self.assertEqual(find_budget_problems(_make_table(), [SCENARIO], measured, TAGS), [])

    def test_segments_use_frame_threshold_and_must_match_declaration(self) -> None:
        rows = {SCENARIO.name: {str(scale): make_budget_row(SCENARIO_WITH_SEGMENT, _make_sample(segment=SegmentSample(8.0, (12.0,))), TAGS) for scale in SCENARIO.scales}}
        within, over = _make_sample(segment=SegmentSample(9.1, (12.0,))), _make_sample(segment=SegmentSample(9.3, (12.0,)))
        self.assertEqual(self.find(_make_table(rows), within, within, SCENARIO_WITH_SEGMENT), [])
        self.assertEqual(self.find(_make_table(rows), within, over, SCENARIO_WITH_SEGMENT), [("x200", "구간", (SCENARIO.test,))])
        self.assertEqual(self.find(_make_table(rows), within, _make_sample(), SCENARIO_WITH_SEGMENT), [("x200", "구간", ())], "구간 기록이 사라졌으면 다시 돌려도 같다")
        self.assertEqual(self.find(_make_table(), within, within, SCENARIO_WITH_SEGMENT), [("x50", "예산이", ()), ("x200", "예산이", ())], "시나리오에 구간을 더하면 앞 줄은 빈 줄이다")
        self.assertEqual(list_empty_budget_tests(_make_table(), [SCENARIO_WITH_SEGMENT], [], TAGS), [SCENARIO.test], "fill 이 줄을 지우지 않아도 다시 잰다")
        self.assertEqual(list_empty_budget_tests(_make_table(rows), [SCENARIO_WITH_SEGMENT], [], TAGS), [])

    def test_table_and_report_errors_fail_without_rerun(self) -> None:
        row = make_budget_row(SCENARIO, _make_sample(), TAGS)
        cases = (
            ("빈 줄", _make_table({}), _measure(), [("x50", "예산이", ()), ("x200", "예산이", ())]),
            ("스코프 선언이 바뀜", _make_table({SCENARIO.name: {"50": row, "200": {**row, "_scopes": {}}}}), _measure(), [("x200", "예산이", ())]),
            ("태그가 바뀜", _make_table({SCENARIO.name: {"50": row, "200": {**row, "_peakMegabytes": {"Mesh": 100.0}}}}), _measure(), [("x200", "예산이", ())]),
            ("보고 없음", _make_table(), {SCENARIO.name: {50: [_make_sample()]}}, [("x200", "이번", ())]),
            ("조건 다름", _make_table(measured_on=["Release", "Linux", "Vulkan", "0"]), _measure(), [("예산 조건", "잰", ())]),
            ("조건 섞임", _make_table(), {SCENARIO.name: {50: [_make_sample(), _make_sample(condition=("Release", "Linux", "Vulkan", "0"))], 200: [_make_sample()]}}, [("x50", "잰", ())]),
            ("선언에 없는 규모", _make_table(), {SCENARIO.name: {**_measure()[SCENARIO.name], 800: [_make_sample()]}}, [("x800", "선언하지", ())]),
        )
        for label, table, measured, want in cases:
            with self.subTest(label):
                self.assertEqual(_summarize(find_budget_problems(table, [SCENARIO], measured, TAGS)), want)

    def test_changed_instrumentation_is_one_line_not_one_per_row(self) -> None:
        """계측 판이 다르면 모든 줄의 값이 함께 움직인다 — 줄마다의 초과가 아니라 한 줄이다. 층의 절대 상한은 그대로 본다."""
        sample = _make_sample(frame=20.0, allocations=200.0, mesh=200.0, condition=(*CONDITION[:3], "1"))
        self.assertEqual(self.find(_make_table(), sample, sample), [("예산 조건", "잰", ())])

    def test_stale_row_and_missing_report(self) -> None:
        table = _make_table()
        table["_scenarios"]["game.testbed.load.removed"] = table["_scenarios"][SCENARIO.name]
        table["_scenarios"][ONLINE] = {"100": {"_p95Milliseconds": {"chat": 10.0}}}
        self.assertEqual([(problem.subject, problem.rerun_tests) for problem in find_budget_problems(table, [SCENARIO], _measure(), TAGS)], [("game.testbed.load.removed", ())],
                         "온라인 줄은 부하 시나리오 파일이 없어도 된다")
        self.assertEqual(len(find_budget_problems(_make_table(), [SCENARIO], {}, TAGS)), 2, "보고가 없으면 진다")


class DeviceProfileTest(unittest.TestCase):
    """사양 층의 절대 상한 — 평균 fps · 끊김 · 프로세스 메모리."""

    def find(self, sample: LoadSample, profile: str = "minimum") -> list[tuple[str, str, tuple[str, ...]]]:
        return _summarize(find_profile_problems(SCENARIO, sample, read_device_profile(HEADER, profile)))

    def test_values_at_each_limit_pass(self) -> None:
        self.assertEqual(self.find(_make_sample(mean=40.0, resident=2000.0, worst=(200.0, 80.0, 80.0))), [], "25 fps · 기기 3000 - 예약 1000 MB · 끊김 한 번까지")

    def test_average_repeats_and_memory_fails_at_once(self) -> None:
        self.assertEqual(self.find(_make_sample(mean=40.1)), [("x50", "평균", (SCENARIO.test,))])
        self.assertEqual(self.find(_make_sample(resident=2001.0)), [("x50", "프로세스", ())])

    def test_hitch_needs_both_absolute_time_and_median_ratio(self) -> None:
        self.assertEqual(self.find(_make_sample(worst=(90.0, 81.0, 12.0))), [("x50", "끊김", (SCENARIO.test,))], "평균은 빨라도 중간에 튀면 진다")
        self.assertEqual(self.find(_make_sample(frame=1.0, worst=(79.0, 60.0, 50.0))), [], "짧은 프레임의 비율만 넘는 흔들림")
        self.assertEqual(self.find(_make_sample(frame=60.0, worst=(90.0, 90.0, 90.0))), [], "고르게 느린 장면은 평균이 잡는다")

    def test_hitch_counts_only_frames_inside_segments(self) -> None:
        """창 안에서 씬을 여는 프레임(469 ms)은 구간 밖이라 세지 않는다. 구간 안은 그 구간의 중앙값으로 본다."""
        opening = (469.0, 92.8, 69.4)
        self.assertEqual(self.find(_make_sample(worst=opening), "reference"), [("x50", "끊김", (SCENARIO.test,))], "구간이 없으면 창 전체가 측정 구간이다")
        self.assertEqual(self.find(_make_sample(worst=opening, segment=SegmentSample(5.5, (21.1,))), "reference"), [])
        inside = find_profile_problems(SCENARIO_WITH_SEGMENT, _make_sample(segment=SegmentSample(5.5, (60.1,))), read_device_profile(HEADER, "reference"))
        self.assertEqual([(problem.rerun_tests, f"60.0 ms 를 넘는 프레임(구간 {SEGMENT}, 중앙값 5.50 ms)" in problem.text, "끊김 1 번(60.1 ms)" in problem.text) for problem in inside], [((SCENARIO.test,), True, True)])
        self.assertEqual(self.find(_make_sample(frame=1.0, segment=SegmentSample(50.0, (70.0,))), "reference"), [], "창이 아니라 구간의 중앙값 50 ms 의 1.5 배가 문턱이다")
        self.assertEqual(self.find(_make_sample(segment=SegmentSample(5.5, (200.0, 12.0, 12.0)))), [], "끊김을 한 번 허용하는 층은 구간마다 한 번까지다")
        self.assertEqual(self.find(_make_sample(segment=SegmentSample(5.5, (200.0, 90.0, 12.0)))), [("x50", "끊김", (SCENARIO.test,))])
        with self.assertRaisesRegex(ConfigError, f"가장 긴 프레임 1 개\\(구간 {SEGMENT}\\)"):
            self.find(_make_sample(segment=SegmentSample(5.5, (21.1,))))

    def test_segment_hitch_names_scopes_of_its_worst_frame(self) -> None:
        """구간 안의 끊김은 그 프레임에서 창 중앙값보다 오래 걸린 스코프를 더 걸린 차례로 적는다. 늘 무거운 스코프(RT.Frame)는 그 프레임에서도 길지만 원인이 아니다."""
        def describe(worst_frame_scopes: dict[str, ScopeSample] | None, worst: tuple[float, ...] = (14.0, 13.0, 12.0)) -> str:
            """끊김 줄에서 스코프 설명만. @p worst_frame_scopes 가 None 이면 구간 기록이 없는 표본이다."""
            sample = _make_sample(worst=worst, segment=SegmentSample(5.5, (60.1,), worst_frame_scopes)) if worst_frame_scopes is not None else _make_sample(worst=worst)
            sample = dataclasses.replace(sample, scopes={**sample.scopes, "GT.Frame": ScopeSample(5.0, 1.0), "RT.Frame": ScopeSample(30.0, 1.0)})
            (problem,) = find_profile_problems(SCENARIO_WITH_SEGMENT, sample, read_device_profile(HEADER, "reference"))
            return problem.text.partition(" ms) · ")[2]

        frame = {SCOPE: ScopeSample(3.0, 50.0), "GT.Load.sync": ScopeSample(52.0, 1.0), "GT.Frame": ScopeSample(58.0, 1.0), "RT.Frame": ScopeSample(30.0, 1.0), "GT.Load.count": ScopeSample(0.0, 3.0)}
        self.assertEqual(describe(frame), f"그 프레임에서 창 중앙값(괄호)보다 긴 스코프: GT.Frame 58.0(5.0) · GT.Load.sync 52.0(0.0) · {SCOPE} 3.0(1.0) ms", "창에 없는 스코프의 중앙값은 0 이다")
        self.assertEqual(len(describe({f"GT.Step{index:02}": ScopeSample(10.0 + index, 1.0) for index in range(12)}).split(" · ")), 10, "더 걸린 시간이 큰 열 줄까지")
        self.assertEqual(describe({"RT.Frame": ScopeSample(30.0, 1.0)}), "그 프레임에 창 중앙값보다 긴 스코프가 없다(스코프 밖에서 걸린 시간이다)")
        self.assertIn("스코프 표가 비었다", describe({}))
        self.assertEqual(describe(None, worst=(90.0, 12.0, 12.0)), "", "창 전체의 긴 프레임에는 스코프 표가 없다")

    def test_profiles_differ_by_data(self) -> None:
        sample = _make_sample(worst=(70.0, 12.0, 12.0), resident=2500.0)
        self.assertEqual(self.find(sample), [("x50", "프로세스", ())])
        self.assertEqual(self.find(sample, "reference"), [("x50", "끊김", (SCENARIO.test,))])

    def test_check_applies_measured_profile_to_smallest_scale_only(self) -> None:
        slow = _make_sample(mean=51.0, worst=(200.0, 12.0, 12.0), resident=9000.0)
        table = _make_table()
        self.assertEqual(_summarize(find_budget_problems(table, [SCENARIO], _measure(large=slow), TAGS)), [])
        self.assertEqual(_summarize(find_budget_problems(table, [SCENARIO], _measure(small=slow), TAGS)), [("x50", "평균", (SCENARIO.test,)), ("x50", "끊김", (SCENARIO.test,)), ("x50", "프로세스", ())])

    def test_median_drops_a_single_hitch(self) -> None:
        once = [_make_sample(worst=(200.0, 90.0, 12.0)), _make_sample(), _make_sample()]
        always = [_make_sample(worst=(worst, 12.0, 12.0)) for worst in (200.0, 70.0, 65.0)]
        for samples, want in ((once, []), (always, [("x50", "끊김", (SCENARIO.test,))])):
            self.assertEqual(_summarize(find_budget_problems(_make_table(), [SCENARIO], {SCENARIO.name: {50: samples, 200: [_make_sample()]}}, TAGS)), want)
        rows = {SCENARIO.name: {str(scale): make_budget_row(SCENARIO_WITH_SEGMENT, _make_sample(segment=SegmentSample(8.0, (12.0,))), TAGS) for scale in SCENARIO.scales}}
        for list_max, want in (((200.0, 12.0, 12.0), []), ((200.0, 70.0, 65.0), [("x50", "끊김", (SCENARIO.test,))])):
            measured = {SCENARIO.name: {50: [_make_sample(segment=SegmentSample(8.0, (longest,), {f"GT.Load{longest:.0f}": ScopeSample(longest, 1.0)})) for longest in list_max],
                                        200: [_make_sample(segment=SegmentSample(8.0, (12.0,)))]}}
            list_problem = find_budget_problems(_make_table(rows), [SCENARIO_WITH_SEGMENT], measured, TAGS)
            self.assertEqual(_summarize(list_problem), want, "구간의 가장 긴 프레임도 세 실행의 중앙값이다")
            self.assertEqual(["GT.Load70 70.0(0.0) ms" in problem.text for problem in list_problem], [True] * len(want), "스코프 표는 가장 긴 프레임이 중앙인 실행의 것이다")

    def test_bad_table_stops(self) -> None:
        with self.assertRaisesRegex(ConfigError, "_maxHitchCount"):
            self.find(_make_sample(worst=(12.0,)))
        with self.assertRaisesRegex(ConfigError, "handheld"):
            read_device_profile(HEADER, "handheld")
        row = {key: value for key, value in HEADER["_deviceProfiles"]["minimum"].items() if key != "_deviceMegabytes"}
        with self.assertRaisesRegex(ConfigError, "_deviceMegabytes"):
            read_device_profile({**HEADER, "_deviceProfiles": {"minimum": row}}, "minimum")


class DeviceProfileRunTest(unittest.TestCase):
    """층으로 돌리기 — 프로세스는 띄우지 않고 명령 · 설정 파일 · 다시 돌리기만 본다."""

    def run_profile(self, list_worst: list[float], return_code: int = 0) -> tuple[int, list[dict], str, mock.Mock]:
        """실행마다 가장 긴 프레임이 @p list_worst 인 보고를 남기는 App 으로 minimum 층을 돈다. (종료 코드, 실행마다 받은 설정, 출력, 메모리 상한 호출)"""
        list_settings: list[dict] = []
        output = io.StringIO()
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(output):
            root = Path(folder)
            (root / "Testing").mkdir()

            def run(command: list[str], **_: object) -> ProcessResult:
                index = len(list_settings)
                self.assertIn("-scenario-scale=50", command, "층은 가장 작은 규모만 잰다")
                list_settings.append(json.loads(Path(command[-1].partition("=")[2]).read_text(encoding="utf-8")))
                if return_code == 0:
                    path = root / f"{SCENARIO.name}/{index}/profile.report.json"
                    path.parent.mkdir(parents=True)
                    path.write_text(json.dumps({**_make_report(50), ReportField._listWorstFrameMicro: [int(list_worst[index] * 1000)] * 2}), encoding="utf-8")
                return ProcessResult(return_code)

            items = [CtestItem(SCENARIO.test, ("App", "-unattended"), folder)]
            with mock.patch.object(load_budget, "run_process", side_effect=run), mock.patch.object(load_budget, "read_ctest_items", return_value=items), \
                    mock.patch.object(load_budget, "limit_process_memory") as limit, mock.patch.object(load_budget, "get_machine_slots"), mock.patch.object(load_budget.time, "time", return_value=0.0):
                code = LoadBudgetCommand._run_profile(HEADER, read_device_profile(HEADER, "minimum"), {"values": {"graphics.quality": "low"}}, [SCENARIO], root, root)
        return code, list_settings, output.getvalue(), limit

    def test_runs_smallest_scale_with_preset_and_memory_limit(self) -> None:
        code, list_settings, output, limit = self.run_profile([12.0])
        self.assertEqual((code, list_settings), (0, [{"values": {"graphics.quality": "low"}}]))
        limit.assert_called_once_with(2000 * 1024 * 1024)
        self.assertIn("구간을 둔 시나리오의 창 전체에서 긴 프레임", output, "구간 밖의 긴 프레임은 층 실행에서도 표로 남는다")

    def test_hitch_is_repeated_and_uses_median(self) -> None:
        self.assertEqual([self.run_profile(worst)[0] for worst in ([90.0, 12.0, 12.0], [90.0, 90.0, 12.0])], [0, 1])
        self.assertEqual(len(self.run_profile([90.0, 12.0, 12.0])[1]), 3)

    def test_failed_run_is_a_problem(self) -> None:
        code, list_settings, output, _ = self.run_profile([], return_code=-1)
        self.assertEqual((code, len(list_settings)), (1, 1))
        self.assertIn("메모리 상한 2000 MB", output)

    def test_missing_ctest_item_stops(self) -> None:
        with self.assertRaisesRegex(CommandError, re.escape(SCENARIO.test)):
            list_profile_items([SCENARIO], [])

    def test_repository_profiles_name_real_presets(self) -> None:
        """저장소 표의 층마다 프리셋이 엔진 설정 스키마에 있고, 수 설정은 수로 적힌다(글로 적으면 엔진이 거절한다). 사용자 지시: 최소 층은 30 fps 이상 · 8 GB 기기."""
        schema = ElementTree.parse(REPO_ROOT / SETTINGS_SCHEMA_PATH).getroot()
        table = require_table(REPO_ROOT / BUDGETS_PATH)
        for name in table["_deviceProfiles"]:
            profile = read_device_profile(table, name)
            values = make_preset_user_settings(schema, profile.quality_preset)["values"]
            self.assertEqual((values["graphics.quality"], values["graphics.renderQuality"]), (profile.quality_preset, profile.quality_preset))
            self.assertIsInstance(values["graphics.renderScale"], float)
            self.assertGreater(profile.max_process_megabytes, 0)
        self.assertGreaterEqual(table["_deviceProfiles"]["minimum"]["_minFramesPerSecond"], 30)
        self.assertEqual(table["_deviceProfiles"]["minimum"]["_deviceMegabytes"], 8192)
        with self.assertRaisesRegex(ConfigError, "프리셋 potato"):
            make_preset_user_settings(schema, "potato")

    def test_repository_wait_scopes_name_real_scopes(self) -> None:
        """저장소 표의 대기 스코프는 코드에 있는 구간 이름이다. 이름이 바뀌면 그 줄이 조용히 죽어 대기가 다시 증가율로 진다(instance_churn 의 GT.Packet.submit 0.03 → 0.98 ms, 지수 2.47)."""
        list_wait = require_table(REPO_ROOT / BUDGETS_PATH)["_growth"]["_listWaitScope"]
        source = "".join(path.read_text(encoding="utf-8") for path in sorted((REPO_ROOT / "Source/Engine").rglob("*.cpp")))
        service_prefix = "GT.Scene.serviceJob."
        for name in list_wait:
            # 씬 서브시스템의 마무리 구간은 접두사 + 서브시스템 이름으로 등록된다(SceneSubsystemList).
            is_service = name.startswith(service_prefix)
            expected = f'SW_SUBSYSTEM_NAME( "{name[len(service_prefix):]}"' if is_service else f'SW_PROFILE_SCOPE( "{name}" )'
            self.assertIn(expected, source)


class SampleProblemTest(unittest.TestCase):
    """예산 줄 없이도 보이는 결함 — 선언한 스코프, 메모리 기준선 · 기울기, 증가율."""

    def find(self, small: LoadSample | None = None, large: LoadSample | None = None, scenario: LoadScenario = SCENARIO) -> list[tuple[str, str, tuple[str, ...]]]:
        """예산이 잰 값과 같은 표로 본다(예산 줄의 문제를 섞지 않는다)."""
        measured = _measure(small, large)
        rows = {scenario.name: {str(scale): make_budget_row(SCENARIO, samples[0], TAGS) for scale, samples in measured[SCENARIO.name].items()}}
        return _summarize(find_budget_problems(_make_table(rows), [scenario], measured, TAGS))

    def test_declared_scope_missing_from_report(self) -> None:
        sample = dataclasses.replace(_make_sample(), scopes={})
        rows = {SCENARIO.name: {str(scale): make_budget_row(SCENARIO, _make_sample(), TAGS) for scale in SCENARIO.scales}}
        self.assertEqual(_summarize(find_budget_problems(_make_table(rows), [SCENARIO], _measure(large=sample), TAGS)), [("x200", "선언한", ())])

    def test_memory_needs_baseline(self) -> None:
        """추적이 창에서야 켜진 보고는 태그 값이 0 에 가깝다 — 예산과 견주지 않고 진다."""
        self.assertEqual(self.find(small=_make_sample(baseline=False, mesh=0.0)), [("x50", "할당", ())])

    def test_unknown_memory_ratio(self) -> None:
        """태그 없는 몫이 CPU 태그 합(GPU 제외)의 0.1 % 를 넘으면 다시 돌리지 않고 진다. 줄이 없는 보고도 진다."""
        within = _make_sample(mesh=100.0, texture=10.0, unknown=0.11)
        self.assertEqual(self.find(large=dataclasses.replace(within, memory={**within.memory, "GPU": MemorySample(0.0)})), [], "110.11 MB 의 0.1 % 는 0.110 MB 다")
        over = _make_sample(mesh=100.0, texture=10.0, unknown=0.12)
        self.assertEqual(self.find(large=dataclasses.replace(over, memory={**over.memory, "GPU": MemorySample(1000.0)})), [("x200", "Unknown", ())], "GPU 는 분모가 아니다")
        untracked = _make_sample()
        self.assertEqual(self.find(large=dataclasses.replace(untracked, memory={tag: row for tag, row in untracked.memory.items() if tag != "Unknown"})), [("x200", "보고에", ())])

    def test_memory_slope_inside_window(self) -> None:
        self.assertEqual(self.find(large=_make_sample(slope_bytes=28672, slope_blocks=10)), [], "문턱까지는 통과")
        self.assertEqual(self.find(large=_make_sample(slope_bytes=28673)), [("x200", "Mesh", ())])
        self.assertEqual(self.find(large=_make_sample(slope_blocks=11)), [("x200", "Mesh", ())])
        growing = dataclasses.replace(SCENARIO, steady_memory=False)
        self.assertEqual(self.find(large=_make_sample(slope_bytes=1 << 20), scenario=growing), [], "내용이 원래 늘어나는 시나리오는 기울기를 보지 않는다")

    def test_time_growth_repeats_both_scales(self) -> None:
        """규모 4 배에 6.1 배(지수 1.3)까지다. 넘으면 두 규모를 다시 돌려 중앙값으로 본다."""
        self.assertEqual(self.find(_make_sample(scope=1.0), _make_sample(scope=6.0)), [])
        self.assertEqual(self.find(_make_sample(scope=1.0), _make_sample(scope=6.2)), [("x50→x200", SCOPE, (SCENARIO.test,))])
        self.assertEqual(self.find(_make_sample(scope=0.01), _make_sample(scope=0.19)), [], "큰 규모에서도 작은 스코프는 보지 않는다")
        self.assertEqual(self.find(_make_sample(scope=0.019), _make_sample(scope=1.0)), [], "작은 규모의 값이 눈금 아래면 지수를 믿을 수 없다")
        small, large = (dataclasses.replace(_make_sample(), scopes={**_make_sample().scopes, "RT.wait": ScopeSample(time, 1.0)}) for time in (0.05, 1.44))
        self.assertEqual(self.find(small, large), [], "GPU 를 기다리는 스코프는 일이 아니다")

    def test_count_growth_fails_without_rerun(self) -> None:
        """호출 수 · 할당 수는 실행마다 같다. 4 배에 4.6 배(지수 1.1)까지다."""
        self.assertEqual(self.find(_make_sample(calls=50, allocations=100), _make_sample(calls=229, allocations=459)), [])
        self.assertEqual(self.find(_make_sample(calls=50), _make_sample(calls=231)), [("x50→x200", SCOPE, ())])
        self.assertEqual(self.find(_make_sample(allocations=100), _make_sample(allocations=461)), [("x50→x200", "프레임당", ())])
        self.assertEqual(self.find(_make_sample(calls=0), _make_sample(calls=9)), [], "큰 규모에서 프레임당 10 회 아래는 보지 않는다")

    def test_unit_counters_are_not_call_counts(self) -> None:
        """이름이 단위로 끝나는 카운터의 합은 호출 수가 아니다. 시간 합은 보지 않고, 바이트는 64 KB 부터 본다."""
        def make(name: str, calls: float) -> LoadSample:
            sample = _make_sample()
            return dataclasses.replace(sample, scopes={**sample.scopes, name: ScopeSample(0.0, calls)})
        self.assertEqual(self.find(make("GT.phaseNanos", 100), make("GT.phaseNanos", 900000)), [])
        self.assertEqual(self.find(make("RT.uploadedBytes", 7), make("RT.uploadedBytes", 892)), [], "업로드 할당 단위 아래")
        self.assertEqual(self.find(make("RT.uploadedBytes", 1000), make("RT.uploadedBytes", 70000)), [("x50→x200", "RT.uploadedBytes", ())])
        for prefix in ("Task.CallerChunks.", "Task.WorkerChunks."):
            self.assertEqual(self.find(make(f"{prefix}A.cpp:1", 1), make(f"{prefix}A.cpp:1", 49)), [], "병렬 문턱을 넘으면 청크 수는 뛴다")


class OnlineTest(unittest.TestCase):
    def find(self, small: OnlineSample, large: OnlineSample) -> list[tuple[str, str, tuple[str, ...]]]:
        table = _make_table({ONLINE: {"100": {"_p95Milliseconds": {"chat": 10.0}}, "400": {"_p95Milliseconds": {"chat": 10.0}}}})
        measured = {ONLINE: {scale: [sample] for scale, sample in ((100, small), (400, large)) if sample is not None}}
        return [(problem.subject.removeprefix(ONLINE).strip(), problem.text.split(" ")[0], problem.rerun_tests) for problem in find_online_problems(table, measured)]

    def test_latency_budget_and_growth(self) -> None:
        passing = OnlineSample(0, 0, {"chat": 14.9})
        self.assertEqual(self.find(passing, passing), [], "예산 10 ms 의 1.5 배 · +5 ms 가운데 큰 쪽 안")
        self.assertEqual(self.find(passing, OnlineSample(0, 0, {"chat": 15.1})), [("x400", "chat", (ONLINE_LARGE_TEST,))])
        self.assertEqual(self.find(OnlineSample(0, 0, {"chat": 1.0}), OnlineSample(0, 0, {"chat": 14.0})), [], "작은 규모의 3 배를 넘어도 50 ms 까지는 통과")

    def test_growth_uses_next_bot_count(self) -> None:
        table = _make_table({ONLINE: {"100": {"_p95Milliseconds": {"chat": 20.0}}, "400": {"_p95Milliseconds": {"chat": 60.0}}}})
        measured = {ONLINE: {100: [OnlineSample(0, 0, {"chat": 20.0})], 400: [OnlineSample(0, 0, {"chat": 61.0})]}}
        self.assertEqual([(problem.subject, problem.rerun_tests) for problem in find_online_problems(table, measured)],
                         [(f"{ONLINE} x100→x400", (ONLINE_SMALL_TEST, ONLINE_LARGE_TEST))])

    def test_errors_and_dropped_arrivals_fail_without_rerun(self) -> None:
        self.assertEqual(self.find(OnlineSample(1, 0, {"chat": 1.0}), OnlineSample(0, 2, {"chat": 1.0})), [("x100", "오류", ()), ("x400", "오류", ())])
        self.assertEqual(self.find(OnlineSample(0, 0, {"chat": 1.0}, 1), OnlineSample(0, 0, {"chat": 1.0})), [("x100", "오류", ())], "첫 접속에 진 봇은 오류 수에 없다")

    def test_item_without_row_and_report(self) -> None:
        """예산 줄이 없는 새 항목이 보고를 남기지 않으면 표에도 보고에도 이름이 없다. ctest 목록으로 찾는다."""
        self.assertEqual(find_online_problems(_make_table({}), {}), [])
        self.assertEqual([problem.subject for problem in find_online_problems(_make_table({}), {}, list_test=[SCENARIO.test, ONLINE_SMALL_TEST])], [f"{ONLINE} x100"])

    def test_missing_report_and_missing_row(self) -> None:
        passing = OnlineSample(0, 0, {"chat": 1.0})
        self.assertEqual(self.find(passing, None), [("x400", "이번", ())])
        self.assertEqual(self.find(passing, OnlineSample(0, 0, {"login": 1.0})), [("x400", "예산이", ())], "잰 동작이 예산 줄과 다르다")
        self.assertEqual([problem.text.split(" ")[0] for problem in find_online_problems(_make_table({}), {ONLINE: {100: [passing]}})], ["예산이"])

    def test_check_names_no_rerun_items_when_rerun_gives_the_same_failure(self) -> None:
        """다시 돌려도 같은 결함(보고 없음)이면 끝 줄 LOAD_OVER_BUDGET= 를 찍지 않는다 — load 단계가 다시 돌리지 않고 진다."""
        output = io.StringIO()
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(output):
            code = LoadBudgetCommand._validate_budgets(_make_table(), TAGS, [SCENARIO], Path(folder), [SCENARIO.test], 0.0)
        self.assertNotEqual(code, 0)
        self.assertFalse(any(line.startswith("LOAD_OVER_BUDGET=") for line in output.getvalue().splitlines()))


class FillTest(unittest.TestCase):
    def fill(self, table: dict, measured: dict, online: dict | None = None, **options: object) -> tuple[dict, list[Problem]]:
        return make_filled_table(table, [SCENARIO], measured, online or {}, TAGS, 3, **options)

    def test_fill_writes_rounded_median_and_condition(self) -> None:
        measured = {SCENARIO.name: {scale: [_make_sample(frame=10.0004), _make_sample(frame=12.0), _make_sample(frame=11.0, mesh=99.96)] for scale in SCENARIO.scales}}
        online = {ONLINE: {100: [OnlineSample(0, 0, {"chat": 12.34})]}}
        filled, list_problem = self.fill(_make_table({}, measured_on=[]), measured, online)
        self.assertEqual(list_problem, [])
        self.assertEqual(filled["_measuredOn"], list(CONDITION))
        self.assertEqual(filled["_scenarios"][SCENARIO.name]["200"], {"_frameP50Milliseconds": 11.0, "_p95FrameMilliseconds": 12.0, "_allocationsPerFrame": 100.0,
                                                                     "_scopes": {SCOPE: 1.0}, "_peakMegabytes": {"Mesh": 100.0, "Texture": 10.0}})
        self.assertEqual(filled["_scenarios"][ONLINE], {"100": {"_p95Milliseconds": {"chat": 12.3}}})
        self.assertEqual(find_budget_problems(filled, [SCENARIO], measured, TAGS) + find_online_problems(filled, online), [], "채운 표는 같은 보고로 통과한다")
        self.assertEqual(list_empty_budget_tests(filled, [SCENARIO], [SCENARIO.test, ONLINE_SMALL_TEST], TAGS), [])

    def test_fill_refuses_problems_and_keeps_other_rows(self) -> None:
        """느린 값이 기준이 되지 않게, 결함이 보이는 시나리오는 줄을 지우고 채우지 않는다. 고르지 않은 시나리오의 줄은 그대로 둔다."""
        other = LoadScenario("game.testbed.load.other", "Scenario.testbed.load.other", (1,), (SCOPE,))
        kept = {"1": make_budget_row(other, _make_sample(), TAGS)}
        table = _make_table({SCENARIO.name: {"50": {}}, other.name: kept, "game.testbed.load.removed": kept})
        three = [_make_sample()] * 3
        cases = (
            ("보고가 모자람", {SCENARIO.name: {50: three, 200: three[:2]}}, frozenset(), "ctest"),
            ("ctest 가 짐", {SCENARIO.name: {50: three, 200: three}}, frozenset({SCENARIO.test}), "ctest"),
            ("증가율", {SCENARIO.name: {50: three, 200: [_make_sample(scope=8.0)] * 3}}, frozenset(), SCOPE),
            ("기울기", {SCENARIO.name: {50: three, 200: [_make_sample(slope_blocks=99)] * 3}}, frozenset(), "Mesh"),
        )
        for label, measured, set_failed, word in cases:
            with self.subTest(label):
                filled, list_problem = make_filled_table(table, [SCENARIO, other], measured, {}, TAGS, 3, set_failed)
                self.assertEqual([problem.text.split(" ")[0] for problem in list_problem], [word])
                self.assertEqual(filled["_scenarios"], {other.name: kept}, "지운 시나리오의 낡은 줄도 함께 빠진다")
        self.assertEqual(list_empty_budget_tests(table, [SCENARIO, other], [SCENARIO.test, ONLINE_SMALL_TEST, ONLINE_LARGE_TEST], TAGS),
                         sorted([ONLINE_SMALL_TEST, ONLINE_LARGE_TEST, SCENARIO.test]), "한 규모라도 비면 다시 잰다")

    def test_fill_refuses_mixed_conditions(self) -> None:
        other = LoadScenario("game.testbed.load.other", "Scenario.testbed.load.other", (1,), (SCOPE,))
        table = _make_table({other.name: {"1": make_budget_row(other, _make_sample(), TAGS)}})
        linux = {SCENARIO.name: {scale: [_make_sample(condition=("Release", "Linux", "Vulkan", "0"))] * 3 for scale in SCENARIO.scales}}
        with self.assertRaisesRegex(CommandError, "조건이 섞였다"):
            make_filled_table(table, [SCENARIO, other], linux, {}, TAGS, 3)
        filled, _ = make_filled_table(table, [SCENARIO, other], linux, {}, TAGS, 3, remeasure=True)
        self.assertEqual((filled["_measuredOn"], sorted(filled["_scenarios"])), (["Release", "Linux", "Vulkan", "0"], [SCENARIO.name]), "--all 은 앞 줄 없이 새로 쓴다")


def _make_report(scale: int, pacing_micro: int = 9000, mesh_bytes: int = 0, tracked: int = 1) -> dict:
    """`FrameProfileReport` 가 쓰는 칸 가운데 비교기가 읽는 것."""
    rows = [{TagField._name: tag, TagField._peakBytes: peak, TagField._budgetBytes: 0, TagField._slopeBytesPerRound: 512, TagField._slopeBlocksPerRound: 2}
            for tag, peak in (("Mesh", mesh_bytes), ("Texture", 1024 * 1024))]
    # 같은 이름이 두 줄이면(그룹이 다르다) 호출은 더하고 시간은 긴 쪽이다
    scopes = [{ScopeField._name: SCOPE, ScopeField._p50Micro: 1500, ScopeField._callsPerFrameX10: 10}, {ScopeField._name: SCOPE, ScopeField._p50Micro: 700, ScopeField._callsPerFrameX10: 25}]
    return {ReportField._build: CONDITION[0], ReportField._platform: CONDITION[1], ReportField._rhiBackend: CONDITION[2], ReportField._instrumentationVersion: int(CONDITION[3]), ReportField._scale: scale,
            ReportField._allocationTracked: tracked, ReportField._bMemoryBaseline: True, ReportField._pacingMedianMicro: pacing_micro, ReportField._p95FrameMicro: 16650,
            ReportField._microPerFrame: 9500, ReportField._listWorstFrameMicro: [40000, 20000], ReportField._peakResidentBytes: 700 * 1024 * 1024,
            ReportField._allocationsPerFrameX10: 1234, ReportField._listMemoryTag: rows, ReportField._listScope: scopes}


class ReadTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, relative: str, document: dict, mtime: float) -> Path:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(document), encoding="utf-8")
        os.utime(path, (mtime, mtime))
        return path

    def test_reads_reports_after_marker_by_scale(self) -> None:
        self.write(f"{SCENARIO.name}/1/profile.report.json", _make_report(50), 100.0)
        self.write(f"{SCENARIO.name}/2/profile.report.json", _make_report(200, mesh_bytes=300 * 1024 * 1024), 200.0)
        worst_frame = [{ScopeField._name: "GT.Load.sync", ScopeField._p50Micro: 19500, ScopeField._callsPerFrameX10: 20}]
        self.write(f"{SCENARIO.name}/2/kit_shooter.json", {"frames": 2, "p50Ms": 7.5, "maxMs": 21.0, "worstMs": [21.0, 9.0, 0.0], "worstFrameScopes": worst_frame}, 200.0)
        self.write(f"{SCENARIO.name}/2/report.json", {"result": "Passed"}, 200.0)
        self.write(f"{SCENARIO.name}/3/profile.report.json", _make_report(50, tracked=0), 300.0)
        self.write("game.other.profile/4/profile.report.json", _make_report(1), 300.0)
        measured, list_problem = collect_load_samples(self.root, [SCENARIO], 150.0)
        self.assertEqual(sorted(measured), [SCENARIO.name], "부하 시나리오가 아닌 실행의 보고는 뺀다")
        self.assertEqual(sorted(measured[SCENARIO.name]), [200], "표지 앞 보고는 손 실행이다")
        sample = measured[SCENARIO.name][200][0]
        self.assertEqual((sample.condition, sample.frame_p50_ms, sample.p95_frame_ms, sample.allocations_per_frame, sample.memory_baseline), (CONDITION, 9.0, 16.65, 123.4, True))
        self.assertEqual((sample.frame_mean_ms, sample.worst_frame_ms, sample.peak_resident_megabytes), (9.5, (40.0, 20.0), 700.0))
        self.assertEqual(sample.scopes, {SCOPE: ScopeSample(1.5, 3.5)})
        self.assertEqual(sample.memory["Mesh"], MemorySample(300.0, 0.0, 512, 2))
        self.assertEqual(sample.segments, {"kit_shooter": SegmentSample(7.5, (21.0, 9.0, 0.0), {"GT.Load.sync": ScopeSample(19.5, 2.0)})}, "p50Ms 칸이 있는 기록만 구간이다")
        self.assertEqual([(problem.subject, problem.rerun_tests) for problem in list_problem], [(SCENARIO.name, ())], "할당을 세지 않은 실행은 읽기 결함이다")

    def test_unknown_process_memory_is_a_read_error(self) -> None:
        """운영체제가 답하지 못한 0 을 "상한 안" 으로 읽지 않는다."""
        self.write(f"{SCENARIO.name}/1/profile.report.json", {**_make_report(50), ReportField._peakResidentBytes: 0}, 200.0)
        measured, list_problem = collect_load_samples(self.root, [SCENARIO], 150.0)
        self.assertEqual((measured, [problem.subject for problem in list_problem]), ({}, [SCENARIO.name]))

    def test_segment_without_longest_frame_is_a_read_error(self) -> None:
        """가장 긴 프레임들이 없는 구간 기록(그 칸이 생기기 전의 App 이 쓴 것) · 프레임이 하나도 없는 구간 · 스코프 표가 없는 기록(옛 빌드)을 "끊김 없음" · "프로파일러가 꺼진 프레임" 으로 읽지 않는다."""
        for label, record in (("worstMs 없음", {"frames": 300, "p50Ms": 7.5, "maxMs": 21.0, "worstFrameScopes": []}),
                              ("프레임 0 개", {"frames": 0, "p50Ms": 0.0, "maxMs": 0.0, "worstMs": [0.0, 0.0], "worstFrameScopes": []}),
                              ("스코프 표 없음", {"frames": 300, "p50Ms": 7.5, "maxMs": 21.0, "worstMs": [21.0, 9.0]})):
            with self.subTest(label):
                self.write(f"{SCENARIO.name}/1/profile.report.json", _make_report(50), 200.0)
                self.write(f"{SCENARIO.name}/1/kit_shooter.json", record, 200.0)
                measured, list_problem = collect_load_samples(self.root, [SCENARIO], 150.0)
                self.assertEqual((measured, [problem.subject for problem in list_problem]), ({}, [SCENARIO.name]))

    def test_segment_keys_are_what_the_app_writes(self) -> None:
        """구간 기록의 칸 이름은 C++ `AutomationFrameStats::toJSON` 이 쓰는 글자다. 한쪽만 바꾸면 모든 구간이 읽기 결함이 된다."""
        source = (REPO_ROOT / "Source/Dev/Tools/Automation/AutomationFrameStats.cpp").read_text(encoding="utf-8")
        for key in (SEGMENT_KEY, SEGMENT_FRAMES_KEY, SEGMENT_WORST_KEY):
            self.assertIn(f'writer.key( "{key}" )', source)

    def test_missing_marker_stops(self) -> None:
        self.assertEqual(read_marker_time(self.write("ctest.start", {}, 150.0)), 150.0)
        with self.assertRaisesRegex(CommandError, "--since 표지가 없다"):
            read_marker_time(self.root / "none.start")

    def test_reads_online_report_by_bot_count(self) -> None:
        actions = [{ActionField._actionName: "chat", ActionField._p95Us: 12500, ActionField._errorCount: 1}, {ActionField._actionName: "login", ActionField._p95Us: 800, ActionField._errorCount: 2}]
        self.write(f"{ONLINE}/9/loadbot.report.json", {OnlineField._botCount: 400, OnlineField._droppedArrivalCount: 4, OnlineField._listAction: actions, OnlineField._connection: {ConnectionField._failed: 5}}, 200.0)
        measured, list_problem = collect_online_samples(self.root, 150.0)
        self.assertEqual((measured, list_problem), ({ONLINE: {400: [OnlineSample(3, 4, {"chat": 12.5, "login": 0.8}, 5)]}}, []))

    def test_scenario_declaration(self) -> None:
        def read(load: str) -> LoadScenario:
            path = self.root / "Content/game/hub/dev/automation/testbed/load/townsfolk.scenario.xml"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f'<Scenario name="game.testbed.load.townsfolk">{load}</Scenario>', encoding="utf-8")
            return read_load_scenario(path, "automation")

        self.assertEqual(read('<Load frames="900" scales="50,200" scope="GT.A, RT.B" steadyMemory="false"/>'),
                         LoadScenario("game.testbed.load.townsfolk", "Scenario.testbed.load.townsfolk", (50, 200), ("GT.A", "RT.B"), False))
        self.assertEqual(read('<Load frames="900" scales="1" scope="GT.A"/>').scales, (1,))
        self.assertEqual(read('<Load frames="900" scales="1" scope="GT.A"/><BeginFrameStats/><EndFrameStats file="kit_a.json"/><BeginFrameStats/><EndFrameStats file="kit_b.json"/>').segments,
                         ("kit_a", "kit_b"), "구간 기록의 이름은 파일 줄기다")
        for load in ("", '<Load duration="20"/>', '<Load frames="900" scales="200,50" scope="GT.A"/>', '<Load frames="900" scales="0,4" scope="GT.A"/>',
                     '<Load frames="900" scales="4,4" scope="GT.A"/>', '<Load frames="900" scales="N" scope="GT.A"/>'):
            with self.subTest(load=load), self.assertRaises(ValueError):
                read(load)


class OnlineDeclarationTest(unittest.TestCase):
    """온라인 부하 항목의 선언(Test/Integration/CMakeLists.txt)과 시나리오 JSON — 이름 · 인자가 비교기의 약속과 맞고, 어느 규모에서도 도착을 버리지 않는 값이다."""

    def setUp(self) -> None:
        text = (REPO_ROOT / "Test/Integration/CMakeLists.txt").read_text(encoding="utf-8")
        list_scenario = re.search(r"foreach\(online_load_scenario IN ITEMS ([^)]+)\)", text)
        list_scale = re.search(r"foreach\(online_load_clients IN ITEMS ([^)]+)\)", text)
        assert list_scenario and list_scale, "온라인 부하 항목의 foreach 를 찾지 못했다"
        self.text = text
        self.list_scenario = list_scenario.group(1).split()
        self.list_scale = [int(scale) for scale in list_scale.group(1).split()]

    def test_five_scenarios_at_two_scales(self) -> None:
        self.assertEqual(sorted(self.list_scenario), ["chat_send_p99", "friend_presence_fanout", "game_udp_session", "ledger_mix", "login_storm"])
        self.assertEqual(self.list_scale, [100, 400])
        self.assertIn(ONLINE_TEST_PREFIX + "${online_load_scenario}.x${online_load_clients}", self.text)
        for argument in ("--clients=${online_load_clients}", "--automation-report", "--max-error-percent=0"):
            self.assertIn(argument, self.text)

    def test_scenarios_scale_without_dropping_arrivals(self) -> None:
        for name in self.list_scenario:
            with self.subTest(scenario=name):
                scenario = json.loads((REPO_ROOT / f"Source/Programs/OnlineLoadBot/Scenarios/{name}.json").read_text(encoding="utf-8"))
                load = scenario["_load"]
                self.assertEqual(load["_clients"], self.list_scale[0], "시나리오의 봇 수가 작은 규모다")
                rate = scenario.get("_arrivalRatePerSecond")
                self.assertEqual(rate is not None, scenario["_executor"] == "constant_arrival_rate")
                if rate is None:
                    continue
                self.assertLessEqual(rate * load["_duration"], load["_clients"], "도착이 봇 풀보다 많으면 버린다")
                for scale in self.list_scale:
                    self.assertEqual(rate * scale % load["_clients"], 0, "봇은 정수가 아닌 도착률을 거절한다")

    def test_run_length_covers_the_waits(self) -> None:
        """기다림의 합이 길이를 넘으면 서버가 빨라도 봇이 시한에 끊겨(`run.timeout` 오류) 항목이 늘 진다."""
        def sum_wait(steps: list[dict]) -> int:
            total = 0
            for step in steps:
                children = step.get("_listStep", [])
                if step["_action"] == "pick":
                    total += max(sum_wait([child]) for child in children)
                elif step["_action"] == "repeat":
                    total += step["_count"] * sum_wait(children)
                elif step["_action"] == "wait":
                    total += step.get("_maxWait", step["_minWait"])
                else:
                    total += step.get("_timeout", 0)
            return total

        for name in self.list_scenario:
            with self.subTest(scenario=name):
                scenario = json.loads((REPO_ROOT / f"Source/Programs/OnlineLoadBot/Scenarios/{name}.json").read_text(encoding="utf-8"))
                limit = scenario.get("_gracefulStop", scenario["_load"]["_duration"] * 1000)
                self.assertLess(sum_wait(scenario["_listStep"]), limit)


class ReportLinesTest(unittest.TestCase):
    def test_tables_show_cost_per_object_and_slow_scopes(self) -> None:
        lines = make_report_lines(_make_table(), [SCENARIO], _measure(_make_sample(scope=1.5), _make_sample(scope=4.5)))
        self.assertEqual(lines, ["개체 하나가 늘 때(1 줄 가운데 큰 것부터 1)", f"  {SCOPE} 하나에 20.00 us · {SCENARIO.name} x50→x200",
                                 "가장 작은 규모에서 1 ms 를 넘는 스코프(1 줄 가운데 큰 것부터 1)", f"  {SCOPE} 1.50 ms · {SCENARIO.name} x50",
                                 "구간을 둔 시나리오의 창 전체에서 긴 프레임 - 구간 밖은 판정하지 않는다(0 줄 가운데 큰 것부터 0)"])

    def test_long_frames_outside_segments_are_reported_only(self) -> None:
        """구간 밖의 긴 프레임(씬을 여는 프레임)은 문제가 아니지만 사라지지 않고 표에 남는다. 문턱은 기준 층의 60 ms 다."""
        sample = _make_sample(worst=(469.0, 92.8, 59.0), segment=SegmentSample(5.5, (21.1,)))
        rows = {SCENARIO.name: {str(scale): make_budget_row(SCENARIO_WITH_SEGMENT, sample, TAGS) for scale in SCENARIO.scales}}
        self.assertEqual(find_budget_problems(_make_table(rows), [SCENARIO_WITH_SEGMENT], _measure(sample, sample), TAGS), [])
        self.assertEqual(make_report_lines(_make_table(rows), [SCENARIO_WITH_SEGMENT], _measure(sample, sample))[-2:],
                         ["구간을 둔 시나리오의 창 전체에서 긴 프레임 - 구간 밖은 판정하지 않는다(1 줄 가운데 큰 것부터 1)", f"  469.0 · 92.8 ms(구간 안은 {SEGMENT} 의 21.1 ms 까지) · {SCENARIO.name} x50"])
        between = _measure(_make_sample(worst=(469.0, 70.0, 12.0), segment=SegmentSample(5.5, (21.1,))))
        for profile, shown in ((None, "469.0 · 70.0 ms("), (read_device_profile(HEADER, "minimum"), "469.0 ms(")):
            self.assertIn(f"  {shown}", make_report_lines(_make_table(rows), [SCENARIO_WITH_SEGMENT], between, profile)[-1], "층 실행(`load-budget profile`)은 그 층의 문턱 80 ms 로 고른다")


class MeasureReportTest(unittest.TestCase):
    """측정 폴더의 표와 두 측정의 비교(`load-budget report`)."""

    def make_tables(self, sample: LoadSample, online: OnlineSample | None = None) -> list[load_budget.MeasureTable]:
        measured = {SCENARIO.name: {50: [sample]}}
        return make_measure_tables([SCENARIO_WITH_SEGMENT], measured, {ONLINE: {100: [online]}} if online else {}, _make_table()["_scenarios"])

    def list_changes(self, before: list[load_budget.MeasureTable], after: list[load_budget.MeasureTable]) -> list[tuple[str, bool]]:
        return [(change.text.removeprefix(f"{SCENARIO.name} 50 "), change.worse) for change in find_measure_changes(Limits(HEADER), after, before)]

    def test_tables_use_medians_and_budget(self) -> None:
        measured = {SCENARIO.name: {50: [_make_sample(frame=frame, segment=SegmentSample(frame, (20.0,))) for frame in (10.0, 30.0, 12.0)]}}
        frame, scope, segment, counts, latency = make_measure_tables([SCENARIO_WITH_SEGMENT], measured, {ONLINE: {100: [OnlineSample(2, 1, {"chat_send": 4.0})]}}, _make_table()["_scenarios"])
        self.assertEqual(frame.rows, {(SCENARIO.name, "50"): (3, 12.0, 10.0, 12.0, 10.0, 14.0, 100.0, 110.0, 500.0, f"{SCOPE} 1.00")}, "보고가 없는 규모 200 은 줄이 없다")
        self.assertEqual(scope.rows, {(SCENARIO.name, "50", SCOPE): (1.0, 50.0)})
        self.assertEqual(segment.rows, {(SCENARIO.name, "50", SEGMENT): (12.0, 20.0)})
        self.assertEqual(counts.rows, {(ONLINE, "100"): (1, 2, 1, 0)})
        self.assertEqual(latency.rows, {(ONLINE, "100", "chat_send"): (4.0,)})

    def test_changes_use_budget_allowance_both_ways(self) -> None:
        """허용 폭 안의 흔들림은 차이가 아니고, 넘으면 나빠진 것 · 나아진 것 모두 나온다."""
        base = self.make_tables(_make_sample())
        self.assertEqual(self.list_changes(base, self.make_tables(_make_sample(frame=11.4, scope=1.29, mesh=109.0))), [])
        slower = self.make_tables(_make_sample(frame=20.0))
        self.assertEqual(self.list_changes(base, slower), [("프레임 p50 10.00 → 20.00 (+100%)", True)])
        self.assertEqual(self.list_changes(slower, base), [("프레임 p50 20.00 → 10.00 (-50%)", False)])

    def test_any_online_error_is_a_change(self) -> None:
        before, after = (self.make_tables(_make_sample(), OnlineSample(errors, 0, {"chat_send": 4.0})) for errors in (0, 1))
        self.assertEqual(self.list_changes(before, after), [(f"{ONLINE} 100 오류 0 → 1 (앞은 0)", True)])

    def test_table_shows_difference_and_rows_of_one_side(self) -> None:
        before, after = self.make_tables(_make_sample())[1], self.make_tables(_make_sample(scope=1.5))[1]
        self.assertIn(f"| {SCENARIO.name} | 50 | {SCOPE} | 1.500 (+0.500) | 50.0 |", format_measure_table(after, before))
        other = dataclasses.replace(before, rows={("gone", "1", SCOPE): (1.0, 1.0)})
        text = "\n".join(format_measure_table(after, other))
        self.assertIn(f"새 측정에만 있는 줄 1: {SCENARIO.name} 50 {SCOPE}", text)
        self.assertIn(f"앞 측정에만 있는 줄 1: gone 1 {SCOPE}", text)

    def test_command_reads_run_folders_and_writes_everything_to_the_file(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name).resolve()
            for folder, pacing_micro in (("before", 9000), ("after/run1", 20000), ("after/run2", 30000), ("after/run3", 21000)):
                report = root / folder / "Automation" / SCENARIO.name / "1" / "profile.report.json"
                report.parent.mkdir(parents=True)
                report.write_text(json.dumps(_make_report(50, pacing_micro)), encoding="utf-8")
            table = _make_table()
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                code = LoadBudgetCommand._write_report(table, [SCENARIO], root / "after", 0.0, root / "before", root / "out")
            shown, text = output.getvalue(), (root / "out/load_report.md").read_text(encoding="utf-8")
            self.assertEqual(code, 0)
            self.assertIn("나빠진 것 1\n", shown)
            self.assertIn(f"{SCENARIO.name} 50 프레임 p50 9.00 → 21.00 (+133%)", shown, "실행 셋의 중앙값")
            self.assertIn("보고가 없는 줄 1 개", shown)
            self.assertTrue(shown.rstrip().endswith((root / "out/load_report.md").as_posix()))
            self.assertIn("21.00 (+12.00)", text)
            self.assertIn(f"보고가 없는 줄 1: {SCENARIO.name} x200", text)
            with self.assertRaises(CommandError):
                LoadBudgetCommand._write_report(table, [SCENARIO], root / "out", 0.0, None, root / "out")


class RepositoryTableTest(unittest.TestCase):
    """저장소 표의 머리 칸 — 판정 식이 읽는 문턱이 모두 있고(없으면 KeyError), 기본 표본이 제 예산으로 통과한다. 표의 줄과 시나리오 파일이 맞는지는 load 단계가 본다."""

    def test_header_has_every_threshold(self) -> None:
        header = require_table(REPO_ROOT / BUDGETS_PATH)
        online = {ONLINE: {100: [OnlineSample(0, 0, {"chat": 10.0})], 400: [OnlineSample(0, 0, {"chat": 10.0})]}}
        measured = _measure(_make_sample(segment=SegmentSample(8.0, (12.0,))), _make_sample(segment=SegmentSample(8.0, (12.0,))))
        table, list_problem = make_filled_table({**header, "_scenarios": {}}, [SCENARIO_WITH_SEGMENT], {name: {scale: samples * 3 for scale, samples in by_scale.items()} for name, by_scale in measured.items()},
                                                online, TAGS, int(header["_fillRuns"]))
        self.assertEqual(list_problem, [])
        self.assertEqual(table["_scenarios"][SCENARIO.name]["50"]["_segments"], {SEGMENT: 8.0})
        self.assertEqual(find_budget_problems(table, [SCENARIO_WITH_SEGMENT], measured, TAGS) + find_online_problems(table, online), [])
        self.assertTrue(make_report_lines(table, [SCENARIO_WITH_SEGMENT], measured))
        self.assertEqual(len(header["_measuredOn"]), 4, "(빌드, 플랫폼, RHI, 계측 판)")


if __name__ == "__main__":
    unittest.main()
