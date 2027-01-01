"""
Scripts/Test/common/test_source_text.py

소스 글 · 경로 판정 검사 — C++ 글 다루기(`cpp_text.py`), include 그래프(`include_graph.py`), 층 · 타깃 경계(`layer_rules.py`), 경로 판정(`project_paths.py`).

실행: python -X utf8 Scripts/Test/common/test_source_text.py (CTest `Scripts.SourceText`).
"""

from __future__ import annotations

import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import project_paths  # noqa: E402
from common.config_file import ConfigError, require_config  # noqa: E402
from common.cpp_text import (DEV_COMMAND, DEV_HUD, DEV_STEP, DEV_WATCH, find_dev_registrations, find_function_spans, find_reflected_dev_entries, get_line_of, match_brace,
                             strip_code)  # noqa: E402
from common.file_store import file_sha256, to_cache_key  # noqa: E402
from common.fixture_files import write_fixture_file as write  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.include_graph import (BUILT_CXX_FOLDERS, IncludeClosure, added_files, changed_files, expand_unity_entries, find_missing_forced_headers, make_include_index,
                                  read_other_platform_folders, rewrite_command)  # noqa: E402
from common.layer_rules import (CMAKE_LISTS, GRID_FILE, LayerBoundaryRules, MODULE_GUARD_GROUP, TARGET_LAYERS_FILE, collect_dev_allow_headers, collect_guards, extract_includes,
                                extract_internal_access, find_runtime_dev_roots, find_target_problems, is_blocked_by, make_grid, read_guard_rules, read_layer_boundary_rules, read_target_rules)  # noqa: E402
from common.project_constants import CPP_LAYERED_SUFFIXES, DEV_FOLDERS_FILE  # noqa: E402
from common.project_paths import get_project_root, list_file_entries_under, list_files_under, list_relative_files_under, scan_file_entries_under  # noqa: E402
from common.repo_index import list_repo_files  # noqa: E402


# ------------------------------------------------------------------------------
# C++ · HLSL 글 읽기(`common/cpp_text.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
# C++ · HLSL 글 도우미(`common/cpp_text`) 회귀 검사. 주석 · 문자열 · 원시 문자열 · 문자 상수 · 전처리 줄을 같은 길이의 공백으로 바꾸고, 중괄호 짝을 찾고, 개발 등록 줄을 읽는다.
class StripCodeTest(unittest.TestCase):
    def test_strip_code(self) -> None:
        stripped = {
            'a // c\nb': 'a     \nb', 'x /* c\nd */ y': 'x     \n     y', 's = "q\\"w";': 's = "    ";', "c = 'x'; it's": "c = ' '; it's",
            'r = R"d(a)"b\n)d";': 'r = R       \n   ;', 'fooR"x"': 'fooR" "', '#define A \\\n  B\nint q;': '           \n   \nint q;',
            'u = "open\nnext': 'u = "    \nnext', '/* open': '       ',
        }
        for text, want in stripped.items():
            self.assertEqual(strip_code(text), want, repr(text))

    def test_match_brace(self) -> None:
        self.assertEqual(match_brace("f { a { b } c }", 2), 14)
        self.assertEqual(match_brace("f { open", 2), len("f { open"))   # 닫히지 않으면 글 길이 — 자르기가 끝까지 간다

    def test_get_line_of(self) -> None:
        self.assertEqual(get_line_of("a\nb\nc", 4), 3)


class DevRegistrationTest(unittest.TestCase):
    def test_registration_spans_skip_text_inside_literals(self) -> None:
        text = ('SW_AUTOMATION_QUERY_WATCH( w, "A.Slot", "slot it shows; -1 when closed (or none)", &read, false,\n false, Simulation );\n'
                'SW_DEV_COMMAND( c, "a.scene", "a.scene <x>", "tip", &run );\n'
                'SW_AUTOMATION_STEP( s, "Tap", nullptr, AutomationStepSchema::of<Params>( &validate ), AutomationStepDesc{}.withPrepare( &prepare ), Simulation );\n'
                'SW_DEBUG_HUD_CATEGORY( h, "physics", "Physics", 50, kNone, &write, &draw, "Physics" );\ntail')
        list_registration = find_dev_registrations(text)
        self.assertEqual([(registration.category, registration.name) for registration in list_registration],
                         [(DEV_WATCH, "A.Slot"), (DEV_COMMAND, "a.scene"), (DEV_STEP, "Tap"), (DEV_HUD, "physics")])
        # 자리는 매크로 이름부터 닫는 괄호 뒤의 `;` 까지다 — 설명 글의 `;` · 괄호와 인자 안의 괄호에 끊기지 않는다.
        self.assertTrue(text[list_registration[0].start:list_registration[0].end].endswith("Simulation );"))
        self.assertTrue(text[list_registration[2].start:list_registration[2].end].endswith("Simulation );"))
        self.assertEqual(text[list_registration[3].end:], "\ntail")

    def test_only_closed_literal_names_are_registrations(self) -> None:
        self.assertEqual(find_dev_registrations('#define SW_DEV_COMMAND( varName, pName, pUsage, pHelp, pFunc ) x'), [])   # 매크로 정의
        self.assertEqual(find_dev_registrations('SW_DEBUG_HUD_SECTION( npc, AIController::kName, "NPC", 1, 0, &write );'), [])    # 이름이 상수
        self.assertEqual(find_dev_registrations('SW_DEV_COMMAND( c, "a.b" "c", "u", "h", &run );'), [])                        # 이어 붙인 글
        self.assertEqual(find_dev_registrations('SW_DEV_COMMAND( c, "a.cut", "usage (open'), [])                               # 닫히지 않았다

    def test_reflected_entries(self) -> None:
        text = ('PROPERTY( NoSave, Tooltip = "count (of things)", Watch = "A.Field" )\nuint32 _count;\n'
                'FUNCTION( DevCommand = "a.run", Tooltip = "t" )\nvoid run();\n')
        self.assertEqual(find_reflected_dev_entries(text, "Watch"), ["A.Field"])
        self.assertEqual(find_reflected_dev_entries(text, "DevCommand"), ["a.run"])


