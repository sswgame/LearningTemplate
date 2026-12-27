"""
module-dependency 회귀 검사 — 모듈이 의존에 적지 않은 모듈의 헤더를 직접 include 하면(`DevFeature_Server_Economy` → `Game_Server_OnlineCore`) 잡는가.

실행: python -X utf8 Scripts/lint/tests/test_module_dependency.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.module_manifest import add_game_kit_dependencies  # noqa: E402
from lint.rules.module_dependency import extract_manifest, find_dependency_problems, find_includes, make_manifest  # noqa: E402

CORE_FOLDER = "Game/Framework/Kits/Feature/Online/OnlineCore/Server"
ECONOMY_FOLDER = "Game/Framework/Kits/Feature/Online/Economy/Server"
FEATURE_FOLDER = "Dev/Features/Economy/Server"


def _make_modules(feature_dependency: list[str]) -> list:
    return [make_manifest(f"Source/{CORE_FOLDER}/Game_Server_OnlineCore.module.json", "Game_Server_OnlineCore", "Kit", []),
            make_manifest(f"Source/{ECONOMY_FOLDER}/Game_Server_Economy.module.json", "Game_Server_Economy", "Kit", []),
            make_manifest(f"Source/{FEATURE_FOLDER}/DevFeature_Server_Economy.module.json", "DevFeature_Server_Economy", "DevFeature", feature_dependency)]


class ModuleDependencyTest(unittest.TestCase):
    includes = {f"Source/{FEATURE_FOLDER}/FakeReceipt.cpp": [[3, f"{CORE_FOLDER}/OnlineCore.h"], [4, f"{ECONOMY_FOLDER}/Economy.h"]]}

    def test_include_of_module_missing_from_dependency_is_reported(self) -> None:
        list_problem = find_dependency_problems(self.includes, _make_modules(["Game_Server_Economy"]))
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("FakeReceipt.cpp:3:", list_problem[0])
        self.assertIn("Game_Server_OnlineCore", list_problem[0])

    def test_listed_dependency_passes(self) -> None:
        self.assertEqual(find_dependency_problems(self.includes, _make_modules(["Game_Server_Economy", "Game_Server_OnlineCore"])), [])

    def test_dependency_of_dependency_is_not_enough(self) -> None:
        """의존이 의존하는 모듈의 헤더를 직접 include 하면 그 DLL 이 직접 import 한다 — 직접 목록에 적어야 한다."""
        list_module = _make_modules(["Game_Server_Economy"])
        list_module[1] = make_manifest(f"Source/{ECONOMY_FOLDER}/Game_Server_Economy.module.json", "Game_Server_Economy", "Kit", ["Game_Server_OnlineCore"])
        self.assertEqual(len(find_dependency_problems(self.includes, list_module)), 1)

    def test_file_outside_modules_is_not_checked(self) -> None:
        self.assertEqual(find_dependency_problems({"Source/Engine/X.cpp": [[1, f"{CORE_FOLDER}/OnlineCore.h"]]}, _make_modules([])), [])

    def test_find_includes_keeps_only_quoted_paths_with_folder(self) -> None:
        self.assertEqual(find_includes('#include "A/B.h"\n#include <vector>\n#include "Local.h"\n// #include "C/D.h"\n'), [[1, "A/B.h"]])

    def test_extract_manifest(self) -> None:
        self.assertEqual(extract_manifest("x", '{"_name": "A", "_kind": "Kit", "_listDependency": [{"_name": "B"}]}'), ["A", "Kit", ["B"], [], True])
        self.assertIsNone(extract_manifest("x", "{ broken"))

    def test_game_includes_kits_it_does_not_list(self) -> None:
        """게임 매니페스트에 적지 않은 키트 공유 모듈은 의존이다. 서버 짝과 `_bGameDependency: false` 인 키트는 아니다."""
        kit = "Game/Framework/Kits/Genre/Casual"
        list_module = add_game_kit_dependencies([
            make_manifest("Source/Game/Samples/Hub/SWGame.module.json", "SWGame", "Game", ["GameFramework"]),
            make_manifest(f"Source/{kit}/Rhythm/Game_Rhythm.module.json", "Game_Rhythm", "Kit", []),
            make_manifest(f"Source/{kit}/Solo/Game_Solo.module.json", *extract_manifest("x", '{"_name": "Game_Solo", "_kind": "Kit", "_bGameDependency": false}')),
            make_manifest(f"Source/{CORE_FOLDER}/Game_Server_OnlineCore.module.json", "Game_Server_OnlineCore", "Kit", [])])
        includes = {"Source/Game/Samples/Hub/Hub.cpp": [[1, f"{kit}/Rhythm/Chart.h"], [2, f"{kit}/Solo/Solo.h"], [3, f"{CORE_FOLDER}/OnlineCore.h"]]}
        list_problem = find_dependency_problems(includes, list_module)
        self.assertEqual([problem.split(":")[1] for problem in list_problem], ["2", "3"], list_problem)


if __name__ == "__main__":
    unittest.main()
