"""
Scripts/Test/assets/test_asset_references.py

에셋 정체성 · 참조 · 옮기기 · 임포트(`asset_guid.py` · `asset_reference_scan.py` · `move_asset.py` · `import_assets.py`) 검사 — C++ 과 같은 판정 사례, 옮길 때의 참조 고치기, 임포트가 덮는 손 에셋, 산출물 표의 어긋남.

실행: python -X utf8 Scripts/Test/assets/test_asset_references.py (CTest `Scripts.AssetReferences`).
"""

from __future__ import annotations

import json
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.command_output import Problem  # noqa: E402
from common.content_layout import GOLDEN_ROOT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import run_git  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from assets.asset_guid import (RULES_PATH, evaluate_identities, find_staged_asset_guid_problems, load_rules, make_extracted_source_guid, make_meta_text,
                               make_redirect_table_id, parse_meta, read_source_bytes)  # noqa: E402
from assets.asset_reference_scan import (GENERATED_PATH, AssetSet, FieldConfig, extract_references, find_field_table, find_undeclared_path_values, find_unmatched_patterns, is_referrer, load_config,
                                         rewrite_config_patterns)  # noqa: E402
from assets.import_assets import find_mismatches, import_with_question, make_meta_without_rows, read_overwrite_targets, restore_sources  # noqa: E402
from assets.move_asset import (ScenarioRename, apply_file_moves, find_files_leaving_lfs, find_gltf_problems, find_leftover, get_scenario_rename,
                               is_rewrite_only_code_file, list_companion_pairs, list_golden_folder_moves, list_scenario_golden_renames, make_plan,
                               make_scenario_name_rewrite, rewrite_code_literals, rewrite_gltf_sources, rewrite_golden_meta_scenario, rewrite_tracked_files, to_asset_id)  # noqa: E402


# ------------------------------------------------------------------------------
# 에셋 정체성 공통 사례(`Test/Unit/Engine/Data/Asset/AssetIdentityCases.json`) — 파이썬 판정(`asset_guid.evaluate_identities`)이 C++ `AssetIdentityScan::create` 와 같은 사례 파일에서
# 같은 결함 · GUID 표를 내는지 본다(C++ 쪽은 `AssetIdentityProjectRulesTest.SharedCasesMatchThePythonTool`). 규칙은 프로젝트 정책 `Config/Dev/AssetIdentity.json` 이다.
# ------------------------------------------------------------------------------
IDENTITY_CASES_PATH = Path("Test/Unit/Engine/Data/Asset/AssetIdentityCases.json")


