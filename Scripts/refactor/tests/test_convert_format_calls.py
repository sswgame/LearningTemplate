"""
convert-format-calls 회귀 검사 — 용량 짝이 맞는 fixed_string 호출만 assignFormat · appendFormat 으로 바뀌고, 맨 버퍼 · 식 안 호출 · 같은 버퍼를 읽는 호출은 손 목록으로 간다.

실행: python -X utf8 Scripts/refactor/tests/test_convert_format_calls.py. 파일을 쓰지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.convert_format_calls import plan_conversion  # noqa: E402

SOURCE = """        formatstring( label.data(), label.capacity(), "%# (%#)", name, count );\r
        formatstring( pOut->_text.data(), pOut->_text.capacity() + 1, "x%#",\r
                      value );\r
        formatstring( line.data() + line.size(), line.capacity() - line.size(), " %#", tail );\r
    sw::formatstring( name.data(), name.capacity(), "a%#", id );\r
"""
MANUAL = """        formatstring( arrBuffer, sizeof( arrBuffer ), "%#", value );
        formatstring( text.data(), text.capacity(), "%# more", text.c_str() );
        formatstring( text.data() + length, text.capacity() - length, "%#", value );
        if ( bReady ) formatstring( text.data(), text.capacity(), "%#", value );
"""


class FormatIntoTest(unittest.TestCase):
    def test_paired_capacity_becomes_member(self) -> None:
        plan = plan_conversion({Path("Label.cpp"): SOURCE})
        self.assertEqual(plan.converted, 4)
        self.assertEqual(plan.list_manual, [])
        text = plan.map_text[Path("Label.cpp")]
        self.assertIn('    name.assignFormat( "a%#", id );\r\n', text)   # 이름공간을 붙인 호출도 바꾼다
        self.assertIn('        label.assignFormat( "%# (%#)", name, count );\r\n', text)
        self.assertIn('        pOut->_text.assignFormat( "x%#",\r\n                      value );\r\n', text)   # 서식 인자 줄 바꿈을 지킨다
        self.assertIn('        line.appendFormat( " %#", tail );\r\n', text)

    def test_unpaired_or_self_reading_calls_are_left_for_hand(self) -> None:
        plan = plan_conversion({Path("Manual.cpp"): MANUAL})
        self.assertEqual(plan.converted, 0)
        self.assertEqual(plan.map_text, {})
        self.assertEqual([reason for _, _, reason in plan.list_manual], ["맨 버퍼", "서식 인자가 같은 버퍼를 읽는다", "이어 쓰는 자리가 size() 가 아니다", "식 안에 든 호출"])


if __name__ == "__main__":
    unittest.main()
