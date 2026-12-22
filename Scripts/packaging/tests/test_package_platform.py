"""
Pack 플랫폼 검사 — 플랫폼마다 프리셋과 패키지 폴더가 정해지고, 그 플랫폼이 짓지 않는 타깃 · 백엔드는 빌드 전에 실패한다.
빌드 · SDK 는 부르지 않는다.

실행: python -X utf8 Scripts/packaging/tests/test_package_platform.py (CTest `Scripts.PackagePlatform`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.exit_code import ExitCode  # noqa: E402
from common.host_platform import HOST  # noqa: E402
from common.project_paths import BIN_CODE_IMAGE_FOLDER, BIN_MODULE_FOLDER, BIN_THIRD_PARTY_FOLDER  # noqa: E402
from packaging.build_package import (  # noqa: E402
    ANDROID_PLATFORM, DESKTOP_PLATFORM, MAP_TARGET_CODE_IMAGE, MAP_TARGET_EXECUTABLE, NOTICE_FILE_NAME, WEB_PLATFORM, PackageCommand, PackageError, PackageRequest,
    find_preset, make_server_config_path, make_staging_dir, select_staged_entries, stage_package, verify_package,
)


def write_files(staging: Path, list_relative: list[str]) -> None:
    """패키지 폴더 @p staging 에 빈 파일들을 만든다."""
    for relative in list_relative:
        path = staging / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"x")


def make_request(platform: str, target: str = "Client", rhi: str = "") -> PackageRequest:
    return PackageRequest(target=target, rhi=rhi, output_root=Path("out"), platform=platform)


class PackagePlatformTest(unittest.TestCase):
    def test_serve_needs_web(self) -> None:
        self.assertEqual(ExitCode.USAGE_ERROR, PackageCommand.main(["--platform", ANDROID_PLATFORM, "--serve"]))

    def test_preset_and_folder_of_each_platform(self) -> None:
        root = Path("out")
        self.assertEqual("Ninja-Shipping-Server", find_preset(make_request(DESKTOP_PLATFORM, "Server")))
        self.assertEqual(root / "Hub-Server", make_staging_dir(make_request(DESKTOP_PLATFORM, "Server"), root))
        self.assertEqual("Web-Shipping", find_preset(make_request(WEB_PLATFORM)))
        self.assertEqual(root / "Hub-Web", make_staging_dir(make_request(WEB_PLATFORM), root))
        self.assertEqual("Android-Shipping", find_preset(make_request(ANDROID_PLATFORM)))
        self.assertEqual(root / "Hub-Android", make_staging_dir(make_request(ANDROID_PLATFORM), root))

    def test_unsupported_target_or_backend_stops(self) -> None:
        for platform in (WEB_PLATFORM, ANDROID_PLATFORM):
            with self.assertRaises(PackageError):
                find_preset(make_request(platform, "Server"))
            with self.assertRaises(PackageError):
                find_preset(make_request(platform, rhi="Vulkan"))

    def test_platform_tool_failure_is_a_package_error(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            request = make_request(WEB_PLATFORM)
            with self.assertRaises(PackageError) as context:
                stage_package(request, root, root / "build" / "Bin", root / "out")
            self.assertIn("App.js", str(context.exception))

    def test_verify_looks_for_the_platform_package(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            staging = Path(folder)
            with self.assertRaises(PackageError):
                verify_package(make_request(WEB_PLATFORM), staging)
            (staging / "index.html").write_text("<html/>", encoding="utf-8")
            verify_package(make_request(WEB_PLATFORM), staging)
            with self.assertRaises(PackageError):
                verify_package(make_request(ANDROID_PLATFORM), staging)
            (staging / "hub.apk").write_bytes(b"apk")
            verify_package(make_request(ANDROID_PLATFORM), staging)

    def test_desktop_package_holds_only_listed_files(self) -> None:
        """데스크톱 패키지는 허용 목록 밖의 파일(팩 밖 JSON · 설정 · 다른 타깃 실행 파일 · 쿠킹 전용 라이브러리 · 소스 모드)을 담으면 실패한다."""
        server_config = make_server_config_path().as_posix()
        library = HOST.shared_library_suffix
        # Windows 실행 파일은 부트스트랩이라 코드 이미지(`Modules/Engine/AppMain.dll`)가 있어야 한다. 다른 플랫폼은 표가 비어 있다.
        list_client_code = [f"{BIN_CODE_IMAGE_FOLDER}/{MAP_TARGET_CODE_IMAGE['Client']}"] if "Client" in MAP_TARGET_CODE_IMAGE else []
        list_server_code = [f"{BIN_CODE_IMAGE_FOLDER}/{MAP_TARGET_CODE_IMAGE['Server']}"] if "Server" in MAP_TARGET_CODE_IMAGE else []
        map_case = {
            "Client": ([MAP_TARGET_EXECUTABLE["Client"], *list_client_code, NOTICE_FILE_NAME, f"{BIN_THIRD_PARTY_FOLDER}/zlib1{library}", "Packs/engine/engine.pack",
                        "Packs/game/game_hub.0.pack", "Packs/chunks/game_hub.map_a.0.pack", "Packs/base.packbuild", "Mods/demo_lantern/mod.xml",
                        "Mods/demo_lantern/content.pack"],
                       ["Config/Engine/EngineConfig.json", "ClientOnlyTypes.json", server_config, MAP_TARGET_EXECUTABLE["Server"], f"{BIN_THIRD_PARTY_FOLDER}/dxcompiler{library}",
                        f"zlib1{library}", f"{BIN_CODE_IMAGE_FOLDER}/Engine{library}", f"{BIN_CODE_IMAGE_FOLDER}/ServerMain{library}",
                        f"{BIN_MODULE_FOLDER}/AppMain{library}",
                        "Mods/demo_lantern/content/lantern.prefab.xml", "Packs/base.packbuild.xml", "Packs/engine.pack", "Packs/engine.packchunks", "Packs/other/a.pack",
                        "Packs/chunks/game_hub.packchunks", "Packs/patch_2.packpatch",
                        "Content/game/hub/data/gamesettings.xml"]),
            "Server": ([MAP_TARGET_EXECUTABLE["Server"], *list_server_code, server_config, "Packs/engine/engine.pack"],
                       ["Config/Server/Online/Hub.online.json", MAP_TARGET_EXECUTABLE["Client"], f"{BIN_CODE_IMAGE_FOLDER}/AppMain{library}"]),
        }
        for target, (list_allowed, list_leaked) in map_case.items():
            with tempfile.TemporaryDirectory() as folder:
                staging = Path(folder)
                write_files(staging, list_allowed)
                verify_package(make_request(DESKTOP_PLATFORM, target), staging)
                for leaked in list_leaked:
                    with self.subTest(target=target, leaked=leaked):
                        write_files(staging, [leaked])
                        with self.assertRaises(PackageError) as context:
                            verify_package(make_request(DESKTOP_PLATFORM, target), staging)
                        self.assertIn(leaked, str(context.exception))
                        (staging / leaked).unlink()

    def test_staged_entries_keep_the_bin_layout(self) -> None:
        """스테이징은 실행 파일 · 그 타깃의 코드 이미지 · 쿠킹 전용이 아닌 `ThirdParty/` 라이브러리만 고르고, 다른 모듈 · 맨 위 DLL(옛 배치)은 고르지 않는다."""
        library = HOST.shared_library_suffix
        with tempfile.TemporaryDirectory() as folder:
            bin_dir = Path(folder)
            list_code = [f"{BIN_CODE_IMAGE_FOLDER}/{MAP_TARGET_CODE_IMAGE['Client']}"] if "Client" in MAP_TARGET_CODE_IMAGE else []
            write_files(bin_dir, [MAP_TARGET_EXECUTABLE["Client"], *list_code, f"{BIN_CODE_IMAGE_FOLDER}/Engine{library}",
                                  f"{BIN_MODULE_FOLDER}/Game/Game_Voxel{library}", f"{BIN_THIRD_PARTY_FOLDER}/zlib1{library}",
                                  f"{BIN_THIRD_PARTY_FOLDER}/dxcompiler{library}", f"stale{library}", NOTICE_FILE_NAME])
            list_relative = [path.relative_to(bin_dir).as_posix() for path in select_staged_entries(bin_dir, "Client")]
            self.assertEqual([MAP_TARGET_EXECUTABLE["Client"], *list_code, f"{BIN_THIRD_PARTY_FOLDER}/zlib1{library}", NOTICE_FILE_NAME], list_relative)

    def test_stage_without_packs_fails_before_touching_the_package(self) -> None:
        """팩 폴더가 없는 Bin 은 옛 패키지를 지우기 전에 멈춘다(팩 없는 배포본은 뜨지 못한다)."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "Bin"
            bin_dir.mkdir()
            staging = root / "Out" / "Hub-Client"
            write_files(staging, ["previous.txt"])
            with self.assertRaises(PackageError) as context:
                stage_package(make_request(DESKTOP_PLATFORM), root, bin_dir, staging)
            self.assertIn("Packs", str(context.exception))
            self.assertTrue((staging / "previous.txt").is_file())


if __name__ == "__main__":
    unittest.main()
