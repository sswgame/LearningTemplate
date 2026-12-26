"""
`namespace sw` 블록 합치기(`common/namespace_blocks.py`) 회귀 검사 — 주석 · 전처리 줄을 지키고, 뜻이 바뀌는 틈은 그대로 둔다.

실행: python -X utf8 Scripts/source_edit/tests/test_merge_namespaces.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.namespace_blocks import find_gap_list, merge_text  # noqa: E402

FIRST = "namespace sw\n{\n    class A;\n} // namespace sw\n"
SECOND = "namespace sw\n{\n    class B;\n} // namespace sw\n"


class MergeNamespacesTest(unittest.TestCase):
    def test_adjacent_block_merge(self) -> None:
        self.assertEqual(("namespace sw\n{\n    class A;\n\n    class B;\n\n    class A;\n} // namespace sw\n", 2),
                         merge_text(f"{FIRST}\n{SECOND}\n{FIRST}"))

    def test_comment_and_directive_move_inside(self) -> None:
        gap = "\n// ----\n// 둘째 절 { namespace sw }\n// ----\n#define SW_X 1 \\\n    + 1\n#if defined( SW_X )\n#endif\n"
        merged, count = merge_text(f"#include \"A.h\"\n\n{FIRST}{gap}{SECOND}")
        self.assertEqual(1, count)
        self.assertEqual("#include \"A.h\"\n\nnamespace sw\n{\n    class A;\n\n    // ----\n    // 둘째 절 { namespace sw }\n    // ----\n"
                         "#define SW_X 1 \\\n    + 1\n#if defined( SW_X )\n#endif\n    class B;\n} // namespace sw\n", merged)

    def test_comment_on_the_closing_line_is_kept(self) -> None:
        merged, _ = merge_text(FIRST.replace("} // namespace sw", "} // A 는 여기까지") + SECOND)
        self.assertIn("    // A 는 여기까지\n", merged)

    def test_nested_name_merge_only_itself(self) -> None:
        editor = FIRST.replace("namespace sw", "namespace sw::editor")
        self.assertEqual(1, merge_text(editor + editor)[1])
        self.assertEqual(0, merge_text(FIRST + editor)[1])

    def test_meaning_change_gap_stay(self) -> None:
        cases = {
            "include": '#include "Foo.h"\n',
            "include(.gen.inl)": '#include "Foo.cpp.gen.inl"\n',
            "#if 경계": "#if defined( SW_X )\n",
            "다른 네임스페이스": "namespace other\n{\n}\n",
            "extern": 'extern "C" void f();\n',
            "템플릿 · 특수화": "template <>\nstruct std::hash<sw::A>\n{\n};\n",
            "전역 SW_ 매크로": "SW_REGISTER( sw::A );\n",
            "그 밖의 전역 선언": "struct ImVec2;\n",
        }
        for reason, between in cases.items():
            text = FIRST + between + SECOND + ("#endif\n" if reason == "#if 경계" else "")
            self.assertEqual([reason], [gap.reason for gap in find_gap_list(text)], reason)
            self.assertEqual((text, 0), merge_text(text))

    def test_else_between_blocks_stays(self) -> None:
        text = f"#if defined( SW_X )\n{FIRST}#else\n{SECOND}#endif\n"
        self.assertEqual((text, 0), merge_text(text))

    def test_brace_mismatch_across_branch_is_skipped(self) -> None:
        text = "namespace sw\n{\n#if A\n    void f() {\n#else\n    void g() {\n#endif\n    }\n}\n"
        self.assertIsNone(find_gap_list(text))


if __name__ == "__main__":
    unittest.main()
