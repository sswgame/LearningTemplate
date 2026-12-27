"""
Test/Scripts/generators/test_cmake_tables.py

configure 생성기의 기반(`generator_output.py` — 머리말 · 읽은 파일 목록)과 단계 묶기(`run-generators`), CMake 표 생성기(`cmake_tables.py` — 에디터 층 · 모듈 층 · 카탈로그 루트 표) 검사.

실행: python -X utf8 Test/Scripts/generators/test_cmake_tables.py (CTest `Scripts.CmakeTables`).
"""

from __future__ import annotations

import re
import sys
import tempfile
import tomllib
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.layer_rules import EDITOR_ROOT_LAYER, MODULE_ROOT_FOLDER, find_core_layer, find_layer, get_editor_layer_name, read_layer_table  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from generators import cmake_tables, generator_output, run_generators  # noqa: E402
from generators.cmake_tables import (LIST_LAYER_TABLE, RULE_FILE, assign_layers, generate_core_layers, generate_editor_layers, generate_module_layers,
                                     list_editor_extension_dirs, read_extension_view_exempt, read_model_view_guard, read_panel_view_default_guard, read_panel_view_exempt,
                                     require_no_stale_keys)  # noqa: E402
from generators.generator_output import GeneratorError, make_generated_cmake_banner, make_generated_header, record_read_files, write_input_list  # noqa: E402
from generators.run_generators import RunGeneratorsCommand  # noqa: E402


# ------------------------------------------------------------------------------
# configure 생성기의 입력 목록(`record_read_files` · `write_input_list`) 회귀 검사 — 뿌리 안에서 읽은 파일만 들고, 쓴 파일 · 출력 폴더 · 뿌리 밖은 빠진다.
# ------------------------------------------------------------------------------
class GeneratedBannerTest(unittest.TestCase):
    def test_banner_names_the_file_of_the_calling_generator(self) -> None:
        self.assertIn("by Scripts/generators/generator_output.py ", make_generated_header(generator_output.__file__, "x", "\n"))
        self.assertIn("by Scripts/generators/generator_output.py ", make_generated_cmake_banner(generator_output.__file__, "x"))


