"""
Scripts/Test/verify/test_affected_tests.py

바뀐 파일이 닿는 범위 고르기 검사 — 닿는 시나리오, gpu-release 범위, load 범위.

실행: python -X utf8 Scripts/Test/verify/test_affected_tests.py (CTest `Scripts.AffectedScenarios`).
"""

from __future__ import annotations

import inspect
import json
import os
import re
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.app_run import AppExitLabel, StageRun, make_stage_report_path  # noqa: E402
from common.content_layout import GOLDEN_ROOT, LAYOUT  # noqa: E402
from common.cpp_text import DEV_REGISTRATION_KINDS  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import move_tracked_file, read_head_commit  # noqa: E402
from common.key_tables import ReportKey, ReportKind, make_scenario_report, make_test_report  # noqa: E402
from common.project_paths import SCRIPT_TEST_ROOT, get_project_root  # noqa: E402
from assets.asset_guid import ImportedFolder, find_asset_id, make_meta_text  # noqa: E402
from verify import affected_tests  # noqa: E402
from verify.affected_tests import (Reach, extract_tokens, find_asset_reach, find_source_reach, read_file_tokens, resolve_references, resolve_token, select_reached,
                                   select_source_scenarios)  # noqa: E402
from verify.changed_tests import (ChangedFile, ChangedRow, ChangedRun, CtestItem, PASSED_TESTS_FILE, ScenarioBatch, accumulate_passed, list_passed_batch_scenarios,
                                  list_passed_whole_tests, list_session_scenarios, select_carried_passed)  # noqa: E402
from verify.stage_scope import (ContentReach, GpuPlan, apply_changed_passed, decide_scope, list_stage_results, merge_pending, read_changed_passed, read_failed_chain_stages,
                                read_gpu_plan, read_scope_inputs)  # noqa: E402
from verify.stage_scope import CTEST_COST_FILE, LoadPlan, add_seconds, decide_load_plan, find_group, mark_failed, mark_passed, read_ctest_costs  # noqa: E402
from verify.stage_context import list_unfinished_ctest, read_ctest_seconds  # noqa: E402
from verify.verify_record import BackendRun, LoadGroupRecord, PARENT_REPORT_NAME  # noqa: E402


# ------------------------------------------------------------------------------
# affected_tests 회귀 검사 — 참조 닫힘(경로 · GUID · 임포트 원본 · include), 소스가 정의한 이름, 상한과 표본.
# ------------------------------------------------------------------------------
IMPORTED = [ImportedFolder("models", (".glb",), (".mesh",), True)]
SOURCE = IMPORTED[0].make_source_path("game/g", "tree.glb")   # 원본 자리는 배치 규칙으로 짓는다
GUID = "a45146ba951afbe1d718e7011b81f425"
CONTENT = frozenset({"dev/game/automation/g/walk.scenario.xml", "dev/game/automation/g/idle.scenario.xml", "game/g/maps/town.scene.xml", "game/g/materials/stone.material",
                     "engine/shaders/lit.hlsl", "engine/shaders/light.hlsli", "engine/shaders/post/tone.hlsli", SOURCE, "game/g/textures/wall.png"})
TEXT = {
    "dev/game/automation/g/walk.scenario.xml": '<Scenario><!-- game/g/textures/wall.png 는 주석이다 --><Launch variable="gv_firstScene" value="game/g/maps/town.scene.xml"/></Scenario>',
    "dev/game/automation/g/idle.scenario.xml": '<Scenario><Expect watch="Nav.Agents" equals="1"/><ExpectLog id="Nav.Lost"/><Click/></Scenario>',
    "game/g/maps/town.scene.xml": f'<Scene><Mesh material="game/g/materials/stone.material" mesh="game/g/models/tree_leaf.mesh" image="{GUID}"/></Scene>',
    "game/g/materials/stone.material": '<MaterialDef shader="engine/shaders/lit.hlsl"/>',
    "engine/shaders/lit.hlsl": '  #include "light.hlsli"\n',
}
REFERENCES = {path: resolve_references(path, extract_tokens(path, text), CONTENT, {GUID: "game/g/textures/wall.png"}, IMPORTED) for path, text in TEXT.items()}


