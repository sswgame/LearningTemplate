"""
모듈 층 표 회귀 검사 — 실제 `Config/Rules/Layers/EngineLayers.toml` 로 층을 매긴다. 포괄 키가 없는 `Engine/Automation` 뿌리에 더한 파일은
표에 없는 파일이라 configure 오류이고(기능의 감시 값 · 조건은 주인 폴더에서 등록한다), 가장 긴 키가 이긴다.
없는 파일을 가리키는 [layer] 줄도 configure 오류다(옮긴 파일의 줄이 남아 통합 구성이 선 자리). 실제 표 셋(Engine · GameFramework · Editor)을
configure 와 같은 생성기로 돌려 지금 저장소에서 서는지도 본다.

실행: python -X utf8 Scripts/generators/tests/test_module_layer_guards.py (CTest `Scripts.ModuleLayerGuards`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from generators.generator_output import GeneratorError  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.editor_layer_guards import generate_editor_layer_guards  # noqa: E402
from common.layer_table import EDITOR_ROOT_LAYER, MODULE_ROOT_FOLDER, find_core_layer, find_layer, get_editor_layer_name, read_layer_table  # noqa: E402
from generators.module_layer_guards import LIST_LAYER_TABLE, assign_layers, generate_core_layer_guards, require_no_stale_keys, generate_module_layer_guards  # noqa: E402


class EngineLayerTableTest(unittest.TestCase):
    def setUp(self) -> None:
        self._map_layer = read_layer_table("Engine")["layer"]

    def _assign(self, *list_relative: str) -> dict[str, int]:
        return assign_layers(self._map_layer, list_relative, "EngineLayers.toml", "Engine")

    def _assign_existing(self, *list_relative: str) -> dict[str, int]:
        """실제 파일로 층을 매긴다. 개명 도구는 모듈 기준 경로 글을 못 고치므로, 옮긴 파일의 낡은 이름이 엉뚱한 층 대조로 지지 않고 여기서 먼저 진다."""
        root_dir = get_project_root() / "Source" / MODULE_ROOT_FOLDER["Engine"]
        self.assertEqual([relative for relative in list_relative if not (root_dir / relative).is_file()], [], "테스트가 가리키는 파일이 없다 — 옮긴 이름으로 고친다")
        return self._assign(*list_relative)

    def test_file_added_to_automation_root_stays_below_features(self) -> None:
        """감시 값 등록이 뿌리에 쌓여 렌더 감시 값을 끌어 전용 서버 빌드가 깨졌다 — 뿌리 파일도 기능 단(6~) · 렌더러보다 아래 층이라 include 가 가드에 걸린다."""
        for relative in ("Automation/AutomationNewWatches.cpp", "Automation/AutomationNewUtil.h", "Automation/Client/AutomationNewWatches.cpp"):
            with self.subTest(relative=relative):
                self.assertLess(self._assign(relative)[relative], self._map_layer["Visual"])

    def test_folder_key_covers_files_below(self) -> None:
        layers = self._assign_existing("Automation/Watch/AutomationWatchValue.h", "Automation/Scenario/AutomationReadiness.h", "Base/Module/EngineABIDigest.h",
                                       "Base/Module/EngineABIDigest.cpp")
        self.assertEqual(layers, {"Automation/Watch/AutomationWatchValue.h": 5, "Automation/Scenario/AutomationReadiness.h": 5, "Base/Module/EngineABIDigest.h": 0,
                                 "Base/Module/EngineABIDigest.cpp": 0})

    def test_row_naming_a_missing_file_is_configure_error(self) -> None:
        root_dir = get_project_root() / "Source" / MODULE_ROOT_FOLDER["Engine"]
        map_layer = dict(self._map_layer)
        map_layer["Input/NoSuchMovedFile.cpp"] = 5
        with self.assertRaises(GeneratorError) as context:
            require_no_stale_keys(map_layer, (root_dir,), "EngineLayers.toml")
        self.assertIn("Input/NoSuchMovedFile.cpp", str(context.exception))
        require_no_stale_keys(self._map_layer, (root_dir,), "EngineLayers.toml")   # 지금 표에는 낡은 줄이 없다

    def test_test_file_key_resolves_in_unit_test_mirror(self) -> None:
        """위 층을 픽스처로 쓰는 테스트는 짝(`Test/Unit/<모듈 폴더>`)에만 있는 파일 키로 층을 올린다."""
        project_root = get_project_root()
        map_layer = dict(read_layer_table("GameFramework")["layer"])
        key = "Base/Save/Local/TestLocalStore.cpp"
        self.assertEqual(map_layer.get(key), 1)
        source_dir = project_root / "Source" / MODULE_ROOT_FOLDER["GameFramework"]
        with self.assertRaises(GeneratorError):
            require_no_stale_keys({key: 1}, (source_dir,), "GameFrameworkLayers.toml")
        require_no_stale_keys(map_layer, (source_dir, project_root / "Test" / "Unit" / MODULE_ROOT_FOLDER["GameFramework"]), "GameFrameworkLayers.toml")


class LayerLookupTest(unittest.TestCase):
    """생성기와 린트(`layers`)가 함께 쓰는 판정(`common/layer_table.py`)."""

    def test_longest_key_and_folder_boundary(self) -> None:
        map_layer = {"A": 1, "A/Low": 0, "A/Low/x.h": 3}
        self.assertEqual(find_layer(map_layer, "A/y.h"), 1)
        self.assertEqual(find_layer(map_layer, "A/Low/y.h"), 0)
        self.assertEqual(find_layer(map_layer, "A/Low/x.h"), 3)
        self.assertIsNone(find_layer(map_layer, "AB/y.h"))

    def test_editor_layer_name(self) -> None:
        self.assertEqual(get_editor_layer_name("x.h"), EDITOR_ROOT_LAYER)
        self.assertEqual(get_editor_layer_name("Common/x.h"), "Common")
        self.assertEqual(get_editor_layer_name("Common/GUI/Theme/x.h"), "Common/GUI")
        self.assertEqual(get_editor_layer_name("Panels/Profiler/x.h"), "Panels")

    def test_core_tests_and_root_sources_take_the_top_layer(self) -> None:
        map_layer = {"Base": 0, "Log": 5, "Log/Backend": 11, "Network": 12}
        self.assertEqual(find_core_layer(map_layer, "Log/Backend/AsyncLogBackend.cpp", True), 11)
        self.assertEqual(find_core_layer(map_layer, "CoreTests.cpp", True), 12)
        self.assertIsNone(find_core_layer(map_layer, "CoreMinimal.h", False))
        self.assertIsNone(find_core_layer(map_layer, "Unknown/X.cpp", True))


class RealLayerTablesConfigureTest(unittest.TestCase):
    def test_every_layer_table_writes_its_cmake(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            for table in LIST_LAYER_TABLE:
                with self.subTest(module=table._module):
                    generate_module_layer_guards(table._module, Path(folder) / f"{table._module}Layers.cmake")
            generate_editor_layer_guards(Path(folder) / "EditorLayers.cmake")
            generate_core_layer_guards(Path(folder) / "CoreLayers.cmake")


if __name__ == "__main__":
    unittest.main()
