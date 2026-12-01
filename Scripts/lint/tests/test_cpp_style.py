"""
cpp-style 린트의 반복문 중괄호(규칙 17) · 범위 검사 차례(규칙 18) · if 초기식(규칙 19) 판정 — 걸리는 꼴과 걸리지 않는 꼴.

실행: python -X utf8 Scripts/lint/tests/test_cpp_style.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from lint.cpp_code import strip_code  # noqa: E402
from lint.rules.cpp_style import find_if_init_problems, find_loop_brace_problems, find_range_check_problems, find_statement_end  # noqa: E402


def lines_of(found: list[tuple[int, str]]) -> list[int]:
    return [line for line, _ in found]


class LoopBraceTest(unittest.TestCase):
    def test_loops_without_braces_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    for ( int32 i = 0; i < n; ++i )\n        sum += i;\n    while ( pop() )\n        ++count;\n"
                          "    for ( auto& item : list )\n        if ( item ) use( item );\n}\n")
        self.assertEqual(lines_of(find_loop_brace_problems(code)), [3, 5, 7])

    def test_loops_with_braces_and_do_while_pass(self) -> None:
        code = strip_code("void f()\n{\n    for ( int32 i = 0; i < n; ++i )\n    {\n        sum += i;\n    }\n    do\n    {\n        step();\n    } while ( more() );\n"
                          "    while ( pop() ) {}\n    // for ( x ) y;\n    log( \"while ( a ) b;\" );\n    SW_FOR_EACH( x );\n}\n")
        self.assertEqual(find_loop_brace_problems(code), [])

    def test_statement_end_takes_whole_if_else(self) -> None:
        code = "if ( a ) b(); else if ( c ) { d(); } else e( [] { return 1; } ); tail();"
        self.assertEqual(code[:find_statement_end(code, 0)], code[:-len(" tail();")])


class RangeCheckTest(unittest.TestCase):
    def test_reversed_range_checks_are_flagged(self) -> None:
        code = strip_code("bool f()\n{\n    if ( x >= 0 && x <= 9 ) {}\n    const bool b = p->_n > kMin && p->_n < kMax;\n"
                          "    return value >= static_cast<int32>( lo ) && value < hi;\n}\n")
        self.assertEqual(lines_of(find_range_check_problems(code)), [3, 4, 5])

    def test_reading_order_and_other_shapes_pass(self) -> None:
        code = strip_code("bool f()\n{\n    if ( 0 <= x && x <= 9 ) {}\n    if ( a + x >= 0 && x <= 9 ) {}\n    if ( x >= 0 && y <= 9 ) {}\n"
                          "    if ( x >= 0 && x << 2 ) {}\n    log( \"x >= 0 && x <= 9\" );\n    return x > 0 && xy < 9;\n}\n")
        self.assertEqual(find_range_check_problems(code), [])


class IfInitTest(unittest.TestCase):
    def test_if_init_statements_are_flagged(self) -> None:
        code = strip_code("void f()\n{\n    if ( auto it = map.find( k ); it != map.end() ) {}\n    else if ( const int32 n = count(); n > 0 ) {}\n}\n")
        self.assertEqual(lines_of(find_if_init_problems(code)), [3, 4])

    def test_plain_conditions_and_lambda_bodies_pass(self) -> None:
        code = strip_code("void f()\n{\n    if ( run( [] { step(); return 1; } ) ) {}\n    if ( a; ) {}\n    log( \"if ( a; b )\" );\n"
                          "    if ( c == L'\"' && d ) {}\n    for ( int32 i = 0; i < n; ++i ) {}\n}\n")
        self.assertEqual(lines_of(find_if_init_problems(code)), [4])


if __name__ == "__main__":
    unittest.main()
