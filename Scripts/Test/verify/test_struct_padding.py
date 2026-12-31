"""
Scripts/Test/verify/test_struct_padding.py

칸 순서로 줄어드는 형식 재기(`struct_padding.py`) 검사 — 배치 계산, 컴파일 명령에서 파싱 인자 고르기, libclang 으로 읽은 배치.

실행: python -X utf8 Scripts/Test/verify/test_struct_padding.py (CTest `Scripts.StructPadding`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import require_table  # noqa: E402
from common.git import get_main_working_tree  # noqa: E402
from common.project_constants import KEY_LLVM_TOOLS_SUBDIR  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.tool_download import load_search_paths  # noqa: E402
from environment_setup.tool_install import find_lib_clang_dll_path  # noqa: E402
from lint.lint_rule import ExceptionTable  # noqa: E402
from verify.struct_padding import (FieldLayout, KEPT_SECTION, KEPT_TABLE_PATH, ParseJob, ParseResult, RecordLayout, compute_packed_size, list_parse_arguments, merge_records,
                                   parse_unit)  # noqa: E402


def _make_record(size: int, align: int, *fields: FieldLayout, start: int = 0, line: int = 1) -> RecordLayout:
    return RecordLayout("sw::X", "Core/X.h", line, size, align, start, fields)


class ComputePackedSizeTest(unittest.TestCase):
    def test_small_field_fills_the_hole(self) -> None:
        record = _make_record(24, 8, FieldLayout("_a", 0, 4, 4), FieldLayout("_p", 64, 8, 8), FieldLayout("_b", 128, 4, 4))
        self.assertEqual(16, compute_packed_size(record))

    def test_tail_padding_stays(self) -> None:
        record = _make_record(16, 8, FieldLayout("_p", 0, 8, 8), FieldLayout("_b", 64, 1, 1))
        self.assertEqual(16, compute_packed_size(record))

    def test_first_field_follows_the_base(self) -> None:
        """기반이 12 바이트에서 끝나면 4 바이트 칸이 먼저 와야 8 바이트 칸 앞에 구멍이 없다."""
        record = _make_record(32, 8, FieldLayout("_p", 128, 8, 8), FieldLayout("_a", 192, 4, 4), start=12)
        self.assertEqual(24, compute_packed_size(record))

    def test_split_bit_field_shares_one_unit(self) -> None:
        record = _make_record(12, 4, FieldLayout("_bA", 0, 1, 1, bit_width=1), FieldLayout("_n", 32, 4, 4), FieldLayout("_bB", 64, 1, 1, bit_width=1))
        self.assertEqual(8, compute_packed_size(record))

    def test_empty_member_without_address_takes_no_space(self) -> None:
        record = _make_record(8, 8, FieldLayout("_p", 0, 8, 8), FieldLayout("_deleter", 0, 1, 1))
        self.assertEqual(8, compute_packed_size(record))

    def test_over_aligned_field_keeps_the_layout(self) -> None:
        record = _make_record(192, 64, FieldLayout("_a", 0, 4, 4), FieldLayout("_b", 512, 8, 64, over_aligned=True), FieldLayout("_c", 1024, 4, 4))
        self.assertEqual(192, compute_packed_size(record))


class MergeRecordsTest(unittest.TestCase):
    def test_template_keeps_the_largest_gap(self) -> None:
        packed = _make_record(16, 8, FieldLayout("_a", 0, 8, 8), FieldLayout("_b", 64, 8, 8))
        loose = _make_record(24, 8, FieldLayout("_a", 0, 4, 4), FieldLayout("_p", 64, 8, 8), FieldLayout("_b", 128, 4, 4))
        other = _make_record(8, 8, FieldLayout("_p", 0, 8, 8), line=9)
        merged = merge_records([ParseResult("a.cpp", "", (packed, other)), ParseResult("b.cpp", "", (loose, other))])
        self.assertEqual([loose, other], merged)


class ListParseArgumentsTest(unittest.TestCase):
    def test_code_generation_flags_and_input_are_dropped(self) -> None:
        command = r'C:\LLVM\clang-cl.exe  /nologo -TP -DSW_NAME=\"Release\" -IC:\Source /imsvc "C:\some sdk\include" /O2 -std:c++17 /FIC:\pch.h /FoX.obj -c -- C:\Source\A.cpp'
        self.assertEqual([r"C:\LLVM\clang-cl.exe", '-DSW_NAME="Release"', r"-IC:\Source", "/imsvc", r"C:\some sdk\include", "-std:c++17", r"/FIC:\pch.h"], list_parse_arguments(command))


class ParseUnitTest(unittest.TestCase):
    """받은 LLVM 키트의 libclang 으로 작은 TU 를 읽는다 — 구조체 선언(ctypes)이 그 판과 맞는지까지 본다."""

    def _parse(self, text: str) -> ParseResult:
        library_path = find_lib_clang_dll_path(str(get_main_working_tree(get_project_root()) / load_search_paths()[KEY_LLVM_TOOLS_SUBDIR]))
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as temporary:
            folder = Path(temporary).resolve()
            file = (folder / "Unit.cpp").as_posix()
            result, = parse_unit(ParseJob(library_path, ("clang++", "-std=c++17", "--", file), file, text, folder.as_posix().lower() + "/"))
        return result

    def test_nested_and_local_records_are_measured_at_their_definition(self) -> None:
        result = self._parse("struct Inner;\n"
                             "struct Inner { int _a; void* _p; int _b; };\n"
                             "template <typename T> struct Box { char _c; T _value; char _d; };\n"
                             "struct Outer { virtual ~Outer(); Box<double> _box; };\n"
                             "union Either { int _a; double _b; };\n"
                             "struct Lines { int _a; alignas( 64 ) int _b; };\n"
                             "void run() { struct Local { char _a; int _n; char _b; }; }\n")
        self.assertEqual("", result.error)
        map_record = {record.name: record for record in result.records}
        self.assertEqual({"Inner", "Box<double>", "Outer", "Lines", "Local"}, {name.split("::")[-1] for name in map_record})
        self.assertEqual((2, 24, 16), (map_record["Inner"].line, map_record["Inner"].size, compute_packed_size(map_record["Inner"])))
        self.assertEqual((24, 16), (map_record["Box<double>"].size, compute_packed_size(map_record["Box<double>"])))
        self.assertEqual((8, 32), (map_record["Outer"].start, compute_packed_size(map_record["Outer"])))
        self.assertEqual(map_record["Lines"].size, compute_packed_size(map_record["Lines"]))

    def test_empty_member_over_the_base_keeps_the_base(self) -> None:
        """빈 멤버가 기반 자리(0)에 겹쳐 놓이면 첫 칸은 여전히 기반 뒤다 — 기반 크기를 줄어드는 몫으로 세지 않는다."""
        result = self._parse("#if defined( _MSC_VER )\n#define OVERLAP [[msvc::no_unique_address]]\n#else\n#define OVERLAP [[no_unique_address]]\n#endif\n"
                             "struct Base { void* _p; void* _q; };\n"
                             "struct Empty {};\n"
                             "struct Derived : Base { void* _a; OVERLAP Empty _empty; int _n; };\n")
        self.assertEqual("", result.error)
        record = next(record for record in result.records if record.name.endswith("Derived"))
        self.assertEqual((16, 32, 32), (record.start, record.size, compute_packed_size(record)))

    def test_unit_with_errors_reports_no_layout(self) -> None:
        result = self._parse("struct A { Missing _a; int _b; };\n")
        self.assertIn("Missing", result.error)
        self.assertEqual((), result.records)


class KeptTableTest(unittest.TestCase):
    def test_every_kept_type_has_a_reason(self) -> None:
        table = ExceptionTable(KEPT_TABLE_PATH, require_table(get_project_root() / KEPT_TABLE_PATH), (KEPT_SECTION,))
        self.assertEqual([], table.list_problems(whole_repo=False))


if __name__ == "__main__":
    unittest.main()
