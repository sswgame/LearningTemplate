"""
배포 패키지가 담는 팩 이름 — 게임 프리셋의 팩과 그 팩 매니페스트가 의존으로 적은 게임 팩.

실행: python -X utf8 Scripts/package/tests/test_pack_files.py. 임시 폴더에 프리셋 · 매니페스트를 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.project_constants import DIR_RUNTIME_GAME_PRESET  # noqa: E402
from package.pack_files import list_pack_name_of_game  # noqa: E402


class PackFilesTest(unittest.TestCase):
    def test_game_pack_and_declared_game_dependencies(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / DIR_RUNTIME_GAME_PRESET).mkdir(parents=True)
            (root / DIR_RUNTIME_GAME_PRESET / "Sample.json").write_text('{ "_packRoot": "game/hub" }', encoding="utf-8")
            with self.assertRaises(ConfigError):   # 매니페스트가 없으면 함께 담을 팩을 모른다
                list_pack_name_of_game(root, "Sample")
            (root / "Content/game/hub").mkdir(parents=True)
            (root / "Content/game/hub/hub.pack.xml").write_text('<ContentPack><Depends pack="common"/><Depends pack="game/Arena"/><Depends pack="game/testbed"/></ContentPack>',
                                                                encoding="utf-8")
            self.assertEqual(list_pack_name_of_game(root, "Sample"), ["engine.pack", "common.pack", "game_hub.pack", "game_arena.pack", "game_testbed.pack"])


if __name__ == "__main__":
    unittest.main()
