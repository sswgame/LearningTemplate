"""
Scripts/Test/source_edit/test_source_rewrites.py

소스를 옮기고 고쳐 쓰는 명령 검사 — `move-source`, `error-text` · `merge-namespaces`(`cpp_rewrites.py`), `naming-census` · `new-api-names`(`name_reports.py`).

실행: python -X utf8 Scripts/Test/source_edit/test_source_rewrites.py (CTest `Scripts.SourceRewrites`).
"""

from __future__ import annotations

import argparse
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.cpp_text import find_gap_list, merge_text  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.layer_rules import GRID_FILE, MODULE_ROOT_FOLDER, TARGET_LAYERS_FILE, get_layer_table_path  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from common.script_command import CommandError, ScriptContext  # noqa: E402
from source_edit.cpp_rewrites import rewrite_text  # noqa: E402
from source_edit.move_source import (MoveSourceCommand, SOURCE_PREFIX, expand_moves, find_path_leftovers, find_split_view_folders, find_target_problems, order_moves, make_bare_name_rule, make_file_tag_rules, make_path_rule,
                                     map_include_paths, rewrite_bare_includes, rewrite_clang_format, rewrite_cmake_relative, rewrite_layer_tables, rewrite_own_file_tag,
                                     rewrite_python_folder_tables, to_source_moves)  # noqa: E402
from source_edit.name_audit import (Finding, classify_function, classify_type, classify_variable, make_path_rows, make_rows, read_type_suffixes, read_verb_table,
                                   write_audit)  # noqa: E402
from source_edit.rename_table import TableRow, read_rename_rows, write_rename_table  # noqa: E402
from source_edit.scoped_names import ScopedName, collect_scoped_names  # noqa: E402
from source_edit.name_reports import NewName, make_census, count_concepts, find_overlaps, parse_new_names  # noqa: E402


