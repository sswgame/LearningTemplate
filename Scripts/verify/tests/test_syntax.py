"""
syntax 의 회귀 검사 — 묶음 TU 풀기, 헤더를 거친 TU 고르기, 새 파일의 명령 빌리기, 명령 가르기, 헤더 단독 모드.

실행: python -X utf8 Scripts/verify/tests/test_syntax.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.syntax import (SyntaxUnit, borrow_unit, describe_header_problem, find_unit_problems, is_configuration_guard, make_header_units,  # noqa: E402
                           make_units, read_other_platform_folders, select_units, split_command, strip_arguments, strip_header_arguments)
from common.compile_database import rewrite_command  # noqa: E402
from common.git import get_main_working_tree  # noqa: E402


def write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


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
            database = [{"directory": temporary, "file": unity.as_posix(), "command": f"cl -DUNITY -I{main_root}\\Source -I{main_root}\\build\\guards\\core /Foa.obj -c -- {unity}"},
                        {"directory": temporary, "file": (main_root / "Source/Core/A.cpp").as_posix(), "command": "cl -DALONE -c -- A.cpp"}]
            units = make_units(database, main_root, tree_root)
            self.assertEqual(sorted(units), ["source/core/a.cpp", "source/core/b.cpp"])
            self.assertEqual(units["source/core/a.cpp"].arguments, "cl -DALONE")   # 따로 짓는 항목이 앞선다
            self.assertEqual(units["source/core/b.cpp"].arguments, f"cl -DUNITY -I{tree_root}\\Source")   # 이 트리의 경로, 가드 · 산출물 없음
            self.assertEqual(units["source/core/b.cpp"].file, tree_root / "Source/Core/B.cpp")

    def test_module_guards_stay_in_the_main_tree(self) -> None:
        self.assertIn("guards", strip_arguments(r"cl -ID:\x\build\guards\m /Fo1.obj -c -- a.cpp", keep_module_guards=True))
        self.assertNotIn("guards", strip_arguments(r"cl -ID:\x\build\guards\m /Fo1.obj -c -- a.cpp", keep_module_guards=False))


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


CLANG_CL = get_main_working_tree(Path(__file__).resolve().parents[3]) / "Tools/LLVM/bin/clang-cl.exe"   # 워크트리에는 Tools 가 없다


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


class CommandTest(unittest.TestCase):
    def test_quoted_defines_stay_one_argument(self) -> None:
        self.assertEqual(split_command('cl.exe  -DNAME=\\"Release\\" "-IC:\\a b" /FID:/x.h -DV=1'), ["cl.exe", '-DNAME="Release"', "-IC:\\a b", "/FID:/x.h", "-DV=1"])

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
