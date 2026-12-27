"""
gpu-release 범위 판정(`stage_scope.py`)과 changed 가 통과시킨 항목 · 시나리오의 기록(`changed_tests.accumulate_passed`).

실행: python -X utf8 Scripts/verify/tests/test_gpu_scope.py (CTest `Scripts.GpuScope`). ctest 를 띄우지 않고, git 은 옮긴 골든 테스트의 임시 저장소에만 쓴다.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.app_run import AppExitLabel, StageRun, make_stage_report_path  # noqa: E402
from common.content_layout import GOLDEN_ROOT, LAYOUT  # noqa: E402
from common.key_tables import ReportKey, ReportKind, make_scenario_report, make_test_report  # noqa: E402
from verify.verify_record import PARENT_REPORT_NAME, BackendRun  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import move_tracked_file, read_head_commit  # noqa: E402
from verify.changed_tests import (PASSED_TESTS_FILE, ChangedFile, ChangedRow, ChangedRun, CtestItem, ScenarioBatch, accumulate_passed,  # noqa: E402
                                  list_passed_batch_scenarios, list_passed_whole_tests, list_session_scenarios, select_carried_passed)
from verify.stage_scope import (GpuPlan, apply_changed_passed, decide_scope, list_stage_results, merge_pending, read_changed_passed, read_failed_chain_stages,  # noqa: E402
                              read_gpu_plan, read_scope_inputs)

SHA = "a" * 40
GAME = "game"
CONTENT = LAYOUT.make_content_path(GAME)   # 배포 콘텐츠의 디스크 자리
UNIT = CtestItem("UnitTests.0", ("App", "--test"), "", labels=("nogpu",))
IMPORT = CtestItem("Import.Assets", ("App", "--import"), "", labels=("import",))
CHAIN = CtestItem("Scenario.hub", ("App", f"-scenario={GAME}/automation/a.scenario.xml,{GAME}/automation/b.scenario.xml"), "", labels=("hostgpu",))
EDITOR = CtestItem("Scenario.editor", ("App", "-scenario=dev/game/automation/engine/editor/e.scenario.xml", f"-gv_firstScene={GAME}/maps/world/editor_test.scene.xml"), "", labels=("hostgpu",))
PAIR = CtestItem("Scenario.hub.sequence.s", ("cmake", f"-DSCENARIOS={GAME}/automation/sequence/s.1.scenario.xml,{GAME}/automation/sequence/s.2.scenario.xml",
                                              "-P", "RunStateDirPair.cmake"), "", labels=("hostgpu",))
NET = CtestItem("Net.login.mmo", ("py", "-m", "Scripts", "login-session", "mmo"), "", labels=("net",))
LOAD = CtestItem("Scenario.hub.load.l", ("App", f"-scenario={GAME}/automation/load/l.scenario.xml"), "", labels=("load",))
SOAK = CtestItem("Scenario.hub.load.l.soak", LOAD.command, "", labels=("soak",))   # 재기만 하는 항목 둘 — 범위에 들지 않는다
ITEMS = [UNIT, IMPORT, CHAIN, EDITOR, PAIR, NET, LOAD, SOAK]
NET_TESTS = {"Net.login.mmo": (f"{GAME}/automation/net_pair/n.scenario.xml",)}
# 골든 → 시나리오(메타의 `scenario` 칸 — content_layout.find_golden_scenario 가 읽는다). 표에 없는 골든은 KeyError 로 멈춘다(이름으로 짐작하지 않는다)
GOLDEN_SCENARIOS = {f"{GOLDEN_ROOT}/{GAME}/automation/game.hub.b.shot.dx12.ppm": f"{CONTENT}/automation/b.scenario.xml"}
FIND_SCENARIO = GOLDEN_SCENARIOS.__getitem__
# Content 기준 참조 표: a 시나리오 → 숲 씬 → 나무 머티리얼, 편집기 씬 → 바위 머티리얼(편집기 체인이 명령줄로 연다)
REFERENCES = {
    f"{GAME}/automation/a.scenario.xml": {f"{GAME}/maps/forest.scene.xml"},
    f"{GAME}/maps/forest.scene.xml": {f"{GAME}/materials/tree.material"},
    f"{GAME}/maps/world/editor_test.scene.xml": {f"{GAME}/materials/rock.material"},
}


A, B = f"{GAME}/automation/a.scenario.xml", f"{GAME}/automation/b.scenario.xml"
D, N = f"{GAME}/automation/desktop/d.scenario.xml", f"{GAME}/automation/net_pair/n.scenario.xml"


CHAIN3 = CtestItem("Scenario.hub", ("App", f"-scenario={A},{B},{D}"), "", labels=("hostgpu",))   # 단계 셋 — 진 단계 · 통과한 단계 · 그 뒤 바뀐 단계를 가른다


def _scope(*changed: str, passed: tuple[str, ...] = ()) -> tuple[list[str], list[str], str]:
    return decide_scope(list(changed), FIND_SCENARIO, REFERENCES, ITEMS, NET_TESTS, passed)


def _backend(backend: str, *stages: tuple[str, str | None], result: str = "failed") -> BackendRun:
    """부모 보고의 백엔드 자식 하나 — 단계마다 (경로, 보고의 결과. None 이면 보고가 없다)."""
    return BackendRun(backend, result, 0, "", [StageRun(path, path, Path("report.json"), None if stage_result is None else {ReportKey.result: stage_result})
                                               for path, stage_result in stages])


def _write_chain_report(automation: Path, folder: str, map_backend: dict[str, tuple[str, list[tuple[str, str]]]]) -> Path:
    """체인 실행 하나의 부모 보고와 단계 보고를 App 이 쓰는 꼴로 쓴다(@p map_backend: 백엔드 → (자식 결과 이름, 단계마다 (경로, 결과))). 부모 보고 경로를 돌려준다."""
    run_folder = automation / folder
    run_folder.mkdir(parents=True)
    list_entry = []
    for backend, (label, list_stage) in map_backend.items():
        report = run_folder / f"{backend}.json"
        for index, (path, result) in enumerate(list_stage):
            make_stage_report_path(report, index, len(list_stage)).write_text(
                json.dumps(make_scenario_report({ReportKey.name: path, ReportKey.result: result, ReportKey.startedAtUnixMs: 1, ReportKey.backend: backend})), encoding="utf-8")
        list_entry.append({ReportKey.name: backend, ReportKey.result: label, ReportKey.exitCode: 0, ReportKey.log: "", ReportKey.report: report.as_posix(),
                           ReportKey.startedAtUnixMs: 1, ReportKey.stages: [{ReportKey.path: path, ReportKey.name: path} for path, _ in list_stage]})
    parent = run_folder / PARENT_REPORT_NAME
    parent.write_text(json.dumps(make_test_report(ReportKind.ScenarioParent, {}, list_entry)), encoding="utf-8")
    return parent


class GpuScopeTest(unittest.TestCase):
    def test_engine_code_runs_units_only(self) -> None:
        """엔진 · 코어 · RHI 코드, 공용 셰이더, 빌드 설정만 바뀌면 시나리오 항목은 돌지 않는다(바뀐 것만 — 전체는 --full)."""
        for path in ("Source/Engine/Render/Renderer.cpp", "Source/Core/Container/vector.h", "Source/RHI/Vulkan/Device.cpp", "CMakeLists.txt",
                     "cmake/Modules/Build/SourceTree.cmake", "Test/Integration/Scenario/CMakeLists.txt", "Config/Build/CookContract.json",
                     "Scripts/verify/LoadBudgets.json"):   # 예산 표만 바뀌어도 Scripts.LoadBudget(nogpu)은 돈다
            with self.subTest(path=path):
                self.assertEqual(_scope(path)[:2], (["UnitTests.0", "Import.Assets"], []))

    def test_content_only_runs_units_and_reached_items(self) -> None:
        list_run, list_skip, _ = _scope(f"{CONTENT}/materials/tree.material")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.hub"], "단위 · 임포트는 늘, 시나리오 항목은 닿은 것만, 부하는 빼고")
        self.assertEqual(list_skip, [B], "체인은 닿은 단계(a)만 돌고 닿지 않은 단계는 뺀다")
        list_run, list_skip, _ = _scope(f"{CONTENT}/materials/rock.material")
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.editor"], []), "명령줄로 여는 씬에 닿으면 그 항목의 단계 전부")
        list_run, list_skip, _ = _scope(f"{GOLDEN_ROOT}/{GAME}/automation/game.hub.b.shot.dx12.ppm", f"{CONTENT}/automation/sequence/s.2.scenario.xml",
                                       f"{CONTENT}/automation/net_pair/n.scenario.xml")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.hub", "Scenario.hub.sequence.s", "Net.login.mmo"], "골든 · 쌍 · 여러 프로세스 시나리오")
        self.assertEqual(list_skip, [A], "쌍 · 여러 프로세스 항목은 단계를 나누지 않는다")
        list_run, _, _ = _scope("Scripts/verify/stage_scope.py", "Source/Engine/Render/Tests/TestRenderer.cpp")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets"], "스크립트 · 테스트 코드만 바뀌면 시나리오 항목은 돌지 않는다")

    def test_changed_passed_scenarios_are_not_run_twice(self) -> None:
        """같은 sha 에서 changed 가 모든 백엔드로 통과시킨 시나리오는 돌 단계에서 빠진다 — 닿은 단계가 모두 그것이면 항목도 돌지 않는다."""
        list_run, list_skip, _ = _scope(f"{CONTENT}/materials/tree.material", passed=(A,))
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets"], []))
        list_run, list_skip, _ = _scope(f"{GOLDEN_ROOT}/{GAME}/automation/game.hub.b.shot.dx12.ppm", f"{CONTENT}/materials/tree.material", passed=(A,))
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.hub"], [A]), "닿음 상한을 넘어 changed 가 돌지 않은 단계만 남는다")

    def test_unreached_asset_is_noted_not_run_in_full(self) -> None:
        list_run, list_skip, reason = _scope(f"{CONTENT}/ui/theme.json")
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets"], []), "코드가 이름으로 고르는 에셋이어도 전체로 바꾸지 않는다")
        self.assertIn("theme.json - 필요하면 --full", reason)

    def test_resume_runs_pending_and_reached_only(self) -> None:
        """앞 실행이 진 항목을 잇는 범위: 단위 · 임포트는 진 것만, 진 체인은 뺄 단계 없이 통째로, 없어진 이름은 뺀다."""
        list_run, list_skip, _ = decide_scope([f"{CONTENT}/materials/rock.material"], FIND_SCENARIO, REFERENCES, ITEMS, NET_TESTS, include_plain=False)
        self.assertEqual(list_run, ["Scenario.editor"], "단위 · 임포트는 늘 돌지 않는다")
        list_run, list_skip, list_gone = merge_pending(["Scenario.hub"], [B], ["Import.Assets", "Scenario.hub", "Gone.x"], ITEMS, NET_TESTS)
        self.assertEqual((list_run, list_skip, list_gone), (["Scenario.hub", "Import.Assets"], [], ["Gone.x"]), "진 체인의 단계 b 도 돈다")
        self.assertEqual(merge_pending(["Scenario.hub"], [], ["Scenario.hub"], ITEMS, NET_TESTS, {B})[1], [B], "이 커밋의 changed 가 통과시킨 단계는 진 체인에서도 뺀다")

    def test_resumed_chain_runs_failed_and_reached_stages_only(self) -> None:
        """진 체인은 진 커밋까지 통과했다고 적힌 단계를 빼고 돈다. 그 뒤 바뀐 것이 닿는 단계는 통과 기록이 있어도 돌고, 단계를 나누지 않는 항목은 통째로 돈다."""
        items = [UNIT, CHAIN3, PAIR, NET]
        self.assertEqual(merge_pending([], [], ["Scenario.hub"], items, NET_TESTS, set(), {A, D}), (["Scenario.hub"], [A, D], []), "진 b 만 돈다")
        self.assertEqual(merge_pending(["Scenario.hub"], [B, D], ["Scenario.hub"], items, NET_TESTS, set(), {A, D})[1], [D],
                         "진 커밋 뒤 바뀐 것이 닿은 a 는 통과 기록이 있어도 돈다 - 빼면 바뀐 입력을 보지 않고 통과한다")
        self.assertEqual(merge_pending([], [], ["Scenario.hub"], items, NET_TESTS)[1], [], "통과 기록이 없는 체인은 통째로 돈다")
        pair, net = ["Scenario.hub.sequence.s", "Net.login.mmo"], {f"{GAME}/automation/sequence/s.1.scenario.xml", N}
        self.assertEqual(merge_pending([], [], pair, items, NET_TESTS, set(), net), (pair, [], []), "쌍 · 여러 프로세스 항목은 단계를 빼지 않는다")
        self.assertEqual(merge_pending(["Scenario.editor"], ["x.scenario.xml"], ["Scenario.hub"], [*items, EDITOR], NET_TESTS, set(), {A})[1], ["x.scenario.xml", A],
                         "다른 체인의 뺄 단계는 그대로다")

    def test_resumed_plan_reads_the_passed_stages_of_the_failed_commit(self) -> None:
        """실제 범위 판정(`read_gpu_plan`)이 진 커밋의 통과 기록을 읽어 진 체인에서 진 단계와 그 뒤 바뀐 단계만 고른다."""
        failed_sha = "f" * 40
        read_record = mock.Mock(side_effect=lambda root, record, sha: (A, D) if (record, sha) == ("gpu-release", failed_sha) else ())
        with mock.patch.multiple("verify.stage_scope", get_main_working_tree=mock.Mock(return_value=Path(".")), get_build_dir=mock.Mock(return_value=Path(".")),
                                 read_changed_passed=mock.Mock(return_value=([], [])), read_scope_inputs=mock.Mock(return_value=([f"{CONTENT}/automation/a.scenario.xml"], REFERENCES)),
                                 _read_ctest_items=mock.Mock(return_value=[UNIT, CHAIN3]), read_passed_stages=read_record), \
                mock.patch("network_sessions.network_test_items.read_items", return_value=[]):
            plan = read_gpu_plan(Path("."), "P", SHA, failed_sha, ["Scenario.hub"])
            self.assertEqual((plan.list_run, plan.list_skip_scenario), (("Scenario.hub",), (D,)), "a 는 그 뒤 바뀌어 돌고, 진 b 도 돌고, d 만 뺀다")
            self.assertIn("앞 실행의 진 항목 1 개 더함(Scenario.hub 2/3 단계)", plan.reason)
            self.assertEqual(read_gpu_plan(Path("."), "P", SHA, "e" * 40, ["Scenario.hub"]).list_skip_scenario, (), "다른 커밋의 통과 기록으로는 빼지 않는다")
            read_record.reset_mock()
            self.assertEqual(read_gpu_plan(Path("."), "P", SHA, failed_sha).list_skip_scenario, (B, D), "진 항목 없이 도는 범위는 닿은 단계만 돈다")
            read_record.assert_not_called()

    def test_only_confirmed_stages_count_as_passed(self) -> None:
        """진 체인의 단계 가운데 통과로 적는 것은 맡은 백엔드가 모두 보고로 확인한 것뿐이다 - 여기서 참이면 다음 실행이 그 단계를 돌지 않는다."""
        passed_run = _backend("vk", (A, "Passed"), (B, "Passed"), (D, "Passed"), result="passed")
        self.assertEqual(list_stage_results([_backend("dx12", (A, "Passed"), (B, "Failed"), (D, "Passed")), passed_run]), {A: True, B: False, D: True},
                         "한 백엔드에서 진 단계는 다른 백엔드가 통과해도 진 것이다")
        self.assertEqual(list_stage_results([_backend("dx12", (A, "Passed"), (B, "Crash"), (D, None)), passed_run]), {A: True, B: False, D: False},
                         "크래시한 단계와 그 뒤 돌지 못한 단계는 통과가 아니다")
        self.assertEqual(list_stage_results([_backend("dx12", (A, "Passed"), (B, "Passed"), (D, "Crash")), passed_run]), {A: False, B: False, D: False},
                         "끝 단계의 지은 Crash 뿐이면 종료 중 실패일 수 있다 - 어느 단계 탓인지 몰라 그 자식이 돈 단계를 모두 다시 돈다")
        self.assertEqual(list_stage_results([_backend("dx12", (A, "Skipped"), (B, "Failed")), _backend("vk", (A, "Skipped"), (B, "Passed"))]), {A: False, B: False},
                         "모든 백엔드가 건너뛴 단계는 한 번도 돌지 않았다")
        self.assertEqual(list_stage_results([_backend("dx12", (A, "Skipped"), (B, "Failed")), _backend("vk", (A, "Passed"), (B, "Passed"))])[A], True)
        skipped_run = _backend("gl", (A, None), (B, None), result=AppExitLabel.RHIUnusableHere)
        self.assertEqual(list_stage_results([skipped_run, _backend("dx12", (A, "Passed"), (B, "Failed"))]), {A: True, B: False}, "이 기계에서 못 여는 백엔드는 세지 않는다")
        self.assertEqual(list_stage_results([skipped_run]), {A: False, B: False}, "돈 백엔드가 없으면 통과가 아니다")
        both = [_backend("dx12", (A, "Passed"), (B, "Passed")), _backend("vk", (A, "Passed"), (B, "Passed"))]
        self.assertEqual(list_stage_results(both, [f"{B}: dx12 와 vk 의 기록이 다르다"]), {A: True, B: False}, "백엔드 사이 기록이 다른 단계는 단계 보고가 통과여도 진 것이다")
        self.assertEqual(list_stage_results(both, ["어느 단계인지 모르는 줄"]), {A: False, B: False})

    def test_failed_chain_reports_are_read_from_this_run_only(self) -> None:
        """통과한 단계는 이번 ctest 가 쓴 진 체인의 부모 보고에서만 읽는다. 앞 실행의 보고 · 못 읽은 보고 · 진 단계를 짚지 못한 체인은 통과를 보태지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            automation = Path(folder)
            _write_chain_report(automation, "hub/per-backend-1", {"dx12": ("failed", [(A, "Passed"), (B, "Failed")])})
            _write_chain_report(automation, "desktop/per-backend-2", {"dx12": ("passed", [(D, "Passed")])})
            _write_chain_report(automation, "net/per-backend-3", {"dx12": ("failed", [(N, "Passed")])})   # 단계 보고는 통과인데 자식이 졌다(종료 중 실패)
            stale = _write_chain_report(automation, "hub/per-backend-0", {"dx12": ("failed", [(A, "Failed"), ("old.scenario.xml", "Passed")])})
            os.utime(stale, (1.0, 1.0))
            (automation / "hub/per-backend-9").mkdir()
            (automation / "hub/per-backend-9/parent.json").write_text("{", encoding="utf-8")
            self.assertEqual(read_failed_chain_stages(automation, 100.0), {A: True, B: False, N: False},
                             "통과한 체인(d)은 싣지 않고, 종료 중에 진 자식의 단계(n)는 보고가 통과여도 진 것이다. 앞 실행의 보고(per-backend-0)와 깨진 보고는 읽지 않는다")
            _write_chain_report(automation, "hub/per-backend-4", {"vk": ("failed", [(A, "Failed"), (B, "Passed")])})
            self.assertEqual(read_failed_chain_stages(automation, 100.0), {A: False, B: False, N: False}, "두 보고에 나온 단계는 하나라도 지면 진 것이다")
            self.assertEqual(read_failed_chain_stages(automation / "none", 100.0), {}, "보고 폴더가 없으면 통과한 단계도 없다")

    def test_moved_golden_is_read_at_its_new_path_only(self) -> None:
        """옮긴 골든의 옛 경로는 메타가 없다 - 범위 입력에 들면 시나리오를 묻다가 단계가 진다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            for config in ("Scripts/verify/Verify.json", "Config/Dev/AssetIdentity.json"):
                write_fixture_file(root / config, (Path(__file__).resolve().parents[3] / config).read_text(encoding="utf-8"))
            write_fixture_file(root / GOLDEN_ROOT / "old/a.dx12.golden.json", "{}\n")
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "-m", "a")
            base = read_head_commit(root)
            move_tracked_file(root, f"{GOLDEN_ROOT}/old/a.dx12.golden.json", f"{GOLDEN_ROOT}/new/a.dx12.golden.json")
            run_fixture_git(root, "commit", "-q", "-m", "b")
            self.assertEqual(read_scope_inputs(root, "HEAD", base)[0], [f"{GOLDEN_ROOT}/new/a.dx12.golden.json"])

    def test_scenario_item_without_known_scenarios_runs(self) -> None:
        unknown = CtestItem("Scenario.mystery", ("App", "-mystery"), "", labels=("hostgpu",))
        list_run = decide_scope(["Scripts/verify/stage_scope.py"], FIND_SCENARIO, REFERENCES, [unknown], {})[0]
        self.assertEqual(list_run, ["Scenario.mystery"])

    def test_changed_passed_items_are_excluded(self) -> None:
        self.assertEqual(apply_changed_passed(None, ["Scenario.a"], "r"), GpuPlan(None, ("Scenario.a",), "r"))
        plan = apply_changed_passed(["UnitTests.0", "Scenario.a", "Scenario.b"], ["Scenario.a", "Scenario.c"], "r")
        self.assertEqual(plan, GpuPlan(("UnitTests.0", "Scenario.b"), ("Scenario.a",), "r"), "범위 밖 이름은 뺀 수에 들지 않는다")
        self.assertEqual(plan.describe(), "범위(2 항목) · 뺀 항목 1")
        self.assertEqual(GpuPlan(None, (), "r").describe(), "전체 · 뺀 항목 0")
        with tempfile.TemporaryDirectory() as temp:
            build_dir = Path(temp)
            self.assertEqual(read_changed_passed(build_dir, SHA), ([], []), "기록이 없으면 빼지 않는다")
            (build_dir / PASSED_TESTS_FILE).parent.mkdir(parents=True)
            (build_dir / PASSED_TESTS_FILE).write_text(json.dumps({"sha": SHA, "tests": ["Scenario.a"]}), encoding="utf-8")
            self.assertEqual(read_changed_passed(build_dir, SHA), (["Scenario.a"], []), "scenarios 칸이 없는 기록은 단계를 빼지 않는다")
            (build_dir / PASSED_TESTS_FILE).write_text(json.dumps({"sha": SHA, "tests": [], "scenarios": ["game/b.scenario.xml"]}), encoding="utf-8")
            self.assertEqual(read_changed_passed(build_dir, SHA), ([], ["game/b.scenario.xml"]))
            self.assertEqual(read_changed_passed(build_dir, "b" * 40), ([], []), "다른 커밋의 changed 통과는 이 커밋을 보지 않았다")

    def test_changed_passed_scenarios_are_skipped_in_chains(self) -> None:
        """통과한 시나리오는 전체 · 범위 어느 쪽이든 체인에서 뺄 단계로 실리고, 끝 줄 칸에 수가 붙는다."""
        plan = apply_changed_passed(None, [], "r", ["game/b.scenario.xml", "game/a.scenario.xml", "game/b.scenario.xml"])
        self.assertEqual(plan.list_skip_scenario, ("game/a.scenario.xml", "game/b.scenario.xml"))
        self.assertEqual(plan.describe(), "전체 · 뺀 항목 0 · 뺀 단계 2")
        self.assertEqual(apply_changed_passed(["Scenario.hub"], [], "r", ["game/a.scenario.xml"]).list_skip_scenario, ("game/a.scenario.xml",))

    def test_changed_passed_lists_keep_passed_runs_only(self) -> None:
        """통째로 돈 실행 · 묶음 시나리오 가운데 진 줄이 없는 것만 — 좁힌 단위 실행은 들지 않고, 진 실행에서도 통과한 몫은 남는다."""
        changed = [ChangedFile("M", "Content/x")]
        single = CtestItem("Scenario.hub.desktop.d", ("App", f"-scenario={D}"), "")
        list_batch = [ScenarioBatch(CHAIN, [(A, changed), (B, changed)], [], Path("."), 1), ScenarioBatch(single, [(D, changed)], [], Path("."), 1)]
        list_run = [ChangedRun("UnitTests", changed, [], "", Path("."), 1),
                    ChangedRun("UnitTests.Editor", changed, [], "", Path("."), 1, whole_test="UnitTests.Editor"),
                    ChangedRun("Net.login.mmo", changed, [], "", Path("."), 1, whole_test="Net.login.mmo")]
        passed, failed = ChangedRow("x", "바뀐 것", "", "통과", "?"), ChangedRow("x", "바뀐 것", "Assertion", "졌다", "?")
        map_row = {id(list_run[0]): [passed], id(list_run[1]): [passed], id(list_run[2]): [failed],
                   id(list_batch[0]): [ChangedRow(A, "바뀐 것", "", "통과 — dx12", "?"), ChangedRow(B, "바뀐 것", "GoldenMismatch", "[백엔드 vk] 다르다", "?")],
                   id(list_batch[1]): [ChangedRow(D, "바뀐 것", "", "통과 — dx12", "?")]}
        self.assertEqual(list_passed_whole_tests(list_run, map_row), ["UnitTests.Editor"], "진 Net 항목과 좁힌 단위 실행은 뺀다")
        self.assertEqual(list_passed_batch_scenarios(list_batch, map_row), [A, D], "같은 묶음에서 진 b 만 뺀다")
        self.assertEqual(list_session_scenarios(ITEMS, {N: "Net.login.mmo"}),
                         {"Scenario.hub.sequence.s": [f"{GAME}/automation/sequence/s.1.scenario.xml", f"{GAME}/automation/sequence/s.2.scenario.xml"], "Net.login.mmo": [N]})

    def test_resumed_runs_accumulate_changed_passed(self) -> None:
        """이어 돈 changed 는 앞 실행의 통과 몫을 이 sha 의 기록으로 이어 받는다. 입력이 바뀐 항목(다시 고른 것 · 바뀐 파일이 닿은 것)은 이번 결과만 남는다."""
        chains = {"Scenario.hub": [A, B], "Scenario.hub.desktop.d": [D]}
        sessions = {"Net.login.mmo": [N]}
        previous = {"sha": "b" * 40, "tests": ["Net.login.mmo", "Scenario.hub.desktop.d", "UnitTests.Editor"], "scenarios": [A, D]}

        def accumulate(carried: dict = previous, selected: tuple[str, ...] = (), touched: tuple[str, ...] = (),
                       tests: tuple[str, ...] = (), scenarios: tuple[str, ...] = (), with_items: bool = True) -> tuple[list[str], list[str]]:
            result = accumulate_passed(carried, SHA, set(selected), set(touched), tests, scenarios, chains if with_items else {}, sessions if with_items else {})
            self.assertEqual(result["sha"], SHA, "기록은 늘 이 커밋의 것이다")
            return result["tests"], result["scenarios"]

        self.assertEqual(accumulate(touched=(B,), scenarios=(B,)), (["Net.login.mmo", "Scenario.hub", "Scenario.hub.desktop.d", "UnitTests.Editor"], [A, B, D]),
                         "앞 실행의 a 와 이번의 b 가 체인을 모두 덮는다 — 이번 몫만 적으면 gpu-release 가 a · d · 에디터 단위 · Net 을 다시 돈다")
        self.assertEqual(accumulate(touched=(A,)), (["Net.login.mmo", "Scenario.hub.desktop.d", "UnitTests.Editor"], [D]), "입력이 바뀌었는데 통과하지 못한(상한에 걸려 돌지 않은) a 는 뺀다")
        self.assertEqual(accumulate(touched=(D,)), (["Net.login.mmo", "UnitTests.Editor"], [A]), "시나리오가 빠지면 그 체인 항목도 빠진다")
        self.assertEqual(accumulate(selected=("UnitTests.Editor",))[0], ["Net.login.mmo", "Scenario.hub.desktop.d"], "다시 골라 진 통째 항목은 뺀다")
        self.assertEqual(accumulate(selected=("UnitTests.Editor",), tests=("UnitTests.Editor",))[0], ["Net.login.mmo", "Scenario.hub.desktop.d", "UnitTests.Editor"])
        self.assertEqual(accumulate(touched=(N,))[0], ["Scenario.hub.desktop.d", "UnitTests.Editor"], "바뀐 파일이 닿은 시나리오를 띄우는 여러 프로세스 항목은 뺀다")
        self.assertEqual(accumulate(carried={}, scenarios=(D,)), (["Scenario.hub.desktop.d"], [D]), "이어 받은 것이 없으면 이번 몫만")
        self.assertEqual(accumulate(with_items=False), (previous["tests"], previous["scenarios"]), "돌 것이 없어 ctest 항목을 읽지 않은 실행은 이름을 그대로 옮긴다")

    def test_changed_passed_is_carried_only_when_this_run_saw_every_change_since(self) -> None:
        """앞 기록의 커밋 뒤 바뀐 파일을 이번 실행이 모두 봤을 때만 이어 받는다 — 하나라도 보지 않았으면 그 파일이 닿는 항목의 입력이 바뀌었을 수 있다."""
        previous = {"sha": "b" * 40, "tests": ["UnitTests.Editor"], "scenarios": [A]}
        seen = [ChangedFile("M", "Content/x"), ChangedFile("A", "Content/y")]
        self.assertIs(select_carried_passed(previous, [ChangedFile("M", "Content/x")], seen), previous)
        self.assertIs(select_carried_passed(previous, [], seen), previous, "같은 커밋에서 다시 돌았다")
        self.assertEqual(select_carried_passed(previous, [ChangedFile("M", "Content/z")], seen), {}, "좁힌 범위 밖에서 바뀐 파일이 있다")
        self.assertEqual(select_carried_passed(previous, None, seen), {}, "앞 기록의 커밋과 견주지 못했다(지운 커밋)")
        self.assertEqual(select_carried_passed(None, None, seen), {}, "앞 기록이 없다(--full 도 읽지 않는다)")


if __name__ == "__main__":
    unittest.main()