# ------------------------------------------------------------------------------
# 소스 옮기기(`move_source.py`) 경로 규칙 회귀 검사 — 한 번만 바뀌고, 더 긴 이름 · 바깥 경로 · 곁 이름을 가른다.
# ------------------------------------------------------------------------------
class PathRuleTest(unittest.TestCase):
    def test_include_root_crossing(self) -> None:
        map_file = {"Source/Core/TestFramework/TestRunner.h": "Test/Framework/TestRunner.h", "Source/Engine/A/Tests/TestA.cpp": "Test/Unit/Engine/A/TestA.cpp"}
        map_include = map_include_paths(map_file)
        assert map_include == {"Core/TestFramework/TestRunner.h": "Framework/TestRunner.h"}, map_include   # .cpp 는 include 글이 없다
        pattern, replacement = make_path_rule({**map_include, **map_file}, [], root_base=True)
        text = '#include "Core/TestFramework/TestRunner.h"\nSource/Core/TestFramework/TestRunner.h\nSource/Engine/A/Tests/TestA.cpp'
        expected = '#include "Framework/TestRunner.h"\nTest/Framework/TestRunner.h\nTest/Unit/Engine/A/TestA.cpp'
        assert pattern.sub(replacement, text) == expected, pattern.sub(replacement, text)

    def test_macro_table_include(self) -> None:
        map_include = map_include_paths({"Source/Core/A/List.xxx": "Source/Core/B/List.xxx"})
        assert map_include == {"Core/A/List.xxx": "Core/B/List.xxx"}, map_include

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

    def test_root_base_rewrites_folder_text_without_source_prefix(self) -> None:
        """`--base .` 로 `Source/` 아래 폴더를 옮기면 `Source/` 를 뗀 두 마디 이상 글도 바뀐다. 홀로 선 한 마디 이름 · 다른 뿌리 아래 글은 그대로다."""
        pattern, replacement = make_path_rule({}, [("Source/OldTop/", "Source/New/Top/"), ("Source/Top/Old/Dev/", "Source/Dev/")], root_base=True)
        text = ('core = ["OldTop/Kits", "OldTop"]\n#include "OldTop/Kits/X.h"\nSource/OldTop/Kits OldTopX/Kits Test/Unit/OldTop/Kits\n'
                'OldTop 모듈 OldTop/ "Top/Old/Dev" Top/Old/Dev/X.h')
        expected = ('core = ["New/Top/Kits", "OldTop"]\n#include "New/Top/Kits/X.h"\nSource/New/Top/Kits OldTopX/Kits Test/Unit/OldTop/Kits\n'
                    'OldTop 모듈 OldTop/ "Dev" Dev/X.h')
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

    def test_pch_entry_include_stays_bare(self) -> None:
        """뿌리의 pch.h 곁 파일을 옮겨도 PCH 진입 include 는 그대로다. 같은 폴더의 다른 헤더만 전체 경로가 된다."""
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            for relative in ("Engine/pch.h", "Engine/Near.h", "Engine/Engine.cpp"):
                (source / relative).parent.mkdir(parents=True, exist_ok=True)
                (source / relative).write_text("", encoding="utf-8")
            text = '#include "pch.h"\n\n#include "Near.h"\n'
            moves = {"Engine/Engine.cpp": "Engine/Launch/Engine.cpp"}
            assert rewrite_bare_includes(text, "Engine", "Engine/Launch", source, moves) == '#include "pch.h"\n\n#include "Engine/Near.h"\n'

    def test_case_only_rename_is_allowed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            (source / "toolconfig.json").write_text("{}", encoding="utf-8")
            assert expand_moves(source, ["toolconfig.json=ToolConfig.json"]) == ({"toolconfig.json": "ToolConfig.json"}, [])

    def test_every_move_problem_is_listed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            for relative in ("A/x.h", "A/y.h", "B/x.h"):
                (source / relative).parent.mkdir(exist_ok=True)
                (source / relative).write_text("", encoding="utf-8")
            map_file, list_problem = expand_moves(source, ["A/x.h=B/x.h", "A/y.h=C/z.h", "Gone.h=C/a.h", "B=D"])
            self.assertEqual((map_file, len(list_problem)), ({"A/x.h": "B/x.h", "A/y.h": "C/z.h", "B/x.h": "D/x.h"}, 1))
            self.assertEqual(find_target_problems(source, map_file), [], "다른 줄이 비우는 자리는 빈 자리다")
            self.assertEqual(order_moves(map_file)[-1], ("A/x.h", "B/x.h"))
            self.assertIsNone(order_moves({"a": "b", "b": "a"}))
            self.assertEqual([old for old, _ in find_target_problems(source, {"A/x.h": "B/x.h", "A/y.h": "B/x.h"})], ["A/x.h", "A/y.h", "A/y.h"])

    def test_leftovers_follow_what_is_still_there(self) -> None:
        """거울 테스트 폴더에 같은 조각이 남아도 소스를 가리키던 글은 알리고, 아직 있는 테스트 경로는 알리지 않는다."""
        text = '# A/Pool\n# Test/Unit/A/Pool/TestX.h\n("A", "Pool")\n# A/Pool keep-old-name\n' + ", ".join(f'"N{index}"' for index in range(3000))   # 긴 이름 표도 바로 끝난다
        found = find_path_leftovers(["Source/A/Cache/X.h", "Test/Unit/A/Pool/TestX.h"], {"Source/A/Pool/X.h": "Source/A/Cache/X.h"}, {"a.py": text})
        self.assertEqual([(left.line, left.old, left.targets, left.quoted) for left in found], [(1, "A/Pool", "Source/A/Cache", False), (3, "A/Pool", "Source/A/Cache", True)])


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
        layers = "Config/Build/Layers/"
        root = self.make_root({f"{layers}{name}.toml": "" for name in ("CoreLayers", "FoundationLayers", "GameFrameworkLayers", "EditorLayers")} | {
            f"{layers}EngineLayers.toml": ('[layer]\nReflection = 1\n"Reflection/ReflectionEnumMacros.h" = 1   # Reflection/ReflectionEnumMacros.h 는 주석이라 둔다\n'
                                           'Audio = 2\n[folderGuard]\nPhysics = ["Physics/X.h"]\n'),
            f"{layers}TargetLayers.toml": '[guard]\ncore = ["App", "Engine/Graphics/RHI"]\n[guardFolder]\nserverbuild = ["App"]\n',
            GRID_FILE: 'heights = ["App"]\n[cell]\n"App" = ["Host", "Runtime"]\nAppX = ["Host", "Runtime"]\n'})
        list_move = to_source_moves([("Engine/Reflection/ReflectionEnumMacros.h", "Engine/Base/ReflectionEnumMacros.h"), ("Engine/Physics", "Engine/Sim/Physics"),
                                     ("Engine/Audio", "Foundation/Audio"), ("App", "Host/App")], SOURCE_PREFIX)
        list_warning = rewrite_layer_tables(root, list_move)
        engine = (root / f"{layers}EngineLayers.toml").read_text(encoding="utf-8")
        assert engine == ('[layer]\nReflection = 1\n"Base/ReflectionEnumMacros.h" = 1   # Reflection/ReflectionEnumMacros.h 는 주석이라 둔다\n'
                          'Audio = 2\n[folderGuard]\n"Sim/Physics" = ["Physics/X.h"]\n'), engine   # 값은 Source 기준이라 경로 규칙이 맡는다
        assert len(list_warning) == 1 and "'Audio'" in list_warning[0], list_warning   # 기준 폴더(Source/Engine) 밖으로 나간 키
        target = (root / f"{layers}TargetLayers.toml").read_text(encoding="utf-8")
        assert target == '[guard]\ncore = ["Host/App", "Engine/Graphics/RHI"]\n[guardFolder]\nserverbuild = ["App"]\n', target   # [guardFolder] 는 폴더 이름이다
        grid = (root / GRID_FILE).read_text(encoding="utf-8")
        assert grid == 'heights = ["App"]\n[cell]\n"Host/App" = ["Host", "Runtime"]\nAppX = ["Host", "Runtime"]\n', grid

    def test_moving_the_layer_table_folder(self) -> None:
        """층 표 파일을 옮기는 실행도 끝까지 간다(표를 옮긴 뒤 옛 자리에서 읽어 반쯤 옮긴 채 멈췄다)."""
        root = self.make_root({"Scripts/common/layer_rules.py": "MODULE_ROOT_FOLDER = {}\n", "Scripts/lint/rules/layers.py": "NAME_GUARDS = {}\n",
                               ".clang-format": "", "Source/Engine/A.txt": ""})
        list_table = [*(get_layer_table_path(module, root) for module in MODULE_ROOT_FOLDER), root / TARGET_LAYERS_FILE, root / GRID_FILE]
        for path in list_table:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("", encoding="utf-8")
        run_git_or_raise(["init", "-q"], cwd=root)
        run_git_or_raise(["add", "-A"], cwd=root)
        folder = list_table[0].parent.relative_to(root).as_posix()
        args = argparse.Namespace(pair=[f"{folder}=Config/Elsewhere"], pairs_file=None, base=".", dry_run=False)
        assert MoveSourceCommand().run(ScriptContext(root), args) == ExitCode.PASSED
        assert (root / "Config/Elsewhere" / list_table[0].name).is_file()

    def test_python_folder_tables_follow_one_word_folders(self) -> None:
        """`MODULE_ROOT_FOLDER` 값 · `NAME_GUARDS` 키의 한 마디 이름은 표 규칙이, 여러 마디 값(`OldTop/Runtime`)은 경로 규칙이 바꾼다."""
        root = self.make_root({
            "Scripts/common/layer_rules.py": 'X = "OldTop"\nMODULE_ROOT_FOLDER = {"Core": "Core", "OldTop": "OldTop", "Kit": "OldTop/Runtime"}   # "OldTop" 주석\n',
            "Scripts/lint/rules/layers.py": 'NAME_GUARDS = {"OldTop": "oldtop", "Core": "core"}\n'})
        list_move = to_source_moves([("Source/OldTop", "Source/New/Top")], "")
        assert rewrite_python_folder_tables(root, list_move) == []
        table = (root / "Scripts/common/layer_rules.py").read_text(encoding="utf-8")
        assert table == 'X = "OldTop"\nMODULE_ROOT_FOLDER = {"Core": "Core", "OldTop": "New/Top", "Kit": "OldTop/Runtime"}   # "OldTop" 주석\n', table
        pattern, replacement = make_path_rule({}, [("Source/OldTop/", "Source/New/Top/")], root_base=True)
        assert '"Kit": "New/Top/Runtime"' in pattern.sub(replacement, table)
        guards = (root / "Scripts/lint/rules/layers.py").read_text(encoding="utf-8")
        assert guards == 'NAME_GUARDS = {"New/Top": "oldtop", "Core": "core"}\n', guards
        (root / "Scripts/lint/rules/layers.py").write_text("GUARDS = {}\n", encoding="utf-8")
        with self.assertRaises(ValueError):   # 변수 이름이 바뀌면 조용히 건너뛰지 않는다
            rewrite_python_folder_tables(root, list_move)

    def test_clang_format_category_follows_the_top_folder(self) -> None:
        root = self.make_root({".clang-format": "IncludeCategories :\n  - Regex : '^\"App/'\n  - Regex : '^\"Engine/'\n  - Regex : '^\"Server/'\n"})
        list_warning = rewrite_clang_format(root / ".clang-format", [("App", "Host/App"), ("Server", "Engine/Server")])
        text = (root / ".clang-format").read_text(encoding="utf-8")
        assert text == "IncludeCategories :\n  - Regex : '^\"Host/'\n  - Regex : '^\"Engine/'\n  - Regex : '^\"Server/'\n", text
        assert len(list_warning) == 1 and "Server/" in list_warning[0], list_warning   # 이미 있는 묶음(Engine)으로 가면 사람이 합친다

    def test_split_view_folder_has_warning(self) -> None:
        root = self.make_root({"Config/Build/Layers/EditorLayers.toml": '[panelViewAllowedFolders]\n"Engine/Audio/" = "값"\n',
                               "Source/Engine/Audio/A.h": "", "Source/Engine/Audio/B.h": ""})
        list_warning = find_split_view_folders(root, [("Engine/Audio/A.h", "Engine/Sound/A.h")])
        assert len(list_warning) == 1 and "Engine/Sound/" in list_warning[0], list_warning
        assert find_split_view_folders(root, [("Engine/Audio/A.h", "Engine/Audio/Sub/A.h")]) == []   # 허용 폴더 안으로 옮긴 것은 덮인다
        assert find_split_view_folders(root, [("Engine/Audio/A.h", "Engine/Sound/A.h"), ("Engine/Audio/B.h", "Engine/Sound/B.h")]) == []   # 폴더째 옮기면 쪼갠 것이 아니다


