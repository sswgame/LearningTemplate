"""
TargetGuards 생성기 회귀 검사 — 디버그 그리기 헤더는 GameFramework · 키트 · 게임 가드가 막고, 게임의 개발 전용 `Dev/` 소스에만 열린다(`[devAllow]`). 낡은 `[devAllow]` 줄은 멈춘다.
`Dev/` 헤더는 런타임 타깃(Engine · GameFramework · 키트) 가드가 막고 그 타깃의 `Dev/` · `Tests/` 소스에만 열린다.
없는 폴더를 가리키는 `[guard]` 줄, 없는 헤더를 연 `[allow]` 줄, 헤더가 없는 `[guardFolder]` 이름도 configure 를 멈춘다(옮긴 파일의 줄이 남는 꼴).

실행: python -X utf8 Scripts/generate/tests/test_target_guards.py (CTest `Scripts.TargetGuards`). 저장소의 실제 표를 읽고 파일은 쓰지 않는다.
"""

from __future__ import annotations

import sys
import tempfile
import tomllib
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.paths import get_project_root  # noqa: E402
from generate.generator_output import BUILD_ROOT_NAME, GeneratorError, require_build_output_dir  # noqa: E402
from generate.target_guards import GUARD_FOLDER_NAME, HEADER_TOKEN, MONOTONIC_CLOCK_HEADER, RULE_FILE, collect_dev_allow_headers, collect_guards, generate_target_guards, read_guard_rules, write_guard_files, write_guard_set  # noqa: E402

DEBUG_DRAW_HEADER = "Engine/Graphics/DebugDraw/IDebugDrawQueue.h"
DEV_HEADER = "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/Dev/GrowthLogDebugLines.h"


class GeneratorOutputDirTest(unittest.TestCase):
    """빌드 폴더가 저장소 뿌리(`cmake -P` 로 뿌리 CMakeLists 를 돌린 꼴)면 가드를 쓰기 전에 멈춘다 — 추적 경로 `guards/` 에 7 만여 장이 섞였다."""

    def test_repository_root_build_dir_stops_before_writing(self) -> None:
        root = get_project_root()
        guard_dir = root / GUARD_FOLDER_NAME
        existed = guard_dir.exists()
        with self.assertRaises(GeneratorError):
            generate_target_guards(root / "generated" / "sw" / "config" / "TargetLayers.cmake")
        self.assertEqual(existed, guard_dir.exists())
        with self.assertRaises(GeneratorError):
            require_build_output_dir(root / "Source" / "generated")

    def test_build_folder_and_outside_folder_pass(self) -> None:
        require_build_output_dir(get_project_root() / BUILD_ROOT_NAME / "Ninja-Release" / "generated" / "sw" / "config")
        with tempfile.TemporaryDirectory() as folder:
            require_build_output_dir(Path(folder) / "generated")