class RecordReadFilesTest(unittest.TestCase):
    def test_only_reads_inside_root_outside_output(self) -> None:
        with tempfile.TemporaryDirectory() as folder, tempfile.TemporaryDirectory() as outside_folder:
            root = Path(folder)
            output_dir = root / "build" / "generated"
            output_dir.mkdir(parents=True)
            (root / "Table.toml").write_text("a = 1\n", encoding="utf-8")
            (output_dir / "Old.cmake").write_text("set(A 1)\n", encoding="utf-8")
            outside = Path(outside_folder) / "Other.json"
            outside.write_text("{}", encoding="utf-8")

            with record_read_files(root, output_dir) as files:
                (root / "Table.toml").read_text(encoding="utf-8")
                (output_dir / "Old.cmake").read_text(encoding="utf-8")   # 생성기가 바뀌었나 보려고 읽는 출력
                outside.read_text(encoding="utf-8")
                (root / "Written.txt").write_text("x", encoding="utf-8")
            (root / "After.txt").write_text("x", encoding="utf-8")
            (root / "After.txt").read_text(encoding="utf-8")   # 구간 밖 읽기는 들지 않는다

            self.assertEqual({path.name for path in files}, {"Table.toml"})

    def test_input_list_is_sorted_posix_lines(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            input_list = root / "out" / "X.input_list"
            self.assertTrue(write_input_list(input_list, {root / "b.json", root / "a.json"}, tag="Test"))
            lines = input_list.read_bytes().decode("utf-8").split("\n")
            self.assertEqual(lines[-1], "")
            self.assertEqual([Path(line).name for line in lines[:-1]], ["a.json", "b.json"])
            self.assertTrue(all("\\" not in line for line in lines))
            self.assertFalse(write_input_list(input_list, {root / "a.json", root / "b.json"}, tag="Test"))   # 같으면 쓰지 않는다


# ------------------------------------------------------------------------------
# configure 의 파이썬 단계 묶기(`Scripts/generators/run_generators.py`) 검사 — 단계 명령과 생성기는 가짜로 바꿔 차례와 인자만 본다.
#
# - 차례는 setup → 생성기 → resolve-modules 이고, 출력 자리(ToolchainVars.cmake · ModuleResolution.cmake · ModuleTable.gen.h)는 이 명령이 정한다.
# - `--resolve-modules` 뒤의 인자는 `--` 로 시작해도 그대로 모듈 해석에 넘어간다.
# - 단계 하나가 지면 뒤 단계를 돌지 않고 실패로 끝난다. `--resolve-modules` 가 없으면 시작하지 않는다.
# ------------------------------------------------------------------------------
MODULE_ARGUMENTS = ["--platform", "Windows", "--configuration", "Dev", "--target-type", "Game", "--prune-unused-kits"]


class _Generator:
    def __init__(self, list_call: list[tuple[str, list[str]]]) -> None:
        self.list_call = list_call

    def generate(self, header_dir: Path, table_dir: Path) -> None:
        self.list_call.append(("generators", [header_dir.name, table_dir.name]))


def _run(list_argument: list[str], failing_step: str = "") -> tuple[int, list[tuple[str, list[str]]]]:
    """가짜 단계로 명령을 돌린 (종료 코드, 불린 차례). @p failing_step 은 실패로 끝날 단계 이름이다."""
    list_call: list[tuple[str, list[str]]] = []

    def run_step(name: str, step_argument: list[str]) -> int:
        list_call.append((name, list(step_argument)))
        return ExitCode.FAILURE if name == failing_step else ExitCode.PASSED

    with mock.patch.object(run_generators, "run_command", run_step), \
         mock.patch.object(run_generators, "find_generators", lambda: [_Generator(list_call)]):
        return RunGeneratorsCommand.main(list_argument), list_call


class RunGeneratorsTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()   # 저장소 밖이라 생성물 폴더 검사(`require_build_output_dir`)를 지난다
        self.addCleanup(folder.cleanup)
        self.header_dir, self.table_dir = Path(folder.name) / "h", Path(folder.name) / "t"

    def test_steps_run_in_order_with_the_output_paths_and_passed_arguments(self) -> None:
        exit_code, list_call = _run([str(self.header_dir), str(self.table_dir), "--resolve-modules", *MODULE_ARGUMENTS])
        self.assertEqual(exit_code, ExitCode.PASSED)
        self.assertEqual(list_call, [
            ("setup", ["--cmake-vars", str(self.table_dir / "ToolchainVars.cmake")]),
            ("generators", ["h", "t"]),
            ("resolve-modules", ["--output", str(self.table_dir / "ModuleResolution.cmake"), "--header", str(self.header_dir / "ModuleTable.gen.h"), *MODULE_ARGUMENTS]),
        ])
        self.assertTrue((self.table_dir / run_generators.INPUT_LIST_FILE_NAME).is_file())

    def test_a_failed_step_stops_the_rest(self) -> None:
        exit_code, list_call = _run([str(self.header_dir), str(self.table_dir), "--resolve-modules", *MODULE_ARGUMENTS], failing_step="setup")
        self.assertEqual((exit_code, [name for name, _ in list_call]), (ExitCode.FAILURE, ["setup"]))
        exit_code, list_call = _run([str(self.header_dir), str(self.table_dir), "--resolve-modules", *MODULE_ARGUMENTS], failing_step="resolve-modules")
        self.assertEqual((exit_code, [name for name, _ in list_call]), (ExitCode.FAILURE, ["setup", "generators", "resolve-modules"]))

    def test_module_arguments_are_required(self) -> None:
        with self.assertRaises(SystemExit), mock.patch.object(sys, "stderr"):
            _run([str(self.header_dir), str(self.table_dir)])


# ------------------------------------------------------------------------------
# EditorLayers 생성기 회귀 검사 — View 의 기본 금지 폴더(`[panelViewGuard] defaultGuard`)와 허용 폴더(`[panelViewAllowedFolders]`),
# 모델 층(`[modelLayer]`), Model 의 View 가드에서 빠지는 층(`[modelViewExempt]`)과 허용 헤더(`[modelViewAllowed]`), 확장 모듈 View 빠짐(`[extensionViewExempt]`)을 읽고, 낡은 줄은 멈춘다.
# ------------------------------------------------------------------------------
class EditorLayersDefaultGuardTest(unittest.TestCase):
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
        data = {"panelViewGuard": {"defaultGuard": ["^Dev/"]}, "panelViewAllowedFolders": {"Engine/Audio/": "까닭"}}
        with self.assertRaises(GeneratorError):
            read_panel_view_default_guard(data, get_project_root())

    def test_pattern_shape_is_top_folder(self) -> None:
        data = {"panelViewGuard": {"defaultGuard": ["^Engine/Audio/"]}, "panelViewAllowedFolders": {}}
        with self.assertRaises(GeneratorError):
            read_panel_view_default_guard(data, get_project_root())


class EditorLayersPanelViewExemptTest(unittest.TestCase):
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
        self.assertIn("Automation", list_layer)
        self.assertNotIn("Panels", list_layer)
        self.assertFalse(any(path.startswith("Panels/") for path in list_path))   # 패널은 빠지지 않는다. 테스트는 표 없이 View 가 아니다(Source/Editor/CMakeLists.txt)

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


class EditorLayersModelViewTest(unittest.TestCase):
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
        for layer in ("Panels", "Viewport", "Automation", "Common/Backend"):
            self.assertIn(layer, list_layer)
        self.assertNotIn("Common/Workspace", list_layer)
        self.assertNotIn("Editor/Common/Input/EditorInputGUI.h", list_allowed)   # 포인터 값은 입력 Model 이 들고, 어댑터 헤더는 열지 않는다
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
        """`[prelude]` 잎 헤더는 Model 가드를 받지 않고 허용 목록에 함께 들며, `[modelViewAllowed]` 에 또 적으면 멈춘다."""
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


class EditorLayersExtensionViewExemptTest(unittest.TestCase):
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


# ------------------------------------------------------------------------------
# 모듈 층 표 회귀 검사 — 실제 `Config/Build/Layers/EngineLayers.toml` 로 층을 매긴다. 포괄 키가 없는 `Engine/Diagnostics/Automation` 뿌리에 더한 파일은
# 표에 없는 파일이라 configure 오류이고(기능의 감시 값 · 조건은 주인 폴더에서 등록한다), 가장 긴 키가 이긴다.
# 없는 파일을 가리키는 [layer] 줄도 configure 오류다(옮긴 파일의 줄이 남아 통합 구성이 선 자리). 실제 표 셋(Engine · GameFramework · Editor)을
# configure 와 같은 생성기로 돌려 지금 저장소에서 서는지도 본다.
# ------------------------------------------------------------------------------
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
        """감시 값 등록이 뿌리에 쌓여 렌더 감시 값을 끌어 전용 서버 빌드가 깨졌다 — 뿌리 파일도 기능 단(6~) · 렌더러보다 아래 층이라 include 가 린트에 걸린다."""
        for name in ("AutomationNewWatches.cpp", "AutomationNewUtil.h", "Client/AutomationNewWatches.cpp"):
            relative = f"Diagnostics/Automation/{name}"
            with self.subTest(relative=relative):
                self.assertLess(self._assign(relative)[relative], self._map_layer["Rendering/Visual"])

    def test_folder_key_covers_files_below(self) -> None:
        layers = self._assign_existing("Diagnostics/Automation/Scenario/AutomationReadiness.h", "Base/Module/EngineABIDigest.h", "Base/Module/EngineABIDigest.cpp")
        self.assertEqual(layers, {"Diagnostics/Automation/Scenario/AutomationReadiness.h": 5, "Base/Module/EngineABIDigest.h": 0, "Base/Module/EngineABIDigest.cpp": 0})

    def test_row_naming_a_missing_file_is_configure_error(self) -> None:
        root_dir = get_project_root() / "Source" / MODULE_ROOT_FOLDER["Engine"]
        map_layer = dict(self._map_layer)
        map_layer["Platform/Input/NoSuchMovedFile.cpp"] = 5
        with self.assertRaises(GeneratorError) as context:
            require_no_stale_keys(map_layer, (root_dir,), "EngineLayers.toml")
        self.assertIn("Platform/Input/NoSuchMovedFile.cpp", str(context.exception))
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
    """생성기와 린트(`layers`)가 함께 쓰는 판정(`common/layer_rules.py`)."""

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
                    generate_module_layers(table._module, Path(folder) / f"{table._module}Layers.cmake")
            generate_editor_layers(Path(folder) / "EditorLayers.cmake")
            generate_core_layers(Path(folder) / "CoreLayers.cmake")


# ------------------------------------------------------------------------------
# 줄 훑기 생성기(`cmake_tables.py` 의 `SourceScanGenerator`)의 카탈로그 루트 표 검사 — `Source/` 의 `kXMLRootName` 선언만 이름 순으로 모으고, 이름을 읽지 못한 선언은 멈춘다.
# 나무는 임시 폴더의 것이다. 줄 판정 표와 CMake 쪽 읽기는 `Test/Scripts/environment_setup/test_cmake_build_rules.py` 가 본다.
# ------------------------------------------------------------------------------
DECLARATION = '        static constexpr const utf8* kXMLRootName = "{name}"; ///< 루트 요소(`XMLCatalog`)\n'
FILES = {
    # 정렬 맞춤으로 벌어진 칸, 주석 속 예시(`*` 로 시작하는 줄), 한 파일의 선언 둘
    "Source/Kit/GammaCatalog.h": " *         static constexpr const utf8* kXMLRootName = \"DocExample\";\n" + DECLARATION.format(name="GammaCatalog")
                                 + '        static constexpr const utf8*   kXMLRootName         = "Alpha";\n',
    "Source/Kit/Beta.cpp": DECLARATION.format(name="BetaCatalog"),
    "Source/Kit/Plain.h": "const utf8* pRootName = kXMLRootName;\n",
    "Test/Unit/TestCatalog.cpp": DECLARATION.format(name="TestCatalog"),
}


def _write_tree(root: Path, files: dict[str, str]) -> list[str]:
    """임시 나무에 @p files 를 쓰고 선언 줄이 있는 파일(줄 판정)을 돌려준다."""
    for name, text in files.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text, encoding="utf-8")
    return cmake_tables.scan(root, {})[2][cmake_tables.XML_CATALOG_ROOT_RULE]