# ------------------------------------------------------------------------------
# Error 펼침 고치기(`cpp_rewrites.py`) 회귀 검사 — 서식 글의 두 자리와 사이 글을 `%#` 하나로, 두 인자를 받는 식 하나로 바꾼다.
# ------------------------------------------------------------------------------
class ErrorTextTest(unittest.TestCase):
    def test_separators_fold_into_one_placeholder(self) -> None:
        cases = {
            'SW_LOG_ERROR_ID( "A.B", "load %# failed: %# (%#)", path, e.message(), e.detail() );': 'SW_LOG_ERROR_ID( "A.B", "load %# failed: %#", path, e );',
            'b.appendFormat( "%#: %#", r.error().message(), r.error().detail() );': 'b.appendFormat( "%#", r.error() );',
            'b.appendFormat( "%# \'%#\' at %#", pError->message(), pError->detail(), 3 );': 'b.appendFormat( "%# at %#", *pError, 3 );',
            'SW_LOG_WARNING_ID( "A.B",\r\n    "x %# - %#", e.message(),\r\n    e.detail() );': 'SW_LOG_WARNING_ID( "A.B",\r\n    "x %#", e );',
        }
        for before, after in cases.items():
            text, list_separator, list_left = rewrite_text(before)
            self.assertEqual(after, text)
            self.assertEqual([], list_left)
            self.assertEqual(1, len(list_separator))

    def test_unreadable_sites_are_left_with_a_reason(self) -> None:
        for before in ('f( pFormat, e.message(), e.detail() );',            # 서식 글이 리터럴이 아니다
                       'f( "%# [%#", e.message(), e.detail() );',            # 닫는 글이 없다
                       'f( "%#|%#", e.message(), e.detail() );',             # 모르는 사이 글
                       'f( "%# (%#)", a.message(), b.detail() );',           # 받는 식이 다르다
                       'f( "%# (%#) %#", e.message(), e.detail() );',        # 자리 수가 어긋난다
                       'f( "%# (%#)", string( e.message() ), string( e.detail() ) );',   # 감싼 두 인자
                       'f( "%# (%#)", e.messageText(), e.detail().data() );'):            # messageText
            text, _, list_left = rewrite_text(before)
            self.assertEqual(before, text)
            self.assertEqual(1, len(list_left), before)

    def test_comments_and_strings_are_not_touched(self) -> None:
        before = '// "%# (%#)", e.message(), e.detail()\nconst char* p = "e.message(), e.detail()";\n'
        self.assertEqual((before, [], []), rewrite_text(before))


