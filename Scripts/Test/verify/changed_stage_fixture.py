"""
changed 단계(`changed_tests.run_changed`)를 임시 저장소에서 돌리는 테스트 바탕 — 앱 · 빌드 · ctest 는 흉내 낸다. `test_item_inputs.py` 와 `test_changed_determinism.py` 가 쓴다.
한 파일에 두면 부하 때 CTest 시한을 넘겨 테스트를 둘로 나눴고, 테스트 파일끼리는 import 하지 않아(`test_affected_scenarios.py`) 바탕을 여기에 둔다.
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
from common.run_process import ProcessResult  # noqa: E402
from verify import changed_tests, ctest_items, scenario_bisect  # noqa: E402
from verify.changed_tests import UnitScope, run_changed  # noqa: E402
from verify.affected_tests import DependentSelection  # noqa: E402

PRESET = "Ninja-Release"
SCENARIOS = [f"game/automation/s{index}.scenario.xml" for index in range(4)]
UNIT_SOURCE = "Test/Unit/Engine/TestFoo.cpp"
REAL_ROOT = Path(__file__).resolve().parents[3]
CONFIGS = ("Scripts/verify/Verify.json", "Scripts/verify/Quarantine.json", "Config/Dev/AssetIdentity.json", "Config/Verify/ManualScenarios.json")


class InterruptedRunError(Exception):
    """실행이 도중에 끊겼다."""


class ChangedStageCase(unittest.TestCase):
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

    def read_record(self) -> list[str]:
        document = json.loads((self.root / "build/Verify/failed_tests.json").read_text(encoding="utf-8"))
        return document.get("changed", {}).get("tests", [])
