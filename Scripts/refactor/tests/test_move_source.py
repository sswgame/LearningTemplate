"""
소스 옮기기(`move_source.py`) 경로 규칙 회귀 검사 — 한 번만 바뀌고, 더 긴 이름 · 바깥 경로 · 곁 이름을 가른다.

실행: python -X utf8 Scripts/refactor/tests/test_move_source.py (CTest `Scripts.MoveSource`). 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.move_source import (list_test_root_pairs, make_bare_name_rule, make_file_tag_rules, make_path_rule, map_include_paths,  # noqa: E402
                                  rewrite_cmake_relative, rewrite_own_file_tag)


class PathRuleTest(unittest.TestCase):
    def test_include_root_crossing(self) -> None:
        map_file = {"Source/Core/TestFramework/TestRunner.h": "Test/Framework/TestRunner.h", "Source/Engine/A/Tests/TestA.cpp": "Test/Unit/Engine/A/TestA.cpp"}
        map_include = map_include_paths(map_file)
        assert map_include == {"Core/TestFramework/TestRunner.h": "Framework/TestRunner.h"}, map_include   # .cpp 는 include 글이 없다
        pattern, replacement = make_path_rule({**map_include, **map_file}, [], root_base=True)
        text = '#include "Core/TestFramework/TestRunner.h"\nSource/Core/TestFramework/TestRunner.h\nSource/Engine/A/Tests/TestA.cpp'
        expected = '#include "Framework/TestRunner.h"\nTest/Framework/TestRunner.h\nTest/Unit/Engine/A/TestA.cpp'
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)

    def test_test_root_pairs(self) -> None:
        list_tracked = ["Source/Engine/A/Tests/TestA.cpp", "Source/Engine/A/Tests/Posix/TestP.cpp", "Source/Core/TestFramework/Tests/T.cpp",
                        "Source/Core/TestFramework/TestRunner.h", "Source/Engine/Tests.cpp", "Source/Engine/B/B.cpp"]
        assert list_test_root_pairs(list_tracked, {"Source/Core/TestFramework"}) == [
            "Source/Core/TestFramework=Test/Framework", "Source/Core/TestFramework/Tests=Test/Unit/Core/TestFramework", "Source/Engine/A/Tests=Test/Unit/Engine/A"]
        assert list_test_root_pairs(["Source/Engine/B/B.cpp"], set()) == []   # 다 옮긴 뒤 다시 돌리면 빈 쌍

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
        assert rewrite_own_file_tag(text, "Old.h", "New.h") == "/**\n * @file New.h\n * @brief `@file Old.hpp` 는 남는다\n */\n"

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


if __name__ == "__main__":
    unittest.main()
