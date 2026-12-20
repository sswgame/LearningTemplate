"""
배포 패키지가 담는 팩 이름과 게임이 싣는 팩 목록(`read_pack_list`).

공통 사례(`Test/Unit/Engine/Serialization/Pack/ContentPackListCases.json`)는 C++ `ContentPackListTest.SharedCasesMatchThePythonTool` 이,
청크 목록 바이트 사례(`Test/Unit/Engine/Content/Pack/PackChunkManifestCases.json`)는 C++ `PackListBytesTest.ChunkManifestCasesMatchThePythonTool` 이 함께 읽는다.
실행: python -X utf8 Scripts/packaging/tests/test_pack_files.py. 임시 폴더에 프리셋 · 매니페스트를 만든다.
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
from common.project_constants import DIR_RUNTIME_GAME_PRESET  # noqa: E402
from packaging.pack_files import (BUILD_RECORD_FILE_NAME, CHUNK_MANIFEST_EXTENSION, PackageError, list_pack_name_of_game, make_manifest_path,  # noqa: E402
                                  read_chunk_manifest_pack_names, read_pack_list_manifests, select_staged_packs)

CASES_PATH = Path("Test/Unit/Engine/Serialization/Pack/ContentPackListCases.json")
CHUNK_CASES_PATH = Path("Test/Unit/Engine/Content/Pack/PackChunkManifestCases.json")


class PackFilesTest(unittest.TestCase):
    def test_game_pack_and_declared_game_dependencies(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / DIR_RUNTIME_GAME_PRESET).mkdir(parents=True)
            (root / DIR_RUNTIME_GAME_PRESET / "Sample.json").write_text('{ "_packRoot": "game/hub" }', encoding="utf-8")
            with self.assertRaises(ConfigError):   # 매니페스트가 없으면 함께 담을 팩을 모른다
                list_pack_name_of_game(root, "Sample", include_automation=False)
            for pack, text in (("game/hub", '<ContentPack><Depends pack="common"/><Depends pack="game/arena"/><Depends pack="game/testbed" automationOnly="true"/></ContentPack>'),
                               ("common", "<ContentPack/>"), ("game/arena", '<ContentPack><Depends pack="game/extra"/></ContentPack>'),
                               ("game/extra", "<ContentPack/>"), ("game/testbed", '<ContentPack automationOnly="true"/>')):
                make_manifest_path(root / "Content", pack).parent.mkdir(parents=True, exist_ok=True)
                make_manifest_path(root / "Content", pack).write_text(text, encoding="utf-8")
            # 배포 패키지는 자동화 전용 팩(testbed)을 빼고, 의존을 따라 닿는 팩(arena 가 적은 extra)도 담는다.
            self.assertEqual(list_pack_name_of_game(root, "Sample", include_automation=False), ["engine.pack", "common.pack", "game_hub.pack", "game_arena.pack", "game_extra.pack"])
            self.assertEqual(list_pack_name_of_game(root, "Sample", include_automation=True),
                             ["engine.pack", "common.pack", "game_hub.pack", "game_arena.pack", "game_testbed.pack", "game_extra.pack"])
            # 패키지는 고른 팩 · 그 도메인의 청크 목록과 빌드 기록을 싣는다. 빌드 기록이 없으면 나중의 패치가 설치된 빌드를 몰라 멈춘다.
            pack_dir = root / "Packs"
            pack_dir.mkdir()
            for name in ("engine.pack", "common.pack", "game_hub.pack", "game_arena.pack", "game_extra.pack", "game_other.pack", f"game_hub{CHUNK_MANIFEST_EXTENSION}"):
                (pack_dir / name).write_bytes(b"x")
            with self.assertRaises(PackageError):
                select_staged_packs(root, pack_dir, "Sample", include_automation=False)
            (pack_dir / BUILD_RECORD_FILE_NAME).write_bytes(b"x")
            self.assertEqual([path.name for path in select_staged_packs(root, pack_dir, "Sample", include_automation=False)],
                             ["engine.pack", "common.pack", "game_hub.pack", "game_arena.pack", "game_extra.pack", f"game_hub{CHUNK_MANIFEST_EXTENSION}", BUILD_RECORD_FILE_NAME])

    def test_shared_cases_match_the_cpp_list(self) -> None:
        document = json.loads((get_project_root() / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(case=case["_name"]), tempfile.TemporaryDirectory() as folder:
                content_root = Path(folder)
                for manifest in case["_listManifest"]:
                    path = make_manifest_path(content_root, manifest["_pack"])
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(manifest["_text"], encoding="utf-8")
                if case.get("_bError", False):
                    with self.assertRaises(ConfigError):
                        read_pack_list_manifests(content_root, case["_game"])
                    continue
                list_pack = read_pack_list_manifests(content_root, case["_game"])
                self.assertEqual([pack for pack, _ in list_pack], case["_listPack"])
                self.assertEqual([pack for pack, manifest in list_pack if manifest.automation_only], case["_listAutomationOnly"])

    def test_chunk_manifest_cases_match_the_cpp_reader(self) -> None:
        document = json.loads((get_project_root() / CHUNK_CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(case=case["_name"]):
                data = bytes.fromhex("".join(case["_listHex"]))
                if case.get("_bError", False):
                    with self.assertRaises(PackageError):
                        read_chunk_manifest_pack_names(data, case["_name"])
                    continue
                self.assertEqual(read_chunk_manifest_pack_names(data, case["_name"]), case["_listPack"])


if __name__ == "__main__":
    unittest.main()
