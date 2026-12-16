"""
stage_report 의 회귀 검사: 단계 보고 자리의 파일이 UTF-8 이 아니거나(크래시한 자식이 남긴 조각) 깨진 JSON 이면 보고 없음(None)으로 읽고 트레이스백으로 죽지 않는다.

실행: python -X utf8 Scripts/common/tests/test_stage_report.py. 파일은 임시 폴더에 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.stage_report import read_json_object, read_stage_report  # noqa: E402


class StageReportTest(unittest.TestCase):
    def test_unreadable_report_reads_as_missing(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "report.json"
            for data in (b"\xff\xfe{\x00", b'{"name": ', b"[1, 2]"):
                with self.subTest(data=data):
                    path.write_bytes(data)
                    self.assertIsNone(read_json_object(path))
                    self.assertIsNone(read_stage_report(path))
            self.assertIsNone(read_json_object(Path(folder) / "none.json"))
            path.write_text('{"kind": "Other"}', encoding="utf-8")
            self.assertEqual(read_json_object(path), {"kind": "Other"})


if __name__ == "__main__":
    unittest.main()
