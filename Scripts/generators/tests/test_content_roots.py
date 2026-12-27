"""
콘텐츠 배치 표 검사 — 저장소 표가 종류 순서로 읽히고, 에셋 id 와 디스크 자리가 서로 되돌아오며(도메인이 아닌 id · 종류 폴더 밖 경로는 자리가 없다), 게임마다 배치가 하나이고 게임 목록은 프리셋 폴더에서 나오며, 종류가 빠지거나 겹친 표 · 이름이 겹치는 표는 오류이고, 생성 글이 줄마다 매크로 줄을 낸다. 도메인 역할 표는 역할 순서로 읽히고 _parent 를 따라 이름을 잇는다. 역할이 빠지거나 겹치거나 이름 모양이 틀리거나 이름이 겹치면 오류다.

실행: python -X utf8 Scripts/generators/tests/test_content_roots.py. 잘못된 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.content_layout import (AUTHORED, DEVELOPMENT, KINDS, ROLES, SOURCE, ContentLayout, find_layout_of, list_content_layouts, list_game_names,  # noqa: E402
                                   load_content_layout, load_domain_roles)
from common.fixture_files import write_fixture_json  # noqa: E402
from common.project_constants import CONTENT_FOLDERS_FILE, DIR_RUNTIME_GAME_PRESET, GAME_NAME  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.content_roots import make_header_text  # noqa: E402

GOOD_KINDS = [{"_folder": "raw", "_kind": "source", "_domain": "raw"}, {"_folder": "resource", "_kind": "authored", "_domain": ""},
              {"_folder": "dev", "_kind": "development", "_domain": "dev"}]
GOOD_DOMAINS = [{"_domain": "engine", "_bPerGame": False}, {"_domain": "game", "_bPerGame": True, "_dlcFolder": "dlc"}]
GOOD_ROLES = [{"_role": "Scratch", "_domain": "work"}, {"_role": "ImportScratch", "_parent": "Scratch", "_domain": "import"},
              {"_role": "Automation", "_domain": "kept"}, {"_role": "Autosave", "_domain": "recover"}, {"_role": "ScenarioFixture", "_domain": "testdata"}]
GAME_FOLDER = f"Content/game/{GAME_NAME.lower()}"


class ContentRootsTest(unittest.TestCase):
    def _write(self, folder: str, kind_rows: object, domain_rows: object, role_rows: object) -> Path:
        write_fixture_json(Path(folder) / CONTENT_FOLDERS_FILE, {"_comment": "테스트 표", "_contentFolder": "Content", "_kindFolders": kind_rows, "_domains": domain_rows, "_domainRoles": role_rows})
        return Path(folder)

    def _load(self, kind_rows: object = GOOD_KINDS, domain_rows: object = GOOD_DOMAINS) -> ContentLayout:
        with tempfile.TemporaryDirectory() as folder:
            return load_content_layout(self._write(folder, kind_rows, domain_rows, GOOD_ROLES))

    def _load_roles(self, role_rows: object) -> dict[str, str]:
        with tempfile.TemporaryDirectory() as folder:
            return load_domain_roles(self._write(folder, GOOD_KINDS, GOOD_DOMAINS, role_rows))

    def test_repository_table_loads(self) -> None:
        layout = load_content_layout(get_project_root())
        self.assertEqual(list(KINDS), [kind.kind for kind in layout.kinds])
        self.assertEqual("", layout.kinds[0].domain)
        self.assertEqual(list(ROLES), list(load_domain_roles(get_project_root())))

    def test_asset_id_and_path_round_trip(self) -> None:
        layout = self._load()
        for asset_id, path, kind in (("engine/maps/a.xml", "Content/engine/resource/maps/a.xml", AUTHORED), ("engine", "Content/engine/resource", AUTHORED),
                                     ("raw/engine/textures/a.png", "Content/engine/raw/textures/a.png", SOURCE), ("dev/engine", "Content/engine/dev", DEVELOPMENT),
                                     ("raw/dev/engine/textures/a.png", "Content/engine/raw/dev/textures/a.png", SOURCE), ("game/maps/a.xml", f"{GAME_FOLDER}/resource/maps/a.xml", AUTHORED),
                                     ("dev/game/automation/x/a.scenario.xml", f"{GAME_FOLDER}/dev/automation/x/a.scenario.xml", DEVELOPMENT),
                                     ("dlc/snow/maps/a.xml", f"{GAME_FOLDER}/dlc/snow/resource/maps/a.xml", AUTHORED), ("raw/dlc/snow/a.png", f"{GAME_FOLDER}/dlc/snow/raw/a.png", SOURCE)):
            with self.subTest(asset_id):
                self.assertEqual(path, layout.make_content_path(asset_id))
                self.assertEqual(asset_id, layout.find_asset_id(path))
                self.assertEqual(kind, layout.find_path_kind(path))

    def test_text_without_a_place(self) -> None:
        layout = self._load()
        for asset_id in ("maps/a.xml", "dev/maps/a.xml", "dev", "raw", "dlc", "dlc/", "work/a.xml", ""):
            with self.subTest(asset_id), self.assertRaises(ValueError):
                layout.make_content_path(asset_id)
        for path in ("Content/engine/maps/a.xml", "Content/engine", "Content/other/resource/a.xml", "Content/game/othergame/resource/a.xml", "Config/a.json", "Content"):
            with self.subTest(path):
                self.assertIsNone(layout.find_asset_id(path))

    def test_each_game_has_its_own_layout(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = self._write(folder, GOOD_KINDS, GOOD_DOMAINS, GOOD_ROLES)
            for name in ("Beta", "Alpha"):
                write_fixture_json(root / DIR_RUNTIME_GAME_PRESET / f"{name}.json", {})
            self.assertEqual(("Alpha", "Beta"), list_game_names(root))
            alpha, beta = list_content_layouts(root)
        self.assertEqual("Content/game/alpha/resource/maps/a.xml", alpha.make_content_path("game/maps/a.xml"))
        self.assertEqual("Content/game/beta/dlc/snow/raw/a.png", beta.make_content_path("raw/dlc/snow/a.png"))
        self.assertEqual("Content/engine/resource/a.xml", beta.make_content_path("engine/a.xml"))
        self.assertIsNone(alpha.find_asset_id("Content/game/beta/resource/maps/a.xml"))   # 다른 게임의 폴더는 이 게임의 id 가 아니다
        self.assertEqual((beta, "dlc/snow/maps/a.xml"), find_layout_of("Content/game/beta/dlc/snow/resource/maps/a.xml", (alpha, beta)))
        self.assertEqual((alpha, "engine/a.xml"), find_layout_of("Content/engine/resource/a.xml", (alpha, beta)))
        self.assertIsNone(find_layout_of("Content/game/gamma/resource/a.xml", (alpha, beta)))   # 프리셋 없는 폴더는 게임이 아니다
        self.assertIn(GAME_NAME, list_game_names(get_project_root()))

    def test_header_has_every_table(self) -> None:
        text = make_header_text(self._load(), self._load_roles(GOOD_ROLES))
        for line in ('    X( Source, "raw", "raw" )', '    X( Authored, "resource", "" )', f'    X( "game", "game/{GAME_NAME.lower()}" )', f'SW_CONTENT_DLC_FOLDER "game/{GAME_NAME.lower()}/dlc"', '    X( ImportScratch, "work/import" )'):
            self.assertIn(line, text)

    def test_roles_come_in_role_order_and_follow_parent(self) -> None:
        names = self._load_roles(list(reversed(GOOD_ROLES)))
        self.assertEqual(list(ROLES), list(names))
        self.assertEqual({"Scratch": "work", "ImportSource": "raw", "ImportScratch": "work/import", "Automation": "kept", "Autosave": "recover",
                          "ScenarioFixture": "testdata"}, names)

    def test_bad_role_rows_are_errors(self) -> None:
        for role_rows in (GOOD_ROLES[1:], GOOD_ROLES + [GOOD_ROLES[0]], GOOD_ROLES + [{"_role": "ImportSource", "_domain": "src"}],
                          [{**GOOD_ROLES[0], "_domain": "Work"}, *GOOD_ROLES[1:]], [{**GOOD_ROLES[0], "_domain": "a/b"}, *GOOD_ROLES[1:]],
                          [GOOD_ROLES[0], {**GOOD_ROLES[1], "_parent": "Nothing"}, *GOOD_ROLES[2:]], [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "kept"}, *GOOD_ROLES[4:]],
                          [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "raw"}, *GOOD_ROLES[4:]], [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "engine"}, *GOOD_ROLES[4:]],
                          [{**GOOD_ROLES[0], "_extra": "x"}, *GOOD_ROLES[1:]], {"Scratch": "work"}):
            with self.assertRaises(ConfigError, msg=str(role_rows)):
                self._load_roles(role_rows)

    def test_bad_layout_rows_are_errors(self) -> None:
        raw, resource, dev = GOOD_KINDS
        engine, game = GOOD_DOMAINS
        for kind_rows in (GOOD_KINDS[:2], [*GOOD_KINDS, raw], [raw, {**resource, "_domain": "content"}, dev], [{**raw, "_domain": ""}, resource, dev], [{**raw, "_folder": "raw/x"}, resource, dev],
                          [{**raw, "_domain": "Raw"}, resource, dev], [raw, resource, {**dev, "_domain": "raw"}], [raw, resource, {**dev, "_folder": "raw"}],
                          [*GOOD_KINDS, {"_folder": "derived", "_kind": "derived", "_domain": "imported"}], {"resource": ""}):
            with self.assertRaises(ConfigError, msg=str(kind_rows)):
                self._load(kind_rows=kind_rows)
        for domain_rows in ([engine], [engine, engine, game], [engine, game, {**game, "_domain": "other"}], [engine, {**game, "_dlcFolder": "engine"}], [{**engine, "_dlcFolder": "dlc"}, game],
                            [{**engine, "_domain": "dev"}, game], [engine, {"_domain": "game", "_bPerGame": True}], {"engine": ""}):
            with self.assertRaises(ConfigError, msg=str(domain_rows)):
                self._load(domain_rows=domain_rows)


if __name__ == "__main__":
    unittest.main()
