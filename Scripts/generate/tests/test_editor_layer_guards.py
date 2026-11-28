"""
EditorLayerGuards 생성기 회귀 검사 — View 의 기본 금지 폴더(`[panelViewGuard] defaultGuard`)와 허용 폴더(`[panelViewAllowedFolders]`),
Model 의 View 가드에서 빠지는 층(`[modelViewExempt]`)과 허용 헤더(`[modelViewAllowed]`)를 읽고, 낡은 줄은 멈춘다.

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
from generate.editor_layer_guards import RULE_FILE, list_editor_extension_dirs, read_model_view_guard, read_panel_view_default_guard, read_panel_view_exempt  # noqa: E402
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

    def _read(self, exempt: dict[str, str], guard: dict | None = None) -> tuple[list[str], list[str]]:
        data = {"panelViewGuard": guard or {"patterns": []}, "panelViewExempt": exempt}
        return read_panel_view_exempt(data, self._root, ["<root>", "Panels", "SelfTest"])

    def test_repository_table_reads(self) -> None:
        data = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        list_layer, list_path = read_panel_view_exempt(data, get_project_root(), list(data["layer"]))
        self.assertIn("SelfTest", list_layer)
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
        data = {"modelViewExempt": exempt, "modelViewAllowed": allowed, **extra}
        return read_model_view_guard(data, self._root, ["Common/Workspace", "NewLayer"], ["Ext/Plugin"])[0]

    def test_repository_table_reads(self) -> None:
        root = get_project_root()
        data = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        list_actual = [layer for layer in data["layer"]]
        list_layer, list_allowed = read_model_view_guard(data, root, list_actual, list_editor_extension_dirs(root))
        for layer in ("Panels", "Viewport", "SelfTest", "Common/Backend"):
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

    def test_extension_header_is_guarded_and_allowed_closure_is_checked(self) -> None:
        self._read({"Common/Workspace": "상태 층"}, {"Ext/Plugin/PluginValue.h": "값"})
        (self._root / "Source/Ext/Plugin/PluginValue.h").write_text('#pragma once\n#include "Ext/Plugin/PluginView.h"\n', encoding="utf-8")
        with self.assertRaises(GeneratorError) as context:
            self._read({"Common/Workspace": "상태 층"}, {"Ext/Plugin/PluginValue.h": "값"})
        self.assertIn("Ext/Plugin/PluginView.h", str(context.exception))


if __name__ == "__main__":
    unittest.main()
