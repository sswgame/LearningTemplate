"""
EditorLayerGuards 생성기 회귀 검사 — View 의 기본 금지 폴더(`[panelViewGuard] defaultGuard`)와 허용 폴더(`[panelViewAllowedFolders]`),
모델 층(`[modelLayer]`), Model 의 View 가드에서 빠지는 층(`[modelViewExempt]`)과 허용 헤더(`[modelViewAllowed]`), 확장 모듈 View 빠짐(`[extensionViewExempt]`)을 읽고, 낡은 줄은 멈춘다.

실행: python -X utf8 Scripts/generate/tests/test_editor_layer_guards.py (CTest `Scripts.EditorLayerGuards`). 저장소의 실제 표도 한 번 읽는다.
"""

from __future__ import annotations

import sys
import tempfile
import tomllib
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.paths import get_project_root  # noqa: E402
from generate.editor_layer_guards import (  # noqa: E402
    RULE_FILE, _list_actual_layers, list_editor_extension_dirs, read_extension_view_exempt, read_model_view_guard, read_panel_view_default_guard,
    read_panel_view_exempt)
from generate.generator_output import GeneratorError  # noqa: E402


class EditorLayerGuardsDefaultGuardTest(unittest.TestCase):
    def test_repository_table_reads(self) -> None:
        data = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        list_default, list_folder = read_panel_view_default_guard(data, get_project_root())
        self.assertIn("^Engine/", list_default)
        self.assertTrue(all(folder.endswith("/") for folder in list_folder))

    def test_stale_folder_stops(self) -> None:
        data = {"panelViewGuard": {"defaultGuard": ["^Engine/"]}, "panelViewAllowedFolders": {"Engine/NoSuchFolderForTest/": "까닭"}}
        with self.assertRaises(GeneratorError):
            read_panel_view_default_guard(data, get_project_root())

    def test_folder_outside_default_guard_stops(self) -> None:
        data = {"panelViewGuard": {"defaultGuard": ["^DevTools/"]}, "panelViewAllowedFolders": {"Engine/Audio/": "까닭"}}
        with self.assertRaises(GeneratorError):
            read_panel_view_default_guard(data, get_project_root())

    def test_pattern_shape_is_top_folder(self) -> None:
        data = {"panelViewGuard": {"defaultGuard": ["^Engine/Audio/"]}, "panelViewAllowedFolders": {}}
        with self.assertRaises(GeneratorError):
            read_panel_view_default_guard(data, get_project_root())


