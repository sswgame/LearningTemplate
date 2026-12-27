"""
줄 훑기 생성기(`Scripts/generators/source_scan.py`)의 카탈로그 루트 표 검사 — `Source/` 의 `kXMLRootName` 선언만 이름 순으로 모으고, 이름을 읽지 못한 선언은 멈춘다.

실행: python -X utf8 Scripts/generators/tests/test_source_scan.py (CTest `Scripts.SourceScan`). 나무는 임시 폴더의 것이다.
줄 판정 표와 CMake 쪽 읽기는 `environment_setup/tests/test_cmake_build_rules.py` 가 본다.
"""

from __future__ import annotations

import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from generators import source_scan  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402

DECLARATION = '        static constexpr const utf8* kXMLRootName = "{name}"; ///< 루트 요소(`XMLCatalog`)\n'
FILES = {
    # 정렬 맞춤으로 벌어진 칸, 주석 속 예시(`*` 로 시작하는 줄), 한 파일의 선언 둘
    "Source/Kit/GammaCatalog.h": " *         static constexpr const utf8* kXMLRootName = \"DocExample\";\n" + DECLARATION.format(name="GammaCatalog")
                                 + '        static constexpr const utf8*   kXMLRootName         = "Alpha";\n',
    "Source/Kit/Beta.cpp": DECLARATION.format(name="BetaCatalog"),
    "Source/Kit/Plain.h": "const utf8* pRootName = kXMLRootName;\n",
    "Test/Unit/TestCatalog.cpp": DECLARATION.format(name="TestCatalog"),
}


def _write_tree(root: Path, files: dict[str, str]) -> list[str]:
    """임시 나무에 @p files 를 쓰고 선언 줄이 있는 파일(줄 판정)을 돌려준다."""
    for name, text in files.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text, encoding="utf-8")
    return source_scan.scan(root, {})[2][source_scan.XML_CATALOG_ROOT_RULE]


class XMLCatalogRootTableTest(unittest.TestCase):
    def test_source_declarations_are_collected_in_name_order(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            list_match = _write_tree(root, FILES)
            self.assertEqual(list_match, ["Source/Kit/Beta.cpp", "Source/Kit/GammaCatalog.h", "Test/Unit/TestCatalog.cpp"])
            list_root = source_scan.collect_xml_catalog_roots(root, list_match)
            self.assertEqual(list_root, ["Alpha", "BetaCatalog", "GammaCatalog"])   # 테스트의 카탈로그와 주석 속 예시는 팩에 없다
            text = source_scan.make_xml_catalog_root_header_text(list_root)
            self.assertEqual(re.findall(r'^        (?:"(\w+)",|(nullptr))$', text, re.M), [("Alpha", ""), ("BetaCatalog", ""), ("GammaCatalog", ""), ("", "nullptr")])
            self.assertIn("inline constexpr const utf8* kArrXMLCatalogRoot[] = {", text)
            self.assertIn("nullptr\n    };", source_scan.make_xml_catalog_root_header_text([]))   # 빈 표도 배열이 선다

    def test_unread_declaration_name_stops_configure(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            list_match = _write_tree(root, {"Source/Kit/Odd.h": DECLARATION.format(name="Fine") + "    static constexpr const utf8* kXMLRootName = kOtherName;\n"})
            with self.assertRaisesRegex(GeneratorError, "Odd.h.*kXMLRootName"):
                source_scan.collect_xml_catalog_roots(root, list_match)


if __name__ == "__main__":
    unittest.main()
