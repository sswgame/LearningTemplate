"""
Pack 플랫폼 검사 — 플랫폼마다 프리셋과 패키지 폴더가 정해지고, 그 플랫폼이 짓지 않는 타깃 · 백엔드는 빌드 전에 실패한다.
다른 기계에서 구운 팩(`--packs`)은 같은 커밋 · 같은 플랫폼의 서버 팩만 받아 그 폴더에서 바로 담고, 이 빌드의 굽기를 끈다.
빌드 · SDK 는 부르지 않는다(`run_cmake` 를 바꿔 인자만 본다).

실행: python -X utf8 Scripts/packaging/tests/test_package_platform.py (CTest `Scripts.PackagePlatform`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.exit_code import ExitCode  # noqa: E402
from common.git import read_head_commit  # noqa: E402
from common.host_platform import HOST  # noqa: E402
from common.project_constants import GAME_NAME  # noqa: E402
from common.project_paths import BIN_MODULE_FOLDER, BIN_THIRD_PARTY_FOLDER, get_project_root  # noqa: E402
from common.run_process import ProcessResult  # noqa: E402
from packaging import build_package  # noqa: E402
from packaging.build_package import (  # noqa: E402
    ANDROID_PLATFORM, DESKTOP_PLATFORM, MAP_TARGET_EXECUTABLE, NOTICE_FILE_NAME, WEB_PLATFORM, PackageCommand, PackageError, PackageRequest,
    find_preset, make_server_config_path, make_staging_dir, select_staged_entries, stage_package, verify_package,
)
from packaging.pack_files import BUILD_RECORD_FILE_NAME, COOK_RECORD_FILE_NAME, list_pack_name_of_game  # noqa: E402


def _write_files(staging: Path, list_relative: list[str]) -> None:
    """패키지 폴더 @p staging 에 빈 파일들을 만든다."""
    for relative in list_relative:
        path = staging / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"x")


def _make_request(platform: str, target: str = "Client", rhi: str = "") -> PackageRequest:
    return PackageRequest(target=target, rhi=rhi, output_root=Path("out"), platform=platform)


class PackagePlatformTest(unittest.TestCase):
    def test_serve_needs_web(self) -> None:
        self.assertEqual(ExitCode.USAGE_ERROR, PackageCommand.main(["--platform", ANDROID_PLATFORM, "--serve"]))

    def test_preset_and_folder_of_each_platform(self) -> None:
        root = Path("out")
        # 데스크톱은 이 호스트다 — 서버 프리셋은 호스트 OS 마다 다르다(Linux 장비는 x64 · ARM64 가 같은 프리셋을 쓴다).
        server_preset = {"Windows": "Ninja-Shipping-Server", "Linux": "Linux-Shipping-Server"}[HOST.name]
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
                        "Content/game/hub/resource/data/hub/hub.gamesettings.xml"]),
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
    """`--packs`: x64 에서 구운 팩을 ARM64 서버 장비의 패키지에 담는 길."""

    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.project_root = get_project_root()
        self.bin_dir = self.root / "Bin"
        self.pack_dir = self.root / "Received" / "Packs"
        self.list_pack = [*list_pack_name_of_game(self.project_root, GAME_NAME, include_automation=False), BUILD_RECORD_FILE_NAME]
        _write_files(self.bin_dir, [MAP_TARGET_EXECUTABLE["Server"], NOTICE_FILE_NAME, "Packs/engine/engine.pack", "Packs/engine/engine.stale.pack"])
        _write_files(self.pack_dir, self.list_pack)
        self._write_record(f"{read_head_commit(self.project_root)} {HOST.name}")
        self.list_cmake: list[list[str]] = []

    def _write_record(self, text: str) -> None:
        (self.pack_dir / COOK_RECORD_FILE_NAME).write_text(text + "\n", encoding="utf-8")

    def _package(self, *arguments: str) -> int:
        def run_cmake(cmake_arguments: list[str], **_: object) -> ProcessResult:
            self.list_cmake.append(cmake_arguments)
            return ProcessResult(return_code=0, launched=True)

        with mock.patch.object(build_package, "run_cmake", run_cmake):
            return PackageCommand.main(["--output", str(self.root / "Out"), "--bin-dir", str(self.bin_dir), *arguments])

    def test_received_packs_are_staged_from_their_folder_and_cooking_is_off(self) -> None:
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server", "--packs", str(self.pack_dir)))
        self.assertIn("-DSW_COOK_PACKS=OFF", self.list_cmake[0])
        packs = self.root / "Out" / f"{GAME_NAME}-Server" / "Packs"
        self.assertEqual(sorted(self.list_pack), sorted(path.relative_to(packs).as_posix() for path in packs.rglob("*") if path.is_file()))   # Bin/Packs 의 것 · 굽기 기록은 없다

    def test_cooking_package_turns_cooking_back_on_and_leaves_a_record(self) -> None:
        _write_files(self.bin_dir / "Packs", self.list_pack)
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server"))
        self.assertIn("-DSW_COOK_PACKS=ON", self.list_cmake[0])   # 앞서 --packs 로 끈 값이 캐시에 남지 않는다
        record = (self.root / "Out" / f"{GAME_NAME}-Server" / "Packs" / COOK_RECORD_FILE_NAME).read_text(encoding="utf-8")
        self.assertTrue(record.startswith(read_head_commit(self.project_root)) and record.endswith(f" {HOST.name}\n"), record)
        # 굽지 않은 실행은 팩의 커밋을 모르고, 클라이언트 패키지에는 굽기 기록이 없다
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Server", "--skip-build", "--skip-cook"))
        self.assertFalse((self.root / "Out" / f"{GAME_NAME}-Server" / "Packs" / COOK_RECORD_FILE_NAME).exists())
        _write_files(self.bin_dir, [MAP_TARGET_EXECUTABLE["Client"]])
        self.assertEqual(ExitCode.PASSED, self._package("--target", "Client"))
        self.assertFalse((self.root / "Out" / f"{GAME_NAME}-Client" / "Packs" / COOK_RECORD_FILE_NAME).exists())

    def test_wrong_packs_stop_before_the_build(self) -> None:
        commit = read_head_commit(self.project_root)
        for record in (f"{'0' * 40} {HOST.name}", f"{commit}+modified {HOST.name}", f"{commit} OtherPlatform"):
            with self.subTest(record=record):
                self._write_record(record)
                self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.pack_dir)))
        self._write_record(f"{commit} {HOST.name}")
        with self.subTest(case="client"):
            self.assertEqual(ExitCode.FAILURE, self._package("--target", "Client", "--packs", str(self.pack_dir)))
        with self.subTest(case="no folder"):
            self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.root / "Nothing")))
        with self.subTest(case="pack missing"):
            (self.pack_dir / self.list_pack[0]).unlink()
            self.assertEqual(ExitCode.FAILURE, self._package("--target", "Server", "--packs", str(self.pack_dir)))
        self.assertEqual([], self.list_cmake)


if __name__ == "__main__":
    unittest.main()