class ScenarioReachTest(unittest.TestCase):
    def test_imported_product_resolves_to_its_source(self) -> None:
        self.assertEqual(resolve_token("game/g/models/tree_leaf.mesh", CONTENT, IMPORTED), SOURCE)
        self.assertEqual(resolve_token("game/g/models/tree/materials/bark.mesh", CONTENT, IMPORTED), SOURCE)
        self.assertIsNone(resolve_token("game/g/models/treehouse.mesh", CONTENT, IMPORTED))

    def test_output_guid_resolves_to_its_source_without_the_output(self) -> None:
        source_guid = "0123456789abcdef0011223344556677"
        output_guid = "a1b2c3d4e5f60718293a4b5c6d7e8f90"   # 표의 줄 — 이름에서 짐작하지 않는다
        meta_text = make_meta_text(SOURCE, source_guid, outputs=((".mesh", output_guid),))
        map_guid = dict.fromkeys(extract_tokens(SOURCE + ".meta", meta_text).guids, SOURCE)   # 메타의 GUID 는 모두 그 원본을 가리킨다(`read_reference_map`)
        self.assertEqual(map_guid, {source_guid: SOURCE, output_guid: SOURCE})
        scene = "game/g/maps/a.scene.xml"
        self.assertEqual(resolve_references(scene, extract_tokens(scene, f'<Mesh mesh="guid:{output_guid}"/>'), CONTENT, map_guid, IMPORTED), {SOURCE})
        self.assertEqual(extract_tokens(SOURCE + ".meta", "<NotMeta/>").guids, (), "읽지 못한 메타는 GUID 가 없다")

    def test_include_resolves_from_the_shader_root_of_a_domain(self) -> None:
        shader = "game/g/shaders/water.hlsl"
        reference = resolve_references(shader, extract_tokens(shader, '#include "post/tone.hlsli"\n#include "missing.hlsli"\n'), CONTENT, {}, IMPORTED)
        self.assertEqual(reference, {"engine/shaders/post/tone.hlsli"})

    def test_changed_include_model_and_guid_target_reach_the_scenario(self) -> None:
        for changed in ("engine/shaders/light.hlsli", SOURCE, SOURCE + ".meta", "game/g/textures/wall.png"):
            list_reach = find_asset_reach([changed], REFERENCES)
            self.assertEqual([reach.list_scenario for reach in list_reach], [("dev/game/automation/g/walk.scenario.xml",)], changed)

    def test_unused_asset_and_changed_scenario_reach_nothing(self) -> None:
        self.assertEqual(find_asset_reach(["game/g/textures/other.png", "dev/game/automation/g/walk.scenario.xml"], REFERENCES), [])

    def test_source_of_used_names_reaches_the_scenario(self) -> None:
        map_scenario = {path: extract_tokens(path, text).uses for path, text in TEXT.items() if path.endswith(".scenario.xml")}
        for source in ('SW_AUTOMATION_WATCH( navAgents, "Nav.Agents", "x", &read );', 'SW_AUTOMATION_QUERY_WATCH( navAgents, "Nav.Agents", "x", &read, false, false );',
                       'SW_AUTOMATION_STEP( click, "Click", &run, nullptr, {} );', 'SW_LOG_ERROR_ID( "Nav.Lost", "x" );',
                       'FUNCTION( Watch = "Nav.Agents", Tooltip = "x" )\nuint32 getAgentCount() const;'):
            self.assertEqual([reach.list_scenario for reach in find_source_reach({"Source/a.cpp": source}, map_scenario)], [("dev/game/automation/g/idle.scenario.xml",)], source)
        self.assertEqual(find_source_reach({"Source/a.cpp": 'SW_LOG_ERROR_ID( "Nav.Other", "x" );'}, map_scenario), [])

    def test_source_of_command_line_names_reaches_the_scenario(self) -> None:
        """개발 명령 · 반사 개발 명령 · Exec 메서드 · HUD 섹션은 시나리오 명령 줄의 낱말로(다른 프로세스로 넘기는 줄의 뒤 낱말도), 허용한 로그 id 는 `<AllowLog>` 로 닿는다."""
        scenario = "dev/game/automation/g/shop.scenario.xml"
        text = ('<Scenario><DevCommand line="exec Shop pickRow 2"/><DevCommand line="netplay.command clients hud.print economy"/><DevCommand line="shop.restock all"/>'
                '<DevCommand line="shop.audit"/><AllowLog id="Shop.Empty"/><!-- <DevCommand line="shop.close"/> --></Scenario>')
        map_scenario = {scenario: extract_tokens(scenario, text).uses}
        for source in ('SW_DEV_COMMAND( restock, "shop.restock", "shop.restock <what>", "Refills (all; none)", &run );', 'FUNCTION( DevCommand = "shop.audit", Tooltip = "x" )\nvoid audit();',
                       '[[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool pickRow( int32 row );', 'FUNCTION( Exec, Tooltip = "Exec (row)" )\nexpected<void> pickRow( int32 row );',
                       'SW_DEBUG_HUD_SECTION( economy, "economy", "Economy", 1, 0, &write );', 'SW_LOG_WARN_ID( "Shop.Empty", "x" );'):
            self.assertEqual([reach.list_scenario for reach in find_source_reach({"Source/a.cpp": source}, map_scenario)], [(scenario,)], source)
        for source in ('SW_DEV_COMMAND( close, "shop.close", "shop.close", "x", &run );', 'FUNCTION( Tooltip = "Exec" ) bool pickRow( int32 row );',
                       'FUNCTION( Category = "Demo", Exec ) bool pick( int32 row );'):
            self.assertEqual(find_source_reach({"Source/a.cpp": source}, map_scenario), [], source)
        self.assertEqual(set(affected_tests.REGISTRATION_USES), set(DEV_REGISTRATION_KINDS), "등록 종류를 더하면 시나리오가 그 이름을 쓰는 꼴도 정한다")

    def test_changed_header_with_watch_reaches_the_scenario(self) -> None:
        """반사 감시 값은 헤더에 있다 — 바뀐 헤더도 소스로 읽는다(.cpp 만 읽으면 그 시나리오를 고르지 않았다)."""
        map_scenario = {path: extract_tokens(path, text).uses for path, text in TEXT.items() if path.endswith(".scenario.xml")}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            header = root / "Source" / "Game" / "Probe.h"
            header.parent.mkdir(parents=True)
            header.write_text('FUNCTION( Watch = "Nav.Agents", Tooltip = "x" )\nuint32 getAgentCount() const;\n', encoding="utf-8")
            with mock.patch.object(affected_tests, "read_reference_map", return_value=(map_scenario, {})):
                list_reach = affected_tests.read_reach(root, ["Source/Game/Probe.h"], [])
        self.assertEqual([(reach.path, reach.list_scenario) for reach in list_reach], [("Source/Game/Probe.h", ("dev/game/automation/g/idle.scenario.xml",))])

    def test_changed_body_reaches_the_names_its_type_declares(self) -> None:
        """반사 감시 값은 헤더의 메타데이터 한 줄이고 몸통은 .cpp 에 있다 — .cpp 만 바뀌어도 같은 형식의 헤더가 선언한 이름을 쓰는 시나리오를 고른다.
        상거래 줄 · 직업 줄 글을 현지화 메시지로 바꾼 두 커밋(5f2c2860d54 · 946979fd6ff)이 .cpp 만 바꿔 두 시나리오가 돌지 않았고, 풀지 않은 메시지를 내는 감시 값이 push 됐다."""
        commerce, career = "game/hub/dev/automation/gameplay/commerce_terminals.scenario.xml", "game/hub/dev/automation/harvest_valley/harvest_valley_career.scenario.xml"
        map_scenario = {commerce: extract_tokens(commerce, '<Scenario><Expect watch="Commerce.PanelLabel" target="CommerceDemo" key="1" is="Savings 0   Debt 0"/></Scenario>').uses,
                        career: extract_tokens(career, '<Scenario><Expect watch="Career.Summary" is="YoungAdult G1  NO JOB"/></Scenario>').uses}
        commerce_body, career_body = "Source/Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.cpp", "Source/Game/Framework/Runtime/Gameplay/Progression/Growth/LifeCareerComponent.cpp"
        other_body = "Source/Game/Samples/Hub/FeatureDemo/CommerceDemoRows.cpp"
        map_text = {commerce_body: "string CommerceDemoComponent::describePanelRow( int32 row ) const { return _listCounterRow[ row ]._label; }\n",
                    other_body: "void CommerceDemoComponent::rebuildRows() {}\n",
                    commerce_body[:-4] + ".h": 'FUNCTION( Watch = "Commerce.PanelLabel", Tooltip = "Text of the panel row index" )\nstring describePanelRow( int32 row ) const;\n',
                    career_body: "string LifeCareerComponent::describeSummary() const { return makeSummary(); }\n",
                    career_body[:-4] + ".h": 'FUNCTION( Watch = "Career.Summary", Tooltip = "Stage, generation and job as one HUD line" )\nstring describeSummary() const;\n'}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path, text in map_text.items():
                write_fixture_file(root / path, text)
            with mock.patch.object(affected_tests, "read_reference_map", return_value=(map_scenario, {})):
                list_reach = affected_tests.read_reach(root, [career_body, commerce_body], [])
                list_other = affected_tests.read_reach(root, [other_body], [])
        self.assertEqual([(reach.path, reach.list_scenario) for reach in list_reach], [(career_body, (career,)), (commerce_body, (commerce,))])
        self.assertEqual(sorted(select_reached(list_reach, set(), per_file=3, total=8)[0]), [commerce, career])
        self.assertEqual(list_other, [], "이름이 다른 .cpp 는 그 헤더의 형식 파일이 아니다 — 포함 관계로 넓히지 않는다")

    def test_gpu_release_runs_every_scenario_of_a_narrow_type(self) -> None:
        """changed 의 파일 표본(3)은 형식의 시나리오 여덟 가운데 `commerce_terminals` 를 뽑지 않았다 — gpu-release 는 좁게 닿는 형식의 시나리오를 모두, 넓게 닿는 파일은 표본만 고른다."""
        narrow = Reach("Source/Game/CommerceDemoComponent.cpp", tuple(f"commerce{index}.scenario.xml" for index in range(8)))
        wide = Reach("Source/Dev/AutomationRunnerSteps.cpp", tuple(f"s{index:02}.scenario.xml" for index in range(41)))
        self.assertLess(len(select_reached([narrow], set(), per_file=3, total=8)[0]), len(narrow.list_scenario))
        self.assertEqual(select_source_scenarios([narrow, wide], wide=40, sample=3), {*narrow.list_scenario, "s00.scenario.xml", "s13.scenario.xml", "s27.scenario.xml"})
        self.assertEqual(select_source_scenarios([wide], wide=41, sample=3), set(wide.list_scenario))

    def test_wide_file_is_sampled_and_the_narrow_file_goes_first(self) -> None:
        wide = Reach("engine/shaders/common/common.hlsli", tuple(f"s{index}.scenario.xml" for index in range(10)))
        narrow = Reach("game/g/a.material", ("z.scenario.xml",))
        chosen, list_line = select_reached([wide, narrow], {"s0.scenario.xml"}, per_file=3, total=3)
        self.assertEqual(len(chosen), 3)
        self.assertIn("z.scenario.xml", chosen)
        self.assertNotIn("s0.scenario.xml", chosen)   # 이미 고른 것은 다시 세지 않는다
        self.assertEqual(len(list_line), 2)           # 파일 표본 · 모두 합친 상한
        self.assertEqual(chosen, select_reached([wide, narrow], {"s0.scenario.xml"}, per_file=3, total=3)[0])

    def test_unchanged_files_are_not_opened_again(self) -> None:
        """낱말 캐시: 고친 시각 · 크기가 같은 파일은 다시 열지 않고, 고친 파일만 다시 뽑는다. 캐시 없이 뽑은 것과 같은 낱말이다."""
        with tempfile.TemporaryDirectory() as folder:
            root, cache = Path(folder), Path(folder) / "cache" / "tokens.json"
            map_disk = {asset_id: root / affected_tests.make_source_disk_path(asset_id) for asset_id in TEXT}
            for asset_id, path in map_disk.items():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(TEXT[asset_id], encoding="utf-8")
            old = time.time() - 60   # 방금 고친 파일은 캐시에 두지 않는다(같은 시각 칸 안의 고침을 가리지 못한다)
            for path in map_disk.values():
                os.utime(path, (old, old))
            want = {asset_id: extract_tokens(asset_id, text) for asset_id, text in TEXT.items()}
            self.assertEqual(read_file_tokens(root, list(TEXT), cache), want)
            self.assertEqual(read_file_tokens(root, list(TEXT), None), want, "캐시 없이도 같다")
            changed = next(asset_id for asset_id in TEXT if asset_id.endswith(".material"))
            map_disk[changed].write_text('<MaterialDef shader="engine/shaders/other.hlsl"/>', encoding="utf-8")
            os.utime(map_disk[changed], (old + 1, old + 1))
            with mock.patch.object(affected_tests, "extract_tokens", wraps=extract_tokens) as extract:
                got = read_file_tokens(root, list(TEXT), cache)
            self.assertEqual([call.args[0] for call in extract.call_args_list], [changed], "고친 파일만 다시 연다")
            self.assertEqual(got[changed].paths, ("engine/shaders/other.hlsl",))
            self.assertEqual({asset_id: tokens for asset_id, tokens in got.items() if asset_id != changed}, {asset_id: tokens for asset_id, tokens in want.items() if asset_id != changed})


    def test_token_code_change_uses_a_new_cache(self) -> None:
        """낱말을 뽑는 코드가 바뀌면 에셋 파일이 그대로여도 새 캐시 파일을 쓴다. 메타를 읽는 코드가 GUID 를 못 읽던 때의 빈 낱말이 남지 않게."""
        set_code = {path.resolve() for path in affected_tests.TOKEN_CODE_FILES}
        for function in (extract_tokens, affected_tests.parse_meta):
            self.assertIn(Path(inspect.getfile(function)).resolve(), set_code, function.__name__)
        with tempfile.TemporaryDirectory() as folder:
            code = Path(folder) / "asset_guid.py"
            code.write_text("a", encoding="utf-8")
            with mock.patch.object(affected_tests, "TOKEN_CODE_FILES", (code,)), mock.patch.object(affected_tests, "get_main_working_tree", return_value=Path(folder)):
                before = affected_tests.find_token_cache(Path(folder))
                self.assertEqual(affected_tests.find_token_cache(Path(folder)), before)
                code.write_text("b", encoding="utf-8")
                self.assertNotEqual(affected_tests.find_token_cache(Path(folder)), before)


