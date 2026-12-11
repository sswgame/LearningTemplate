"""
migrate-content-layout 회귀 검사 — 팩 배정(소유 폴더 · 허브 뿌리 데이터 · 두 게임 공용 · 시나리오의 맵)과 경로 고치기(파일 · 폴더 · 원본 · 산출물 · 짐작).

실행: python -X utf8 Scripts/refactor/tests/test_migrate_content_layout.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.migrate_content_layout import COMMON, HUB, TESTBED, Item, PathMaps, add_pack_dependencies, assign_packs, is_old_output, make_new_rel, rewrite_text  # noqa: E402

P = "game/playground"


def make_items(*specs: tuple[str, str, str | None]) -> dict[str, Item]:
    """(뿌리, 팩 안 경로, 글) 로 항목을 만들고 글 속 다른 항목의 경로를 참조로 잇는다."""
    items = {}
    for root, sub, text in specs:
        item = Item(root, f"{P}/{sub}", text=text)
        items[item.key] = item
    for item in items.values():
        for other in items.values():
            if other is not item and item.text and other.rel in item.text:
                item.refs.add(other.key)
                other.referrers.add(item.key)
    return items


class AssignTest(unittest.TestCase):
    def test_owner_folders_root_data_and_shared(self) -> None:
        items = make_items(
            ("Content", "shooter3d/maps/range.scene.xml", f"{P}/materials/shared.material {P}/shooter3d/prefabs/gun.prefab.xml"),
            ("Content", "fighting/maps/ring.scene.xml", f"{P}/materials/shared.material {P}/shooter3d/prefabs/gun.prefab.xml"),
            ("Content", "shooter3d/prefabs/gun.prefab.xml", f"{P}/shooter3d/materials/metal.material"),
            ("Content", "shooter3d/materials/metal.material", None),
            ("Content", "materials/shared.material", None),
            ("Content", "kitdemo_tactics/maps/kitdemo_tactics.scene.xml", None),
            ("Content", "localplayers/maps/localplayers.scene.xml", None),
            ("Content", "data/tags.xml", None),
            ("Content", "minigames/cardtable.minigame.xml", f'map="{P}/fighting/maps/ring.scene.xml"'),
            ("Content", "automation/fog.scenario.xml", f'<Scenario name="game.playground.fog"><Launch value="{P}/testbed/maps/fog.scene.xml"/>'),
            ("Content", "automation/golden/game.playground.fog.shot.dx12.ppm", None),
            ("Content", "testbed/maps/fog.scene.xml", None),
            ("Content", "playground.pack.xml", None),
        )
        pack, issues = assign_packs(items, {})
        self.assertEqual(issues, [])
        get = lambda sub: pack[f"Content/{P}/{sub}"]   # noqa: E731
        self.assertEqual(get("materials/shared.material"), COMMON)            # 두 게임이 쓴다
        self.assertEqual(get("shooter3d/prefabs/gun.prefab.xml"), COMMON)    # 다른 게임이 쓴다
        self.assertEqual(get("shooter3d/materials/metal.material"), COMMON)  # common 이 가리킨다
        self.assertEqual(get("kitdemo_tactics/maps/kitdemo_tactics.scene.xml"), "kitdemos")
        self.assertEqual(get("localplayers/maps/localplayers.scene.xml"), TESTBED)
        self.assertEqual(get("data/tags.xml"), HUB)
        self.assertEqual(get("minigames/cardtable.minigame.xml"), "fighting")
        self.assertEqual(get("automation/fog.scenario.xml"), TESTBED)
        self.assertEqual(get("automation/golden/game.playground.fog.shot.dx12.ppm"), TESTBED)
        self.assertEqual(get("playground.pack.xml"), HUB)

    def test_new_rel(self) -> None:
        self.assertEqual(make_new_rel(f"{P}/shooter3d/maps/a.scene.xml", "shooter3d"), "game/shooter3d/maps/a.scene.xml")
        self.assertEqual(make_new_rel(f"{P}/kitdemo_tactics/maps/a.scene.xml", "kitdemos"), "game/kitdemos/maps/a.scene.xml")
        self.assertEqual(make_new_rel(f"{P}/materials/x.material", COMMON), "common/materials/x.material")
        self.assertEqual(make_new_rel(f"{P}/starskirmish/data/units.xml", COMMON), "common/data/units.xml")
        self.assertEqual(make_new_rel(f"{P}/playground.pack.xml", HUB), "game/hub/hub.pack.xml")


class RewriteTest(unittest.TestCase):
    MAPS = PathMaps.make(
        {f"{P}/testbed/maps/fog.scene.xml": "game/testbed/maps/fog.scene.xml", f"{P}/testbed/maps/boat.scene.xml": "game/testbed/maps/boat.scene.xml",
         f"{P}/materials/a.material": "common/materials/a.material", f"{P}/materials/b.material": "game/hub/materials/b.material",
         f"{P}/shooter3d/maps/range.scene.xml": "game/shooter3d/maps/range.scene.xml"},
        {f"{P}/starskirmish/models/crater.glb": "common/models/crater.glb"})

    def test_files_folders_raw_imported(self) -> None:
        text = (f'value="{P}/testbed/maps/fog.scene.xml" dir="Content/{P}/testbed/maps/" raw="raw/{P}/starskirmish/models/crater.glb" '
                f'out="imported/{P}/starskirmish/models/crater.mesh" pack="{P}" other="mygame/playground/x" plural="game/playgrounds/x"')
        result = rewrite_text(text, self.MAPS)
        self.assertEqual(result.text, 'value="game/testbed/maps/fog.scene.xml" dir="Content/game/testbed/maps/" raw="raw/common/models/crater.glb" '
                                      'out="imported/common/models/crater.mesh" pack="game/hub" other="mygame/playground/x" plural="game/playgrounds/x"')
        self.assertEqual(result.estimated, [])

    def test_split_folder_and_missing_file_are_estimated(self) -> None:
        result = rewrite_text(f"{P}/materials/c.material {P}/shooter3d/data/missing.xml {P}/*/data/** {P}/maps/x.scene.xml {P}/redirects.xml", self.MAPS)
        self.assertEqual(result.text, "game/hub/materials/c.material game/shooter3d/data/missing.xml game/*/data/** game/hub/maps/x.scene.xml game/hub/redirects.xml")
        self.assertEqual(len(result.estimated), 3)   # shooter3d/ 는 폴더 표로 풀린다

    def test_hub_manifest_depends(self) -> None:
        text = '<ContentPack>\r\n  <Depends pack="common"/>\r\n  <Data kind="tags" asset="x"/>\r\n</ContentPack>\r\n'
        self.assertEqual(add_pack_dependencies(text, ["fighting", "testbed"]),
                         '<ContentPack>\r\n  <Depends pack="common"/>\r\n  <Depends pack="game/fighting"/>\r\n  <Depends pack="game/testbed"/>\r\n  <Data kind="tags" asset="x"/>\r\n</ContentPack>\r\n')


class LegacyOutputTest(unittest.TestCase):
    """`--clean-legacy-derived` 는 옛 자리 산출물 · 스탬프 꼴만 지울 것으로 보고, 사람이 적는 데이터 · 원본 · 손으로 쓰는 곁 파일은 남긴다."""

    def test_old_outputs_and_digest_files_are_removed(self) -> None:
        for path in ("Content/game/hub/models/nilecity/house.mesh", "Content/common/textures/rock.dds", "Content/common/heightfields/valley.heightfield",
                     "Content/common/visemes/line.visemes.xml", "Content/common/voice/import.stamp", "Content_Raw/common/models/import.stamp",
                     "Content_Raw/common/textures/import.astc.stamp"):
            self.assertTrue(is_old_output(path), path)

    def test_authored_data_sources_and_side_files_are_kept(self) -> None:
        for path in ("Content/common/data/items.xml", "Content/common/voice/line.wav", "Content_Raw/common/models/house.glb",
                     "Content/game/hub/models/hero/hero.bonelod.xml", "Content/game/hub/models/hero/hero.mirrortable.xml", "Derived/Imported/common/rock.dds"):
            self.assertFalse(is_old_output(path), path)


if __name__ == "__main__":
    unittest.main()
