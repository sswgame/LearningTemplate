"""
Pack 플랫폼 검사 — 플랫폼마다 프리셋과 패키지 폴더가 정해지고, 그 플랫폼이 짓지 않는 타깃 · 백엔드는 빌드 전에 실패한다.
다른 기계에서 구운 팩(`--packs`)은 같은 커밋 · 같은 플랫폼에서 구운 그대로인 서버 팩만 받아 그 폴더에서 바로 담고, 이 빌드의 굽기를 끈다.
빌드 · SDK 는 부르지 않는다(`run_cmake` 를 바꿔 인자만 본다).

실행: python -X utf8 Scripts/packaging/tests/test_package_platform.py (CTest `Scripts.PackagePlatform`).
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.run_process import ExitCode, ProcessResult  # noqa: E402
from common.git import read_head_commit  # noqa: E402
from common.host_platform import HOST  # noqa: E402
from common.project_constants import GAME_NAME  # noqa: E402
from common.project_paths import BIN_MODULE_FOLDER, BIN_THIRD_PARTY_FOLDER, get_project_root  # noqa: E402
from packaging import build_package  # noqa: E402
from packaging.build_package import (  # noqa: E402
    ANDROID_PLATFORM, DESKTOP_PLATFORM, MAP_TARGET_EXECUTABLE, WEB_PLATFORM, PackageCommand, PackageError, PackageRequest,
    find_preset, make_server_config_path, make_staging_dir, select_staged_entries, stage_package, verify_package,
)
from assets.pack_files import BUILD_RECORD_FILE_NAME, COOK_RECORD_FILE_NAME, NOTICE_FILE_NAME, list_pack_name_of_game  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
