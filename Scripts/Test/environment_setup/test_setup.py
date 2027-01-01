"""
Scripts/Test/environment_setup/test_setup.py

개발 PC 설치(`setup` — 도구 탐색 · 받기 · git 훅)와 커밋 메시지 양식 검사 — Ninja 판, LLVM 판, RenderDoc, 매니페스트 도구 경로, 플랫폼 SDK, vcpkg 커밋 · 설치 정책, 훅 설치, commit-msg.

실행: python -X utf8 Scripts/Test/environment_setup/test_setup.py (CTest `Scripts.Setup`).
"""

from __future__ import annotations

import contextlib
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import HOOK_GIT_ENVIRONMENT, tool_download  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.project_constants import KEY_LLVM_VERSION  # noqa: E402
from common.project_paths import get_project_root, normalize_path  # noqa: E402
from common.run_process import ProcessResult, run_process  # noqa: E402
from common.script_command import find_cmake  # noqa: E402
from environment_setup import tool_install, toolchain_detect  # noqa: E402
from environment_setup.commit_message import SAMPLE_MESSAGE, fill_header, find_problems  # noqa: E402
from environment_setup.setup import install_pre_commit_hook  # noqa: E402
from environment_setup.tool_install import is_vcpkg_executable_current, is_vcpkg_root_current, resolve_vcpkg_commit # noqa: E402
from environment_setup.toolchain_detect import expand_search_root_globs  # noqa: E402


# ------------------------------------------------------------------------------
# is_current_ninja 회귀 검사: 고정 판보다 옛 ninja(PATH · Tools · 툴체인 캐시에 남은 것)를 설치로 보지 않는다.
# ------------------------------------------------------------------------------
class CurrentNinjaTest(unittest.TestCase):
    def is_current(self, result: ProcessResult) -> bool:
        with mock.patch.object(toolchain_detect, "load_search_paths", return_value={"ninja_version": "1.13.2"}), \
                mock.patch.object(toolchain_detect, "run_process", return_value=result):
            return toolchain_detect.is_current_ninja("ninja")

    def test_only_the_pinned_version_or_newer_is_current(self) -> None:
        for output, expected in (("1.13.2\n", True), ("1.14.0\n", True), ("1.13.1\n", False), ("1.9.0\n", False), ("", False)):
            self.assertEqual(self.is_current(ProcessResult(return_code=0, stdout=output)), expected, output)

    def test_missing_executable_is_not_current(self) -> None:
        self.assertFalse(self.is_current(ProcessResult(return_code=-1, launched=False)))


# ------------------------------------------------------------------------------
# is_minimal_llvm_root 회귀 검사: 고정 판(`llvm_version`)보다 메이저가 낮은 LLVM 키트를 어느 호스트에서도 설치로 보지 않는다.
# Linux 를 빼 두었을 때 Linux 클론이 옛 키트(20)로 남아, 고정 판(23)이 받는 속성 순서를 리플렉션 파서가 거절했다. LLVM 을 띄우지 않는다(키트는 빈 파일로 흉내 낸다).
# ------------------------------------------------------------------------------
KIT_FILES = {
    True: ("bin/clang-cl.exe", "bin/llvm-lib.exe", "bin/libclang.dll", "lib/libclang.lib", "include/clang-c/Index.h"),
    False: ("bin/clang", "bin/llvm-ar", "lib/libclang.so", "include/clang-c/Index.h"),
}


class PinnedLlvmMajorTest(unittest.TestCase):
    def is_minimal(self, windows: bool, major: int) -> bool:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for name in KIT_FILES[windows]:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes(b"")
            (root / "lib" / "clang" / str(major) / "include").mkdir(parents=True)
            with mock.patch.object(tool_install, "load_search_paths", return_value={KEY_LLVM_VERSION: "23.1.7"}), \
                    mock.patch.object(tool_install, "is_windows_host", return_value=windows), \
                    mock.patch.object(tool_install, "host_machine", return_value="x86_64"), \
                    mock.patch.object(tool_install, "shared_library_names", return_value=["libclang.dll" if windows else "libclang.so"]):
                return tool_install.is_minimal_llvm_root(str(root))

    def test_every_host_requires_the_pinned_major(self) -> None:
        for windows in (True, False):
            for major, expected in ((20, False), (22, False), (23, True), (24, True)):
                with self.subTest(windows=windows, major=major):
                    self.assertEqual(self.is_minimal(windows, major), expected)


