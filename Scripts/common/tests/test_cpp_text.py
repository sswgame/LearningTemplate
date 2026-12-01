"""
C++ · HLSL 글 도우미(`common/cpp_text`) 회귀 검사. 주석 · 문자열 · 원시 문자열 · 문자 상수 · 전처리 줄을 같은 길이의 공백으로 바꾸고, 중괄호 짝을 찾는다.

실행: python -X utf8 Scripts/common/tests/test_cpp_text.py (CTest `Scripts.CppText`). 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.cpp_text import get_line_of, match_brace, strip_code  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
