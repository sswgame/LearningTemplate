"""
스크립트가 읽는 칸 이름 표(`ScriptReadKeys.json`) 검사 — 저장소 표가 읽히고, 틀린 모양은 오류이며, 생성 헤더가 키마다 상수 · 멤버마다 이름 검사를 내며, 표의 `source` .cpp 가 그 헤더를 include 한다.

실행: python -X utf8 Test/Scripts/generators/test_script_read_keys_header.py. 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.key_tables import SCRIPT_KEYS_PATH, MemberHeader, ScriptMember, StateLayoutKey, read_script_read_keys  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.script_read_keys_header import get_member_header_name, make_keys_header_text, make_members_header_text  # noqa: E402


class ScriptReadKeysTest(unittest.TestCase):
    def _read(self, keys: object, members: object) -> tuple[dict[str, list[str]], dict[str, MemberHeader]]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / SCRIPT_KEYS_PATH
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps({"_comment": "테스트 표", "_keys": keys, "_members": members}), encoding="utf-8")
            return read_script_read_keys(Path(folder))

    def test_repository_table_loads(self) -> None:
        self.assertEqual("states", StateLayoutKey.states)
        self.assertEqual("_p95FrameMicro", ScriptMember.FrameProfileReport._p95FrameMicro)

    def test_bad_tables_are_errors(self) -> None:
        keys = {"Key": ["a", "_b"]}
        members = {"A.h": {"source": "A.cpp", "types": {"A": ["_a"]}}}
        self._read(keys, members)
        for bad_keys in ({"Key": []}, {"Key": ["a", "a"]}, {"Key": ["A"]}, {"Key": ["__a"]}):
            with self.assertRaises(ConfigError, msg=repr(bad_keys)):
                self._read(bad_keys, members)
        for bad_members in ({"A.h": {"source": "A.cpp", "types": {"A": ["a"]}}}, {"A.h": {"source": "A.cpp", "types": {}}}, {"A.h": {"types": {"A": ["_a"]}}},
                            {**members, "Folder/A.h": {"source": "B.cpp", "types": {"B": ["_b"]}}}, {**members, "B.h": {"source": "B.cpp", "types": {"A": ["_b"]}}}):
            with self.assertRaises(ConfigError, msg=repr(bad_members)):
                self._read(keys, bad_members)

    def test_headers(self) -> None:
        map_key, map_header = self._read({"StateLayoutKey": ["states"], "DevConfigSection": ["_derivedData"]}, {"Folder/A.h": {"source": "A.cpp", "types": {"Report": ["_a", "_b"]}}})
        text = make_keys_header_text(map_key)
        self.assertIn('inline constexpr const char* kStates = "states";', text)
        self.assertIn('inline constexpr const char* kDerivedData = "_derivedData";', text)
        text = make_members_header_text("Folder/A.h", map_header["Folder/A.h"])
        self.assertIn('#include "Folder/A.h"', text)
        self.assertIn("template struct sw::ScriptReadMember::ACheck<&sw::Report::_a>;", text)
        self.assertIn("template struct sw::ScriptReadMember::ACheck<&sw::Report::_b>;", text)
        self.assertIn('inline constexpr const char* kReport[] = { "_a", "_b" };', text)

    def test_every_member_header_is_included_by_its_source(self) -> None:
        """include 하는 .cpp 가 없으면 멤버 이름이 바뀌어도 컴파일이 멈추지 않는다."""
        for header, row in read_script_read_keys()[1].items():
            text = (get_project_root() / "Source" / row.source).read_text(encoding="utf-8")
            self.assertIn(f'#include "sw/config/ScriptReadMembers/{get_member_header_name(header)}"', text, header)


if __name__ == "__main__":
    unittest.main()
