"""
gpu-release 범위 판정(`gpu_scope.py`)과 changed 가 통과시킨 항목 · 시나리오의 기록(`changed_tests.accumulate_passed`).

실행: python -X utf8 Test/Scripts/verify/test_gpu_scope.py (CTest `Scripts.GpuScope`). ctest 를 띄우지 않고, git 은 옮긴 골든 테스트의 임시 저장소에만 쓴다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.content_layout import GOLDEN_ROOT, LAYOUT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import move_tracked_file, read_head_commit  # noqa: E402
from verify.changed_tests import (PASSED_TESTS_FILE, ChangedFile, ChangedRow, ChangedRun, CtestItem, ScenarioBatch, accumulate_passed,  # noqa: E402
                                  list_passed_batch_scenarios, list_passed_whole_tests, list_session_scenarios, select_carried_passed)
from verify.gpu_scope import GpuPlan, apply_changed_passed, decide_scope, merge_pending, read_changed_passed, read_scope_inputs  # noqa: E402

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


def _scope(*changed: str, passed: tuple[str, ...] = ()) -> tuple[list[str], list[str], str]:
    return decide_scope(list(changed), FIND_SCENARIO, REFERENCES, ITEMS, NET_TESTS, passed)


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
        list_run, _, _ = _scope("Scripts/verify/gpu_scope.py", "Source/Engine/Render/Tests/TestRenderer.cpp")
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
        list_run = decide_scope(["Scripts/verify/gpu_scope.py"], FIND_SCENARIO, REFERENCES, [unknown], {})[0]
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