class EditorLayerGuardsActualLayersTest(unittest.TestCase):
    """자기 매니페스트가 있는 폴더(EditorDev)는 따로 짓는 모듈이라 층이 아니다."""

    def test_module_folder_is_not_a_layer(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            editor_dir = Path(folder)
            for relative in ("Shell.cpp", "Panels/A/AView.cpp", "Developer/EditorDev.module.json", "Developer/SelfTest/Step.cpp"):
                path = editor_dir / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("\n", encoding="utf-8")
            self.assertEqual(_list_actual_layers(editor_dir), ["<root>", "Panels"])


class EditorLayerGuardsPanelViewExemptTest(unittest.TestCase):
    """`[panelViewExempt]`. 뷰 층의 Model 밖 파일은 기본으로 View 이고, 빠짐 줄이 없는 경로 · Model 폴더 · 셸 · 겹친 줄이거나 옛 `views` 표가 남으면 멈춘다."""

    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self._root = Path(self._folder.name)
        for relative in ("Editor/Shell.cpp", "Editor/Panels/A/AView.cpp", "Editor/Panels/A/Model/AViewModel.cpp", "Editor/SelfTest/Step.cpp"):
            path = self._root / "Source" / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("\n", encoding="utf-8")

    def tearDown(self) -> None:
        self._folder.cleanup()

    def _read(self, exempt: dict[str, str], guard: dict | None = None, model_layer: dict[str, str] | None = None) -> tuple[list[str], list[str]]:
        data = {"panelViewGuard": guard or {"patterns": []}, "panelViewExempt": exempt, "modelLayer": model_layer or {}}
        return read_panel_view_exempt(data, self._root, ["<root>", "Panels", "SelfTest"])

    def test_model_layer_row_stops(self) -> None:
        for exempt in ({"SelfTest": "까닭"}, {"SelfTest/Step.cpp": "까닭"}):
            with self.subTest(exempt=exempt), self.assertRaises(GeneratorError) as context:
                self._read(exempt, model_layer={"SelfTest": "모델 층"})
            self.assertIn("modelLayer", str(context.exception))

    def test_repository_table_reads(self) -> None:
        data = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        list_layer, list_path = read_panel_view_exempt(data, get_project_root(), list(data["layer"]))
        self.assertIn("Common/Backend", list_layer)
        self.assertNotIn("Panels", list_layer)
        self.assertTrue(all(not path.startswith("Panels/") for path in list_path))

    def test_layer_and_path_rows_split(self) -> None:
        self.assertEqual(self._read({"SelfTest": "까닭", "Panels/A/AView.cpp": "까닭"}), (["SelfTest"], ["Panels/A/AView.cpp"]))

    def test_stale_rows_stop(self) -> None:
        for exempt in ({"Panels/Gone.cpp": "까닭"}, {"Panels/A/Model": "까닭"}, {"Shell.cpp": "까닭"}, {"<root>": "까닭"}, {"SelfTest": ""},
                       {"SelfTest": "까닭", "SelfTest/Step.cpp": "까닭"}, {"Panels/A": "까닭", "Panels/A/AView.cpp": "까닭"}):
            with self.subTest(exempt=exempt), self.assertRaises(GeneratorError):
                self._read(exempt)

    def test_old_opt_in_list_stops(self) -> None:
        with self.assertRaises(GeneratorError):
            self._read({}, {"patterns": [], "views": ["Panels"]})


class EditorLayerGuardsModelViewTest(unittest.TestCase):
    """`[modelViewExempt]` · `[modelViewAllowed]`. 빠질 층만 적고 표에 없는 층은 기본으로 가드를 받으며, Model 폴더가 생긴 빠짐 줄은 낡은 줄로 멈춘다."""

    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self._root = Path(self._folder.name)
        for relative in ("Editor/Common/Workspace/State.h", "Editor/NewLayer/NewView.h", "Editor/NewLayer/Model/NewViewModel.h",
                         "Ext/Plugin/PluginView.h", "Ext/Plugin/PluginValue.h"):
            path = self._root / "Source" / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("#pragma once\n", encoding="utf-8")

    def tearDown(self) -> None:
        self._folder.cleanup()

    def _read(self, exempt: dict[str, str], allowed: dict[str, str], **extra: object) -> list[str]:
        data = {"modelLayer": {}, "modelViewExempt": exempt, "modelViewAllowed": allowed, **extra}
        return read_model_view_guard(data, self._root, ["Common/Workspace", "NewLayer"], ["Ext/Plugin"])[0]

    def test_model_layer_is_not_guarded_and_cannot_be_exempt_too(self) -> None:
        self.assertEqual(self._read({}, {}, modelLayer={"Common/Workspace": "상태 층"}), ["NewLayer"])
        for extra in ({"modelLayer": {"Common/Workspace": "상태 층"}, "exempt": {"Common/Workspace": "상태 층"}},
                      {"modelLayer": {"NewLayer": "까닭"}, "exempt": {}}, {"modelLayer": {"Gone": "까닭"}, "exempt": {}}):
            with self.subTest(extra=extra), self.assertRaises(GeneratorError):
                self._read(extra["exempt"], {}, modelLayer=extra["modelLayer"])

    def test_repository_table_reads(self) -> None:
        root = get_project_root()
        data = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        list_actual = [layer for layer in data["layer"]]
        list_layer, list_allowed = read_model_view_guard(data, root, list_actual, list_editor_extension_dirs(root))
        for layer in ("Panels", "Viewport", "Common/Backend"):
            self.assertIn(layer, list_layer)
        self.assertNotIn("Common/Workspace", list_layer)
        self.assertNotIn("Editor/Common/Input/EditorInputGUI.h", list_allowed)   # 포인터 값은 입력 Model 이 들고, 어댑터 헤더는 가드를 받는다
        self.assertTrue(all("/Model/" not in header for header in list_allowed))

    def test_layer_missing_from_table_is_guarded_by_default(self) -> None:
        self.assertEqual(self._read({"Common/Workspace": "상태 층"}, {"Editor/NewLayer/NewView.h": "값"}), ["NewLayer"])

    def test_exempt_row_for_layer_with_model_folder_is_stale(self) -> None:
        with self.assertRaises(GeneratorError) as context:
            self._read({"NewLayer": "까닭"}, {})
        self.assertIn("Model 폴더", str(context.exception))

    def test_exempt_row_for_missing_layer_or_empty_reason_stops(self) -> None:
        for exempt in ({"Gone": "까닭"}, {"Common/Workspace": ""}):
            with self.subTest(exempt=exempt), self.assertRaises(GeneratorError):
                self._read(exempt, {})

    def test_old_opt_in_list_stops(self) -> None:
        with self.assertRaises(GeneratorError):
            self._read({}, {}, modelViewGuard={"layers": ["NewLayer"]})

    def test_allowed_outside_guard_stops(self) -> None:
        for header in ("Editor/Common/Workspace/State.h", "Editor/NewLayer/Model/NewViewModel.h"):
            with self.subTest(header=header), self.assertRaises(GeneratorError):
                self._read({"Common/Workspace": "상태 층"}, {header: "까닭"})

    def test_leaf_header_is_open_and_cannot_be_allowed_too(self) -> None:
        """`[prelude]` 잎 헤더는 Model 가드를 받지 않고 CMake 허용 목록으로 넘어가며, `[modelViewAllowed]` 에 또 적으면 멈춘다."""
        prelude = {"Editor/NewLayer/NewView.h": "잎 헤더"}
        list_allowed = read_model_view_guard({"modelLayer": {}, "modelViewExempt": {"Common/Workspace": "상태 층"}, "modelViewAllowed": {}, "prelude": prelude},
                                             self._root, ["Common/Workspace", "NewLayer"], ["Ext/Plugin"])[1]
        self.assertEqual(list_allowed, ["Editor/NewLayer/NewView.h"])
        with self.assertRaises(GeneratorError):
            self._read({"Common/Workspace": "상태 층"}, {"Editor/NewLayer/NewView.h": "값"}, prelude=prelude)

    def test_extension_header_is_guarded_and_allowed_closure_is_checked(self) -> None:
        self._read({"Common/Workspace": "상태 층"}, {"Ext/Plugin/PluginValue.h": "값"})
        (self._root / "Source/Ext/Plugin/PluginValue.h").write_text('#pragma once\n#include "Ext/Plugin/PluginView.h"\n', encoding="utf-8")
        with self.assertRaises(GeneratorError) as context:
            self._read({"Common/Workspace": "상태 층"}, {"Ext/Plugin/PluginValue.h": "값"})
        self.assertIn("Ext/Plugin/PluginView.h", str(context.exception))


class EditorLayerGuardsExtensionViewExemptTest(unittest.TestCase):
    """`[extensionViewExempt]`. 확장 모듈의 Model 밖 .cpp 는 기본으로 View 이고, 없는 경로 · 확장 밖 · Model · 헤더 · 겹친 줄은 멈춘다."""

    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self._root = Path(self._folder.name)
        for relative in ("Ext/Plugin/Panel.cpp", "Ext/Plugin/Commands.cpp", "Ext/Plugin/Panel.h", "Ext/Plugin/Model/PanelViewModel.cpp",
                         "Ext/Plugin/Tests/TestPanel.cpp", "Other/Thing.cpp"):
            path = self._root / "Source" / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("\n", encoding="utf-8")

    def tearDown(self) -> None:
        self._folder.cleanup()

    def _read(self, exempt: dict[str, str]) -> list[str]:
        return read_extension_view_exempt({"extensionViewExempt": exempt}, self._root, ["Ext/Plugin"])

    def test_repository_table_reads(self) -> None:
        root = get_project_root()
        data = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        list_exempt = read_extension_view_exempt(data, root, list_editor_extension_dirs(root))
        self.assertTrue(all("/Model/" not in entry for entry in list_exempt))

    def test_rows_read(self) -> None:
        self.assertEqual(self._read({"Ext/Plugin/Commands.cpp": "등록 줄", "Ext/Plugin/Tests": "테스트"}), ["Ext/Plugin/Commands.cpp", "Ext/Plugin/Tests"])

    def test_stale_rows_stop(self) -> None:
        for exempt in ({"Ext/Plugin/Gone.cpp": "까닭"}, {"Other/Thing.cpp": "까닭"}, {"Ext/Plugin/Model": "까닭"}, {"Ext/Plugin/Panel.h": "까닭"},
                       {"Ext/Plugin/Commands.cpp": ""}, {"Ext/Plugin": "까닭", "Ext/Plugin/Commands.cpp": "까닭"}):
            with self.subTest(exempt=exempt), self.assertRaises(GeneratorError):
                self._read(exempt)

    def test_section_is_required(self) -> None:
        with self.assertRaises(GeneratorError):
            read_extension_view_exempt({}, self._root, ["Ext/Plugin"])


if __name__ == "__main__":
    unittest.main()
