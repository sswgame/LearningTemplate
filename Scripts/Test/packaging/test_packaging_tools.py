"""
Scripts/Test/packaging/test_packaging_tools.py

패키징 곁 도구 검사 — 서버 배포 묶음과 팩 파일 서버(`server_image.py`), 저장 형식 출시 대조(`serialization_compat_check.py`), VS Code 확장 패키징(`vscode_extension.py`).

실행: python -X utf8 Scripts/Test/packaging/test_packaging_tools.py (CTest `Scripts.PackagingTools`).
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import sys
import tarfile
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.key_tables import ScriptMember  # noqa: E402
from common.script_command import CommandError, ScriptContext  # noqa: E402
from packaging import vscode_extension  # noqa: E402
from packaging.serialization_compat_check import (Issue, SNAPSHOT_PATH, Snapshot, compare, compare_records, compare_states, load_snapshot, parse_catalog, run,
                                                  write_snapshot)  # noqa: E402
from packaging.server_image import (FileServerError, MAX_CHUNK_BYTES, SERVER_EXECUTABLE, ServerImageError, describe, list_files, make_server, make_unit_text, read_range,
                                    read_stop_seconds, read_watchdog_seconds, require_game_name, resolve_request_path, write_archive)  # noqa: E402
from packaging.vscode_extension import VscodeExtensionCommand, find_required_extensions, make_content_types  # noqa: E402


# ------------------------------------------------------------------------------
# 리눅스 서버 묶음(`server_image.py`) 회귀 검사 — systemd 유닛의 멈춤 시한 · 묶음 안의 파일 자리.
# ------------------------------------------------------------------------------
class ServerImageTest(unittest.TestCase):
    def test_unit_and_archive(self) -> None:
        unit = make_unit_text("Arena", read_stop_seconds({ScriptMember.ServerConfig._drainWait: 60, ScriptMember.ServerConfig._shutdownGrace: 15}), 20)
        assert "TimeoutStopSec=105" in unit, "시한 = 드레인 + 저장 + 여유"
        assert "Type=notify\nNotifyAccess=main\n" in unit and "WatchdogSec=20\n" in unit and "TimeoutStartSec=300\n" in unit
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

    def test_watchdog_follows_the_liveness_timeout(self) -> None:
        """감시 시한은 생존 시한의 두 배(초로 올림)이고, 칸이 없거나 0 이면 감시 없는 유닛을 만들지 않고 멈춘다."""
        ops, liveness = ScriptMember.ServerConfig._ops, ScriptMember.ServerOpsPolicy._livenessTimeout
        self.assertEqual(read_watchdog_seconds({ops: {liveness: 10000}}), 20)
        self.assertEqual(read_watchdog_seconds({ops: {liveness: 100}}), 1)
        self.assertEqual(read_watchdog_seconds({ops: {liveness: 1501}}), 4)
        for config in ({}, {ops: {}}, {ops: None}, {ops: {liveness: "x"}}, {ops: {liveness: 0}}, {ops: {liveness: -1}}):
            with self.assertRaises(ServerImageError, msg=repr(config)):
                read_watchdog_seconds(config)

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
            write_archive(archive_path, package_dir, config_path, "Arena", make_unit_text("Arena", 60, 20))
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

    def test_game_name_is_checked(self) -> None:
        self.assertEqual(require_game_name("Arena_2-x"), "Arena_2-x")
        for game in ("", "../etc", "a/b", "Arena\nExecStartPre=/bin/sh", "Arena.service", "-x", "a" * 65, "Arena\n"):
            with self.assertRaises(ServerImageError, msg=repr(game)):
                require_game_name(game)
            with self.assertRaises(ServerImageError, msg=repr(game)):
                make_unit_text(game, 60, 20)


# ------------------------------------------------------------------------------
# fileserve 회귀 검사 — 루트 밖 경로(`..` · 절대 · 역슬래시 · 드라이브 · 링크)는 거절하고, stat · list · 구간 읽기가 장치 쪽(`FileServeContentSource`)이 기대하는 글을 낸다.
# ------------------------------------------------------------------------------
class FileServerTest(unittest.TestCase):
    def setUp(self) -> None:
        self._temp = tempfile.TemporaryDirectory()
        self.base = Path(self._temp.name)
        self.root = self.base / "Packs"
        (self.root / "sub").mkdir(parents=True)
        (self.root / "a.pack").write_bytes(bytes(range(256)) * 4)
        (self.root / "b.pack").write_bytes(b"bee")
        (self.base / "secret.txt").write_text("outside", encoding="utf-8")

    def tearDown(self) -> None:
        self._temp.cleanup()

    def test_paths_outside_the_root_are_refused(self) -> None:
        for bad in ("../secret.txt", "sub/../../secret.txt", "/etc/passwd", "C:/Windows", "sub\\..\\..\\secret.txt", "a\x00b", "./a.pack", "NUL", "CON/x"):
            with self.subTest(bad=bad):
                with self.assertRaises(FileServerError):
                    resolve_request_path(self.root, bad)

    def test_symlink_out_of_the_root_is_missing(self) -> None:
        link = self.root / "escape.txt"
        try:
            os.symlink(self.base / "secret.txt", link)
        except (OSError, NotImplementedError):
            self.skipTest("symlinks are not available here")
        with self.assertRaises(FileServerError) as caught:
            describe(self.root, "escape.txt")
        self.assertEqual(404, caught.exception.status)

    def test_stat_list_and_range(self) -> None:
        self.assertEqual("folder", describe(self.root, ""))
        category, size, mtime = describe(self.root, "a.pack").split(" ")
        self.assertEqual(("file", "1024"), (category, size))
        self.assertTrue(mtime.isdigit())
        self.assertEqual("a.pack\nb.pack\n", list_files(self.root, ""))   # 폴더 `sub` 는 들지 않는다
        self.assertEqual(bytes(range(10, 20)), read_range(self.root, "a.pack", 10, 10))
        for offset, size in ((0, 0), (0, MAX_CHUNK_BYTES + 1), (1020, 10)):
            with self.subTest(offset=offset, size=size):
                with self.assertRaises(FileServerError):
                    read_range(self.root, "a.pack", offset, size)

    def test_server_round_trip(self) -> None:
        server = make_server(self.root, "127.0.0.1", 0)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            base = f"http://127.0.0.1:{server.server_address[1]}"
            with urllib.request.urlopen(f"{base}/stat?path=b.pack", timeout=5) as response:
                self.assertTrue(response.read().decode("utf-8").startswith("file 3 "))
            with urllib.request.urlopen(f"{base}/file?path=a.pack&offset=1&size=3", timeout=5) as response:
                self.assertEqual(bytes([1, 2, 3]), response.read())
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(f"{base}/stat?path=..%2Fsecret.txt", timeout=5)
            self.assertEqual(400, caught.exception.code)
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(f"{base}/stat?path=missing.pack", timeout=5)
            self.assertEqual(404, caught.exception.code)
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(f"{base}/file?path=a.pack&offset=%C2%B2&size=1", timeout=5)   # '²' 는 isdigit 이지만 정수가 아니다
            self.assertEqual(400, caught.exception.code)
        finally:
            server.shutdown()
            server.server_close()


# ------------------------------------------------------------------------------
# serialization-compat-check 회귀 검사 — 판을 올리지 않은 상태 배치 바뀜을 잡고(음성 대조: 판을 올리면 통과, 출시 전이면 알리기만), 꾸미기 스키마를 출시 스냅숏과 견준다: 추가만은 통과, 단계 없는 제거는 실패하고 --fix 가 Remove 단계와 판 올림을 적는다(음성 대조: 단계가 있으면 통과),
# 이름 바꾸기 · 종류 바꾸기는 명시 단계 없이 실패, 판이 출시 판보다 낮으면 실패.
# ------------------------------------------------------------------------------
RELEASED = """<?xml version="1.0" encoding="utf-8"?>
<CustomizationSchemaCatalog>
  <Schema id="Cloak">
    <Color name="Tint" default="1 1 1 1"/>
    <Slider name="Shine" min="0" max="1"/>
    <Slider name="Clasp" min="0" max="3"/>
  </Schema>
