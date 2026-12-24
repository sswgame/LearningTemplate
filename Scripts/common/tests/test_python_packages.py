"""
고정 휠 고르기(`common/python_packages.py` · `common/pypi_wheel.py`) 회귀 검사 — 지원하는 파이썬 판 · 플랫폼마다 numpy 휠이 정확히 하나 고정돼 있다.

실행: python -X utf8 Scripts/common/tests/test_python_packages.py (CTest `Scripts.PythonPackages`). 네트워크는 쓰지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_constants import KEY_NUMPY_WHEEL_SHA256, MINIMUM_PYTHON_VERSION  # noqa: E402
from common.pypi_wheel import find_pinned_wheel  # noqa: E402
from common.toolchain_config import load_search_paths  # noqa: E402

LIST_PLATFORM = (["win_amd64"], ["win_arm64"], ["manylinux", "x86_64"], ["manylinux", "aarch64"])


class NumpyWheelTest(unittest.TestCase):
    def test_every_supported_interpreter_has_one_pinned_wheel(self) -> None:
        hash_by_name = load_search_paths()[KEY_NUMPY_WHEEL_SHA256]
        for minor in range(MINIMUM_PYTHON_VERSION[1], 16):
            for list_tag in LIST_PLATFORM:
                name = find_pinned_wheel(hash_by_name, ["numpy-", f"-cp3{minor}-cp3{minor}-", *list_tag])
                self.assertRegex(hash_by_name[name], r"^[0-9a-f]{64}$", name)

    def test_unpinned_interpreter_stops(self) -> None:
        hash_by_name = load_search_paths()[KEY_NUMPY_WHEEL_SHA256]
        for abi in ("cp310", "cp315t", "cp316"):
            with self.assertRaises(RuntimeError, msg=abi):
                find_pinned_wheel(hash_by_name, ["numpy-", f"-cp315-{abi}-", "win_amd64"])


if __name__ == "__main__":
    unittest.main()
