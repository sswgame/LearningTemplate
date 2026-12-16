"""
shared_file_update 의 회귀 검사: 원자 교체가 원본 파일의 권한을 지키고, 툴체인 캐시 갱신(`update_toolchain_config`)이 갱신 잠금 안에서 읽고 쓴다.

실행: python -X utf8 Scripts/common/tests/test_shared_file_update.py. 파일은 임시 폴더에 만든다. 권한 비트 검사는 POSIX 에서만 돈다(Windows 는 읽기 전용 비트뿐이다).
"""

from __future__ import annotations

import json
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import shared_file_update, toolchain_config  # noqa: E402
from common.host_platform import is_windows_host  # noqa: E402
from common.project_constants import DIR_CONFIG_ENV, FILE_TOOLCHAIN_CONFIG  # noqa: E402


class SharedFileUpdateTest(unittest.TestCase):
    @unittest.skipIf(is_windows_host(), "Windows 의 권한은 읽기 전용 비트뿐이다")
    def test_replace_keeps_the_original_mode(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "hook.sh"
            path.write_text("old\n", encoding="utf-8")
            path.chmod(0o755)
            shared_file_update.replace_text_atomically(path, "new\n")
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o755)
            fresh = Path(folder) / "fresh.json"
            shared_file_update.replace_text_atomically(fresh, "{}\n")
            self.assertEqual(stat.S_IMODE(fresh.stat().st_mode), shared_file_update.NEW_FILE_MODE)

    def test_replace_writes_the_requested_line_ending(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.txt"
            shared_file_update.replace_text_atomically(path, "a\nb\n")
            self.assertEqual(path.read_bytes(), b"a\nb\n")
            shared_file_update.replace_text_atomically(path, "a\nb\n", newline="\r\n")
            self.assertEqual(path.read_bytes(), b"a\r\nb\r\n")

    def test_toolchain_config_update_waits_for_the_update_lock(self) -> None:
        """다른 프로세스가 갱신 잠금을 쥔 동안에는 쓰지 않는다 — 잠금 없이 읽고 쓰면 나란히 도는 setup 이 서로의 키를 지운다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            config_file = root / DIR_CONFIG_ENV / FILE_TOOLCHAIN_CONFIG
            config_file.parent.mkdir(parents=True)
            config_file.write_text(json.dumps({"kept": 1}), encoding="utf-8")
            with mock.patch.object(toolchain_config, "get_project_root", return_value=root), \
                    mock.patch.object(shared_file_update, "LOCK_TIMEOUT_SECONDS", 0.2):
                with shared_file_update.lock_shared_file(config_file):
                    with self.assertRaises(TimeoutError):
                        toolchain_config.update_toolchain_config("added", "x")
                self.assertEqual(json.loads(config_file.read_text(encoding="utf-8")), {"kept": 1})
                toolchain_config.update_toolchain_config("added", 2)
            self.assertEqual(json.loads(config_file.read_text(encoding="utf-8")), {"kept": 1, "added": 2})


if __name__ == "__main__":
    unittest.main()