</CustomizationSchemaCatalog>
"""


def _catalog(body: str, head: str = '<Schema id="Cloak">') -> str:
    return f'<?xml version="1.0" encoding="utf-8"?>\n<CustomizationSchemaCatalog>\n  {head}\n{body}  </Schema>\n</CustomizationSchemaCatalog>\n'


TINT = '    <Color name="Tint" default="1 1 1 1"/>\n'
SHINE = '    <Slider name="Shine" min="0" max="1"/>\n'
GEM = '    <Slider name="Clasp" min="0" max="3"/>\n'


class CompareTest(unittest.TestCase):
    def issues(self, text: str) -> list[Issue]:
        return compare(parse_catalog(RELEASED), parse_catalog(text))

    def test_added_parameter_passes(self) -> None:
        self.assertEqual([], self.issues(_catalog(TINT + SHINE + GEM + '    <Color name="Trim" default="1 1 1 1"/>\n')))

    def test_removal_without_step_fails_and_is_fixable(self) -> None:
        issues = self.issues(_catalog(TINT + SHINE))
        self.assertEqual(1, len(issues))
        self.assertEqual("Clasp", issues[0].removable)

    def test_removal_with_step_passes(self) -> None:
        text = _catalog('    <Migration toVersion="1"><Remove parameter="Clasp"/></Migration>\n' + TINT + SHINE, '<Schema id="Cloak" version="1">')
        self.assertEqual([], self.issues(text))

    def test_rename_without_step_fails_not_fixable(self) -> None:
        issues = self.issues(_catalog('    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE + GEM))
        self.assertEqual(1, len(issues))
        self.assertFalse(issues[0].fixable)
        self.assertIn('<Rename from="Tint" to="Primary"/>', issues[0].message)

    def test_rename_with_step_passes(self) -> None:
        text = _catalog('    <Migration toVersion="1"><Rename from="Tint" to="Primary"/></Migration>\n    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE + GEM,
                        '<Schema id="Cloak" version="1">')
        self.assertEqual([], self.issues(text))

    def test_type_change_needs_step(self) -> None:
        changed = TINT + SHINE + '    <Color name="Clasp" default="1 1 1 1"/>\n'
        issues = self.issues(_catalog(changed))
        self.assertEqual(1, len(issues))
        self.assertFalse(issues[0].fixable)
        stepped = _catalog('    <Migration toVersion="1"><PaletteIndexToColor parameter="Clasp" palette="Metals"/></Migration>\n' + changed, '<Schema id="Cloak" version="1">')
        self.assertEqual([], self.issues(stepped))

    def test_lower_version_fails(self) -> None:
        released = parse_catalog(_catalog(TINT, '<Schema id="Cloak" version="3">'))
        self.assertEqual(1, len(compare(released, parse_catalog(_catalog(TINT)))))


class FixTest(unittest.TestCase):
    def run_in(self, text: str, fix: bool, released: bool = True) -> tuple[int, str]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            write_snapshot(root / SNAPSHOT_PATH, Snapshot(released, parse_catalog(RELEASED), {}, {}))
            path = root / "Content" / "common" / "resource" / "definitions" / "appearance" / "customization.xml"
            path.parent.mkdir(parents=True)
            path.write_text(text, encoding="utf-8")
            code = run(root, "check", fix)
            return code, path.read_text(encoding="utf-8")

    def test_check_fails_on_removal_without_step(self) -> None:
        code, text = self.run_in(_catalog(TINT + SHINE), fix=False)
        self.assertEqual(1, code)
        self.assertNotIn("<Remove", text)

    def test_check_only_reports_before_release(self) -> None:
        code, text = self.run_in(_catalog(TINT + SHINE), fix=False, released=False)
        self.assertEqual(0, code)
        self.assertNotIn("<Remove", text)

    def test_fix_writes_remove_and_raises_version(self) -> None:
        code, text = self.run_in(_catalog(TINT + SHINE), fix=True)
        self.assertEqual(0, code)
        self.assertIn('<Schema id="Cloak" version="1">', text)
        self.assertIn('<Migration toVersion="1"><Remove parameter="Clasp"/></Migration>', text)
        self.assertEqual([], compare(parse_catalog(RELEASED), parse_catalog(text)))

    def test_fix_adds_to_pending_version(self) -> None:
        pending = _catalog('    <Migration toVersion="1"><Rename from="Tint" to="Primary"/></Migration>\n    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE,
                           '<Schema id="Cloak" version="1">')
        code, text = self.run_in(pending, fix=True)
        self.assertEqual(0, code)
        self.assertIn('<Rename from="Tint" to="Primary"/><Remove parameter="Clasp"/></Migration>', text)
        self.assertEqual(1, text.count("<Migration"))

    def test_fix_does_not_write_a_rename(self) -> None:
        code, text = self.run_in(_catalog('    <Color name="Primary" default="1 1 1 1"/>\n' + SHINE + GEM), fix=True)
        self.assertEqual(1, code)
        self.assertNotIn("<Remove", text)


class StateLayoutTest(unittest.TestCase):
    BEFORE = {"sw::Wallet": {"version": 0, "layout": "_coins:int32;"}}

    def test_layout_change_without_version_is_caught(self) -> None:
        changed = {"sw::Wallet": {"version": 0, "layout": "_coins:int64;"}}
        self.assertEqual(1, len(compare_states(self.BEFORE, changed)))
        reordered = {"sw::Wallet": {"version": 0, "layout": "_gems:int32;_coins:int32;"}}
        self.assertEqual(1, len(compare_states(self.BEFORE, reordered)))

    def test_raised_version_new_and_missing_types_pass(self) -> None:
        self.assertEqual([], compare_states(self.BEFORE, {"sw::Wallet": {"version": 1, "layout": "_coins:int64;"}}))
        self.assertEqual([], compare_states(self.BEFORE, {"sw::Purse": {"version": 0, "layout": "_x:int32;"}}))
        self.assertEqual(1, len(compare_states({"sw::Wallet": {"version": 1, "layout": ""}}, {"sw::Wallet": {"version": 0, "layout": ""}})))

    def run_compat(self, mode: str, released: bool) -> tuple[int, dict]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Content").mkdir()
            write_snapshot(root / SNAPSHOT_PATH, Snapshot(released, {}, self.BEFORE, {}))
            layouts = root / "layouts.json"
            layouts.write_text(json.dumps({"states": {"sw::Wallet": {"version": 0, "layout": "_coins:int64;"}}, "records": {}}), encoding="utf-8")
            return run(root, mode, False, layouts), load_snapshot(root / SNAPSHOT_PATH).states

    def test_released_snapshot_fails_and_is_not_overwritten(self) -> None:
        self.assertEqual(1, self.run_compat("check", True)[0])
        self.assertEqual((1, self.BEFORE), self.run_compat("accept", True))

    def test_before_release_only_the_snapshot_is_taken_again(self) -> None:
        self.assertEqual(0, self.run_compat("check", False)[0])
        code, states = self.run_compat("accept", False)
        self.assertEqual((0, "_coins:int64;"), (code, states["sw::Wallet"]["layout"]))


class RecordLayoutTest(unittest.TestCase):
    BEFORE = {"sw::Mail": {"version": 0, "layout": "_title:string;_holder:LedgerHolder{_type:LedgerHolderType;_accountID:uint64;};"}}

    def test_added_removed_and_reordered_properties_pass(self) -> None:
        """레코드는 이름으로 짝지어 읽는다 — 칸 더하기 · 빼기 · 차례는 판을 요구하지 않는다."""
        changed = {"sw::Mail": {"version": 0, "layout": "_body:string;_holder:LedgerHolder{_type:LedgerHolderType;_accountID:uint64;};"}}
        self.assertEqual([], compare_records(self.BEFORE, changed))
        self.assertEqual([], compare_records(self.BEFORE, {"sw::Other": {"version": 0, "layout": "_x:int32;"}}))

    def test_type_change_needs_version(self) -> None:
        """같은 이름 칸의 형식(안쪽 구조체 칸 포함)이 바뀌면 판을 올려야 한다. 올리면 통과, 내리면 실패다."""
        retyped = {"sw::Mail": {"version": 0, "layout": "_title:int32;_holder:LedgerHolder{_type:LedgerHolderType;_accountID:uint64;};"}}
        self.assertEqual(1, len(compare_records(self.BEFORE, retyped)))
        nested = {"sw::Mail": {"version": 0, "layout": "_title:string;_holder:LedgerHolder{_type:LedgerHolderType;_accountID:uint32;};"}}
        self.assertEqual(1, len(compare_records(self.BEFORE, nested)))
        self.assertEqual([], compare_records(self.BEFORE, {"sw::Mail": {"version": 1, "layout": "_title:int32;"}}))
        self.assertEqual(1, len(compare_records({"sw::Mail": {"version": 1, "layout": ""}}, {"sw::Mail": {"version": 0, "layout": ""}})))


# ------------------------------------------------------------------------------
# VS Code 확장 패키징(`vscode_extension.py`) 회귀 검사 — 필요한 확장의 판 고르기(숫자 순), 확장자 없는 파일의 콘텐츠 형식, 테스트를 건너뛴 패키징이 VS Code 를 찾지 않는지,
# 설치가 낡은 VSIX 를 쓰지 않는지, 함께 쓰는 코드(`file:` 의존)가 VSIX 에 담기는지, 임시 폴더를 못 지워도 통합 테스트의 결과가 남는지.
# ------------------------------------------------------------------------------
def _write_extension(root: Path) -> Path:
    """`files` 에 확장자 없는 LICENSE 가 든 작은 확장 폴더."""
    extension = root / "ext"
    (extension / "out").mkdir(parents=True)
    (extension / "out" / "main.js").write_text("", encoding="utf-8")
    (extension / "LICENSE").write_text("MIT", encoding="utf-8")
    (extension / "package.json").write_text(json.dumps({"name": "demo", "version": "0.0.1", "publisher": "sw", "engines": {"vscode": "^1.90.0"},
                                                        "files": ["out", "LICENSE"]}), encoding="utf-8")
    return extension


class VscodeExtensionTest(unittest.TestCase):
    def test_highest_version_is_numeric(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            home = Path(folder)
            extensions = home / ".vscode" / "extensions"
            for name in ("ms-vscode.cmake-tools-1.9.2", "ms-vscode.cmake-tools-1.10.0", "ms-vscode.cmake-tools-1.2.30"):
                (extensions / name).mkdir(parents=True)
            integration = home / "integration"
            integration.mkdir()
            (integration / "RequiredExtensions.json").write_text(json.dumps(["ms-vscode.cmake-tools-"]), encoding="utf-8")
            with mock.patch.object(Path, "home", return_value=home):
                self.assertEqual([path.name for path in find_required_extensions(integration)], ["ms-vscode.cmake-tools-1.10.0"])

    def test_file_without_extension_has_override(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            text = make_content_types(extension, [extension / "package.json", extension / "out" / "main.js", extension / "LICENSE"])
        self.assertNotIn('Extension=""', text)
        self.assertIn('<Override PartName="/extension/LICENSE" ContentType="application/octet-stream"/>', text)
        self.assertIn('<Default Extension=".js" ContentType="application/javascript"/>', text)

    def test_package_without_tests_does_not_look_for_vs_code(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            args = argparse.Namespace(mode="package", extension=[str(extension)], code=None, integration=False, skip_tests=True)
            with mock.patch.object(vscode_extension, "find_code_executable", side_effect=AssertionError("VS Code 를 찾았다")):
                self.assertEqual(VscodeExtensionCommand().run(ScriptContext(Path(folder)), args), 0)
            with zipfile.ZipFile(extension / "dist" / "demo-0.0.1.vsix") as archive:
                self.assertIn("extension/LICENSE", archive.namelist())

    def test_install_packages_again(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            stale = extension / "dist" / "demo-0.0.1.vsix"
            stale.parent.mkdir()
            stale.write_bytes(b"stale")
            args = argparse.Namespace(mode="install", extension=[str(extension)], code=None, integration=False, skip_tests=False)
            with mock.patch.object(vscode_extension, "run_unit_tests", return_value=True) as unit_tests, \
                    mock.patch.object(vscode_extension, "install_package", side_effect=lambda code_path, package_path: zipfile.is_zipfile(package_path)) as install:
                self.assertTrue(VscodeExtensionCommand().run_one(args, Path("code"), extension))
                unit_tests.return_value = False
                self.assertFalse(VscodeExtensionCommand().run_one(args, Path("code"), extension))
            install.assert_called_once_with(Path("code"), stale)

    def test_package_copies_local_dependency_again(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            shared = Path(folder) / "shared"
            (shared / "Source").mkdir(parents=True)
            (shared / "Source" / "Common.js").write_text("new", encoding="utf-8")
            (shared / "notes.txt").write_text("", encoding="utf-8")
            (shared / "package.json").write_text(json.dumps({"name": "shared", "files": ["Source"]}), encoding="utf-8")
            package_path = extension / "package.json"
            package_json = json.loads(package_path.read_text(encoding="utf-8"))
            package_path.write_text(json.dumps(dict(package_json, dependencies={"shared": "file:../shared"})), encoding="utf-8")
            stale = extension / "node_modules" / "shared" / "Source" / "Removed.js"
            stale.parent.mkdir(parents=True)
            stale.write_text("old", encoding="utf-8")
            with zipfile.ZipFile(vscode_extension.write_package(extension)) as archive:
                list_shared = [name for name in archive.namelist() if "node_modules" in name]
                self.assertEqual(sorted(list_shared), ["extension/node_modules/shared/Source/Common.js", "extension/node_modules/shared/package.json"])
                self.assertEqual(archive.read("extension/node_modules/shared/Source/Common.js"), b"new")
            package_path.write_text(json.dumps(dict(package_json, dependencies={"left-pad": "^1.0.0"})), encoding="utf-8")
            with self.assertRaises(CommandError):
                vscode_extension.copy_local_dependencies(extension)

    def test_package_contains_every_required_file(self) -> None:
        repository = Path(__file__).resolve().parents[3]
        for name in ("asset-guid", "shader-assist"):
            with self.subTest(name), tempfile.TemporaryDirectory() as folder:
                shutil.copytree(repository / "Tools" / "vscode-shared", Path(folder) / "vscode-shared")
                shutil.copytree(repository / "Tools" / name, Path(folder) / name, ignore=shutil.ignore_patterns("node_modules", "dist"))
                with zipfile.ZipFile(vscode_extension.write_package(Path(folder) / name)) as archive:
                    set_name = set(archive.namelist())
                    list_require = [(entry, spec) for entry in set_name if entry.endswith(".js") for spec in re.findall(r"require\('((?:\.|vscode-shared/)[^']*)'\)", archive.read(entry).decode("utf-8"))]
                self.assertTrue(any(spec.startswith("vscode-shared/") for _entry, spec in list_require))
                for entry, spec in list_require:
                    base = entry.rsplit("/", 1)[0] if spec.startswith("./") else "extension/node_modules"
                    self.assertIn(f"{base}/{spec.removeprefix('./')}.js", set_name, f"{entry} 의 {spec}")

    def test_locked_temporary_file_keeps_the_result(self) -> None:
        list_open = []

        def run_and_keep_file_open(command: list, **_options: object) -> SimpleNamespace:
            workspace = Path(command[-1])
            (workspace / "integration-result.txt").write_text("PASS\n", encoding="utf-8")
            list_open.append((workspace.parent, open(workspace.parent / "held.bdic", "wb")))   # Windows 는 열린 파일을 지우지 못한다
            return SimpleNamespace(timed_out=False, return_code=0, succeeded=True)

        with tempfile.TemporaryDirectory() as folder:
            extension = _write_extension(Path(folder))
            (extension / "Tests" / "Integration").mkdir(parents=True)
            (extension / "Tests" / "Integration" / "Runner.js").write_text("", encoding="utf-8")
            try:
                with mock.patch.object(vscode_extension.output, "run_child", side_effect=run_and_keep_file_open):
                    self.assertTrue(vscode_extension.run_host_test(Path("code"), extension))
            finally:
                for temporary_root, held in list_open:
                    held.close()
                    shutil.rmtree(temporary_root, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
