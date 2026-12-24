"""
Tools/vcpkg 를 고정하는 커밋은 `vcpkg.json` 의 `builtin-baseline` 하나다 — 그 값을 그대로 돌려주고, 없거나 커밋 sha 가 아니면 멈춘다.

실행: python -X utf8 Scripts/environment_setup/tests/test_vcpkg_commit.py. 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from environment_setup.vcpkg import _resolve_vcpkg_commit  # noqa: E402


class VcpkgCommitTest(unittest.TestCase):
    def _resolve(self, manifest: dict) -> str:
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "vcpkg.json").write_text(json.dumps(manifest), encoding="utf-8")
            return _resolve_vcpkg_commit(Path(folder))

    def test_baseline_is_the_commit(self) -> None:
        self.assertEqual("a" * 40, self._resolve({"builtin-baseline": "A" * 40}))

    def test_missing_or_bad_baseline_stops(self) -> None:
        for manifest in ({}, {"builtin-baseline": ""}, {"builtin-baseline": "2024.01.01"}):
            with self.assertRaises(RuntimeError, msg=repr(manifest)):
                self._resolve(manifest)


if __name__ == "__main__":
    unittest.main()
