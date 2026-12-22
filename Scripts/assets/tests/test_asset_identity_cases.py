"""
에셋 정체성 공통 사례(`Test/Unit/Engine/Data/Asset/AssetIdentityCases.json`) — 파이썬 판정(`asset_guid.evaluate_identities`)이 C++ `AssetDatabase::build` 와 같은 사례 파일에서
같은 결함 · GUID 표를 내는지 본다(C++ 쪽은 `AssetDatabaseTest.SharedCasesMatchThePythonTool`). 규칙은 프로젝트 정책 `Config/Dev/AssetIdentity.json` 이다.

실행: python -X utf8 Scripts/assets/tests/test_asset_identity_cases.py (CTest `Scripts.AssetIdentityCases`).
"""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_paths import get_project_root  # noqa: E402
from assets.asset_guid import evaluate_identities, load_rules, make_redirect_table_id  # noqa: E402

CASES_PATH = Path("Test/Unit/Engine/Data/Asset/AssetIdentityCases.json")


class AssetIdentityCasesTest(unittest.TestCase):
    def test_every_case_gives_the_expected_issues_and_identities(self) -> None:
        root = get_project_root()
        rules = load_rules(root)
        document = json.loads((root / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(case=case["_name"]):
                map_text = {entry["_assetID"]: entry["_text"] for entry in case["_listFile"]}
                list_issue, map_guid = evaluate_identities(map_text, rules)
                actual = sorted((issue.kind, issue.asset_id, issue.other) for issue in list_issue)
                expected = sorted((entry["_kind"], entry["_assetID"], entry["_otherAssetID"]) for entry in case["_listIssue"])
                self.assertEqual(actual, expected)
                self.assertEqual({guid: path.lower() for guid, path in map_guid.items()}, {guid: path.lower() for guid, path in case["_mapGUID"].items()})

    def test_redirect_table_id(self) -> None:
        document = json.loads((get_project_root() / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listRedirectTableCase"])
        for case in document["_listRedirectTableCase"]:
            self.assertEqual(make_redirect_table_id(case["_assetID"], load_rules(get_project_root()).list_pack_domain), case["_tableID"], case["_assetID"])


if __name__ == "__main__":
    unittest.main()
