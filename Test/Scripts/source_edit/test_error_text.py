"""
Error 펼침 고치기(`error_text.py`) 회귀 검사 — 서식 글의 두 자리와 사이 글을 `%#` 하나로, 두 인자를 받는 식 하나로 바꾼다.

실행: python -X utf8 Test/Scripts/source_edit/test_error_text.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from source_edit.error_text import rewrite_text  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
