"""
Tools/vcpkg 를 고정하는 커밋은 `vcpkg.json` 의 `builtin-baseline` 하나다 — 그 값을 그대로 돌려주고, 없거나 커밋 sha 가 아니면 멈춘다. 실행 파일의 판은 그 트리가 요구하는 태그와 견준다.

실행: python -X utf8 Test/Scripts/environment_setup/test_vcpkg_commit.py. 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.run_process import ProcessResult  # noqa: E402
from environment_setup import vcpkg  # noqa: E402
from environment_setup.vcpkg import is_vcpkg_executable_current, resolve_vcpkg_commit  # noqa: E402


class VcpkgCommitTest(unittest.TestCase):
    def _resolve(self, manifest: dict) -> str:
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "vcpkg.json").write_text(json.dumps(manifest), encoding="utf-8")
            return resolve_vcpkg_commit(Path(folder))

    def test_baseline_is_the_commit(self) -> None:
        self.assertEqual("a" * 40, self._resolve({"builtin-baseline": "A" * 40}))

    def test_missing_or_bad_baseline_stops(self) -> None:
        for manifest in ({}, {"builtin-baseline": ""}, {"builtin-baseline": "2024.01.01"}):
            with self.assertRaises(RuntimeError, msg=repr(manifest)):
                self._resolve(manifest)

    def test_executable_must_match_the_tree(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "scripts").mkdir()
            (root / "scripts/vcpkg-tool-metadata.txt").write_text("VCPKG_TOOL_RELEASE_TAG=2026-11-30\nVCPKG_MACOS_SHA=0\n", encoding="utf-8")
            self.assertFalse(is_vcpkg_executable_current(root))   # 실행 파일이 없다
            (root / vcpkg.vcpkg_file_name()).write_bytes(b"")
            for version, is_current in (("2026-11-30-43a535d1", True), ("2026-09-26-51bf87ca", False)):
                result = ProcessResult(return_code=0, stdout=f"vcpkg package management program version {version}\n", stderr="")
                with mock.patch.object(vcpkg, "run_process", return_value=result):
                    self.assertEqual(is_current, is_vcpkg_executable_current(root), version)


if __name__ == "__main__":
    unittest.main()
