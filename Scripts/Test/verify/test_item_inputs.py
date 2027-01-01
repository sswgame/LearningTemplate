#!/usr/bin/env python3
"""
changed 단계의 이어 돌기(`changed_tests.run_changed` + `item_inputs`) — 통과한 항목을 입력이 같으면 다시 띄우지 않고, 입력이 바뀌었거나 못 가리면 다시 띄운다.
새 시나리오의 결정성 실행은 도는 시나리오가 겹치지 않는 것끼리 함께 뜬다.

실행: python -X utf8 Scripts/Test/verify/test_item_inputs.py (CTest `Scripts.ItemInputs`). 임시 저장소에서 돌고 앱 · 빌드 · ctest 는 흉내 낸다.
"""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from typing import Sequence
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))

from common.app_run import read_value  # noqa: E402
from common.content_layout import GOLDEN_ROOT, LAYOUT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file, write_fixture_json  # noqa: E402
from common.key_tables import ReportKey, ReportType, make_scenario_report, make_test_report  # noqa: E402
from common.project_constants import DIR_AUTOMATION  # noqa: E402
from common.run_process import ExitCode, ProcessResult  # noqa: E402
from verify import changed_tests, ctest_items, scenario_bisect  # noqa: E402
from verify.changed_tests import UnitScope, run_changed  # noqa: E402
from verify.affected_tests import DependentSelection  # noqa: E402
from verify.verify_record import DEFAULT_DATABASE, find_flaky, open_database  # noqa: E402

PRESET = "Ninja-Release"
SCENARIOS = [f"game/automation/s{index}.scenario.xml" for index in range(4)]
UNIT_SOURCE = "Test/Unit/Engine/TestFoo.cpp"
REAL_ROOT = Path(__file__).resolve().parents[3]
CONFIGS = ("Scripts/verify/Verify.json", "Scripts/verify/Quarantine.json", "Config/Dev/AssetIdentity.json", "Config/Verify/ManualScenarios.json")


class InterruptedRunError(Exception):
    """실행이 도중에 끊겼다."""


class ItemInputsTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.bin = self.root / "build" / PRESET / "Bin"
        run_fixture_git(self.root, "init", "-q")
        write_fixture_file(self.root / ".gitignore", "build/\n")
        for config in CONFIGS:
            write_fixture_file(self.root / config, (REAL_ROOT / config).read_text(encoding="utf-8"))
        self.commit("바탕")
        run_fixture_git(self.root, "branch", "base")
        for index, scenario in enumerate(SCENARIOS):
            self.write_scenario(scenario, str(index))
        write_fixture_file(self.root / self.golden(SCENARIOS[1]), json.dumps({"scenario": SCENARIOS[1]}))
        write_fixture_file(self.root / UNIT_SOURCE, "SW_TEST_CASE( Foo, Bar )\n{\n}\n")
        write_fixture_file(self.root / LAYOUT.make_content_path("game/maps/a.scene.xml"), "<Scene/>\n")
        write_fixture_file(self.bin / "App.exe", "app 1")
        write_fixture_file(self.bin / "Modules/Engine/Engine.dll", "engine 1")
        self.commit("시나리오를 더한다")
        self.failing: set[str] = set()
        self.interrupt_before: str | None = None
        self.launched: list[str] = []
        self.failure_stop = 99
        self.slot_count = 1
        self.item_command: list[str] = ["App"]
        self.barrier: threading.Barrier | None = None
        self.determinism_barrier: threading.Barrier | None = None
        self.determinism_seconds = 0.0          # 결정성 실행 하나가 떠 있는 시간
        self.unstable: set[str] = set()         # 단계마다 다른 사진을 찍는 시나리오
        self.determinism_peak = 0               # 함께 뜬 결정성 실행의 최고 수
        self.determinism_running = 0
        self.list_live_output: list[set[Path]] = []     # 떠 있는 결정성 실행마다 사진을 쓰는 시나리오 산출물 폴더(`Automation/<이름>`)
        self.list_shared_output: list[Path] = []        # 함께 뜬 두 실행이 같이 쓴 산출물 폴더
        self.list_report_folder: list[Path] = []        # 결정성 실행마다 받은 보고 폴더
        self.folder_count = 0
        self.lock = threading.Lock()

    def commit(self, message: str) -> None:
        run_fixture_git(self.root, "add", "-A")
        run_fixture_git(self.root, "commit", "-q", "-m", message)

    def write_scenario(self, scenario: str, body: str) -> None:
        write_fixture_file(self.root / LAYOUT.make_content_path(scenario), f'<Scenario name="{Path(scenario).name.split(".")[0]}">{body}</Scenario>\n')

    @staticmethod
    def golden(scenario: str) -> str:
        return f"{GOLDEN_ROOT}/{scenario.removesuffix('.scenario.xml')}.view.dx12.golden.json"

    @staticmethod
    def make_stage_report(name: str, failed: bool, output_folder: Path | None = None) -> dict:
        return make_scenario_report({
            ReportKey.name: name, ReportKey.backend: "dx12", ReportKey.result: "Failed" if failed else "Passed", ReportKey.exitCode: 0, ReportKey.milliseconds: 1,
            ReportKey.startedAtUnixMs: 1, ReportKey.reason: "", ReportKey.failureType: "Assertion" if failed else "", ReportKey.step: "", ReportKey.failures: [],
            ReportKey.outputFolder: str(output_folder) if output_folder else ""})

    def fake_determinism(self, command: Sequence[str], working: Path) -> ProcessResult:
        """결정성 실행의 흉내 — 단계마다 실제 앱처럼 시나리오 이름 아래 산출물 폴더 하나와 사진, 단계 보고를 남긴다."""
        list_stage = (read_value(command, "scenario") or "").split(",")
        label = f"결정성 {list_stage[0]}"
        if self.interrupt_before == label:
            raise InterruptedRunError
        report = Path(read_value(command, "scenario-report") or "")
        set_output = {working / DIR_AUTOMATION / Path(scenario).name.split(".")[0] for scenario in list_stage}
        with self.lock:
            self.launched.append(label)
            self.determinism_running += 1
            self.determinism_peak = max(self.determinism_peak, self.determinism_running)
            self.list_shared_output += [folder for set_other in self.list_live_output for folder in sorted(set_output & set_other)]
            self.list_live_output.append(set_output)
            self.list_report_folder.append(report.parent)
        if self.determinism_barrier is not None:
            self.determinism_barrier.wait(timeout=30)   # 겹쳐 돌지 않으면 BrokenBarrierError
        time.sleep(self.determinism_seconds)
        for index, scenario in enumerate(list_stage):
            name = Path(scenario).name.split(".")[0]
            with self.lock:
                self.folder_count += 1
                folder = working / DIR_AUTOMATION / name / f"{self.folder_count:04d}"
            write_fixture_file(folder / "view.ppm", str(index) if scenario in self.unstable else "같은 사진")
            write_fixture_json(changed_tests.make_stage_report_path(report, index, len(list_stage)), self.make_stage_report(name, False, folder))
        with self.lock:
            self.determinism_running -= 1
            self.list_live_output.remove(set_output)
        return ProcessResult(return_code=0)

    def fake_process(self, command: Sequence[str], cwd: Path | None = None, **_: object) -> ProcessResult:
        """ctest 목록 · 단위 실행 · 시나리오 묶음 · 결정성 실행의 흉내. 띄운 항목을 적고, 실제 앱과 같은 자리에 보고를 쓴다."""
        if command[0] == "ctest":
            item = {"name": "Scenario.game", "command": [*self.item_command, f"-scenario={','.join(SCENARIOS)}"], "properties": [{"name": "LABELS", "value": ["hostgpu"]}]}
            unit = {"name": "UnitTests", "command": ["App", "--test"], "properties": [{"name": "LABELS", "value": ["unit"]}]}
            return ProcessResult(return_code=0, stdout=json.dumps({"tests": [item, unit]}))
        if read_value(command, "scenario-backends") == changed_tests.DETERMINISM_BACKEND:
            return self.fake_determinism(command, cwd or self.root)
        listed = read_value(command, "scenario")
        if listed is None:
            self.launched.append("UnitTests")
            write_fixture_json(Path(read_value(command, "test-report") or ""), make_test_report(ReportType.UnitTest, {ReportKey.runCount: 1}, []))
            return ProcessResult(return_code=0)
        if self.interrupt_before in listed.split(","):
            raise InterruptedRunError
        list_scenario = listed.split(",")
        self.list_split.append(read_value(command, "scenario-backend-split"))
        if self.barrier is not None:
            self.barrier.wait(timeout=30)   # 겹쳐 돌지 않으면 BrokenBarrierError
        report = Path(read_value(command, "scenario-report") or "")
        for index, scenario in enumerate(list_scenario):
            self.launched.append(scenario)
            write_fixture_json(changed_tests.make_stage_report_path(report, index, len(list_scenario)), self.make_stage_report(scenario, scenario in self.failing))
        return ProcessResult(return_code=1 if self.failing & set(list_scenario) else 0)

    def run_stage(self, *, full: bool = False, every_scenario: bool = False, gpu_scenarios: Sequence[str] = ()) -> list[str]:
        """changed 를 한 번 돌고 띄운 항목을 돌려준다(차례와 무관하게 견준다). @p gpu_scenarios 는 이어 도는 gpu-release 가 돌 시나리오다(묶음 크기의 흉내 값이 1 이라 둘부터 맡긴다)."""
        def select_units(_: Path, list_changed: Sequence[changed_tests.ChangedFile]) -> UnitScope:
            list_unit = [changed for changed in list_changed if changed.path == UNIT_SOURCE]
            return UnitScope({"Source/Engine/TestFoo.cpp": list_unit} if list_unit else {}, DependentSelection([], [], 60), [])

        self.launched = []
        self.list_split: list[str | None] = []   # 묶음마다 명령의 `-scenario-backend-split`
        with mock.patch.object(changed_tests, "run_process", self.fake_process), mock.patch.object(ctest_items, "run_process", self.fake_process), \
                mock.patch.object(changed_tests, "require_preset_build"), \
                mock.patch.object(changed_tests, "select_unit_scope", select_units), mock.patch.object(changed_tests, "read_verify_number", lambda key, _: self.failure_stop if key == "_changedFailureStop" else 1), \
                mock.patch.object(changed_tests, "read_net_items", return_value=[]), mock.patch.object(changed_tests, "count_memory_jobs", lambda *_: self.slot_count), \
                mock.patch("common.run_process.run_process", self.fake_process), mock.patch.object(scenario_bisect, "REPO", self.root), \
                contextlib.redirect_stdout(io.StringIO()) as output:
            try:
                self.exit_code: int | None = run_changed(self.root, PRESET, "base", full=full, every_scenario=every_scenario, set_gpu_scenario=frozenset(gpu_scenarios))
            except InterruptedRunError:
                self.exit_code = None
        self.output = output.getvalue()
        return sorted(self.launched)

    def interrupt_run(self) -> None:
        """단위와 시나리오 둘이 통과한 뒤 셋째 앞에서 끊긴다."""
        self.interrupt_before = SCENARIOS[2]
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:2]])
        self.assertIsNone(self.exit_code)
        self.interrupt_before = None

    def move_base(self) -> None:
        """못 끝낸 몫의 기록을 잃은 경우 — 기준 뒤 전부를 고르므로 입력 해시만이 통과 항목을 뺀다."""
        (self.root / "build/Verify/failed_tests.json").unlink(missing_ok=True)

    def test_interrupted_run_continues(self) -> None:
        self.interrupt_run()
        self.assertEqual(self.run_stage(), SCENARIOS[2:], "끝난 단위 · 시나리오 둘은 다시 돌지 않는다")
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)
        passed = json.loads((self.root / "build" / PRESET / changed_tests.PASSED_TESTS_FILE).read_text(encoding="utf-8"))
        self.assertEqual((passed["scenarios"], passed["tests"]), (SCENARIOS, ["Scenario.game"]), "gpu-release 가 뺄 몫에는 끊긴 실행의 통과도 든다")

    def test_interrupted_run_continues_after_code_fix(self) -> None:
        """코드를 고쳐 바이너리가 바뀌면 해시는 모두 어긋난다. 진 실행을 이을 때와 같이 못 끝낸 몫만 돈다(사용자 결정 2026-11-30)."""
        self.interrupt_run()
        write_fixture_file(self.root / "Source/Engine/Foo.cpp", "int a;\n")
        write_fixture_file(self.bin / "Modules/Engine/Engine.dll", "engine 2")
        self.commit("코드를 고친다")
        self.assertEqual(self.run_stage(), SCENARIOS[2:])

    def test_fix_after_failure_keeps_passed_scenarios(self) -> None:
        """진 실행이 모든 파일을 못 끝낸 몫으로 남겨 통과 항목을 다시 골라도, 빌드만 고친 실행은 진 것만 돈다."""
        self.failing = {SCENARIOS[1]}
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS])
        self.failing = set()
        record = self.root / "build/Verify/failed_tests.json"
        document = json.loads(record.read_text(encoding="utf-8"))
        document["changed"]["tests"] = [LAYOUT.make_content_path(scenario) for scenario in SCENARIOS]
        record.write_text(json.dumps(document), encoding="utf-8")
        write_fixture_file(self.root / "Source/Engine/Foo.cpp", "int a;\n")
        write_fixture_file(self.bin / "Modules/Engine/Engine.dll", "engine 2")
        self.commit("코드를 고친다")
        self.assertEqual(self.run_stage(), [SCENARIOS[1]], self.output)

    def test_stops_after_failures(self) -> None:
        """진 실행이 문턱(이 테스트의 흉내 값 1)에 닿으면 남은 것을 띄우지 않고, 다음 실행이 이어 돈다."""
        self.failing = {SCENARIOS[1]}
        with mock.patch.object(self, "failure_stop", 1):
            self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:2]], self.output)
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.failing = set()
        self.write_scenario(SCENARIOS[1], "고침")
        self.commit("시나리오를 고친다")
        self.assertEqual(self.run_stage(), SCENARIOS[1:], self.output)

    def overlap(self, slot_count: int) -> None:
        """묶음(시나리오 하나씩) @p slot_count 개가 함께 떠야 넘어간다."""
        self.slot_count, self.item_command, self.barrier = slot_count, ["App", "-scenario-backends=all"], threading.Barrier(slot_count)

    def read_record(self) -> list[str]:
        document = json.loads((self.root / "build/Verify/failed_tests.json").read_text(encoding="utf-8"))
        return document.get("changed", {}).get("tests", [])

    def test_concurrent_runs_keep_the_records(self) -> None:
        """겹쳐 돌아도 통과 · 못 끝낸 몫의 기록이 빠지지 않는다."""
        self.overlap(len(SCENARIOS))
        self.failing = {SCENARIOS[1]}
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS], self.output)
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.assertEqual(self.read_record(), [LAYOUT.make_content_path(SCENARIOS[1]), self.golden(SCENARIOS[1])], "진 시나리오를 고른 파일만 남는다")
        passed = json.loads((self.root / "build" / PRESET / changed_tests.PASSED_TESTS_FILE).read_text(encoding="utf-8"))
        self.assertEqual(passed["scenarios"], [SCENARIOS[0], *SCENARIOS[2:]])
        self.failing, self.barrier = set(), None
        self.move_base()
        self.assertEqual(self.run_stage(), [SCENARIOS[1]], self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

    def test_concurrent_runs_stop_after_failures(self) -> None:
        """이미 도는 실행은 끝까지 돌고, 문턱에 닿은 뒤의 것은 띄우지 않는다."""
        self.overlap(2)
        self.failing, self.failure_stop = set(SCENARIOS[:2]), 1
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:2]], self.output)
        self.assertIn("남은 2 개는 띄우지 않았다", self.output)
        self.assertEqual(self.read_record(), sorted([*(LAYOUT.make_content_path(scenario) for scenario in SCENARIOS), self.golden(SCENARIOS[1])]))

    def test_document_commit_runs_nothing(self) -> None:
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS])
        write_fixture_file(self.root / "docs/NEXT.md", "할 일\n")
        self.commit("문서")
        self.move_base()
        self.assertEqual(self.run_stage(), [], self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED)
        self.assertIn("시나리오 4 · 단위와 ctest 항목 1", self.output)

    def test_fixed_scenario_runs_alone(self) -> None:
        self.failing = {SCENARIOS[1]}
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS])
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.failing = set()
        self.write_scenario(SCENARIOS[1], "고침")
        self.commit("시나리오를 고친다")
        self.assertEqual(self.run_stage(), [SCENARIOS[1]])
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

        self.write_scenario(SCENARIOS[3], "고침")
        self.commit("다른 시나리오를 고친다")
        self.move_base()
        self.assertEqual(self.run_stage(), ["UnitTests", SCENARIOS[3]], "기준 뒤 전부를 골라도 그 시나리오와, 모든 시나리오가 입력인 단위 실행만 돈다")

    def test_changed_inputs_run_again(self) -> None:
        """거짓 통과 금지 — 바이너리 · 에셋 · 설정은 모든 시나리오의 입력이고, 골든은 제 시나리오의 입력이다. 진 항목은 통과 기록에 남지 않는다."""
        everything = ["UnitTests", *SCENARIOS]
        self.assertEqual(self.run_stage(), everything)
        for path in (self.bin / "Modules/Engine/Engine.dll", self.root / LAYOUT.make_content_path("game/maps/a.scene.xml"), self.root / "Config/Engine/New.json"):
            with self.subTest(path=path.name):
                write_fixture_file(path, "{ }")
                self.move_base()
                self.assertEqual(self.run_stage(), everything)
        write_fixture_file(self.root / self.golden(SCENARIOS[1]), json.dumps({"scenario": SCENARIOS[1], "tolerance": 2}))
        self.commit("골든")
        self.move_base()
        self.assertEqual(self.run_stage(), ["UnitTests", SCENARIOS[1]])
        self.failing = {SCENARIOS[0]}
        self.assertEqual(self.run_stage(full=True), everything, "--full 은 기록을 보지 않는다")
        self.move_base()
        self.assertEqual(self.run_stage(), [SCENARIOS[0]], "같은 입력으로 진 항목은 다시 돈다")

    def test_input_changed_during_the_run_is_not_recorded(self) -> None:
        original = self.fake_process

        def edit_while_running(command: Sequence[str], **options: object) -> ProcessResult:
            if SCENARIOS[2] == read_value(command, "scenario"):
                write_fixture_file(self.bin / "App.exe", "app 2")
            return original(command, **options)

        with mock.patch.object(self, "fake_process", edit_while_running):
            self.run_stage()
        self.move_base()
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:3]], "바뀐 뒤에 띄운 넷째만 지금 입력으로 통과했다")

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