# ------------------------------------------------------------------------------
# `namespace sw` 블록 합치기(`common/cpp_text.py`) 회귀 검사 — 주석 · 전처리 줄을 지키고, 뜻이 바뀌는 틈은 그대로 둔다.
# ------------------------------------------------------------------------------
FIRST = "namespace sw\n{\n    class A;\n} // namespace sw\n"
SECOND = "namespace sw\n{\n    class B;\n} // namespace sw\n"


class MergeNamespacesTest(unittest.TestCase):
    def test_adjacent_block_merge(self) -> None:
        self.assertEqual(("namespace sw\n{\n    class A;\n\n    class B;\n\n    class A;\n} // namespace sw\n", 2),
                         merge_text(f"{FIRST}\n{SECOND}\n{FIRST}"))

    def test_comment_and_directive_move_inside(self) -> None:
        gap = "\n// ----\n// 둘째 절 { namespace sw }\n// ----\n#define SW_X 1 \\\n    + 1\n#if defined( SW_X )\n#endif\n"
        merged, count = merge_text(f"#include \"A.h\"\n\n{FIRST}{gap}{SECOND}")
        self.assertEqual(1, count)
        self.assertEqual("#include \"A.h\"\n\nnamespace sw\n{\n    class A;\n\n    // ----\n    // 둘째 절 { namespace sw }\n    // ----\n"
                         "#define SW_X 1 \\\n    + 1\n#if defined( SW_X )\n#endif\n    class B;\n} // namespace sw\n", merged)

    def test_comment_on_the_closing_line_is_kept(self) -> None:
        merged, _ = merge_text(FIRST.replace("} // namespace sw", "} // A 는 여기까지") + SECOND)
        self.assertIn("    // A 는 여기까지\n", merged)

    def test_nested_name_merge_only_itself(self) -> None:
        editor = FIRST.replace("namespace sw", "namespace sw::editor")
        self.assertEqual(1, merge_text(editor + editor)[1])
        self.assertEqual(0, merge_text(FIRST + editor)[1])

    def test_meaning_change_gap_stay(self) -> None:
        cases = {
            "include": '#include "Foo.h"\n',
            "include(.gen.inl)": '#include "Foo.cpp.gen.inl"\n',
            "#if 경계": "#if defined( SW_X )\n",
            "다른 네임스페이스": "namespace other\n{\n}\n",
            "extern": 'extern "C" void f();\n',
            "템플릿 · 특수화": "template <>\nstruct std::hash<sw::A>\n{\n};\n",
            "전역 SW_ 매크로": "SW_REGISTER( sw::A );\n",
            "그 밖의 전역 선언": "struct ImVec2;\n",
        }
        for reason, between in cases.items():
            text = FIRST + between + SECOND + ("#endif\n" if reason == "#if 경계" else "")
            self.assertEqual([reason], [gap.reason for gap in find_gap_list(text)], reason)
            self.assertEqual((text, 0), merge_text(text))

    def test_else_between_blocks_stays(self) -> None:
        text = f"#if defined( SW_X )\n{FIRST}#else\n{SECOND}#endif\n"
        self.assertEqual((text, 0), merge_text(text))

    def test_brace_mismatch_across_branch_is_skipped(self) -> None:
        text = "namespace sw\n{\n#if A\n    void f() {\n#else\n    void g() {\n#endif\n    }\n}\n"
        self.assertIsNone(find_gap_list(text))


