"""
syntax 의 회귀 검사 — 묶음 TU 풀기, 헤더를 거친 TU 고르기, 새 파일의 명령 빌리기, 명령 가르기, 헤더 단독 모드.

실행: python -X utf8 Scripts/verify/tests/test_cpp_syntax_check.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import io
import os
import sys
import tempfile
import time
import unittest
from dataclasses import replace
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.cpp_syntax_check import (DEFAULT_PRESET, PARSER_SOURCE_FOLDERS, REFLECTION_PARSER_PATH, SERVER_PRESET, GeneratedStaleCheck, SyntaxUnit,  # noqa: E402
                           add_first_include, borrow_unit, describe_header_problem, find_export_problems, find_material_graph_rebake, find_new_static_declarations, find_owner_binaries,
                           find_parser_problem, find_reflection_problems, find_stale_guard_layout, find_stale_inlines,
                           find_unit_problems, get_file_time, is_configuration_guard, is_parser_source_changed, is_server_pass_wanted, make_unity_units, make_generated_units,
                           make_header_units, make_include_index, make_parser_arguments, make_units, prepend_include, read_include_dropping_headers, read_link_binaries, read_other_platform_folders,
                           read_reflection_folders, render_config_constants,
                           retarget_layer_guard, retarget_target_guard, rewrite_guard_paths, run_units, select_reflection_inputs, select_units, split_command, strip_arguments, strip_header_arguments,
                           UnitCache, write_tree_config_headers, write_tree_guards)
from common.result_cache import ResultCache  # noqa: E402
from common.compile_database import BUILT_CXX_FOLDERS, added_files, changed_files, find_missing_forced_headers, rewrite_command  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.git import get_main_working_tree, run_git_or_raise  # noqa: E402
from common.layer_table import MODULE_ROOT_FOLDER, read_layer_table  # noqa: E402
from common.project_constants import DIR_TOOLS_REFLECTION_TEMPLATES  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402
from generators.target_guards import make_dev_allow_files, write_guard_set  # noqa: E402
from generators.module_layer_guards import collect_module_layer_guards, get_layer_guard_name  # noqa: E402

SOURCE_ROOT = Path(__file__).resolve().parents[3] / "Source"
CLANG_CL = get_main_working_tree(Path(__file__).resolve().parents[3]) / "Tools/LLVM/bin/clang-cl.exe"   # 워크트리에는 Tools 가 없다


def write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class MaterialGraphRebakeTest(unittest.TestCase):
    def test_compiler_change_without_outputs_reports_rebake(self) -> None:
        compiler = "Source/Dev/Tools/Material/MaterialGraphCompileResult.cpp"
        graph = "Content/game/testbed/materials/matgraph/rim_glow.matgraph.xml"
        self.assertEqual([compiler, graph], find_material_graph_rebake([compiler, "Test/Unit/Dev/Tools/Material/TestX.cpp", graph, "Source/Engine/A.cpp"]))
        self.assertEqual([], find_material_graph_rebake([compiler, "Content/game/hub/shaders/matgraph/rim_glow_00000000.hlsl"]))
        self.assertEqual([], find_material_graph_rebake([compiler, "Content/game/testbed/materials/matgraph/rim_glow.gen.material"]))
        self.assertEqual([], find_material_graph_rebake(["Source/Engine/A.cpp"]))


class MakeUnitsTest(unittest.TestCase):
    def test_unity_entries_open_into_their_files_in_this_tree(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            for root in (main_root, tree_root):
                for name in ("A.cpp", "B.cpp"):
                    write(root / "Source/Core" / name)
            write(main_root / "Source/Core/Gone.cpp")   # 이 트리가 지운 파일
            unity = write(main_root / "build/X/Unity/unity_0_cxx.cxx",
                          "".join(f'#include "{(main_root / "Source/Core" / name).as_posix()}"\n' for name in ("A.cpp", "B.cpp", "Gone.cpp")))
            database = [{"directory": temporary, "file": unity.as_posix(), "command": f"cl -DUNITY -I{main_root}\\Source -I{main_root}\\build\\X\\guards\\core /Foa.obj -c -- {unity}"},
                        {"directory": temporary, "file": (main_root / "Source/Core/A.cpp").as_posix(), "command": "cl -DALONE -c -- A.cpp"}]
            guard_dir = Path(temporary).resolve() / "guard"
            units = make_units(database, main_root, tree_root, guard_dir)
            self.assertEqual(sorted(units), ["source/core/a.cpp", "source/core/b.cpp"])
            self.assertEqual(units["source/core/a.cpp"].arguments, "cl -DALONE")   # 따로 짓는 항목이 앞선다
            self.assertEqual(units["source/core/b.cpp"].arguments, f"cl -DUNITY -I{tree_root}\\Source -I{guard_dir}\\guards\\core")   # 이 트리의 경로와 가드, 산출물 없음
            self.assertEqual(units["source/core/b.cpp"].file, tree_root / "Source/Core/B.cpp")

    def test_test_units_are_checked_and_reached_from_source_headers(self) -> None:
        """테스트 TU 도 모듈 대상에 들어 빌드가 컴파일한다. 바뀐 테스트 .cpp, 그것이 포함하는 Source 헤더, 새 테스트 .cpp(이웃 명령을 빌린다)가 모두 TU 에 닿는다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            for root in (main_root, tree_root):
                write(root / "Source/Engine/Config/Config.h")
                write(root / "Test/Unit/Engine/Config/TestConfig.cpp", '#include "Engine/Config/Config.h"\n')
            fresh = write(tree_root / "Test/Unit/Engine/Config/TestFresh.cpp")
            database = [{"directory": temporary, "file": (main_root / "Test/Unit/Engine/Config/TestConfig.cpp").as_posix(), "command": "cl -DTEST -c -- TestConfig.cpp"}]
            units = make_units(database, main_root, tree_root)
            self.assertEqual(sorted(units), ["test/unit/engine/config/testconfig.cpp"])
            selected, unbuilt = select_units([tree_root / "Source/Engine/Config/Config.h", fresh], units, main_root, tree_root)
            self.assertEqual(sorted(selected), ["test/unit/engine/config/testconfig.cpp", "test/unit/engine/config/testfresh.cpp"])
            self.assertEqual(selected["test/unit/engine/config/testfresh.cpp"].arguments, "cl -DTEST")
            self.assertEqual(unbuilt, [])

    def test_worktree_reads_guards_rebuilt_from_its_own_tables(self) -> None:
        """층 가드 · 타깃 가드는 워크트리 폴더로 바뀌고, 다른 빌드 생성물(리플렉션 gen 폴더)은 본 트리 것이다."""
        main_root, guard_dir = Path("D:/m"), Path("C:/T/sw-guards/1")
        command = (r'cl -ID:\m\build\X\generated\sw\EngineLayerGuards\layer2 "-ID:/m/build/X/generated/sw/EditorPanelViewGuards" -ID:\m\build\X\guards\core'
                   r' -ID:\m\build\X\guards\devallow\editor -ID:\m\build\X\generated\reflection\Engine')
        self.assertEqual(rewrite_guard_paths(command, main_root, guard_dir, rebuild_target_guards=True),
                         r'cl -IC:\T\sw-guards\1\generated\sw\EngineLayerGuards\layer2 "-IC:/T/sw-guards/1/generated/sw/EditorPanelViewGuards" -IC:\T\sw-guards\1\guards\core'
                         r' -IC:\T\sw-guards\1\guards\devallow\editor -ID:\m\build\X\generated\reflection\Engine')
        # 타깃 표가 main 과 같으면 단위 가드는 본 트리 것을 읽는다. 잇는 파일은 Source 절대 경로를 include 하므로 늘 이 트리 것이다.
        self.assertEqual(rewrite_guard_paths(command, main_root, guard_dir, rebuild_target_guards=False),
                         r'cl -IC:\T\sw-guards\1\generated\sw\EngineLayerGuards\layer2 "-IC:/T/sw-guards/1/generated/sw/EditorPanelViewGuards" -ID:\m\build\X\guards\core'
                         r' -IC:\T\sw-guards\1\guards\devallow\editor -ID:\m\build\X\generated\reflection\Engine')
        self.assertEqual(strip_arguments(r"cl -ID:\x\build\guards\m /Fo1.obj -c -- a.cpp"), r"cl -ID:\x\build\guards\m")
        self.assertEqual(add_first_include('"C:/a b/clang-cl.exe" -TP', Path("C:/s")), '"C:/a b/clang-cl.exe" "-IC:/s" -TP')

    def test_layer_table_change_reaches_the_guards(self) -> None:
        """표에서 폴더 층을 맨 아래로 내리면 그 헤더가 층 가드에서 빠진다 — 가드는 표를 읽은 그 자리에서 정해진다(본 트리 빌드에 기대지 않는다)."""
        table = read_layer_table("Engine")
        engine_dir = SOURCE_ROOT / MODULE_ROOT_FOLDER["Engine"]
        key, layer = next((key, layer) for key, layer in table["layer"].items() if layer > 0 and (engine_dir / key).is_dir())
        header = next(path.relative_to(SOURCE_ROOT).as_posix() for path in sorted((engine_dir / key).rglob("*.h")))
        self.assertIn(header, collect_module_layer_guards("Engine")[get_layer_guard_name("Engine", layer)][0])
        lowered = {**table, "layer": {**table["layer"], key: 0}}
        with mock.patch("generators.module_layer_guards.read_layer_table", return_value=lowered):
            self.assertFalse(any(header in list_header for list_header, _ in collect_module_layer_guards("Engine").values()))


