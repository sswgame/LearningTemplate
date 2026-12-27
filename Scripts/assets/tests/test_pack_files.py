"""
배포 패키지가 담는 팩 이름과 게임이 싣는 팩 목록(`read_pack_list`).

공통 사례(`Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json`)는 C++ `ContentPackListTest.SharedCasesMatchThePythonTool` 이 함께 읽는다.
실행: python -X utf8 Scripts/assets/tests/test_pack_files.py. 임시 폴더에 프리셋 · 매니페스트를 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.project_constants import DIR_RUNTIME_GAME_PRESET, GAME_NAME  # noqa: E402
from common.key_tables import ScriptMember  # noqa: E402
from assets.pack_files import (BUILD_RECORD_FILE_NAME, PackageError, list_pack_name_of_game, make_manifest_path, read_pack_list_manifests,  # noqa: E402
                                  select_staged_packs)

CASES_PATH = Path("Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json")


class PackFilesTest(unittest.TestCase):
    def test_game_pack_and_declared_game_dependencies(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / DIR_RUNTIME_GAME_PRESET).mkdir(parents=True)
            (root / DIR_RUNTIME_GAME_PRESET / "Sample.json").write_text(json.dumps({ScriptMember.GameConfig._packRoot: "game"}), encoding="utf-8")
            # 게임 팩과 DLC 는 그 게임의 폴더에서 찾는다 — 빌드가 고른 게임의 폴더가 아니다.
            self.assertEqual(make_manifest_path(root, "Sample", "game").relative_to(root).as_posix(), "Content/game/sample/resource/game.pack.xml")
            self.assertEqual(make_manifest_path(root, "Sample", "dlc/arena").relative_to(root).as_posix(), "Content/game/sample/dlc/arena/resource/arena.pack.xml")
            self.assertEqual(make_manifest_path(root, "Sample", "dev/common").relative_to(root).as_posix(), "Content/common/dev/common.pack.xml")
            with self.assertRaises(ConfigError):   # 매니페스트가 없으면 함께 담을 팩을 모른다
                list_pack_name_of_game(root, "Sample", include_automation=False)
            for pack, text in (("game", '<ContentPack><Depends pack="common"/><Depends pack="dev/game" automationOnly="true"/></ContentPack>'),
                               ("common", "<ContentPack/>"), ("dev/game", '<ContentPack automationOnly="true"/>'), ("dlc/arena", '<ContentPack dlcAppID="10"/>')):
                make_manifest_path(root, "Sample", pack).parent.mkdir(parents=True, exist_ok=True)
                make_manifest_path(root, "Sample", pack).write_text(text, encoding="utf-8")
            # 배포 패키지는 자동화 전용 팩(dev/game)과 따로 파는 DLC 팩(arena)을 뺀다.
            list_base = ["engine/engine.pack", "common/common.pack", "game/game.pack"]
            self.assertEqual(list_pack_name_of_game(root, "Sample", include_automation=False), list_base)
            self.assertEqual(list_pack_name_of_game(root, "Sample", include_automation=True), [*list_base, "dev/dev_game.pack"])
            # 패키지는 고른 팩 · 그 형제 팩(도메인 폴더와 chunks/)과 빌드 기록을 싣는다. 빌드 기록이 없으면 나중의 패치가 설치된 빌드를 몰라 멈춘다.
            pack_dir = root / "Packs"
            list_sibling = ["game/game.1.pack", "chunks/game.map_a.0.pack"]
            for name in (*list_base, *list_sibling, "dlc/dlc_arena.pack", "chunks/dlc_arena.map_a.0.pack"):
                (pack_dir / name).parent.mkdir(parents=True, exist_ok=True)
                (pack_dir / name).write_bytes(b"x")
            with self.assertRaises(PackageError):
                select_staged_packs(root, pack_dir, "Sample", include_automation=False)
            (pack_dir / BUILD_RECORD_FILE_NAME).write_bytes(b"x")
            self.assertEqual([path.relative_to(pack_dir).as_posix() for path in select_staged_packs(root, pack_dir, "Sample", include_automation=False)],
                             [*list_base, *list_sibling, BUILD_RECORD_FILE_NAME])

    def test_shared_cases_match_the_cpp_list(self) -> None:
        document = json.loads((get_project_root() / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(case=case["_name"]), tempfile.TemporaryDirectory() as folder:
                project_root = Path(folder)
                for manifest in case["_listManifest"]:
                    path = make_manifest_path(project_root, GAME_NAME, manifest["_pack"])
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(manifest["_text"], encoding="utf-8")
                if case.get("_bError", False):
                    with self.assertRaises(ConfigError):
                        read_pack_list_manifests(project_root, GAME_NAME, case["_game"])
                    continue
                list_pack = read_pack_list_manifests(project_root, GAME_NAME, case["_game"])
                self.assertEqual([pack for pack, _ in list_pack], case["_listPack"])
                self.assertEqual([pack for pack, manifest in list_pack if manifest.automation_only], case["_listAutomationOnly"])


if __name__ == "__main__":
    unittest.main()