# ------------------------------------------------------------------------------
# 이름 전수 집계(`name_reports.py`) 회귀 검사 — 종류별 이름을 낱말로 쪼개 센다.
# ------------------------------------------------------------------------------
class NamingCensusTest(unittest.TestCase):
    def test_names_are_split_into_words(self) -> None:
        census = make_census([("member", "_walkSpeed", "a.h"), ("function", "hoverMark", "a.h"), ("file", "SceneWalkKey", "Source/a/SceneWalkKey.h")])
        assert set(census["walk"]) == {"_walkSpeed", "SceneWalkKey"} and census["walk"]["_walkSpeed"] == ("member", "a.h"), census
        assert "hover" in census and "mark" in census and "_" not in "".join(census), census

    def test_concepts_count_synonym_names(self) -> None:
        census = make_census([("function", "liveReload", "a.h"), ("member", "_reloadLive", "a.h"), ("type", "SceneFingerprint", "a.h"), ("type", "SceneDigest", "a.h")])
        rows = count_concepts(census, {"해시": {"word": "Digest", "synonyms": ["Fingerprint"]}, "바꿔 끼우기": {"word": "HotReload", "synonyms": ["LiveReload"]}})  # keep-old-name
        self.assertEqual(rows, [("해시", "Digest", "Fingerprint", ["SceneFingerprint"]), ("바꿔 끼우기", "HotReload", "LiveReload", ["liveReload"])])   # 음성: 차례가 다른 _reloadLive keep-old-name

    def test_declarations_have_their_scope(self) -> None:
        """조사와 겹침 판정의 바탕. 선언 매크로 · `alignas` · 함수 형식 인자가 붙은 칸을 함수의 매개변수로 읽으면 두 판정이 함께 틀린다."""
        list_name, list_type = collect_scoped_names(
            "struct Base { int _base; };\nstruct Pool : public Base\n{\n    PROPERTY( Editor( Min = 0 ) )\n    int32 _count{ 0 };\n    alignas( 64 ) atomic<bool> _bOpen;\n"
            "    Delegate<void( int32 value )> _onChanged;\n    void lock( int32 wait ) SW_ACQUIRE_LOCK()\n    {\n        int32 left = wait;\n    }\n"
            "    Pool& operator=( const Pool& other );\n};\n")
        found = {(item.category, item.name, item.owner, item.line) for item in list_name if item.category in ("member", "parameter", "local")}
        self.assertEqual(found, {("member", "_base", "Base", 1), ("member", "_count", "Pool", 5), ("member", "_bOpen", "Pool", 6), ("member", "_onChanged", "Pool", 7),
                                 ("parameter", "wait", "Pool", 8), ("local", "left", "Pool", 10), ("parameter", "other", "Pool", 12)})
        self.assertIn(("Pool", ["Base"]), list_type)

    def test_extern_block_is_a_namespace_scope(self) -> None:
        """`extern "C" {` 는 이름공간 범위다. `strip_code` 가 따옴표를 남겨(`extern " "`) 함수 본문으로 읽으면 안의 전역이 지역이 되고 함수가 빠진다."""
        list_name, _ = collect_scoped_names('extern "C"\n{\n    int g_count;\n    void walk( int step );\n}\n')
        self.assertEqual({(item.category, item.name) for item in list_name}, {("global", "g_count"), ("function", "walk"), ("parameter", "step")})

    def test_audit_classifies_names(self) -> None:
        def classify(category: str, name: str, cpp_type: str) -> tuple[str, bool, str] | None:
            found = classify_variable(ScopedName(category, name, "", "", cpp_type, 1))
            return found and found[:3]

        self.assertEqual(classify("member", "_open", "atomic<bool>"), ("type-prefix", True, "_bOpen"))
        self.assertEqual(classify("local", "object", "const GameObject*"), ("type-prefix", True, "pObject"))
        self.assertEqual(classify("local", "count", "static uint32"), ("scope-prefix", True, "s_count"))
        self.assertEqual(classify("member", "count", "uint32"), ("scope-prefix", True, "_count"))
        self.assertEqual(classify("local", "tileCount", "constexpr uint32"), ("constant-prefix", True, "kTileCount"))
        self.assertEqual(classify("parameter", "inoutPath", "vector<TagID>&"), ("container-prefix", False, "inoutListPath"))
        self.assertEqual(classify("parameter", "text", "string&"), ("out-parameter", False, "outText"))
        for category, name, cpp_type in (("member", "_bOpen", "bool"), ("local", "s_bReady", "static bool"), ("parameter", "pOutBuffer", "uint8*"), ("member", "kCount", "static constexpr uint32"),
                                         ("parameter", "text", "const string&"), ("member", "_bytes", "vector<uint8>"), ("member", "_arrSlot", "Object*")):
            self.assertIsNone(classify(category, name, cpp_type), name)
        document = "#### One verb per concept\n\n| 개념 | 동사 | 쓰지 않는 것 |\n| --- | --- | --- |\n| 내주기 | `allocate` | `alloc` |\n| 조회 | `get` · `find` | `fetch`, 값을 돌려주는 `ensure` |\n\n#### 다음\n`record` 는 기록이다.\n"
        verbs = read_verb_table(document, ["is"])

        def classify_name(name: str, cpp_type: str = "void") -> tuple[str, bool, str] | None:
            found = classify_function(ScopedName("function", name, "", "", cpp_type, 1), verbs)
            return found and found[:3]

        self.assertEqual(classify_name("allocSlot"), ("verb-table", True, "allocateSlot"))
        self.assertEqual(classify_name("fetchSlot"), ("verb-table", True, ""), "고른 동사가 둘이면 사람이 정한다")
        self.assertEqual(classify_name("wobbleSlot"), ("verb-wobble", False, ""))
        self.assertEqual(classify_name("findKeyOf"), ("trailing-preposition", False, ""))
        for name in ("getSlot", "recordSlot", "isOpen", "ownsSlot", "allocation_count"):
            self.assertIsNone(classify_name(name), name)
        with self.assertRaises(CommandError):
            read_verb_table("표가 없다", [])

    def test_audit_narrows_a_row_to_its_files(self) -> None:
        """개명은 파일의 그 낱말을 모두 바꾼다. 걸리지 않은 선언이 함께 있는 파일과 그 짝은 손으로 고칠 칸으로 간다."""
        def find_row(path: str, map_declared: dict[str, int]) -> tuple[str, str]:
            finding = Finding("type-prefix", True, "_open", path, 3, "Pool", "member", "_bOpen", "")
            (_, row), = make_rows([finding], {"_open": map_declared}, {"Source/a.h", "Source/a.cpp", "Source/b.h"})
            return row.paths, row.by_hand

        self.assertEqual(find_row("Source/a.h", {"Source/a.h": 1}), ("", ""))
        self.assertEqual(find_row("Source/a.h", {"Source/a.h": 1, "Source/b.h": 1}), ("Source/a.cpp;Source/a.h", ""))
        self.assertEqual(find_row("Source/a.h", {"Source/a.h": 2, "Source/b.h": 1}), ("-", "Source/a.cpp;Source/a.h"))

    def test_audit_lists_types_files_and_folders(self) -> None:
        set_suffix = read_type_suffixes("`…Manager` · `I…Listener` · `AbilitySpec` · `getSlot`")
        self.assertEqual(set_suffix, {"Manager", "Listener", "Spec", "Slot"})
        found = [classify_type(ScopedName("type", name, "", "", "", 1), set_suffix) for name in ("PoolManager", "Pool", "PoolKeeper")]
        self.assertEqual([item and item[:2] for item in found], [None, None, ("suffix-Keeper", False)])
        rows = make_path_rows({"Source/A/Types.h": [("stem:Types", "Source/A/Types.h: 까닭"), ("kept", "_multiTypeHeaders")], "Source/A/Two.h": [("main-type", "까닭")]},
                              [("Source/Gizmos/A.h", "Gizmos", "term:gizmos", "Source/Gizmos/A.h: 낱말"), ("Source/Gizmos/B.h", "Gizmos", "term:gizmos", "낱말"), ("Source/A/Foo.h", "Foo", "word", "낱말")],
                              {"Source/A/Types.h": ["PoolKey"], "Source/A/Two.h": ["One", "Two2"]})
        self.assertEqual([(row.group, row.old, row.suggest, row.hint) for _, row in rows],
                         [("file-main-type", "Source/A/Two.h", "", "까닭"), ("file-stem", "Source/A/Types.h", "PoolKey.h", "까닭"), ("file-word", "Source/A/Foo.h", "", "낱말"),
                          ("folder-term", "Source/Gizmos", "", "낱말")])

    def test_audit_writes_a_table_the_rename_reads(self) -> None:
        row = TableRow("_open", group="type-prefix", suggest="_bOpen", declared="Source/a.h:3")
        with tempfile.TemporaryDirectory() as folder:
            out_dir = Path(folder)
            self.assertEqual(write_audit(out_dir, [(True, row)] * 3 + [(False, row._replace(group="verb-run"))], 2), [("violations", 3, 2), ("candidates-verb", 1, 1)])
            self.assertEqual([found for _, found in read_rename_rows(out_dir / "violations-01.tsv")], [row, row])
            write_audit(out_dir, [(True, row)], 2)
            self.assertFalse((out_dir / "violations-02.tsv").exists(), "앞 조사의 표는 남지 않는다")
            write_rename_table(out_dir / "violations-01.tsv", [row._replace(new="_bOpen")])
            with self.assertRaises(CommandError, msg="사람이 채운 표는 지우지 않는다"):
                write_audit(out_dir, [(True, row)], 2)


