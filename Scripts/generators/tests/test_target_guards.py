"""
TargetGuards 생성기 회귀 검사 — 디버그 그리기 헤더는 GameFramework · 키트 · 게임 가드가 막고, 게임의 개발 전용 `Dev/` 소스에만 열린다(`[devAllow]`). 낡은 `[devAllow]` 줄은 멈춘다.
개발 칸(`Source/Dev/`)과 게임 `Dev/` 헤더는 런타임 타깃(Engine · GameFramework · 키트) 가드가 막고 어느 소스에도 다시 열지 않는다.
없는 폴더를 가리키는 `[guard]` 줄, 없는 헤더를 연 `[allow]` 줄, 헤더가 없는 `[guardFolder]` 이름도 configure 를 멈춘다(옮긴 파일의 줄이 남는 꼴).
가드마다 단위 폴더의 합이 가드가 막는 헤더와 같고, 모듈을 더해도 다른 가드의 단위 이름이 그대로다(include 자리 글이 바뀌면 Ninja 가 그 TU 를 다시 짓는다).

실행: python -X utf8 Scripts/generators/tests/test_target_guards.py (CTest `Scripts.TargetGuards`). 저장소의 실제 표를 읽고 파일은 쓰지 않는다.
"""

from __future__ import annotations

import sys
import tempfile
import tomllib
import unittest
from dataclasses import replace
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_constants import DIR_BUILD  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.generator_output import GeneratorError, require_build_output_dir  # noqa: E402
from common.module_manifest import read_module_manifests  # noqa: E402
from generators.target_guards import (CLIENT_GUARD_NAME, GUARD_FOLDER_NAME, HEADER_TOKEN, MONOTONIC_CLOCK_HEADER, RULE_FILE, SERVER_GUARD_NAME, collect_dev_allow_headers,  # noqa: E402
                                      collect_guard_units, collect_guards, generate_target_guards, make_dev_allow_files, plan_guard_units, read_guard_rules, write_guard_files,
                                      write_guard_set)

DEBUG_DRAW_HEADER = "Engine/Graphics/DebugDraw/IDebugDrawQueue.h"
DEV_HEADER = "Game/Samples/Hub/Dev/ScenarioTest/NavWanderComponent.h"
DEV_FEATURE_HEADER = "Dev/Features/TacticsSRPG/Client/GrowthLogDebugLines.h"
ENGINE_DEV_HEADER = "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
DEV_TOOLS_HEADER = "Dev/Tools/DevToolsHostSubsystem.h"


class GeneratorOutputDirTest(unittest.TestCase):
    """빌드 폴더가 저장소 뿌리(`cmake -P` 로 뿌리 CMakeLists 를 돌린 꼴)면 가드를 쓰기 전에 멈춘다 — 추적 경로 `guards/` 에 7 만여 장이 섞였다."""

    def test_repository_root_build_dir_stops_before_writing(self) -> None:
        root = get_project_root()
        guard_dir = root / GUARD_FOLDER_NAME
        existed = guard_dir.exists()
        with self.assertRaises(GeneratorError):
            generate_target_guards(root / "intermediate" / "config" / "TargetLayers.cmake")
        self.assertEqual(existed, guard_dir.exists())
        with self.assertRaises(GeneratorError):
            require_build_output_dir(root / "Source" / "generated")

    def test_build_folder_and_outside_folder_pass(self) -> None:
        require_build_output_dir(get_project_root() / DIR_BUILD / "Ninja-Release" / "generated" / "sw" / "config")
        with tempfile.TemporaryDirectory() as folder:
            require_build_output_dir(Path(folder) / "generated")


