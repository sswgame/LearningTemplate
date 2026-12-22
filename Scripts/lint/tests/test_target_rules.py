"""
타깃 경계(`lint layers` 의 `targets` 갈래) 음성 테스트 — 타깃 층 · 모듈 의존 · 개발 전용 · 서버 / 클라이언트 구성 위반 픽스처가 지고, 허용한 include 는 지난다.

저장소의 실제 표 · 매니페스트 · 헤더 목록을 읽고, 위반하는 파일은 include 글로만 만든다(파일을 쓰지 않는다).

실행: python -X utf8 Scripts/lint/tests/test_target_rules.py (CTest `Scripts.TargetRules`).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError, require_config  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.target_rules import (MODULE_GUARD_GROUP, TARGET_FOLDER_FILE, TARGET_LAYERS_FILE, collect_dev_allow_headers, collect_guards,  # noqa: E402
                                      find_target_problems, is_blocked_by, read_guard_rules, read_target_rules)

DEBUG_DRAW = "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
MONOTONIC_CLOCK = "Core/Time/MonotonicClock.h"
ENGINE_DEV = "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
DEV_TOOLS = "Dev/Tools/DevToolsHostSubsystem.h"
RHI_HANDLE = "Engine/Rendering/Graphics/RHI/RHIHandle.h"
GAME = "Source/Game/Samples/Hub"
ENGINE_BRIDGE = "Source/Engine/Fake/Bridge.h"


class TargetRuleTest(unittest.TestCase):
    rules = read_target_rules(get_project_root())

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
        self.require_one("Engine/World/Object/HasSerializeState.h", "Source/Foundation/Fake.cpp", "Fake.cpp.gen.inl")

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
        for stale, case_rule, case_allow, case_folder in cases:
            with self.subTest(stale=stale), self.assertRaises(ConfigError) as context:
                collect_guards(root / "Source", case_rule, case_allow, case_folder, self.rules.list_module, rule_file)
            self.assertIn(stale, str(context.exception))
        with self.assertRaises(ConfigError):
            collect_dev_allow_headers({"game": ["Editor"]}, {"game": ["Engine/Rendering/Graphics/DebugDraw"]}, {"game": []}, rule_file)


if __name__ == "__main__":
    unittest.main()
