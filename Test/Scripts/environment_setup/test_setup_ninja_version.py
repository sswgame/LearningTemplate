"""
is_current_ninja 회귀 검사: 고정 판보다 옛 ninja(PATH · Tools · 툴체인 캐시에 남은 것)를 설치로 보지 않는다.

실행: python -X utf8 Test/Scripts/environment_setup/test_setup_ninja_version.py. ninja 를 띄우지 않는다(`--version` 결과는 가짜다).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.run_process import ProcessResult  # noqa: E402
from environment_setup import toolchain_detect  # noqa: E402


class CurrentNinjaTest(unittest.TestCase):
    def is_current(self, result: ProcessResult) -> bool:
        with mock.patch.object(toolchain_detect, "load_search_paths", return_value={"ninja_version": "1.13.2"}), \
                mock.patch.object(toolchain_detect, "run_process", return_value=result):
            return toolchain_detect.is_current_ninja("ninja")

    def test_only_the_pinned_version_or_newer_is_current(self) -> None:
        for output, expected in (("1.13.2\n", True), ("1.14.0\n", True), ("1.13.1\n", False), ("1.9.0\n", False), ("", False)):
            self.assertEqual(self.is_current(ProcessResult(return_code=0, stdout=output)), expected, output)

    def test_missing_executable_is_not_current(self) -> None:
        self.assertFalse(self.is_current(ProcessResult(return_code=-1, launched=False)))


if __name__ == "__main__":
    unittest.main()
