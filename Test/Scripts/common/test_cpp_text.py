"""
C++ · HLSL 글 읽기(`common/cpp_text.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_cpp_text.py (CTest `Scripts.CppText`). 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.cpp_text import (DEV_COMMAND, DEV_HUD, DEV_STEP, DEV_WATCH, find_dev_registrations, find_function_spans, find_reflected_dev_entries,  # noqa: E402
                             get_line_of, match_brace, strip_code)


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
                'SW_DEV_SCENE_COMMAND( c, "a.scene", "a.scene <x>", "tip", &run );\n'
                'SW_AUTOMATION_STEP( s, "Tap", nullptr, AutomationStepSchema::of<Params>( &validate ), AutomationStepDesc{}.withPrepare( &prepare ), Simulation );\n'
                'SW_DEBUG_HUD_CATEGORY( h, "physics", "Physics", 50, kNone, &write, &draw, "Physics" );\ntail')
        list_registration = find_dev_registrations(text)
        self.assertEqual([(registration.kind, registration.name) for registration in list_registration],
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
        text = ('PROPERTY( Transient, Tooltip = "count (of things)", Watch = "A.Field" )\nuint32 _count;\n'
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


if __name__ == "__main__":
    unittest.main()
