"""
setup_render_doc 회귀 검사 — 이미 깔린 판은 다시 받지 않고, 다른 판이나 renderdoc.dll 없는 폴더는 지우지 않고 멈추며, 압축 안에 필수 파일이 빠지면 Tools 에 옮기지 않는다.

실행: python -X utf8 Test/Scripts/environment_setup/test_setup_render_doc.py. 내려받기 · 압축 풀기는 가짜로 바꾸고 임시 폴더에만 쓴다.
"""

from __future__ import annotations

import contextlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from environment_setup import toolchain_detect  # noqa: E402

ARCHIVE = "RenderDoc_1.47_64.zip"
SEARCH = {"renderdoc_version": "1.47", "renderdoc_download_urls": {}, "renderdoc_sha256": {}}


class SetupRenderDocTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self._root = Path(folder.name)
        self._tools = self._root / "Tools" / "RenderDoc"
        self._tools.parent.mkdir()
        key = toolchain_detect.platform_key()
        search = {**SEARCH, "renderdoc_download_urls": {key: f"https://example.invalid/{ARCHIVE}"}, "renderdoc_sha256": {key: "0"}}
        self._download = mock.MagicMock(return_value=self._root / ARCHIVE)
        for name, value in (("is_windows_host", lambda: True), ("load_search_paths", lambda: search),
                            ("resolve_tools_subdir", lambda key, search: self._tools), ("tools_cache_dir", lambda: self._root),
                            ("ensure_cached_download", self._download)):
            patcher = mock.patch.object(toolchain_detect, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def _extract_with(self, list_file: list[str]) -> contextlib.AbstractContextManager[object]:
        def extract(_archive: Path, staging: Path) -> None:
            unpacked = staging / Path(ARCHIVE).stem
            unpacked.mkdir(parents=True)
            for name in list_file:
                (unpacked / name).write_bytes(b"")
        return mock.patch.object(toolchain_detect, "extract_archive_safe", extract)

    def test_install_then_reuse(self) -> None:
        with self._extract_with(["renderdoc.dll", "renderdoccmd.exe"]):
            self.assertEqual(toolchain_detect.setup_render_doc(), self._tools)
        self.assertTrue((self._tools / "renderdoc.dll").is_file())
        self.assertFalse(self._tools.with_name("_RenderDoc_staging").exists())
        self.assertEqual(toolchain_detect.setup_render_doc(), self._tools)
        self.assertEqual(self._download.call_count, 1)

    def test_install_of_another_version_is_kept_and_refused(self) -> None:
        self._tools.mkdir()
        (self._tools / "renderdoc.dll").write_bytes(b"old")
        with self.assertRaises(RuntimeError):
            toolchain_detect.setup_render_doc()
        self.assertTrue((self._tools / "renderdoc.dll").is_file())
        self._download.assert_not_called()

    def test_folder_without_the_dll_is_kept_and_refused(self) -> None:
        self._tools.mkdir()
        (self._tools / "note.txt").write_text("x", encoding="utf-8")
        with self.assertRaises(RuntimeError):
            toolchain_detect.setup_render_doc()
        self.assertTrue((self._tools / "note.txt").is_file())
        self._download.assert_not_called()

    def test_archive_missing_a_required_file_is_not_moved(self) -> None:
        with self._extract_with(["renderdoc.dll"]), self.assertRaises(RuntimeError):
            toolchain_detect.setup_render_doc()
        self.assertFalse(self._tools.exists())

    def test_skip_on_other_platform(self) -> None:
        with mock.patch.object(toolchain_detect, "is_windows_host", lambda: False):
            self.assertIsNone(toolchain_detect.setup_render_doc())
        self._download.assert_not_called()


if __name__ == "__main__":
    unittest.main()