class ReflectionPlaceholderTest(unittest.TestCase):
    def test_missing_inline_include_is_reported_and_present_one_reads_a_placeholder(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            tree_root = Path(temporary).resolve()
            write(tree_root / DIR_TOOLS_REFLECTION_TEMPLATES / "FileHeader.tpl", '#include "pch.h"\n#include "Engine/Object/HasSerializeState.h"\n#include "$SourcePath"\n')
            missing = write(tree_root / "Source/Engine/A.cpp", 'REFLECT()\nstruct A\n{\n};\n')
            present = write(tree_root / "Source/Engine/B.cpp", 'ENUM()\nenum class B\n{\n};\n#include "B.cpp.gen.inl"\n')
            plain = write(tree_root / "Source/Engine/C.cpp", "// REFLECT( 가 줄 머리가 아니다\n")
            placeholder_dir = tree_root / "placeholder"
            problems = find_reflection_problems([missing, present, plain], tree_root, placeholder_dir)
            self.assertEqual(len(problems), 1)
            self.assertIn("Source/Engine/A.cpp", problems[0])
            self.assertIn("A.cpp.gen.inl", problems[0])
            self.assertEqual(sorted(path.name for path in placeholder_dir.iterdir()), ["B.cpp.gen.inl"])
            self.assertEqual((placeholder_dir / "B.cpp.gen.inl").read_text(encoding="utf-8"), '#include "Engine/Object/HasSerializeState.h"\n')

    @unittest.skipUnless(CLANG_CL.is_file(), "Tools/LLVM 의 clang-cl 이 없다")
    def test_placeholder_include_trips_the_layer_guard_of_a_low_layer_file(self) -> None:
        """낮은 층 .cpp 에 REFLECT 를 더하면 생성 코드의 include 가 그 층 가드에 걸린다(통합 빌드에서야 드러나던 자리)."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            write(root / "Source/Engine/Object/HasSerializeState.h", "#pragma once\n")
            write(root / "guard/Engine/Object/HasSerializeState.h", '#error "layer guard"\n')
            write(root / "placeholder/Low.cpp.gen.inl", '#include "Engine/Object/HasSerializeState.h"\n')
            source = write(root / "Source/Engine/Low.cpp", '#include "Low.cpp.gen.inl"\n')
            unit = SyntaxUnit(source, temporary, f'"{CLANG_CL}" /nologo -TP -I{root / "guard"} -I{root / "Source"}')
            self.assertTrue(any("layer guard" in line for line in find_unit_problems(replace(unit, arguments=add_first_include(unit.arguments, root / "placeholder")))))


class SelectUnitsTest(unittest.TestCase):
    def test_headers_reach_every_including_unit_and_new_files_borrow_a_command(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            source = tree_root / "Source"
            write(source / "Core/Low.h")
            write(source / "Core/Middle.h", '#include "Core/Low.h"\n')
            write(source / "Core/User.cpp", '#include "Core/Middle.h"\n')
            write(source / "Core/Other.cpp")
            write(source / "Core/Tests/TestNew.cpp")
            write(source / "Core/Web.cpp")
            write(main_root / "Source/Core/Web.cpp")   # 본 트리에도 있는데 DB 에 없다 — 이 구성이 짓지 않는다
            write(source / "Core/Tests/TestOld.cpp")
            units = {f"source/core/{name.lower()}": SyntaxUnit(source / "Core" / name, "d", f"cl -D{Path(name).stem}") for name in ("User.cpp", "Other.cpp", "Tests/TestOld.cpp")}
            selected, unbuilt = select_units([source / "Core/Low.h", source / "Core/Tests/TestNew.cpp", source / "Core/Web.cpp"], units, main_root, tree_root)
            self.assertEqual(sorted(selected), ["source/core/tests/testnew.cpp", "source/core/user.cpp"])
            self.assertEqual(selected["source/core/tests/testnew.cpp"].arguments, "cl -DTestOld")   # 같은 갈래(테스트)의 명령
            self.assertEqual(unbuilt, ["Source/Core/Web.cpp"])
            self.assertIsNone(borrow_unit("Source/Nowhere/X.cpp", units, tree_root))
            # 서버 구성: 자기 폴더에 그 DB 의 TU 가 없으면 위 폴더 명령을 빌리지 않는다(다른 대상의 층 가드).
            self.assertEqual(borrow_unit("Source/Core/Tests/TestNew2.cpp", units, tree_root, same_folder=True).arguments, "cl -DTestOld")
            self.assertIsNone(borrow_unit("Source/Core/Client/New.cpp", units, tree_root, same_folder=True))
            self.assertIsNotNone(borrow_unit("Source/Core/Client/New.cpp", units, tree_root))
            # 아래 Model 폴더의 TU 가 앞에 있어도 자기 폴더 TU 의 명령을 빌린다(Model 층 가드로 보면 뷰 파일이 진다).
            nested = {"source/core/model/edit.cpp": SyntaxUnit(source / "Core/Model/Edit.cpp", "d", "cl -DEdit"), **units}
            self.assertEqual(borrow_unit("Source/Core/NewView.cpp", nested, tree_root).arguments, "cl -DUser")

    def test_layer_guard_follows_this_tree_table_per_file(self) -> None:
        """DB 명령(본 트리 층)의 층 가드를 파일마다 이 트리의 표로 다시 고른다 — 새 폴더로 옮겨 이웃 명령을 빌린 .cpp 와 표에서 키만 바꾼 테스트가 거짓 위반을 내지 않는다."""
        maps = {"Core": {"Base": 0, "Time": 2}, "Engine": {"Base": 0, "Physics": 5}, "GameFramework": {"Base": 0, "Character": 3, "Character/Control/TestX.cpp": 5, "Instance": 5},
                "Editor": {"Common/Asset": 1, "Panels": 4}}
        # 층 K 부분의 명령은 K 보다 위 층마다 그 층 헤더의 가드 폴더를 하나씩 받는다 — 아래는 GameFramework 층 0 부분의 명령이다
        command = r"cl -IC:\T\generated\sw\GameFrameworkLayerGuards\layer3 -IC:\T\generated\sw\GameFrameworkLayerGuards\layer5 -IC:\T\generated\sw\EditorPanelViewGuards"
        with mock.patch("verify.cpp_syntax_check.read_tree_layer_maps", return_value=maps):
            self.assertEqual(retarget_layer_guard(command, "Source/Game/Framework/Runtime/Instance/A.cpp"), r"cl -IC:\T\generated\sw\EditorPanelViewGuards")   # 맨 위 층은 막을 위 층이 없다
            self.assertEqual(retarget_layer_guard(command, "Source/Game/Framework/Runtime/Character/A.cpp"),
                             r"cl -IC:\T\generated\sw\GameFrameworkLayerGuards\layer5 -IC:\T\generated\sw\EditorPanelViewGuards")
            self.assertNotIn("LayerGuards\\layer", retarget_layer_guard(command, "Test/Unit/Game/Framework/Runtime/Character/Control/TestX.cpp"))
            self.assertEqual(retarget_layer_guard("cl -IC:/T/generated/sw/EngineLayerGuards/layer9 -TP", "Source/Engine/Base/B.cpp"), "cl -IC:/T/generated/sw/EngineLayerGuards/layer5 -TP")
            self.assertEqual(retarget_layer_guard(command, "Source/Game/Framework/Client/C.cpp"), command)   # 표가 덮지 않는 파일은 그대로
            core = "cl -IC:/T/generated/sw/CoreLayerGuards/layer2"
            self.assertEqual(retarget_layer_guard(core, "Source/Core/Base/Low.cpp"), core)
            self.assertEqual(retarget_layer_guard(core, "Source/Core/Time/Clock.cpp"), "cl")
            self.assertEqual(retarget_layer_guard(core, "Source/Core/Root.cpp"), "cl")   # Core 바로 아래 .cpp 는 맨 위 층
            self.assertEqual(retarget_layer_guard(core, "Test/Unit/Core/Time/TestClock.cpp"), core)   # Core 테스트는 DB 의 층을 둔다
            self.assertIn("EditorLayerGuards/layer4", retarget_layer_guard("cl -IC:/T/generated/sw/EditorLayerGuards/layer9", "Source/Editor/Common/Asset/Model.cpp"))
            # 파일을 덮지 않는 모듈의 층 가드는 남는다
            mixed = "cl -IC:/T/generated/sw/CoreLayerGuards/layer2 -IC:/T/generated/sw/EngineLayerGuards/layer9 -TP"
            self.assertEqual(retarget_layer_guard(mixed, "Source/Engine/Base/B.cpp"), "cl -IC:/T/generated/sw/CoreLayerGuards/layer2 -IC:/T/generated/sw/EngineLayerGuards/layer5 -TP")

    def test_old_guard_layout_of_main_build_stops(self) -> None:
        """본 트리 빌드가 가드를 옛 꼴(가드마다 폴더, 층 K 부분마다 위 층 전부)로 썼으면 멈춘다 — 이 트리 꼴로 읽으면 가드가 풀리거나 자기 층에 걸린다."""
        with tempfile.TemporaryDirectory() as temporary:
            build = Path(temporary)
            config = build / "generated/sw/config"
            write(config / "TargetLayers.cmake", 'set(SW_TARGET_LAYER_GUARDS "core")\n')
            self.assertIn("SW_TARGET_LAYER_GUARD_UNITS_", find_stale_guard_layout(build))
            write(config / "TargetLayers.cmake", 'set(SW_TARGET_LAYER_GUARDS "core")\nset(SW_TARGET_LAYER_GUARD_UNITS_core "path/Engine")\n')
            write(config / "EngineLayers.cmake", 'set(SW_ENGINE_LAYER_LIST "0;3;5")\n')
            (build / "generated/sw/EngineLayerGuards/layer3").mkdir(parents=True)
            self.assertIsNone(find_stale_guard_layout(build))
            (build / "generated/sw/EngineLayerGuards/layer0").mkdir()
            self.assertIn("layer0", find_stale_guard_layout(build))

    def test_new_module_file_uses_its_module_target_guards(self) -> None:
        """configure 전의 새 모듈 파일이 이웃 타깃(DevTools)의 명령을 빌리면 타깃 가드를 자기 모듈 것(종류 + module/ 의 단위 폴더)으로 바꾼다. 구성 가드(serverbuild)의 단위는 남는다."""
        guards = (("Dev/Features/Tactics/Client", ("devfeature", "module/DevFeature_Client_Tactics")), ("Dev/Features/Tactics", ("devfeature", "module/DevFeature_Tactics")))
        units = {"devtools": ["path/Editor", "devtools"], "devfeature": ["path/Editor", "path/Programs"], "serverbuild": ["serverbuild"], "clientbuild": ["clientbuild"],
                 "module/DevFeature_Client_Tactics": ["module/1", "module/2-aa"], "module/DevFeature_Tactics": ["module/1", "module/2-bb"],
                 "game": ["path/Editor", "game"], "module/SWGame_Hub": ["module/3"]}
        command = r"cl -DX -IC:\B\guards\path\Editor -IC:\B\guards\devtools -IC:\B\guards\serverbuild -IC:\Src"
        with mock.patch("verify.cpp_syntax_check.read_tree_module_guards", return_value=guards), mock.patch("verify.cpp_syntax_check.read_tree_guard_units", return_value=units), \
                mock.patch.object(Path, "is_dir", return_value=True):
            self.assertEqual(retarget_target_guard(command, "Source/Dev/Features/Tactics/Client/A.cpp", "source/dev/tools/b.cpp"),
                             r"cl -DX -IC:\B\guards\path\Editor -IC:\B\guards\path\Programs -IC:\B\guards\module\1 -IC:\B\guards\module\2-aa -IC:\B\guards\serverbuild -IC:\Src")
            self.assertIn(r"guards\module\2-aa", retarget_target_guard(command, "Test/Unit/Dev/Features/Tactics/Client/TestA.cpp", "source/dev/tools/b.cpp"))
            moved = r"cl -IC:\B\guards\path\Editor -IC:\B\guards\module\2-bb"
            self.assertEqual(retarget_target_guard(moved, "Source/Dev/Features/Tactics/New.cpp", "source/dev/features/tactics/old.cpp"), moved)   # 같은 모듈이면 그대로
            self.assertEqual(retarget_target_guard(command, "Source/Dev/Tools/New.cpp", "source/dev/tools/b.cpp"), command)   # 모듈 밖이면 그대로
        # 넣을 단위 폴더가 없으면(단위 꼴 전에 configure 한 본 트리) 가드가 말없이 풀리지 않게 멈춘다
        with mock.patch("verify.cpp_syntax_check.read_tree_module_guards", return_value=guards), mock.patch("verify.cpp_syntax_check.read_tree_guard_units", return_value=units), \
                mock.patch.object(Path, "is_dir", return_value=False), self.assertRaises(RuntimeError):
            retarget_target_guard(command, "Source/Dev/Features/Tactics/Client/A.cpp", "source/dev/tools/b.cpp")
        game = (("Game/Samples/Hub", ("game", "module/SWGame_Hub")),)
        borrowed = r"cl -IC:\B\guards\devallow\game -IC:\B\guards\module\9 -IC:\B\guards\path\Editor -IC:\B\guards\game"
        with mock.patch("verify.cpp_syntax_check.read_tree_module_guards", return_value=game), mock.patch("verify.cpp_syntax_check.read_dev_allow_guards", return_value=frozenset({"game"})), \
                mock.patch("verify.cpp_syntax_check.read_tree_guard_units", return_value=units), mock.patch.object(Path, "is_dir", return_value=True):
            # 게임의 개발 전용 .cpp 는 `[devAllow]` 잇는 폴더를 앞에 둔 채 자기 모듈 가드로 바뀐다(CMake sw_allow_dev_headers).
            self.assertEqual(retarget_target_guard(borrowed, "Source/Game/Samples/Hub/Dev/A.cpp", "source/game/samples/old/b.cpp"),
                             r"cl -IC:\B\guards\devallow\game -IC:\B\guards\path\Editor -IC:\B\guards\game -IC:\B\guards\module\3")
            self.assertNotIn("devallow", retarget_target_guard(borrowed, "Source/Game/Samples/Hub/A.cpp", "source/game/samples/old/b.cpp"))
            # 워크트리는 잇는 폴더만 자기 가드 폴더에 있다 — 단위 가드는 본 트리 뿌리를 지킨다.
            split = r"cl -IC:\T\guards\devallow\game -IC:\B\guards\module\9 -IC:\B\guards\path\Editor -IC:\B\guards\game"
            self.assertEqual(retarget_target_guard(split, "Source/Game/Samples/Hub/Dev/A.cpp", "source/game/samples/old/b.cpp"),
                             r"cl -IC:\T\guards\devallow\game -IC:\B\guards\path\Editor -IC:\B\guards\game -IC:\B\guards\module\3")

    def test_server_pass_reflection_input_uses_only_its_own_folder(self) -> None:
        """서버 응답 파일에 없는 리플렉션 헤더(Renderer)는 서버 구성에서 위 폴더 대상(Engine 층 0)을 빌리지 않는다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            header = write(tree_root / "Source/Engine/Renderer/Frame/Settings.h", "REFLECT()\nstruct S\n{\n};\n")
            map_folder = {f"{main_root.as_posix().lower()}/source/engine/core/a.h": Path("gen/Engine")}
            self.assertEqual(select_reflection_inputs([header], map_folder, main_root, tree_root), {Path("gen/Engine"): ["Source/Engine/Renderer/Frame/Settings.h"]})
            self.assertEqual(select_reflection_inputs([header], map_folder, main_root, tree_root, same_folder=True), {})

    def test_header_without_including_unit_is_reported(self) -> None:
        """포함하는 TU 가 없는 헤더는 건너뜀으로 돌려준다. 앞 헤더가 같은 길을 먼저 훑어도 뒤 헤더의 닿음을 따로 본다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            source = tree_root / "Source"
            write(source / "Core/Low.h")
            write(source / "Core/Middle.h", '#include "Core/Low.h"\n')
            write(source / "Core/User.cpp", '#include "Core/Middle.h"\n')
            write(source / "Core/Orphan.h")
            write(source / "Core/Fresh.h")
            write(source / "Core/Fresh.cpp", '#include "Core/Fresh.h"\n')   # DB 에 없는 새 .cpp 만 포함한다 — 명령을 빌려 닿는다
            units = {"source/core/user.cpp": SyntaxUnit(source / "Core/User.cpp", "d", "cl")}
            list_file = [source / "Core/Middle.h", source / "Core/Low.h", source / "Core/Orphan.h", source / "Core/Fresh.h", source / "Core/Fresh.cpp"]
            selected, unbuilt = select_units(list_file, units, main_root, tree_root)
            self.assertEqual(sorted(selected), ["source/core/fresh.cpp", "source/core/user.cpp"])
            self.assertEqual(unbuilt, ["Source/Core/Orphan.h"])

    def test_pch_users_are_selected_when_the_pch_closure_drops_include(self) -> None:
        """pch 묶음 헤더가 include 줄을 빼면 그 pch 를 /FI 로 받는 TU 를 모두 고른다(w-perf: 엔진 pch 에서 헤더 다섯을 뺀 변경이 `#include` 로 닿는 TU 만 골랐다).
        본 트리 TU 는 `cmake_pch.hxx` 를, 워크트리 TU 는 푼 pch 헤더를 강제 포함한다. 선언만 바꾼 변경은 `#include` 로 닿는 TU 만 본다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            source = tree_root / "Source"
            write(source / "Engine/pch.h", '#include "Engine/Base/SharedPch.h"\n')
            write(source / "Engine/Base/SharedPch.h", '#include "Core/Map.h"\n')
            write(source / "Engine/Direct.cpp", '#include "pch.h"\n#include "Engine/Base/SharedPch.h"\n')
            write(source / "Engine/ViaPch.cpp", '#include "pch.h"\n')
            write(source / "Engine/MainTree.cpp", '#include "pch.h"\n')
            write(source / "Core/Plain.cpp")
            main_pch = write(main_root / "Source/Engine/pch.h")
            pch_entry = write(main_root / "build/X/Engine.dir/cmake_pch.hxx", f'#include "{main_pch.as_posix()}"\n')
            units = {"source/engine/direct.cpp": SyntaxUnit(source / "Engine/Direct.cpp", "d", f"cl /FI{(source / 'Engine/pch.h').as_posix()}"),
                     "source/engine/viapch.cpp": SyntaxUnit(source / "Engine/ViaPch.cpp", "d", f"cl /FI{(source / 'Engine/pch.h').as_posix()}"),
                     "source/engine/maintree.cpp": SyntaxUnit(source / "Engine/MainTree.cpp", "d", f'cl /FI"{pch_entry.as_posix()}"'),
                     "source/core/plain.cpp": SyntaxUnit(source / "Core/Plain.cpp", "d", "cl")}
            changed = [source / "Engine/Base/SharedPch.h"]
            self.assertEqual(sorted(select_units(changed, units, main_root, tree_root)[0]), ["source/engine/direct.cpp"])
            dropping = frozenset({"source/engine/base/sharedpch.h"})
            self.assertEqual(sorted(select_units(changed, units, main_root, tree_root, include_dropping=dropping)[0]),
                             ["source/engine/direct.cpp", "source/engine/maintree.cpp", "source/engine/viapch.cpp"])
            # 강제 포함 헤더 자체가 바뀌면 줄을 빼지 않아도 그 TU 를 모두 본다.
            self.assertEqual(sorted(select_units([source / "Engine/pch.h"], units, main_root, tree_root)[0]),
                             ["source/engine/direct.cpp", "source/engine/maintree.cpp", "source/engine/viapch.cpp"])

    def test_dropped_include_lines_are_read_from_the_diff(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            run_git_or_raise(["init", "-q"], cwd=root)
            write(root / "Source/A.h", '#include "Core/X.h"\n#include "Core/Y.h"\n')
            write(root / "Source/B.h", '#include "Core/X.h"\nint b;\n')
            run_git_or_raise(["add", "."], cwd=root)
            run_git_or_raise(["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "a"], cwd=root)
            write(root / "Source/A.h", '#include "Core/Y.h"\n')               # 뺐다
            write(root / "Source/B.h", 'int b;\n#include "Core/X.h"\n')       # 옮겼을 뿐이다
            self.assertEqual(read_include_dropping_headers(root, "HEAD"), {"source/a.h"})


class HeaderModeTest(unittest.TestCase):
    def test_pch_forced_includes_and_layer_guards_go_and_module_parts_stay(self) -> None:
        tree_root = Path("D:/t")
        arguments = ('cl /FID:/t/build/X/cmake_pch.hxx /FID:/t/Source/Engine/pch.h "/FID:/t/build/gen/FlagOps.gen.h"'
                     r' -ID:\t\build\X\generated\sw\CoreLayerGuards\layer3 -ID:\t\build\X\guards\core -TP')
        self.assertEqual(strip_header_arguments(arguments, tree_root), r'cl "/FID:/t/build/gen/FlagOps.gen.h" -ID:\t\build\X\guards\core -TP')

    def test_failure_names_the_missing_declaration(self) -> None:
        lines = describe_header_problem("Source/Core/B.h", ["B.h(2,1): error: unknown type name 'Foo'"])
        self.assertEqual(lines[0], "헤더 Source/Core/B.h 가 'Foo' 의 선언을 스스로 include 하지 않는다")
        lines = describe_header_problem("Source/Core/C.h", [r"D:\t\Source\Core/B.h(2,1): error: unknown type name 'Foo'"])
        self.assertEqual(lines[0], "헤더 Source/Core/B.h 가 'Foo' 의 선언을 스스로 include 하지 않는다 (Source/Core/C.h 를 거쳐)")
        lines = describe_header_problem("Source/Core/B.h", ["B.h(2,1): error: redefinition of 'Foo'"])
        self.assertEqual(lines[0], "헤더 Source/Core/B.h 가 단독으로 컴파일되지 않는다")

    @unittest.skipUnless(CLANG_CL.is_file(), "Tools/LLVM 의 clang-cl 이 없다")
    def test_header_without_include_fails_and_fixed_header_passes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            tree_root = Path(temporary).resolve()
            source = tree_root / "Source"
            write(source / "Core/A.h", "#pragma once\nstruct Foo {};\n")
            header = write(source / "Core/B.h", "#pragma once\nstruct Bar { Foo foo; };\n")
            write(source / "Core/User.cpp", '#include "Core/A.h"\n#include "Core/B.h"\n')   # 앞 include 가 빠진 것을 가린다
            # PCH 가 A.h 를 끌어오는 모듈 명령 — 헤더 모드는 이것을 빼야 빠진 include 를 본다.
            units = {"source/core/user.cpp": SyntaxUnit(source / "Core/User.cpp", temporary, f'"{CLANG_CL}" /nologo -TP -I{source} /FI{(source / "Core/A.h").as_posix()}')}
            work_folder = tree_root / "work"
            work_folder.mkdir()
            selected, unbuilt, other = make_header_units([header], units, tree_root, work_folder, set())
            self.assertEqual((list(selected), unbuilt, other), (["Source/Core/B.h"], [], []))
            self.assertTrue(any("Foo" in line for line in find_unit_problems(selected["Source/Core/B.h"])))
            write(header, '#pragma once\n#include "Core/A.h"\nstruct Bar { Foo foo; };\n')
            self.assertEqual(find_unit_problems(selected["Source/Core/B.h"]), [])
            # 구성 전용 헤더가 스스로 멈춘 것은 빠진 include 가 아니다.
            write(header, '#pragma once\n#if !defined( X )\n#error "X only"\n#endif\n')
            self.assertTrue(is_configuration_guard(header, find_unit_problems(selected["Source/Core/B.h"])))

    def test_other_platform_folders_are_skipped(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            tree_root = Path(temporary).resolve()
            source = tree_root / "Source"
            headers = [write(source / "Engine/Window" / name) for name in ("Android/AndroidJNI.h", "Windows/Win32Window.h")]
            units = {"source/engine/window/window.cpp": SyntaxUnit(source / "Engine/Window/Window.cpp", temporary, "cl")}
            selected, unbuilt, other = make_header_units(headers, units, tree_root, tree_root, {"Android", "Linux"})
            self.assertEqual((list(selected), unbuilt, other), (["Source/Engine/Window/Windows/Win32Window.h"], [], ["Source/Engine/Window/Android/AndroidJNI.h"]))
            self.assertNotIn("Windows", read_other_platform_folders(Path(__file__).resolve().parents[3]))


class ReflectionTest(unittest.TestCase):
    def test_inputs_find_their_target_and_new_files_borrow_the_nearest_one(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            generated = main_root / "build/X/generated"
            listed = (main_root / "Source/Engine/Fog/Fog.h").as_posix()
            write(generated / "Old/ReflectionParser.rsp", f"--input\n{listed}\n")
            response = write(generated / "Engine/ReflectionParser.rsp", f"--input\n{listed}\n--output\n{generated / 'Engine'}\n")
            os.utime(response, (time.time() + 10, time.time() + 10))   # 지운 대상의 남은 폴더(Old)보다 새것이 앞선다
            map_folder = read_reflection_folders(generated)
            self.assertEqual(map_folder, {listed.lower(): generated / "Engine"})
            files = [write(tree_root / "Source/Engine/Fog/Fog.h"), write(tree_root / "Source/Engine/Fog/Sub/New.h", "\nREFLECT()\nstruct A {};\n"),
                     write(tree_root / "Source/Engine/Fog/Plain.h", "struct B {};\n"), write(tree_root / "Source/Other/New.h", "ENUM()\nenum class E {};\n")]
            self.assertEqual(select_reflection_inputs(files, map_folder, main_root, tree_root),
                             {generated / "Engine": ["Source/Engine/Fog/Fog.h", "Source/Engine/Fog/Sub/New.h"]})   # 매크로 없는 헤더 · 대상을 못 찾는 폴더는 뺀다

    def test_parser_arguments_take_this_tree_inputs_and_a_scratch_output(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            folder = main_root / "build/X/generated/Engine"
            main_text = main_root.as_posix()
            write(folder / "ReflectionParser.rsp", f"--input\n{main_text}/Source/A.h\n--output\n{folder.as_posix()}\n--module\nEngine\n--module-local\n"
                                                   f"--config\n{main_text}/Config/p.json\n--depfile\n{folder.as_posix()}/ReflectionParser.d\n")
            write(folder / "ReflectionParser.target.rsp", f"--target-arg\n-DX\n--include\n{main_text}/build/X/guards/engine\n--include\n{main_text}/Source\n")
            output = Path(temporary).resolve() / "work/Engine"
            self.assertEqual(make_parser_arguments(folder, ["Source/B.h"], output, main_root, tree_root),
                             ["--input", (tree_root / "Source/B.h").as_posix(), "--output", output.as_posix(), "--module", "Engine", "--module-local",
                              "--config", f"{tree_root.as_posix()}/Config/p.json", "--depfile", (output / "ReflectionParser.d").as_posix(),
                              "--target-arg", "-DX", "--include", f"{tree_root.as_posix()}/Source"])

    def test_parser_source_change_and_include_order(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            for root in (main_root, tree_root):
                write(root / PARSER_SOURCE_FOLDERS[0] / "A.cpp", "int a;\n")
            self.assertFalse(is_parser_source_changed(main_root, tree_root))
            write(tree_root / PARSER_SOURCE_FOLDERS[1] / "Key.xxx", "Property\n")
            self.assertTrue(is_parser_source_changed(main_root, tree_root))
        self.assertEqual(prepend_include('"C:/a b/clang-cl.exe" /nologo -ID:/build/gen', [Path("D:/w/Engine")]), '"C:/a b/clang-cl.exe" "-ID:/w/Engine" /nologo -ID:/build/gen')

    def test_generated_sources_borrow_the_unity_command(self) -> None:
        """생성 파일은 본 트리가 그것을 짓는 묶음 TU 의 명령으로 본다. 헤더 폴더 TU 의 층 가드는 받지 않는다."""
        with tempfile.TemporaryDirectory() as temporary:
            tree_root = Path(temporary).resolve()
            work = tree_root / "work"
            folder = Path("D:/b/generated/Engine")
            write(work / "Engine/Fog.gen.cpp")
            database = [{"file": "D:\\b\\generated\\Engine\\ReflectionBundle.0.cpp", "directory": "d", "command": "cl -DBUNDLE /c D:\\b\\generated\\Engine\\ReflectionBundle.0.cpp"},
                        {"file": "D:/b/generated/Engine/ReflectionBundle.1.cpp", "directory": "d", "command": "cl -DOTHER /c D:/b/generated/Engine/ReflectionBundle.1.cpp"},
                        {"file": "D:/a/Source/Engine/Fog/Fog.cpp", "directory": "d", "command": "cl -Ilayer2 /c D:/a/Source/Engine/Fog/Fog.cpp"}]
            bundles = make_unity_units(database, Path("D:/a"), tree_root)
            self.assertEqual(sorted(bundles), ["d:/b/generated/engine/.gen.cpp"])
            selected = make_generated_units({folder: ["Source/Engine/Fog/Fog.h", "Source/Engine/Fog/Fog.cpp"]}, work, bundles)
            self.assertEqual(list(selected), ["Source/Engine/Fog/Fog.h.gen.cpp"])   # 없는 meta 는 뺀다
            self.assertEqual(selected["Source/Engine/Fog/Fog.h.gen.cpp"].file, work / "Engine/Fog.gen.cpp")
            self.assertIn("-DBUNDLE", selected["Source/Engine/Fog/Fog.h.gen.cpp"].arguments)


class StaleGeneratedTest(unittest.TestCase):
    """본 트리 inl 의 스탬프와 이 트리를 견줘 낡은 생성물을 가린다(옛 생성 코드가 낸 거짓 오류를 진짜 오류와 섞지 않는다)."""

    def make_roots(self, temporary: str) -> tuple[Path, Path, Path, Path]:
        main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
        for root in (main_root, tree_root):
            write(root / "Source/Engine/A.cpp", 'REFLECT()\nstruct A {};\n#include "A.cpp.gen.inl"\n')
            write(root / "Source/Engine/Dep.h", "#pragma once\n")
        folder = main_root / "build/X/generated/Engine"
        main_text = main_root.as_posix()
        stamp = write(folder / "A.cpp.gen.inl.stamp", f"{main_text}/Source/Engine/A.cpp\ninput {get_file_time(main_root / 'Source/Engine/A.cpp')}\nargs 1\ntype A\n"
                                                      f"dep {get_file_time(main_root / 'Source/Engine/Dep.h')} {main_text}/Source/Engine/Dep.h\n")
        return main_root, tree_root, folder, stamp

    def test_manifest_inputs_and_dependencies_decide_stale(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root, folder, stamp = self.make_roots(temporary)
            self.assertIsNone(GeneratedStaleCheck(main_root, tree_root, 0).find_reason(stamp))
            self.assertIn("파서", GeneratedStaleCheck(main_root, tree_root, get_file_time(stamp) + 1).find_reason(stamp))
            self.assertIn("없다", GeneratedStaleCheck(main_root, tree_root, 0).find_reason(folder / "B.cpp.gen.inl.stamp"))
            write(tree_root / "Source/Engine/Dep.h", "#pragma once\nstruct Changed {};\n")   # 이 트리가 의존 헤더를 바꿨다
            self.assertEqual(GeneratedStaleCheck(main_root, tree_root, 0).find_reason(stamp), "이 트리가 Source/Engine/Dep.h 를 바꿨다")
            self.assertIsNone(GeneratedStaleCheck(main_root, main_root, 0).find_reason(stamp))   # 본 트리 모드는 글을 견주지 않는다
            later = time.time() + 10
            os.utime(main_root / "Source/Engine/A.cpp", (later, later))   # 본 트리가 생성 뒤에 고쳤다
            self.assertEqual(GeneratedStaleCheck(main_root, main_root, 0).find_reason(stamp), "본 트리 Source/Engine/A.cpp 가 생성 뒤에 바뀌었다")

    def test_selected_reflection_sources_with_stale_inlines(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root, folder, _ = self.make_roots(temporary)
            write(tree_root / "Source/Engine/Plain.cpp")
            selected = {f"source/engine/{name.lower()}": SyntaxUnit(tree_root / "Source/Engine" / name, "d", "cl") for name in ("A.cpp", "Plain.cpp")}
            map_folder = {f"{main_root.as_posix().lower()}/source/engine/a.cpp": folder}
            stale_check = GeneratedStaleCheck(main_root, tree_root, 0)
            self.assertEqual(find_stale_inlines(selected, map_folder, main_root, tree_root, stale_check), {})
            write(tree_root / "Source/Engine/A.cpp", 'REFLECT()\nstruct A { int x; };\n#include "A.cpp.gen.inl"\n')
            self.assertEqual(find_stale_inlines(selected, map_folder, main_root, tree_root, GeneratedStaleCheck(main_root, tree_root, 0)),
                             {"source/engine/a.cpp": "이 트리가 Source/Engine/A.cpp 를 바꿨다"})   # 리플렉션 입력이 아닌 Plain.cpp 는 보지 않는다

    def test_failure_on_stale_generated_code_is_skipped(self) -> None:
        class Admission:
            cpu_limit, peak = 2, 2

            def run(self, function, unit):   # noqa: ANN001, ANN201 - MemoryAdmission 자리
                return function(unit)

        selected = {"source/a.cpp": SyntaxUnit(Path("a.cpp"), "d", "cl"), "source/b.cpp": SyntaxUnit(Path("b.cpp"), "d", "cl")}
        args = mock.Mock(define=[])
        with mock.patch("verify.cpp_syntax_check.compile_unit", return_value=(["a.cpp.gen.inl(3,1): error: no member named 'gone'"], [])), \
             mock.patch("verify.cpp_syntax_check.lower_priority"), mock.patch("sys.stdout", new_callable=io.StringIO) as output:
            self.assertEqual(run_units(selected, args, Admission(), lambda key, lines: [key], {"source/a.cpp": "이 트리가 X 를 바꿨다", "source/b.cpp": "y"}), ExitCode.PASSED)
            self.assertEqual(run_units(selected, args, Admission(), lambda key, lines: [key], {"source/a.cpp": "x"}), ExitCode.FAILURE)
        self.assertIn("건너뜀(생성물 낡음) source/a.cpp: 이 트리가 X 를 바꿨다", output.getvalue())
        self.assertIn("건너뜀(생성물 낡음) 2개", output.getvalue())

    def test_passed_units_are_not_compiled_again_until_a_read_file_changes(self) -> None:
        """통과한 TU 만 적고, 읽은 파일이 모두 같으면 다시 컴파일하지 않는다. 진 TU · 낡은 생성물을 읽은 TU 는 적지 않는다."""
        class Admission:
            cpu_limit, peak = 2, 2

            def run(self, function, unit):   # noqa: ANN001, ANN201 - MemoryAdmission 자리
                return function(unit)

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            compiler, header = write(root / "Tools/clang-cl.exe", "v1"), write(root / "Source/A.h", "a")
            units = {name: SyntaxUnit(write(root / f"Source/{name}.cpp", name), str(root), f"{compiler.as_posix()} -c") for name in ("good", "bad", "stale")}
            compiled: list[str] = []

            def fake_compile(unit: SyntaxUnit) -> tuple[list[str], list[str]]:
                compiled.append(unit.file.stem)
                return (["x.cpp(1,1): error: e"], []) if unit.file.stem == "bad" else ([], [str(unit.file), str(header)])

            def run_once() -> int:
                compiled.clear()
                unit_cache = UnitCache(ResultCache(root / "cache", root, root), "base")
                with mock.patch("verify.cpp_syntax_check.compile_unit", side_effect=fake_compile), mock.patch("verify.cpp_syntax_check.lower_priority"), \
                     mock.patch("sys.stdout", new_callable=io.StringIO):
                    return run_units(units, mock.Mock(define=[]), Admission(), lambda key, lines: [key], {"stale": "낡음"}, unit_cache)

            self.assertEqual(run_once(), ExitCode.FAILURE)
            self.assertEqual(sorted(compiled), ["bad", "good", "stale"])
            self.assertEqual(run_once(), ExitCode.FAILURE)
            self.assertEqual(sorted(compiled), ["bad", "stale"], "통과한 good 만 적중")
            write(header, "changed")
            run_once()
            self.assertEqual(sorted(compiled), ["bad", "good", "stale"], "읽은 헤더가 바뀌었다")
            write(compiler, "v2")
            run_once()
            self.assertIn("good", compiled, "컴파일러가 바뀌었다")


class TreeGuardTest(unittest.TestCase):
    def test_same_guard_set_is_not_written_again(self) -> None:
        """층 가드 묶음이 지난 실행과 같으면 가드 폴더를 다시 대조하지 않고, 묶음이 바뀌면 쓴다."""
        with tempfile.TemporaryDirectory() as temporary:
            guard_dir = Path(temporary).resolve()
            map_guard = {"CoreLayerGuards/layer1": (["Core/A.h"], "#error x")}
            with mock.patch("verify.cpp_syntax_check.collect_all_module_layer_guards", side_effect=lambda: dict(map_guard)), \
                 mock.patch("verify.cpp_syntax_check.collect_editor_guards", return_value={}), mock.patch("verify.cpp_syntax_check.read_editor_layer_rules"), \
                 mock.patch("verify.cpp_syntax_check.write_guard_set") as write_guard_set, \
                 mock.patch("verify.cpp_syntax_check.write_dev_allow_folders") as write_dev_allow_folders:
                write_tree_guards(guard_dir, False)
                write_tree_guards(guard_dir, False)
                self.assertEqual(write_guard_set.call_count, 1)
                map_guard["CoreLayerGuards/layer1"] = (["Core/A.h", "Core/B.h"], "#error x")
                write_tree_guards(guard_dir, False)
                self.assertEqual(write_guard_set.call_count, 2)
                # 타깃 표가 main 과 같아도 잇는 파일은 실행마다 이 트리 것으로 맞춘다(스탬프가 같으면 쓰지 않는다)
                self.assertEqual(write_dev_allow_folders.call_count, 3)

    def test_dev_allow_files_include_the_given_source(self) -> None:
        """잇는 파일은 받은 Source 의 그 헤더를 include 한다 — 워크트리는 자기 Source 를 넘겨 main 헤더를 읽지 않는다."""
        with tempfile.TemporaryDirectory() as temporary:
            guard_dir, tree_source = Path(temporary).resolve() / "guards", Path(temporary).resolve() / "tree" / "Source"
            write_guard_set(guard_dir, make_dev_allow_files(tree_source, {"game": ["Dev/A.h"]}))
            self.assertEqual((guard_dir / "devallow/game/Dev/A.h").read_text(encoding="utf-8"), f'#include "{tree_source.as_posix()}/Dev/A.h"\n')


class IncludeIndexCacheTest(unittest.TestCase):
    def test_cached_includes_are_read_again_only_when_time_or_size_changes(self) -> None:
        """역 포함 표 캐시는 시각 · 크기가 같은 파일을 다시 읽지 않고, 시각이 바뀌면 새 include 를 본다. 막 고친 파일은 캐시에 두지 않는다."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            cache_folder = root / "cache"
            (root / "Source").mkdir()
            header_a, header_b, source = root / "Source/A.h", root / "Source/B.h", root / "Source/C.cpp"
            header_a.write_text("", encoding="utf-8")
            header_b.write_text("", encoding="utf-8")
            source.write_text('#include "A.h"\n', encoding="utf-8")
            old_ns = time.time_ns() - 60 * 1_000_000_000
            os.utime(source, ns=(old_ns, old_ns))
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("A.h"), [source])
            # 크기 · 시각이 같으면 내용이 바뀌어도 캐시를 믿는다(ninja 와 같은 판정) — 캐시가 쓰였다는 증거다.
            source.write_text('#include "B.h"\n', encoding="utf-8")
            os.utime(source, ns=(old_ns, old_ns))
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("A.h"), [source])
            with mock.patch("common.compile_database.INCLUDE_CACHE_FORMAT", "test-next"):   # 꼴이 바뀌면 옛 목록을 믿지 않는다
                self.assertEqual(make_include_index(root, cache_folder).get_including_files("B.h"), [source])
            os.utime(source, ns=(old_ns + 1_000_000_000, old_ns + 1_000_000_000))
            index = make_include_index(root, cache_folder)
            self.assertEqual(index.get_including_files("A.h"), [])
            self.assertEqual(index.get_including_files("B.h"), [source])
            # 막 고친 파일(racy)은 시각을 적지 않아, 같은 크기 · 시각으로 또 고쳐도 다음 실행이 다시 읽는다.
            source.write_text('#include "A.h"\n', encoding="utf-8")
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("A.h"), [source])
            stat = source.stat()
            source.write_text('#include "B.h"\n', encoding="utf-8")
            os.utime(source, ns=(stat.st_atime_ns, stat.st_mtime_ns))
            self.assertEqual(make_include_index(root, cache_folder).get_including_files("B.h"), [source])


class ConfigHeaderTest(unittest.TestCase):
    def test_tree_generators_write_config_headers_without_guards(self) -> None:
        """본 트리 빌드에 없는 생성 헤더(AutomationReportKeys.gen.h 류)를 이 트리 원본으로 쓴다. 가드 생성기는 `write_tree_guards` 몫이라 돌지 않는다."""
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary).resolve() / "tree"
            main_config = write(Path(temporary).resolve() / "main/ConfigConstants.h", '    inline constexpr const utf8* kShippingGameName = "";\n').parent
            self.assertEqual(write_tree_config_headers(output, main_config), [])
            self.assertTrue((output / "sw/config/AutomationReportKeys.gen.h").is_file())
            self.assertIn('kFileActiveGame = "ActiveGame.txt"', (output / "sw/config/ConfigConstants.h").read_text(encoding="utf-8"))
            self.assertEqual(sorted(path.name for path in output.iterdir()), ["sw"])
            self.assertEqual(sorted(path.name for path in (output / "sw").iterdir()), ["config"])

    def test_constants_come_from_this_tree_and_configure_values_from_the_main_header(self) -> None:
        """틀이 새 상수를 더하면 본 트리 헤더에 없어도 이 트리 값으로 채운다. configure 가 셈하는 값은 본 트리 헤더의 같은 꼴 줄이고, 없으면 짐작하지 않고 멈춘다."""
        template = 'a = "@SW_FILE_ACTIVE_GAME@/@SW_DIR_CONFIG@";\nb = "@SW_SHIPPING_GAME_NAME@";\n'
        self.assertEqual(render_config_constants(template, 'x\r\nb = "Hub";\r\n'), 'a = "ActiveGame.txt/Config";\nb = "Hub";\n')
        with self.assertRaises(GeneratorError):
            render_config_constants(template, 'a = "old";\n')


class ChangedBaseTest(unittest.TestCase):
    def test_changes_count_from_the_merge_base_not_the_moved_base(self) -> None:
        """기준(main)이 갈래보다 앞서 가도 기준에만 들어온 파일은 고르지 않는다(남의 오류가 섞여 작업자가 "무관한 오류" 로 넘겼다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            git = ["-c", "user.name=t", "-c", "user.email=t@localhost", "-c", "core.autocrlf=false"]
            run_git_or_raise(["init", "-q", "-b", "base"], cwd=root)
            write(root / "Source/Core/Old.h")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "a"], cwd=root)
            run_git_or_raise(["checkout", "-q", "-b", "work"], cwd=root)
            write(root / "Source/Core/Mine.cpp")
            write(root / "Test/Unit/Core/TestMine.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "mine"], cwd=root)
            run_git_or_raise(["checkout", "-q", "base"], cwd=root)
            write(root / "Source/Core/Theirs.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "theirs"], cwd=root)
            run_git_or_raise(["checkout", "-q", "work"], cwd=root)
            write(root / "Source/Core/Old.h", "// 작업 트리\n")
            self.assertEqual(sorted(path.name for path in changed_files(root, "base")), ["Mine.cpp", "Old.h"])
            self.assertEqual(added_files(root, "base"), {"source/core/mine.cpp"})   # tidy 는 Source 만 본다
            self.assertEqual(sorted(path.name for path in changed_files(root, "base", BUILT_CXX_FOLDERS)), ["Mine.cpp", "Old.h", "TestMine.cpp"])
            self.assertEqual(added_files(root, "base", BUILT_CXX_FOLDERS), {"source/core/mine.cpp", "test/unit/core/testmine.cpp"})


class ParserAndServerPassTest(unittest.TestCase):
    def test_missing_or_older_parser_is_a_problem(self) -> None:
        """파서가 없거나 파서 소스보다 오래되면 리플렉션 단계를 통과시키지 않는다(`PROPERTY( Units = m / s )` 가 통합 빌드에서야 드러났다)."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root = Path(temporary).resolve()
            parser = main_root / "build/X" / REFLECTION_PARSER_PATH
            self.assertIn("없다", find_parser_problem(parser, main_root))
            source = write(main_root / PARSER_SOURCE_FOLDERS[0] / "Parse/A.cpp", "int a;\n")
            write(parser)
            past = time.time() - 100
            os.utime(source, (past, past))
            self.assertIsNone(find_parser_problem(parser, main_root))
            os.utime(source, (time.time() + 100, time.time() + 100))
            self.assertEqual(find_parser_problem(parser, main_root), f"본 트리 {PARSER_SOURCE_FOLDERS[0]}/Parse/A.cpp 가 ReflectionParser.exe 보다 새것이다")

    def test_server_pass_runs_only_for_changed_files_of_the_default_preset(self) -> None:
        def make(**overrides: object) -> mock.Mock:
            return mock.Mock(**{"preset": DEFAULT_PRESET, "all": False, "rest": False, "define": [], "headers": None, **overrides})

        self.assertTrue(is_server_pass_wanted(make()))
        for overrides in ({"preset": "Ninja-Release-ASan"}, {"all": True}, {"rest": True}, {"define": ["SW_ENABLE_STL_CONTAINER"]}, {"headers": []}):
            self.assertFalse(is_server_pass_wanted(make(**overrides)), overrides)
        self.assertNotEqual(SERVER_PRESET, DEFAULT_PRESET)


class ExportBoundaryTest(unittest.TestCase):
    """DLL 경계: 내보내지 않은 형식의 새 정적 함수를 다른 바이너리가 부르면 링크가 진다(DevTools → ShaderBackendCall 이 통합 빌드에서야 드러났다)."""

    def test_new_static_declarations_of_classes_without_export(self) -> None:
        text = ("namespace sw\n{\n"
                "    struct Plain\n    {\n"
                "        static int32 make( int32 a );\n"                      # 5: 찾는다
                "        [[nodiscard]] static const utf8* find(\n            int32 b );\n"   # 6: 여러 줄 선언
                "        static int32 inlineBody() { return 1; }\n"            # 8: 몸이 있다
                "        static constexpr int32 kCount = 3;\n"                 # 9
                "        static int32 definedBelow();\n"                       # 10: 아래에 인라인 정의
                "        static SW_API int32 exported();\n"                    # 11
                "        // static int32 commented();\n"                       # 12
                "        int32 member();\n"                                    # 13: 정적이 아니다
                "    };\n"
                "    struct SW_API Exported\n    {\n        static int32 make();\n    };\n"   # 17
                "    template <typename T>\n    struct Templated\n    {\n        static int32 make();\n    };\n"   # 22
                "    class Final final : public Base\n    {\n    public:\n        static void run();\n    };\n"   # 27
                "    enum class E : uint8\n    {\n        A,\n    };\n"
                "    inline int32 Plain::definedBelow() { return 2; }\n"
                "}\n")
        self.assertEqual(find_new_static_declarations(text, set(range(1, 40))), [("Plain", "make"), ("Plain", "find"), ("Final", "run")])
        self.assertEqual(find_new_static_declarations(text, {6, 7, 27}), [("Plain", "find"), ("Final", "run")])
        self.assertEqual(find_new_static_declarations(text, {3}), [("Plain", "make"), ("Plain", "find")])   # 클래스 머리가 바뀌면(SW_API 뗌) 몸 전체

    def test_header_template_body_calling_static_without_export_fails_for_other_binaries(self) -> None:
        """헤더 템플릿 몸이 내보내지 않은 정적 함수를 부르면, 헤더를 포함하는 다른 DLL 이 템플릿을 인스턴스화할 때 링크가 진다(RHITextureTransferUtil · 백엔드 DLL 다섯)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            git = ["-c", "user.name=t", "-c", "user.email=t@localhost", "-c", "core.autocrlf=false"]
            run_git_or_raise(["init", "-q", "-b", "base"], cwd=root)
            header = write(root / "Source/Engine/Driver.h", "namespace sw\n{\n    class SW_API Driver\n    {\n    public:\n"
                                                              "        template <typename T> static bool take( T t ) { report( t ); return true; }\n"
                                                              "    private:\n        static void report( int value );\n    };\n}\n")
            write(root / "Source/Engine/Old.cpp", '#include "Engine/Driver.h"\n')
            write(root / "Source/Backend/Device.cpp", '#include "Engine/Driver.h"\nbool f() { return sw::Driver::take( 1 ); }\n')
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "a"], cwd=root)
            write(root / "Source/Engine/Driver.cpp", '#include "Engine/Driver.h"\nvoid sw::Driver::report( int ) {}\n')   # 본 트리 빌드에 없는 새 .cpp
            map_binary = {"source/engine/old.cpp": {"bin/engine.dll"}, "source/backend/device.cpp": {"bin/backend.dll"}}
            self.assertEqual(find_export_problems([header], "base", map_binary, root), [])
            header.write_text(header.read_text(encoding="utf-8").replace("class SW_API Driver", "class Driver"), encoding="utf-8")
            problems = find_export_problems([header], "base", map_binary, root)
            self.assertEqual(len(problems), 1)
            self.assertTrue(problems[0].startswith("Source/Backend/Device.cpp: Source/Engine/Driver.h 를 포함하고"), problems[0])
            self.assertIn("bin/backend.dll", problems[0])

    def test_new_definition_file_takes_the_binary_of_its_folder(self) -> None:
        map_binary = {"source/engine/a/x.cpp": {"bin/engine.dll"}, "source/engine/a/sub/y.cpp": {"bin/sub.dll"}, "test/unit/engine/t.cpp": {"bin/engine.dll"}}
        self.assertEqual(find_owner_binaries("Source/Engine/A/New.cpp", map_binary), {"bin/engine.dll"})   # 자기 폴더 TU 가 아래 폴더보다 앞선다
        self.assertEqual(find_owner_binaries("Source/Engine/A/Sub/New.cpp", map_binary), {"bin/sub.dll"})
        self.assertEqual(find_owner_binaries("Source/Other/New.cpp", map_binary), set())

    def test_link_lines_map_units_to_their_binaries_through_static_libraries(self) -> None:
        main_root, build_root = Path("D:/m"), Path("D:/m/build/X")
        ninja = ("build Lib\\Core.lib: CXX_STATIC_LIBRARY_LINKER__Core_Release Source\\Core\\CMakeFiles\\Core.dir\\A.cpp.obj\n"
                 "build Bin\\Engine.dll | Lib\\Engine.lib: CXX_SHARED_LIBRARY_LINKER__Engine_Release Source\\Core\\CMakeFiles\\Core.dir\\A.cpp.obj $\n"
                 "    Source\\Engine\\CMakeFiles\\Engine.dir\\B.cpp.obj || order\n"
                 "build Tool.exe: CXX_EXECUTABLE_LINKER__Tool_Release Source\\Tool\\CMakeFiles\\Tool.dir\\T.cpp.obj | Lib\\Core.lib D$:\\x\\z.lib\n"
                 "build Bin\\Dev.dll: CXX_SHARED_LIBRARY_LINKER__Dev_Release Source\\Dev\\CMakeFiles\\Dev.dir\\D.cpp.obj | Lib\\Engine.lib\n")
        database = [{"file": f"{main_root.as_posix()}/Source/{name}", "output": f"{build_root.as_posix()}/Source/{target}/CMakeFiles/{target}.dir/{Path(name).name}.obj"}
                    for name, target in (("Core/A.cpp", "Core"), ("Engine/B.cpp", "Engine"), ("Tool/T.cpp", "Tool"), ("Dev/D.cpp", "Dev"))]
        self.assertEqual(read_link_binaries(database, ninja, main_root, build_root),
                         {"source/core/a.cpp": {"bin/engine.dll", "tool.exe"}, "source/engine/b.cpp": {"bin/engine.dll"},
                          "source/tool/t.cpp": {"tool.exe"}, "source/dev/d.cpp": {"bin/dev.dll"}})   # Engine.lib 는 DLL 의 가져오기 라이브러리라 넓히지 않는다


class CommandTest(unittest.TestCase):
    def test_quoted_defines_stay_one_argument(self) -> None:
        self.assertEqual(split_command('cl.exe  -DNAME=\\"Release\\" "-IC:\\a b" /FID:/x.h -DV=1'), ["cl.exe", '-DNAME="Release"', "-IC:\\a b", "/FID:/x.h", "-DV=1"])

    def test_build_newer_than_the_tree_is_reported_before_running(self) -> None:
        """본 트리 빌드가 만든 층 pch 가 이 트리에 없는 헤더를 적으면(워크트리가 옛 커밋) TU 마다 지기 전에 그 헤더를 낸다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            write(tree_root / "Source/Core/Old.h")
            layer_pch = write(main_root / "build/X/Source/Core/pch/layer3/pch.h", '#include "Core/Old.h"\n#include "Core/Base/PassKey.h"\n#include <vector>\n')
            commands = [f"cl /FI{layer_pch.as_posix()} /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -TP"]
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), ["Source/Core/Base/PassKey.h", "Source/Engine/pch.h"])
            write(tree_root / "Source/Core/Base/PassKey.h")
            write(tree_root / "Source/Engine/pch.h")
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), [])

    def test_pch_headers_come_from_this_tree(self) -> None:
        """강제 포함한 cmake_pch.hxx 는 본 트리 헤더를 절대 경로로 적는다 — 그대로 두면 이 트리의 같은 헤더와 두 번 정의된다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            header = (main_root / "Source/Engine/pch.h").as_posix()
            pch = write(main_root / "build/X/cmake_pch.hxx", f'#pragma clang system_header\n#ifdef __cplusplus\n#include "{header}"\n#endif\n')
            command = rewrite_command(f"cl /Yucmake_pch.hxx /FI{pch.as_posix()} -c a.cpp", main_root, tree_root)
            self.assertEqual(command, f"cl /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -c a.cpp")


if __name__ == "__main__":
    unittest.main()
