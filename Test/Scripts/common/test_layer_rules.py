"""
층 · 타깃 경계(`common/layer_rules.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_layer_rules.py (CTest `Scripts.LayerRules`). 저장소의 실제 표 · 매니페스트 · 헤더 목록을 읽는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError, require_config  # noqa: E402
from common.layer_rules import (GRID_FILE, MODULE_GUARD_GROUP, TARGET_FOLDER_FILE, TARGET_LAYERS_FILE, collect_dev_allow_headers, collect_guards,  # noqa: E402
                                extract_includes, find_runtime_dev_roots, find_target_problems, is_blocked_by, make_grid, read_guard_rules,
                                read_layer_boundary_rules, read_target_rules)
from common.project_constants import CPP_LAYERED_SUFFIXES, DEV_FOLDERS_FILE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.repo_index import list_repo_files  # noqa: E402


# 층 격자 회귀 검사. 저장소의 격자 표 · 개발 폴더 표를 읽어 칸 판정이 설계(docs/agents/FolderLayout.md "0 층 격자")와 맞는지 본다.
ROOT = get_project_root()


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
            "Engine/System/Module/ReflectionSubsystem.h": "Engine.Runtime",
            "Foundation/Object/GameObjectHandle.h": "Foundation.Runtime",
            "Dev/Engine/Diagnostics/Automation/X.h": "Engine.Dev",
            "Dev/Tools/Console/X.h": "Engine.Dev",
            "Editor/Panels/X.h": "Engine.Editor",
            "Dev/Game/Character/AI/Director/X.cpp": "Game.Dev",
            "Game/Framework/Runtime/Character/AI/Director/X.cpp": "Game.Runtime",
            "Dev/Features/ClassicJRPG/X.cpp": "Game.Dev",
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


# 경계(`lint layers` 의 `targets` 갈래) 음성 테스트 — 타깃 층 · 모듈 의존 · 개발 전용 · 서버 / 클라이언트 구성 · 모듈 안 층 · 에디터 View 위반 픽스처가 지고, 허용한 include 는 지난다.
#
# 저장소의 실제 표 · 매니페스트 · 헤더 목록을 읽고, 위반하는 파일은 include 글로만 만든다(파일을 쓰지 않는다).
DEBUG_DRAW = "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
MONOTONIC_CLOCK = "Core/Time/MonotonicClock.h"
ENGINE_DEV = "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
DEV_TOOLS = "Dev/Tools/DevToolsHostSubsystem.h"
RHI_HANDLE = "Engine/Rendering/Graphics/RHI/RHIHandle.h"
GAME = "Source/Game/Samples/Hub"
ENGINE_BRIDGE = "Source/Engine/Fake/Bridge.h"
GAME_OBJECT = "Engine/World/Object/GameObject/GameObject.h"


class TargetRuleTest(unittest.TestCase):
    rules = read_target_rules(get_project_root(), list_repo_files(get_project_root()))

    def find_problems(self, path: str, *includes: str, **through: list[str]) -> list[str]:
        return find_target_problems({path: list(includes), **through}, self.rules)

    def require_one(self, header: str, path: str, *includes: str, **through: list[str]) -> str:
        list_problem = self.find_problems(path, *includes, **through)
        self.assertEqual(1, len(list_problem), list_problem)
        self.assertIn(path, list_problem[0])
        self.assertIn(header, list_problem[0])
        return list_problem[0]

    def require_none(self, path: str, *includes: str) -> None:
        self.assertEqual([], self.find_problems(path, *includes))

    def find_kind_folder(self, kind: str) -> str:
        return next(module.folder for module in self.rules.list_module if module.kind == kind)

    def test_upper_header_fails_in_lower_target(self) -> None:
        for path in ("Source/Core/Fake.cpp", "Source/Foundation/Fake.cpp", "Source/Programs/ReflectionParser/Fake.cpp", "Test/Framework/Fake.cpp"):
            with self.subTest(path=path):
                self.require_one(DEBUG_DRAW, path, DEBUG_DRAW)
        self.require_none("Source/Engine/Fake.cpp", DEBUG_DRAW)
        self.require_one("Editor/", "Source/Engine/Fake.cpp", next(header for header in sorted(self.rules.map_guard["engine"]) if header.startswith("Editor/")))

    def test_header_reached_only_through_another_header_is_found(self) -> None:
        # 게임 층은 디버그 그리기를 직접도, Engine 헤더를 거쳐서도 보지 못한다. Engine 헤더 자신은 지난다.
        message = self.require_one(DEBUG_DRAW, f"{GAME}/Fake.cpp", "Engine/Fake/Bridge.h", **{ENGINE_BRIDGE: [DEBUG_DRAW]})
        self.assertIn(f"{GAME}/Fake.cpp -> {ENGINE_BRIDGE} -> Source/{DEBUG_DRAW}", message)

    def test_include_cycle_still_reaches(self) -> None:
        other = "Source/Engine/Fake/Other.h"
        list_problem = find_target_problems({f"{GAME}/Fake.cpp": ["Engine/Fake/Other.h"], other: ["Engine/Fake/Bridge.h"],
                                               ENGINE_BRIDGE: ["Engine/Fake/Other.h", DEBUG_DRAW]}, self.rules)
        self.assertEqual(1, len(list_problem), list_problem)

    def test_generated_inline_counts_as_its_engine_include(self) -> None:
        self.require_one("Engine/World/Object/GeneratedCodeIncludes.h", "Source/Foundation/Fake.cpp", "Fake.cpp.gen.inl")

    def test_module_outside_dependencies_is_denied(self) -> None:
        kit, header = next((module, sorted(denied)[0]) for module in self.rules.list_module
                           if module.kind == "Kit" and (denied := self.rules.map_guard[f"{MODULE_GUARD_GROUP}/{module.name}"]))
        message = self.require_one(header, f"Source/{kit.folder}/Fake.cpp", header)
        self.assertIn(f"{MODULE_GUARD_GROUP}/{kit.name}", message)

    def test_development_headers_open_only_to_development_files(self) -> None:
        self.require_none(f"{GAME}/Dev/Fake.cpp", DEBUG_DRAW, ENGINE_DEV)
        self.require_one(ENGINE_DEV, f"{GAME}/Fake.cpp", ENGINE_DEV)
        self.require_one(DEV_TOOLS, f"{GAME}/Dev/Fake.cpp", DEV_TOOLS)
        # 배포 소스가 게임 `Dev/` 헤더를 거쳐 개발 모듈에 닿는다
        self.require_one(ENGINE_DEV, f"{GAME}/Fake.cpp", "Game/Samples/Hub/Dev/Fake.h", **{f"{GAME}/Dev/Fake.h": [ENGINE_DEV]})
        kit_folder = self.find_kind_folder("Kit")
        for path in ("Source/Engine/Fake.cpp", "Source/Game/Framework/Runtime/Fake.cpp", f"Source/{kit_folder}/Fake.cpp"):
            with self.subTest(path=path):
                self.require_one(ENGINE_DEV, path, ENGINE_DEV)

    def test_os_clock_is_denied_to_game_layers(self) -> None:
        self.require_one(MONOTONIC_CLOCK, f"{GAME}/Fake.cpp", MONOTONIC_CLOCK)
        self.require_none(f"{GAME}/Fake.cpp", "Core/Time/IClock.h")
        self.require_none("Source/Engine/Fake.cpp", MONOTONIC_CLOCK)

    def test_configuration_folders_are_denied_to_shared_files(self) -> None:
        client = next(header for header in sorted(self.rules.map_guard["serverbuild"]) if header.startswith("Engine/Audio/"))
        server = next(header for header in sorted(self.rules.map_guard["clientbuild"]) if header.startswith("Engine/"))
        self.require_one(client, "Source/Engine/Fake.cpp", client)
        self.require_one(server, "Source/Engine/Fake.cpp", server)
        self.require_none(f"Source/{client.rsplit('/', 1)[0]}/Fake.cpp", client)
        self.require_none(f"Source/{server.rsplit('/', 1)[0]}/Fake.cpp", server)
        self.require_none("Source/Host/App/Fake.cpp", client)   # 전용 서버 구성이 타깃째 짓지 않는다([notBuilt])
        self.require_none("Test/Unit/Engine/Fake.cpp", server)   # 클라이언트 구성은 테스트를 짓지 않는다

    def test_server_builds_interface_of_excluded_engine_folder(self) -> None:
        self.assertTrue(is_blocked_by("Engine/Audio/Scene/Fake.h", "serverbuild", "Engine/Audio"))
        self.assertTrue(is_blocked_by("Engine/Audio/Interfaces/Fake.h", "serverbuild", "Engine/Audio"))
        self.assertFalse(is_blocked_by("Engine/Audio/Interface/Fake.h", "serverbuild", "Engine/Audio"))
        self.assertTrue(is_blocked_by("Engine/Audio/Interface/Fake.h", "core", "Engine/Audio"))

    def test_allowed_header_is_the_only_exception(self) -> None:
        folder = self.find_kind_folder("EditorExtension")
        self.require_none(f"Source/{folder}/Fake.cpp", RHI_HANDLE)
        other = next(header for header in sorted(self.rules.map_guard["editorextension"]) if header.startswith("Engine/Rendering/Graphics/RHI/"))
        self.require_one(other, f"Source/{folder}/Fake.cpp", other)
        self.require_one(other, f"Source/{folder}/Fake.cpp", RHI_HANDLE, **{f"Source/{RHI_HANDLE}": [other]})   # 연 헤더가 막힌 헤더를 끌어온다

    def test_folder_without_guard_row_fails(self) -> None:
        list_problem = self.find_problems("Source/Programs/NewTool/Fake.cpp")
        self.assertTrue(len(list_problem) == 1 and "[target]" in list_problem[0], list_problem)

    def test_stale_table_rows_stop(self) -> None:
        root = get_project_root()
        rule_file = root / TARGET_LAYERS_FILE
        table = require_config(rule_file)
        map_rule = read_guard_rules(table, rule_file, root / TARGET_FOLDER_FILE)
        allow, folder = table["allow"], table["guardFolder"]
        cases = (
            ("Engine/NoSuchMovedFolder", {**map_rule, "engine": [*map_rule["engine"], "Engine/NoSuchMovedFolder"]}, allow, folder),
            ("Engine/NoSuchMovedHeader.h", map_rule, {**allow, "engine": ["Engine/NoSuchMovedHeader.h"]}, folder),
            ("NoSuchFolderName", map_rule, allow, {**folder, "engine": ["NoSuchFolderName"]}),
        )
        list_source_file = [path.removeprefix("Source/") for path in list_repo_files(root) if path.startswith("Source/")]
        for stale, case_rule, case_allow, case_folder in cases:
            with self.subTest(stale=stale), self.assertRaises(ConfigError) as context:
                collect_guards(list_source_file, case_rule, case_allow, case_folder, self.rules.list_module, rule_file)
            self.assertIn(stale, str(context.exception))
        with self.assertRaises(ConfigError):
            collect_dev_allow_headers({"game": ["Editor"]}, {"game": ["Engine/Rendering/Graphics/DebugDraw"]}, {"game": []}, rule_file)


class LayerBoundaryTest(unittest.TestCase):
    """층 · 폴더 · 에디터 View 경계 — 실제 층 표와 저장소 헤더 목록을 읽는다. 타깃 가드와 섞이지 않게 문제 줄의 가드 이름까지 본다."""

    root = get_project_root()
    rules = TargetRuleTest.rules
    list_extension = [module.folder for module in rules.list_module if module.kind == "EditorExtension"]
    layers = read_layer_boundary_rules(root, [path for path in list_repo_files(root) if path.startswith(("Source/", "Test/")) and path.endswith(CPP_LAYERED_SUFFIXES)], list_extension)

    def pick(self, guard: str) -> str:
        """가드 @p guard 가 막는 헤더 하나(`Source/` 기준)."""
        return sorted(header for header in self.layers.map_guard[guard] if header.startswith("Source/"))[0].removeprefix("Source/")

    def require_denied(self, guard: str, path: str, header: str, *includes: str, **through: list[str]) -> None:
        list_problem = find_target_problems({path: list(includes or (header,)), **through}, self.rules, self.layers)
        list_own = [problem for problem in list_problem if problem.startswith(f"{path}:")]   # 거쳐 가는 픽스처 헤더도 자기 경계로 판정된다
        self.assertEqual(1, len(list_own), list_problem)
        self.assertIn(guard, list_own[0])
        self.assertIn(header, list_own[0])

    def require_passed(self, path: str, *includes: str, **through: list[str]) -> None:
        self.assertEqual([], find_target_problems({path: list(includes), **through}, self.rules, self.layers))

    def test_upper_layer_fails_in_lower_layer_and_its_unit_test(self) -> None:
        header = self.pick("EngineLayers.layer11")
        for path in ("Source/Engine/Base/Fake.cpp", "Source/Engine/Base/Fake.h", "Test/Unit/Engine/Base/Fake.cpp"):
            with self.subTest(path=path):
                self.require_denied("EngineLayers.layer11", path, header)
        self.require_passed("Source/Engine/System/Launch/Fake.cpp", header)
        self.require_denied("GameFrameworkLayers.layer5", "Source/Game/Framework/Runtime/Base/Fake.cpp", self.pick("GameFrameworkLayers.layer5"))
        self.require_denied("EditorLayers.layer8", "Source/Editor/Common/Fake.cpp", self.pick("EditorLayers.layer8"))

    def test_core_layer_follows_named_headers_but_not_its_generated_pch(self) -> None:
        header = self.pick("CoreLayers.layer11")
        through = {"Source/Core/CoreMinimal.h": [header], "Source/Core/pch.h": ["Core/CoreMinimal.h"]}
        self.require_denied("CoreLayers.layer11", "Source/Core/Base/Fake.cpp", header, "Core/CoreMinimal.h", **through)
        self.require_passed("Source/Core/Base/Fake.cpp", "pch.h", **through)

    def test_editor_leaf_header_is_open_to_every_layer(self) -> None:
        self.require_passed("Source/Editor/Common/Fake.cpp", "Editor/Common/Workspace/EditorSubsystems.h")

    def test_folder_guard_applies_to_compiled_files_of_the_folder(self) -> None:
        self.require_denied("EngineLayers.folderGuard:World/Physics", "Source/Engine/World/Physics/Fake.cpp", MONOTONIC_CLOCK)
        self.require_passed("Source/Engine/World/Physics/Fake.h", MONOTONIC_CLOCK)
        self.require_denied("GameFrameworkLayers.folderGuard:Character/AI", "Source/Game/Framework/Runtime/Character/AI/Fake.cpp", "Core/Time/WallClock.h")

    def test_model_does_not_see_views(self) -> None:
        header = self.pick("EditorLayers.modelView")
        self.require_denied("EditorLayers.modelView", "Source/Editor/Panels/Fake/Model/Fake.cpp", header)
        allowed = "Editor/Common/GUI/Panel/EditorPanel.h"
        self.require_passed("Source/Editor/Panels/Fake/Model/Fake.cpp", allowed)
        # 연 헤더 자신이 층 경계에 걸리지 않게 같은 층(또는 아래)의 View 헤더를 끌어오게 한다
        layer = self.layers.find_module_layer(f"Source/{allowed}")[2]
        same_layer = next(path.removeprefix("Source/") for path in sorted(self.layers.map_guard["EditorLayers.modelView"])
                          if path.startswith("Source/") and self.layers.find_module_layer(path)[2] <= layer)
        self.require_denied("EditorLayers.modelView", "Source/Editor/Panels/Fake/Model/Fake.cpp", same_layer, allowed, **{f"Source/{allowed}": [same_layer]})

    def test_model_does_not_see_imgui_even_through_a_header(self) -> None:
        model = "Source/Editor/Panels/Fake/Model/Fake.cpp"
        for include in ("imgui.h", "imgui_internal.h", "implot.h", "ImGuizmo.h", "imgui-node-editor/imgui_node_editor.h"):
            with self.subTest(include=include):
                self.require_denied("EditorLayers.modelView", model, "<ImGui>", include)
        bridge = "Editor/Panels/Fake/Model/Bridge.h"
        self.require_denied("EditorLayers.modelView", model, "<ImGui>", bridge, **{f"Source/{bridge}": ["imgui.h"]})
        self.require_denied("EditorLayers.modelView", "Source/Editor/Common/Commands/Fake.cpp", "<ImGui>", "imgui.h")
        extension = "Game/Framework/Plugin/Editor/GameplayTools"
        self.require_denied(f"{extension}.modelView", f"Source/{extension}/Fake/Model/Fake.cpp", "<ImGui>", "imgui.h")
        self.require_passed("Source/Editor/Panels/Fake/Fake.cpp", "imgui.h")

    def test_view_does_not_see_the_model_unless_exempt(self) -> None:
        header = GAME_OBJECT
        self.require_denied("EditorLayers.panelView", "Source/Editor/Panels/Fake/Fake.cpp", header)
        for path in ("Source/Editor/Common/Fake.cpp", "Test/Unit/Editor/Panels/Fake.cpp", "Source/Editor/Fake.cpp"):
            with self.subTest(path=path):
                self.require_passed(path, header)

    def test_extension_module_has_model_and_view_boundary(self) -> None:
        extension = "Game/Framework/Plugin/Editor/GameplayTools"
        view = self.pick(f"{extension}.modelView")
        self.require_denied(f"{extension}.modelView", f"Source/{extension}/Fake/Model/Fake.cpp", view)
        self.require_denied("EditorLayers.panelView", f"Source/{extension}/Fake.cpp", GAME_OBJECT)

    def test_include_form_does_not_change_the_boundary(self) -> None:
        self.assertEqual([MONOTONIC_CLOCK, "vector"], extract_includes(f"#include <{MONOTONIC_CLOCK}>\n  # include <vector>\n"))

    def test_enum_only_generated_file_does_not_include_the_engine(self) -> None:
        self.assertEqual(["Foundation/Reflection/TypeDesc.h"], extract_includes('ENUM()\nenum class A {};\n#include "Fake.cpp.gen.inl"\n'))
        self.assertEqual(["Engine/World/Object/GeneratedCodeIncludes.h"], extract_includes('struct REFLECT() A {};\n#include "Fake.cpp.gen.inl"\n'))


if __name__ == "__main__":
    unittest.main()
