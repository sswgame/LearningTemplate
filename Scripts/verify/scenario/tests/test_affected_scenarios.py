"""
affected_scenarios 회귀 검사 — 참조 닫힘(경로 · GUID · 임포트 원본 · include), 소스가 정의한 이름, 상한과 표본.

실행: python -X utf8 Scripts/verify/scenario/tests/test_affected_scenarios.py (CTest `Scripts.AffectedScenarios`). 저장소를 읽지 않는다.
"""

from __future__ import annotations

import inspect
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from verify.scenario import affected_scenarios  # noqa: E402
from verify.scenario.affected_scenarios import Reach, extract_tokens, find_asset_reach, find_source_reach, read_file_tokens, resolve_references, resolve_token, select_reached  # noqa: E402
from assets.asset_guid import ImportedFolder, make_meta_text  # noqa: E402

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

    def test_changed_header_with_watch_reaches_the_scenario(self) -> None:
        """반사 감시 값은 헤더에 있다 — 바뀐 헤더도 소스로 읽는다(.cpp 만 읽으면 그 시나리오를 고르지 않았다)."""
        map_scenario = {path: extract_tokens(path, text).uses for path, text in TEXT.items() if path.endswith(".scenario.xml")}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            header = root / "Source" / "Game" / "Probe.h"
            header.parent.mkdir(parents=True)
            header.write_text('FUNCTION( Watch = "Nav.Agents", Tooltip = "x" )\nuint32 getAgentCount() const;\n', encoding="utf-8")
            with mock.patch.object(affected_scenarios, "read_reference_map", return_value=(map_scenario, {})):
                list_reach = affected_scenarios.read_reach(root, ["Source/Game/Probe.h"], [])
        self.assertEqual([(reach.path, reach.list_scenario) for reach in list_reach], [("Source/Game/Probe.h", ("dev/game/automation/g/idle.scenario.xml",))])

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
            map_disk = {asset_id: root / affected_scenarios.make_source_disk_path(asset_id) for asset_id in TEXT}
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
            with mock.patch.object(affected_scenarios, "extract_tokens", wraps=extract_tokens) as extract:
                got = read_file_tokens(root, list(TEXT), cache)
            self.assertEqual([call.args[0] for call in extract.call_args_list], [changed], "고친 파일만 다시 연다")
            self.assertEqual(got[changed].paths, ("engine/shaders/other.hlsl",))
            self.assertEqual({asset_id: tokens for asset_id, tokens in got.items() if asset_id != changed}, {asset_id: tokens for asset_id, tokens in want.items() if asset_id != changed})


    def test_token_code_change_uses_a_new_cache(self) -> None:
        """낱말을 뽑는 코드가 바뀌면 에셋 파일이 그대로여도 새 캐시 파일을 쓴다. 메타를 읽는 코드가 GUID 를 못 읽던 때의 빈 낱말이 남지 않게."""
        set_code = {path.resolve() for path in affected_scenarios.TOKEN_CODE_FILES}
        for function in (extract_tokens, affected_scenarios.parse_meta):
            self.assertIn(Path(inspect.getfile(function)).resolve(), set_code, function.__name__)
        with tempfile.TemporaryDirectory() as folder:
            code = Path(folder) / "asset_guid.py"
            code.write_text("a", encoding="utf-8")
            with mock.patch.object(affected_scenarios, "TOKEN_CODE_FILES", (code,)), mock.patch.object(affected_scenarios, "get_main_working_tree", return_value=Path(folder)):
                before = affected_scenarios.find_token_cache(Path(folder))
                self.assertEqual(affected_scenarios.find_token_cache(Path(folder)), before)
                code.write_text("b", encoding="utf-8")
                self.assertNotEqual(affected_scenarios.find_token_cache(Path(folder)), before)


if __name__ == "__main__":
    unittest.main()
