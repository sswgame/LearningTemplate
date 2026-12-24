"""
스크립트가 읽는 칸 이름 표(`ScriptReadKeys.json`) 검사 — 저장소 표가 읽히고, 틀린 모양은 오류이며, 생성 헤더가 키마다 상수 · 멤버마다 static_assert 를 낸다.

실행: python -X utf8 Scripts/generators/tests/test_script_read_keys_header.py. 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.script_read_keys import SCRIPT_KEYS_PATH, FrameProfileReportKey, MemberRow, StateLayoutKey, read_script_read_keys  # noqa: E402
from generators.script_read_keys_header import make_keys_header_text, make_members_header_text  # noqa: E402


class ScriptReadKeysTest(unittest.TestCase):
    def _read(self, keys: object, members: object) -> tuple[dict[str, list[str]], dict[str, MemberRow]]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / SCRIPT_KEYS_PATH
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps({"_comment": "테스트 표", "_keys": keys, "_members": members}), encoding="utf-8")
            return read_script_read_keys(Path(folder))

    def test_repository_table_loads(self) -> None:
        self.assertEqual("states", StateLayoutKey.states)
        self.assertEqual("_p95FrameMicro", FrameProfileReportKey._p95FrameMicro)

    def test_bad_tables_are_errors(self) -> None:
        row = {"header": "A.h", "fields": ["_a"]}
        for keys, members in (({"Key": []}, {"A": row}), ({"Key": ["a", "a"]}, {"A": row}), ({"Key": ["_a"]}, {"A": row}),
                              ({"Key": ["a"]}, {"A": {"header": "A.h", "fields": ["a"]}}), ({"Key": ["a"]}, {"A": {"fields": ["_a"]}})):
            with self.assertRaises(ConfigError, msg=repr((keys, members))):
                self._read(keys, members)

    def test_headers(self) -> None:
        map_key, map_member = self._read({"StateLayoutKey": ["states"]}, {"Report": {"header": "A.h", "fields": ["_a", "_b"]}})
        self.assertIn('inline constexpr const char* kStates = "states";', make_keys_header_text(map_key))
        text = make_members_header_text(map_member)
        self.assertIn('#include "A.h"', text)
        self.assertEqual(2, text.count("static_assert( std::is_member_object_pointer_v<decltype( &sw::Report::_"))
        self.assertIn('inline constexpr const char* kReport[] = { "_a", "_b" };', text)


if __name__ == "__main__":
    unittest.main()