# ------------------------------------------------------------------------------
# gpu-release 범위 판정(`stage_scope.py`)과 changed 가 통과시킨 항목 · 시나리오의 기록(`changed_tests.accumulate_passed`).
# ------------------------------------------------------------------------------
SHA = "a" * 40
GAME = "game"
GPU_CONTENT = LAYOUT.make_content_path(GAME)   # 배포 콘텐츠의 디스크 자리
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
GOLDEN_SCENARIOS = {f"{GOLDEN_ROOT}/{GAME}/automation/game.hub.b.shot.dx12.ppm": f"{GPU_CONTENT}/automation/b.scenario.xml"}
FIND_SCENARIO = GOLDEN_SCENARIOS.__getitem__
# Content 기준 참조 표: a 시나리오 → 숲 씬 → 나무 머티리얼, 편집기 씬 → 바위 머티리얼(편집기 체인이 명령줄로 연다)
GPU_REFERENCES = {
    f"{GAME}/automation/a.scenario.xml": {f"{GAME}/maps/forest.scene.xml"},
    f"{GAME}/maps/forest.scene.xml": {f"{GAME}/materials/tree.material"},
    f"{GAME}/maps/world/editor_test.scene.xml": {f"{GAME}/materials/rock.material"},
}


A, B = f"{GAME}/automation/a.scenario.xml", f"{GAME}/automation/b.scenario.xml"
D, N = f"{GAME}/automation/desktop/d.scenario.xml", f"{GAME}/automation/net_pair/n.scenario.xml"