# ------------------------------------------------------------------------------
# setup_render_doc 회귀 검사 — 이미 깔린 판은 다시 받지 않고, 다른 판이나 renderdoc.dll 없는 폴더는 지우지 않고 멈추며, 압축 안에 필수 파일이 빠지면 Tools 에 옮기지 않는다.
# ------------------------------------------------------------------------------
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
        def extract(_archive: Path, staging: Path, _select: object = None) -> None:
            unpacked = staging / Path(ARCHIVE).stem
            unpacked.mkdir(parents=True)
            for name in list_file:
                (unpacked / name).write_bytes(b"")
        return mock.patch.object(tool_download, "extract_archive_safe", extract)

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


# ------------------------------------------------------------------------------
# find_manifest_tool_path 회귀 검사 — SDK mt.exe 를 고른 판 → bin 의 높은 판, 판마다 x64 → x86 차례로 찾고, 없으면 빈 문자열이다.
# ------------------------------------------------------------------------------
class ManifestToolPathTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self._root = Path(folder.name)
        self._sdk = self._root / "Kits"
        patcher = mock.patch.object(toolchain_detect, "is_windows_host", lambda: True)
        patcher.start()
        self.addCleanup(patcher.stop)

    def _touch(self, path: Path) -> str:
        return normalize_path(write_fixture_file(path))

    def _find(self, version: str = "10.0.2") -> str:
        return toolchain_detect.find_manifest_tool_path(str(self._sdk), version)

    def test_x64_before_x86(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.2" / "x86" / "mt.exe")
        expected = self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        self.assertEqual(self._find(), expected)

    def test_chosen_version_then_highest_installed(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.9" / "x64" / "mt.exe")
        self._touch(self._sdk / "bin" / "10.0.10" / "x86" / "mt.exe")
        chosen = self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        self.assertEqual(self._find(), chosen)
        self.assertEqual(self._find("10.0.5"), normalize_path(self._sdk / "bin" / "10.0.10" / "x86" / "mt.exe"))   # 10 > 9 (자연 순서)

    def test_empty_when_missing(self) -> None:
        self.assertEqual(self._find(), "")
        self.assertEqual(toolchain_detect.find_manifest_tool_path("", ""), "")

    def test_empty_on_other_host(self) -> None:
        self._touch(self._sdk / "bin" / "10.0.2" / "x64" / "mt.exe")
        with mock.patch.object(toolchain_detect, "is_windows_host", lambda: False):
            self.assertEqual(self._find(), "")


# ------------------------------------------------------------------------------
# `tool_install.PlatformSdk` 의 JDK 설치 회귀 검사: 반쯤 풀린 JDK(`bin/java` 만 있고 `lib/modules` 가 없다)를 설치로 보지 않고, 받은 압축은 빈 임시 폴더에 다 푼 뒤 옮긴다.
# 웹 · 툴 탐색의 절대 경로 글롭(Windows 드라이브 경로)도 본다. 호스트 CPU 를 x64 로 가정하지 않는지도 본다(받는 표의 열쇠 · libclang 의 멀티아치 폴더).
# ------------------------------------------------------------------------------
JDK_FOLDER = "jdk-21.0.5+11"


def _make_sdk() -> tool_install.PlatformSdk:
    """설정 파일을 읽지 않는 PlatformSdk(받기 키만 든다)."""
    sdk = object.__new__(tool_install.PlatformSdk)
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
        with mock.patch.object(tool_install, "resolve_tools_subdir", return_value=root), \
                mock.patch.object(tool_install, "tools_cache_dir", return_value=folder), \
                mock.patch.object(tool_install, "ensure_cached_download", return_value=archive):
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
        with mock.patch.object(tool_install, "load_search_paths", return_value=search), mock.patch.object(tool_install, "download_key", return_value="linux-arm64"):
            sdk = tool_install.PlatformSdk()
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
            with mock.patch.object(tool_install.shutil, "which", return_value=None):   # 이 기계의 PATH 에 있는 libclang 을 집지 않게
                with mock.patch.object(tool_install, "host_machine", return_value="aarch64"):
                    self.assertEqual(tool_install.find_lib_clang_dll_path(str(root)), library.as_posix())
                with mock.patch.object(tool_install, "host_machine", return_value="x86_64"):
                    self.assertEqual(tool_install.find_lib_clang_dll_path(str(root)), "")


# ------------------------------------------------------------------------------
# Tools/vcpkg 를 고정하는 커밋은 `vcpkg.json` 의 `builtin-baseline` 하나다 — 그 값을 그대로 돌려주고, 없거나 커밋 sha 가 아니면 멈춘다. 실행 파일의 판은 그 트리가 요구하는 태그와 견준다.
# ------------------------------------------------------------------------------
class VcpkgCommitTest(unittest.TestCase):
    def _resolve(self, manifest: dict) -> str:
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "vcpkg.json").write_text(json.dumps(manifest), encoding="utf-8")
            return resolve_vcpkg_commit(Path(folder))

    def test_baseline_is_the_commit(self) -> None:
        self.assertEqual("a" * 40, self._resolve({"builtin-baseline": "A" * 40}))

    def test_missing_or_bad_baseline_stops(self) -> None:
        for manifest in ({}, {"builtin-baseline": ""}, {"builtin-baseline": "2024.01.01"}):
            with self.assertRaises(RuntimeError, msg=repr(manifest)):
                self._resolve(manifest)

    def test_executable_must_match_the_tree(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "scripts").mkdir()
            (root / "scripts/vcpkg-tool-metadata.txt").write_text("VCPKG_TOOL_RELEASE_TAG=2026-11-30\nVCPKG_MACOS_SHA=0\n", encoding="utf-8")
            self.assertFalse(is_vcpkg_executable_current(root))   # 실행 파일이 없다
            (root / tool_install.vcpkg_file_name()).write_bytes(b"")
            for version, is_current in (("2026-11-30-43a535d1", True), ("2026-09-26-51bf87ca", False)):
                result = ProcessResult(return_code=0, stdout=f"vcpkg package management program version {version}\n", stderr="")
                with mock.patch.object(tool_install, "run_process", return_value=result):
                    self.assertEqual(is_current, is_vcpkg_executable_current(root), version)

    def test_cached_project_kit_must_be_at_the_baseline(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self.assertFalse(is_vcpkg_root_current(str(root)))   # vcpkg 트리가 아니다
            write_fixture_file(root / "scripts/buildsystems/vcpkg.cmake")
            run_fixture_git(root, "init", "-q")
            run_fixture_git(root, "add", ".")
            run_fixture_git(root, "commit", "-q", "-m", "tree")
            head = run_fixture_git(root, "rev-parse", "HEAD").strip()
            for tools_dir, baseline, is_current in ((root, head, True), (root, "a" * 40, False), (root / "other", "a" * 40, True)):
                with mock.patch.object(tool_install, "resolve_tools_subdir", return_value=tools_dir), \
                        mock.patch.object(tool_install, "resolve_vcpkg_commit", return_value=baseline):
                    self.assertEqual(is_current, is_vcpkg_root_current(str(root)), (tools_dir, baseline))


# ------------------------------------------------------------------------------
# vcpkg 설치 보호 검사 — 사용자가 끈 설치와 소스 트리 밖 설치 폴더는 읽기 전용이고, 소스 트리 안 설치 폴더만 설치할 수 있다
# (cmake/Toolchain/VcpkgInstallPolicy.cmake 를 `cmake -P` 로 부른다). 게이트 전체(Vcpkg.cmake)는 빈 캐시로 한 번 읽어 본다.
# ------------------------------------------------------------------------------
ROOT = get_project_root()

POLICY_FILE = ROOT / "cmake/Toolchain/VcpkgInstallPolicy.cmake"


def _read_probe(script: Path) -> list[str]:
    """`cmake -P` 가 0 으로 끝나야 하는 탐침의 stderr 줄(`message(NOTICE …)` 가 stderr 에 나온다)."""
    result = run_process([find_cmake(), "-P", script])
    if result.succeeded is False:
        raise AssertionError(f"cmake -P failed ({result.return_code}):\n{result.stderr}")
    return result.stderr.splitlines()


def _read_only_reason(source_dir: Path, installed_dir: str, user_install: str) -> str:
    with tempfile.TemporaryDirectory() as folder:
        script = Path(folder) / "Probe.cmake"
        script.write_text(
            f'include("{POLICY_FILE.as_posix()}")\n'
            f'sw_get_vcpkg_install_read_only_reason("{source_dir.as_posix()}" "{installed_dir}" "{user_install}" reason)\n'
            'message(NOTICE "REASON=[${reason}]")\n',
            encoding="utf-8",
        )
        lines = _read_probe(script)
    line = next(text for text in lines if text.startswith("REASON=["))
    return line[len("REASON=[") : -1]


def _parse_install_plan(output: str) -> tuple[str, str]:
    """`sw_parse_vcpkg_install_plan` 이 읽은 (지울, 지을) 포트 목록 — CMake 리스트 글 그대로."""
    with tempfile.TemporaryDirectory() as folder:
        plan = Path(folder) / "plan.txt"
        plan.write_bytes(output.encode("utf-8"))
        script = Path(folder) / "Probe.cmake"
        script.write_text(
            f'include("{POLICY_FILE.as_posix()}")\n'
            f'file(READ "{plan.as_posix()}" output)\n'
            'sw_parse_vcpkg_install_plan("${output}" remove build)\n'
            'message(NOTICE "REMOVE=[${remove}]")\n'
            'message(NOTICE "BUILD=[${build}]")\n',
            encoding="utf-8",
        )
        lines = _read_probe(script)
    remove = next(text for text in lines if text.startswith("REMOVE=["))
    build = next(text for text in lines if text.startswith("BUILD=["))
    return remove[len("REMOVE=[") : -1], build[len("BUILD=[") : -1]


def _overlay_hash(source_dir: Path) -> str:
    with tempfile.TemporaryDirectory() as folder:
        script = Path(folder) / "Probe.cmake"
        script.write_text(
            f'include("{POLICY_FILE.as_posix()}")\n'
            f'sw_hash_vcpkg_overlay_ports("{source_dir.as_posix()}" hash)\n'
            'message(NOTICE "HASH=[${hash}]")\n',
            encoding="utf-8",
        )
        lines = _read_probe(script)
    line = next(text for text in lines if text.startswith("HASH=["))
    return line[len("HASH=[") : -1]


class VcpkgOverlayHashTest(unittest.TestCase):
    def test_every_port_file_changes_the_hash(self) -> None:
        # 예전에는 portfile · vcpkg.json · *.patch 만 세어, 래퍼 · *.diff 를 고쳐도 설치를 건너뛰었다.
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder)
            port = source / "ThirdParty/zlib/vcpkg-port/zlib"
            (port / "windows").mkdir(parents=True)
            list_file = [port / name for name in ("portfile.cmake", "vcpkg.json", "a.patch", "a.diff", "vcpkg-cmake-wrapper.cmake", "usage", "windows/b.diff")]
            for path in list_file:
                path.write_bytes(b"one\n")
            last = _overlay_hash(source)
            for path in list_file:
                with self.subTest(file=path.name):
                    path.write_bytes(b"two\n")
                    changed = _overlay_hash(source)
                    self.assertNotEqual(last, changed)
                    last = changed
            (port / "usage").rename(port / "usage.txt")
            self.assertNotEqual(last, _overlay_hash(source))

    def test_line_endings_do_not_change_the_hash(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            portfile = Path(folder) / "ThirdParty/zlib/vcpkg-port/zlib/portfile.cmake"
            portfile.parent.mkdir(parents=True)
            portfile.write_bytes(b"one\ntwo\n")
            lf_hash = _overlay_hash(Path(folder))
            portfile.write_bytes(b"one\r\ntwo\r\n")
            self.assertEqual(lf_hash, _overlay_hash(Path(folder)))


class VcpkgEmptyCacheTest(unittest.TestCase):
    def test_empty_cache_decides_every_input(self) -> None:
        # 게이트의 값(트리플릿 · 오버레이)을 정하는 절이 통째로 지워져도 캐시가 찬 빌드 폴더는 옛 값으로 구성된다 — 빈 캐시에서만 드러난다.
        with tempfile.TemporaryDirectory() as folder:
            # DetectToolchain 이 include 하는 ToolchainVars.cmake 자리 — setup 이 적은 도구 경로를 가짜 파일로 준다(Vcpkg.cmake 는 스스로 찾지 않는다).
            fake = Path(folder) / "tools"
            for relative in ("vcpkg/scripts/buildsystems/vcpkg.cmake", "mt.exe", *(f"LLVM/bin/{tool}.exe" for tool in ("clang-cl", "lld-link", "llvm-lib", "llvm-rc"))):
                (fake / relative).parent.mkdir(parents=True, exist_ok=True)
                (fake / relative).write_bytes(b"")
            script = Path(folder) / "Probe.cmake"
            script.write_text(
                f'set(CMAKE_BINARY_DIR "{Path(folder).as_posix()}")\n'
                f'set(SW_VCPKG_ROOT "{(fake / "vcpkg").as_posix()}")\n'
                f'set(SW_TOOLCHAIN_VCPKG_ROOT "{(fake / "vcpkg").as_posix()}")\n'
                f'set(SW_TOOLCHAIN_LLVM_PATH "{(fake / "LLVM").as_posix()}")\n'
                f'set(SW_TOOLCHAIN_MANIFEST_TOOL_PATH "{(fake / "mt.exe").as_posix()}")\n'
                f'set(VCPKG_INSTALLED_DIR "{ROOT.as_posix()}/build/vcpkg_installed_absent")\n'
                'foreach(name IN ITEMS add_library target_compile_definitions)\nfunction(${name})\nendfunction()\nendforeach()\n'  # 스크립트 모드에 없는 타깃 명령
                f'include("{(POLICY_FILE.parent / "Vcpkg.cmake").as_posix()}")\n'
                "foreach(name IN ITEMS VCPKG_TARGET_TRIPLET VCPKG_HOST_TRIPLET VCPKG_OVERLAY_TRIPLETS VCPKG_OVERLAY_PORTS)\n"
                'message(NOTICE "${name}=[${${name}}]")\n'
                "endforeach()\n",
                encoding="utf-8",
            )
            result = run_process([find_cmake(), "-P", script], cwd=ROOT)
            self.assertEqual(result.return_code, 0, result.stderr)
            values = dict(text[:-1].split("=[", 1) for text in result.stderr.splitlines() if "=[" in text)
            triplet_dir = Path(values["VCPKG_OVERLAY_TRIPLETS"])
            self.assertNotEqual(values["VCPKG_HOST_TRIPLET"], "")
            self.assertTrue((triplet_dir / f"{values['VCPKG_TARGET_TRIPLET']}.cmake").is_file())
        overlay_ports = {Path(text) for text in values["VCPKG_OVERLAY_PORTS"].split(";")}
        self.assertEqual(overlay_ports, set(ROOT.glob("ThirdParty/*/vcpkg-port")))


class VcpkgInstallPlanTest(unittest.TestCase):
    def test_cross_configure_plans_without_empty_host_triplet(self) -> None:
        # 웹 · Android 프리셋은 대상 triplet 만 정한다 — 빈 `--host-triplet=` 을 주면 vcpkg 가 계획을 거절해, 포트 하나라도 바뀐 뒤의 재구성이 모두 멈췄다(2027-01-01).
        text = (POLICY_FILE.parent / "Vcpkg.cmake").read_text(encoding="utf-8")
        begin = text.index("function(sw_plan_vcpkg_manifest_install_internal")
        function = text[begin:text.index("endfunction()", begin)] + "endfunction()\n"
        for host, expected in (("", []), ("x64-windows", ["--host-triplet=x64-windows"])):
            with self.subTest(host=host), tempfile.TemporaryDirectory() as folder:
                for name in ("vcpkg", "vcpkg.exe"):
                    (Path(folder) / name).write_bytes(b"")
                script = Path(folder) / "Probe.cmake"
                script.write_text(
                    f'set(SW_VCPKG_ROOT "{Path(folder).as_posix()}")\nset(VCPKG_TARGET_TRIPLET wasm32-emscripten-pthread)\nset(VCPKG_HOST_TRIPLET "{host}")\n'
                    "function(sw_parse_vcpkg_install_plan)\nendfunction()\n"
                    'function(execute_process)\nforeach(argument IN LISTS ARGN)\nmessage(NOTICE "${argument}")\nendforeach()\nset(result 0 PARENT_SCOPE)\nendfunction()\n'
                    f"{function}sw_plan_vcpkg_manifest_install_internal(remove build)\n",
                    encoding="utf-8",
                )
                result = run_process([find_cmake(), "-P", script], cwd=ROOT)
                self.assertEqual(result.return_code, 0, result.stderr)
                self.assertIn("--triplet=wasm32-emscripten-pthread", result.stderr)
                self.assertEqual([line for line in result.stderr.splitlines() if line.startswith("--host-triplet")], expected)

    def test_sections(self) -> None:
        output = (
            "Computing installation plan...\n"
            "The following packages will be removed:\n"
            "    oldport:x64-windows@1.0\n"
            "The following packages will be built and installed:\n"
            "  * zlib:x64-windows@1.3.1 -- C:/overlay/zlib\n"
            "    mimalloc:x64-windows@2.1.7\n"
            "The following packages are already installed:\n"
            "    fmt:x64-windows@11.0.2\n"
            "Additional packages (*) will be modified to complete this operation.\n"
        )
        self.assertEqual(_parse_install_plan(output), ("oldport", "zlib;mimalloc"))

    def test_nothing_to_do(self) -> None:
        output = "Computing installation plan...\nAll requested packages are currently installed.\n"
        self.assertEqual(_parse_install_plan(output), ("", ""))

    def test_crlf_and_feature_list(self) -> None:
        # 기능 목록의 `;` 가 CMake 리스트를 쪼개지 않는다(`,` 로 바꿔 읽는다).
        output = "The following packages will be rebuilt:\r\n    imgui[core;docking-experimental]:x64-windows@1.91\r\n"
        self.assertEqual(_parse_install_plan(output), ("", "imgui[core,docking-experimental]"))


class VcpkgInstallPolicyTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.root = Path(self._folder.name)
        self.source = self.root / "Worktree"
        (self.source / "build/vcpkg_installed").mkdir(parents=True)
        (self.root / "Main/build/vcpkg_installed").mkdir(parents=True)

    def tearDown(self) -> None:
        self._folder.cleanup()

    def test_inside_source_tree_may_install(self) -> None:
        self.assertEqual(_read_only_reason(self.source, (self.source / "build/vcpkg_installed").as_posix(), ""), "")

    def test_relative_inside_may_install(self) -> None:
        self.assertEqual(_read_only_reason(self.source, "build/vcpkg_installed", "ON"), "")

    def test_user_off_is_read_only(self) -> None:
        reason = _read_only_reason(self.source, (self.source / "build/vcpkg_installed").as_posix(), "OFF")
        self.assertIn("VCPKG_MANIFEST_INSTALL=OFF", reason)

    def test_other_tree_is_read_only(self) -> None:
        # 2026-11-10 의 사고 — 워크트리 구성이 본 트리 설치 폴더를 가리켰다.
        reason = _read_only_reason(self.source, (self.root / "Main/build/vcpkg_installed").as_posix(), "")
        self.assertIn("outside the source tree", reason)

    def test_dot_dot_escape_is_read_only(self) -> None:
        reason = _read_only_reason(self.source, (self.source / "../Main/build/vcpkg_installed").as_posix(), "ON")
        self.assertIn("outside the source tree", reason)

    def test_sibling_with_same_prefix_is_read_only(self) -> None:
        sibling = self.root / "Worktree2/build/vcpkg_installed"
        sibling.mkdir(parents=True)
        self.assertIn("outside the source tree", _read_only_reason(self.source, sibling.as_posix(), ""))


# ------------------------------------------------------------------------------
# git 훅 설치(`setup.py`) 회귀 검사: 워크트리(`.git` 이 파일이다)에서 돌린 setup 도 공통 .git 의 hooks 에 훅을 깔고, git 밖 폴더는 깔지 않는다.
# ------------------------------------------------------------------------------
HOOK_NAMES = ("pre-commit", "pre-merge-commit", "commit-msg", "pre-push", "post-checkout")


class GitHooksTest(unittest.TestCase):
    def test_worktree_hooks_go_to_the_common_hooks_folder(self) -> None:
        with tempfile.TemporaryDirectory() as name, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):   # 커밋 훅 안에서 돌아도 임시 저장소를 본다
            main = Path(name) / "main"
            main.mkdir()

            run_fixture_git(main, "init", "-q", "-b", "main")
            write_fixture_file(main / "a.txt", "a\n")
            run_fixture_git(main, "add", ".")
            run_fixture_git(main, "commit", "-qm", "base")
            worktree = Path(name) / "wt"
            run_fixture_git(main, "worktree", "add", "-q", "-b", "side", str(worktree))
            self.assertTrue((worktree / ".git").is_file())
            self.assertTrue(install_pre_commit_hook(worktree))
            for hook in HOOK_NAMES:
                with self.subTest(hook=hook):
                    self.assertTrue((main / ".git" / "hooks" / hook).is_file())
            self.assertFalse(install_pre_commit_hook(Path(name) / "outside"))


# ------------------------------------------------------------------------------
# commit_message 회귀 검사 — 커밋 메시지는 첫 줄 요약 + `작업자:` 머리 + `원인:` → `조치:` → `결과:` → `같은 결함:` 네 목록 단락(병합 · 되돌리기 예외),
# `일시:` · `위치:` 는 훅이 git 에서 채운다.
# ------------------------------------------------------------------------------
SCRIPTS_ENTRY = Path(__file__).resolve().parents[3] / "Scripts"


def _make_message(*, subject: str = "HZB 전이를 그래프로 옮긴다", worker: str = "작업자: 메인 세션", cause: str = "원인:\n- 손 전이였다.",
                 action: str = "조치:\n- 손 전이를 지웠다.", result: str = "결과:\n- 레벨 콜백이 낸다.", sweep: str = "같은 결함:\n- 0 곳") -> str:
    return "\n".join([subject, "", worker, "", *(part for part in (cause, action, result, sweep) if part), "", "Co-Authored-By: x <x@y>", ""])


class CommitMessageTest(unittest.TestCase):
    def assert_reported(self, message: str, reason: str) -> None:
        problems = find_problems(message)
        self.assertTrue(any(reason in problem for problem in problems), f"{reason!r} 가 없다: {problems} <- {message!r}")

    def test_the_canonical_sample_passes(self) -> None:
        self.assertEqual([], find_problems(SAMPLE_MESSAGE))
        self.assertEqual([], find_problems(_make_message()))

    def test_continuation_blank_lines_trailers_and_comments_pass(self) -> None:
        message = _make_message(cause="원인:\n- 하나\n  이어지는 줄\n", sweep="같은 결함:\n- 해당 없음(기능 추가)\n\nNEXT: 서버 끝")
        self.assertEqual([], find_problems(message + "# 원인: 주석\n# ------------------------ >8 ------------------------\ndiff --git a/x b/x\n+긴 문단\n"))

    def test_a_long_paragraph_is_reported(self) -> None:
        self.assert_reported(_make_message(cause="원인: 손 전이라 그래프가 상태를 몰랐다."), "홀로")
        self.assert_reported(_make_message(cause="원인:\n손 전이라 그래프가 상태를 몰랐다."), "목록만")
        self.assert_reported(_make_message(cause="원인:\n- " + "가" * 99), "100 자")
        self.assert_reported(_make_message(cause="원인:\n- 하나\n  " + "가" * 99), "100 자")
        self.assertEqual([], find_problems(_make_message(cause="원인:\n- " + "가" * 98)))

    def test_the_subject_is_short_and_alone(self) -> None:
        self.assertEqual([], find_problems(_make_message(subject="가" * 72)))
        self.assert_reported(_make_message(subject="가" * 73), "72 자")
        self.assert_reported("요약\n" + _make_message().partition("\n\n")[2], "빈 줄")

    def test_the_worker_is_required(self) -> None:
        for worker in ("", "작업자:", "작업자: a\n작업자: b"):
            self.assert_reported(_make_message(worker=worker), "`작업자:")
        self.assert_reported(_make_message(worker="작업자: a\n머리에 적은 문장"), "머리는")

    def test_missing_section_is_reported(self) -> None:
        self.assert_reported(_make_message(sweep=""), "`같은 결함:`")

    def test_sweep_without_count_is_reported(self) -> None:
        self.assert_reported(_make_message(sweep="같은 결함:\n- 다른 곳도 봤다"), "검색한 수")

    def test_unchecked_sweep_is_reported(self) -> None:
        for sweep in ("같은 결함:\n- 다른 곳에도 있을 수 있다. 3 곳", "같은 결함:\n- 0 곳\n- 나머지는 확인하지 못했다"):
            self.assert_reported(_make_message(sweep=sweep), "있을 수 있다")

    def test_subject_only_is_reported(self) -> None:
        self.assert_reported("요약만 있다\n", "없는 단락")

    def test_wrong_order_is_reported(self) -> None:
        self.assert_reported(_make_message(cause="조치:\n- b", action="원인:\n- a"), "차례")

    def test_empty_section_is_reported(self) -> None:
        self.assert_reported(_make_message(cause="원인:"), "빈 단락")

    def test_duplicated_section_is_reported(self) -> None:
        self.assert_reported(_make_message(cause="원인:\n- a\n원인:\n- a2"), "두 번")

    def test_the_header_is_the_same_after_a_second_fill(self) -> None:
        written = _make_message(worker="작업자: 메인 세션\n위치: 손으로 적음\n일시: 어제")
        filled = fill_header(written, "2027-01-02 14:30", "w-x · Scripts/")
        self.assertEqual(filled, fill_header(filled, "2027-01-02 14:30", "w-x · Scripts/"))
        self.assertTrue(filled.startswith("HZB 전이를 그래프로 옮긴다\n\n작업자: 메인 세션\n일시: 2027-01-02 14:30\n위치: w-x · Scripts/\n\n원인:\n"), filled)
        self.assertNotIn("손으로", filled)
        self.assertNotIn("어제", filled)
        self.assertEqual(filled, fill_header(_make_message(), "2027-01-02 14:30", "w-x · Scripts/"))

    def test_merge_and_revert_are_exempt(self) -> None:
        for subject in ("Merge branch 'w-x'", "Revert \"y\"", "fixup! z", "squash! z"):
            self.assertEqual([], find_problems(subject + "\n"), subject)

    def test_empty_message_is_reported(self) -> None:
        self.assertEqual(["첫 줄(요약)이 비었다"], find_problems("\n\n# 주석\n"))

    def test_hook_entry_checks_from_another_repository(self) -> None:
        """훅은 다른 작업 폴더에서 `<python> <저장소>/Scripts commit-message <파일>` 로 부른다. 맞는 글은 0, 틀린 글은 1 로 끝난다."""
        with tempfile.TemporaryDirectory() as name, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            repository = Path(name) / "repo"
            repository.mkdir()
            run_git_or_raise(["init", "-q"], cwd=repository)
            for key, value in (("user.name", "t"), ("user.email", "t@localhost")):   # 일시는 저자 신원(`git var`)에서 읽는다
                run_git_or_raise(["config", key, value], cwd=repository)
            message = Path(name) / "message.txt"
            for text, code in ((_make_message(), 0), ("요약만 있다\n", 1)):
                with self.subTest(code=code):
                    message.write_text(text, encoding="utf-8")
                    result = run_process([sys.executable, "-X", "utf8", SCRIPTS_ENTRY, "commit-message", message], cwd=repository)
                    self.assertEqual(result.return_code, code, result.stdout + result.stderr)

    def test_the_hook_fills_when_and_where_and_rewrites_keep_the_date(self) -> None:
        """진짜 commit-msg 훅으로 커밋 · amend · 충돌 난 cherry-pick · rebase 를 돌린다 — 일시는 저자 시각 그대로이고 머리 줄은 하나씩이다."""
        with tempfile.TemporaryDirectory() as name, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(name)

            def git(*arguments: str, check: bool = True) -> str:
                return run_fixture_git(root, *arguments, check=check)

            def commit_file(path: str, text: str, *arguments: str) -> None:
                write_fixture_file(root / path, text)
                git("add", path)
                git("commit", "-q", *arguments)

            def header() -> list[str]:
                message = git("log", "-1", "--format=%B")
                self.assertEqual((message.count("일시:"), message.count("위치:")), (1, 1), message)
                return [line for line in message.splitlines() if line.startswith(("일시:", "위치:"))]

            git("init", "-q", "-b", "main")
            for key, value in (("user.name", "t"), ("user.email", "t@localhost"), ("core.autocrlf", "false"), ("core.hooksPath", ".git/hooks"),
                               ("core.editor", "true"), ("commit.gpgsign", "false")):
                git("config", key, value)
            commit_file("base.txt", "base\n", "-m", "Merge 예외 꼴의 첫 커밋")
            hook = write_fixture_file(root / ".git/hooks/commit-msg",
                                      f'#!/bin/sh\n"{Path(sys.executable).as_posix()}" -X utf8 "{SCRIPTS_ENTRY.as_posix()}" commit-message "$1"\n')
            hook.chmod(0o755)

            git("checkout", "-q", "-b", "w-side")
            write_fixture_file(root / "Source/a.txt", "a\n")
            git("add", "Source")
            commit_file("base.txt", "side\n", "-m", _make_message(), "--date=2027-01-02T14:30:00+0900")
            self.assertEqual(header(), ["일시: 2027-01-02 14:30", "위치: w-side · Source/, base.txt"])

            git("commit", "-q", "--amend", "--no-edit")
            self.assertEqual(header(), ["일시: 2027-01-02 14:30", "위치: w-side · Source/, base.txt"])
            commit_file("docs/b.txt", "b\n", "--amend", "--no-edit")
            self.assertEqual(header(), ["일시: 2027-01-02 14:30", "위치: w-side · Source/, base.txt, docs/"])

            git("checkout", "-q", "main")
            commit_file("base.txt", "main\n", "-m", "Merge 예외 꼴의 main 커밋")
            git("checkout", "-q", "-b", "w-pick")
            git("cherry-pick", "w-side", check=False)
            write_fixture_file(root / "base.txt", "resolved\n")
            git("add", "base.txt")
            git("cherry-pick", "--continue")
            self.assertEqual(header(), ["일시: 2027-01-02 14:30", "위치: w-pick · Source/, base.txt, docs/"])

            git("checkout", "-q", "w-side")
            git("rebase", "main", check=False)
            write_fixture_file(root / "base.txt", "resolved\n")
            git("add", "base.txt")
            git("rebase", "--continue")
            self.assertEqual(header(), ["일시: 2027-01-02 14:30", "위치: w-side · Source/, base.txt, docs/"])

            git("checkout", "-q", "--detach")   # 갈래가 없을 때(rebase 중)는 적혀 있던 갈래를 둔다
            git("commit", "-q", "--amend", "--no-edit")
            self.assertEqual(header(), ["일시: 2027-01-02 14:30", "위치: w-side · Source/, base.txt, docs/"])


if __name__ == "__main__":
    unittest.main()
