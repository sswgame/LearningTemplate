"""
MCP 설정 두 키 맞춤 회귀 검사 — 임시 파일만 쓴다(실제 ~/.claude.json 은 건드리지 않는다).

실행: python -X utf8 Scripts/setup/tests/test_mcp_config_sync.py
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from setup.mcp_config_sync import sync_mcp_config  # noqa: E402


class McpConfigSyncTest(unittest.TestCase):
    def test_both_drive_case_keys_get_the_same_servers(self) -> None:
        data = {"projects": {
            "D:/p": {"mcpServers": {"codegraph": {"a": 1}}, "other": 1},
            "d:/p": {"mcpServers": {"serena": {"b": 2}}},
            "E:/q": {"mcpServers": {"x": {}}},
        }}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / ".claude.json"
            path.write_text(json.dumps(data), encoding="utf-8")
            self.assertEqual(sync_mcp_config(path), 2)
            out = json.loads(path.read_text(encoding="utf-8"))["projects"]
            self.assertEqual(out["D:/p"]["mcpServers"], out["d:/p"]["mcpServers"])
            self.assertEqual(set(out["d:/p"]["mcpServers"]), {"codegraph", "serena"})
            self.assertEqual(out["D:/p"]["other"], 1)
            self.assertEqual(out["E:/q"]["mcpServers"], {"x": {}})
            self.assertEqual(sync_mcp_config(path), 0)


if __name__ == "__main__":
    unittest.main()