CHAIN3 = CtestItem("Scenario.hub", ("App", f"-scenario={A},{B},{D}"), "", labels=("hostgpu",))   # 단계 셋 — 진 단계 · 통과한 단계 · 그 뒤 바뀐 단계를 가른다
# 스크립트 자체 테스트 항목 둘과 `cmake -P` 스크립트를 인자로 받는 항목 — 명령줄은 빌드한 폴더의 절대 경로다(Test/Integration/CMakeLists.txt)
SELF_TEST, OTHER_SELF_TEST, LAYOUT_SCRIPT = f"{SCRIPT_TEST_ROOT}verify/test_preflight.py", f"{SCRIPT_TEST_ROOT}lint/test_rules.py", "Test/Integration/Build/RunBuildFolders.cmake"
SELF_ITEMS = [CtestItem("Scripts.Preflight", ("python", "-X", "utf8", f"D:/Main/{SELF_TEST}"), "", labels=("nogpu",)),
              CtestItem("Scripts.Rules", ("python", "-X", "utf8", f"D:\\Main\\{OTHER_SELF_TEST}".replace("/", "\\")), "", labels=("nogpu",)),
              CtestItem("Build.RetiredLayout", ("cmake", "-P", f"D:/Main/{LAYOUT_SCRIPT}"), "", labels=("nogpu",))]