class TargetGuardsDebugDrawTest(unittest.TestCase):
    def test_gameplay_targets_deny_debug_draw(self) -> None:
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_rule = read_guard_rules(table)
        map_guard = collect_guards(get_project_root() / "Source", map_rule, table["allow"], table["guardFolder"])
        for guard_name in ("gameframework", "kit", "game"):
            self.assertIn(DEBUG_DRAW_HEADER, map_guard[guard_name])
        map_allow_dev = collect_dev_allow_headers(map_rule, table["devAllow"], map_guard)
        self.assertIn(DEBUG_DRAW_HEADER, map_allow_dev["game"])
        self.assertNotIn("kit", map_allow_dev)

    def test_runtime_targets_deny_dev_headers(self) -> None:
        # 배포에 들어가는 런타임 타깃은 개발 칸 전체(EngineDev · DevTools · 개발 기능 DLL)와 게임 `Dev/` 를 막고 어느 소스에도 다시 열지 않는다 — 키트의 개발 몫은 개발 기능 DLL 이다.
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_rule = read_guard_rules(table)
        map_guard = collect_guards(get_project_root() / "Source", map_rule, table["allow"], table["guardFolder"])
        map_allow_dev = collect_dev_allow_headers(map_rule, table["devAllow"], map_guard)
        for guard_name in ("engine", "gameframework", "kit"):
            for header in (DEV_HEADER, DEV_FEATURE_HEADER, ENGINE_DEV_HEADER, DEV_TOOLS_HEADER):
                self.assertIn(header, map_guard[guard_name])
            self.assertNotIn(guard_name, map_allow_dev)
        # 게임의 `Dev/` 는 EngineDev(개발 명령 · HUD 레지스트리)를 보고 DevTools 는 보지 않는다. 개발 기능 DLL 은 EngineDev 를 본다.
        self.assertIn(ENGINE_DEV_HEADER, map_allow_dev["game"])
        self.assertNotIn(DEV_TOOLS_HEADER, map_allow_dev["game"])
        self.assertNotIn(ENGINE_DEV_HEADER, map_guard["devfeature"])
        for guard_name in ("devtools", "editor", "gameframeworkdev"):
            self.assertNotIn("Dev", table["guardFolder"].get(guard_name, []))

    def test_gameplay_targets_deny_os_clock_header(self) -> None:
        # 헤더 한 장짜리 줄은 그 파일만 막는다 — 게임 층은 IClock 으로 시각을 읽고, 엔진은 OS 시계를 그대로 본다.
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_unit, map_guard_unit, map_guard = collect_guard_units(get_project_root() / "Source", read_guard_rules(table), table["allow"], table["guardFolder"])
        for guard_name in ("gameframework", "gameframeworkdev", "kit", "game"):
            self.assertIn(MONOTONIC_CLOCK_HEADER, map_guard[guard_name])
            self.assertNotIn("Core/Time/IClock.h", map_guard[guard_name])
            list_message = [map_unit[unit][1] for unit in map_guard_unit[guard_name] if MONOTONIC_CLOCK_HEADER in map_unit[unit][0]]
            self.assertEqual(1, len(list_message))
            self.assertIn("IClock", list_message[0])
        self.assertNotIn(MONOTONIC_CLOCK_HEADER, map_guard["engine"])

    def test_stale_rule_allow_and_folder_rows_stop(self) -> None:
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        source_dir = get_project_root() / "Source"
        guard_name = next(iter(table["guard"]))
        cases = (
            ("Engine/NoSuchMovedFolder", {**table["guard"], guard_name: [*table["guard"][guard_name], "Engine/NoSuchMovedFolder"]}, table["allow"], table["guardFolder"]),
            ("Engine/NoSuchMovedHeader.h", table["guard"], {**table["allow"], guard_name: [*table["allow"].get(guard_name, []), "Engine/NoSuchMovedHeader.h"]}, table["guardFolder"]),
            ("NoSuchFolderName", table["guard"], table["allow"], {**table["guardFolder"], guard_name: [*table["guardFolder"].get(guard_name, []), "NoSuchFolderName"]}),
        )
        for stale, map_rule, map_allow, map_folder in cases:
            with self.subTest(stale=stale), self.assertRaises(GeneratorError) as context:
                collect_guards(source_dir, map_rule, map_allow, map_folder)
            self.assertIn(stale, str(context.exception))

    def test_stale_dev_open_prefix_stops(self) -> None:
        with self.assertRaises(GeneratorError):
            collect_dev_allow_headers({"game": ["Editor"]}, {"game": ["Engine/Graphics/DebugDraw"]}, {"game": []})

    def test_guard_content_names_its_header(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            write_guard_files(Path(folder), "game", ["A/B.h"], f"#include \"S/{HEADER_TOKEN}\"\n")
            self.assertEqual('#include "S/A/B.h"\n', (Path(folder) / "game" / "A" / "B.h").read_text(encoding="utf-8"))


class GuardUnitTest(unittest.TestCase):
    """가드는 단위 폴더 목록이다. 가드마다 단위의 합이 가드가 막는 헤더와 같고, 모듈을 더해도 다른 가드의 단위 이름(= include 자리 글)이 그대로다."""

    def test_unit_union_equals_each_guard(self) -> None:
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_rule = read_guard_rules(table)
        map_guard = collect_guards(get_project_root() / "Source", map_rule, table["allow"], table["guardFolder"])
        map_unit, map_guard_unit, _ = collect_guard_units(get_project_root() / "Source", map_rule, table["allow"], table["guardFolder"])
        self.assertEqual(sorted(map_guard), sorted(map_guard_unit))
        for guard_name, list_denied in map_guard.items():
            with self.subTest(guard=guard_name):
                self.assertEqual(set(list_denied), {header for unit in map_guard_unit[guard_name] for header in map_unit[unit][0]})
        # 서버 · 클라이언트 구성 가드는 제 이름의 단위 하나다(다른 가드와 나눠 쓰는 줄이 없다)
        self.assertEqual([SERVER_GUARD_NAME], map_guard_unit[SERVER_GUARD_NAME])
        self.assertEqual([CLIENT_GUARD_NAME], map_guard_unit[CLIENT_GUARD_NAME])
        self.assertLess(sum(len(list_header) for list_header, _ in map_unit.values()), sum(len(list_denied) for list_denied in map_guard.values()) // 4)
        self.assertTrue(all(HEADER_TOKEN in message for unit, (_, message) in map_unit.items() if unit.startswith("module/")))

    def test_added_module_keeps_other_guard_units(self) -> None:
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_rule = read_guard_rules(table)
        list_module = read_module_manifests(get_project_root() / "Source")
        map_before = plan_guard_units(map_rule, table["allow"], table["guardFolder"], list_module)[0]
        kit = next(module for module in list_module if module.kind == "Kit")
        added = replace(kit, name="Game_AddedKit", folder="Game/Framework/Kits/Genre/Action/AddedKit", list_dependency=(), list_dependency_min_version=())
        map_after = plan_guard_units(map_rule, table["allow"], table["guardFolder"], [*list_module, added])[0]
        self.assertEqual(map_before, {guard_name: list_unit for guard_name, list_unit in map_after.items() if guard_name != "module/Game_AddedKit"})


class GuardStaleFileTest(unittest.TestCase):
    """규칙에서 빠진 가드가 지워진다 — 스탬프 목록이 폴더와 어긋나도(쓰다 멈춘 configure), 가드 폴더 하나가 통째로 빠져도 남은 `#error` 가 빌드를 막지 않게."""

    def test_unlisted_header_file_is_removed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h"], "#error\n")
            original_write = Path.write_text

            def stop_after_widgets(path: Path, *args, **kwargs) -> int:  # noqa: ANN002, ANN003 — Path.write_text 와 같은 인자
                written = original_write(path, *args, **kwargs)
                if path.name == "Widgets.h":
                    raise OSError("configure 가 쓰다 멈췄다")
                return written

            with mock.patch.object(Path, "write_text", stop_after_widgets), self.assertRaises(OSError):
                write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h", "Editor/Widgets.h", "Editor/Z.h"], "#error\n")
            write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h"], "#error\n")
            self.assertFalse((guard_dir / "EditorModelViewGuards" / "Editor" / "Widgets.h").exists(), "쓰다 멈춘 폴더는 스탬프가 없어 다시 훑는다")
            self.assertTrue((guard_dir / "EditorModelViewGuards" / "Editor" / "A.h").exists())

    def test_changed_list_needs_no_folder_scan(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_files(guard_dir, "game", ["A/B.h"], "#error\n")
            with mock.patch.object(Path, "rglob", side_effect=AssertionError("스탬프의 목록 대신 폴더를 훑었다")):
                write_guard_files(guard_dir, "game", ["A/B.h"], "#error\n")
                write_guard_files(guard_dir, "game", ["A/C.h", "D.h"], "#error\n")
            self.assertEqual(["A/C.h", "D.h"], sorted(path.relative_to(guard_dir / "game").as_posix() for path in (guard_dir / "game").rglob("*") if path.is_file()))
            (guard_dir / "game.stamp").write_text("옛 꼴 스탬프\n", encoding="utf-8")   # 목록을 모르면 폴더째 다시 쓴다
            write_guard_files(guard_dir, "game", ["E.h"], "#error\n")
            self.assertEqual(["E.h"], sorted(path.relative_to(guard_dir / "game").as_posix() for path in (guard_dir / "game").rglob("*") if path.is_file()))

    def test_guard_folder_dropped_from_rules_is_removed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            (guard_dir / "config").mkdir()   # generated/sw 의 다른 생성물은 건드리지 않는다
            write_guard_set(guard_dir, {"EngineLayerGuards/layer1": (["Engine/B.h"], "#error\n"), "EngineLayerGuards/layer2": ([], "#error\n")})
            write_guard_set(guard_dir, {"EngineLayerGuards/layer2": ([], "#error\n"), "EditorModelViewGuards": (["Editor/A.h"], "#error\n")})   # 바로 밑 가드가 섞여도
            self.assertFalse((guard_dir / "EngineLayerGuards" / "layer1").exists())
            self.assertFalse((guard_dir / "EngineLayerGuards" / "layer1.stamp").exists())
            self.assertTrue((guard_dir / "EngineLayerGuards" / "layer2").is_dir())
            self.assertTrue((guard_dir / "config").is_dir())

    def test_guard_folder_can_hold_only_compiled_files(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir, stamp_dir = Path(folder) / "guards", Path(folder) / "stamps"
            write_guard_set(guard_dir, {"Layers/layer1": (["B.h"], "#error\n"), "Layers/layer2": ([], "#error\n")}, stamp_dir=stamp_dir)
            self.assertTrue((stamp_dir / "Layers" / "layer1.stamp").is_file())
            write_guard_set(guard_dir, {"Layers/layer2": ([], "#error\n")}, stamp_dir=stamp_dir)
            self.assertFalse((guard_dir / "Layers" / "layer1").exists())
            self.assertFalse((stamp_dir / "Layers" / "layer1.stamp").exists())
            self.assertEqual([], list(guard_dir.rglob("*.stamp")))

    def test_root_prune_keeps_groups(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_set(guard_dir, {"old": (["A.h"], "#error\n"), "module/K": (["B.h"], "#error\n"), "devallow/game": (["C.h"], "#include\n")}, prune_root=True)
            write_guard_set(guard_dir, {"module/K": (["B.h"], "#error\n"), "devallow/game": (["C.h"], "#include\n")}, prune_root=True)
            self.assertFalse((guard_dir / "old").exists())
            self.assertFalse((guard_dir / "old.stamp").exists())
            self.assertTrue((guard_dir / "module" / "K" / "B.h").is_file())
            self.assertTrue((guard_dir / "devallow" / "game" / "C.h").is_file())

    def test_dev_allow_files_include_the_given_source(self) -> None:
        """잇는 파일은 받은 Source 의 그 헤더를 절대 경로로 include 한다."""
        with tempfile.TemporaryDirectory() as temporary:
            guard_dir, source_dir = Path(temporary).resolve() / "guards", Path(temporary).resolve() / "tree" / "Source"
            write_guard_set(guard_dir, make_dev_allow_files(source_dir, {"game": ["Dev/A.h"]}))
            self.assertEqual((guard_dir / "devallow/game/Dev/A.h").read_text(encoding="utf-8"), f'#include "{source_dir.as_posix()}/Dev/A.h"\n')


if __name__ == "__main__":
    unittest.main()
