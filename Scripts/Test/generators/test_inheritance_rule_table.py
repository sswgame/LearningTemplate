"""
Scripts/Test/generators/test_inheritance_rule_table.py

`generators/inheritance_rule_table.py`(상속 합치기 규칙 표 생성기) 테스트. 이 표와 리플렉션에서 만든 규칙이 실제 형식에서 같은지는 C++ `AssetComposerTest.DeclaredRulesMatchReflection` 이 본다.

실행: python -X utf8 Scripts/Test/generators/test_inheritance_rule_table.py (CTest `Scripts.InheritanceRuleTable`).
"""

from __future__ import annotations

import argparse
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.script_command import ScriptContext  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402
from generators.inheritance_rule_table import InheritanceRuleTableCommand, collect_rules, is_table_source, make_header_text  # noqa: E402

HEADER = """
REFLECT()
struct Named
{
    REFLECT_BODY();
    PROPERTY( InheritKey )
    string _name;
};

REFLECT()
struct Part
{
    REFLECT_BODY();
    PROPERTY()
    float32 _size;
};

REFLECT()
struct Link
{
    REFLECT_BODY();
    PROPERTY( InheritKey )
    string _pin;
    PROPERTY()
    vector<string> _listTag;
};

REFLECT()
struct Node : public Named
{
    REFLECT_BODY();
    PROPERTY()
    vector<Link> _listLink;
};

REFLECT()
struct Graph
{
    REFLECT_BODY();

    REFLECT()
    struct Nested
    {
        REFLECT_BODY();
        PROPERTY()
        Part _inner;
    };

    PROPERTY()
    vector<Node> _listNode;
    PROPERTY()
    Part _part;
    PROPERTY( InheritKey )
    vector<string> _listPermutation;
    PROPERTY()
    vector<Part> _listPart;
    PROPERTY()
    optional<Node> _spare;
    PROPERTY()
    map<string, Node> _mapNode;
    PROPERTY()
    vector<vector<Node>> _listGroup;
    PROPERTY()
    Node _arrNode[2];
};

REFLECT( DevReflect )
struct Panel
{
    REFLECT_BODY( DevReflect );
    PROPERTY( InheritKey )
    string _name;
};
"""


class CollectRulesTest(unittest.TestCase):
    def test_rows_follow_the_reflection_merge_rule(self) -> None:
        """구조체 칸 · 열쇠 있는 시퀀스 · 글 목록만 합친다. 열쇠 없는 목록 · 사전 · 겹친 컨테이너 · 개발 전용 형식은 들지 않고, 안에 선언한 형식의 칸은 바깥 것이 아니다."""
        self.assertEqual(collect_rules({"Source/A.h": HEADER}), [
            ("Graph", "_listNode", "_name", "Node"),
            ("Graph", "_part", "", "Part"),
            ("Graph", "_listPermutation", "#text", ""),
            ("Graph", "_spare", "_name", "Node"),
            ("Graph", "_arrNode", "_name", "Node"),
            ("Link", "", "", ""),
            ("Named", "", "", ""),
            ("Nested", "_inner", "", "Part"),
            ("Node", "_listLink", "_pin", "Link"),
            ("Part", "", "", ""),
        ])

    def test_type_written_as_one_text_is_not_merged_inside(self) -> None:
        """글 처리기를 스스로 등록하는 형식은 칸이 있어도 합치지 않는다."""
        secret = """
REFLECT()
class Secret
{
    REFLECT_BODY();
    static void registerSerializeHandler( SerializeContext& context );
    PROPERTY()
    string _text;
};

REFLECT()
struct Login
{
    REFLECT_BODY();
    PROPERTY()
    Secret _password;
};
"""
        self.assertEqual(collect_rules({"Source/A.h": secret}), [("Login", "", "", "")])

    def test_same_name_with_another_rule_is_refused(self) -> None:
        other = "REFLECT()\nstruct Part\n{\n    REFLECT_BODY();\n    PROPERTY()\n    Named _owner;\n};\n"
        with self.assertRaises(GeneratorError):
            collect_rules({"Source/A.h": HEADER, "Source/B.h": other})
        collect_rules({"Source/A.h": HEADER, "Source/B.h": other.replace("Named _owner;", "int32 _count;")})   # 규칙이 같으면 받는다

    def test_header_has_one_line_per_row(self) -> None:
        text = make_header_text(collect_rules({"Source/A.h": HEADER}))
        self.assertIn('        { "Graph", "_listNode", "_name", "Node" },\n', text)
        self.assertIn("inline constexpr uint64 kInheritanceRuleDigest = 0x", text)
        with self.assertRaises(GeneratorError):
            make_header_text([])   # 빈 표로 대신하지 않는다


class InheritanceRuleTableCommandTest(unittest.TestCase):
    def test_tests_and_third_party_are_not_read(self) -> None:
        for path in ("Test/Unit/A.cpp", "Source/ThirdParty/A.h", "Source/A.md"):
            self.assertFalse(is_table_source(path), path)
        for path in ("Source/Engine/A.h", "Source/Editor/A.cpp", "Source/Dev/A.h"):
            self.assertTrue(is_table_source(path), path)

    def test_unrelated_edits_are_skipped(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Source").mkdir()
            (root / "Source/A.h").write_text(HEADER, encoding="utf-8")
            (root / "Source/B.cpp").write_text("int add( int a ) { return a; }\n", encoding="utf-8")
            (root / "sources.list").write_text("Source/A.h\nSource/B.cpp\n", encoding="utf-8")
            args = argparse.Namespace(sources=root / "sources.list", output=root / "InheritanceRuleTable.gen.h", cache=root / "cache.json")

            def run() -> str:
                InheritanceRuleTableCommand().run(ScriptContext(root), args)
                return args.output.read_text(encoding="utf-8")

            first = run()
            args.output.write_text(first + "// 표를 다시 쓰면 사라지는 줄\n", encoding="utf-8")
            (root / "Source/B.cpp").write_text("int add( int a ) { return a + 1; }\n", encoding="utf-8")
            (root / "Source/A.h").write_text(HEADER + "// 주석\n", encoding="utf-8")
            self.assertNotEqual(run(), first, "리플렉션과 무관한 .cpp · 주석만 고치면 표를 다시 만들지 않는다")
            (root / "Source/A.h").write_text(HEADER.replace("PROPERTY( InheritKey )\n    string _pin;", "PROPERTY()\n    string _pin;"), encoding="utf-8")
            self.assertNotIn('"_listLink"', run())


if __name__ == "__main__":
    unittest.main()
