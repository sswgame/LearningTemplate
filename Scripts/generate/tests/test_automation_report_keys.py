"""
자동화 보고 키 표 검사 — 저장소 표가 읽히고, 겹친 키 · camelCase 가 아닌 키 · 빈 표는 오류이며, 생성 헤더가 키마다 상수 하나를 낸다.

실행: python -X utf8 Scripts/generate/tests/test_automation_report_keys.py. 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.automation_report_keys import REPORT_KEYS_PATH, ReportKey, read_report_keys  # noqa: E402
from common.config_file import ConfigError  # noqa: E402
from generate.automation_report_keys import make_header_text  # noqa: E402


class AutomationReportKeysTest(unittest.TestCase):
    def _read(self, list_key: object) -> list[str]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / REPORT_KEYS_PATH
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps({"_comment": "테스트 표", "_keys": list_key}), encoding="utf-8")
            return read_report_keys(Path(folder))

    def test_repository_table_loads(self) -> None:
        self.assertEqual(ReportKey.startedAtUnixMs, "startedAtUnixMs")
        self.assertIn("goldenSamples", read_report_keys())

    def test_bad_tables_are_errors(self) -> None:
        for list_key in ([], ["name", "name"], ["Name"], ["exit_code"], [3]):
            with self.assertRaises(ConfigError, msg=repr(list_key)):
                self._read(list_key)

    def test_header_has_one_constant_per_key(self) -> None:
        text = make_header_text(self._read(["name", "startedAtUnixMs"]))
        self.assertIn('inline constexpr const char* kName = "name";', text)
        self.assertIn('inline constexpr const char* kStartedAtUnixMs = "startedAtUnixMs";', text)


if __name__ == "__main__":
    unittest.main()
