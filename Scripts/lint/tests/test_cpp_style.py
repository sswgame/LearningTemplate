"""
cpp-style 규칙 17(PROPERTY 칸의 상수 기본값은 선언 자리) 회귀 검사. 생성자 초기화 목록이 PROPERTY 칸에 상수를 넣으면 걸리고, 인자 값 · 비트필드 · 선언 기본값과 다른 값은 안 걸린다.

실행: python -X utf8 Scripts/lint/tests/test_cpp_style.py (CTest `Scripts.CppStyle`). 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from lint.cpp_code import strip_code  # noqa: E402
from lint.rules.cpp_style import (collect_classes, extract_header_property_defaults, find_bit_field_run_problems, find_declaration_order_problems,  # noqa: E402
                                  find_property_ctor_problems, inspect_property_ctor_constants)

HEADER = """REFLECT( Category = "Test" )
class Turret
{
public:
    Turret( float32 speed );
    Turret();

private:
    PROPERTY() float32 _speed;
    PROPERTY() int32 _count{ 2 };
    PROPERTY() int32 _index;
    PROPERTY() uint8 _bOn : 1;
    float32 _plain;
};
"""


def problem_lines(source: str, header: str = HEADER) -> list[int]:
    """`.cpp` 는 짝 헤더의 색인 사실로, 헤더는 그 파일만으로 판정한 줄."""
    is_header = source is header
    list_local, list_pending = inspect_property_ctor_constants("Source/Engine/Turret.h" if is_header else "Source/Engine/Turret.cpp", strip_code(source))
    classes = extract_header_property_defaults("Source/Engine/Turret.h", header)
    list_constant = [(line, *key.split("|", 2)) for line, key, _, _ in list_pending]
    return sorted([line for line, _ in list_local] + [line for line, _ in find_property_ctor_problems(list_constant, classes)])


class PropertyCtorDefaultTest(unittest.TestCase):
    def test_constant_in_init_list_is_flagged(self) -> None:
        source = "Turret::Turret()\n    : _speed{ 3.5f }\n    , _index( constant::invalid_index::kInt32 )\n{\n}\n"
        self.assertEqual(problem_lines(source), [2, 3])

    def test_repeating_declaration_default_is_flagged(self) -> None:
        self.assertEqual(problem_lines("Turret::Turret() : _count{ 2 } {}\n"), [1])

    def test_inline_header_ctor_is_flagged(self) -> None:
        header = HEADER.replace("    Turret();\n", "    Turret() : _speed{ 1.0f } {}\n")
        self.assertEqual(problem_lines(header, header), [6])

    def test_allowed_shapes_pass(self) -> None:
        source = ("Turret::Turret( float32 speed )\n    : _speed{ speed * 2.0f }\n    , _count{ 5 }\n    , _bOn{ SW_TRUE }\n    , _plain{ 1.0f }\n{\n}\n"
                  "Turret::Turret() : _index{ makeIndex() } {}\nvoid aim() { const int32 a = b ? Turret( 1.0f ) : Turret(); }\n")
        self.assertEqual(problem_lines(source), [])


REFLECTED = """REFLECT( Category = "Test", Tooltip = "a (b)" )
struct SW_API Sample
{
    REFLECT_BODY();

    Sample();

    PROPERTY( Tooltip = "x = 1" )
    int32 _value;

private:
    void step();
    PROPERTY( Name = "_position" )
    float3& getPositionRef();
    float32 _hidden;
    uint8 _bA : 1;
    PROPERTY( Tooltip = "k = 2" )
    int32 _between;
    uint8 _bB : 1;

    REFLECT()
    struct Inner
    {
        Inner();
        int32 _x;
    };
};
"""


class ReflectedClassTest(unittest.TestCase):
    """머리에 `REFLECT( … )` 가 붙은 클래스 · 중첩 구조체도 클래스로 읽어 선언 순서 · 비트필드 판정을 받는다."""

    def problems(self, path: str = "Source/Engine/Sample.h") -> list[int]:
        code = strip_code(REFLECTED)
        lines = REFLECTED.split("\n")
        found = []
        for info in collect_classes(code):
            self.assertTrue(info.is_reflected, info.name)
            found += find_declaration_order_problems(info) + find_bit_field_run_problems(info, lines, path)
        return sorted(line for line, _ in found)

    def test_reflected_classes_are_parsed(self) -> None:
        self.assertEqual(sorted(info.name for info in collect_classes(strip_code(REFLECTED))), ["Inner", "Sample"])

    def test_order_and_bit_run_are_checked(self) -> None:
        # 9: public 칸이 생성자 뒤 · 11: private 구역에 함수(PROPERTY 접근자는 칸)와 칸이 섞임 · 19: `_between` 이 비트필드 묶음을 끊음 · 25: 중첩 public 칸이 생성자 뒤
        self.assertEqual(self.problems(), [9, 11, 19, 25])

    def test_test_samples_may_break_bit_runs(self) -> None:
        self.assertEqual(self.problems("Source/Engine/Tests/Sample.h"), [9, 11, 25])


if __name__ == "__main__":
    unittest.main()
