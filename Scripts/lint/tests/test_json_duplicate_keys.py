"""
json-duplicate-keys 회귀 검사 — 엔진 JSON 읽기가 거절하는 중복 키(`Config/Editor/EditorToolDefaults.json`)를 린트가 잡는가.

실행: python -X utf8 Scripts/lint/tests/test_json_duplicate_keys.py. 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError, require_config  # noqa: E402
from lint.rules.json_duplicate_keys.json_duplicate_keys import JsonDuplicateKeysRule, find_duplicate_key  # noqa: E402


class JsonDuplicateKeysTest(unittest.TestCase):
    def test_duplicate_key_is_found_at_any_depth(self) -> None:
        self.assertIn("'a'", find_duplicate_key('{"a": 1, "a": 2}'))
        self.assertIn("'x'", find_duplicate_key('{"a": [{"x": 1, "x": 2}]}'))

    def test_same_key_in_different_objects_is_fine(self) -> None:
        self.assertIsNone(find_duplicate_key('{"a": {"x": 1}, "b": {"x": 2}, "c": [{"x": 3}, {"x": 4}]}'))

    def test_syntax_error_is_not_this_rules_problem(self) -> None:
        self.assertIsNone(find_duplicate_key('{"a": 1,'))

    def test_python_config_reader_rejects_too(self) -> None:
        """파이썬 설정 읽기와 린트가 같은 판정(`reject_duplicate_keys`)을 쓴다."""
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "probe.json"
            path.write_text('{"a": 1, "a": 2}', encoding="utf-8")
            with self.assertRaises(ConfigError):
                require_config(path)

    def test_rule_selects_tracked_json_roots(self) -> None:
        rule = JsonDuplicateKeysRule(Path("."))
        self.assertTrue(rule.selects("Config/Editor/EditorToolDefaults.json"))
        self.assertTrue(rule.selects("Source/Dev/Features/Economy/Server/DevFeature_Server_Economy.module.json"))
        self.assertTrue(rule.selects("Content/common/resource/data/a.json"))
        self.assertTrue(rule.selects("Scripts/lint/rules/docs_shape/DocsShape.json"))
        self.assertFalse(rule.selects("Scripts/x.json"))
        self.assertFalse(rule.selects("Config/a.toml"))


if __name__ == "__main__":
    unittest.main()
