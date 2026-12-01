"""
에셋 참조 칸 추출 공통 사례(`Source/Engine/Asset/Reference/Tests/AssetReferenceCases.json`) — 파이썬 `extract_references` 가 C++ `AssetReferenceFields::extract` 와
같은 사례 파일에서 같은 참조(칸 · 줄 · 자리 · 길이 · 경로)를 내는지 본다(C++ 쪽은 `AssetReferenceFieldsTest.SharedCasesMatchThePythonTool`).

실행: python -X utf8 Scripts/assets/tests/test_asset_reference_cases.py (CTest `Scripts.AssetReferenceCases`).
"""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.paths import get_project_root  # noqa: E402
from assets.asset_reference_scan import extract_references, load_config  # noqa: E402

CASES_PATH = Path("Source/Engine/Asset/Reference/Tests/AssetReferenceCases.json")


class AssetReferenceCasesTest(unittest.TestCase):
    def test_every_case_gives_the_expected_references(self) -> None:
        root = get_project_root()
        config = load_config(root)
        document = json.loads((root / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(syntax=case["_syntax"]):
                actual = [(ref.line, ref.field, ref.start, ref.end - ref.start, ref.path) for ref in extract_references(case["_path"], case["_text"], config)]
                expected = [(ref["_line"], ref["_field"], ref["_offset"], ref["_length"], ref["_path"]) for ref in case["_listReference"]]
                self.assertEqual(actual, expected)


if __name__ == "__main__":
    unittest.main()