class XMLCatalogRootTableTest(unittest.TestCase):
    def test_source_declarations_are_collected_in_name_order(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            list_match = _write_tree(root, FILES)
            self.assertEqual(list_match, ["Source/Kit/Beta.cpp", "Source/Kit/GammaCatalog.h", "Test/Unit/TestCatalog.cpp"])
            list_root = cmake_tables.collect_xml_catalog_roots(root, list_match)
            self.assertEqual(list_root, ["Alpha", "BetaCatalog", "GammaCatalog"])   # 테스트의 카탈로그와 주석 속 예시는 팩에 없다
            text = cmake_tables.make_xml_catalog_root_header_text(list_root)
            self.assertEqual(re.findall(r'^        (?:"(\w+)",|(nullptr))$', text, re.M), [("Alpha", ""), ("BetaCatalog", ""), ("GammaCatalog", ""), ("", "nullptr")])
            self.assertIn("inline constexpr const utf8* kArrXMLCatalogRoot[] = {", text)
            self.assertIn("nullptr\n    };", cmake_tables.make_xml_catalog_root_header_text([]))   # 빈 표도 배열이 선다

    def test_unread_declaration_name_stops_configure(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            list_match = _write_tree(root, {"Source/Kit/Odd.h": DECLARATION.format(name="Fine") + "    static constexpr const utf8* kXMLRootName = kOtherName;\n"})
            with self.assertRaisesRegex(GeneratorError, "Odd.h.*kXMLRootName"):
                cmake_tables.collect_xml_catalog_roots(root, list_match)


if __name__ == "__main__":
    unittest.main()
