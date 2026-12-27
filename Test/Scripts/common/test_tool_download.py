"""
도구 내려받기(`common/tool_download.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_tool_download.py (CTest `Scripts.ToolDownload`). 임시 폴더에 압축본을 만들고 네트워크는 루프백만 쓴다.
"""

from __future__ import annotations

import hashlib
import io
import os
import socket
import sys
import tarfile
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import tool_download  # noqa: E402
from common.project_constants import KEY_NUMPY_WHEEL_SHA256, MINIMUM_PYTHON_VERSION  # noqa: E402
from common.tool_download import (archive_member_target, download_url, ensure_cached_download, extract_archive_safe, find_pinned_wheel,  # noqa: E402
                                  load_search_paths, require_sha256)


# 도구 내려받기(`common/tool_download.py`) 회귀 검사 — 압축 항목이 풀 폴더 밖을 가리키면 풀지 않고 멈추고, 받은 파일의 SHA-256 이 고정 값과 다르면 지우고 멈춘다.
def _can_symlink(folder: Path) -> bool:
    try:
        os.symlink("target", folder / "probe")
    except (OSError, NotImplementedError):
        return False
    (folder / "probe").unlink()
    return True


def _write_tar(path: Path, list_member: list[tuple[str, bytes | None, str | None]]) -> None:
    """(이름, 내용, 링크 대상) — 링크 대상이 있으면 심볼릭 링크, 내용이 None 이면 폴더."""
    with tarfile.open(path, "w:gz") as archive:
        for name, data, link in list_member:
            info = tarfile.TarInfo(name)
            if link is not None:
                info.type, info.linkname = tarfile.SYMTYPE, link
                archive.addfile(info)
            elif data is None:
                info.type, info.mode = tarfile.DIRTYPE, 0o755
                archive.addfile(info)
            else:
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))


class ArchiveTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory(prefix="swtooldownload-")
        self.folder = Path(self._folder.name)
        self.dest = self.folder / "out"
        self.dest.mkdir()

    def tearDown(self) -> None:
        self._folder.cleanup()

    def test_member_names_cannot_leave_the_folder(self) -> None:
        root = self.dest.resolve()
        self.assertEqual(archive_member_target("bin/clang", root), root / "bin" / "clang")
        for name in ("../x", "a/../../x", "/etc/passwd", "\\Windows\\x", "C:/x", "a\\..\\..\\x"):
            with self.assertRaises(RuntimeError, msg=name):
                archive_member_target(name, root)

    def test_zip_with_one_bad_member_writes_nothing(self) -> None:
        archive = self.folder / "a.zip"
        with zipfile.ZipFile(archive, "w") as handle:
            handle.writestr("ok.txt", "ok")
            handle.writestr("../evil.txt", "evil")
        with self.assertRaises(RuntimeError):
            extract_archive_safe(archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])
        self.assertFalse((self.folder / "evil.txt").exists())

    def test_tar_stops_on_traversal_absolute_and_outward_links(self) -> None:
        list_case = ([("../evil", b"x", None)], [("/abs", b"x", None)], [("link", None, "/etc")], [("a/link", None, "../../outside")],
                     [("a", None, "."), ("b", None, "a/..")],   # 글자로는 안쪽이지만 `a` 를 지나면 뿌리의 부모다
                     [("a", None, "."), ("a/x", b"x", None)])
        for list_member in list_case:
            archive = self.folder / "bad.tar.gz"
            _write_tar(archive, [("ok.txt", b"ok", None), *list_member])
            with self.assertRaises(RuntimeError, msg=repr(list_member)):
                extract_archive_safe(archive, self.dest)
            self.assertEqual(list(self.dest.iterdir()), [], "위험 항목이 있으면 앞의 안전한 항목도 풀지 않는다")

    def test_tar_writes_selected_files_and_inside_links(self) -> None:
        archive = self.folder / "good.tar.gz"
        list_member: list[tuple[str, bytes | None, str | None]] = [("kit", None, None), ("kit/bin", None, None), ("kit/bin/clang", b"clang", None), ("kit/doc.txt", b"doc", None)]
        has_link = _can_symlink(self.folder)
        if has_link:
            list_member.append(("kit/bin/clang++", None, "clang"))
        _write_tar(archive, list_member)
        count = extract_archive_safe(archive, self.dest, lambda name: not name.endswith(".txt"))
        self.assertEqual(count, len(list_member) - 1)
        self.assertEqual((self.dest / "kit" / "bin" / "clang").read_bytes(), b"clang")
        self.assertFalse((self.dest / "kit" / "doc.txt").exists())
        if has_link:
            self.assertEqual((self.dest / "kit" / "bin" / "clang++").read_bytes(), b"clang")

    def test_tar_link_through_earlier_link_is_caught(self) -> None:
        archive = self.folder / "chain.tar.gz"
        # `a/b` → `..` 는 안쪽(뿌리)이지만, 그 뒤 `a/b/l` → `../x` 는 실제로 뿌리 밖이다. 이름만 보면 `a/x` 라 안쪽으로 보인다.
        _write_tar(archive, [("a", None, None), ("a/b", None, ".."), ("a/b/l", None, "../x")])
        with self.assertRaises(RuntimeError):
            extract_archive_safe(archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])


class PinnedHashTest(unittest.TestCase):
    def test_download_is_checked_against_the_pin(self) -> None:
        with tempfile.TemporaryDirectory(prefix="swtooldownload-") as folder:
            dest = Path(folder) / "tool.zip"
            good = hashlib.sha256(b"good").hexdigest()

            def fake_download(url: str, dest_path: Path, *, label: str) -> None:
                dest_path.write_bytes(b"tampered")
            with mock.patch.object(tool_download, "download_url", fake_download):
                with self.assertRaises(RuntimeError):
                    ensure_cached_download("https://example.invalid/tool.zip", dest, good)
                self.assertFalse(dest.exists(), "다른 해시의 파일은 지운다")

            dest.write_bytes(b"good")
            with mock.patch.object(tool_download, "download_url", side_effect=AssertionError("캐시가 맞으면 받지 않는다")):
                self.assertEqual(ensure_cached_download("https://example.invalid/tool.zip", dest, good.upper()), dest)

    def test_download_stops_on_a_silent_or_short_response(self) -> None:
        with socket.create_server(("127.0.0.1", 0)) as server, tempfile.TemporaryDirectory(prefix="swtooldownload-") as folder:
            url = f"http://127.0.0.1:{server.getsockname()[1]}/tool.zip"
            dest = Path(folder) / "tool.zip"
            # 연결은 받지만 답하지 않는 서버
            with mock.patch.object(tool_download, "DOWNLOAD_STALL_TIMEOUT_SECONDS", 0.2), mock.patch.dict(os.environ, {"no_proxy": "*"}):
                with self.assertRaises(OSError):
                    download_url(url, dest)
            server.accept()[0].close()

            def answer_short() -> None:
                connection = server.accept()[0]
                connection.recv(4096)
                connection.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\nabc")
                connection.close()
            thread = threading.Thread(target=answer_short)
            thread.start()
            with mock.patch.dict(os.environ, {"no_proxy": "*"}), self.assertRaisesRegex(RuntimeError, "3 of 10"):
                download_url(url, dest)
            thread.join()

    def test_missing_or_malformed_pin_stops(self) -> None:
        for value in (None, "", "abc", "g" * 64):
            with self.assertRaises(RuntimeError, msg=repr(value)):
                require_sha256(value, "Test")


# 고정 휠 고르기 회귀 검사 — 지원하는 파이썬 판 · 플랫폼마다 numpy 휠이 정확히 하나 고정돼 있다.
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
