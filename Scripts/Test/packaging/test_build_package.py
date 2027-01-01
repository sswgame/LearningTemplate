"""
Scripts/Test/packaging/test_build_package.py

배포 패키지 만들기(`build_package.py`) 검사 — 플랫폼별 스테이징 · 고지, 모드 폴더, Android APK 묶기, 웹 묶음.

실행: python -X utf8 Scripts/Test/packaging/test_build_package.py (CTest `Scripts.BuildPackage`).
"""

from __future__ import annotations

import contextlib
import dataclasses
import hashlib
import io
import json
import re
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree
import zipfile
from pathlib import Path
from types import SimpleNamespace
from typing import Callable
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.content_layout import make_scenario_path  # noqa: E402
from common.git import read_head_commit  # noqa: E402
from common.host_platform import HOST  # noqa: E402
from common.project_constants import GAME_NAME  # noqa: E402
from common.project_paths import BIN_MODULE_FOLDER, BIN_THIRD_PARTY_FOLDER, get_project_root  # noqa: E402
from common.run_process import ExitCode, ProcessResult  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from assets.pack_files import BUILD_RECORD_FILE_NAME, COOK_RECORD_FILE_NAME, NOTICE_FILE_NAME, list_pack_name_of_game  # noqa: E402
from packaging import build_package  # noqa: E402
from packaging.build_package import (ANDROID_PLATFORM, ApkError, DESKTOP_PLATFORM, FILE_PACKAGER_PATH, IsolatedRequestHandler, JAVA_SOURCE_ROOT,
                                     MANIFEST_TEMPLATE_PATH, MAP_TARGET_EXECUTABLE, MOD_EXPORT_FOLDER, PACK_LOADER_NAME, PackageCommand, PackageError, PackageRequest,
                                     WEB_PLATFORM, WebPackageError, collect_java_sources, find_preset, make_d8_command, make_javac_command, make_server_config_path,
                                     make_staging_dir, make_web_package, read_preset_android, read_target_sdk, render_manifest, resolve_settings, select_staged_entries,
                                     select_staged_mods, stage_assets, stage_package, verify_package, write_web_page)  # noqa: E402
from verify.shipping_check import AUDIO_STARTED_LINE, CheckRequestHandler, PROBE_PATH, RunReport, evaluate_run, evaluate_scenario, find_gpu_resets, write_check_page, write_scenario_page  # noqa: E402


# ------------------------------------------------------------------------------
# Pack 플랫폼 검사 — 플랫폼마다 프리셋과 패키지 폴더가 정해지고, 그 플랫폼이 짓지 않는 타깃 · 백엔드는 빌드 전에 실패한다.
# 다른 기계에서 구운 팩(`--packs`)은 같은 커밋 · 같은 플랫폼에서 구운 그대로인 서버 팩만 받아 그 폴더에서 바로 담고, 이 빌드의 굽기를 끈다.
# 빌드 · SDK 는 부르지 않는다(`run_cmake` 를 바꿔 인자만 본다).
# ------------------------------------------------------------------------------
def _write_files(staging: Path, list_relative: list[str]) -> None:
    """패키지 폴더 @p staging 에 빈 파일들을 만든다."""
    for relative in list_relative:
        path = staging / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"x")


def _make_parent(path: Path) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def _make_request(platform: str, target: str = "Client", rhi: str = "") -> PackageRequest:
    return PackageRequest(target=target, rhi=rhi, output_root=Path("out"), platform=platform)


