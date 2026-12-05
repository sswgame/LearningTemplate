"""
catalog-read-result 회귀 검사 — 표 결과만 돌려주는 loadRoot 는 정의 · 헤더 선언까지 바뀌고, 다른 반환이 섞인 몸통은 손 목록으로 간다.

실행: python -X utf8 Scripts/refactor/tests/test_catalog_read_result.py. 파일을 쓰지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.catalog_read_result import plan_conversion  # noqa: E402

HEADER = """    class SW_KIT_API GhostCatalog : public XMLCatalog<GhostCatalog>
    {
    private:
        struct Room
        {
            int32 _size{ 0 };
        };
        static constexpr const utf8* kXMLRootName = "GhostCatalog";
        uint32                       loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
    };
"""
SOURCE = """    uint32 GhostCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );
        return result._loadedCount;
    }
"""
CHAINED = """    uint32 CropCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )\r
    {\r
        return XMLCatalogReadResult::readInTableOrder( *this, root, context, kArrElement )._loadedCount;\r
    }\r
"""
EARLY_FAILURE = """    uint32 CityCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInTableOrder( *this, root, context, kArrElement );
        if ( _rulesCount == 0 )
            return 0;
        return result._loadedCount;
    }
"""
MANUAL = """    uint32 MonsterCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        const uint32 loadedCount = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement )._loadedCount;
        return loadedCount;
    }
"""


class CatalogReadResultTest(unittest.TestCase):
    def test_table_result_moves_definition_and_declaration(self) -> None:
        plan = plan_conversion({Path("Ghost.h"): HEADER, Path("Ghost.cpp"): SOURCE})
        self.assertEqual(plan.converted, 1)
        self.assertEqual(plan.list_manual, [])
        self.assertIn("    CatalogReadResult GhostCatalog::loadRoot(", plan.map_text[Path("Ghost.cpp")])
        self.assertIn("const CatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder(", plan.map_text[Path("Ghost.cpp")])
        self.assertIn("        return result;\n", plan.map_text[Path("Ghost.cpp")])
        self.assertIn("        CatalogReadResult            loadRoot( const XMLCatalogRoot&", plan.map_text[Path("Ghost.h")])   # 정렬을 지킨다

    def test_chained_return_keeps_line_endings(self) -> None:
        plan = plan_conversion({Path("Crop.cpp"): CHAINED})
        self.assertEqual(plan.converted, 1)
        self.assertIn("readInTableOrder( *this, root, context, kArrElement );\r\n", plan.map_text[Path("Crop.cpp")])
        self.assertEqual(plan.list_manual, [(Path("CropCatalog"), "헤더 선언 `uint32 loadRoot( const XMLCatalogRoot&` 를 찾지 못했다")])

    def test_early_zero_becomes_failed(self) -> None:
        plan = plan_conversion({Path("City.cpp"): EARLY_FAILURE})
        self.assertEqual(plan.converted, 1)
        self.assertIn("            return CatalogReadResult::makeFailed();\n        return result;\n", plan.map_text[Path("City.cpp")])

    def test_count_kept_aside_is_left_for_hand(self) -> None:
        plan = plan_conversion({Path("Monster.cpp"): MANUAL})
        self.assertEqual(plan.converted, 0)
        self.assertEqual(plan.map_text, {})
        self.assertEqual(plan.list_manual, [(Path("Monster.cpp"), "MonsterCatalog::loadRoot — `_loadedCount` 를 다른 데 쓴다")])


if __name__ == "__main__":
    unittest.main()