# ------------------------------------------------------------------------------
# new-api-names 회귀 검사 — diff 글에서 새 함수 · 멤버 · 등록 이름 · Config 키를 모으고, 두 갈래가 각자 더한 같은 이름을 겹침으로 낸다.
# ------------------------------------------------------------------------------
BRANCH_A = """diff --git a/Source/Engine/Rendering/Renderer/RenderStability.h b/Source/Engine/Rendering/Renderer/RenderStability.h
--- a/Source/Engine/Rendering/Renderer/RenderStability.h
+++ b/Source/Engine/Rendering/Renderer/RenderStability.h
@@ -1,3 +1,5 @@
+        [[nodiscard]] static uint32 countSettledFrames( const FrameViewTarget& target );
+        uint32 _settledFrameCount{ 0 };
diff --git a/Source/Engine/Rendering/Renderer/RenderWatches.cpp b/Source/Engine/Rendering/Renderer/RenderWatches.cpp
--- /dev/null
+++ b/Source/Engine/Rendering/Renderer/RenderWatches.cpp
@@ -0,0 +1,2 @@
+    SW_AUTOMATION_WATCH( renderSettled, "Render.Settled", "Frames settled", &readSettled );
+    #define SW_AUTOMATION_WATCH( id, pName, pDescription, pRead ) "ignored"
diff --git a/Config/Engine/EngineConfig.json b/Config/Engine/EngineConfig.json
--- a/Config/Engine/EngineConfig.json
+++ b/Config/Engine/EngineConfig.json
@@ -1,2 +1,3 @@
+    "_renderStability": { "_frames": 4 },
"""