class TargetGuardsDebugDrawTest(unittest.TestCase):
    def test_gameplay_targets_deny_debug_draw(self) -> None:
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_rule = read_guard_rules(table)
        map_guard = collect_guards(get_project_root() / "Source", map_rule, table["allow"], table["guardFolder"])
        for guard_name in ("gameframework", "kit", "game"):
            self.assertIn(DEBUG_DRAW_HEADER, map_guard[guard_name][0])
        map_allow_dev = collect_dev_allow_headers(map_rule, table["devAllow"], table["guardFolder"], map_guard)
        self.assertIn(DEBUG_DRAW_HEADER, map_allow_dev["game"])
        self.assertNotIn(DEBUG_DRAW_HEADER, map_allow_dev["kit"])

    def test_runtime_targets_deny_dev_headers(self) -> None:
        # 배포에 들어가는 런타임 타깃은 `Dev/` 헤더를 막고, 그 타깃의 `Dev/` · `Tests/` 소스에만 다시 연다. 개발 타깃(DevTools · 에디터 · GameFrameworkDev)은 막지 않는다.
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_rule = read_guard_rules(table)
        map_guard = collect_guards(get_project_root() / "Source", map_rule, table["allow"], table["guardFolder"])
        map_allow_dev = collect_dev_allow_headers(map_rule, table["devAllow"], table["guardFolder"], map_guard)
        for guard_name in ("engine", "gameframework", "kit"):
            self.assertIn(DEV_HEADER, map_guard[guard_name][0])
            self.assertIn(DEV_HEADER, map_allow_dev[guard_name])
            self.assertNotIn("Engine/Scene/SceneSubsystem.h", map_allow_dev[guard_name])
            # 최상위 `Dev/` 의 위 타깃(DevTools)은 이름이 `Dev` 로 시작해도 런타임의 `Dev/` 소스에 열지 않는다
            self.assertIn("Dev/Tools/DevToolsAPI.h", map_guard[guard_name][0])
            self.assertNotIn("Dev/Tools/DevToolsAPI.h", map_allow_dev[guard_name])
        # 키트의 `Dev/` 는 EngineDev(개발 명령 · HUD 레지스트리)를 본다. GameFramework 런타임은 EngineDev 를 링크하지 않고(디버그 줄은 Dev/Game · 키트 Dev 가 쓴다), Engine 은 EngineDev 의 아래라 열지 않는다
        self.assertIn("Dev/Engine/EngineDevAPI.h", map_allow_dev["kit"])
        self.assertNotIn("Dev/Engine/EngineDevAPI.h", map_allow_dev["gameframework"])
        self.assertNotIn("Dev/Engine/EngineDevAPI.h", map_allow_dev["engine"])
        for guard_name in ("devtools", "editor", "gameframeworkdev"):
            self.assertNotIn("Dev", table["guardFolder"].get(guard_name, []))

    def test_gameplay_targets_deny_os_clock_header(self) -> None:
        # 헤더 한 장짜리 줄은 그 파일만 막는다 — 게임 층은 IClock 으로 시각을 읽고, 엔진은 OS 시계를 그대로 본다.
        table = tomllib.loads(RULE_FILE.read_text(encoding="utf-8"))
        map_guard = collect_guards(get_project_root() / "Source", read_guard_rules(table), table["allow"], table["guardFolder"])
        for guard_name in ("gameframework", "gameframeworkdev", "kit", "game"):
            self.assertIn(MONOTONIC_CLOCK_HEADER, map_guard[guard_name][0])
            self.assertNotIn("Core/Time/IClock.h", map_guard[guard_name][0])
            self.assertIn("IClock", map_guard[guard_name][1])
        self.assertNotIn(MONOTONIC_CLOCK_HEADER, map_guard["engine"][0])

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
            collect_dev_allow_headers({"game": ["Editor"]}, {"game": ["Engine/Graphics/DebugDraw"]}, {}, {"game": ([], "")})

    def test_guard_content_names_its_header(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            write_guard_files(Path(folder), "game", ["A/B.h"], f"#include \"S/{HEADER_TOKEN}\"\n")
            self.assertEqual('#include "S/A/B.h"\n', (Path(folder) / "game" / "A" / "B.h").read_text(encoding="utf-8"))


class GuardStaleFileTest(unittest.TestCase):
    """규칙에서 빠진 가드가 지워진다 — 스탬프 목록이 폴더와 어긋나도(쓰다 멈춘 configure), 가드 폴더 하나가 통째로 빠져도 남은 `#error` 가 빌드를 막지 않게."""

    def test_unlisted_header_file_is_removed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h"], "#error\n")
            (guard_dir / "EditorModelViewGuards" / "Editor" / "Widgets.h").write_text("#error\n", encoding="utf-8")   # 스탬프에 없는 옛 가드
            write_guard_files(guard_dir, "EditorModelViewGuards", ["Editor/A.h"], "#error\n")
            self.assertFalse((guard_dir / "EditorModelViewGuards" / "Editor" / "Widgets.h").exists())
            self.assertTrue((guard_dir / "EditorModelViewGuards" / "Editor" / "A.h").exists())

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

    def test_root_prune_keeps_groups(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            guard_dir = Path(folder)
            write_guard_set(guard_dir, {"old": (["A.h"], "#error\n"), "module/K": (["B.h"], "#error\n"), "devallow/game": (["C.h"], "#include\n")}, prune_root=True)
            write_guard_set(guard_dir, {"module/K": (["B.h"], "#error\n"), "devallow/game": (["C.h"], "#include\n")}, prune_root=True)
            self.assertFalse((guard_dir / "old").exists())
            self.assertFalse((guard_dir / "old.stamp").exists())
            self.assertTrue((guard_dir / "module" / "K" / "B.h").is_file())
            self.assertTrue((guard_dir / "devallow" / "game" / "C.h").is_file())


if __name__ == "__main__":
    unittest.main()
