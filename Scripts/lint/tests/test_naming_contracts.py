"""
naming-contracts 회귀 검사: 함수 선언 읽기(반환 형식 · 인자 · const · 정적)와 기준선 판정(그대로면 통과, 늘면 이름을 짚고, 줄면 래칫).

실행: python -X utf8 Scripts/lint/tests/test_naming_contracts.py (CTest `Scripts.NamingContracts`). 임시 폴더에 빈 git 저장소를 짓는다(저장소 파일은 읽지 않는다).
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.cpp_text import strip_code  # noqa: E402
from common.fixture_files import run_fixture_git  # noqa: E402
from lint.class_members import collect_functions  # noqa: E402
from lint.lint_rule import SourceFile  # noqa: E402
from lint.lint_scope import LintScope  # noqa: E402
from lint.rules.naming_contracts.naming_contracts import NamingContractsRule  # noqa: E402

HEADER = """namespace sw
{
    struct SW_API Table : public Base
    {
        Table();
        /** @brief bool getComment( int32& outValue ); */
        template <typename T, typename = enable_if_t<( sizeof( T ) < 8 )>>
        [[nodiscard]] static expected<T> requireRow( const pair<int32, T>& key, int32 count = compute( 1, 2 ) );
        virtual const vector<int32>& getRows( int32 index ) const noexcept = 0;
        bool operator==( const Table& other ) const;
        SW_FORCE_INLINE bool findRow( int32 id, Row*& pOutRow ) { return other( id ); }
    };
    bool Table::findOther( int32 id, Row& outRow ) { return true; }
    void makeAll( vector<Row>& outListRow );
}
"""


class CollectFunctionsTest(unittest.TestCase):
    def test_reads_signatures(self) -> None:
        found = {function.name: function for function in collect_functions(strip_code(HEADER))}
        self.assertEqual(["findRow", "getRows", "makeAll", "requireRow"], sorted(found))   # 생성자 · 연산자 · 주석 · 바깥 정의는 없다
        self.assertEqual(("Table", True, "expected", ["const pair& key", "int32 count"]), found["requireRow"][1:5])
        self.assertEqual(("Table", False, "const vector&", ["int32 index"], "const noexcept = 0"), found["getRows"][1:6])
        self.assertEqual(("", "void", ["vector& outListRow"]), (found["makeAll"].owner, found["makeAll"].result, found["makeAll"].parameters))


class BaselineTest(unittest.TestCase):
    PATH = "Source/Core/Table.h"

    def find_problems(self, code: str, limits: dict[str, int]) -> list[str]:
        with tempfile.TemporaryDirectory() as folder:
            run_fixture_git(Path(folder), "init", "-q")   # 형식 표 겹침 검사가 저장소의 파일 목록을 읽는다
            rule = NamingContractsRule(Path(folder))
            table = Path(folder) / rule.get_table("Baseline")
            table.parent.mkdir(parents=True)
            table.write_text(json.dumps({"_comment": "테스트", "_files": {self.PATH: limits}}), encoding="utf-8")
            found = rule.inspect(SourceFile(self.PATH, code))
            return rule.evaluate(LintScope((self.PATH,), (), False), {self.PATH: found} if found else {})

    def test_ratchet(self) -> None:
        limits = {"try-out": 1, "failing-require": 1}
        self.assertEqual([], self.find_problems(HEADER, limits))
        grown = self.find_problems(HEADER.replace("Table();", "Table();\n        bool getRow( Row& outRow ) const;"), limits)
        self.assertEqual(2, len(grown))   # 늘어난 꼴의 선언을 모두 짚는다
        self.assertIn("Table::getRow (1 -> 2)", grown[0])
        lowered = self.find_problems(HEADER.replace("requireRow", "validateRow"), limits)
        self.assertEqual(1, len(lowered))
        self.assertIn("--ratchet", lowered[0])


if __name__ == "__main__":
    unittest.main()
