"""
move-asset 회귀 검사 — 팩 이름 바꾸기(`game/<옛>` → `game/<새>`)에서 골든 파일 이름 · 시나리오 이름 · 문자열 경로 접두를 함께 바꾼다.
팩 흡수(`game/<옛>` → `game/<새>/<하위>`)는 경로 접두만 바꾼다. 원본과 산출물 자리는 함께 옮긴다.

실행: python -X utf8 Scripts/refactor/tests/test_move_asset.py (CTest `Scripts.MoveAsset`). 저장소를 읽지 않는다(산출물 옮기기는 임시 폴더의 git 저장소에서 본다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from assets.asset_guid import make_meta_text  # noqa: E402
from assets.asset_reference_scan import load_config  # noqa: E402
from common.git import run_git  # noqa: E402
from common.golden_names import GOLDEN_ROOT  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from refactor.move_asset import (PackAbsorb, PackRename, ScenarioRename, apply_file_moves, find_leftover, find_pairs_problem, make_plan, get_pack_absorb, get_pack_rename, get_scenario_rename, is_domain_root, is_pack_string_file,  # noqa: E402
                            is_rewrite_only_code_file, list_companion_pairs, list_golden_folder_moves, list_golden_renames, list_leftover_patterns, list_scenario_golden_renames, rewrite_tracked_files,
                            rewrite_absorbed_strings, rewrite_code_literals, rewrite_golden_meta_scenario, rewrite_pack_strings, rewrite_scenario_name, to_asset_id)

RENAME = PackRename("oldpack", "newpack")


class MoveAssetScenarioRenameTest(unittest.TestCase):
    RENAME = ScenarioRename("game.oldpack.mount", "game.newpack.old_mount", f"{GOLDEN_ROOT}/game/newpack/old/automation", f"{GOLDEN_ROOT}/game/newpack/automation",
                            "game/newpack/old/automation/mount.scenario.xml")

    def test_the_name_follows_the_file_and_the_pack(self) -> None:
        text = '<Scenario name="game.oldpack.mount" timeoutFrames="9">'
        self.assertEqual(get_scenario_rename("game/newpack/old/automation/mount.scenario.xml", "game/newpack/automation/old_mount.scenario.xml", text), self.RENAME)
        editor = get_scenario_rename("dev/automation/engine/editor/a.scenario.xml", "dev/automation/engine/editor/b.scenario.xml", '<Scenario name="editor.a">')
        self.assertEqual(editor.new_name if editor is not None else "", "editor.b")
        self.assertIsNone(get_scenario_rename("game/x/automation/a.scenario.xml", "game/x/automation/b.scenario.xml", '<Scenario name="game.x.other">'))   # 이름이 파일을 따르지 않는 시나리오
        self.assertIsNone(get_scenario_rename("game/x/data/a.xml", "game/x/data/b.xml", text))

    def test_only_its_goldens_move(self) -> None:
        # 골든의 시나리오는 메타의 `scenario` 칸이 정한다 — 이름이 비슷한 다른 시나리오(mountain)의 골든은 그대로다
        folder = f"{GOLDEN_ROOT}/game/newpack/old/automation/"
        list_index = [folder + "game.oldpack.mount.gallop.dx11.ppm", folder + "game.oldpack.mount.gallop.dx11.golden.json", folder + "game.oldpack.mountain.view.dx11.ppm"]
        map_scenario = {list_index[0]: self.RENAME.old_id, list_index[1]: self.RENAME.old_id, list_index[2]: "game/newpack/old/automation/mountain.scenario.xml"}
        self.assertEqual(list_scenario_golden_renames(list_index, self.RENAME, map_scenario.__getitem__),
                         [(list_index[0], f"{GOLDEN_ROOT}/game/newpack/automation/game.newpack.old_mount.gallop.dx11.ppm"),
                          (list_index[1], f"{GOLDEN_ROOT}/game/newpack/automation/game.newpack.old_mount.gallop.dx11.golden.json")])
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
        self.assertEqual(rewrite_scenario_name('"game.oldpack.mount" game.oldpack.mount.gallop game.oldpack.mountain x.game.oldpack.mount', self.RENAME),
                         ('"game.newpack.old_mount" game.newpack.old_mount.gallop game.oldpack.mountain x.game.oldpack.mount', 2))


class MoveAssetPackRenameTest(unittest.TestCase):
    def test_only_pack_roots_are_pack_renames(self) -> None:
        self.assertEqual(get_pack_rename("game/oldpack", "game/newpack"), RENAME)
        self.assertIsNone(get_pack_rename("game/oldpack/maps", "game/oldpack/levels"))
        self.assertIsNone(get_pack_rename("common/data", "common/tables"))
        self.assertTrue(is_domain_root("game/oldpack", ("game", "dlc")))
        self.assertTrue(is_domain_root("common", ("game", "dlc")))
        self.assertFalse(is_domain_root("game/oldpack/maps", ("game", "dlc")))

    def test_golden_files_get_the_new_scenario_prefix(self) -> None:
        folder = f"{GOLDEN_ROOT}/game/newpack/automation/"   # 폴더 옮기기가 골든 폴더를 먼저 새 팩 자리로 옮겼다
        list_index = [folder + "game.oldpack.boat.storm.dx11.ppm",
                      folder + "game.oldpack.boat.storm.dx11.golden.json",
                      folder + "engine.editor.view.dx11.ppm",                            # 다른 시나리오 이름 — 그대로
                      "Content/game/newpack/automation/game.oldpack.notgolden.ppm"]     # 골든 뿌리 밖 — 그대로
        self.assertEqual(list_golden_renames(list_index, RENAME), [
            (folder + "game.oldpack.boat.storm.dx11.ppm", folder + "game.newpack.boat.storm.dx11.ppm"),
            (folder + "game.oldpack.boat.storm.dx11.golden.json", folder + "game.newpack.boat.storm.dx11.golden.json")])

    def test_scenario_names_and_path_prefixes_change_but_plain_words_do_not(self) -> None:
        text = ('<Scenario name="game.oldpack.boat" timeout="5">\n'
                '\t<Run scenario="game.oldpack.lake" />\n'
                '\t<!-- Content/game/oldpack/maps/a.scene.xml -->\n'
                '</Scenario>\n')
        rewritten, count = rewrite_pack_strings(text, RENAME)
        self.assertEqual(rewritten, ('<Scenario name="game.newpack.boat" timeout="5">\n'
                                     '\t<Run scenario="game.newpack.lake" />\n'
                                     '\t<!-- Content/game/newpack/maps/a.scene.xml -->\n'
                                     '</Scenario>\n'))
        self.assertEqual((count.scenario_name, count.other_name, count.path), (1, 1, 1))

        code = 'load("game/oldpack/data/a.xml"); load("mygame/oldpack/b.xml"); id = "Oldpack"; x = "game/oldpackish/c.xml"; y = "subgame.oldpack.z"'
        rewritten, count = rewrite_pack_strings(code, RENAME)
        self.assertEqual(rewritten, code.replace('"game/oldpack/data', '"game/newpack/data', 1))
        self.assertEqual((count.scenario_name, count.other_name, count.path), (0, 0, 1))

    def test_chain_names_domains_and_pack_file_names_change_but_longer_names_do_not(self) -> None:
        text = ('"test": "Scenario.oldpack.desktop.editor.playreload"; ctest -R Scenario.oldpack; Scenario.oldpackish; Scenario.oldpack_x\n'
                '"_packRoot": "game/oldpack"; `game/oldpack`; game/oldpack.mesh; "game_oldpack.pack"; mygame_oldpack; game_oldpackish\n')
        rewritten, count = rewrite_pack_strings(text, RENAME)
        self.assertEqual(rewritten, ('"test": "Scenario.newpack.desktop.editor.playreload"; ctest -R Scenario.newpack; Scenario.oldpackish; Scenario.oldpack_x\n'
                                     '"_packRoot": "game/newpack"; `game/newpack`; game/oldpack.mesh; "game_newpack.pack"; mygame_oldpack; game_oldpackish\n'))
        self.assertEqual((count.chain, count.domain), (2, 3))

    def test_folded_paths_content_folders_and_scene_chunks_change(self) -> None:
        text = ('"Game/Oldpack/Maps/A.scene.xml" "Game\\\\Oldpack/" "GAME/OLDPACK/x" "D:/c/Content/game/oldpack" "scene_oldpack_alpha"\n'
                '"Game/Oldpackish/x" "MyGame/Oldpack/x" "subscene_oldpack_alpha"\n')
        rewritten, count = rewrite_pack_strings(text, RENAME)
        self.assertEqual(rewritten, ('"Game/Newpack/Maps/A.scene.xml" "Game\\\\Newpack/" "GAME/NEWPACK/x" "D:/c/Content/game/newpack" "scene_newpack_alpha"\n'
                                     '"Game/Oldpackish/x" "MyGame/Oldpack/x" "subscene_oldpack_alpha"\n'))   # 대소문자 꼴을 옮기고, 더 긴 이름 · 앞 낱말이 붙은 것은 두지 않는다
        self.assertEqual((count.path, count.domain), (3, 2))

    def test_string_files_are_code_and_data_but_not_redirect_tables_or_docs(self) -> None:
        self.assertTrue(is_pack_string_file("Test/Unit/Engine/Content/Pack/TestPack.cpp"))
        self.assertTrue(is_pack_string_file("Scripts/network_sessions/login_connect_session.py"))
        self.assertTrue(is_pack_string_file("Test/Integration/Scenario/CMakeLists.txt"))
        self.assertTrue(is_pack_string_file("Config/Game/Hub.json"))
        self.assertTrue(is_pack_string_file("Content/game/oldpack/data/localization/po/ko.po"))
        self.assertTrue(is_pack_string_file(".gitignore"))
        self.assertFalse(is_pack_string_file("Content/game/oldpack/redirects.xml"))
        self.assertFalse(is_pack_string_file("docs/NEXT.md"))


class MoveAssetPackAbsorbTest(unittest.TestCase):
    def test_only_a_pack_root_into_another_pack_folder_is_absorbed(self) -> None:
        self.assertEqual(get_pack_absorb("game/oldpack", "game/hub/oldpack"), PackAbsorb("oldpack", "game/hub/oldpack"))
        self.assertIsNone(get_pack_absorb("game/oldpack", "game/newpack"))            # 이름 바꾸기
        self.assertIsNone(get_pack_absorb("game/oldpack/maps", "game/hub/maps"))      # 팩 뿌리가 아니다
        self.assertIsNone(get_pack_absorb("game/oldpack", "game/oldpack/inner/x"))   # 같은 팩 안
        self.assertTrue(is_pack_string_file("Tools/launch-args/Source/Extension.js"))

    def test_paths_and_domains_move_under_the_new_folder_but_names_stay_for_the_leftover_list(self) -> None:
        absorb = PackAbsorb("oldpack", "game/hub/oldpack")
        text = ('load("game/oldpack/maps/a.scene.xml"); "_packRoot": "game/oldpack"; `game/oldpack`\n'
                'mygame/oldpack/x; game/oldpackish/y; game/oldpack.mesh; <Scenario name="game.oldpack.talk">; ctest -R Scenario.oldpack\n')
        rewritten, count = rewrite_absorbed_strings(text, absorb)
        self.assertEqual(rewritten, ('load("game/hub/oldpack/maps/a.scene.xml"); "_packRoot": "game/hub/oldpack"; `game/hub/oldpack`\n'
                                     'mygame/oldpack/x; game/oldpackish/y; game/oldpack.mesh; <Scenario name="game.oldpack.talk">; ctest -R Scenario.oldpack\n'))
        self.assertEqual(count, 3)
        self.assertEqual(list_leftover_patterns("game/oldpack", absorb), ["game/oldpack", "game.oldpack.", "scenario.oldpack"])
        self.assertEqual(list_leftover_patterns("game/oldpack", None), ["game/oldpack"])


class MoveAssetCodeLiteralTest(unittest.TestCase):
    FILE_RULE = [("game/p/maps/editortest.scene.xml", "game/p/testbed/maps/editortest.scene.xml", False)]
    FOLDER_RULE = [("game/p/models", "game/p/testbed/models", True)]

    def test_only_cpp_literals_equal_to_the_moved_path_change(self) -> None:
        code = ('read( "game/p/maps/editortest.scene.xml" ); // "game/p/maps/editortest.scene.xml"\n'
                '/* "game/p/maps/editortest.scene.xml" */ open( "Content/game/p/maps/editortest.scene.xml" );\n'
                'check( "game/p/maps/editortest.scene.xml.bak" ); check( "x game/p/maps/editortest.scene.xml" ); load( "common/a/horse.glb" );\n'
                'const char c = \'"\'; auto raw = R"(game/p/maps/editortest.scene.xml)";\n')
        rewritten, count = rewrite_code_literals("Test/Unit/A.cpp", code, self.FILE_RULE)
        self.assertEqual(rewritten, code.replace('read( "game/p/maps', 'read( "game/p/testbed/maps').replace('open( "Content/game/p/maps', 'open( "Content/game/p/testbed/maps'))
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
        code = 'a = "Content/game/p/textures_src/a.png"; b = "game/p/textures_src"; c = "Content_Raw/game/p/textures/b.png"\n'
        rewritten, count = rewrite_code_literals("Scripts/x.py", code, rule)
        self.assertEqual(rewritten, 'a = "Content_Raw/game/p/textures/a.png"; b = "raw/game/p/textures"; c = "Content_Raw/game/p/textures/b.png"\n')
        self.assertEqual(count, 2)

    def test_code_files_are_source_test_and_scripts(self) -> None:
        self.assertTrue(is_rewrite_only_code_file("Source/Editor/Common/Asset/EditorAssetIndex.h"))
        self.assertTrue(is_rewrite_only_code_file("Scripts/network_sessions/destruction_session.py"))
        self.assertFalse(is_rewrite_only_code_file("Tools/x/a.cpp"))
        self.assertFalse(is_rewrite_only_code_file("Source/Engine/a.json"))


class MoveAssetIdTest(unittest.TestCase):
    def test_ids_cannot_leave_content(self) -> None:
        self.assertEqual(to_asset_id("Content\\game/x/a.xml"), "game/x/a.xml")
        self.assertEqual(to_asset_id("/common/a.xml/"), "common/a.xml")
        self.assertEqual(to_asset_id("Content_Raw/game/x/textures/a.png"), "raw/game/x/textures/a.png")   # 원본 트리는 원본 도메인 id 다
        self.assertEqual(to_asset_id("raw/game/x/textures"), "raw/game/x/textures")
        for argument in ("", "/", "../Source/a.cpp", "game/../../Source", "game//a", "game/./a", "C:/Windows", "game/x/..", "raw","Content_Raw/../Source"):
            with self.assertRaises(ValueError, msg=argument):
                to_asset_id(argument)


class MoveAssetPairsTest(unittest.TestCase):
    def test_every_pair_is_checked_before_any_moves(self) -> None:
        """뒤 쌍이 옮길 수 없으면 앞 쌍도 옮기기 전에 멈춘다. 앞 쌍이 만드는 자리를 옮기는 체인은 그 차례에 본다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in ("Content/game/x/a.png", "Content/game/x/b.png"):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_bytes(b"")
            config = load_config(get_project_root())
            self.assertIsNone(find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/c.png", "game/x/d.png")], False))
            self.assertIn("missing.png", find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/missing.png", "game/x/f.png")], False) or "")
            self.assertIn("game/x/b.png", find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/c.png", "game/x/b.png")], False) or "",
                          "체인의 뒤 쌍도 새 자리가 이미 있으면 시작 전에 멈춘다")
            self.assertIn("둘 이상", find_pairs_problem(root, config, [("game/x/a.png", "game/x/c.png"), ("game/x/b.png", "game/x/c.png")], False) or "")
            self.assertIsNone(find_pairs_problem(root, config, [("game/x/a.png", "game/x/e.png")], False))   # 시나리오가 아닌 에셋은 글을 읽지 않는다
            self.assertTrue((root / "Content/game/x/a.png").is_file())


class MoveAssetOutputTest(unittest.TestCase):
    def test_sources_and_output_folders_follow_each_other(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in ("Content/game/x/models/kit/a.mesh", "Content_Raw/game/x/models/kit/a.glb", "Content/game/x/textures/b.dds"):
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
            write_files(root, {"Content_Raw/game/x/models/rock.glb": "", "Content_Raw/game/x/models/rock.glb.meta": meta, "Content/game/x/models/rock/stone.mesh": "",
                               "Content/game/x/models/rock/hand.prefab.xml": ""})
            plan = make_plan(root, load_config(get_project_root()), [("raw/game/x/models/rock.glb", "raw/game/x/models/stone.glb")], False)
            apply_file_moves(root, plan.list_moved())
            self.assertTrue((root / "Content/game/x/models/stone/stone.mesh").is_file())
            self.assertFalse((root / "Content/game/x/models/rock/stone.mesh").exists())
            self.assertTrue((root / "Content/game/x/models/rock/hand.prefab.xml").is_file())   # 표에 없는 손 파일은 그대로
            self.assertIn("stone.glb", (root / "Content_Raw/game/x/models/stone.glb.meta").read_text(encoding="utf-8"))


def write_files(root: Path, map_text: dict[str, str]) -> None:
    for path, text in map_text.items():
        (root / path).parent.mkdir(parents=True, exist_ok=True)
        (root / path).write_text(text, encoding="utf-8", newline="\n")
    if not (root / ".git").exists():
        assert run_git(["init", "-q"], cwd=root).succeeded
    assert run_git(["add", "."], cwd=root).succeeded


class MoveAssetTableTest(unittest.TestCase):
    def test_a_whole_table_moves_at_once(self) -> None:
        """겹친 접두 · 체인(a→b→c)이 한 번의 글 바꾸기로 끝 자리를 가리키고, 추적 파일을 훑는 횟수는 쌍 수와 무관하다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            code = 'a = "game/x/a.png"\nb = "game/x/a.png.bak"\nc = "game/x/d/e.png"\n'
            write_files(root, {"Content/game/x/a.png": "a", "Content/game/x/d/e.png": "e", "Scripts/use.py": code})
            config = load_config(get_project_root())
            pairs = [("game/x/a.png", "game/x/b.png"), ("game/x/b.png", "game/x/c.png"), ("game/x/d", "game/x/f")]
            plan = make_plan(root, config, pairs, False)
            apply_file_moves(root, plan.list_moved())
            with mock.patch("refactor.move_asset.list_tracked_files", wraps=lambda cwd, *spec: run_git(["ls-files"], cwd=cwd).stdout.split()) as listing:
                rewrite_tracked_files(root, config, plan, False)
            self.assertEqual(listing.call_count, 1)
            self.assertEqual((root / "Scripts/use.py").read_text(encoding="utf-8"), 'a = "game/x/c.png"\nb = "game/x/a.png.bak"\nc = "game/x/f/e.png"\n')
            self.assertEqual(run_git(["ls-files", "Content"], cwd=root).stdout.split(), ["Content/game/x/c.png", "Content/game/x/f/e.png"])

    def test_leftover_words_are_found_at_part_edges(self) -> None:
        self.assertTrue(find_leftover("see content/game/x/maps/a.scene.xml", {"game/x"}))
        self.assertTrue(find_leftover("game.x.boat.gallop", {"game.x.boat"}))
        self.assertFalse(find_leftover("mygame/x game/xy", {"game/x"}))


if __name__ == "__main__":
    unittest.main()
