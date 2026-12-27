"""
create-kit 회귀 검사 — 뼈대의 파일 자리 · 매니페스트 의존 · 이름 바꿔 넣기, 카탈로그 키 표 줄, 만들 수 없는 요청의 거절.

실행: python -X utf8 Scripts/source_edit/tests/test_create_kit.py (CTest `Scripts.CreateKit`). 저장소에 쓰지 않는다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_paths import get_project_root  # noqa: E402
from source_edit.tests.kit_skeleton_checks import find_naming_problems, find_problems, find_split_namespace_files  # noqa: E402
from source_edit.create_kit import KIT_ROOT, REFERENCE_TABLE, add_reference_rows, describe_invalid_request, make_files, make_plan  # noqa: E402

GROUP = "Feature/World"


class NewKitTest(unittest.TestCase):
    def setUp(self) -> None:
        self._files = make_files("ZzFishing", GROUP)

    def test_manifests_name_the_kit_and_its_editor_extension(self) -> None:
        kit = json.loads(self._files["Game_ZzFishing.module.json"])
        self.assertEqual((kit["_kind"], kit["_listTarget"]), ("Kit", ["Client", "Server"]))
        extension = json.loads(self._files["Editor/Game_EditorPlugin_ZzFishing.module.json"])
        self.assertEqual(extension["_listConfiguration"], ["Dev"])
        self.assertEqual([row["_name"] for row in extension["_listDependency"]], ["EditorModule", "Game_ZzFishing"])
        self.assertEqual([relative for relative in self._files if relative.endswith("CMakeLists.txt")], [])   # 타깃은 매니페스트로 만든다(`sw_add_modules_of_kind`)

    def test_includes_inside_the_kit_point_at_written_files(self) -> None:
        prefix = f'#include "Game/Framework/Kits/{GROUP}/ZzFishing/'
        for relative, text in self._files.items():
            for line in text.splitlines():
                if line.startswith(prefix):
                    self.assertIn(line[len(prefix):].rstrip('"'), self._files, relative)

    def test_code_uses_only_names_the_repository_has(self) -> None:
        set_own = {"getEntry", "findEntry", "getEntries", "hasEntry", "validateEntries", "ReadsEntriesAndRejectsDuplicates", "applyPlayerDamage", "getPlayerHealthRatio"}
        self.assertEqual(find_problems(self._files, f"Game/Framework/Kits/{GROUP}/ZzFishing", "ZzFishing", set_own), [])

    def test_skeleton_passes_the_naming_lint(self) -> None:
        self.assertEqual(find_naming_problems(self._files, f"{KIT_ROOT}/{GROUP}/ZzFishing", "ZzFishing"), [])
        bad = dict(self._files, **{"ZzFishingWatch.h": "struct LiveReloadWatch {};\n"})   # 음성 대조: 금지 구절을 넣으면 잡는다
        self.assertEqual(len(find_naming_problems(bad, f"{KIT_ROOT}/{GROUP}/ZzFishing", "ZzFishing")), 1)

    def test_each_file_has_one_namespace_sw(self) -> None:
        self.assertEqual(find_split_namespace_files(self._files), [])

    def test_game_mode_uses_the_runtime_types(self) -> None:
        game_mode = self._files["Component/ZzFishingGameModeComponent.cpp"]
        for expected in ("finishMatch( MatchResult::Lose )", "TeamAttitudeInfo::isHostileTeam(", "DepletionUtil::take(", "DepletionUtil::ratio("):
            self.assertIn(expected, game_mode)
        self.assertIn("public MatchGameModeComponent", self._files["Component/ZzFishingGameModeComponent.h"])

    def test_no_placeholder_is_left(self) -> None:
        for relative, text in self._files.items():
            self.assertNotIn("{name}", text, relative)
            self.assertEqual(text.count("{"), text.count("}"), relative)

    def test_reference_rows_are_added_once(self) -> None:
        table = (get_project_root() / REFERENCE_TABLE).read_bytes().decode("utf-8")
        added = add_reference_rows(table, "ZzFishing")
        self.assertIn('<CatalogKey tag="ZzFishingDef" catalog="ZzFishingCatalog" entry="Entry"/>', added)
        self.assertIn('<Field owner="ZzFishingComponent" field="_entry" tag="ZzFishingDef"/>', added)
        self.assertNotIn('<Cooked root="ZzFishingCatalog"', added)   # 프레임 루트는 선언에서 구워진다 — 표에 다시 적으면 겹친 줄이라 표가 읽히지 않는다
        self.assertIn('static constexpr const utf8* kXMLRootName = "ZzFishingCatalog";', self._files["ZzFishingCatalog.h"])
        self.assertEqual(add_reference_rows(added, "ZzFishing"), added)
        with self.assertRaises(RuntimeError):
            add_reference_rows("<Other/>", "ZzFishing")

    def test_plan_picks_the_skeleton_by_group(self) -> None:
        root = get_project_root()
        plan = make_plan(root, "ZzFishing", GROUP)
        self.assertIn(f"{KIT_ROOT}/{GROUP}/ZzFishing/Game_ZzFishing.module.json", plan.map_file)
        self.assertEqual([row[0] for row in plan.list_table], [REFERENCE_TABLE])
        online = make_plan(root, "ZzGuildHall", "Feature/Online")
        self.assertIn(f"{KIT_ROOT}/Feature/Online/ZzGuildHall/Server/Game_Server_ZzGuildHall.module.json", online.map_file)
        test_root = f"Test/Unit/{KIT_ROOT[len('Source/'):]}"   # 테스트는 키트 경로를 비춘 Test/Unit 아래다
        self.assertIn(f"{test_root}/{GROUP}/ZzFishing/TestZzFishingCatalog.cpp", plan.map_file)
        self.assertIn(f"{test_root}/Feature/Online/ZzGuildHall/Server/TestZzGuildHallService.cpp", online.map_file)
        self.assertFalse(any("/Tests/" in path for path in [*plan.map_file, *online.map_file]))
        self.assertEqual(len(online.list_table), 2)
        self.assertTrue(all(text != new_text for _, text, new_text in online.list_table))

    def test_invalid_requests_are_refused(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for group in (GROUP, "Feature/Online"):
                (root / KIT_ROOT / group).mkdir(parents=True)
            self.assertIsNone(describe_invalid_request(root, "ZzFishing", GROUP))
            self.assertIn("PascalCase", describe_invalid_request(root, "fishing", GROUP) or "")
            self.assertIn("group folder", describe_invalid_request(root, "ZzFishing", "Feature/Nowhere") or "")
            self.assertIn("group folder", describe_invalid_request(root, "ZzFishing", "Feature/../Feature") or "")
            self.assertIsNone(describe_invalid_request(root, "ZzFishing", "Feature/Online"))   # 온라인 묶음은 온라인 뼈대의 검사를 지난다
            (root / KIT_ROOT / GROUP / "Other").mkdir()
            (root / KIT_ROOT / GROUP / "Other" / "Game_ZzFishing.module.json").write_text("{}", encoding="utf-8")
            self.assertIn("already exists", describe_invalid_request(root, "ZzFishing", GROUP) or "")


if __name__ == "__main__":
    unittest.main()
