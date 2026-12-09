"""
에셋 참조 칸 추출 공통 사례(`Test/Unit/Engine/Asset/Reference/AssetReferenceCases.json`) — 파이썬 `extract_references` 가 C++ `AssetReferenceFields::extract` 와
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
from assets.asset_reference_scan import AssetSet, extract_references, find_unmatched_patterns, is_referrer, load_config  # noqa: E402

CASES_PATH = Path("Test/Unit/Engine/Asset/Reference/AssetReferenceCases.json")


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

    def test_config_patterns_matching_no_asset_are_reported(self) -> None:
        """음성 대조: 옛 자리를 가리키는 설정의 뺄 패턴이 걸린다(C++ `AssetReferenceFieldsTest.SharedPatternCasesMatchThePythonTool` 과 같은 사례)."""
        root = get_project_root()
        config = load_config(root)
        document = json.loads((root / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listPatternCase"])
        for case in document["_listPatternCase"]:
            with self.subTest(path=case["_path"]):
                actual = find_unmatched_patterns(case["_path"], case["_text"], AssetSet(case["_listAsset"]), config)
                self.assertEqual(actual, [(miss["_keyPath"], miss["_pattern"]) for miss in case["_listMiss"]])
        # 설정 파일도 경로 칸을 훑는다 — 산출물 자리를 옮긴 뒤 스플래시 텍스처 경로가 옛 자리를 가리켰다(8bc0cd635e)
        self.assertTrue(is_referrer("Config/Engine/EngineConfig.json", config))
        self.assertTrue(is_referrer("Config/Game/Playground.json", config))
        self.assertFalse(is_referrer("Config/Dev/AssetReferenceFields.json", config))


if __name__ == "__main__":
    unittest.main()