class PackagePlatformTest(unittest.TestCase):
    def test_serve_needs_web(self) -> None:
        self.assertEqual(ExitCode.USAGE_ERROR, PackageCommand.main(["--platform", ANDROID_PLATFORM, "--serve"]))

    def test_preset_and_folder_of_each_platform(self) -> None:
        root = Path("out")
        # 데스크톱은 이 호스트다 — Client · 서버 프리셋은 호스트 OS 마다 다르다(Linux 장비의 서버는 x64 · ARM64 가 같은 프리셋을 쓴다).
        client_preset = {"Windows": "Ninja-Shipping", "Linux": "Linux-Shipping"}[HOST.name]
        server_preset = {"Windows": "Ninja-Shipping-Server", "Linux": "Linux-Shipping-Server"}[HOST.name]
        self.assertEqual(client_preset, find_preset(_make_request(DESKTOP_PLATFORM)))
        self.assertEqual(server_preset, find_preset(_make_request(DESKTOP_PLATFORM, "Server")))
        self.assertEqual(root / "Hub-Server", make_staging_dir(_make_request(DESKTOP_PLATFORM, "Server"), root))
        self.assertEqual("Web-Shipping", find_preset(_make_request(WEB_PLATFORM)))
        self.assertEqual(root / "Hub-Web", make_staging_dir(_make_request(WEB_PLATFORM), root))
        self.assertEqual("Android-Shipping", find_preset(_make_request(ANDROID_PLATFORM)))
        self.assertEqual(root / "Hub-Android", make_staging_dir(_make_request(ANDROID_PLATFORM), root))

    def test_unsupported_target_or_backend_stops(self) -> None:
        for platform in (WEB_PLATFORM, ANDROID_PLATFORM):
            with self.assertRaises(PackageError):
                find_preset(_make_request(platform, "Server"))
            with self.assertRaises(PackageError):
                find_preset(_make_request(platform, rhi="Vulkan"))

    def test_development_package_is_android_only(self) -> None:
        request = PackageRequest(target="Client", rhi="", output_root=Path("out"), platform=ANDROID_PLATFORM, development=True)
        self.assertEqual("Android-Release", find_preset(request))
        self.assertEqual(Path("out") / "Hub-Android-Development", make_staging_dir(request, Path("out")))   # 배포 APK 를 덮지 않는다
        for platform, target in ((DESKTOP_PLATFORM, "Client"), (WEB_PLATFORM, "Client"), (ANDROID_PLATFORM, "Server")):
            with self.subTest(platform=platform, target=target), self.assertRaises(PackageError):
                find_preset(PackageRequest(target=target, rhi="", output_root=Path("out"), platform=platform, development=True))

    def test_development_without_a_build_step_still_stops(self) -> None:
        """`--skip-build --bin-dir` 은 빌드 단계가 프리셋을 묻지 않는다 — 개발 패키지가 없는 플랫폼은 스테이징 전에 멈춘다."""
        with tempfile.TemporaryDirectory() as folder:
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                self.assertEqual(ExitCode.FAILURE, PackageCommand.main(["--development", "--skip-build", "--skip-cook", "--bin-dir", folder, "--output", folder]))
            self.assertIn("no development package", output.getvalue())

    def test_platform_tool_failure_is_a_package_error(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            request = _make_request(WEB_PLATFORM)
            with self.assertRaises(PackageError) as context:
                stage_package(request, root, root / "build" / "Bin", root / "out")
            self.assertIn("App.js", str(context.exception))

    def test_verify_looks_for_the_platform_package(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            staging = Path(folder)
            with self.assertRaises(PackageError):
                verify_package(_make_request(WEB_PLATFORM), staging)
            (staging / "index.html").write_text("<html/>", encoding="utf-8")
            verify_package(_make_request(WEB_PLATFORM), staging)
            with self.assertRaises(PackageError):
                verify_package(_make_request(ANDROID_PLATFORM), staging)
            (staging / "hub.apk").write_bytes(b"apk")
            verify_package(_make_request(ANDROID_PLATFORM), staging)

    def test_desktop_package_holds_only_listed_files(self) -> None:
        """데스크톱 패키지는 허용 목록 밖의 파일(팩 밖 JSON · 설정 · 다른 타깃 실행 파일 · 쿠킹 전용 라이브러리 · 소스 모드)을 담으면 실패한다."""
        server_config = make_server_config_path().as_posix()
        library = HOST.shared_library_suffix
        # Windows 배포는 실행 파일 하나라 `ThirdParty/` 의 DLL 도 허용 밖이다.
        zlib_library = f"{BIN_THIRD_PARTY_FOLDER}/zlib1{library}"
        list_third_party = [] if library == ".dll" else [zlib_library]
        list_leaked_third_party = [zlib_library] if library == ".dll" else []
        map_case = {
            "Client": ([MAP_TARGET_EXECUTABLE["Client"], NOTICE_FILE_NAME, *list_third_party, "Packs/engine/engine.pack",
                        "Packs/game/game.0.pack", "Packs/chunks/game.map_a.0.pack", "Packs/base.packbuild", "Mods/demo_lantern/mod.xml",
                        "Mods/demo_lantern/content.pack"],
                       ["Config/Engine/EngineConfig.json", "ClientOnlyTypes.json", server_config, MAP_TARGET_EXECUTABLE["Server"], f"{BIN_THIRD_PARTY_FOLDER}/dxcompiler{library}",
                        f"zlib1{library}", *list_leaked_third_party, f"{BIN_MODULE_FOLDER}/Engine/Engine{library}", f"{BIN_MODULE_FOLDER}/Engine/ServerMain{library}",
                        f"{BIN_MODULE_FOLDER}/AppMain{library}",
                        "Mods/demo_lantern/content/lantern.prefab.xml", "Packs/base.packbuild.xml", "Packs/cook.record", "Packs/engine.pack", "Packs/engine.packchunks", "Packs/other/a.pack",
                        "Packs/chunks/game.packchunks", "Packs/patch_2.packpatch",
                        "Content/game/hub/resource/definitions/hub/hub.gamesettings.xml"]),
            "Server": ([MAP_TARGET_EXECUTABLE["Server"], server_config, "Packs/engine/engine.pack", "Packs/cook.record"],
                       ["Config/Server/Online/Hub.online.json", MAP_TARGET_EXECUTABLE["Client"], f"{BIN_MODULE_FOLDER}/Engine/AppMain{library}"]),
        }
        for target, (list_allowed, list_leaked) in map_case.items():
            with tempfile.TemporaryDirectory() as folder:
                staging = Path(folder)
                _write_files(staging, list_allowed)
                verify_package(_make_request(DESKTOP_PLATFORM, target), staging)
                for leaked in list_leaked:
                    with self.subTest(target=target, leaked=leaked):
                        _write_files(staging, [leaked])
                        with self.assertRaises(PackageError) as context:
                            verify_package(_make_request(DESKTOP_PLATFORM, target), staging)
                        self.assertIn(leaked, str(context.exception))
                        (staging / leaked).unlink()

    def test_staged_entries_keep_the_bin_layout(self) -> None:
        """스테이징은 실행 파일 · (Windows 밖) 쿠킹 전용이 아닌 `ThirdParty/` 라이브러리만 고르고, 모듈 · 맨 위 DLL(옛 배치)은 고르지 않는다."""
        library = HOST.shared_library_suffix
        with tempfile.TemporaryDirectory() as folder:
            bin_dir = Path(folder)
            _write_files(bin_dir, [MAP_TARGET_EXECUTABLE["Client"], f"{BIN_MODULE_FOLDER}/Engine/Engine{library}",
                                   f"{BIN_MODULE_FOLDER}/Game/Game_Voxel{library}", f"{BIN_THIRD_PARTY_FOLDER}/zlib1{library}",
                                   f"{BIN_THIRD_PARTY_FOLDER}/dxcompiler{library}", f"stale{library}", NOTICE_FILE_NAME])
            list_relative = [path.relative_to(bin_dir).as_posix() for path in select_staged_entries(bin_dir, "Client")]
            list_third_party = [] if library == ".dll" else [f"{BIN_THIRD_PARTY_FOLDER}/zlib1{library}"]
            self.assertEqual([MAP_TARGET_EXECUTABLE["Client"], *list_third_party, NOTICE_FILE_NAME], list_relative)

    def test_missing_notice_stops_every_platform(self) -> None:
        """라이선스 고지가 없는 Bin 은 어느 플랫폼에서든 옛 패키지를 지우기 전에 멈춘다(결함: 웹 · Android 는 고지를 담지 않았고 데스크톱은 조용히 뺐다)."""
        for platform in (DESKTOP_PLATFORM, WEB_PLATFORM, ANDROID_PLATFORM):
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                bin_dir = root / "build" / "Bin"
                _write_files(bin_dir, [MAP_TARGET_EXECUTABLE["Client"], "App.js", "App.wasm", "Packs/engine/engine.pack"])
                staging = root / "Out"
                _write_files(staging, ["previous.txt"])
                with self.assertRaises(PackageError) as context:
                    stage_package(_make_request(platform), root, bin_dir, staging)
                self.assertIn(NOTICE_FILE_NAME, str(context.exception))
                self.assertTrue((staging / "previous.txt").is_file())

    def test_stage_without_packs_fails_before_touching_the_package(self) -> None:
        """팩 폴더가 없는 Bin 은 옛 패키지를 지우기 전에 멈춘다(팩 없는 배포본은 뜨지 못한다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "Bin"
            bin_dir.mkdir()
            staging = root / "Out" / "Hub-Client"
            _write_files(staging, ["previous.txt"])
            with self.assertRaises(PackageError) as context:
                stage_package(_make_request(DESKTOP_PLATFORM), root, bin_dir, staging)
            self.assertIn("Packs", str(context.exception))
            self.assertTrue((staging / "previous.txt").is_file())


class ReceivedPacksTest(unittest.TestCase):
    """`--packs`: x64 에서 구운 팩을 ARM64 서버 장비의 패키지에 담는 길. 받은 폴더는 이 명령이 만든 서버 패키지의 `Packs/` 를 옮긴 것이다."""

    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.project_root = get_project_root()
        self.bin_dir = self.root / "Bin"
        self.pack_dir = self.root / "Received" / "Packs"
        self.staged_packs = self.root / "Out" / f"{GAME_NAME}-Server" / "Packs"
        self.list_pack = [*list_pack_name_of_game(self.project_root, GAME_NAME, include_automation=False), BUILD_RECORD_FILE_NAME,
                          "engine/engine.0.pack", "chunks/game.map_a.0.pack"]   # 형제 팩 · 청크 팩은 있는 것만 담겨, 빠져도 기본 팩 검사에 걸리지 않는다
        _write_files(self.bin_dir, [MAP_TARGET_EXECUTABLE["Server"], NOTICE_FILE_NAME])
        _write_files(self.bin_dir / "Packs", self.list_pack)
        self.list_tree_change: list[str] = []   # 이 저장소의 진짜 작업 트리 대신 본다 — 고치는 중에도 같은 결과다
        self.list_cmake: list[list[str]] = []

    def _package(self, *arguments: str) -> int:
        def run_cmake(cmake_arguments: list[str], **_: object) -> ProcessResult:
            self.list_cmake.append(cmake_arguments)
            return ProcessResult(return_code=0, launched=True)

        with (mock.patch.object(build_package, "run_cmake", run_cmake),
              mock.patch.object(build_package, "list_tree_changes", lambda *_: self.list_tree_change)):
            return PackageCommand.main(["--output", str(self.root / "Out"), "--bin-dir", str(self.bin_dir), *arguments])

    def _receive_cooked_packs(self) -> None:
        """서버를 구워 패키지로 만들고 그 `Packs/` 를 받은 폴더로 옮긴다. `Bin/Packs` 에는 이 기계의 옛 팩만 남긴다."""
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server"))
        self.staged_packs.rename(_make_parent(self.pack_dir))
        shutil.rmtree(self.bin_dir / "Packs")
        _write_files(self.bin_dir, ["Packs/engine/engine.pack", "Packs/engine/engine.1.pack"])
        self.list_cmake.clear()

    def _list_staged_packs(self) -> list[str]:
        return sorted(path.relative_to(self.staged_packs).as_posix() for path in self.staged_packs.rglob("*") if path.is_file())

    def test_received_packs_are_staged_from_their_folder_and_cooking_is_off(self) -> None:
        self._receive_cooked_packs()
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server", "--packs", str(self.pack_dir)))
        self.assertIn("-DSW_COOK_PACKS=OFF", self.list_cmake[0])
        self.assertEqual(sorted(self.list_pack), self._list_staged_packs())   # Bin/Packs 의 것 · 굽기 기록은 없다

    def test_cooking_package_turns_cooking_back_on_and_leaves_a_record(self) -> None:
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server"))
        self.assertIn("-DSW_COOK_PACKS=ON", self.list_cmake[0])   # 앞서 --packs 로 끈 값이 캐시에 남지 않는다
        origin, *list_file_line = (self.staged_packs / COOK_RECORD_FILE_NAME).read_text(encoding="utf-8").splitlines()
        self.assertEqual(f"{read_head_commit(self.project_root)} {HOST.name}", origin)
        self.assertEqual([f"{name} 1 {hashlib.sha256(b'x').hexdigest()}" for name in sorted(self.list_pack)], list_file_line)
        # 굽지 않은 실행은 팩의 커밋을 모르고, 클라이언트 패키지에는 굽기 기록이 없다
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server", "--skip-build", "--skip-cook"))
        self.assertNotIn(COOK_RECORD_FILE_NAME, self._list_staged_packs())
        _write_files(self.bin_dir, [MAP_TARGET_EXECUTABLE["Client"]])
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Client"))
        self.assertFalse((self.root / "Out" / f"{GAME_NAME}-Client" / "Packs" / COOK_RECORD_FILE_NAME).exists())

    def test_wrong_origin_stops_before_the_build(self) -> None:
        self._receive_cooked_packs()
        record_path = self.pack_dir / COOK_RECORD_FILE_NAME
        cooked = record_path.read_bytes()
        commit = read_head_commit(self.project_root)
        origin = f"{commit} {HOST.name}".encode()
        for wrong in (f"{'0' * 40} {HOST.name}".encode(), f"{commit}+modified {HOST.name}".encode(), f"{commit} OtherPlatform".encode(), b"\xff\xfe\x00", b""):
            with self.subTest(origin=wrong):
                record_path.write_bytes(cooked.replace(origin, wrong))
                self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.pack_dir)))
        record_path.write_bytes(cooked)
        with self.subTest(case="client"):
            self.assertEqual(ExitCode.FAILURE, self._package("--target", "Client", "--packs", str(self.pack_dir)))
        with self.subTest(case="no folder"):
            self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.root / "Nothing")))
        self.list_tree_change = [" M Source/Engine/a.cpp"]
        for text in (cooked, cooked.replace(origin, f"{commit}+modified {HOST.name}".encode())):   # 두 쪽이 다 고친 트리여도 같은 커밋이 아니다
            with self.subTest(case="modified receiver", text=text[:60]):
                record_path.write_bytes(text)
                self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.pack_dir)))
        self.assertEqual([], self.list_cmake)

    def test_incomplete_packs_stop_before_the_build(self) -> None:
        """복사가 덜 됐거나 파일이 달라진 폴더는 받지 않는다 — 청크가 빠진 서버는 그 씬을 열 때에야 실패한다."""
        self._receive_cooked_packs()
        map_case: dict[str, tuple[str, bytes | None]] = {
            "base pack missing": (self.list_pack[0], None),
            "sibling missing": ("engine/engine.0.pack", None),
            "chunk missing": ("chunks/game.map_a.0.pack", None),
            "truncated": ("chunks/game.map_a.0.pack", b""),
            "same size, other bytes": ("engine/engine.0.pack", b"y"),
            "extra": ("engine/engine.1.pack", b"x"),
        }
        for case, (name, content) in map_case.items():
            with self.subTest(case=case):
                path = self.pack_dir / name
                before = path.read_bytes() if path.is_file() else None
                path.unlink() if content is None else path.write_bytes(content)
                output = io.StringIO()
                with contextlib.redirect_stdout(output):
                    self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.pack_dir)))
                self.assertIn(name, output.getvalue())
                path.unlink() if before is None else path.write_bytes(before)
        self.assertEqual([], self.list_cmake)
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server", "--packs", str(self.pack_dir)))   # 되돌리면 받는다

    def test_sources_inside_the_package_folder_are_not_deleted(self) -> None:
        """스테이징은 산출 폴더부터 비운다 — 받은 팩 · Bin 이 그 안에 있으면 지우기 전에 멈춘다."""
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server"))
        self.list_cmake.clear()
        before = self._list_staged_packs()
        self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.staged_packs)))
        self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--bin-dir", str(self.staged_packs.parent)))
        self.assertEqual(before, self._list_staged_packs())
        self.assertEqual([], self.list_cmake)

    def test_checkout_change_while_cooking_leaves_no_package(self) -> None:
        with mock.patch.object(build_package, "read_head_commit", side_effect=["1" * 40, "2" * 40]):
            self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server"))
        self.assertFalse(self.staged_packs.exists())


# ------------------------------------------------------------------------------
# Pack 모드 스테이징 회귀 검사 — 배포 패키지는 묶은 모드(`mod.xml` + `content.pack`)만 담고, 형식이 틀린 id(경로 탈출) · 묶지 않은 모드는 실패다.
# ------------------------------------------------------------------------------
class PackageModsTest(unittest.TestCase):
    def test_packed_mod_is_staged_with_its_two_files(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)   # Bin 폴더(`<Bin>/ModPacks`)
            exported = root / MOD_EXPORT_FOLDER / "demo_lantern"
            exported.mkdir(parents=True)
            (exported / "mod.xml").write_text("<Mod/>", encoding="utf-8")
            (exported / "content.pack").write_bytes(b"pack")
            list_mod = select_staged_mods(root, ["demo_lantern"])
            self.assertEqual(1, len(list_mod))
            self.assertEqual("demo_lantern", list_mod[0][0])
            self.assertEqual(["mod.xml", "content.pack"], [path.name for path in list_mod[0][1]])

    def test_unpacked_mod_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(PackageError) as context:
                select_staged_mods(Path(folder), ["demo_lantern"])
            self.assertIn("mod.pack demo_lantern", str(context.exception))

    def test_failed_checks_keep_the_previous_package(self) -> None:
        """틀린 모드 id · 빠진 서버 설정은 옛 스테이징 폴더를 지우기 전에 멈춘다(지운 뒤 멈추면 앞 패키지도 잃는다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "Bin"
            bin_dir.mkdir()
            staging_dir = root / "Out" / "Game-Server"
            staging_dir.mkdir(parents=True)
            kept = staging_dir / "previous.txt"
            kept.write_text("앞 패키지", encoding="utf-8")
            for request in (PackageRequest(target="Server", rhi="", output_root=root / "Out"),
                            PackageRequest(target="Client", rhi="", output_root=root / "Out", list_mod_id=["../escape"])):
                with self.subTest(target=request.target), self.assertRaises(PackageError):
                    stage_package(request, root, bin_dir, staging_dir)
                self.assertTrue(kept.is_file())

    def test_bad_id_fails_before_touching_paths(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            for bad_id in ("../escape", "Upper", "a/b", ""):
                with self.assertRaises(PackageError):
                    select_staged_mods(Path(folder), [bad_id])


# ------------------------------------------------------------------------------
# Android APK 패키징 값 검사 — 매니페스트 틀의 자리가 모두 채워지고, 프리셋 최소 API 를 읽고, 틀린 방향 · 판 순서 · 모르는 자리는 멈춘다.
# dex 단계: 엔진 창이 찾는 Java 클래스의 소스가 있고, Java 소스가 없으면 멈추며, javac · d8 명령이 android.jar · 최소 API 를 쓴다.
# 도구(javac · d8 · aapt2 · zipalign · apksigner)는 부르지 않는다 — 값 계산만 본다.
# ------------------------------------------------------------------------------
PROJECT_ROOT = get_project_root()
CONFIG = {
    "application_id_prefix": "com.swengine.",
    "lib_name": "App",
    "label": "SW Engine",
    "version_code": 3,
    "version_name": "0.3",
    "screen_orientation": "sensorLandscape",
    "vulkan_version": "0x402000",
    "page_size_kb": 16,
    "debug_keystore": "build/AndroidDebug/debug.keystore",
}


class AndroidApkTest(unittest.TestCase):
    def test_manifest_template_is_fully_filled(self) -> None:
        settings = resolve_settings(CONFIG, "Hub", 29, 36, "arm64-v8a", PROJECT_ROOT)
        text = render_manifest((PROJECT_ROOT / MANIFEST_TEMPLATE_PATH).read_text(encoding="utf-8"), settings)
        self.assertNotIn("${", text)
        self.assertIn('package="com.swengine.hub"', text)
        self.assertIn('android:screenOrientation="sensorLandscape"', text)
        self.assertIn('android:value="App"', text)
        self.assertIn('android:version="0x402000"', text)
        self.assertIn('android:hasCode="true"', text)   # classes.dex 의 입력 뷰를 런타임이 연다

    def test_manifest_declares_network_game_and_back_key(self) -> None:
        """INTERNET 이 없으면 소켓이 열리지 않고, 대상 API 36 은 game 이 아니면 큰 화면의 방향 고정을, 뒤로 가기 콜백을 끄지 않으면 KEYCODE_BACK 을 버린다."""
        settings = resolve_settings(CONFIG, "Hub", 29, 36, "arm64-v8a", PROJECT_ROOT)
        manifest = ElementTree.fromstring(render_manifest((PROJECT_ROOT / MANIFEST_TEMPLATE_PATH).read_text(encoding="utf-8"), settings))
        android = "{http://schemas.android.com/apk/res/android}"
        self.assertIn("android.permission.INTERNET", [permission.get(android + "name") for permission in manifest.findall("uses-permission")])
        application = manifest.find("application")
        self.assertEqual("game", application.get(android + "appCategory"))
        self.assertEqual("false", application.get(android + "enableOnBackInvokedCallback"))

    def test_invalid_values_stop(self) -> None:
        with self.assertRaises(ApkError):
            resolve_settings(dict(CONFIG, screen_orientation="sideways"), "Hub", 29, 36, "arm64-v8a", PROJECT_ROOT)
        with self.assertRaises(ApkError):
            resolve_settings(CONFIG, "Hub", 30, 29, "arm64-v8a", PROJECT_ROOT)
        with self.assertRaises(ApkError):
            resolve_settings({key: value for key, value in CONFIG.items() if key != "label"}, "Hub", 29, 36, "arm64-v8a", PROJECT_ROOT)
        settings = resolve_settings(CONFIG, "Hub", 29, 36, "arm64-v8a", PROJECT_ROOT)
        with self.assertRaises(ApkError):
            render_manifest("<manifest package=\"${unknownName}\"/>", settings)

    def test_target_api_is_separate_from_sdk_platform(self) -> None:
        """SDK 플랫폼(android.jar)만 올려도 대상 API 는 제 키의 값이다. 플랫폼보다 높은 대상 API · 빠진 키 · 미리보기 플랫폼 이름은 멈춘다."""
        self.assertEqual(36, read_target_sdk({"android_platform": "37.2", "android_target_sdk": "36"}))
        self.assertEqual(36, read_target_sdk({"android_platform": "36", "android_target_sdk": "36"}))
        for search in ({"android_platform": "36", "android_target_sdk": "37"}, {"android_platform": "37.2"}, {"android_target_sdk": "36"},
                       {"android_platform": "38.0-beta2", "android_target_sdk": "36"}):
            with self.assertRaises(ApkError):
                read_target_sdk(search)

    def test_preset_gives_minimum_api_and_abi(self) -> None:
        list_preset = [{"name": "Android-Shipping", "cacheVariables": {"ANDROID_PLATFORM": "android-29", "ANDROID_ABI": "arm64-v8a"}}]
        self.assertEqual((29, "arm64-v8a"), read_preset_android(list_preset, "Android-Shipping"))
        with self.assertRaises(ApkError):
            read_preset_android([{"name": "Android-Shipping", "cacheVariables": {"ANDROID_PLATFORM": "29", "ANDROID_ABI": "arm64-v8a"}}], "Android-Shipping")

    def test_development_preset_inherits_api_and_abi(self) -> None:
        """개발 구성(Android-Release)은 Android-Shipping 을 상속해 API · ABI 를 적지 않는다 — 상속 사슬을 따라 읽고, 자식 값이 이긴다."""
        list_preset = [
            {"name": "Android-Shipping", "cacheVariables": {"ANDROID_PLATFORM": "android-29", "ANDROID_ABI": "arm64-v8a"}},
            {"name": "Android-Release", "inherits": "Android-Shipping", "cacheVariables": {"SW_STATIC_MODULES": "ON"}},
            {"name": "Android-Other", "inherits": ["Android-Release"], "cacheVariables": {"ANDROID_PLATFORM": "android-31"}},
        ]
        self.assertEqual((29, "arm64-v8a"), read_preset_android(list_preset, "Android-Release"))
        self.assertEqual((31, "arm64-v8a"), read_preset_android(list_preset, "Android-Other"))
        with self.assertRaises(CommandError):
            read_preset_android(list_preset, "Android-Missing")
        with self.assertRaises(CommandError):
            read_preset_android(list_preset + [{"name": "Android-Loop", "inherits": "Android-Loop"}], "Android-Loop")

    def test_apk_of_each_configuration(self) -> None:
        """`build-package --platform Android` 를 SDK 없이 끝까지 돌린다(도구 실행만 바꾼다). 프리셋 · 패키징 값 · Java 소스 · 팩 매니페스트는 저장소의 것이다.
        개발 APK 는 시나리오 팩(`dev/…`)을 담고 배포 APK 는 담지 않으며, 둘의 산출 폴더가 다르다."""
        list_link_asset: list[list[str]] = []

        def run_tool(step: str, command: list[str | Path]) -> None:
            if step == "link":
                assets_dir = Path(command[command.index("-A") + 1])
                list_link_asset.append(sorted(path.relative_to(assets_dir).as_posix() for path in assets_dir.rglob("*") if path.is_file()))
                zipfile.ZipFile(command[command.index("-o") + 1], "w").close()
            elif step == "java":
                (Path(command[command.index("-d") + 1]) / "View.class").write_bytes(b"class")
            elif step == "dex":
                (Path(command[command.index("--output") + 1]) / "classes.dex").write_bytes(b"dex")
            elif step == "align":
                shutil.copy2(command[-2], command[-1])
            elif step == "sign":
                shutil.copy2(command[-1], command[command.index("--out") + 1])

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "build" / "Bin"
            list_shipping_pack = list_pack_name_of_game(PROJECT_ROOT, GAME_NAME, include_automation=False)
            list_development_pack = list_pack_name_of_game(PROJECT_ROOT, GAME_NAME, include_automation=True)
            _write_files(bin_dir, [NOTICE_FILE_NAME, *(f"Packs/{name}" for name in [*list_development_pack, BUILD_RECORD_FILE_NAME])])
            _write_files(root / "build", ["Intermediate/Lib/libApp.so"])
            tools = SimpleNamespace(target_sdk=36, run=run_tool, **{name: Path(name) for name in ("android_jar", "aapt2", "zipalign", "apksigner", "d8", "javac", "keytool")})

            def resolve_outside_checkout(*arguments: object) -> build_package.ApkSettings:   # 디버그 키 자리를 이 저장소의 build/ 밖으로
                return dataclasses.replace(resolve_settings(*arguments), debug_keystore=root / "debug.keystore")

            with (mock.patch.object(build_package, "AndroidTools", return_value=tools),
                  mock.patch.object(build_package, "resolve_settings", resolve_outside_checkout),
                  contextlib.redirect_stdout(io.StringIO())):
                for arguments in ([], ["--development"]):
                    self.assertEqual(ExitCode.PASSED, PackageCommand.main(["--platform", ANDROID_PLATFORM, "--skip-build", "--skip-cook", "--bin-dir", str(bin_dir),
                                                                           "--output", str(root / "Out"), *arguments]))
            list_shipping_asset, list_development_asset = list_link_asset
            self.assertTrue(any(name.startswith("dev/") for name in list_development_pack))
            for name in list_development_pack:
                self.assertIn(f"Packs/{name}", list_development_asset)
                self.assertEqual(name in list_shipping_pack, f"Packs/{name}" in list_shipping_asset, name)
            for folder_name in (f"{GAME_NAME}-Android", f"{GAME_NAME}-Android-Development"):
                with zipfile.ZipFile(root / "Out" / folder_name / f"{GAME_NAME}-debug.apk") as archive:
                    self.assertEqual(["classes.dex", "lib/arm64-v8a/libApp.so"], sorted(archive.namelist()))

    def test_window_java_class_has_source(self) -> None:
        """C++ 창이 클래스 로더로 찾는 이름(`AndroidWindow::InputView::kJavaClassName`)의 소스가 dex 에 담길 뿌리 아래 있다 — 이름 · 경로가 어긋나면 기기에서 창이 서지 않는다."""
        header = (PROJECT_ROOT / "Source/Engine/Platform/Window/Android/AndroidWindow.h").read_text(encoding="utf-8")
        match = re.search(r'kJavaClassName = "([A-Za-z0-9_.]+)"', header)
        self.assertIsNotNone(match)
        source = PROJECT_ROOT / JAVA_SOURCE_ROOT / (match.group(1).replace(".", "/") + ".java")
        self.assertIn(source, collect_java_sources(PROJECT_ROOT))

    def test_missing_java_sources_stop(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(ApkError):
                collect_java_sources(Path(folder))

    def test_assets_hold_packs_and_the_license_notice(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            pack = root / "Bin/Packs/engine/engine.pack"
            notice = root / "Bin" / NOTICE_FILE_NAME
            pack.parent.mkdir(parents=True)
            pack.write_bytes(b"pack")
            notice.write_bytes(b"notice")
            assets_dir = root / "assets"
            stage_assets(assets_dir, root / "Bin/Packs", [pack], notice)
            self.assertEqual(b"pack", (assets_dir / "Packs/engine/engine.pack").read_bytes())
            self.assertEqual(b"notice", (assets_dir / NOTICE_FILE_NAME).read_bytes())

    def test_java_and_dex_commands(self) -> None:
        android_jar = Path("sdk/platforms/android-36/android.jar")
        javac = make_javac_command(Path("javac"), android_jar, Path("classes"), [Path("A.java")])
        self.assertEqual(android_jar, javac[javac.index("-bootclasspath") + 1])   # java.* 도 기기의 것(android.jar)으로
        self.assertEqual("8", javac[javac.index("-target") + 1])
        self.assertEqual(Path("A.java"), javac[-1])
        d8 = make_d8_command(Path("d8"), android_jar, 29, Path("dex"), [Path("A.class")])
        self.assertEqual("29", d8[d8.index("--min-api") + 1])
        self.assertEqual(android_jar, d8[d8.index("--lib") + 1])
        self.assertIn("--release", d8)


# ------------------------------------------------------------------------------
# 웹 패키징 검사 — 빌드 산출물이 없으면 멈추고, 페이지가 캔버스 · 로더 · App.js 를 그 순서로 싣고, 서버가 교차 출처 격리 헤더를 준다.
# 웹 확인(web-package-check)의 확인 페이지가 보고 스크립트를 Module 뒤 · App.js 앞에 싣고, 판정이 오류 줄 · 빠진 보고를 실패로 센다.
# file_packager · 브라우저는 부르지 않는다.
# ------------------------------------------------------------------------------
class WebPackageTest(unittest.TestCase):
    software = {"gpu": True, "adapter": True, "vendor": "google", "architecture": "swiftshader", "isFallbackAdapter": True}

    def _make_report(self, **values: object) -> RunReport:
        report = RunReport(adapter=dict(self.software), **values)   # type: ignore[arg-type]
        report.done.set()
        return report

    def test_missing_build_output_stops(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaises(WebPackageError) as context:
                make_web_package("Hub", root / "build", root / "packs", root / "out", PROJECT_ROOT, include_automation=False)
            self.assertIn("App.js", str(context.exception))
            self.assertFalse((root / "out").exists())  # 멈춘 묶음은 폴더를 남기지 않는다

    def test_package_holds_the_license_notice(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for path in (root / "build/Bin/App.js", root / "build/Bin/App.wasm", root / "build/Bin" / NOTICE_FILE_NAME, root / FILE_PACKAGER_PATH):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(path.name, encoding="utf-8")
            with mock.patch("packaging.build_package.select_staged_packs", return_value=[]), \
                    mock.patch("packaging.build_package.run_process", side_effect=self._write_split_loaders):
                out_dir = make_web_package("Hub", root / "build", root / "packs", root / "out", root, include_automation=False)
            self.assertEqual(NOTICE_FILE_NAME, (out_dir / NOTICE_FILE_NAME).read_text(encoding="utf-8"))
            # 팩이 2 GB 를 넘어 file_packager 가 나눈 로더도 모두 싣는다 — 빠지면 게임 팩이 마운트되지 않아 기동하지 못한다.
            self.assertIn('["packs.js", "packs_1.js", "App.js"]', (out_dir / "index.html").read_text(encoding="utf-8"))

    @staticmethod
    def _write_split_loaders(command: list[str]) -> SimpleNamespace:
        loader = Path(next(part for part in command if part.startswith("--js-output=")).removeprefix("--js-output="))
        for path in (loader, loader.with_name("packs_1.js")):
            path.write_text("", encoding="utf-8")
        return SimpleNamespace(succeeded=True)

    def test_page_without_pack_loader_stops(self) -> None:
        with tempfile.TemporaryDirectory() as folder, self.assertRaises(WebPackageError):
            write_web_page(Path(folder), "index.html", "Hub")

    def _make_page(self, write: Callable[[Path], None], page_name: str) -> str:
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / PACK_LOADER_NAME).write_text("", encoding="utf-8")
            write(Path(folder))
            return (Path(folder) / page_name).read_text(encoding="utf-8")

    def test_page_loads_canvas_then_loader_then_app(self) -> None:
        page = self._make_page(lambda folder: write_web_page(folder, "index.html", "Hub"), "index.html")
        self.assertIn('<canvas id="canvas"', page)  # WebWindow::kCanvasSelector
        self.assertLess(page.index("var Module"), page.index(PACK_LOADER_NAME))
        self.assertLess(page.index(PACK_LOADER_NAME), page.index('"App.js"'))
        # SIMD 가 없는 브라우저는 로더 · App.js 를 붙이기 전에 안내를 받는다(빌드가 -msimd128).
        self.assertLess(page.index("WebAssembly.validate"), page.index(f'"{PACK_LOADER_NAME}"'))
        self.assertIn("0, 97, 115, 109", page)
        self.assertNotIn("{simd_probe}", page)

    def test_server_sends_isolation_headers(self) -> None:
        sent: list[tuple[str, str]] = []
        handler = IsolatedRequestHandler.__new__(IsolatedRequestHandler)
        handler.send_header = lambda key, value: sent.append((key, value))  # type: ignore[method-assign]
        handler._headers_buffer = []  # type: ignore[attr-defined]
        handler.request_version = "HTTP/1.1"
        handler.wfile = type("Sink", (), {"write": lambda self, data: None, "flush": lambda self: None})()
        handler.end_headers()
        self.assertIn(("Cross-Origin-Opener-Policy", "same-origin"), sent)
        self.assertIn(("Cross-Origin-Embedder-Policy", "require-corp"), sent)

    def test_check_page_reports_between_module_and_app(self) -> None:
        page = self._make_page(lambda folder: write_check_page(folder, "Hub", "abc123"), "check.html")
        self.assertLess(page.index("var Module"), page.index("__swcheck/"))
        self.assertLess(page.index("__swcheck/"), page.index('"App.js"'))
        self.assertIn('"abc123"', page)
        self.assertIn(PROBE_PATH, page)

    def test_evaluate_counts_errors_and_missing_reports(self) -> None:
        report = self._make_report(list_line=["O booted", AUDIO_STARTED_LINE])
        self.assertEqual([], evaluate_run("run1", report))
        report.list_line.append("E WebGPU: device lost")
        report.list_line.append("O [2027-01-02 03:00:07] [Engine] [Error] - [id:PackManager.RequiredPackDomainMissing]")
        report.exit = "abort oom"
        self.assertEqual(3, len(evaluate_run("run1", report)))
        self.assertEqual(3, len(evaluate_run("run2", RunReport())))  # 끝나지 않았다 + GPU 보고 없음 + 오디오 시작 줄 없음
        silent = self._make_report(list_line=["O booted"])
        self.assertEqual(1, len(evaluate_run("run3", silent)))  # 워클릿이 링을 당기지 않으면 진다

    def test_scenario_page_passes_arguments_and_exit_code_decides(self) -> None:
        scenario = "dev/game/automation/testbed/web/dom_input.scenario.xml"
        self.assertTrue((PROJECT_ROOT / make_scenario_path(scenario)).is_file())
        page = self._make_page(lambda folder: write_scenario_page(folder, "Hub", scenario), "check.html")
        self.assertIn(f'"-scenario={scenario}"', page)
        self.assertLess(page.index("Module.arguments"), page.index('"App.js"'))
        report = self._make_report(exit="exit 0")
        self.assertEqual([], evaluate_scenario(report))
        report.exit = "exit 13"  # 웹에서 건너뛴 시나리오는 본 것이 없다
        self.assertEqual(1, len(evaluate_scenario(report)))
        self.assertEqual(3, len(evaluate_scenario(RunReport())))

    def test_hardware_adapter_gets_no_app_page(self) -> None:
        """소프트웨어 어댑터가 아니면 앱 페이지의 주소를 받지 못한다 — 결함 있는 웹 빌드가 개발 기계의 그래픽 드라이버를 리셋시킨다."""
        hardware = {**self.software, "vendor": "nvidia", "architecture": "ampere", "isFallbackAdapter": False}
        unknown = {"gpu": True, "adapter": True}   # 대체 어댑터인지 말하지 않는 브라우저
        for adapter, allow_hardware, next_page in ((self.software, False, "check.html"), (hardware, False, ""), (unknown, False, ""), (hardware, True, "check.html")):
            report = RunReport(url="check.html", allow_hardware=allow_hardware)
            body = json.dumps(adapter).encode("utf-8")
            handler = CheckRequestHandler.__new__(CheckRequestHandler)
            handler.path, handler.headers, handler.rfile, handler.wfile = "/__swcheck/adapter", {"Content-Length": str(len(body))}, io.BytesIO(body), io.BytesIO()
            with mock.patch.object(CheckRequestHandler, "report", report), mock.patch.multiple(handler, send_response=mock.DEFAULT, send_header=mock.DEFAULT, end_headers=mock.DEFAULT, create=True):
                handler.do_POST()
            self.assertEqual(next_page, handler.wfile.getvalue().decode("utf-8"))
            self.assertEqual(next_page == "", report.done.is_set())
            self.assertEqual(next_page == "", any("hardware adapter" in failure for failure in evaluate_scenario(report)))

    def test_gpu_reset_during_the_run_fails(self) -> None:
        event = r"C:\WINDOWS\LiveKernelReports\WATCHDOG\WATCHDOG-20261204-0334.dmp C:\WINDOWS\LiveKernelReports\WATCHDOG\WATCHDOG-20270102-0251.dmp"
        list_reset = find_gpu_resets(event, "20270102-0250")
        self.assertEqual(["WATCHDOG-20270102-0251.dmp"], list_reset)   # 늦게 다시 보고된 옛 리셋은 세지 않는다
        self.assertEqual(1, len(evaluate_run("run1", self._make_report(list_line=[AUDIO_STARTED_LINE], list_reset=list_reset))))


if __name__ == "__main__":
    unittest.main()
