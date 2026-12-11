"""
layer-grid 회귀 검사. 저장소의 격자 표 · 개발 폴더 표를 읽어 칸 판정이 설계(NEXT 0 절)와 맞는지 본다.

실행: py -3 -m unittest Scripts/lint/tests/test_layer_grid.py
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError, require_config  # noqa: E402
from lint.rules.layer_grid import DEV_FOLDERS_FILE, GRID_FILE, find_runtime_dev_roots, make_grid  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]


class LayerGridTest(unittest.TestCase):
    def setUp(self) -> None:
        self.dev_folders = require_config(ROOT / DEV_FOLDERS_FILE)
        self.grid = make_grid(require_config(ROOT / GRID_FILE), self.dev_folders, ROOT / GRID_FILE)

    def describe(self, relative: str) -> str:
        cell = self.grid.find_cell(relative)
        return self.grid.describe(cell) if cell is not None else ""

    def test_cells_follow_design(self) -> None:
        cases = {
            "Core/Math/Vec3.h": "Core.Runtime",
            "Programs/ReflectionParser/Main.cpp": "Core.Runtime",
            "Foundation/Network/Socket.h": "Foundation.Runtime",
            "Foundation/File/AsyncFileIOSubsystem.h": "Foundation.Runtime",
            "Core/File/FileUtil.h": "Core.Runtime",
            "Foundation/Reflection/TypeInfo.h": "Foundation.Runtime",
            "Engine/Module/ReflectionSubsystem.h": "Engine.Runtime",
            "Foundation/Object/GameObjectHandle.h": "Foundation.Runtime",
            "Engine/Scene/Dev/DevSceneStreamingAccess.h": "Engine.Dev",
            "Dev/Tools/Console/X.h": "Engine.Dev",
            "Editor/Panels/X.h": "Engine.Editor",
            "Dev/Game/Character/AI/Director/X.cpp": "Game.Dev",
            "Game/Framework/Runtime/Character/AI/Director/X.cpp": "Game.Runtime",
            "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Dev/X.cpp": "Game.Dev",
            "Game/Framework/Kits/Feature/World/Housing/Editor/X.cpp": "Game.Editor",
            "Game/Framework/Plugin/Editor/X.cpp": "Game.Editor",
            "Game/Samples/Hub/Dev/X.cpp": "Game.Dev",
            "Game/Samples/Hub/X.cpp": "Game.Runtime",
            "Host/ModuleAPI/ABI/X.h": "Host.Runtime",
            "Programs/OnlineLoadBot/Main.cpp": "Host.Dev",
        }
        self.assertEqual({path: self.describe(path) for path in cases}, cases)

    def test_dev_module_roots_are_not_runtime(self) -> None:
        self.assertEqual(find_runtime_dev_roots(self.grid, self.dev_folders), [])

    def test_unknown_name_stops(self) -> None:
        with self.assertRaises(ConfigError):
            make_grid({"heights": ["Core"], "kinds": ["Runtime"], "cell": {"Core": ["Core", "Dev"]}}, {}, Path(GRID_FILE))


if __name__ == "__main__":
    unittest.main()