# 함수 · 람다 본문 범위 도우미(`cpp_text.py`) 회귀 검사.
class FunctionSpansTest(unittest.TestCase):
    def test_function_and_lambda_names(self) -> None:
        code = (
            "bool A::loadFromAsset( const AssetID& id )\n{\n    if ( x )\n    {\n        call();\n    }\n"
            "    each( []( int v ) { use( v ); } );\n    each( [&] { other(); } );\n}\n\n"
            "static EditorTagHit evaluate( const State& s, const float2& a = float2{ 0.5f, 0.5f } )\n{\n    run( [this]() mutable {\n        inner( [] { deep(); } );\n    } );\n}\n"
            "int32 arr[2]{ 1, 2 };\n"
        )
        list_span = find_function_spans(code)
        names = [span.name for span in list_span]
        assert names == ["A::loadFromAsset", "A::loadFromAsset#lambda1", "A::loadFromAsset#lambda2", "evaluate", "evaluate#lambda1", "evaluate#lambda1#lambda1"], names   # 제어문 블록 · 배열 초기화는 함수 · 람다가 아니다

    def test_compile_time_branch_and_guarded_member_are_not_functions(self) -> None:
        """결함: `if constexpr (…) {` 가 함수 `constexpr`, `SW_GUARDED_BY( m ){ 0 }` 멤버 초기화가 함수 `SW_GUARDED_BY` 로 읽혔다 — 그 안의 자리가 엉뚱한 함수 이름을 얻었다."""
        code = ("void run()\n{\n    if constexpr ( kIsSmall )\n    {\n    }\n    else if constexpr ( kIsWide )\n    {\n        each( [] { call(); } );\n    }\n}\n"
                "struct A\n{\n    uint32 _count SW_GUARDED_BY( _mutex ){ 0 };\n};\n")
        self.assertEqual([span.name for span in find_function_spans(code)], ["run", "run#lambda1"])

    def test_conversion_operator_keeps_its_whole_name(self) -> None:
        """결함: `explicit operator bool() const {` 이 함수 `bool` 로 읽혔다."""
        code = ("struct A\n{\n    explicit operator bool() const { return true; }\n    operator uint32() const noexcept { return 0; }\n    bool isValid() const { return true; }\n};\n"
                "A::operator bool() const\n{\n    return true;\n}\n")
        self.assertEqual([span.name for span in find_function_spans(code)], ["operator bool", "operator uint32", "isValid", "A::operator bool"])


# ------------------------------------------------------------------------------
# 컴파일 DB 와 include 관계(`common/include_graph.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
# compile_database 의 회귀 검사 — 역 포함 표 캐시, 갈라진 커밋 기준의 바뀐 파일, 워크트리 명령 고쳐 쓰기, 다른 플랫폼 폴더.
def _write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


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
            with mock.patch("common.include_graph.INCLUDE_CACHE_FORMAT", "test-next"):   # 꼴이 바뀌면 옛 목록을 믿지 않는다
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


