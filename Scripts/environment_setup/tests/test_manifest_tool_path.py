"""
find_manifest_tool_path 회귀 검사 — 키트의 llvm-mt 가 SDK 보다 앞서고, SDK 는 고른 판 → bin 의 높은 판, 판마다 x64 → x86 차례이며, 없으면 빈 문자열이다.

실행: python -X utf8 Scripts/environment_setup/tests/test_manifest_tool_path.py. 임시 폴더에 빈 파일만 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from environment_setup import toolchain_detect  # noqa: E402
from common.project_paths import normalize_path  # noqa: E402


class ManifestToolPathTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self._root = Path(folder.name)
        self._sdk = self._root / "Kits"
        self._llvm = self._root / "LLVM"
        patcher = mock.patch.object(toolchain_detect, "is_windows_host", lambda: True)
        patcher.start()
        self.addCleanup(patcher.stop)

    def _touch(self, path: Path) -> str:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"")
        return normalize_path(path)

    def _find(self, version: str = "10.0.2") -> str:
        return toolchain_detect.find_manifest_tool_path(str(self._llvm), str(self._sdk), version)

    def test_kit_llvm_mt_wins(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        expected = self._touch(self._llvm / "bin" / "llvm-mt.exe")
        self.assertEqual(self._find(), expected)

    def test_x64_before_x86(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.2" / "x86" / "mt.exe")
        expected = self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        self.assertEqual(self._find(), expected)

    def test_chosen_version_then_highest_installed(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.9" / "x64" / "mt.exe")
        self._touch(self._sdk / "bin" / "10.0.10" / "x86" / "mt.exe")
        chosen = self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        self.assertEqual(self._find(), chosen)
        self.assertEqual(self._find("10.0.5"), normalize_path(self._sdk / "bin" / "10.0.10" / "x86" / "mt.exe"))   # 10 > 9 (자연 순서)

    def test_empty_when_missing(self) -> None:
        self.assertEqual(self._find(), "")
        self.assertEqual(toolchain_detect.find_manifest_tool_path("", "", ""), "")

    def test_empty_on_other_host(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        with mock.patch.object(toolchain_detect, "is_windows_host", lambda: False):
            self.assertEqual(self._find(), "")


if __name__ == "__main__":
    unittest.main()
