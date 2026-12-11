"""
count-format-overflow 회귀 검사 — 글로 찾은 호출과 clang-cl 진단을 줄로 짝지어 앎 · 모름 · 보지 못함으로 가르고, 모름 자리만 자르는 이름으로 바뀐다.

실행: python -X utf8 Scripts/refactor/tests/test_count_format_overflow.py. 파일을 쓰지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.count_format_overflow import KNOWN, OTHER, UNKNOWN, UNSEEN, classify, find_call_sites, parse_diagnostics, rewrite_line  # noqa: E402

SOURCE = """    label.assignFormat( "%# (%#)", name,\r
                        count );\r
    // text.assignFormat( "%#", commented );\r
    pOut->_text.appendFormat( " %#", tail );\r
    builder.appendFormat( "%#", value );\r
    number.assignFormat( "%#", 7 );\r
"""
ROOT = Path("D:/Tree")
OUTPUT = """D:\\Tree\\Source\\A.cpp(1,11): error: no matching member function for call to 'assignFormat'
D:\\Tree\\Source\\Core\\String\\fixed_string.h(300,29): note: candidate template ignored: requirement 'kIsKnownLengthFormat<const char (&)[8], sw::basic_string<char> &, unsigned int &>' was not satisfied [with Args = <const char (&)[8], sw::basic_string<char> &, unsigned int &>]
D:\\Tree\\Source\\A.cpp(4,18): error: no member named 'appendFormat' in 'sw::basic_fixed_string<char, 64>'
D:\\Tree\\Source\\Macro.h(9,5): error: no matching member function for call to 'assignFormat'
D:\\Tree\\Source\\A.cpp(30,1): error: use of undeclared identifier 'oops'
"""


class FormatOverflowTest(unittest.TestCase):
    def test_sites_skip_comments_and_keep_the_call_text(self) -> None:
        list_site = find_call_sites("Source/A.cpp", SOURCE)
        self.assertEqual([(site.line, site.method) for site in list_site], [(1, "assignFormat"), (4, "appendFormat"), (5, "appendFormat"), (6, "assignFormat")])
        self.assertEqual(list_site[0].text, 'label.assignFormat( "%# (%#)", name, count )')

    def test_compiler_errors_mark_unknown_and_the_rest_by_method(self) -> None:
        map_found, list_other = parse_diagnostics(OUTPUT, ROOT)
        self.assertEqual(map_found[("source/a.cpp", 1)], ("assignFormat", "const char (&)[8], sw::basic_string<char> &, unsigned int &"))
        self.assertEqual(map_found[("source/a.cpp", 4)], ("appendFormat", ""))
        self.assertEqual(len(list_other), 1)   # 분류와 상관없는 오류는 따로 센다
        list_site = find_call_sites("Source/A.cpp", SOURCE) + find_call_sites("Source/Linux/B.cpp", "x.assignFormat( \"%#\", y );\n")
        list_unmatched = classify(list_site, map_found, {"source/a.cpp"})
        self.assertEqual([site.kind for site in list_site], [UNKNOWN, UNKNOWN, OTHER, KNOWN, UNSEEN])
        self.assertEqual(list_unmatched, ["source/macro.h:9 assignFormat"])   # 매크로 펼침처럼 글 자리가 없는 진단

    def test_rewrite_touches_only_the_member_call(self) -> None:
        self.assertEqual(rewrite_line('    failure.assignFormat( "assignFormat %#", x );\r', "assignFormat"), '    failure.assignFormatTruncated( "assignFormat %#", x );\r')
        self.assertEqual(rewrite_line("    p->_line.appendFormat( \" %#\", tail );", "appendFormat"), "    p->_line.appendFormatTruncated( \" %#\", tail );")


if __name__ == "__main__":
    unittest.main()
