"""
is_minimal_llvm_root 회귀 검사: 고정 판(`llvm_version`)보다 메이저가 낮은 LLVM 키트를 어느 호스트에서도 설치로 보지 않는다.

Linux 를 빼 두었을 때 Linux 클론이 옛 키트(20)로 남아, 고정 판(23)이 받는 속성 순서를 리플렉션 파서가 거절했다.
실행: python -X utf8 Scripts/environment_setup/tests/test_setup_llvm_version.py. LLVM 을 띄우지 않는다(키트는 빈 파일로 흉내 낸다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.project_constants import KEY_LLVM_VERSION  # noqa: E402
from environment_setup import llvm  # noqa: E402

KIT_FILES = {
    True: ("bin/clang-cl.exe", "bin/llvm-lib.exe", "bin/libclang.dll", "lib/libclang.lib", "include/clang-c/Index.h"),
    False: ("bin/clang", "bin/llvm-ar", "lib/libclang.so", "include/clang-c/Index.h"),
}


class PinnedLlvmMajorTest(unittest.TestCase):
    def is_minimal(self, windows: bool, major: int) -> bool:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for name in KIT_FILES[windows]:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes(b"")
            (root / "lib" / "clang" / str(major) / "include").mkdir(parents=True)
            with mock.patch.object(llvm, "load_search_paths", return_value={KEY_LLVM_VERSION: "23.1.7"}), \
                    mock.patch.object(llvm, "is_windows_host", return_value=windows), \
                    mock.patch.object(llvm, "host_machine", return_value="x86_64"), \
                    mock.patch.object(llvm, "shared_library_names", return_value=["libclang.dll" if windows else "libclang.so"]):
                return llvm.is_minimal_llvm_root(str(root))

    def test_every_host_requires_the_pinned_major(self) -> None:
        for windows in (True, False):
            for major, expected in ((20, False), (22, False), (23, True), (24, True)):
                with self.subTest(windows=windows, major=major):
                    self.assertEqual(self.is_minimal(windows, major), expected)


if __name__ == "__main__":
    unittest.main()
