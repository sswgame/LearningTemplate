"""
move-asset 회귀 검사 — 시나리오를 옮기면 골든 파일 이름 · 시나리오 이름을 함께 바꾸고, 원본과 산출물 자리는 함께 옮긴다.

실행: python -X utf8 Test/Scripts/assets/test_move_asset.py (CTest `Scripts.MoveAsset`). 저장소를 읽지 않는다(산출물 옮기기는 임시 폴더의 git 저장소에서 본다).
"""

from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from assets.asset_guid import make_extracted_source_guid, make_meta_text  # noqa: E402
from assets.asset_reference_scan import FieldConfig, load_config  # noqa: E402
from common.git import run_git  # noqa: E402
from common.content_layout import GOLDEN_ROOT  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from assets.move_asset import (ScenarioRename, apply_file_moves, find_gltf_problems, find_leftover, find_files_leaving_lfs, make_plan, get_scenario_rename,  # noqa: E402
                                 is_rewrite_only_code_file, list_companion_pairs, list_golden_folder_moves, list_scenario_golden_renames, rewrite_gltf_sources, rewrite_tracked_files,
                                 rewrite_code_literals, rewrite_golden_meta_scenario, make_scenario_name_rewrite, to_asset_id)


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
        self.assertTrue(is_rewrite_only_code_file("Source/Editor/Common/Asset/EditorAssetIndex.h"))
        self.assertTrue(is_rewrite_only_code_file("Scripts/network_sessions/destruction_session.py"))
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
            self.assertEqual(find_gltf_problems(root), [f"Content/game/hub/raw/models/{path}: glTF uri 가 가리키는 'Content/game/hub/raw/models/rock.bin' 가 없다" for path in ("kit/rock.gltf", "pack.glb")])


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


if __name__ == "__main__":
    unittest.main()