class ChangedBaseTest(unittest.TestCase):
    def test_changes_count_from_the_merge_base_not_the_moved_base(self) -> None:
        """기준(main)이 갈래보다 앞서 가도 기준에만 들어온 파일은 고르지 않는다(남의 오류가 섞여 작업자가 "무관한 오류" 로 넘겼다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            git = ["-c", "user.name=t", "-c", "user.email=t@localhost", "-c", "core.autocrlf=false"]
            run_git_or_raise(["init", "-q", "-b", "base"], cwd=root)
            _write(root / "Source/Core/Old.h")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "a"], cwd=root)
            run_git_or_raise(["checkout", "-q", "-b", "work"], cwd=root)
            _write(root / "Source/Core/Mine.cpp")
            _write(root / "Test/Unit/Core/TestMine.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "mine"], cwd=root)
            run_git_or_raise(["checkout", "-q", "base"], cwd=root)
            _write(root / "Source/Core/Theirs.cpp")
            run_git_or_raise(["add", "-A"], cwd=root)
            run_git_or_raise([*git, "commit", "-q", "-m", "theirs"], cwd=root)
            run_git_or_raise(["checkout", "-q", "work"], cwd=root)
            _write(root / "Source/Core/Old.h", "// 작업 트리\n")
            self.assertEqual(sorted(path.name for path in changed_files(root, "base")), ["Mine.cpp", "Old.h"])
            self.assertEqual(added_files(root, "base"), {"source/core/mine.cpp"})   # tidy 는 Source 만 본다
            self.assertEqual(sorted(path.name for path in changed_files(root, "base", BUILT_CXX_FOLDERS)), ["Mine.cpp", "Old.h", "TestMine.cpp"])
            self.assertEqual(added_files(root, "base", BUILT_CXX_FOLDERS), {"source/core/mine.cpp", "test/unit/core/testmine.cpp"})


class CommandTest(unittest.TestCase):
    def test_build_newer_than_the_tree_is_reported_before_running(self) -> None:
        """본 트리 빌드가 만든 층 pch 가 이 트리에 없는 헤더를 적으면(워크트리가 옛 커밋) TU 마다 지기 전에 그 헤더를 낸다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            _write(tree_root / "Source/Core/Old.h")
            layer_pch = _write(main_root / "build/X/Source/Core/pch/layer3/pch.h", '#include "Core/Old.h"\n#include "Core/Base/PassKey.h"\n#include <vector>\n')
            commands = [f"cl /FI{layer_pch.as_posix()} /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -TP"]
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), ["Source/Core/Base/PassKey.h", "Source/Engine/pch.h"])
            _write(tree_root / "Source/Core/Base/PassKey.h")
            _write(tree_root / "Source/Engine/pch.h")
            self.assertEqual(find_missing_forced_headers(commands, main_root, tree_root), [])

    def test_pch_headers_come_from_this_tree(self) -> None:
        """강제 포함한 cmake_pch.hxx 는 본 트리 헤더를 절대 경로로 적는다 — 그대로 두면 이 트리의 같은 헤더와 두 번 정의된다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            header = (main_root / "Source/Engine/pch.h").as_posix()
            pch = _write(main_root / "build/X/cmake_pch.hxx", f'#pragma clang system_header\n#ifdef __cplusplus\n#include "{header}"\n#endif\n')
            command = rewrite_command(f"cl /Yucmake_pch.hxx /FI{pch.as_posix()} -c a.cpp", main_root, tree_root)
            self.assertEqual(command, f"cl /FI{(tree_root / 'Source/Engine/pch.h').as_posix()} -c a.cpp")

    def test_carried_build_inputs_come_from_this_tree(self) -> None:
        """고정한 트리에 사본을 둔 생성 헤더는 build 아래여도 이 트리 것을 읽는다 — 그 밖의 build(vcpkg · 앞머리만 같은 폴더)는 본 트리 것이다."""
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "main", Path(temporary).resolve() / "tree"
            main, tree = main_root.as_posix(), tree_root.as_posix()
            command = rewrite_command(f"cl -I{main}/build/X/Generated -I{main}/build/X/Generated2 -I{main}/build/vcpkg_installed/include /FI{main}/build/X/Generated/A.gen.h",
                                      main_root, tree_root, ["build/X/Generated"])
            self.assertEqual(command, f"cl -I{tree}/build/X/Generated -I{main}/build/X/Generated2 -I{main}/build/vcpkg_installed/include /FI{tree}/build/X/Generated/A.gen.h")

    def test_other_platform_folders_leave_out_the_host(self) -> None:
        self.assertNotIn("Windows", read_other_platform_folders(Path(__file__).resolve().parents[3]))


def _make_unity_database(root: Path) -> tuple[list[dict], Path, Path, Path]:
    """묶음 TU 하나(원본 둘)와 그 가운데 하나의 개별 항목이 든 DB. (항목, 묶음 파일, 원본 a, 원본 b)."""
    source_a, source_b = _write(root / "Source/Engine/A.cpp"), _write(root / "Source/Physics/B.cpp")
    unity = _write(root / "build/X/Source/CMakeFiles/E.dir/Unity/unity_0_cxx.cxx",
                   f'/* generated by CMake */\n#include "{source_a.as_posix()}"\n\n#include "{source_b.as_posix()}"\n')
    unity_native = str(unity).replace("/", "\\")
    list_entry = [
        {"directory": "d", "file": unity.as_posix(), "command": f"cl -DUNITY /FoUnity\\unity_0_cxx.cxx.obj -c -- {unity_native}", "output": "u.obj"},
        {"directory": "d", "file": source_b.as_posix().upper(), "command": f"cl -DSOLO -c -- {source_b}", "output": "b.obj"},
    ]
    return list_entry, unity, source_a, source_b


class ExpandUnityTest(unittest.TestCase):
    def test_unity_entries_expand_to_one_entry_per_source(self) -> None:
        """묶음 항목은 빠지고 원본마다 항목 하나다. 개별 항목이 있는 원본은 그 명령을 남기고, 나머지는 묶음 명령의 파일 자리만 원본으로 바꾼다."""
        with tempfile.TemporaryDirectory() as temporary:
            list_entry, unity, source_a, source_b = _make_unity_database(Path(temporary).resolve())
            list_expanded = expand_unity_entries(list_entry)
            self.assertEqual(sorted(entry["file"].lower() for entry in list_expanded), sorted([source_a.as_posix().lower(), source_b.as_posix().lower()]))
            map_command = {Path(entry["file"]).name.lower(): entry["command"] for entry in list_expanded}
            self.assertIn("-DSOLO", map_command["b.cpp"])
            native_a = source_a.as_posix().replace("/", "\\")
            self.assertTrue(map_command["a.cpp"].endswith(f"-- {native_a}"))
            self.assertIn("-DUNITY", map_command["a.cpp"])
            self.assertNotIn(unity.name, "".join(entry["file"] for entry in list_expanded))

    def test_missing_unity_file_stops(self) -> None:
        """묶음 파일이 없으면 그 묶음의 원본이 말없이 빠지므로 멈춘다."""
        with tempfile.TemporaryDirectory() as temporary:
            list_entry, unity, _, _ = _make_unity_database(Path(temporary).resolve())
            unity.unlink()
            with self.assertRaisesRegex(RuntimeError, "unity_0_cxx.cxx"):
                expand_unity_entries(list_entry)


# include_closure 의 회귀 검사: 찾는 차례(따옴표 · 꺾쇠), 전이 닫힘, 강제 포함, 매크로 포함, 내용 해시.
def _key(path: Path) -> str:
    return to_cache_key(str(path))


class IncludeClosureTest(unittest.TestCase):
    def test_follows_nested_includes_in_search_order(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            include = root / "include"
            source = write(root / "src/a.cpp", '#include "local.h"\n#include <shared.h>\n#include <system_only>\n')
            local = write(root / "src/local.h", '#  include "deep/x.h"\n')
            shadowed = write(include / "local.h")   # 따옴표 include 는 포함한 파일의 폴더가 먼저다
            deep = write(include / "deep/x.h", "#if 0\n#include \"cond.h\"\n#endif\n")
            conditional = write(include / "cond.h")
            shared = write(include / "shared.h")
            write(root / "src/shared.h")   # 꺾쇠 include 는 포함한 파일의 폴더를 보지 않는다
            closure = IncludeClosure()
            self.assertEqual(closure.collect_paths(source, [include]), {_key(source), _key(local), _key(deep), _key(conditional), _key(shared)})
            self.assertNotIn(_key(shadowed), closure.collect_paths(source, [include]))
            list_file = closure.collect(str(source), [], (_key(include),))
            self.assertEqual(list_file, sorted(list_file))
            self.assertEqual(dict(list_file)[_key(deep)], file_sha256(deep))

    def test_forced_include_adds_and_macro_include_returns_none(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pch = write(root / "pch.h", '#include "base.h"\n')
            base = write(root / "base.h")
            source = write(root / "a.cpp")
            closure = IncludeClosure()
            self.assertEqual({path for path, _ in closure.collect(str(source), [str(pch)], ())}, {_key(source), _key(pch), _key(base)})
            write(root / "b.cpp", "#include SOME_MACRO\n")
            self.assertIsNone(closure.collect_paths(root / "b.cpp", []))
            self.assertIsNone(closure.collect(str(source), [str(root / "b.cpp")], ()), "강제 포함의 닫힘이 열려 있으면 TU 도 열려 있다")


# ------------------------------------------------------------------------------
# 층 · 타깃 경계(`common/layer_rules.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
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
            "Foundation/AsyncFile/AsyncFileIOSubsystem.h": "Foundation.Runtime",
            "Core/File/FileUtil.h": "Core.Runtime",
            "Foundation/Reflection/TypeInfo.h": "Foundation.Runtime",
            "Engine/System/Module/ReflectionSubsystem.h": "Engine.Runtime",
            "Engine/World/Object/GameObject/GameObjectHandle.h": "Engine.Runtime",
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
            make_grid({"heights": ["Core"], "types": ["Runtime"], "cell": {"Core": ["Core", "Dev"]}}, {}, Path(GRID_FILE))


# 경계(`lint layers` 의 `targets` 갈래) 음성 테스트 — 타깃 층 · 모듈 의존 · 개발 전용 · 서버 / 클라이언트 구성 · 모듈 안 층 · 에디터 View 위반 픽스처가 지고, 허용한 include 는 지난다.
#
# 저장소의 실제 표 · 매니페스트 · 헤더 목록을 읽고, 위반하는 파일은 include 글로만 만든다(파일을 쓰지 않는다).
DEBUG_DRAW = "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
MONOTONIC_CLOCK = "Core/Time/MonotonicClock.h"
DEV_TOOLS_INTERFACE = "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
DEV_TOOLS = "Dev/Tools/DevToolsHostSubsystem.h"
RHI_HANDLE = "Engine/Rendering/Graphics/RHI/RHIHandle.h"
GAME = "Source/Game/Samples/Hub"
ENGINE_BRIDGE = "Source/Engine/Fake/Bridge.h"
GAME_OBJECT = "Engine/World/Object/GameObject/GameObject.h"


class TargetRuleTest(unittest.TestCase):
    rules = read_target_rules(get_project_root(), list_repo_files(get_project_root()))

    def find_problems(self, path: str, *includes: str, **through: list[str]) -> list[str]:
        return [str(problem) for problem in find_target_problems({path: list(includes), **through}, self.rules)]

    def require_one(self, header: str, path: str, *includes: str, **through: list[str]) -> str:
        list_problem = self.find_problems(path, *includes, **through)
        self.assertEqual(1, len(list_problem), list_problem)
        self.assertIn(path, list_problem[0])
        self.assertIn(header, list_problem[0])
        return list_problem[0]

    def require_none(self, path: str, *includes: str) -> None:
        self.assertEqual([], self.find_problems(path, *includes))

    def find_type_folder(self, category: str) -> str:
        return next(module.folder for module in self.rules.list_module if module.category == category)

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
        self.require_one("Engine/Data/Serialization/Layout/GeneratedCodeIncludes.h", "Source/Core/Fake.cpp", "Fake.cpp.gen.inl")

    def test_generated_inline_below_engine_has_no_engine_include(self) -> None:
        path = "Source/Foundation/Fake.cpp"
        list_include = extract_includes(path, 'struct REFLECT() A {};\n#include "Fake.cpp.gen.inl"\n')
        self.assertEqual(["Foundation/Reflection/GeneratedCodeFoundationIncludes.h"], list_include)
        self.require_none(path, *list_include)

    def test_module_outside_dependencies_is_denied(self) -> None:
        kit, header = next((module, sorted(denied)[0]) for module in self.rules.list_module
                           if module.category == "Kit" and (denied := self.rules.map_guard[f"{MODULE_GUARD_GROUP}/{module.name}"]))
        message = self.require_one(header, f"Source/{kit.folder}/Fake.cpp", header)
        self.assertIn(f"{MODULE_GUARD_GROUP}/{kit.name}", message)

    def test_development_headers_open_only_to_development_files(self) -> None:
        self.require_none(f"{GAME}/Dev/Fake.cpp", DEBUG_DRAW, DEV_TOOLS_INTERFACE)
        self.require_one(DEV_TOOLS_INTERFACE, f"{GAME}/Fake.cpp", DEV_TOOLS_INTERFACE)
        self.require_one(DEV_TOOLS, f"{GAME}/Dev/Fake.cpp", DEV_TOOLS)
        # 배포 소스가 게임 `Dev/` 헤더를 거쳐 개발 모듈에 닿는다
        self.require_one(DEV_TOOLS_INTERFACE, f"{GAME}/Fake.cpp", "Game/Samples/Hub/Dev/Fake.h", **{f"{GAME}/Dev/Fake.h": [DEV_TOOLS_INTERFACE]})
        kit_folder = self.find_type_folder("Kit")
        for path in ("Source/Engine/Fake.cpp", "Source/Game/Framework/Runtime/Fake.cpp", f"Source/{kit_folder}/Fake.cpp"):
            with self.subTest(path=path):
                self.require_one(DEV_TOOLS_INTERFACE, path, DEV_TOOLS_INTERFACE)

    def test_dev_tools_opens_only_interface_folders_to_other_dev_modules(self) -> None:
        feature = self.find_type_folder("DevFeature")
        for path in ("Source/Dev/Game/Fake.cpp", f"Source/{feature}/Fake.cpp", f"Test/Unit/{feature}/Fake.cpp"):
            with self.subTest(path=path):
                self.require_none(path, DEV_TOOLS_INTERFACE)
                self.require_one(DEV_TOOLS, path, DEV_TOOLS)
                self.require_one(DEV_TOOLS, path, DEV_TOOLS_INTERFACE, **{f"Source/{DEV_TOOLS_INTERFACE}": [DEV_TOOLS]})   # 창구 헤더가 도구 내부를 끌어온다
        self.require_none("Source/Dev/Tools/Fake.cpp", DEV_TOOLS)

    def test_os_clock_is_denied_to_game_layers(self) -> None:
        self.require_one(MONOTONIC_CLOCK, f"{GAME}/Fake.cpp", MONOTONIC_CLOCK)
        self.require_none(f"{GAME}/Fake.cpp", "Core/Time/Clock.h")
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

    def test_development_field_headers_are_denied_to_shipping_sources(self) -> None:
        extension = self.find_type_folder("EditorExtension")
        for header in ("Foundation/Reflection/ReflectedFieldRead.h", "Foundation/Reflection/ReflectedMethod.h"):
            for path in ("Source/Foundation/Fake.cpp", "Source/Engine/Fake.cpp", "Source/Host/App/Fake.cpp", "Source/Host/Server/Fake.cpp", f"{GAME}/Fake.cpp"):
                with self.subTest(header=header, path=path):
                    self.require_one(header, path, header)
            for path in ("Source/Dev/Tools/Fake.cpp", "Source/Editor/Fake.cpp", f"Source/{extension}/Fake.cpp", f"{GAME}/Dev/Fake.cpp", "Test/Unit/Engine/Fake.cpp"):
                with self.subTest(header=header, path=path):
                    self.require_none(path, header)
        server = next(header for header in sorted(self.rules.map_guard["clientbuild"]) if header.startswith("Engine/Network/Server/"))
        self.require_one(server, f"Source/{extension}/Fake.cpp", server)   # 개발 헤더를 열어도 서버 전용 헤더는 막힌 채다

    def test_server_builds_interface_of_excluded_engine_folder(self) -> None:
        self.assertTrue(is_blocked_by("Engine/Audio/Scene/Fake.h", "serverbuild", "Engine/Audio"))
        self.assertTrue(is_blocked_by("Engine/Audio/Interfaces/Fake.h", "serverbuild", "Engine/Audio"))
        self.assertFalse(is_blocked_by("Engine/Audio/Interface/Fake.h", "serverbuild", "Engine/Audio"))
        self.assertTrue(is_blocked_by("Engine/Audio/Interface/Fake.h", "core", "Engine/Audio"))

    def test_allowed_header_is_the_only_exception(self) -> None:
        folder = self.find_type_folder("EditorExtension")
        self.require_none(f"Source/{folder}/Fake.cpp", RHI_HANDLE)
        other = next(header for header in sorted(self.rules.map_guard["editorextension"]) if header.startswith("Engine/Rendering/Graphics/RHI/"))
        self.require_one(other, f"Source/{folder}/Fake.cpp", other)
        self.require_one(other, f"Source/{folder}/Fake.cpp", RHI_HANDLE, **{f"Source/{RHI_HANDLE}": [other]})   # 연 헤더가 막힌 헤더를 끌어온다

    def test_grid_upper_cells_need_no_guard_row(self) -> None:
        # 표에 적지 않은 위 칸(높이 · 종류)은 격자에서 가드에 더해진다 — 직접 include 만 보는 격자 갈래가 못 보는 단위 테스트에도 걸린다
        self.require_one(DEV_TOOLS, "Test/Unit/Engine/Fake.cpp", DEV_TOOLS)
        self.require_one(DEV_TOOLS_INTERFACE, f"Source/{self.find_type_folder('Kit')}/Fake.cpp", DEV_TOOLS_INTERFACE)
        self.assertNotIn("Editor", require_config(get_project_root() / TARGET_LAYERS_FILE)["guard"]["engine"])

    def test_folder_without_guard_row_fails(self) -> None:
        list_problem = self.find_problems("Source/Programs/NewTool/Fake.cpp")
        self.assertTrue(len(list_problem) == 1 and "[target]" in list_problem[0], list_problem)

    def test_stale_table_rows_stop(self) -> None:
        root = get_project_root()
        rule_file = root / TARGET_LAYERS_FILE
        table = require_config(rule_file)
        map_rule = read_guard_rules(table, rule_file, root, self.rules.list_module)
        allow, folder = table["allow"], table["guardFolder"]
        cases = (
            ("Engine/NoSuchMovedFolder", {**map_rule, "engine": [*map_rule["engine"], "Engine/NoSuchMovedFolder"]}, allow, folder),
            ("Engine/NoSuchMovedHeader.h", map_rule, {**allow, "engine": ["Engine/NoSuchMovedHeader.h"]}, folder),
            ("Dev/Tools/**/NoSuchFolder", map_rule, {**allow, "devfeature": ["Dev/Tools/**/NoSuchFolder"]}, folder),
            ("NoSuchFolderName", map_rule, allow, {**folder, "engine": ["NoSuchFolderName"]}),
        )
        list_source_file = [path.removeprefix("Source/") for path in list_repo_files(root) if path.startswith("Source/")]
        for stale, case_rule, case_allow, case_folder in cases:
            with self.subTest(stale=stale), self.assertRaises(ConfigError) as context:
                collect_guards(list_source_file, case_rule, case_allow, case_folder, self.rules.list_module, rule_file)
            self.assertIn(stale, str(context.exception))
        with self.assertRaises(ConfigError):
            collect_dev_allow_headers({"game": ["Editor"]}, {"game": ["Engine/Rendering/Graphics/DebugDraw"]}, {"game": []}, rule_file)


def _read_boundary_rules(list_extension: list[str]) -> LayerBoundaryRules:
    """린트 `layers` 와 같은 입력(C++ 파일 · `CMakeLists.txt`)으로 층 · 내부 가드 규칙을 읽는다."""
    root = get_project_root()
    list_file = [path for path in list_repo_files(root) if path.startswith(("Source/", "Test/"))]
    map_access = {path: extract_internal_access(path, (root / path).read_text(encoding="utf-8", errors="replace"))
                  for path in list_file if path.endswith((*CPP_LAYERED_SUFFIXES, CMAKE_LISTS))}
    return read_layer_boundary_rules(root, [path for path in list_file if path.endswith(CPP_LAYERED_SUFFIXES)], list_extension,
                                     {path: access for path, access in map_access.items() if access})


class LayerBoundaryTest(unittest.TestCase):
    """층 · 폴더 · 에디터 View 경계 — 실제 층 표와 저장소 헤더 목록을 읽는다. 타깃 가드와 섞이지 않게 문제 줄의 가드 이름까지 본다."""

    root = get_project_root()
    rules = TargetRuleTest.rules
    list_extension = [module.folder for module in rules.list_module if module.category == "EditorExtension"]
    layers = _read_boundary_rules(list_extension)

    def pick(self, guard: str) -> str:
        """가드 @p guard 가 막는 헤더 하나(`Source/` 기준)."""
        return sorted(header for header in self.layers.map_guard[guard] if header.startswith("Source/"))[0].removeprefix("Source/")

    def require_denied(self, guard: str, path: str, header: str, *includes: str, **through: list[str]) -> None:
        list_problem = find_target_problems({path: list(includes or (header,)), **through}, self.rules, self.layers)
        list_own = [problem for problem in list_problem if problem.path == path]   # 거쳐 가는 픽스처 헤더도 자기 경계로 판정된다
        self.assertEqual(1, len(list_own), list_problem)
        self.assertIn(guard, list_own[0].message)
        self.assertIn(header, list_own[0].message)

    def require_passed(self, path: str, *includes: str, **through: list[str]) -> None:
        self.assertEqual([], find_target_problems({path: list(includes), **through}, self.rules, self.layers))

    def test_upper_layer_fails_in_lower_layer_and_its_unit_test(self) -> None:
        header = self.pick("EngineLayers.layer11")
        for path in ("Source/Engine/Base/Fake.cpp", "Source/Engine/Base/Fake.h", "Test/Unit/Engine/Base/Fake.cpp"):
            with self.subTest(path=path):
                self.require_denied("EngineLayers.layer11", path, header)
        self.require_passed("Source/Engine/System/Launch/Fake.cpp", header)
        self.require_denied("GameFrameworkLayers.layer5", "Source/Game/Framework/Runtime/Base/Fake.cpp", self.pick("GameFrameworkLayers.layer5"))
        self.require_denied("EditorLayers.layer8", "Source/Editor/Base/Fake.cpp", self.pick("EditorLayers.layer8"))

    def test_core_folders_have_no_layer_guard(self) -> None:
        """Core 의 폴더끼리는 include 를 막지 않는다 — 파일 순환만 린트가 막는다. 위 타깃은 타깃 가드가 그대로 막는다."""
        self.assertEqual([], [name for name in self.layers.map_guard if name.startswith("CoreLayers.")])
        self.require_passed("Source/Core/Math/Fake.cpp", "Core/Container/array.h")

    def test_foundation_layers_point_down_and_skip_unit_tests(self) -> None:
        """전송이 연결 · 메시지를, 연결이 메시지를 보지 못한다. 테스트는 부분 하나가 지어 층이 없다."""
        router, endpoint = "Foundation/Network/Message/NetMessageRouter.h", "Foundation/Network/Connection/NetEndpoint.h"
        message = f"FoundationLayers.layer{self.layers.find_module_layer(f'Source/{router}')[2]}"
        self.require_denied(message, "Source/Foundation/Network/Connection/Fake.h", router)
        self.require_denied("FoundationLayers.layer", "Source/Foundation/Network/Transport/Datagram/Fake.cpp", endpoint)
        self.require_denied("FoundationLayers.layer", "Source/Foundation/Network/Transport/Stream/Fake.cpp", "Foundation/Network/Transport/Datagram/INetTransport.h")
        self.require_passed("Source/Foundation/Network/Message/Fake.cpp", router, endpoint)
        self.require_passed("Test/Unit/Foundation/Network/Connection/Fake.cpp", router)

    def test_editor_leaf_header_is_open_to_every_layer(self) -> None:
        self.require_passed("Source/Editor/Base/Fake.cpp", "Editor/Base/Workspace/EditorSubsystems.h")

    def test_folder_guard_applies_to_compiled_files_of_the_folder(self) -> None:
        self.require_denied("EngineLayers.folderGuard:World/Physics", "Source/Engine/World/Physics/Fake.cpp", MONOTONIC_CLOCK)
        self.require_passed("Source/Engine/World/Physics/Fake.h", MONOTONIC_CLOCK)
        self.require_denied("GameFrameworkLayers.folderGuard:Character/AI", "Source/Game/Framework/Runtime/Character/AI/Fake.cpp", "Core/Time/WallClock.h")

    def test_model_does_not_see_views(self) -> None:
        header = self.pick("EditorLayers.modelView")
        self.require_denied("EditorLayers.modelView", "Source/Editor/Panels/Fake/Model/Fake.cpp", header)
        allowed = "Editor/Shell/GUI/Panel/EditorPanel.h"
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
        self.require_denied("EditorLayers.modelView", "Source/Editor/Base/Commands/Fake.cpp", "<ImGui>", "imgui.h")
        extension = "Game/Framework/Plugin/Editor/GameplayTools"
        self.require_denied(f"{extension}.modelView", f"Source/{extension}/Fake/Model/Fake.cpp", "<ImGui>", "imgui.h")
        self.require_passed("Source/Editor/Panels/Fake/Fake.cpp", "imgui.h")

    def test_view_does_not_see_the_model_unless_exempt(self) -> None:
        header = GAME_OBJECT
        self.require_denied("EditorLayers.panelView", "Source/Editor/Panels/Fake/Fake.cpp", header)
        for path in ("Source/Editor/Base/Fake.cpp", "Test/Unit/Editor/Panels/Fake.cpp", "Source/Editor/Fake.cpp"):
            with self.subTest(path=path):
                self.require_passed(path, header)

    def test_extension_module_has_model_and_view_boundary(self) -> None:
        extension = "Game/Framework/Plugin/Editor/GameplayTools"
        view = self.pick(f"{extension}.modelView")
        self.require_denied(f"{extension}.modelView", f"Source/{extension}/Fake/Model/Fake.cpp", view)
        self.require_denied("EditorLayers.panelView", f"Source/{extension}/Fake.cpp", GAME_OBJECT)

    def test_internal_header_fails_in_a_unit_without_the_macro(self) -> None:
        """`EngineSubsystems.h` 의 `#error` 를 컴파일 없이 먼저 본다 — 게임 · 에디터 · 테스트의 번역 단위가 `EngineThreadAccess.h` 를 거쳐 닿는 꼴."""
        bridge, internal = "Engine/Base/EngineThreadAccess.h", "Engine/Base/Subsystem/EngineSubsystems.h"
        through = {f"Source/{bridge}": [internal]}
        for path in (f"{GAME}/Fake.cpp", "Source/Game/Framework/Runtime/Gameplay/Fake.cpp", "Source/Editor/Base/Fake.cpp", "Test/Unit/Editor/Base/Fake.cpp", f"Test/Unit/{GAME.removeprefix('Source/')}/Fake.cpp"):
            with self.subTest(path=path):
                self.require_denied("#error(", path, internal, bridge, **through)
        # 폴더 CMakeLists 의 정의(단위 테스트는 짝 모듈의 것) · 테스트 파일의 #define 이 연다
        for path in ("Source/Engine/Fake.cpp", "Source/Dev/Tools/Fake.cpp", "Source/Host/App/Fake.cpp", "Test/Unit/Engine/Fake.cpp", "Test/Unit/Editor/Base/Asset/TestAssetWriter.cpp"):
            with self.subTest(path=path):
                self.require_passed(path, bridge, **through)
        self.assertEqual([], [problem for problem in find_target_problems({f"{GAME}/Fake.h": [bridge], **through}, self.rules, self.layers) if "#error(" in problem.message],
                         "헤더는 그것을 include 하는 번역 단위가 판정한다")

    def test_internal_access_is_read_from_guards_defines_and_cmake(self) -> None:
        guard = '#if !defined( SW_B_INTERNAL ) && !defined(SW_A_INTERNAL)\n    #error "x"\n#endif\n'
        self.assertEqual([["SW_A_INTERNAL", "SW_B_INTERNAL"], []], extract_internal_access("Source/Engine/Fake.h", guard))
        for text in ('#ifndef SW_A_INTERNAL\n#error "x"\n#endif\n', '#if !defined( SW_A_INTERNAL ) \\\n    && !defined( SW_B_INTERNAL )\n#error "x"\n#endif\n'):
            self.assertIn("SW_A_INTERNAL", extract_internal_access("Source/Engine/Fake.h", text)[0], text)
        self.assertEqual([[], ["SW_A_INTERNAL"]], extract_internal_access("Test/Unit/Fake.cpp", "#define SW_A_INTERNAL // 까닭\n"))
        self.assertEqual([[], ["SW_A_INTERNAL"]], extract_internal_access("Source/Engine/CMakeLists.txt", "DEFINITIONS SW_A_INTERNAL # SW_B_INTERNAL 은 주석\n"))
        for text in ('#if !defined( SW_LIMIT )\n#error "x"\n#endif\n', "#if !defined( SW_A_INTERNAL )\n    #define X\n#endif\n", "// SW_A_INTERNAL\n"):
            self.assertIsNone(extract_internal_access("Source/Engine/Fake.h", text), text)

    def test_include_form_does_not_change_the_boundary(self) -> None:
        self.assertEqual([MONOTONIC_CLOCK, "vector"], extract_includes("Source/Engine/Fake.cpp", f"#include <{MONOTONIC_CLOCK}>\n  # include <vector>\n"))

    def test_enum_only_generated_file_does_not_include_the_engine(self) -> None:
        path = "Source/Engine/Fake.cpp"
        self.assertEqual(["Foundation/Reflection/TypeDesc.h"], extract_includes(path, 'ENUM()\nenum class A {};\n#include "Fake.cpp.gen.inl"\n'))
        self.assertEqual(["Foundation/Reflection/GeneratedCodeFoundationIncludes.h", "Engine/Data/Serialization/Layout/GeneratedCodeIncludes.h"],
                         extract_includes(path, 'struct REFLECT() A {};\n#include "Fake.cpp.gen.inl"\n'))


# ------------------------------------------------------------------------------
# 폴더 아래 파일 목록(`Scripts/common/project_paths.py`) 검사 — configure 생성기가 한 프로세스에서 나눠 쓰는 목록이다.
#
# - 차례는 `sorted(root.rglob("*"))` 의 파일과 같다(이름이 다른 이름의 앞머리인 폴더 · 파일, 대소문자가 섞인 이름).
# - `list_files_under` · `list_relative_files_under` 는 같은 파일 · 같은 차례를 `Path` 와 `/` 구분 글로 낸다.
# - 이미 훑은 폴더의 하위 폴더는 다시 훑지 않고 잘라 낸다. 잘라 낸 것은 직접 훑은 것과 같다. 없는 폴더는 빈 목록이다.
# ------------------------------------------------------------------------------
FILES = ("b.txt", "a/z.txt", "a/m/deep.txt", "a.txt", "a.b/x.txt", "a-b/x.txt", "ab", "A2/q.txt", "B/c.txt", "Zeta.txt", "c/Model/n.h", "c/model.h")


class FileListTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve() / "tree"
        for name in FILES:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_text("", encoding="utf-8")
        (self.root / "empty").mkdir()

    def test_order_is_the_sorted_path_order(self) -> None:
        expected = sorted(path for path in self.root.rglob("*") if path.is_file())
        self.assertEqual([Path(entry.path) for entry in scan_file_entries_under(self.root)], expected)
        self.assertEqual(list(list_files_under(self.root)), expected)
        self.assertEqual(list(list_relative_files_under(self.root)), [path.relative_to(self.root).as_posix() for path in expected])
        self.assertEqual(len(expected), len(FILES))

    def test_sub_folder_is_cut_from_the_scanned_parent(self) -> None:
        list_files_under(self.root)
        with mock.patch.object(project_paths, "scan_file_entries_under", side_effect=AssertionError("이미 훑은 폴더 아래를 다시 훑었다")):
            self.assertEqual(list(list_relative_files_under(self.root / "a")), ["m/deep.txt", "z.txt"])
            self.assertEqual([entry.name for entry in list_file_entries_under(self.root / "c" / "Model")], ["n.h"])
        # `a` 로 시작하는 다른 폴더(`a.b` · `a-b` · `ab`)의 파일은 `a` 아래가 아니다
        self.assertEqual(list(list_files_under(self.root / "a")), [Path(entry.path) for entry in scan_file_entries_under(self.root / "a")])

    def test_missing_and_empty_folders_have_no_files(self) -> None:
        self.assertEqual(list_files_under(self.root / "no_such_folder"), ())
        list_files_under(self.root)
        self.assertEqual(list_relative_files_under(self.root / "empty"), ())   # 잘라 낸 것이 비면 직접 훑는다 — 빈 폴더다


if __name__ == "__main__":
    unittest.main()
