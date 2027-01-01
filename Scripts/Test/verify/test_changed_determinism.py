#!/usr/bin/env python3
"""
changed 단계의 결정성 실행 · 슬롯 겹침 · 주기 실행 — 새 시나리오의 결정성 실행은 도는 시나리오가 겹치지 않는 것끼리 함께 뜨고, 맡긴 시나리오 · 끊긴 실행을 빠뜨리지 않는다.

실행: python -X utf8 Scripts/Test/verify/test_changed_determinism.py (CTest `Scripts.ChangedDeterminism`).
"""

from __future__ import annotations

import contextlib
import json
import sys
import threading
import unittest
from pathlib import Path
from typing import Sequence
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))

from common.app_run import read_value  # noqa: E402
from common.content_layout import GOLDEN_ROOT, LAYOUT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.run_process import ExitCode, ProcessResult  # noqa: E402
from verify import changed_tests  # noqa: E402
from verify.verify_record import DEFAULT_DATABASE, find_flaky, open_database  # noqa: E402
from changed_stage_fixture import PRESET, SCENARIOS, ChangedStageCase  # noqa: E402


class ChangedDeterminismTest(ChangedStageCase):
    def add_screenshots(self, *list_scenario: str) -> None:
        """사진을 찍는 시나리오로 고친다 — 기준 뒤에 더한 새 시나리오라 changed 가 결정성을 본다."""
        for scenario in list_scenario:
            self.write_scenario(scenario, "<Screenshot/>")
        self.commit("사진을 찍는다")

    @staticmethod
    def determinism(*list_scenario: str) -> list[str]:
        return [f"결정성 {scenario}" for scenario in list_scenario]

    def test_determinism_runs_overlap(self) -> None:
        """도는 시나리오가 겹치지 않는 결정성 실행은 함께 뜬다. 하나씩 돌면 새 시나리오 수만큼 기동이 줄을 선다."""
        self.add_screenshots(SCENARIOS[0], SCENARIOS[3])
        self.slot_count, self.item_command, self.determinism_barrier = 2, ["App", "-scenario-backends=all"], threading.Barrier(2)
        self.assertEqual(self.run_stage(), sorted(["UnitTests", *SCENARIOS, *self.determinism(SCENARIOS[0], SCENARIOS[3])]), self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)
        self.assertRegex(self.output, r"\[Changed\] 걸린 시간: 고르기 · 빌드 확인 \d+초 · 단위와 시나리오 \d+초 · 결정성 \d+초")

    def test_determinism_runs_sharing_a_scenario_do_not_overlap(self) -> None:
        """이웃한 새 시나리오는 한 실행이 다른 실행의 대상을 앞 단계로 돈다. 겹치면 대상의 산출물 폴더 수가 어긋나 거짓으로 진다."""
        self.add_screenshots(SCENARIOS[1], SCENARIOS[2])
        self.slot_count, self.item_command, self.determinism_seconds = 4, ["App", "-scenario-backends=all"], 0.2
        self.assertEqual(self.run_stage(), sorted(["UnitTests", *SCENARIOS, *self.determinism(SCENARIOS[1], SCENARIOS[2])]), self.output)
        self.assertEqual((self.exit_code, self.determinism_peak), (ExitCode.PASSED, 1), self.output)

    def test_deferred_scenarios_and_the_rest_cover_the_same_list(self) -> None:
        """gpu-release 에 맡긴 것과 여기서 돈 것을 합치면 맡기지 않은 실행이 돈 목록과 같고 겹치지 않는다. gpu-release 의 범위 밖인 것은 여기서 돈다."""
        list_every = self.run_stage(full=True)
        self.assertEqual(list_every, ["UnitTests", *SCENARIOS])
        for gpu_scenarios in (SCENARIOS, SCENARIOS[1:], SCENARIOS[:2], SCENARIOS[:1], []):
            with self.subTest(count=len(gpu_scenarios)):
                list_run = self.run_stage(full=True, gpu_scenarios=gpu_scenarios)
                list_deferred = gpu_scenarios if len(gpu_scenarios) > 1 else []
                self.assertEqual(sorted([*list_run, *list_deferred]), list_every, self.output)
                self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)
                passed = json.loads((self.root / "build" / PRESET / changed_tests.PASSED_TESTS_FILE).read_text(encoding="utf-8"))
                self.assertEqual(passed["scenarios"], [scenario for scenario in SCENARIOS if scenario not in list_deferred], "맡긴 것을 통과로 적으면 gpu-release 가 뺀다")
                self.assertEqual(passed["tests"], [] if list_deferred else ["Scenario.game"])

    def test_deferred_run_keeps_first_goldens_and_determinism(self) -> None:
        """골든이 덜 갖춰진 시나리오는 맡기지 않는다 — 없는 골든을 쓰고 멈추는 것은 이 단계뿐이다. 맡긴 새 시나리오의 결정성은 여기서 본다."""
        for scenario, golden in ((SCENARIOS[0], "seen"), (SCENARIOS[2], "first")):
            self.write_scenario(scenario, f'<ExpectImage file="a.ppm" golden="{golden}"/>')
        for backend in ("dx12", "vk"):
            write_fixture_file(self.root / f"{GOLDEN_ROOT}/game/automation/s0.seen.{backend}.ppm", "그림")
        write_fixture_file(self.root / f"{GOLDEN_ROOT}/game/automation/s0.seen.dx12.golden.json", json.dumps({"scenario": SCENARIOS[0]}))
        write_fixture_file(self.root / f"{GOLDEN_ROOT}/game/automation/s0.seen.vk.golden.json", json.dumps({"scenario": SCENARIOS[0]}))
        self.commit("골든을 견준다")
        self.assertEqual(self.run_stage(gpu_scenarios=SCENARIOS), sorted(["UnitTests", SCENARIOS[2], *self.determinism(SCENARIOS[0], SCENARIOS[2])]), self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)
        write_fixture_file(self.root / f"{GOLDEN_ROOT}/game/automation/s2.first.dx12.ppm", "처음 쓴 그림")
        self.assertEqual(self.run_stage(full=True, gpu_scenarios=SCENARIOS), sorted(["UnitTests", SCENARIOS[2], *self.determinism(SCENARIOS[0], SCENARIOS[2])]), self.output)
        self.assertEqual(self.exit_code, ExitCode.FAILURE, "처음 쓴 골든이 있으면 멈춘다")
        self.assertIn("s2.first.dx12.ppm:1: error: 처음 쓴 기준 파일이다", self.output)

    def test_interrupted_run_with_deferred_scenarios_continues(self) -> None:
        """맡긴 것은 못 끝낸 몫이 아니다 — 끊긴 실행을 잇는 실행은 여기서 돌다 만 것만 돈다."""
        self.interrupt_before = SCENARIOS[3]
        self.assertEqual(self.run_stage(gpu_scenarios=SCENARIOS[:2]), ["UnitTests", SCENARIOS[2]], self.output)
        self.assertIsNone(self.exit_code)
        self.assertEqual(self.read_record(), [LAYOUT.make_content_path(SCENARIOS[3])])
        self.interrupt_before = None
        self.assertEqual(self.run_stage(gpu_scenarios=SCENARIOS[:2]), [SCENARIOS[3]], self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

    def test_units_and_scenarios_share_slots(self) -> None:
        """단위 실행이 끝나기를 기다리지 않고 시나리오가 뜬다."""
        self.slot_count, meeting, original = 2, threading.Barrier(2), self.fake_process

        def run_together(command: Sequence[str], **options: object) -> ProcessResult:
            if command[0] != "ctest" and read_value(command, "scenario") in (None, SCENARIOS[0]):
                meeting.wait(timeout=30)   # 차례로 돌면 BrokenBarrierError
            return original(command, **options)

        with mock.patch.object(self, "fake_process", run_together):
            self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS], self.output)

    def read_result_lines(self) -> list[str]:
        """끝의 표(진 줄)와 수 한 줄 — 실행이 끝난 차례와 무관하게 고른 차례로 찍힌다."""
        return [line for line in self.output.splitlines() if line.startswith(("| ", "[Changed] 진 것"))]

    def test_overlapped_determinism_gives_the_serial_result(self) -> None:
        """같은 입력이면 겹쳐 돈 판정(종료 코드 · 진 줄 · 통과 수 · 못 끝낸 몫)이 하나씩 돈 판정과 같다. 이웃한 새 시나리오 넷 가운데 하나만 사진이 흔들린다."""
        self.add_screenshots(*SCENARIOS)
        self.unstable = {SCENARIOS[1]}
        self.item_command, self.determinism_seconds = ["App", "-scenario-backends=all"], 0.2
        list_result: list[tuple[int | None, list[str], list[str]]] = []
        list_peak: list[int] = []
        for slot_count in (1, 4):
            self.slot_count, self.determinism_peak = slot_count, 0
            self.run_stage(full=True)   # 두 번 모두 기록을 보지 않고 전부 돈다
            list_result.append((self.exit_code, self.read_result_lines(), self.read_record()))
            list_peak.append(self.determinism_peak)
        self.assertEqual(list_result[1], list_result[0], self.output)
        self.assertEqual(list_result[0][0], ExitCode.FAILURE)
        self.assertEqual([line.split(" | ")[0] for line in list_result[0][1] if "Determinism" in line], [f"| {SCENARIOS[1]} (결정성)"], "흔들리는 하나만 진다")
        self.assertEqual(list_peak[0], 1)
        self.assertGreater(list_peak[1], 1, "겹쳐 돌지 않았으면 같은 판정이라는 말이 비어 있다")

    def test_overlapped_determinism_runs_write_separate_folders(self) -> None:
        """함께 뜬 결정성 실행은 보고 폴더도, 사진이 쌓이는 시나리오 산출물 폴더(`Automation/<이름>`)도 나눠 쓰지 않는다. 나눠 쓰면 서로의 보고를 읽고 폴더 수가 어긋난다."""
        self.add_screenshots(*SCENARIOS)
        self.slot_count, self.item_command, self.determinism_seconds = 4, ["App", "-scenario-backends=all"], 0.2
        self.run_stage()
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)
        self.assertGreater(self.determinism_peak, 1, "겹쳐 돌지 않았으면 볼 것이 없다")
        self.assertEqual(self.list_shared_output, [])
        output = self.root / "build" / PRESET / changed_tests.CHANGED_OUTPUT / "determinism"
        self.assertEqual(sorted(self.list_report_folder), sorted(output / scenario.replace("/", ".") for scenario in SCENARIOS), "실행마다 제 보고 폴더 하나")

    def test_interrupted_determinism_continues(self) -> None:
        """끊긴 뒤에는 못 끝낸 결정성만 돌고, 입력이 바뀐 시나리오는 묶음과 결정성을 다시 돈다."""
        self.add_screenshots(SCENARIOS[0], SCENARIOS[3])
        self.interrupt_before = self.determinism(SCENARIOS[3])[0]
        self.assertEqual(self.run_stage(), sorted(["UnitTests", *SCENARIOS, *self.determinism(SCENARIOS[0])]), self.output)
        self.assertIsNone(self.exit_code)
        self.interrupt_before = None
        self.assertEqual(self.run_stage(), self.determinism(SCENARIOS[3]), self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

        self.write_scenario(SCENARIOS[0], "<Screenshot/>고침")
        self.commit("시나리오를 고친다")
        self.move_base()
        self.assertEqual(self.run_stage(), sorted(["UnitTests", SCENARIOS[0], *self.determinism(SCENARIOS[0])]), self.output)
        self.move_base()
        self.assertEqual(self.run_stage(), [], self.output)

    def test_failed_determinism_runs_again(self) -> None:
        """사진이 실행마다 다른 시나리오는 지고, 못 끝낸 몫으로 남아 다음 실행이 그것만 다시 돈다."""
        self.add_screenshots(SCENARIOS[0], SCENARIOS[3])
        self.unstable = {SCENARIOS[3]}
        self.run_stage()
        self.assertEqual(self.exit_code, ExitCode.FAILURE, self.output)
        self.assertEqual(self.read_record(), [LAYOUT.make_content_path(SCENARIOS[3])])
        self.assertIn(str(Path("determinism") / SCENARIOS[3].replace("/", ".") / "parent.log"), (self.root / "build/Verify/failures.md").read_text(encoding="utf-8"))
        self.unstable = set()
        self.assertEqual(self.run_stage(), self.determinism(SCENARIOS[3]), self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

    def read_history(self) -> set[tuple[str, str, str]]:
        """이력에 쌓인 (이름, 실행 종류, 커밋)."""
        with contextlib.closing(open_database(self.root / DEFAULT_DATABASE)) as connection:
            return set(connection.execute("SELECT name, runType, commitSha FROM run"))

    def test_runs_enter_the_history_as_verify_and_determinism_as_rerun(self) -> None:
        """묶음의 보고는 이 커밋의 `verify` 로 쌓여 흔들림 판정의 묶음 수에 든다. 결정성 실행은 같은 시나리오를 되풀이한 것이라 `rerun` 이고 판정에 들지 않는다."""
        self.add_screenshots(SCENARIOS[0])
        self.failing = {SCENARIOS[1]}
        self.run_stage()
        sha = changed_tests.read_head_commit(self.root)
        self.assertEqual(self.read_history(), {*((scenario, "verify", sha) for scenario in SCENARIOS), *((name, "rerun", sha) for name in ("s0", "s1"))}, self.output)
        with contextlib.closing(open_database(self.root / DEFAULT_DATABASE)) as connection:
            self.assertEqual(find_flaky(connection, 20, set()), ([], len(SCENARIOS)), "결정성 실행은 묶음 수에 세지 않는다")

    def test_every_scenario_runs_all_backends_and_leaves_changed_records_alone(self) -> None:
        """주기 검증의 실행은 바뀐 것이 없어도 시나리오 전부를 나누지 않고 돌고 사진을 찍는 것의 결정성을 본다. 묶음 끝의 기록(못 끝낸 몫 · passed.json · 실패 요약)과 통과 항목은 건드리지 않는다."""
        self.item_command = ["App", "-scenario-backends=all", "-scenario-backend-split=independent"]
        self.add_screenshots(SCENARIOS[0])
        list_first_run = ["UnitTests", *SCENARIOS, *self.determinism(SCENARIOS[0])]
        self.assertEqual(self.run_stage(), sorted(list_first_run), self.output)
        self.assertEqual(set(self.list_split), {"independent"}, "묶음 끝은 새 시나리오도 항목의 나누기대로")
        run_fixture_git(self.root, "branch", "-f", "base")   # 마지막 주기 통과가 지금 커밋 — 그 뒤 바뀐 것이 없다
        list_record = [self.root / "build/Verify/failed_tests.json", self.root / "build" / PRESET / changed_tests.PASSED_TESTS_FILE, self.root / "build/Verify/failures.jsonl"]
        list_before = [path.read_bytes() if path.is_file() else None for path in list_record]
        self.failing = {SCENARIOS[2]}
        self.assertEqual(self.run_stage(every_scenario=True), SCENARIOS, "나누기로 통과한 기록이 모든 백엔드 실행을 건너뛰게 하지 않고, 같은 결정성 실행은 다시 돌지 않는다")
        self.assertEqual(set(self.list_split), {None})
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.assertIn(f"{changed_tests.FAILED_ROW_HEAD}{SCENARIOS[2]} Assertion", self.output)
        self.assertEqual([path.read_bytes() if path.is_file() else None for path in list_record], list_before)
        self.failing = set()
        self.assertEqual(self.run_stage(every_scenario=True), [SCENARIOS[2]], "끊기거나 진 실행을 통과 항목 기록만으로 잇는다")
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

    def test_periodic_order_starts_with_recent_scenarios_and_rotates_the_rest(self) -> None:
        """마지막 주기 통과 뒤 바뀐 시나리오가 든 묶음이 먼저고, 나머지는 커밋마다 다른 자리에서 시작한다(끊기는 실행이 이어져도 뒤쪽이 굶지 않는다)."""
        list_batch = [changed_tests.ScenarioBatch(mock.Mock(), [(name, [])], [], Path(name), 1) for name in "abcde"]

        def order(set_recent: set[str], sha: str) -> str:
            return "".join(batch.list_stage[0][0] for batch in changed_tests.order_periodic_batches(list_batch, set_recent, sha))

        self.assertEqual(order(set(), "00000000"), "abcde")
        self.assertEqual(order(set(), "00000002"), "cdeab")
        self.assertEqual(order({"d"}, "00000001"), "dbcea")
        self.assertEqual(order(set("abcde"), "00000003"), "abcde")


if __name__ == "__main__":
    unittest.main()
