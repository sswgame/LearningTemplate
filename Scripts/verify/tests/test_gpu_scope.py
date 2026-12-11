"""
gpu-release 범위 판정(`gpu_scope.py`)과 changed 가 통째로 통과시킨 항목(`changed_tests.list_whole_tests`).

실행: python -X utf8 Scripts/verify/tests/test_gpu_scope.py (CTest `Scripts.GpuScope`). git · ctest 를 띄우지 않는다(Config/Dev/Verify.json 만 읽는다).
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.changed_tests import PASSED_TESTS_FILE, ChangedFile, ChangedRun, CtestItem, ScenarioBatch, find_golden_scenario, list_batch_scenarios, list_whole_tests  # noqa: E402
from verify.gpu_scope import GpuPlan, apply_changed_passed, decide_scope, merge_pending, read_changed_passed  # noqa: E402

SHA = "a" * 40
GAME = "game/hub"
UNIT = CtestItem("UnitTests.0", ("App", "--test"), "", labels=("nogpu",))
IMPORT = CtestItem("Import.Assets", ("App", "--import"), "", labels=("import",))
CHAIN = CtestItem("Scenario.playground", ("App", f"-scenario={GAME}/automation/a.scenario.xml,{GAME}/automation/b.scenario.xml"), "", labels=("hostgpu",))
EDITOR = CtestItem("Scenario.editor", ("App", "-scenario=engine/automation/editor/e.scenario.xml", f"-gv_firstScene={GAME}/maps/editortest.scene.xml"), "", labels=("hostgpu",))
PAIR = CtestItem("Scenario.playground.sequence.s", ("cmake", f"-DPAIR={GAME}/automation/sequence/s", "-P", "RunStateDirPair.cmake"), "", labels=("hostgpu",))
NET = CtestItem("Net.login.mmo", ("py", "-m", "Scripts", "login-session", "mmo"), "", labels=("net",))
LOAD = CtestItem("Scenario.playground.load.l", ("App", f"-scenario={GAME}/automation/load/l.scenario.xml"), "", labels=("load",))
ITEMS = [UNIT, IMPORT, CHAIN, EDITOR, PAIR, NET, LOAD]
NET_TESTS = {"Net.login.mmo": (f"{GAME}/automation/netpair/n.scenario.xml",)}
SCENARIO_NAMES = {f"Content/{GAME}/automation/a.scenario.xml": "game.hub.a", f"Content/{GAME}/automation/b.scenario.xml": "game.hub.b",
                  "Content/engine/automation/editor/e.scenario.xml": "editor.e"}
# Content 기준 참조 표: a 시나리오 → 숲 씬 → 나무 머티리얼, 편집기 씬 → 바위 머티리얼(편집기 체인이 명령줄로 연다)
REFERENCES = {
    f"{GAME}/automation/a.scenario.xml": {f"{GAME}/maps/forest.scene.xml"},
    f"{GAME}/maps/forest.scene.xml": {f"{GAME}/materials/tree.material"},
    f"{GAME}/maps/editortest.scene.xml": {f"{GAME}/materials/rock.material"},
}


A, B = f"{GAME}/automation/a.scenario.xml", f"{GAME}/automation/b.scenario.xml"


def scope(*changed: str, passed: tuple[str, ...] = ()) -> tuple[list[str], list[str], str]:
    return decide_scope(list(changed), SCENARIO_NAMES, REFERENCES, ITEMS, NET_TESTS, passed)


class GpuScopeTest(unittest.TestCase):
    def test_engine_code_runs_units_only(self) -> None:
        """엔진 · 코어 · RHI 코드, 공용 셰이더, 빌드 설정만 바뀌면 시나리오 항목은 돌지 않는다(바뀐 것만 — 전체는 --full)."""
        for path in ("Source/Engine/Render/Renderer.cpp", "Source/Core/Container/vector.h", "Source/RHI/Vulkan/Device.cpp", "CMakeLists.txt",
                     "cmake/Modules/Build/SourceTree.cmake", "Test/Integration/Scenario/CMakeLists.txt", "Config/Engine/CookContract.json"):
            with self.subTest(path=path):
                self.assertEqual(scope(path)[:2], (["UnitTests.0", "Import.Assets"], []))

    def test_content_only_runs_units_and_reached_items(self) -> None:
        list_run, list_skip, _ = scope(f"Content/{GAME}/materials/tree.material")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.playground"], "단위 · 임포트는 늘, 시나리오 항목은 닿은 것만, 부하는 빼고")
        self.assertEqual(list_skip, [B], "체인은 닿은 단계(a)만 돌고 닿지 않은 단계는 뺀다")
        list_run, list_skip, _ = scope(f"Content/{GAME}/materials/rock.material")
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.editor"], []), "명령줄로 여는 씬에 닿으면 그 항목의 단계 전부")
        self.assertEqual(find_golden_scenario("Content/engine/automation/editor/golden/editor.e.shot.dx12.ppm", list(SCENARIO_NAMES), SCENARIO_NAMES),
                         "Content/engine/automation/editor/e.scenario.xml", "골든 앞머리는 파일 줄기가 아니라 <Scenario name> 이다")
        list_run, list_skip, _ = scope(f"Content/{GAME}/automation/golden/game.hub.b.shot.dx12.ppm", f"Content/{GAME}/automation/sequence/s.2.scenario.xml",
                                       f"Content/{GAME}/automation/netpair/n.scenario.xml")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.playground", "Scenario.playground.sequence.s", "Net.login.mmo"], "골든 · 쌍 · 여러 프로세스 시나리오")
        self.assertEqual(list_skip, [A], "쌍 · 여러 프로세스 항목은 단계를 나누지 않는다")
        list_run, _, _ = scope("Scripts/verify/gpu_scope.py", "Source/Engine/Render/Tests/TestRenderer.cpp")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets"], "스크립트 · 테스트 코드만 바뀌면 시나리오 항목은 돌지 않는다")

    def test_changed_passed_scenarios_are_not_run_twice(self) -> None:
        """같은 sha 에서 changed 가 모든 백엔드로 통과시킨 시나리오는 돌 단계에서 빠진다 — 닿은 단계가 모두 그것이면 항목도 돌지 않는다."""
        list_run, list_skip, _ = scope(f"Content/{GAME}/materials/tree.material", passed=(A,))
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets"], []))
        list_run, list_skip, _ = scope(f"Content/{GAME}/automation/golden/game.hub.b.shot.dx12.ppm", f"Content/{GAME}/materials/tree.material", passed=(A,))
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.playground"], [A]), "닿음 상한을 넘어 changed 가 돌지 않은 단계만 남는다")

    def test_unreached_asset_is_noted_not_run_in_full(self) -> None:
        list_run, list_skip, reason = scope(f"Content/{GAME}/ui/theme.json")
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets"], []), "코드가 이름으로 고르는 에셋이어도 전체로 바꾸지 않는다")
        self.assertIn("theme.json - 필요하면 --full", reason)

    def test_resume_runs_pending_and_reached_only(self) -> None:
        """앞 실행이 진 항목을 잇는 범위: 단위 · 임포트는 진 것만, 진 체인은 뺄 단계 없이 통째로, 없어진 이름은 뺀다."""
        list_run, list_skip, _ = decide_scope([f"Content/{GAME}/materials/rock.material"], SCENARIO_NAMES, REFERENCES, ITEMS, NET_TESTS, include_plain=False)
        self.assertEqual(list_run, ["Scenario.editor"], "단위 · 임포트는 늘 돌지 않는다")
        list_run, list_skip, list_gone = merge_pending(["Scenario.playground"], [B], ["Import.Assets", "Scenario.playground", "Gone.x"], ITEMS, NET_TESTS)
        self.assertEqual((list_run, list_skip, list_gone), (["Scenario.playground", "Import.Assets"], [], ["Gone.x"]), "진 체인의 단계 b 도 돈다")

    def test_scenario_item_without_known_scenarios_runs(self) -> None:
        unknown = CtestItem("Scenario.mystery", ("App", "-mystery"), "", labels=("hostgpu",))
        list_run = decide_scope(["Scripts/verify/gpu_scope.py"], SCENARIO_NAMES, REFERENCES, [unknown], {})[0]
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
        self.assertEqual(apply_changed_passed(["Scenario.playground"], [], "r", ["game/a.scenario.xml"]).list_skip_scenario, ("game/a.scenario.xml",))

    def test_changed_whole_tests(self) -> None:
        """통째로 돈 항목만 — 체인은 시나리오를 모두 돈 것, 좁힌 단위 실행은 들지 않는다."""
        changed = [ChangedFile("M", "Content/x")]
        a, b = f"{GAME}/automation/a.scenario.xml", f"{GAME}/automation/b.scenario.xml"
        single = CtestItem("Scenario.playground.desktop.d", ("App", f"-scenario={GAME}/automation/desktop/d.scenario.xml"), "")
        list_batch = [ScenarioBatch(CHAIN, [(a, changed)], [], Path("."), 1),
                      ScenarioBatch(single, [(f"{GAME}/automation/desktop/d.scenario.xml", changed)], [], Path("."), 1)]
        list_run = [ChangedRun("UnitTests", changed, [], "", Path("."), 1),
                    ChangedRun("UnitTests.Editor", changed, [], "", Path("."), 1, whole_test="UnitTests.Editor"),
                    ChangedRun("Net.login.mmo", changed, [], "", Path("."), 1, whole_test="Net.login.mmo")]
        self.assertEqual(list_whole_tests(list_run, list_batch), ["Net.login.mmo", "Scenario.playground.desktop.d", "UnitTests.Editor"], "체인의 일부만 돈 Scenario.playground 는 남는다")
        list_batch.append(ScenarioBatch(CHAIN, [(b, changed)], [], Path("."), 1))
        self.assertIn("Scenario.playground", list_whole_tests(list_run, list_batch), "묶음 둘이 체인 전부를 돌았다")
        self.assertEqual(list_batch_scenarios(list_batch), [a, b, f"{GAME}/automation/desktop/d.scenario.xml"], "묶음이 돈 시나리오는 체인 단계로 넘긴다")


if __name__ == "__main__":
    unittest.main()
