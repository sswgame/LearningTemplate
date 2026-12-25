"""
리눅스 서버 묶음(`server_image.py`) 회귀 검사 — systemd 유닛의 멈춤 시한 · 묶음 안의 파일 자리.

실행: python -X utf8 Scripts/packaging/tests/test_server_image.py (CTest `Scripts.ServerImage`). 임시 폴더에 묶는다.
"""

from __future__ import annotations

import os
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.script_read_keys import ScriptMember  # noqa: E402
from packaging.server_image import SERVER_EXECUTABLE, ServerImageError, make_unit_text, read_image_platform, read_stop_seconds, require_game_name, write_archive  # noqa: E402


class ServerImageTest(unittest.TestCase):
    def test_unit_and_archive(self) -> None:
        unit = make_unit_text("Arena", read_stop_seconds({ScriptMember.ServerConfig._drainWait: 60, ScriptMember.ServerConfig._shutdownGrace: 15}))
        assert "TimeoutStopSec=105" in unit, "시한 = 드레인 + 저장 + 여유"
        assert "ExecStart=/opt/swserver/Arena/Server -server-config=/etc/swserver/Arena.json" in unit
        assert "EnvironmentFile=/etc/swserver/Arena.env" in unit and "User=swserver" in unit
        assert "Environment=SW_USER_DATA_ROOT=/opt/swserver/Arena\n" in unit, "뿌리는 설치 폴더다"
        assert "ReadWritePaths=/opt/swserver/Arena/arena\n" in unit, "쓰기 폴더는 엔진이 붙이는 게임 폴더(소문자)다 — 데이터와 산출물 폴더가 그 안이다"
        with tempfile.TemporaryDirectory(prefix="swserverimage-") as folder:
            package_dir = Path(folder) / "package"
            package_dir.mkdir()
            (package_dir / SERVER_EXECUTABLE).write_bytes(b"")
            config_path = Path(folder) / "server.json"
            config_path.write_text("{}", encoding="utf-8")
            archive_path = Path(folder) / "out.tar.gz"
            write_archive(archive_path, package_dir, config_path, "Arena", unit)
            with tarfile.open(archive_path) as archive:
                names = set(archive.getnames())
                assert {"etc/systemd/system/swserver-Arena.service", "etc/sysusers.d/swserver.conf", "etc/tmpfiles.d/swserver-Arena.conf", "etc/swserver/Arena.json"} <= names, names
                assert archive.getmember("opt/swserver/Arena/Server").mode == 0o755
                fragment = archive.extractfile("etc/tmpfiles.d/swserver-Arena.conf")
                assert fragment is not None and fragment.read() == b"d /opt/swserver/Arena/arena 0750 swserver swserver -\n"
        try:
            read_stop_seconds({ScriptMember.ServerConfig._drainWait: 60})
            raise AssertionError("빠진 칸은 멈춘다")
        except ServerImageError:
            pass

    def test_archive_modes_do_not_follow_the_host(self) -> None:
        """묶음의 모드는 폴더 0755 · 파일 0644 · 설치 폴더 맨 위 Server 0755 다. 호스트가 누구나 쓰게 둔 파일(Windows 0666)의 모드를 옮기지 않는다."""
        with tempfile.TemporaryDirectory(prefix="swserverimage-") as folder:
            package_dir = Path(folder) / "package"
            (package_dir / "tools").mkdir(parents=True)
            for path in (package_dir / SERVER_EXECUTABLE, package_dir / "libEngine.so", package_dir / "tools" / SERVER_EXECUTABLE):
                path.write_bytes(b"")
                os.chmod(path, 0o666)
            os.chmod(package_dir / "tools", 0o777)
            config_path = Path(folder) / "server.json"
            config_path.write_text("{}", encoding="utf-8")
            archive_path = Path(folder) / "out.tar.gz"
            write_archive(archive_path, package_dir, config_path, "Arena", make_unit_text("Arena", 60))
            with tarfile.open(archive_path) as archive:
                modes = {member.name: member.mode for member in archive.getmembers()}
        self.assertEqual(modes["opt/swserver/Arena/Server"], 0o755)
        self.assertEqual(modes["opt/swserver/Arena/libEngine.so"], 0o644)
        self.assertEqual(modes["opt/swserver/Arena/tools/Server"], 0o644, "실행 파일은 설치 폴더 맨 위 Server 하나다")
        self.assertEqual(modes["opt/swserver/Arena/tools"], 0o755)
        self.assertEqual(modes["etc/swserver/Arena.json"], 0o644)

    def test_archive_carries_what_the_config_points_to(self) -> None:
        """옆 온라인 설정은 함께 묶고, 대상 기계에 없는 바탕(`_base`)을 가리키는 설정은 서버 · 온라인 어느 쪽이든 거절한다."""
        with tempfile.TemporaryDirectory(prefix="swserverimage-") as folder:
            package_dir, archive_path = Path(folder) / "package", Path(folder) / "out.tar.gz"
            package_dir.mkdir()
            config_path, online_path = Path(folder) / "server.json", Path(folder) / "server.online.json"
            config_path.write_text("{}", encoding="utf-8")
            online_path.write_text("{}", encoding="utf-8")
            write_archive(archive_path, package_dir, config_path, "Arena", "")
            with tarfile.open(archive_path) as archive:
                self.assertIn("etc/swserver/Arena.online.json", archive.getnames())
            for path in (config_path, online_path):
                path.write_text('{ "_base": "Base.json" }', encoding="utf-8")
                with self.assertRaises(ConfigError, msg=path.name):
                    write_archive(archive_path, package_dir, config_path, "Arena", "")
                path.write_text("{}", encoding="utf-8")

    def test_image_platform_follows_the_binary(self) -> None:
        with tempfile.TemporaryDirectory(prefix="swserverimage-") as folder:
            executable = Path(folder) / SERVER_EXECUTABLE
            for machine, platform in ((62, "linux/amd64"), (183, "linux/arm64")):
                executable.write_bytes(b"\x7fELF\x02\x01" + bytes(12) + machine.to_bytes(2, "little"))
                self.assertEqual(read_image_platform(executable), platform)
            for broken in (b"", b"MZ" + bytes(18), b"\x7fELF\x02\x01" + bytes(12) + (40).to_bytes(2, "little")):   # 40 = 32 비트 ARM
                executable.write_bytes(broken)
                with self.assertRaises(ServerImageError, msg=repr(broken)):
                    read_image_platform(executable)

    def test_game_name_is_checked(self) -> None:
        self.assertEqual(require_game_name("Arena_2-x"), "Arena_2-x")
        for game in ("", "../etc", "a/b", "Arena\nExecStartPre=/bin/sh", "Arena.service", "-x", "a" * 65, "Arena\n"):
            with self.assertRaises(ServerImageError, msg=repr(game)):
                require_game_name(game)
            with self.assertRaises(ServerImageError, msg=repr(game)):
                make_unit_text(game, 60)


if __name__ == "__main__":
    unittest.main()
