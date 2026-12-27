"""
platform_sdk 의 JDK 설치 회귀 검사: 반쯤 풀린 JDK(`bin/java` 만 있고 `lib/modules` 가 없다)를 설치로 보지 않고, 받은 압축은 빈 임시 폴더에 다 푼 뒤 옮긴다.
웹 · 툴 탐색의 절대 경로 글롭(Windows 드라이브 경로)도 본다. 호스트 CPU 를 x64 로 가정하지 않는지도 본다(받는 표의 열쇠 · libclang 의 멀티아치 폴더).

실행: python -X utf8 Test/Scripts/environment_setup/test_platform_sdk.py. 받지 않는다(받기는 임시 폴더의 zip 을 돌려주는 가짜다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from environment_setup import llvm, platform_sdk  # noqa: E402
from environment_setup.tool_search import expand_search_root_globs  # noqa: E402

JDK_FOLDER = "jdk-21.0.5+11"


def _make_sdk() -> platform_sdk.PlatformSdk:
    """설정 파일을 읽지 않는 PlatformSdk(받기 키만 든다)."""
    sdk = object.__new__(platform_sdk.PlatformSdk)
    sdk._search = {"jdk_download_urls": "https://example.invalid/jdk.zip", "jdk_version": "21.0.5+11", "jdk_sha256": "0" * 64}
    sdk._host_key = "windows"
    return sdk


class PlatformSdkTest(unittest.TestCase):
    def install(self, folder: Path) -> Path:
        archive = folder / "jdk.zip"
        with zipfile.ZipFile(archive, "w") as file:
            file.writestr(f"{JDK_FOLDER}/bin/java.exe", "java")
            file.writestr(f"{JDK_FOLDER}/lib/modules", "modules")
        root = folder / "Tools" / "jdk"
        with mock.patch.object(platform_sdk, "resolve_tools_subdir", return_value=root), \
                mock.patch.object(platform_sdk, "tools_cache_dir", return_value=folder), \
                mock.patch.object(platform_sdk, "ensure_cached_download", return_value=archive):
            return _make_sdk().install_jdk()

    def test_fresh_install_moves_the_whole_jdk_in_one_rename(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            home = self.install(folder)
            self.assertEqual(home, folder / "Tools" / "jdk" / JDK_FOLDER)
            self.assertTrue((home / "lib" / "modules").is_file())
            self.assertFalse((folder / "Tools" / "_jdk_staging").exists())

    def test_half_extracted_jdk_stops_the_install(self) -> None:
        """끊긴 제자리 풀기가 남긴 `bin/java` 만 있는 폴더는 설치가 아니다. 사람이 둔 것일 수 있어 지우지 않고 멈춘다."""
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            java = folder / "Tools" / "jdk" / JDK_FOLDER / "bin" / "java.exe"
            java.parent.mkdir(parents=True)
            java.write_text("half", encoding="utf-8")
            with self.assertRaises(RuntimeError):
                self.install(folder)
            self.assertTrue(java.is_file())

    def test_absolute_glob_roots_expand_from_their_anchor(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name).resolve()
            for version in ("llvm-9", "llvm-21"):
                (folder / version).mkdir()
            self.assertEqual(expand_search_root_globs([str(folder / "llvm-*")]), [str(folder / "llvm-21"), str(folder / "llvm-9")])

    def test_host_without_a_download_stops(self) -> None:
        """받는 표에 이 호스트의 줄이 없으면 멈춘다 — ARM64 Linux 가 x64 판 JDK 를 받지 않는다(표는 Config/Environment/SearchPaths.defaults.json)."""
        search = {"jdk_download_urls": {"windows": "https://example.invalid/w.zip", "linux": "https://example.invalid/l.tar.gz"}, "jdk_version": "21.0.5+11"}
        with mock.patch.object(platform_sdk, "load_search_paths", return_value=search), mock.patch.object(platform_sdk, "download_key", return_value="linux-arm64"):
            sdk = platform_sdk.PlatformSdk()
        self.assertEqual(sdk.require("jdk_version"), "21.0.5+11")
        with self.assertRaises(KeyError) as raised:
            sdk.require("jdk_download_urls")
        self.assertIn("linux-arm64", str(raised.exception))

    def test_lib_clang_is_found_in_the_library_folder_of_this_cpu(self) -> None:
        """배포판 꾸러미의 libclang 은 `lib/<CPU>-linux-gnu` 에 있다. CPU 는 이 호스트의 것이라 ARM64 장비는 `aarch64-linux-gnu` 를 본다."""
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            library = root / "lib" / "aarch64-linux-gnu" / "libclang-19.so.1"
            library.parent.mkdir(parents=True)
            library.write_bytes(b"elf")
            with mock.patch.object(llvm.shutil, "which", return_value=None):   # 이 기계의 PATH 에 있는 libclang 을 집지 않게
                with mock.patch.object(llvm, "host_machine", return_value="aarch64"):
                    self.assertEqual(llvm.find_lib_clang_dll_path(str(root)), library.as_posix())
                with mock.patch.object(llvm, "host_machine", return_value="x86_64"):
                    self.assertEqual(llvm.find_lib_clang_dll_path(str(root)), "")


if __name__ == "__main__":
    unittest.main()
