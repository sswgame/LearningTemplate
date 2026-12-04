"""
소스 옮기기(`move_source.py`) 경로 규칙 회귀 검사 — 한 번만 바뀌고, 더 긴 이름 · 바깥 경로 · 곁 이름을 가른다.

실행: python -X utf8 Scripts/refactor/tests/test_move_source.py (CTest `Scripts.MoveSource`). 저장소를 읽지 않는다(표 테스트는 임시 폴더에 만든다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.move_source import (SOURCE_PREFIX, find_split_view_folders, make_bare_name_rule, make_file_tag_rules, make_path_rule,  # noqa: E402
                                  map_include_paths, rewrite_clang_format, rewrite_cmake_relative, rewrite_layer_tables, rewrite_own_file_tag,
                                  to_source_moves)


class PathRuleTest(unittest.TestCase):
    def test_include_root_crossing(self) -> None:
        map_file = {"Source/Core/TestFramework/TestRunner.h": "Test/Framework/TestRunner.h", "Source/Engine/A/Tests/TestA.cpp": "Test/Unit/Engine/A/TestA.cpp"}
        map_include = map_include_paths(map_file)
        assert map_include == {"Core/TestFramework/TestRunner.h": "Framework/TestRunner.h"}, map_include   # .cpp 는 include 글이 없다
        pattern, replacement = make_path_rule({**map_include, **map_file}, [], root_base=True)
        text = '#include "Core/TestFramework/TestRunner.h"\nSource/Core/TestFramework/TestRunner.h\nSource/Engine/A/Tests/TestA.cpp'
        expected = '#include "Framework/TestRunner.h"\nTest/Framework/TestRunner.h\nTest/Unit/Engine/A/TestA.cpp'
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)

    def test_single_pass(self) -> None:
        pattern, replacement = make_path_rule({"A/X.h": "A/Server/X.h"}, [("A/", "A/Server/")])
        text = '#include "A/X.h"\n#include "A/Y.h"\nMyA/X.h'
        expected = '#include "A/Server/X.h"\n#include "A/Server/Y.h"\nMyA/X.h'
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)
        pattern, replacement = make_path_rule({}, [("cmake/Modules/", "cmake/Toolchain/")], root_base=True)
        text = "${CMAKE_SOURCE_DIR}/cmake/Modules/X.cmake emsdk/cmake/Modules/Platform/E.cmake cmake/Modules/Y.cmake"
        expected = "${CMAKE_SOURCE_DIR}/cmake/Toolchain/X.cmake emsdk/cmake/Modules/Platform/E.cmake cmake/Toolchain/Y.cmake"
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)
        pattern, replacement = make_path_rule({"Games/Old/G.cpp": "Games/New/G.cpp"}, [("Games/Old/", "Games/New/")])
        text = "<item>Source/Games/Old</item> Games/Oldish Games/Old/G.cpp Engine Games/Old."
        expected = "<item>Source/Games/New</item> Games/Oldish Games/New/G.cpp Engine Games/Old."   # 끝 `/` 없는 폴더 이름도, 더 긴 이름 · 문장 끝 점은 아니다
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)
        pattern, replacement = make_path_rule({"Config/Server/Old.json": "Config/Server/New.json"}, [], root_base=True, list_stem=[("Config/Server/Old", "Config/Server/New")])
        text = '"Config/Server/Old.json" "Config/Server/Old.online.json" "Config/Server/Old" Config/Server/Older.json'
        expected = '"Config/Server/New.json" "Config/Server/New.online.json" "Config/Server/New" Config/Server/Older.json'   # 곁 이름 · 확장자 없는 이름
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)

    def test_file_tag_keeps_bare_name(self) -> None:
        text = "@file CMakeLists.txt @file Util/X.h"
        for pattern, replacement in make_file_tag_rules({"IntegrationTests/CMakeLists.txt": "IntegrationTests/CMakeLists.txt", "Engine/Util/X.h": "Engine/Misc/X.h"}):
            text = pattern.sub(replacement, text)
        assert text == "@file CMakeLists.txt @file Engine/Misc/X.h", text   # 파일 이름만 남는 것은 다른 폴더의 같은 이름이다

    def test_own_file_tag_follows_the_new_name(self) -> None:
        text = "/**\n * @file Old.h\n * @brief `@file Old.hpp` 는 남는다\n */\n"
        assert rewrite_own_file_tag(text, "New.h") == "/**\n * @file New.h\n * @brief `@file Old.hpp` 는 남는다\n */\n"
        assert rewrite_own_file_tag("// @file Older.h (설명)\n", "New.h") == "// @file New.h (설명)\n"   # 이미 어긋난 머리도 새 이름으로

    def test_cmake_relative_path_follows_the_move(self) -> None:
        text = 'target_sources(App PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/App.rc")\nset(list Resources/App.rc)\nset(other MyResources/App.rc)\n'
        moves = {"App/Resources/App.rc": "App/Windows/App.rc", "Other/X.h": "App/X.h"}
        assert rewrite_cmake_relative(text, "App", moves) == ('target_sources(App PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Windows/App.rc")\nset(list Windows/App.rc)\n'
                                                            'set(other MyResources/App.rc)\n')
        assert rewrite_cmake_relative(text, "Engine", moves) == text   # 다른 폴더의 CMake 는 그 폴더 기준이다

    def test_bare_file_name_follows_only_when_unique(self) -> None:
        moves = {"A/OldGuardConfig.h": "A/OldGuardMacros.h", "A/Panel.h": "B/Panel.h", "A/Same.h": "A/Other.h"}
        pattern, replacement = make_bare_name_rule(moves, {"OldGuardMacros.h", "Panel.h", "Other.h", "Same.h"})
        text = "`OldGuardConfig.h` 와 Same.h · A/OldGuardConfig.h · OldGuardConfig.hpp"
        assert pattern.sub(replacement, text) == "`OldGuardMacros.h` 와 Same.h · A/OldGuardConfig.h · OldGuardConfig.hpp"   # 같은 이름이 남은 Same.h · 경로 · 다른 확장자는 둔다
        assert make_bare_name_rule({"A/X.h": "B/X.h"}, {"X.h"}) is None   # 이름이 그대로인 이동


class TableRuleTest(unittest.TestCase):
    """층 표 · `.clang-format` · View 허용 폴더 경고. 임시 저장소에 표를 만들고 고친다."""

    def make_root(self, map_text: dict[str, str]) -> Path:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        for relative, text in map_text.items():
            (root / relative).parent.mkdir(parents=True, exist_ok=True)
            (root / relative).write_text(text, encoding="utf-8")
        return root

    def test_layer_table_keys_follow_each_base_folder(self) -> None:
        layers = "Config/Rules/Layers/"
        root = self.make_root({f"{layers}{name}.toml": "" for name in ("CoreLayers", "GameFrameworkLayers", "EditorLayers")} | {
            f"{layers}EngineLayers.toml": ('[layer]\nReflection = 1\n"Reflection/ReflectionEnumMacros.h" = 1   # Reflection/ReflectionEnumMacros.h 는 주석이라 둔다\n'
                                           'Audio = 2\n[folderGuard]\nPhysics = ["Physics/X.h"]\n'),
            f"{layers}TargetLayers.toml": '[guard]\ncore = ["App", "Engine/Graphics/RHI"]\n[guardFolder]\nserverbuild = ["App"]\n',
            f"{layers}LayerGrid.toml": 'heights = ["App"]\n[cell]\n"App" = ["Host", "Runtime"]\nAppX = ["Host", "Runtime"]\n'})
        list_move = to_source_moves([("Engine/Reflection/ReflectionEnumMacros.h", "Engine/Base/ReflectionEnumMacros.h"), ("Engine/Physics", "Engine/Sim/Physics"),
                                     ("Engine/Audio", "Foundation/Audio"), ("App", "Host/App")], SOURCE_PREFIX)
        list_warning = rewrite_layer_tables(root, list_move)
        engine = (root / f"{layers}EngineLayers.toml").read_text(encoding="utf-8")
        assert engine == ('[layer]\nReflection = 1\n"Base/ReflectionEnumMacros.h" = 1   # Reflection/ReflectionEnumMacros.h 는 주석이라 둔다\n'
                          'Audio = 2\n[folderGuard]\n"Sim/Physics" = ["Physics/X.h"]\n'), engine   # 값은 Source 기준이라 경로 규칙이 맡는다
        assert len(list_warning) == 1 and "'Audio'" in list_warning[0], list_warning   # 기준 폴더(Source/Engine) 밖으로 나간 키
        target = (root / f"{layers}TargetLayers.toml").read_text(encoding="utf-8")
        assert target == '[guard]\ncore = ["Host/App", "Engine/Graphics/RHI"]\n[guardFolder]\nserverbuild = ["App"]\n', target   # [guardFolder] 는 폴더 이름이다
        grid = (root / f"{layers}LayerGrid.toml").read_text(encoding="utf-8")
        assert grid == 'heights = ["App"]\n[cell]\n"Host/App" = ["Host", "Runtime"]\nAppX = ["Host", "Runtime"]\n', grid

    def test_clang_format_category_follows_the_top_folder(self) -> None:
        root = self.make_root({".clang-format": "IncludeCategories :\n  - Regex : '^\"App/'\n  - Regex : '^\"Engine/'\n  - Regex : '^\"Server/'\n"})
        list_warning = rewrite_clang_format(root / ".clang-format", [("App", "Host/App"), ("Server", "Engine/Server")])
        text = (root / ".clang-format").read_text(encoding="utf-8")
        assert text == "IncludeCategories :\n  - Regex : '^\"Host/'\n  - Regex : '^\"Engine/'\n  - Regex : '^\"Server/'\n", text
        assert len(list_warning) == 1 and "Server/" in list_warning[0], list_warning   # 이미 있는 묶음(Engine)으로 가면 사람이 합친다

    def test_split_view_folder_has_warning(self) -> None:
        root = self.make_root({"Config/Rules/Layers/EditorLayers.toml": '[panelViewAllowedFolders]\n"Engine/Audio/" = "값"\n',
                               "Source/Engine/Audio/A.h": "", "Source/Engine/Audio/B.h": ""})
        list_warning = find_split_view_folders(root, [("Engine/Audio/A.h", "Engine/Sound/A.h")])
        assert len(list_warning) == 1 and "Engine/Sound/" in list_warning[0], list_warning
        assert find_split_view_folders(root, [("Engine/Audio/A.h", "Engine/Audio/Sub/A.h")]) == []   # 허용 폴더 안으로 옮긴 것은 덮인다
        assert find_split_view_folders(root, [("Engine/Audio/A.h", "Engine/Sound/A.h"), ("Engine/Audio/B.h", "Engine/Sound/B.h")]) == []   # 폴더째 옮기면 쪼갠 것이 아니다


if __name__ == "__main__":
    unittest.main()