def _scope(*changed: str, passed: tuple[str, ...] = ()) -> tuple[list[str], list[str], str]:
    return decide_scope(list(changed), FIND_SCENARIO, GPU_REFERENCES, ITEMS, NET_TESTS, passed)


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
        list_run, list_skip, _ = _scope(f"{GPU_CONTENT}/materials/tree.material")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.hub"], "단위 · 임포트는 늘, 시나리오 항목은 닿은 것만, 부하는 빼고")
        self.assertEqual(list_skip, [B], "체인은 닿은 단계(a)만 돌고 닿지 않은 단계는 뺀다")
        list_run, list_skip, _ = _scope(f"{GPU_CONTENT}/materials/rock.material")
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.editor"], []), "명령줄로 여는 씬에 닿으면 그 항목의 단계 전부")
        list_run, list_skip, _ = _scope(f"{GOLDEN_ROOT}/{GAME}/automation/game.hub.b.shot.dx12.ppm", f"{GPU_CONTENT}/automation/sequence/s.2.scenario.xml",
                                       f"{GPU_CONTENT}/automation/net_pair/n.scenario.xml")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.hub", "Scenario.hub.sequence.s", "Net.login.mmo"], "골든 · 쌍 · 여러 프로세스 시나리오")
        self.assertEqual(list_skip, [A], "쌍 · 여러 프로세스 항목은 단계를 나누지 않는다")
        list_run, _, _ = _scope("Scripts/verify/stage_scope.py", "Source/Engine/Render/Tests/TestRenderer.cpp")
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets"], "스크립트 · 테스트 코드만 바뀌면 시나리오 항목은 돌지 않는다")

    def test_source_reached_scenarios_run_like_asset_reached_ones(self) -> None:
        """바뀐 소스가 정의한 이름을 쓰는 시나리오(`read_scope_inputs` 의 셋째 값)는 에셋으로 닿은 시나리오와 같이 그 단계만 돈다. changed 가 통과시킨 것은 뺀다."""
        list_run, list_skip, reason = decide_scope(["Source/Game/CommerceDemoComponent.cpp"], FIND_SCENARIO, GPU_REFERENCES, ITEMS, NET_TESTS, set_source_scenario={B})
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.hub"], [A]))
        self.assertIn("시나리오 1 개에 닿는다", reason)
        self.assertEqual(decide_scope(["Source/Game/CommerceDemoComponent.cpp"], FIND_SCENARIO, GPU_REFERENCES, ITEMS, NET_TESTS, (B,), set_source_scenario={B})[0], ["UnitTests.0", "Import.Assets"])

    def test_scope_inputs_reach_the_scenarios_of_a_changed_body(self) -> None:
        """gpu-release 의 범위 입력이 몸통(.cpp)만 바뀐 형식의 감시 값을 쓰는 시나리오를 싣는다 — changed 의 표본에 들지 않은 시나리오가 여기서 돈다."""
        scenario = f"{GPU_CONTENT}/automation/gameplay/commerce_terminals.scenario.xml"
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            for config in ("Scripts/verify/Verify.json", "Config/Dev/AssetIdentity.json"):
                write_fixture_file(root / config, (Path(__file__).resolve().parents[3] / config).read_text(encoding="utf-8"))
            write_fixture_file(root / scenario, '<Scenario><Expect watch="Commerce.PanelLabel" is="Savings 0   Debt 0"/></Scenario>\n')
            write_fixture_file(root / "Source/Game/CommerceDemoComponent.h", 'FUNCTION( Watch = "Commerce.PanelLabel", Tooltip = "x" )\nstring describePanelRow( int32 row ) const;\n')
            write_fixture_file(root / "Source/Game/CommerceDemoComponent.cpp", "string CommerceDemoComponent::describePanelRow( int32 row ) const { return {}; }\n")
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "-m", "a")
            base = read_head_commit(root)
            write_fixture_file(root / "Source/Game/CommerceDemoComponent.cpp", "string CommerceDemoComponent::describePanelRow( int32 row ) const { return makeMessage(); }\n")
            run_fixture_git(root, "commit", "-q", "-a", "-m", "b")
            list_changed, _, set_source_scenario = read_scope_inputs(root, "HEAD", base)
        self.assertEqual((list_changed, set_source_scenario), (["Source/Game/CommerceDemoComponent.cpp"], {find_asset_id(scenario)}))

    def test_chain_split_into_two_items_runs_both_parts(self) -> None:
        """체인을 두 몫(모든 백엔드 · 하나씩)의 항목으로 가르면 두 항목이 같은 목록을 든다. 닿은 시나리오가 어느 몫인지는 App 이 정하므로 둘 다 돌고 뺄 단계도 같다."""
        one_part = CtestItem("Scenario.hub.onebackend", (*CHAIN.command, "-scenario-backend-split=one-backend", "-scenario-backend-slots=2"), "", labels=("hostgpu",))
        list_run, list_skip, _ = decide_scope([f"{GPU_CONTENT}/materials/tree.material"], FIND_SCENARIO, GPU_REFERENCES, [*ITEMS, one_part], NET_TESTS, ())
        self.assertEqual(list_run, ["UnitTests.0", "Import.Assets", "Scenario.hub", "Scenario.hub.onebackend"])
        self.assertEqual(sorted(set(list_skip)), [B])
        self.assertEqual(apply_changed_passed(list_run, [], "r", list_skip).list_skip_scenario, (B,), "두 항목이 낸 같은 단계는 한 번만 적는다")

    def test_changed_passed_scenarios_are_not_run_twice(self) -> None:
        """같은 sha 에서 changed 가 모든 백엔드로 통과시킨 시나리오는 돌 단계에서 빠진다 — 닿은 단계가 모두 그것이면 항목도 돌지 않는다."""
        list_run, list_skip, _ = _scope(f"{GPU_CONTENT}/materials/tree.material", passed=(A,))
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets"], []))
        list_run, list_skip, _ = _scope(f"{GOLDEN_ROOT}/{GAME}/automation/game.hub.b.shot.dx12.ppm", f"{GPU_CONTENT}/materials/tree.material", passed=(A,))
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets", "Scenario.hub"], [A]), "닿음 상한을 넘어 changed 가 돌지 않은 단계만 남는다")

    def test_unreached_asset_is_noted_not_run_in_full(self) -> None:
        list_run, list_skip, reason = _scope(f"{GPU_CONTENT}/ui/theme.json")
        self.assertEqual((list_run, list_skip), (["UnitTests.0", "Import.Assets"], []), "코드가 이름으로 고르는 에셋이어도 전체로 바꾸지 않는다")
        self.assertIn("theme.json - 필요하면 --full", reason)

    def test_resume_runs_pending_and_reached_only(self) -> None:
        """앞 실행이 진 항목을 잇는 범위: 단위 · 임포트는 진 것만, 진 체인은 뺄 단계 없이 통째로, 없어진 이름은 뺀다."""
        list_run, list_skip, _ = decide_scope([f"{GPU_CONTENT}/materials/rock.material"], FIND_SCENARIO, GPU_REFERENCES, ITEMS, NET_TESTS, include_plain=False)
        self.assertEqual(list_run, ["Scenario.editor"], "단위 · 임포트는 늘 돌지 않는다")
        list_run, list_skip, list_gone = merge_pending(["Scenario.hub"], [B], ["Import.Assets", "Scenario.hub", "Gone.x"], ITEMS, NET_TESTS)
        self.assertEqual((list_run, list_skip, list_gone), (["Scenario.hub", "Import.Assets"], [], ["Gone.x"]), "진 체인의 단계 b 도 돈다")
        self.assertEqual(merge_pending(["Scenario.hub"], [], ["Scenario.hub"], ITEMS, NET_TESTS, {B})[1], [B], "이 커밋의 changed 가 통과시킨 단계는 진 체인에서도 뺀다")

    def test_self_test_only_change_runs_only_its_items(self) -> None:
        """이 단계의 바뀐 입력이 스크립트 자체 테스트뿐이면 시나리오 없는 항목은 그 파일을 띄우는 항목만 돈다. 다른 입력 · 지운 파일이 섞이면 전처럼 모두 돈다."""
        bake = CtestItem("Bake.Portraits.Vulkan", ("App", "--render-portraits=common/prefabs/gun.prefab.xml"), "", labels=("hostgpu",))   # 시나리오를 모르는 시나리오 항목 — 범위로는 늘 돈다
        items, list_plain = [*ITEMS, *SELF_ITEMS, bake], ["UnitTests.0", "Import.Assets", "Scripts.Preflight", "Scripts.Rules", "Build.RetiredLayout", "Bake.Portraits.Vulkan"]

        def scope(list_changed: list[str], list_input: list[str] | None, **options: bool) -> list[str]:
            return decide_scope(list_changed, FIND_SCENARIO, GPU_REFERENCES, items, NET_TESTS, list_input=list_input, **options)[0]

        self.assertEqual(scope([SELF_TEST], [SELF_TEST]), ["Scripts.Preflight"], "시나리오를 모르는 굽기 항목도 자체 테스트에는 닿지 않는다")
        self.assertEqual(scope([SELF_TEST, OTHER_SELF_TEST], [SELF_TEST, OTHER_SELF_TEST]), ["Scripts.Preflight", "Scripts.Rules"], "역슬래시로 적힌 명령줄도 같은 파일이다")
        self.assertEqual(scope([SELF_TEST, "Scripts/verify/load_budget.py"], [SELF_TEST]), ["Scripts.Preflight"], "이 단계가 실행하지 않는 검증 스크립트는 입력이 아니다")
        self.assertIn("바뀐 입력 1 개가 모두 자체 테스트라", decide_scope([SELF_TEST], FIND_SCENARIO, GPU_REFERENCES, items, NET_TESTS, list_input=[SELF_TEST])[2])
        self.assertEqual(scope([SELF_TEST, "Source/a.cpp"], [SELF_TEST, "Source/a.cpp"]), list_plain, "소스가 함께 바뀌면 모두 돈다")
        self.assertEqual(scope([SELF_TEST], [SELF_TEST, "Source/Removed.cpp"]), list_plain, "지운 소스는 더하거나 바뀐 목록에 없어도 입력이다")
        self.assertEqual(scope([SELF_TEST], [SELF_TEST, f"{SCRIPT_TEST_ROOT}verify/test_removed.py"]), list_plain, "지운 자체 테스트는 띄우는 항목이 없어 좁히지 않는다")
        self.assertEqual(scope([f"{SCRIPT_TEST_ROOT}verify/shared_fixture.py"], [f"{SCRIPT_TEST_ROOT}verify/shared_fixture.py"]), list_plain, "어느 항목도 띄우지 않는 도우미는 누가 쓰는지 모른다")
        self.assertEqual(scope([LAYOUT_SCRIPT], [LAYOUT_SCRIPT]), list_plain, "자체 테스트 폴더 밖의 파일은 항목이 인자로 받아도 좁히지 않는다")
        for list_input in ([], None):
            self.assertEqual(scope([SELF_TEST], list_input), list_plain, "바뀐 입력을 모르거나 없으면 좁히지 않는다")
        self.assertEqual(scope([SELF_TEST, "Source/a.cpp"], None, include_plain=False), ["Scripts.Preflight", "Bake.Portraits.Vulkan"], "진 항목을 잇는 실행도 그 뒤 바뀐 자체 테스트는 돈다")

    def test_self_tests_do_not_import_each_other(self) -> None:
        """자체 테스트만 바뀐 실행이 그 파일의 항목만 돌아도 되는 전제 — 자체 테스트 파일을 다른 테스트가 import 하지 않는다(함께 쓰는 코드는 `Scripts/common` 에 둔다)."""
        root = get_project_root()
        list_found = [path.relative_to(root).as_posix() for path in sorted((root / SCRIPT_TEST_ROOT).rglob("*.py"))
                      if re.search(r"^\s*(?:from|import)\s.*\btest_\w+", path.read_text(encoding="utf-8"), re.MULTILINE)]
        self.assertEqual(list_found, [])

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
        list_input = mock.Mock(return_value=[f"{GPU_CONTENT}/automation/a.scenario.xml"])
        with mock.patch.multiple("verify.stage_scope", get_main_working_tree=mock.Mock(return_value=Path(".")), get_build_dir=mock.Mock(return_value=Path(".")),
                                 read_changed_passed=mock.Mock(return_value=([], [])), read_scope_inputs=mock.Mock(return_value=([f"{GPU_CONTENT}/automation/a.scenario.xml"], GPU_REFERENCES, set())),
                                 _read_ctest_items=mock.Mock(return_value=[UNIT, CHAIN3]), read_passed_stages=read_record, list_stage_input_changes=list_input), \
                mock.patch("network_sessions.process_session.read_items", return_value=[]):
            plan = read_gpu_plan(Path("."), "P", SHA, failed_sha, ["Scenario.hub"])
            self.assertEqual((plan.list_run, plan.list_skip_scenario), (("Scenario.hub",), (D,)), "a 는 그 뒤 바뀌어 돌고, 진 b 도 돌고, d 만 뺀다")
            self.assertIn("앞 실행의 진 항목 1 개 더함(Scenario.hub 2/3 단계)", plan.reason)
            self.assertEqual(read_gpu_plan(Path("."), "P", SHA, "e" * 40, ["Scenario.hub"]).list_skip_scenario, (), "다른 커밋의 통과 기록으로는 빼지 않는다")
            read_record.reset_mock()
            list_input.assert_not_called()   # 진 항목을 잇는 실행은 시나리오 없는 항목을 어차피 좁혀 돈다
            self.assertEqual(read_gpu_plan(Path("."), "P", SHA, failed_sha).list_skip_scenario, (B, D), "진 항목 없이 도는 범위는 닿은 단계만 돈다")
            read_record.assert_not_called()
            list_input.assert_called_once_with(Path("."), "gpu-release", failed_sha, SHA)   # 바뀐 입력은 단계 건너뛰기와 같은 판정으로 읽는다(지운 파일 포함)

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
        list_run = decide_scope(["Scripts/verify/stage_scope.py"], FIND_SCENARIO, GPU_REFERENCES, [unknown], {})[0]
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


# ------------------------------------------------------------------------------
# load 단계가 돌 부하 항목 고르기(`stage_scope.py`) — 첫 측정 몫에 드는 시나리오만 돌고 나머지는 미룬다. 차례 · 규모 묶음 · 걸린 초 어림, 진 것과 미룬 것의 기록.
# ------------------------------------------------------------------------------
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