BRANCH_B = """diff --git a/Source/Engine/Rendering/Renderer/RenderStability.h b/Source/Engine/Rendering/Renderer/RenderStability.h
--- a/Source/Engine/Rendering/Renderer/RenderStability.h
+++ b/Source/Engine/Rendering/Renderer/RenderStability.h
@@ -1,3 +1,4 @@
+        uint32 _settledFrameCount = 0;
diff --git a/Source/Engine/Audio/AudioWatches.cpp b/Source/Engine/Audio/AudioWatches.cpp
--- a/Source/Engine/Audio/AudioWatches.cpp
+++ b/Source/Engine/Audio/AudioWatches.cpp
@@ -1,2 +1,3 @@
+    SW_AUTOMATION_WALL_WATCH( audioSettled, "Render.Settled", "Voices settled", &readVoices );
diff --git a/Source/Engine/Audio/AudioMixer.h b/Source/Engine/Audio/AudioMixer.h
--- a/Source/Engine/Audio/AudioMixer.h
+++ b/Source/Engine/Audio/AudioMixer.h
@@ -1,2 +1,3 @@
+        uint32 _settledFrameCount{ 0 };
-        [[nodiscard]] uint32 countSettledFrames() const;
+        [[nodiscard]] uint32 countSettledFrames( uint32 bus ) const;
diff --git a/Config/Engine/EngineConfig.json b/Config/Engine/EngineConfig.json
--- a/Config/Engine/EngineConfig.json
+++ b/Config/Engine/EngineConfig.json
@@ -1,2 +1,3 @@
+    "_renderStability": { "_frames": 8 },
"""