class FieldTableTest(unittest.TestCase):
    def test_table_of_older_key_shape_counts_as_missing(self) -> None:
        """생성기의 키를 바꾼 뒤 첫 빌드 전의 린트는 옛 표에서 멈추지 않고, 표가 없을 때처럼 참조 검사를 건너뛴다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            with mock.patch("assets.asset_reference_scan.get_main_working_tree", return_value=root / "main"):
                self.assertIsNone(find_field_table(root))
                write_fixture_file(root / GENERATED_PATH, '{"owners": [{"owner": "", "properties": ["_path"]}]}')
                self.assertIsNone(find_field_table(root))
                shared = write_fixture_file(root / "main" / GENERATED_PATH, '{"listOwner": []}')
                self.assertEqual(find_field_table(root), shared, "워크트리는 메인 작업 폴더의 것을 읽는다")
                own = write_fixture_file(root / GENERATED_PATH, '{"listOwner": [{"owner": "", "listProperty": ["_path"]}]}')
                self.assertEqual(find_field_table(root), own)


class AssetIdentityCasesTest(unittest.TestCase):
    def test_every_case_gives_the_expected_issues_and_identities(self) -> None:
        root = get_project_root()
        rules = load_rules(root)
        document = json.loads((root / IDENTITY_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(case=case["_name"]):
                map_text = {entry["_assetID"]: entry["_text"] for entry in case["_listFile"]}
                list_issue, map_guid = evaluate_identities(map_text, rules)
                actual = sorted((issue.category, issue.asset_id, issue.other) for issue in list_issue)
                expected = sorted((entry["_type"], entry["_assetID"], entry["_otherAssetID"]) for entry in case["_listIssue"])
                self.assertEqual(actual, expected)
                self.assertEqual({guid: path.lower() for guid, path in map_guid.items()}, {guid: path.lower() for guid, path in case["_mapGUID"].items()})

    def test_redirect_table_id(self) -> None:
        document = json.loads((get_project_root() / IDENTITY_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listRedirectTableCase"])
        for case in document["_listRedirectTableCase"]:
            self.assertEqual(make_redirect_table_id(case["_assetID"]), case["_tableID"], case["_assetID"])


# ------------------------------------------------------------------------------
# 에셋 참조 칸 추출 공통 사례(`Test/Unit/Dev/Tools/Asset/AssetReferenceCases.json`) — 파이썬 `extract_references` 가 C++ `AssetReferenceFields::extract` 와
# 같은 사례 파일에서 같은 참조(칸 · 줄 · 자리 · 길이 · 경로)를 내는지 본다(C++ 쪽은 `AssetReferenceFieldsTest.SharedCasesMatchThePythonTool`).
# ------------------------------------------------------------------------------
REFERENCE_CASES_PATH = Path("Test/Unit/Dev/Tools/Asset/AssetReferenceCases.json")


class AssetReferenceCasesTest(unittest.TestCase):
    def test_every_case_gives_the_expected_references(self) -> None:
        root = get_project_root()
        config = load_config(root)
        document = json.loads((root / REFERENCE_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(syntax=case["_syntax"]):
                actual = [(ref.line, ref.field, ref.start, ref.end - ref.start, ref.path) for ref in extract_references(case["_path"], case["_text"], config)]
                expected = [(ref["_line"], ref["_field"], ref["_offset"], ref["_length"], ref["_path"]) for ref in case["_listReference"]]
                self.assertEqual(actual, expected)

    def test_config_patterns_matching_no_asset_are_reported(self) -> None:
        """음성 대조: 옛 자리를 가리키는 설정의 뺄 패턴이 걸린다(C++ `AssetReferenceFieldsTest.SharedPatternCasesMatchThePythonTool` 과 같은 사례)."""
        root = get_project_root()
        config = load_config(root)
        document = json.loads((root / REFERENCE_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listPatternCase"])
        for case in document["_listPatternCase"]:
            with self.subTest(path=case["_path"]):
                actual = find_unmatched_patterns(case["_path"], case["_text"], AssetSet(case["_listAsset"]), config)
                self.assertEqual(actual, [(miss["_keyPath"], miss["_pattern"]) for miss in case["_listMiss"]])
        # 설정 파일도 경로 칸을 훑는다 — 산출물 자리를 옮긴 뒤 스플래시 텍스처 경로가 옛 자리를 가리켰다(8bc0cd635e)
        self.assertTrue(is_referrer("Config/Engine/EngineConfig.json", config))
        self.assertTrue(is_referrer("Config/Game/Hub.json", config))
        self.assertFalse(is_referrer("Config/Dev/AssetReferenceFields.json", config))

    def test_moves_rewrite_config_patterns(self) -> None:
        """옮기기(move-asset)가 설정의 에셋 id 패턴을 고쳐 쓴다(C++ `SharedPatternRewriteCasesMatchThePythonTool` 과 같은 사례)."""
        root = get_project_root()
        config = load_config(root)
        document = json.loads((root / REFERENCE_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listPatternRewriteCase"])
        for case in document["_listPatternRewriteCase"]:
            with self.subTest(comment=case["_comment"]):
                text, count = rewrite_config_patterns(case["_path"], case["_text"], [tuple(rule) for rule in case["_listRule"]], config)
                self.assertEqual((text, count), (case["_expectedText"], case["_rewriteCount"]))

    def test_undeclared_path_shaped_config_values_are_reported(self) -> None:
        """선언 밖 칸에 에셋 경로 · 패턴 모양 값이 생기면 걸린다(C++ `SharedUndeclaredCasesMatchThePythonTool` 과 같은 사례)."""
        root = get_project_root()
        config = load_config(root)
        document = json.loads((root / REFERENCE_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listUndeclaredCase"])
        for case in document["_listUndeclaredCase"]:
            with self.subTest(path=case["_path"]):
                actual = find_undeclared_path_values(case["_path"], case["_text"], config)
                self.assertEqual(actual, [(value["_keyPath"], value["_value"]) for value in case["_listValue"]])


# ------------------------------------------------------------------------------
# move-asset 회귀 검사 — 시나리오를 옮기면 골든 파일 이름 · 시나리오 이름을 함께 바꾸고, 원본과 산출물 자리는 함께 옮긴다.
# ------------------------------------------------------------------------------
def _find_pairs_problem(root: Path, config: FieldConfig, list_pair: list[tuple[str, str]], resume: bool) -> str | None:
    """표를 옮길 수 없는 까닭(옮길 수 있으면 None)."""
    try:
        make_plan(root, config, list_pair, resume)
    except ValueError as problem:
        return str(problem)
    return None


class MoveAssetScenarioRenameTest(unittest.TestCase):
    RENAME = ScenarioRename("game.oldpack.mount", "game.newpack.old_mount", f"{GOLDEN_ROOT}/dev/game/automation/oldpack", f"{GOLDEN_ROOT}/dev/game/automation/newpack",
                            "dev/game/automation/oldpack/mount.scenario.xml")

    def test_the_name_follows_the_file_and_the_group(self) -> None:
        text = '<Scenario name="game.oldpack.mount" timeoutFrames="9">'
        self.assertEqual(get_scenario_rename("dev/game/automation/oldpack/mount.scenario.xml", "dev/game/automation/newpack/old_mount.scenario.xml", text), self.RENAME)
        editor = get_scenario_rename("dev/game/automation/engine/editor/a.scenario.xml", "dev/game/automation/engine/editor/b.scenario.xml", '<Scenario name="editor.a">')
        self.assertEqual(editor.new_name if editor is not None else "", "editor.b")
        self.assertIsNone(get_scenario_rename("game/x/automation/a.scenario.xml", "game/x/automation/b.scenario.xml", '<Scenario name="game.x.other">'))   # 이름이 파일을 따르지 않는 시나리오
        self.assertIsNone(get_scenario_rename("game/x/data/a.xml", "game/x/data/b.xml", text))

    def test_only_its_goldens_move(self) -> None:
        # 골든의 시나리오는 메타의 `scenario` 칸이 정한다 — 이름이 비슷한 다른 시나리오(mountain)의 골든은 그대로다
        folder = f"{GOLDEN_ROOT}/dev/game/automation/oldpack/"
        list_index = [folder + "game.oldpack.mount.gallop.dx11.ppm", folder + "game.oldpack.mount.gallop.dx11.golden.json", folder + "game.oldpack.mountain.view.dx11.ppm"]
        map_scenario = {list_index[0]: self.RENAME.old_id, list_index[1]: self.RENAME.old_id, list_index[2]: "dev/game/automation/oldpack/mountain.scenario.xml"}
        self.assertEqual(list_scenario_golden_renames(list_index, self.RENAME, map_scenario.__getitem__),
                         [(list_index[0], f"{GOLDEN_ROOT}/dev/game/automation/newpack/game.newpack.old_mount.gallop.dx11.ppm"),
                          (list_index[1], f"{GOLDEN_ROOT}/dev/game/automation/newpack/game.newpack.old_mount.gallop.dx11.golden.json")])
        with self.assertRaises(ValueError):   # 메타는 이 시나리오의 것이라는데 이름이 맞지 않는다
            list_scenario_golden_renames(list_index, self.RENAME, lambda path: self.RENAME.old_id)

    def test_golden_meta_follows_the_scenario(self) -> None:
        text = '{\n    "scenario": "game/oldpack/automation/mount.scenario.xml",\n    "backend": "dx12"\n}\n'
        self.assertEqual(rewrite_golden_meta_scenario(text, [("game/oldpack", "game/hub/oldpack", True)]),
                         (text.replace("game/oldpack/", "game/hub/oldpack/"), 1))
        self.assertEqual(rewrite_golden_meta_scenario(text, [("game/other", "game/x", True)]), (text, 0))

    def test_golden_folder_follows_the_content_folder(self) -> None:
        # 골든은 Content 밖이라 콘텐츠 폴더 옮기기에 들지 않는다 — 그 폴더를 비춘 골든 폴더를 같은 자리로 옮긴다(하위 폴더 포함, 이름이 겹치는 이웃 폴더는 아니다)
        list_index = [f"{GOLDEN_ROOT}/game/oldpack/automation/a.v.dx12.ppm", f"{GOLDEN_ROOT}/game/oldpack/automation/showcase/b.v.vk.ppm",
                      f"{GOLDEN_ROOT}/game/oldpack2/automation/c.v.dx12.ppm"]
        self.assertEqual(list_golden_folder_moves(list_index, "game/oldpack", "game/hub/oldpack"),
                         [(list_index[0], f"{GOLDEN_ROOT}/game/hub/oldpack/automation/a.v.dx12.ppm"),
                          (list_index[1], f"{GOLDEN_ROOT}/game/hub/oldpack/automation/showcase/b.v.vk.ppm")])

    def test_only_the_exact_name_changes(self) -> None:
        self.assertEqual(make_scenario_name_rewrite([self.RENAME])('"game.oldpack.mount" game.oldpack.mount.gallop game.oldpack.mountain x.game.oldpack.mount'),
                         ('"game.newpack.old_mount" game.newpack.old_mount.gallop game.oldpack.mountain x.game.oldpack.mount', 2))


class MoveAssetCodeLiteralTest(unittest.TestCase):
    FILE_RULE = [("game/p/maps/editortest.scene.xml", "game/p/testbed/maps/editortest.scene.xml", False)]
    FOLDER_RULE = [("game/p/models", "game/p/testbed/models", True)]

    def test_only_cpp_literals_equal_to_the_moved_path_change(self) -> None:
        code = ('read( "game/p/maps/editortest.scene.xml" ); // "game/p/maps/editortest.scene.xml"\n'
                '/* "game/p/maps/editortest.scene.xml" */ open( "Content/game/hub/resource/p/maps/editortest.scene.xml" );\n'
                'check( "game/p/maps/editortest.scene.xml.bak" ); check( "x game/p/maps/editortest.scene.xml" ); load( "common/a/horse.glb" );\n'
                'const char c = \'"\'; auto raw = R"(game/p/maps/editortest.scene.xml)";\n')
        rewritten, count = rewrite_code_literals("Test/Unit/A.cpp", code, self.FILE_RULE)
        self.assertEqual(rewritten, code.replace('read( "game/p/maps', 'read( "game/p/testbed/maps').replace('open( "Content/game/hub/resource/p/maps', 'open( "Content/game/hub/resource/p/testbed/maps'))
        self.assertEqual(count, 2)

    def test_folder_moves_rewrite_python_paths_under_it_but_not_comments(self) -> None:
        code = ('"""game/p/models/crate.mesh"""\n'
                'a = "game/p/models/crate.mesh"  # "game/p/models/crate.mesh"\n'
                "b = 'game/p/models' + \"game/p/modelsx/c.mesh\" + 'game/p/models.mesh'\n")
        rewritten, count = rewrite_code_literals("Scripts/x.py", code, self.FOLDER_RULE)
        self.assertEqual(rewritten, ('"""game/p/models/crate.mesh"""\n'
                                     'a = "game/p/testbed/models/crate.mesh"  # "game/p/models/crate.mesh"\n'
                                     "b = 'game/p/testbed/models' + \"game/p/modelsx/c.mesh\" + 'game/p/testbed/models.mesh'\n"))
        self.assertEqual(count, 3)

    def test_disk_path_literals_keep_their_root(self) -> None:
        rule = [("game/p/textures_src", "raw/game/p/textures", True)]
        code = 'a = "Content/game/hub/resource/p/textures_src/a.png"; b = "game/p/textures_src"; c = "Content/game/hub/raw/p/textures/b.png"\n'
        rewritten, count = rewrite_code_literals("Scripts/x.py", code, rule)
        self.assertEqual(rewritten, 'a = "Content/game/hub/raw/p/textures/a.png"; b = "raw/game/p/textures"; c = "Content/game/hub/raw/p/textures/b.png"\n')
        self.assertEqual(count, 2)

    def test_code_files_are_source_test_and_scripts(self) -> None:
        self.assertTrue(is_rewrite_only_code_file("Source/Editor/Base/Asset/EditorAssetIndex.h"))
        self.assertTrue(is_rewrite_only_code_file("Scripts/network_sessions/game_sessions.py"))
        self.assertFalse(is_rewrite_only_code_file("Tools/x/a.cpp"))
        self.assertFalse(is_rewrite_only_code_file("Source/Engine/a.json"))


class MoveAssetIdTest(unittest.TestCase):
    def test_ids_cannot_leave_content(self) -> None:
        self.assertEqual(to_asset_id("Content\\game/hub/resource/x/a.xml"), "game/x/a.xml")
        self.assertEqual(to_asset_id("/common/a.xml/"), "common/a.xml")
        self.assertEqual(to_asset_id("Content/game/hub/raw/x/textures/a.png"), "raw/game/x/textures/a.png")   # 원본 트리는 원본 도메인 id 다
        self.assertEqual(to_asset_id("raw/game/x/textures"), "raw/game/x/textures")
        for argument in ("", "/", "../Source/a.cpp", "game/../../Source", "game//a", "game/./a", "C:/Windows", "game/x/..", "raw","Content/../Source"):
            with self.assertRaises(ValueError, msg=argument):
                to_asset_id(argument)


class MoveAssetPairsTest(unittest.TestCase):
    def test_every_pair_is_checked_before_any_moves(self) -> None:
        """뒤 쌍이 옮길 수 없으면 앞 쌍도 옮기기 전에 멈춘다. 앞 쌍이 만드는 자리를 옮기는 체인은 그 차례에 본다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in ("Content/game/hub/resource/x/a.png", "Content/game/hub/resource/x/b.png"):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_bytes(b"")
            config = load_config(get_project_root())
            self.assertIsNone(_find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/c.png", "game/x/d.png")], False))
            self.assertIn("missing.png", _find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/missing.png", "game/x/f.png")], False) or "")
            self.assertIn("resource/x/b.png", _find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/c.png", "game/x/b.png")], False) or "",
                          "체인의 뒤 쌍도 새 자리가 이미 있으면 시작 전에 멈춘다")
            self.assertIn("도메인 뿌리", _find_pairs_problem(root, config, [("game", "common/game")], False) or "")
            self.assertIn("둘 이상", _find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/b.png", "game/x/c.png")], False) or "")
            self.assertIsNone(_find_pairs_problem(root, config, [("game/x/a.png", "game/x/e.png")], False))   # 시나리오가 아닌 에셋은 글을 읽지 않는다
            self.assertTrue((root / "Content/game/hub/resource/x/a.png").is_file())


class MoveAssetOutputTest(unittest.TestCase):
    def test_sources_and_output_folders_follow_each_other(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in ("Content/game/hub/resource/x/models/kit/a.mesh", "Content/game/hub/raw/x/models/kit/a.glb", "Content/game/hub/resource/x/textures/b.dds"):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_bytes(b"")
            self.assertEqual(list_companion_pairs(root, [("game/x/models/kit", "game/y/models/kit")], False),
                             [("game/x/models/kit", "game/y/models/kit"), ("raw/game/x/models/kit", "raw/game/y/models/kit")])
            self.assertEqual(list_companion_pairs(root, [("raw/game/x/models/kit", "raw/game/y/models/kit")], False),
                             [("raw/game/x/models/kit", "raw/game/y/models/kit"), ("game/x/models/kit", "game/y/models/kit")])
            self.assertEqual(list_companion_pairs(root, [("game/x/textures/b.dds", "game/x/textures/c.dds")], False), [("game/x/textures/b.dds", "game/x/textures/c.dds")])
            both = [("game/x/models/kit", "game/y/models/kit"), ("raw/game/x/models/kit", "raw/game/y/models/kit")]
            self.assertEqual(list_companion_pairs(root, both, False), both)   # 두 뿌리를 함께 적어도 한 번씩만 옮긴다

    def test_a_moved_source_takes_its_table_outputs(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            meta = make_meta_text("raw/game/x/models/rock.glb", "0123456789abcdef0123456789abcdef", outputs=(("/stone.mesh", "11111111111111111111111111111111"), ("/gone.mesh", "22222222222222222222222222222222")))
            _write_files(root, {"Content/game/hub/raw/x/models/rock.glb": "", "Content/game/hub/raw/x/models/rock.glb.meta": meta, "Content/game/hub/resource/x/models/rock/stone.mesh": "",
                               "Content/game/hub/resource/x/models/rock/hand.prefab.xml": ""})
            plan = make_plan(root, load_config(get_project_root()), [("raw/game/x/models/rock.glb", "raw/game/x/models/stone.glb")], False)
            apply_file_moves(root, plan.list_moved(), load_config(get_project_root()).list_imported)
            self.assertTrue((root / "Content/game/hub/resource/x/models/stone/stone.mesh").is_file())
            self.assertFalse((root / "Content/game/hub/resource/x/models/rock/stone.mesh").exists())
            self.assertTrue((root / "Content/game/hub/resource/x/models/rock/hand.prefab.xml").is_file())   # 표에 없는 손 파일은 그대로
            self.assertIn("stone.glb", (root / "Content/game/hub/raw/x/models/stone.glb.meta").read_text(encoding="utf-8"))

    def test_platform_files_follow_their_base_file(self) -> None:
        """기본 파일 · 폴더를 옮기면 플랫폼이 덮는 파일도 새 기본 자리로 간다 — 남으면 기본 파일이 없는 덮는 파일이라 쿠킹이 멈춘다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            game = "Content/game/hub"
            _write_files(root, {f"{game}/resource/x/a.png": "", f"{game}/platform/android/resource/x/a.png": "", f"{game}/platform/web/resource/x/a.png": "",
                               f"{game}/resource/y/b.png": "", f"{game}/platform/android/resource/y/b.png": "", f"{game}/resource/y/c.png": "", f"{game}/platform/web/resource/z.png": ""})
            plan = make_plan(root, load_config(get_project_root()), [("game/x/a.png", "common/x/d.png"), ("game/y", "game/w")], False)
            self.assertEqual({(f"{game}/resource/x/a.png", "Content/common/resource/x/d.png"), (f"{game}/platform/android/resource/x/a.png", "Content/common/platform/android/resource/x/d.png"),
                              (f"{game}/platform/web/resource/x/a.png", "Content/common/platform/web/resource/x/d.png"), (f"{game}/resource/y/b.png", f"{game}/resource/w/b.png"),
                              (f"{game}/platform/android/resource/y/b.png", f"{game}/platform/android/resource/w/b.png"), (f"{game}/resource/y/c.png", f"{game}/resource/w/c.png")}, set(plan.list_moved()))

    def test_outputs_named_after_the_source_take_the_new_name(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            meta = make_meta_text("raw/game/models/bigrock.glb", "0123456789abcdef0123456789abcdef", outputs=(
                ("/animation/run.animclip", "33333333333333333333333333333333"), ("/bigrock.prefab.xml", "11111111111111111111111111111111"),
                ("/bigrocks.prefab.xml", "22222222222222222222222222222222"), ("/rigs/bigrock.skeleton.xml", "44444444444444444444444444444444")))
            _write_files(root, {"Content/game/hub/raw/models/bigrock.glb": "", "Content/game/hub/raw/models/bigrock.glb.meta": meta, "Content/game/hub/resource/models/bigrock/bigrock.prefab.xml": "",
                               "Content/game/hub/resource/models/bigrock/bigrocks.prefab.xml": "",
                               "Content/game/hub/resource/animation/bigrock/run.animclip": "", "Content/game/hub/resource/rigs/bigrock/bigrock.skeleton.xml": ""})
            plan = make_plan(root, load_config(get_project_root()), [("raw/game/models/bigrock.glb", "raw/game/models/big_rock.glb")], False)
            apply_file_moves(root, plan.list_moved(), load_config(get_project_root()).list_imported)
            self.assertTrue((root / "Content/game/hub/resource/models/big_rock/big_rock.prefab.xml").is_file())
            self.assertTrue((root / "Content/game/hub/resource/models/big_rock/bigrocks.prefab.xml").is_file())   # 줄기가 이어질 뿐인 이름은 그대로
            self.assertTrue((root / "Content/game/hub/resource/animation/big_rock/run.animclip").is_file())
            self.assertTrue((root / "Content/game/hub/resource/rigs/big_rock/big_rock.skeleton.xml").is_file())
            self.assertIn('_name="/big_rock.prefab.xml" _guid="11111111111111111111111111111111"', (root / "Content/game/hub/raw/models/big_rock.glb.meta").read_text(encoding="utf-8"))
            self.assertIn(("game/models/bigrock/bigrock.prefab.xml", "game/models/big_rock/big_rock.prefab.xml", False), plan.list_rule)

    def test_a_moved_source_folder_takes_its_format_folder_outputs(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            meta = make_meta_text("raw/game/models/kit/rock.glb", "0123456789abcdef0123456789abcdef", outputs=((".mesh", "11111111111111111111111111111111"), ("/materials/moss.material", "22222222222222222222222222222222")))
            _write_files(root, {"Content/game/hub/raw/models/kit/rock.glb": "", "Content/game/hub/raw/models/kit/rock.glb.meta": meta, "Content/game/hub/resource/models/kit/rock.mesh": "",
                               "Content/game/hub/resource/materials/kit/rock/moss.material": "", "Content/game/hub/resource/materials/kit/hand.material": ""})
            config = load_config(get_project_root())
            plan = make_plan(root, config, list_companion_pairs(root, [("game/models/kit", "game/models/set")], False), False)
            apply_file_moves(root, plan.list_moved(), load_config(get_project_root()).list_imported)
            self.assertTrue((root / "Content/game/hub/resource/models/set/rock.mesh").is_file())
            self.assertTrue((root / "Content/game/hub/resource/materials/set/rock/moss.material").is_file())
            self.assertTrue((root / "Content/game/hub/resource/materials/kit/hand.material").is_file())   # 형식 폴더의 손 에셋은 그대로
            self.assertIn(("game/materials/kit/rock/moss.material", "game/materials/set/rock/moss.material", False), plan.list_rule)

    def test_a_moved_model_takes_its_extracted_images(self) -> None:
        """꺼낸 이미지의 GUID 는 새 경로에서 다시 나오고 DDS 의 GUID 는 표 그대로다 — 손 데이터의 참조가 이어진다. 손 텍스처와 이웃 모델의 이미지는 그대로다."""
        dds_guid, hand_guid = "55555555555555555555555555555555", "66666666666666666666666666666666"
        bark, neighbor = "raw/game/textures/kit/oak/bark.png", "raw/game/textures/kit/oak/leaf/bark.png"
        map_text = {"Content/game/hub/raw/models/kit/oak.glb": "", "Content/game/hub/raw/models/kit/oak.glb.meta": make_meta_text("oak.glb", "0123456789abcdef0123456789abcdef"),
                    "Content/game/hub/raw/textures/kit/oak/bark.png": "b", "Content/game/hub/raw/textures/kit/oak/hand.png": "h", "Content/game/hub/raw/textures/kit/oak/leaf/bark.png": "l",
                    "Content/game/hub/raw/textures/kit/oak/bark.png.meta": make_meta_text(bark, make_extracted_source_guid(bark), outputs=((".dds", dds_guid),)),
                    "Content/game/hub/raw/textures/kit/oak/hand.png.meta": make_meta_text("hand.png", hand_guid),
                    "Content/game/hub/raw/textures/kit/oak/leaf/bark.png.meta": make_meta_text(neighbor, make_extracted_source_guid(neighbor)),
                    "Content/game/hub/resource/textures/kit/oak/bark.dds": "d"}
        config = load_config(get_project_root())
        for pair, new_folder in ((("raw/game/models/kit/oak.glb", "raw/game/models/kit/pine.glb"), "kit/pine"), (("raw/game/models/kit", "raw/game/models/trees"), "trees/oak")):
            with self.subTest(pair=pair), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                _write_files(root, map_text)
                plan = make_plan(root, config, [pair], False)
                apply_file_moves(root, plan.list_moved(), config.list_imported)
                source, output = root / f"Content/game/hub/raw/textures/{new_folder}", root / f"Content/game/hub/resource/textures/{new_folder}"
                self.assertEqual((source / "bark.png").read_text(encoding="utf-8"), "b")
                self.assertTrue((output / "bark.dds").is_file())
                self.assertEqual((source / "bark.png.meta").read_text(encoding="utf-8"),
                                 make_meta_text("bark.png", make_extracted_source_guid(f"raw/game/textures/{new_folder}/bark.png"), outputs=((".dds", dds_guid),)))
                for name in ("hand.png", "hand.png.meta", "leaf/bark.png", "leaf/bark.png.meta"):
                    self.assertTrue((root / "Content/game/hub/raw/textures/kit/oak" / name).is_file(), name)
                self.assertFalse((root / "Content/game/hub/raw/textures/kit/oak/bark.png.meta").exists())
                self.assertIn(("game/textures/kit/oak/bark", f"game/textures/{new_folder}/bark", True), plan.list_rule)
                resumed = make_plan(root, config, [pair], True)   # 다시 돌기는 옮긴 자리에서 같은 규칙을 짓는다
                self.assertEqual(sorted(set(resumed.list_rule)), sorted(set(plan.list_rule)))

    def test_images_moved_by_hand_keep_their_guid(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            config = load_config(get_project_root())
            guid = make_extracted_source_guid("raw/game/textures/oak/bark.png")
            _write_files(root, {"Content/game/hub/raw/textures/oak/bark.png": "b", "Content/game/hub/raw/textures/oak/bark.png.meta": make_meta_text("bark.png", guid)})
            plan = make_plan(root, config, [("raw/game/textures/oak/bark.png", "raw/game/textures/shared/bark_old.png")], False)
            apply_file_moves(root, plan.list_moved(), config.list_imported)
            self.assertEqual((root / "Content/game/hub/raw/textures/shared/bark_old.png.meta").read_text(encoding="utf-8"), make_meta_text("bark_old.png", guid))


def _write_files(root: Path, map_text: dict[str, str]) -> None:
    for path, text in map_text.items():
        (root / path).parent.mkdir(parents=True, exist_ok=True)
        (root / path).write_text(text, encoding="utf-8", newline="\n")
    if not (root / ".git").exists():
        assert run_git(["init", "-q"], cwd=root).succeeded
    assert run_git(["add", "."], cwd=root).succeeded


class MoveAssetGltfTest(unittest.TestCase):
    """원본이나 그 텍스처를 옮기면 glTF 안의 상대 uri 가 새 자리를 가리킨다."""
    DOCUMENT = '{ "buffers": [ { "uri": "rock.bin" } ], "images": [ { "uri": "../textures/rock.png" }, { "uri": "data:image/png;base64,AA" } ] }'

    def test_a_moved_source_and_texture_keep_their_links(self) -> None:
        document = self.DOCUMENT.encode("utf-8")
        document += b" " * (-len(document) % 4)
        binary = struct.pack("<I4s", 4, b"BIN\0") + b"\1\2\3\4"
        glb = struct.pack("<4sIII4s", b"glTF", 2, 20 + len(document) + len(binary), len(document), b"JSON") + document + binary
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _write_files(root, {"Content/game/hub/raw/models/rock.gltf": self.DOCUMENT, "Content/game/hub/raw/models/rock.bin": "b", "Content/game/hub/raw/textures/rock.png": "p"})
            (root / "Content/game/hub/raw/models/pack.glb").write_bytes(glb)
            pairs = [("raw/game/models/rock.gltf", "raw/game/models/kit/rock.gltf"), ("raw/game/textures/rock.png", "raw/game/textures/kit/big_rock.png")]
            plan = make_plan(root, load_config(get_project_root()), pairs, False)
            apply_file_moves(root, plan.list_moved(), load_config(get_project_root()).list_imported)
            rewrite_gltf_sources(root, plan.list_moved())
            moved = (root / "Content/game/hub/raw/models/kit/rock.gltf").read_text(encoding="utf-8")
            self.assertIn('"uri": "../rock.bin"', moved)
            self.assertIn('"uri": "../../textures/kit/big_rock.png"', moved)
            self.assertIn('"uri": "data:image/png;base64,AA"', moved)
            packed = (root / "Content/game/hub/raw/models/pack.glb").read_bytes()   # 제자리의 원본도 옮긴 텍스처를 따라간다
            total, size = struct.unpack_from("<II", packed, 8)
            self.assertEqual((total, size % 4), (len(packed), 0))
            self.assertIn(b'"uri": "../textures/kit/big_rock.png"', packed[20:20 + size])
            self.assertEqual(packed[20 + size:], binary)
            self.assertEqual(find_gltf_problems(root), [])
            (root / "Content/game/hub/raw/models/rock.bin").unlink()
            self.assertEqual(find_gltf_problems(root), [Problem("glTF uri 가 가리키는 'Content/game/hub/raw/models/rock.bin' 가 없다", f"Content/game/hub/raw/models/{path}") for path in ("kit/rock.gltf", "pack.glb")])


class CompressedSourceTest(unittest.TestCase):
    """`App --compress-sources` 가 압축해 둔 원본을 스크립트도 푼 바이트로 읽는다(머리는 C++ `CompressionHeader`)."""

    def test_a_compressed_source_reads_as_the_original_bytes(self) -> None:
        content = b"glTF" * 64
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "rock.glb"
            path.write_bytes(content)
            self.assertEqual(read_source_bytes(path), content)
            try:
                from compression import zstd
            except ImportError:
                path.write_bytes(b"SWCS" + bytes(24))
                self.assertRaisesRegex(ValueError, "3.14", read_source_bytes, path)
                return
            packed = zstd.compress(content)
            stored = struct.pack("<4sBBHQQI", b"SWCS", 0, 3, 1, len(content), len(packed), 0) + packed
            path.write_bytes(stored)
            self.assertEqual(read_source_bytes(path), content)
            for broken in (stored[:10], stored[:-4], stored[:5] + b"\x02" + stored[6:]):   # 잘린 머리 · 잘린 본문 · 모르는 코덱
                path.write_bytes(broken)
                self.assertRaises(ValueError, read_source_bytes, path)

    def test_restoring_gives_back_the_original_files(self) -> None:
        """`decompress-sources` — 압축한 원본과 glTF 의 곁 파일이 원래 바이트로 돌아온다. 깨진 파일과 원본 폴더 밖의 파일은 그대로 둔다."""
        try:
            from compression import zstd
        except ImportError:
            self.skipTest("Python 3.14 미만에는 compression.zstd 가 없다")

        def compress(content: bytes, checksum: int) -> bytes:
            packed = zstd.compress(content)
            return struct.pack("<4sBBHQQI", b"SWCS", 0, 3, 1, len(content), len(packed), checksum) + packed

        document, binary, folder_path = b'{ "buffers": [ { "uri": "parts/rock%20a.bin" } ] }', b"a", "Content/game/hub/raw/models"
        stored = compress(binary, 0xE40C292C)   # FNV-1a 32 의 알려진 값("a")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            map_file = {f"{folder_path}/rock.gltf": document, f"{folder_path}/parts/rock a.bin": stored, f"{folder_path}/other.bin": stored,
                        f"{folder_path}/broken.bin": compress(binary, 1), "Content/game/hub/resource/models/packed.bin": stored}
            for path, data in map_file.items():
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_bytes(data)

            self.assertEqual(restore_sources(root, [Path(folder_path) / "rock.gltf"]), ([f"{folder_path}/parts/rock a.bin"], []))
            map_file[f"{folder_path}/parts/rock a.bin"] = binary
            self.assertEqual({path: (root / path).read_bytes() for path in map_file}, map_file)

            list_restored, list_problem = restore_sources(root, [root / "Content"])
            self.assertEqual(list_restored, [f"{folder_path}/other.bin"])
            self.assertEqual(len(list_problem), 1)
            self.assertIn("broken.bin", list_problem[0])
            map_file[f"{folder_path}/other.bin"] = binary
            self.assertEqual({path: (root / path).read_bytes() for path in map_file}, map_file)

            for argument in ("Content/game/hub/resource/models/packed.bin", f"{folder_path}/none.glb", "../outside.bin"):
                list_restored, list_problem = restore_sources(root, [Path(argument)])
                self.assertEqual((list_restored, len(list_problem)), ([], 1), argument)


class MoveAssetTableTest(unittest.TestCase):
    def test_a_whole_table_moves_at_once(self) -> None:
        """겹친 접두 · 체인(a→b→c)이 한 번의 글 바꾸기로 끝 자리를 가리키고, 추적 파일을 훑는 횟수는 쌍 수와 무관하다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            code = 'a = "game/x/a.png"\nb = "game/x/a.png.bak"\nc = "game/x/d/e.png"\n'
            _write_files(root, {"Content/game/hub/resource/x/a.png": "a", "Content/game/hub/resource/x/d/e.png": "e", "Scripts/use.py": code})
            config = load_config(get_project_root())
            pairs = [("game/x/a.png", "game/x/b.png"), ("game/x/b.png", "game/x/c.png"), ("game/x/d", "game/x/f")]
            plan = make_plan(root, config, pairs, False)
            apply_file_moves(root, plan.list_moved(), load_config(get_project_root()).list_imported)
            with mock.patch("assets.move_asset.list_tracked_files", wraps=lambda cwd, *spec: run_git(["ls-files"], cwd=cwd).stdout.split()) as listing:
                rewrite_tracked_files(root, config, plan, False)
            self.assertEqual(listing.call_count, 1)
            self.assertEqual((root / "Scripts/use.py").read_text(encoding="utf-8"), 'a = "game/x/c.png"\nb = "game/x/a.png.bak"\nc = "game/x/f/e.png"\n')
            self.assertEqual(run_git(["ls-files", "Content"], cwd=root).stdout.split(), ["Content/game/hub/resource/x/c.png", "Content/game/hub/resource/x/f/e.png"])

    def test_files_leaving_lfs_are_found(self) -> None:
        """LFS 패턴이 옛 폴더 이름을 적고 있으면 옮긴 자리의 원본 바이트가 git 에 들어간다 — 옮기기 전에 찾는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _write_files(root, {".gitattributes": "Content/**/raw/**/pack_a/**/*.png filter=lfs -text\n*.dds filter=lfs -text\n"})
            old, new = "Content/common/raw/textures/pack_a/a.png", "Content/common/raw/textures/pack/a/a.png"
            self.assertEqual(find_files_leaving_lfs(root, [(old, new), ("Content/x/a.dds", "Content/y/a.dds"), ("Content/x/a.xml", "Content/y/a.xml")]), [new])
            self.assertEqual(find_files_leaving_lfs(root, []), [])

    def test_leftover_words_are_found_at_part_edges(self) -> None:
        self.assertTrue(find_leftover("see content/game/x/maps/a.scene.xml", {"game/x"}))
        self.assertTrue(find_leftover("game.x.boat.gallop", {"game.x.boat"}))
        self.assertFalse(find_leftover("mygame/x game/xy", {"game/x"}))


# ------------------------------------------------------------------------------
# import-assets 회귀 검사. App 로그에서 덮게 될 파일을 읽고, 답할 사람이 없으면 다시 돌지도 지우지도 않고 실패하며, 허락받은 파일만 지운 뒤 한 번 더 도는지 본다.
# ------------------------------------------------------------------------------
LOG = """[2026-12-11 17:41:21.700] [Editor] [Error] - [id:AssetImportEntry.ImportProblem] raw/game/x/models/rock.glb: 제 산출물이 아닌 파일 1 개를 덮게 되어 임포트하지 않았습니다
[2026-12-11 17:41:21.701] [Editor] [Warning] - [id:AssetImportEntry.OverwriteTarget] D:/p/Content/game/x/models/rock/hand.out
 -> D:/p/Source/Editor/Base/Asset/EditorHeadlessEntry.cpp:120
[2026-12-11 17:41:21.702] [Editor] [Warning] - [id:AssetImportEntry.OverwriteTarget] D:/p/Content/game/x/models/rock/hand two.out
[2026-12-11 17:41:21.703] [Editor] [Warning] - [id:AssetImportEntry.OverwriteTarget] D:/p/Content/game/x/models/rock/hand.out
[2026-12-11 17:41:21.767] [Editor] [Info] - [id:AssetImportEntry.SourcesImportedProblems] Model import: 2 sources, 0 imported, 1 problems.
"""


class ImportAssetsTest(unittest.TestCase):
    def test_reads_targets_once_in_order(self) -> None:
        self.assertEqual(read_overwrite_targets(LOG), ["D:/p/Content/game/x/models/rock/hand.out", "D:/p/Content/game/x/models/rock/hand two.out"])
        self.assertEqual(read_overwrite_targets(""), [])

    def test_without_a_terminal_it_fails_without_rerun_or_deletion(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "hand.out"
            target.write_text("hand", encoding="utf-8")
            list_call: list[int] = []

            def run_import() -> tuple[int, list[str]]:
                list_call.append(1)
                return ExitCode.FAILURE, [str(target)]

            def answer(_question: str) -> bool:
                raise AssertionError("터미널이 아니면 묻지 않는다")

            self.assertRaises(CommandError, import_with_question, run_import, False, [Path(folder)], answer)
            self.assertEqual(len(list_call), 1)
            self.assertTrue(target.is_file())

    def test_yes_clears_only_the_listed_files_and_runs_again(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "hand.out"
            meta = Path(folder) / "hand.out.meta"
            other = Path(folder) / "other.out"
            for path in (target, meta, other):
                path.write_text("hand", encoding="utf-8")
            list_result = [(ExitCode.FAILURE, [str(target)]), (ExitCode.PASSED, [])]
            self.assertEqual(import_with_question(lambda: list_result.pop(0), True, [Path(folder)], lambda _question: True), ExitCode.PASSED)
            self.assertFalse(target.exists())
            self.assertFalse(meta.exists())
            self.assertTrue(other.is_file())
            self.assertEqual(list_result, [])

    def test_no_keeps_files_and_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "hand.out"
            target.write_text("hand", encoding="utf-8")
            self.assertRaises(CommandError, import_with_question, lambda: (ExitCode.FAILURE, [str(target)]), True, [Path(folder)], lambda _question: False)
            self.assertTrue(target.is_file())

    def test_targets_outside_the_content_root_are_never_removed(self) -> None:
        """로그가 적은 대상이 콘텐츠 뿌리 밖(`..` 로 벗어난 경로 · 뿌리 자신 · 폴더)이면 묻지도 지우지도 않고 진다. 하나라도 밖이면 안쪽 대상도 지우지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / "Content"
            (root / "sub").mkdir(parents=True)
            inside = root / "hand.out"
            outside = Path(folder) / "outside.out"
            for path in (inside, outside):
                path.write_text("hand", encoding="utf-8")
            escaped = str(root / ".." / "outside.out")

            def answer(_question: str) -> bool:
                raise AssertionError("밖의 대상이 있으면 묻지 않는다")

            for list_target in ([str(inside), escaped], [str(outside)], [str(root)], [str(root / "sub")]):
                with self.subTest(list_target=list_target):
                    self.assertRaises(CommandError, import_with_question, lambda: (ExitCode.FAILURE, list_target), True, [root], answer)
                    self.assertTrue(inside.is_file() and outside.is_file())


# ------------------------------------------------------------------------------
# import-outputs 회귀 검사. 원본 없는 산출물 · 파일 없는 표 줄 · 표에 없는 산출물을 가르고, 정체성을 든 손 파일과 .meta 없는 원본의 산출물은 건드리지 않는다.
# ------------------------------------------------------------------------------
SOURCE = "raw/game/x/models/rock.glb"
SOURCE_GUID = "0123456789abcdef0123456789abcdef"
META = make_meta_text(SOURCE, SOURCE_GUID, (("scale", "2"),), outputs=(("/rock.mesh", "11111111111111111111111111111111"), ("/gone.mesh", "22222222222222222222222222222222")))


class ImportOutputsTest(unittest.TestCase):
    def test_three_types_are_separated(self) -> None:
        map_text: dict[str, str | None] = {
            SOURCE: "", SOURCE + ".meta": META,
            "game/x/models/rock/rock.mesh": "",                        # 표에 있다
            "game/x/models/rock/old.mesh": "",                         # 표에 없다
            "game/x/models/lost/lost.mesh": "",                        # 원본 후보가 없다
            "game/x/models/hand.prefab.xml": "", "game/x/models/hand.prefab.xml.meta": make_meta_text("hand.prefab.xml", "3" * 32),   # .meta 를 든 손 에셋
            "game/x/models/rock/rock.mirrortable.xml": "<Mirror/>",    # 원본에서 나오지 않는 종류(.meta 가 빠진 것은 asset-ids 몫)
            "raw/game/x/models/bare.glb": "", "game/x/models/bare/bare.mesh": "",   # .meta 없는 원본(asset-ids 몫)
        }
        found = find_mismatches(map_text, load_rules(get_project_root()))
        self.assertEqual(found.list_orphan, ["game/x/models/lost/lost.mesh"])
        self.assertEqual(found.list_unlisted, ["game/x/models/rock/old.mesh"])
        self.assertEqual(found.map_missing_row, {SOURCE: ["/gone.mesh"]})

    def test_dropping_rows_keeps_the_rest_of_the_meta(self) -> None:
        meta = parse_meta(make_meta_without_rows(SOURCE, META, ["/gone.mesh"]))
        self.assertIsNotNone(meta)
        self.assertEqual(meta[0], SOURCE_GUID)
        self.assertEqual(meta[2], (("scale", "2"),))
        self.assertEqual(meta[3], (("/rock.mesh", "11111111111111111111111111111111"),))


# ------------------------------------------------------------------------------
# 커밋 전 정체성 검사(`asset_guid.find_staged_asset_guid_problems`)가 스테이지한 임포트 산출물을 산출물로 보는지 본다. 산출물은 자기 정체성이 없고 정체성은 스테이지 밖
# 원본 .meta 의 산출물 표라, 그 원본 짝을 인덱스에서 함께 읽지 않으면 산출물마다 머리 · .meta 없음으로 걸려 통합 담당의 산출물 커밋이 막힌다.
# ------------------------------------------------------------------------------
class StagedOutputTest(unittest.TestCase):
    def find_staged_problems(self, map_staged: dict[str, str]) -> list[str]:
        """원본 · .meta 를 커밋한 임시 저장소에 @p map_staged 를 스테이지하고 커밋 전 검사의 결함을 돌려준다(인덱스 읽기가 저장소마다 캐시돼 경우마다 새 저장소다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            (root / RULES_PATH).parent.mkdir(parents=True)
            shutil.copyfile(get_project_root() / RULES_PATH, root / RULES_PATH)
            write_fixture_file(root / "Content/game/hub/raw/x/models/rock.glb", "glb")
            write_fixture_file(root / "Content/game/hub/raw/x/models/rock.glb.meta", make_meta_text("raw/game/x/models/rock.glb", "0123456789abcdef0123456789abcdef",
                                                                                                outputs=(("/rock.mesh", "11111111111111111111111111111111"),)))
            run_fixture_git(root, "init", "-q")
            run_fixture_git(root, "add", ".")
            run_fixture_git(root, "commit", "-q", "-m", "원본")
            for path, text in map_staged.items():
                write_fixture_file(root / path, text)
            run_fixture_git(root, "add", ".")
            return find_staged_asset_guid_problems(root) or []

    def test_outputs_resolve_through_the_unstaged_source_meta(self) -> None:
        self.assertEqual(self.find_staged_problems({"Content/game/hub/resource/x/models/rock/rock.mesh": "mesh",                       # 표에 있는 산출물
                                     "Content/game/hub/resource/x/materials/rock/a.material": "<Material/>"}), [])   # 표에 아직 없는 머리 없는 글 산출물

    def test_outputs_without_sources_are_still_caught(self) -> None:
        self.assertEqual(len(self.find_staged_problems({"Content/game/hub/resource/x/models/lost/lost.mesh": "mesh"})), 1)


if __name__ == "__main__":
    unittest.main()