#: .cpp 안의 리플렉션 형식 — 바로 앞 줄이 PROPERTY · FUNCTION 인 칸 · 함수만 이름이다. 본문의 대입 · 호출 줄은 아니다.
SOURCE_REFLECTION = """diff --git a/Source/Engine/World/Physics/LaunchVelocity.cpp b/Source/Engine/World/Physics/LaunchVelocity.cpp
--- a/Source/Engine/World/Physics/LaunchVelocity.cpp
+++ b/Source/Engine/World/Physics/LaunchVelocity.cpp
@@ -1,2 +1,9 @@
+        PROPERTY( Min = 0.0 )
+        float32 _launchSpeed;
+        FUNCTION()
+        void launchNow();
+        uint8 _bPendingLaunch;
+        _bPendingLaunch = SW_TRUE;
+        steerTowardVelocity();
"""


class ApiDiffTest(unittest.TestCase):
    def test_collect_each_type(self) -> None:
        names = {(n._category, n._name) for n in parse_new_names(BRANCH_A)}
        self.assertEqual(names, {("function", "countSettledFrames"), ("member", "_settledFrameCount"), ("registration", "Render.Settled"), ("config", "_renderStability")})

    def test_reflected_names_in_source(self) -> None:
        names = {(n._category, n._name) for n in parse_new_names(SOURCE_REFLECTION)}
        self.assertEqual(names, {("member", "_launchSpeed"), ("function", "launchNow")})

    def test_name_on_removed_line_is_not_new(self) -> None:
        self.assertNotIn("countSettledFrames", {n._name for n in parse_new_names(BRANCH_B)})

    def test_overlap_across_refs(self) -> None:
        overlaps = find_overlaps({"w-a": parse_new_names(BRANCH_A), "w-b": parse_new_names(BRANCH_B)})
        self.assertEqual(set(overlaps), {("member", "_settledFrameCount", "Source/Engine/Rendering/Renderer/RenderStability.h"), ("registration", "Render.Settled", ""),
                                         ("config", "_renderStability", "Config/Engine/EngineConfig.json")})
        # 다른 파일의 같은 멤버 이름(AudioMixer.h)은 겹침이 아니다.
        self.assertEqual(overlaps[("member", "_settledFrameCount", "Source/Engine/Rendering/Renderer/RenderStability.h")],
                         [("w-a", "Source/Engine/Rendering/Renderer/RenderStability.h"), ("w-b", "Source/Engine/Rendering/Renderer/RenderStability.h")])

    def test_one_branch_alone_has_no_overlap(self) -> None:
        self.assertEqual(find_overlaps({"w-a": parse_new_names(BRANCH_A)}), {})
        self.assertEqual(find_overlaps({"w-a": [NewName("function", "f", "a.h")], "w-b": [NewName("function", "g", "a.h")]}), {})


if __name__ == "__main__":
    unittest.main()
