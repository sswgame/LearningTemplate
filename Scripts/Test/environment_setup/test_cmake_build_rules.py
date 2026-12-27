"""
Scripts/Test/environment_setup/test_cmake_build_rules.py

CMake 빌드 규칙 함수를 `cmake -P` 로 불러 보는 검사 — 플랫폼 폴더 · 소스 폴더 표 · 유니티 묶음 · 옵션 · 링크 풀 · 메모리 백엔드 · 대상 플랫폼 · Shipping 링크 검사와 Ninja 빌드 기록.

실행: python -X utf8 Scripts/Test/environment_setup/test_cmake_build_rules.py (CTest `Scripts.CmakeBuildRules`).
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import project_constants  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.host_platform import list_platform_folders  # noqa: E402
from common.key_tables import COOK_CONTRACT_CONFIG_RELATIVE, CookContractConfig  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import run_process  # noqa: E402
from common.script_command import find_cmake  # noqa: E402
from generators import cmake_tables  # noqa: E402
from generators.cmake_tables import generate_cmake_constants  # noqa: E402
from generators.config_headers import generate_cook_contract  # noqa: E402
from generators.generator_output import format_cmake_set  # noqa: E402


# ------------------------------------------------------------------------------
# CMake 빌드 규칙 함수 검사 — 구성 없이 `cmake -P` 로 함수만 부른다(타깃이 필요한 판정은 통합 configure 가 본다).
#
# - `sw_get_excluded_platform_patterns`(cmake/Modules/Config/TargetPlatform.cmake): 플랫폼 폴더 규칙. 구성이 짓지 않는 소스의 표(`SW_EXCLUDED_SOURCE_PATTERNS`)에 드는 정규식이다.
#   파이썬(`list_platform_folders`)이 같은 표에서 읽은 폴더 이름과 같다.
# - `sw_get_target_platform`(같은 파일): 대상 플랫폼 표. project() 앞에는 vcpkg triplet(없으면 호스트)으로, 뒤에는 CMAKE_SYSTEM_NAME 으로 같은 줄을 찾고,
#   프리셋의 triplet 과 매니페스트의 플랫폼 낱말이 모두 표에 있다. 표에 없는 대상은 구성을 세운다.
# - `sw_write_vcpkg_overlay_triplets`(cmake/Toolchain/Vcpkg/VcpkgTriplets.cmake): 생성한 x64-linux 트리플릿의 바이트는 그대로이고(바뀌면 포트를 모두 다시 짓는다)
#   arm64-linux 는 FMA 축약 끄기(`-ffp-contract=off`)만 더한다. arm64-android 도 기본 triplet 에 그 깃발을 더한다.
# - `sw_compute_unity_groups_internal`(cmake/Modules/Build/UnityBuild.cmake): 유니티 묶음 나누기. 소스마다 열쇠 · 칸을 세는 기준 구현과 같은 묶음이 나온다.
#   따로 컴파일할 소스(`SEPARATE`)는 묶음에서 빠지고 남은 소스의 묶음은 그대로다. `sw_list_changed_sources_internal` 은 커밋 뒤에 더하거나 고친 `Source/` · `Test/` 파일을 낸다
#   (`SW_UNITY_VERIFIED_COMMIT` — 묶음이 가리는 빠진 include 를 바뀐 소스에서 잡는다).
# - `sw_get_link_pool_size`(cmake/Modules/Config/AutoOption.cmake): Ninja 링크 풀 크기 — ThinLTO 구성은 하나(그 링크가 코어를 모두 쓴다).
# - `sw_resolve_auto_option`(cmake/Modules/Config/AutoOption.cmake): 유도 옵션의 틀 — 캐시는 auto 로 남고 푼 값은 보통 변수, 모르는 값은 실패.
# - `sw_resolve_memory_backend`(같은 파일): 힙 백엔드 auto 풀기 — 새니타이저 · 웹만 crt, 명시한 mimalloc 이 걸리면 구성 실패.
# - `read_enum_names`(`Scripts/common/module_manifest.py`): 매니페스트 낱말을 `ModuleCatalog.h` 의 열거자 이름에서 읽는다.
#   열거자 뒤의 리플렉션 메타 `ENUMERATOR( ... )` · 값 · 줄 주석을 건너뛰고, 실제 헤더에서 CMake 가 쓰는 낱말(Editor · Kit · RHI · Android · Dev · Client …)이 나온다
#   — 메타를 붙이자 이름을 하나도 못 읽어 모든 구성이 선 회귀.
# - 쿠킹 표(`Config/Build/CookContract.json` rhi_backends → `Scripts/generators/config_headers.py` 가 쓴 CookContract.cmake → cmake/Modules/Build/RHIBackends.cmake):
#   configure 와 같은 생성기로 표를 쓰고 include 하면 백엔드마다 모듈 · 소스 폴더 · 명령줄 이름이 서고 기본 백엔드가 표에 있다. 명령줄 이름(dx12)은 구성을 세운다.
#   표 규칙이 어긋나면(기본 백엔드가 표에 없다 · 명령줄 이름이 겹친다) 생성기가 멈춘다.
# - `Scripts/generators/cmake_tables.py`(ConfigVars.cmake): 파이썬 상수를 CMake 가 같은 값으로 읽는다. 따옴표 · 역슬래시와 리스트(`;` 로 이은 칸)도 그대로 돌아온다.
# - 배포 빌드의 굽기 끄기(`SW_COOK_PACKS` — cmake/Modules/Build/HostTools.cmake · CookTargets.cmake): 끄면 호스트 개발 빌드 없이 지나가고 굽기 타깃을 만들지 않는다. 교차 빌드는 끌 수 없다.
#   배포 프리셋은 켠 값을 적는다 — `build-package --packs` 가 끈 캐시를 다음 `cmake --preset` 이 되돌린다.
# - arm64 의 `char` 부호(cmake/Toolchain/Architecture.cmake): GNU 드라이버에 `-fsigned-char` 를 주고, 반사 파서도 같은 옵션을 libclang 에 넘긴다(Config/Environment/ParserConfig.json).
# - `sw_find_dev_kind_links_internal`(cmake/Modules/Build/ShippingLinkCheck.cmake): 배포 링크 폐쇄 검사. 가짜 그래프에 Dev · Editor 종류 타깃(DevFolders.json)을 넣으면 찾고,
#   런타임만 있으면 비어 있다. 생성기 식 `$<LINK_ONLY:X>` 를 따라가고 가져온 타깃 · 시스템 라이브러리는 건너뛴다.
# - `sw_check_image_imports_copied`(cmake/Modules/Build/PEImports.cmake): 이 파일 끝의 `ImageImportsTest`.
# ------------------------------------------------------------------------------
PROJECT_ROOT = get_project_root()


def _run_cmake_script(body: str) -> dict[str, str]:
    """`body` 를 저장소 뿌리에서 `cmake -P` 로 돌리고 `message(NOTICE "이름=[값]")` 줄을 사전으로 돌려준다."""
    with tempfile.TemporaryDirectory() as folder:
        script = Path(folder) / "Probe.cmake"
        script.write_text(body, encoding="utf-8")
        result = run_process([find_cmake(), "-P", script], cwd=PROJECT_ROOT)
    if result.return_code != 0:
        raise AssertionError(f"cmake -P failed ({result.return_code}):\n{result.stderr}")
    values: dict[str, str] = {}
    for line in result.stderr.splitlines():
        name, separator, rest = line.partition("=[")
        if separator and rest.endswith("]"):
            values[name] = rest[:-1]
    return values


def _platform_folder_built(system_name: str, win32: bool, paths: list[str]) -> dict[str, str]:
    lines = [
        f'set(CMAKE_SYSTEM_NAME "{system_name}")',
        f'set(WIN32 {"ON" if win32 else "OFF"})',
        f'include("{(PROJECT_ROOT / "cmake/Modules/Config/TargetPlatform.cmake").as_posix()}")',
        "sw_get_excluded_platform_patterns(list_pattern)",
    ]
    for path in paths:
        lines += [
            "set(built ON)",
            "foreach(pattern IN LISTS list_pattern)",
            f'\tif("/{path}" MATCHES "${{pattern}}")',
            "\t\tset(built OFF)",
            "\tendif()",
            "endforeach()",
            f'message(NOTICE "{path}=[${{built}}]")',
        ]
    return _run_cmake_script("\n".join(lines) + "\n")


class PlatformFolderTest(unittest.TestCase):
    PATHS = [
        "Source/Core/File/Windows/WindowsFile.cpp",
        "Source/Core/File/Linux/LinuxFile.cpp",
        "Source/Core/File/LinuxKernel/Inotify.cpp",
        "Source/Core/File/Posix/PosixFile.cpp",
        "Source/Engine/Platform/Window/Android/AndroidWindow.cpp",
        "Source/Engine/Platform/Window/Web/WebWindow.cpp",
        "Source/Engine/World/Scene/Scene.cpp",
    ]

    def test_windows(self) -> None:
        built = _platform_folder_built("Windows", True, self.PATHS)
        self.assertEqual([path for path in self.PATHS if built[path] == "ON"],
                         ["Source/Core/File/Windows/WindowsFile.cpp", "Source/Engine/World/Scene/Scene.cpp"])

    def test_linux(self) -> None:
        built = _platform_folder_built("Linux", False, self.PATHS)
        self.assertEqual([path for path in self.PATHS if built[path] == "ON"],
                         ["Source/Core/File/Linux/LinuxFile.cpp", "Source/Core/File/LinuxKernel/Inotify.cpp",
                          "Source/Core/File/Posix/PosixFile.cpp", "Source/Engine/World/Scene/Scene.cpp"])

    def test_android_shares_linux_kernel_not_desktop_linux(self) -> None:
        built = _platform_folder_built("Android", False, self.PATHS)
        self.assertEqual([path for path in self.PATHS if built[path] == "ON"],
                         ["Source/Core/File/LinuxKernel/Inotify.cpp", "Source/Core/File/Posix/PosixFile.cpp",
                          "Source/Engine/Platform/Window/Android/AndroidWindow.cpp", "Source/Engine/World/Scene/Scene.cpp"])

    def test_web(self) -> None:
        built = _platform_folder_built("Emscripten", False, self.PATHS)
        self.assertEqual([path for path in self.PATHS if built[path] == "ON"],
                         ["Source/Core/File/Posix/PosixFile.cpp", "Source/Engine/Platform/Window/Web/WebWindow.cpp",
                          "Source/Engine/World/Scene/Scene.cpp"])

    def test_python_reads_the_folder_names_cmake_excludes(self) -> None:
        """린트 · tidy 가 쓰는 `list_platform_folders` 는 같은 표의 끝 칸을 정규식으로 읽는다 — 표의 꼴이 바뀌어 한쪽만 읽히면 여기서 진다."""
        folders = set(list_platform_folders(PROJECT_ROOT))
        for system_name in ("Windows", "Linux", "Android", "Emscripten"):
            patterns = _run_cmake_script("\n".join([
                f'set(CMAKE_SYSTEM_NAME "{system_name}")',
                f'include("{(PROJECT_ROOT / "cmake/Modules/Config/TargetPlatform.cmake").as_posix()}")',
                "sw_get_excluded_platform_patterns(list_pattern)",
                'message(NOTICE "patterns=[${list_pattern}]")',
            ]) + "\n")["patterns"].split(";")
            self.assertLess({pattern.strip("/") for pattern in patterns}, folders, system_name)   # 진부분집합 — 플랫폼마다 짓는 폴더가 하나는 있다


def _target_platforms(cases: list[tuple[str, str, str]]) -> list[str]:
    """`sw_get_target_platform` 이 (CMAKE_SYSTEM_NAME, triplet, 호스트)마다 찾은 `<이름>|<모듈 동적 적재>`. 표에 없는 것이 있으면 구성 실패(AssertionError)다."""
    lines = [f'include("{(PROJECT_ROOT / "cmake/Modules/Config/TargetPlatform.cmake").as_posix()}")']
    for index, (system_name, triplet, host_system_name) in enumerate(cases):
        lines += [f'sw_get_target_platform("{system_name}" "{triplet}" "{host_system_name}" name loads_modules)', f'message(NOTICE "{index}=[${{name}}|${{loads_modules}}]")']
    found = _run_cmake_script("\n".join(lines) + "\n")
    return [found[str(index)] for index in range(len(cases))]


class TargetPlatformTest(unittest.TestCase):
    def test_before_project_the_triplet_decides_and_the_host_is_the_fallback(self) -> None:
        # triplet 없는 첫 구성(호스트)과, 프리셋 · Vcpkg.cmake 가 고르는 triplet
        cases = [("", "", "Windows"), ("", "", "Linux"), ("", "x64-windows", "Windows"), ("", "x64-windows-static-md", "Windows"), ("", "x64-linux-tsan", "Linux"),
                 ("", "arm64-linux", "Linux"), ("", "arm64-android", "Windows"), ("", "wasm32-emscripten-pthread", "Windows")]
        self.assertEqual(_target_platforms(cases), ["Windows|ON", "Linux|ON", "Windows|ON", "Windows|ON", "Linux|ON", "Linux|ON", "Android|OFF", "Web|OFF"])

    def test_after_project_the_system_name_gives_the_same_row(self) -> None:
        cases = [(system_name, "x64-windows", "Windows") for system_name in ("Windows", "Linux", "Android", "Emscripten")]   # 대상 이름이 있으면 triplet · 호스트를 보지 않는다
        self.assertEqual(_target_platforms(cases), ["Windows|ON", "Linux|ON", "Android|OFF", "Web|OFF"])

    def test_unknown_platform_stops_configure(self) -> None:
        for case in (("Darwin", "", ""), ("", "arm64-osx", "Darwin"), ("", "", "Darwin"), ("", "windows", "Windows")):
            with self.subTest(case=case), self.assertRaises(AssertionError):
                _target_platforms([case])

    def test_every_preset_triplet_and_module_manifest_platform_is_in_the_table(self) -> None:
        from common.module_manifest import PLATFORM_NAMES
        presets = json.loads((PROJECT_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))["configurePresets"]
        triplets = sorted({preset["cacheVariables"]["VCPKG_TARGET_TRIPLET"] for preset in presets if "VCPKG_TARGET_TRIPLET" in preset.get("cacheVariables", {})})
        self.assertTrue(triplets)
        found = _target_platforms([("", triplet, "Windows") for triplet in triplets] + [("", "", host) for host in ("Windows", "Linux")])
        self.assertEqual({row.split("|")[0] for row in found}, set(PLATFORM_NAMES))   # 표의 이름은 매니페스트 · 모듈 해석이 쓰는 플랫폼 낱말과 같다


class LinuxTripletTest(unittest.TestCase):
    def test_x64_bytes_are_unchanged_and_arm64_has_one_flag(self) -> None:
        """x64-linux 트리플릿은 바이트가 바뀌면 포트를 모두 다시 지어 글자째 고정한다. arm64-linux 는 같은 줄에 FMA 축약 끄기만 더한다(포트의 끝 비트가 x64 와 같게)."""
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            # Windows 호스트의 갈래는 포트 도구(고정 LLVM 키트 · 매니페스트 도구)가 있어야 지나간다 — 빈 파일로 둔다
            (folder / "llvm" / "bin").mkdir(parents=True)
            for tool in ("clang-cl", "lld-link", "llvm-lib", "llvm-rc"):
                (folder / "llvm" / "bin" / f"{tool}.exe").touch()
            (folder / "mt.exe").touch()
            _run_cmake_script("\n".join([
                f'set(SW_INTERMEDIATE_DIR "{folder.as_posix()}")',
                f'set(SW_TOOLCHAIN_LLVM_PATH "{(folder / "llvm").as_posix()}")',
                f'set(SW_TOOLCHAIN_MANIFEST_TOOL_PATH "{(folder / "mt.exe").as_posix()}")',
                f'set(SW_VCPKG_ROOT "{folder.as_posix()}")',
                f'include("{(PROJECT_ROOT / "cmake/Toolchain/Vcpkg/VcpkgTriplets.cmake").as_posix()}")',
                "sw_write_vcpkg_overlay_triplets(triplet_dir)",
            ]) + "\n")
            # 줄끝은 호스트의 것이다(CMake 가 Windows 에서 CRLF 로 쓴다) — 호스트마다 늘 같으므로 글자만 견준다
            x64 = (folder / "vcpkg_triplets" / "x64-linux.cmake").read_bytes().replace(b"\r\n", b"\n")
            arm64 = (folder / "vcpkg_triplets" / "arm64-linux.cmake").read_bytes().replace(b"\r\n", b"\n")
            android = (folder / "vcpkg_triplets" / "arm64-android.cmake").read_text(encoding="utf-8")
        # Android 는 vcpkg 기본 triplet 을 읽고 두 언어에 FMA 축약 끄기를 건다
        self.assertIn('include("${VCPKG_ROOT_DIR}/triplets/arm64-android.cmake")', android)
        self.assertEqual(android.count(' -ffp-contract=off")'), 2)
        flags = b'"-fmacro-prefix-map=${VCPKG_ROOT_DIR}/="'
        self.assertEqual(x64, b"set(VCPKG_CMAKE_SYSTEM_NAME Linux)\nset(VCPKG_TARGET_ARCHITECTURE x64)\nset(VCPKG_CRT_LINKAGE dynamic)\nset(VCPKG_LIBRARY_LINKAGE static)\n"
                              b"set(VCPKG_C_FLAGS " + flags + b")\nset(VCPKG_CXX_FLAGS " + flags + b")\n")
        self.assertEqual(arm64, x64.replace(b"ARCHITECTURE x64", b"ARCHITECTURE arm64").replace(b'/="', b'/= -ffp-contract=off"'))


def _include_with_cook_packs(module: str, cook_packs: str, cross: str = "OFF") -> None:
    """배포 서버 구성의 값으로 `cmake/Modules/Build/<module>` 을 include 한다. 호스트 개발 빌드는 없는 폴더다. 구성이 서면 AssertionError 다."""
    _run_cmake_script("\n".join([
        "cmake_minimum_required(VERSION 3.24)",
        f'set(CMAKE_SOURCE_DIR "{PROJECT_ROOT.as_posix()}")',
        f'include("{(PROJECT_ROOT / "cmake/Modules/Config/AutoOption.cmake").as_posix()}")',
        "set(SW_SHIPPING_BUILD ON)", "set(SW_STATIC_MODULES ON)", "set(SW_TARGET_TYPE Server)", 'set(SW_HOST_BUILD_DIR "NoSuchHostBuild" CACHE STRING "")',
        f"set(SW_COOK_PACKS {cook_packs})", f"set(CMAKE_CROSSCOMPILING {cross})",
        f'include("{(PROJECT_ROOT / "cmake/Modules/Build" / module).as_posix()}")',
    ]) + "\n")


class CookPacksOptionTest(unittest.TestCase):
    def test_shipping_build_without_cooking_needs_no_host_build(self) -> None:
        _include_with_cook_packs("HostTools.cmake", "OFF")
        _include_with_cook_packs("CookTargets.cmake", "OFF")   # 스크립트 모드는 add_custom_target 을 받지 않는다 — 지나가면 굽기 타깃을 만들지 않은 것이다
        with self.assertRaises(AssertionError) as context:
            _include_with_cook_packs("HostTools.cmake", "ON")
        self.assertIn("need a configured host development build", " ".join(str(context.exception).split()))

    def test_cross_build_cannot_turn_cooking_off(self) -> None:
        with self.assertRaises(AssertionError) as context:
            _include_with_cook_packs("HostTools.cmake", "OFF", cross="ON")
        self.assertIn("SW_COOK_PACKS cannot be OFF", str(context.exception))

    def test_shipping_presets_turn_cooking_back_on(self) -> None:
        """프리셋의 값은 `cmake --preset` 마다 캐시를 되돌린다 — 적지 않으면 앞선 `build-package --packs` 의 OFF 가 남아 `shipping-check` 가 `Bin/Packs` 의 옛 팩으로 통과한다."""
        presets = json.loads((PROJECT_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))["configurePresets"]
        list_shipping = [preset["cacheVariables"] for preset in presets if preset.get("cacheVariables", {}).get("SW_SHIPPING_BUILD") == "ON"]
        self.assertTrue(list_shipping)
        self.assertEqual({"ON"}, {variables.get("SW_COOK_PACKS") for variables in list_shipping})


class SignedCharTest(unittest.TestCase):
    def test_arm64_char_is_signed_and_the_parser_passes_it_on(self) -> None:
        """타깃 함수는 스크립트 모드에서 부를 수 없어 가짜 함수가 받은 인자를 찍는다."""
        for architecture, msvc, expected in (("aarch64", "OFF", "sw_architecture_arm64;INTERFACE;-fsigned-char"), ("ARM64", "ON", "")):
            with self.subTest(architecture=architecture):
                values = _run_cmake_script("\n".join([
                    "cmake_minimum_required(VERSION 3.24)",
                    'set(options "")',
                    "function(add_library)", "endfunction()", "function(target_compile_definitions)", "endfunction()",
                    "function(target_compile_options)", '\tset(options "${ARGV}" PARENT_SCOPE)', "endfunction()",
                    f"set(CMAKE_CXX_COMPILER_ARCHITECTURE_ID {architecture})", f"set(MSVC {msvc})",
                    f'include("{(PROJECT_ROOT / "cmake/Toolchain/Architecture.cmake").as_posix()}")',
                    'message(NOTICE "options=[${options}]")',
                ]) + "\n")
                self.assertEqual(expected, values["options"])
        parser_config = json.loads((PROJECT_ROOT / "Config/Environment/ParserConfig.json").read_text(encoding="utf-8"))
        self.assertIn("-fsigned-char", parser_config["target_option_pass_prefixes"])


def _link_job_counts(cases: list[tuple[int, bool]]) -> dict[str, str]:
    lines = [f'include("{(PROJECT_ROOT / "cmake/Modules/Config/AutoOption.cmake").as_posix()}")']
    for cpu_count, lto in cases:
        lines.append(f'sw_get_link_pool_size({cpu_count} {"ON" if lto else "OFF"} jobs)')
        lines.append(f'message(NOTICE "{cpu_count}-{lto}=[${{jobs}}]")')
    return _run_cmake_script("\n".join(lines) + "\n")


class LinkJobPoolTest(unittest.TestCase):
    def test_lto_links_one_at_a_time(self) -> None:
        jobs = _link_job_counts([(4, True), (16, True), (64, True)])
        self.assertEqual((jobs["4-True"], jobs["16-True"], jobs["64-True"]), ("1", "1", "1"))

    def test_without_lto_is_half_with_wider_cap(self) -> None:
        jobs = _link_job_counts([(2, False), (12, False), (32, False)])
        self.assertEqual((jobs["2-False"], jobs["12-False"], jobs["32-False"]), ("2", "6", "8"))


def _auto_option(cached: str | None, derived: str, values: str = "") -> str:
    lines = [f'include("{(PROJECT_ROOT / "cmake/Modules/Config/AutoOption.cmake").as_posix()}")']
    if cached is not None:
        lines.append(f'set(SW_PROBE "{cached}" CACHE STRING "")')
    lines += [f'sw_resolve_auto_option(SW_PROBE "{derived}" "doc" {values})', 'message(NOTICE "value=[${SW_PROBE}]")', 'message(NOTICE "cache=[$CACHE{SW_PROBE}]")']
    state = _run_cmake_script("\n".join(lines) + "\n")
    return f'{state["value"]}|{state["cache"]}'


class AutoOptionTest(unittest.TestCase):
    def test_auto_is_derived_and_stays_auto_in_the_cache(self) -> None:
        for cached in (None, "auto"):
            self.assertEqual("Client|auto", _auto_option(cached, "Client", "Game Client"))
        self.assertEqual("Client|", _auto_option("", "Client", "Game Client"))

    def test_explicit_value_wins_and_is_validated(self) -> None:
        self.assertEqual("Game|Game", _auto_option("Game", "Client", "Game Client"))
        self.assertEqual("C:/host|C:/host", _auto_option("C:/host", "D:/derived"))
        with self.assertRaises(AssertionError):
            _auto_option("Editor", "Client", "Game Client")


def _memory_backend(requested: str, system_name: str = "Windows", sanitizer: str = "OFF") -> str:
    return _run_cmake_script(
        f'include("{(PROJECT_ROOT / "cmake/Modules/Config/AutoOption.cmake").as_posix()}")\n'
        f'set(SW_MEMORY_BACKEND "{requested}" CACHE STRING "")\n'
        f'sw_resolve_memory_backend("{system_name}" "{sanitizer}")\n'
        'message(NOTICE "backend=[${SW_MEMORY_BACKEND}]")\n')["backend"]


class MemoryBackendTest(unittest.TestCase):
    def test_auto_is_mimalloc_except_sanitizer_and_web(self) -> None:
        for system_name in ("Windows", "Linux", "Android"):
            self.assertEqual("mimalloc", _memory_backend("auto", system_name))
        self.assertEqual("crt", _memory_backend("auto", "Linux", "ON"))
        self.assertEqual("crt", _memory_backend("auto", "Emscripten"))

    def test_explicit_value_wins_where_it_can(self) -> None:
        self.assertEqual("crt", _memory_backend("crt"))
        self.assertEqual("mimalloc", _memory_backend("mimalloc", "Linux"))

    def test_unavailable_or_unknown_value_fails_configure(self) -> None:
        for arguments in (("mimalloc", "Windows", "ON"), ("mimalloc", "Emscripten", "OFF"), ("tcmalloc", "Windows", "OFF")):
            with self.assertRaises(AssertionError):
                _memory_backend(*arguments)


def _module_enum_names(header_text: str | None = None) -> dict[str, list[str]]:
    """매니페스트 모델(`module_manifest.read_enum_names`)로 실제 헤더의 열거형을 읽고, `header_text` 가 있으면 그 글의 `FixtureKind` 도 읽는다."""
    from common.module_manifest import CATALOG_HEADER, ENUM_NAMES, read_enum_names
    real_text = (PROJECT_ROOT / "Source" / CATALOG_HEADER).read_text(encoding="utf-8")
    names = {f"SW_MODULE_{key}": read_enum_names(real_text, enum_name) for key, enum_name in ENUM_NAMES.items()}
    if header_text is not None:
        names["fixture"] = read_enum_names(header_text, "FixtureKind")
    return names


class ModuleEnumNamesTest(unittest.TestCase):
    FIXTURE = """
    enum class FixtureKind : uint8
    {
        Plain,
        WithMeta   ENUMERATOR( DisplayName = "With meta" ), ///< 메타 뒤 주석 (괄호 포함)
        // 줄 주석은 열거자가 아니다
        Valued = 1 << 2,
        MetaValued ENUMERATOR( DisplayName = "Meta valued" ) = 1 << 3,
        Last       ENUMERATOR( DisplayName = "Last" ),
    };
"""

    def test_reflection_meta_values_and_comments_are_skipped(self) -> None:
        self.assertEqual(_module_enum_names(self.FIXTURE)["fixture"], ["Plain", "WithMeta", "Valued", "MetaValued", "Last"])

    def test_real_header_yields_the_words_cmake_uses(self) -> None:
        names = _module_enum_names()
        self.assertLessEqual({"Kit", "Game", "Editor", "RHI", "EditorExtension"}, set(names["SW_MODULE_KINDS"]))
        self.assertEqual(names["SW_MODULE_TARGETS"], ["Client", "Server"])


def _rhi_backend_table(backend_name: str | None = None) -> dict[str, str]:
    """configure 와 같은 생성기로 CookContract.cmake 를 쓰고 RHIBackends.cmake 와 함께 include 한 백엔드 칸. `backend_name` 이 있으면 `sw_require_rhi_backend_name` 에 넘긴다."""
    with tempfile.TemporaryDirectory() as folder:
        cmake_path = Path(folder) / "CookContract.cmake"
        generate_cook_contract(Path(folder) / "CookContract.gen.h", cmake_path)
        lines = [
            "cmake_minimum_required(VERSION 3.24)",
            f'include("{cmake_path.as_posix()}")',
            f'include("{(PROJECT_ROOT / "cmake/Modules/Build/RHIBackends.cmake").as_posix()}")',
            'message(NOTICE "names=[${SW_RHI_BACKEND_NAMES}]")',
            "foreach(name IN LISTS SW_RHI_BACKEND_NAMES)",
            '\tmessage(NOTICE "${name}=[${SW_RHI_BACKEND_${name}_MODULE}|${SW_RHI_BACKEND_${name}_SOURCE_FOLDER}|${SW_RHI_BACKEND_${name}_COMMAND_LINE_NAME}]")',
            "endforeach()",
        ]
        if backend_name is not None:
            lines.append(f"sw_require_rhi_backend_name({backend_name})")
        return _run_cmake_script("\n".join(lines) + "\n")


class CookContractTableTest(unittest.TestCase):
    def test_every_backend_has_module_source_folder_and_command_name(self) -> None:
        table = _rhi_backend_table()
        names = table["names"].split(";")
        default = json.loads((PROJECT_ROOT / "Config/Build/CookContract.json").read_text(encoding="utf-8"))["default_rhi_backend"]
        self.assertIn(default, names)
        for name in names:
            with self.subTest(backend=name):
                module, source_folder, command_name = table[name].split("|")
                self.assertTrue(module.startswith("RHI_"), module)
                self.assertTrue(command_name and command_name.islower(), command_name)
                self.assertTrue((PROJECT_ROOT / "Source/Engine/Rendering/Graphics/RHI" / source_folder).is_dir(), source_folder)

    def test_table_name_passes_and_command_line_name_stops_configure(self) -> None:
        _rhi_backend_table("DirectX12")
        with self.assertRaises(AssertionError) as context:
            _rhi_backend_table("dx12")
        self.assertIn("unknown backend 'dx12'", str(context.exception))


    def test_broken_table_rules_stop_the_generator(self) -> None:
        table = json.loads((PROJECT_ROOT / COOK_CONTRACT_CONFIG_RELATIVE).read_text(encoding="utf-8"))
        unknown_default = {**table, "default_rhi_backend": "dx12"}
        rows = [dict(row) for row in table["rhi_backends"]]
        rows[1]["command_line_name"] = rows[0]["command_line_name"]
        shared_command_name = {**table, "rhi_backends": rows}
        platform_rows = [dict(row) for row in table["platform_rhi_backends"]]
        platform_rows[0]["default"] = "NoSuchBackend"
        outside_platform_default = {**table, "platform_rhi_backends": platform_rows}
        for label, broken in (("default", unknown_default), ("command name", shared_command_name), ("platform default outside backends", outside_platform_default)):
            with self.subTest(case=label), self.assertRaises(ValueError):
                CookContractConfig(broken)
        # 플랫폼 기본 칸이 없으면 목록 첫 줄로 대신하지 않고 멈춘다(생성기는 KeyError 를 GeneratorError 로 바꾼다).
        missing_rows = [{key: value for key, value in row.items() if key != "default"} for row in table["platform_rhi_backends"]]
        with self.subTest(case="platform default missing"), self.assertRaises(KeyError):
            CookContractConfig({**table, "platform_rhi_backends": missing_rows})


def _dev_kind_links(graph: dict[str, tuple[str, list[str]]], roots: list[str]) -> list[str]:
    """가짜 링크 그래프(타깃 → (저장소 기준 폴더, 링크 항목))를 `sw_find_dev_kind_links_internal` 에 넘겨 위반 줄을 받는다. 종류 표는 실제 DevFolders.json 이다."""
    lines = [f'include("{(PROJECT_ROOT / "cmake/Modules/Build/ShippingLinkCheck.cmake").as_posix()}")']
    for target, (folder, links) in graph.items():
        lines.append(f'set(SW_LINK_GRAPH_{target}_DIR "{folder}")')
        lines.append(f'set(SW_LINK_GRAPH_{target}_LINKS {" ".join(f"[[{link}]]" for link in links)})')
    lines.append(f'sw_find_dev_kind_links_internal(found "{(PROJECT_ROOT / "Config/Build/DevFolders.json").as_posix()}" {" ".join(roots)})')
    lines.append('string(REPLACE ";" "|" found "${found}")')
    lines.append('message(NOTICE "found=[${found}]")')
    found = _run_cmake_script("\n".join(lines) + "\n")["found"]
    return found.split("|") if found else []


class ShippingLinkCheckTest(unittest.TestCase):
    RUNTIME = {
        "App": ("Source/Host/App/", ["Engine", "$<LINK_ONLY:GameFramework>", "Game_Housing", "unofficial::imgui", "ws2_32"]),
        "Engine": ("Source/Engine/", ["Core"]),
        "Core": ("Source/Core/", []),
        "GameFramework": ("Source/Game/Framework/", ["Engine"]),
        "Game_Housing": ("Source/Game/Framework/Kits/Feature/World/Housing/", ["GameFramework"]),
    }

    def test_runtime_closure_passes(self) -> None:
        self.assertEqual(_dev_kind_links(self.RUNTIME, ["App"]), [])

    def test_dev_and_editor_targets_in_the_closure_are_found(self) -> None:
        graph = dict(self.RUNTIME)
        graph["GameFramework"] = ("Source/Game/Framework/", ["Engine", "$<LINK_ONLY:EngineDev>"])
        graph["EngineDev"] = ("Source/Dev/Engine/", ["Engine"])
        graph["Game_Housing"] = ("Source/Game/Framework/Kits/Feature/World/Housing/", ["GameFramework", "Game_EditorPlugin_Housing"])
        graph["Game_EditorPlugin_Housing"] = ("Source/Game/Framework/Kits/Feature/World/Housing/Editor/", ["EditorModule"])
        graph["EditorModule"] = ("Source/Editor/", ["Engine"])
        self.assertEqual(sorted(_dev_kind_links(graph, ["App"])), [
            "App -> EditorModule (Source/Editor/)",
            "App -> EngineDev (Source/Dev/Engine/)",
            "App -> Game_EditorPlugin_Housing (Source/Game/Framework/Kits/Feature/World/Housing/Editor/)",
        ])


    def test_targets_inside_any_generator_expression_are_followed(self) -> None:
        for link in ("$<LINK_LIBRARY:WHOLE_ARCHIVE,DevTools>", "$<$<CONFIG:Release>:$<LINK_ONLY:DevTools>>"):
            with self.subTest(link=link):
                graph = {"App": ("Source/Host/App/", [link]), "DevTools": ("Source/Dev/Tools/", [])}
                self.assertEqual(_dev_kind_links(graph, ["App"]), ["App -> DevTools (Source/Dev/Tools/)"])

    def test_dev_folder_targets_are_dev_kind(self) -> None:
        graph = {"App": ("Source/Host/App/", ["A", "B"]), "A": ("Source/Game/Samples/Hub/Dev/", []), "B": ("Source/Dev/Features/Housing/", [])}
        self.assertEqual(_dev_kind_links(graph, ["App"]), ["App -> A (Source/Game/Samples/Hub/Dev/)", "App -> B (Source/Dev/Features/Housing/)"])


def _unity_groups(source_dir: str, binary_dir: str, batch_size: int, paths: list[str], separate: list[str] | None = None) -> dict[str, list[str]]:
    """`sw_compute_unity_groups_internal` 이 나눈 묶음(이름 → 소스, 나온 차례). @p separate 는 따로 컴파일할 소스다."""
    separate_text = "" if separate is None else " SEPARATE " + " ".join(f"[[{path}]]" for path in separate)
    lines = ["cmake_minimum_required(VERSION 3.24)",
             f'include("{(PROJECT_ROOT / "cmake/Modules/Build/UnityBuild.cmake").as_posix()}")',
             f'sw_compute_unity_groups_internal(unity "{source_dir}" "{binary_dir}" {batch_size} {" ".join(f"[[{path}]]" for path in paths)}{separate_text})',
             "foreach(group IN LISTS unity_GROUPS)",
             '\tstring(REPLACE ";" "|" members "${unity_MEMBERS_${group}}")',
             '\tmessage(NOTICE "${group}=[${members}]")',
             "endforeach()"]
    return {name: members.split("|") for name, members in _run_cmake_script("\n".join(lines) + "\n").items()}


def _make_per_source_unity_groups(source_dir: str, binary_dir: str, batch_size: int, paths: list[str]) -> dict[str, list[str]]:
    """소스마다 열쇠와 칸을 세는 기준 구현 — 목록 연산으로 바꾸기 전의 `sw_assign_unity_groups_internal` 과 같은 규칙이다."""
    counts: dict[str, int] = {}
    groups: dict[str, list[str]] = {}
    for path in sorted(set(paths)):
        if path.startswith(f"{binary_dir}/"):
            key = "Generated"
        else:
            key = "".join(letter if letter.isalnum() else "_" for letter in "/".join(path[len(source_dir) + 1:].split("/")[:2]))
        groups.setdefault(f"{key}_{counts.get(key, 0) // batch_size}", []).append(path)
        counts[key] = counts.get(key, 0) + 1
    return groups


class UnityGroupTest(unittest.TestCase):
    SOURCE = "D:/repo.with+dots"
    BINARY = f"{SOURCE}/build/Ninja-Debug"

    def test_groups_match_the_per_source_rule(self) -> None:
        paths = [f"{self.SOURCE}/Source/Engine/World/File{index}.cpp" for index in (9, 3, 7, 1, 5, 2, 8)]
        paths += [f"{self.SOURCE}/Source/Engine/Audio/Mixer.cpp", f"{self.SOURCE}/Source/Engine/World/File3.cpp"]   # 같은 소스가 두 번 와도 한 칸이다
        paths += [f"{self.SOURCE}/Test/Unit/Engine/World/Test{index}.cpp" for index in range(4)]
        paths += [f"{self.SOURCE}/Test/Framework/TestRunner.cpp", f"{self.SOURCE}/Source/Game/Framework/Runtime/Base/Rule.cpp"]
        paths += [f"{self.BINARY}/Intermediate/Generated/Reflection/Engine/Engine/Bundle{index}.cpp" for index in range(4)]
        groups = _unity_groups(self.SOURCE, self.BINARY, 3, paths)
        self.assertEqual(groups, _make_per_source_unity_groups(self.SOURCE, self.BINARY, 3, paths))
        self.assertEqual(sorted(groups), ["Generated_0", "Generated_1", "Source_Engine_0", "Source_Engine_1", "Source_Engine_2", "Source_Game_0", "Test_Framework_0",
                                          "Test_Unit_0", "Test_Unit_1"])
        # 묶음은 최상위 폴더를 넘지 않고, 꽉 찬 묶음은 BATCH_SIZE 개다
        self.assertEqual(groups["Source_Engine_0"], [f"{self.SOURCE}/Source/Engine/Audio/Mixer.cpp", f"{self.SOURCE}/Source/Engine/World/File1.cpp",
                                                     f"{self.SOURCE}/Source/Engine/World/File2.cpp"])
        self.assertEqual([len(groups[name]) for name in ("Source_Engine_1", "Source_Engine_2", "Test_Unit_0", "Test_Unit_1", "Generated_1")], [3, 2, 3, 1, 1])

    def test_paths_outside_the_tree_share_one_key_and_no_source_means_no_group(self) -> None:
        outside = ["C:/vcpkg/buildtrees/a.cpp", f"{self.SOURCE}/Stray.cpp"]
        self.assertEqual(_unity_groups(self.SOURCE, self.BINARY, 12, outside), {"External_0": sorted(outside)})
        self.assertEqual(_unity_groups(self.SOURCE, self.BINARY, 12, []), {})

    def test_separate_sources_leave_their_group_and_the_rest_keep_theirs(self) -> None:
        paths = [f"{self.SOURCE}/Source/Engine/World/File{index}.cpp" for index in range(1, 8)]
        whole = _unity_groups(self.SOURCE, self.BINARY, 3, paths)
        separate = [paths[1], paths[3], paths[6], f"{self.SOURCE}/Source/Engine/World/Header.h", f"{self.SOURCE}/Source/Editor/Other.cpp"]   # 이 타깃에 없는 바뀐 파일도 함께 온다
        groups = _unity_groups(self.SOURCE, self.BINARY, 3, paths, separate)
        # 빠진 소스는 어느 묶음에도 없고(GROUP 모드는 묶음 이름이 없는 소스를 따로 컴파일한다), 남은 소스는 빠지기 전과 같은 이름의 묶음에 있다. 모두 빠진 묶음은 생기지 않는다.
        self.assertEqual(groups, {"Source_Engine_0": [paths[0], paths[2]], "Source_Engine_1": [paths[4], paths[5]]})
        for name, members in groups.items():
            self.assertLessEqual(set(members), set(whole[name]))
        self.assertEqual(_unity_groups(self.SOURCE, self.BINARY, 3, paths, []), whole)

    def test_changed_sources_are_the_files_added_or_edited_after_the_commit(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            run_fixture_git(root, "init", "-q")
            for name in ("Source/Engine/Kept.cpp", "Source/Engine/Edited.cpp", "Source/Engine/Removed.cpp", "Test/Unit/Committed.cpp", "docs/Notes.md"):
                write_fixture_file(root / name, "a\n")
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "--no-verify", "-m", "a")
            verified = run_fixture_git(root, "rev-parse", "HEAD").strip()
            write_fixture_file(root / "Test/Unit/Committed.cpp", "b\n")
            write_fixture_file(root / "Source/Engine/가.cpp", "b\n")
            (root / "Source/Engine/Removed.cpp").unlink()
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "--no-verify", "-m", "b")
            write_fixture_file(root / "Source/Engine/Edited.cpp", "c\n")   # 커밋하지 않은 고침도 바뀐 소스다
            write_fixture_file(root / "docs/Notes.md", "c\n")

            def list_changed(commit: str) -> list[str]:
                lines = ["cmake_minimum_required(VERSION 3.24)",
                         f'include("{(PROJECT_ROOT / "cmake/Modules/Build/UnityBuild.cmake").as_posix()}")',
                         f'sw_list_changed_sources_internal(list_changed "{root.as_posix()}" "{commit}")',
                         'string(REPLACE ";" "|" changed "${list_changed}")',
                         'message(NOTICE "changed=[${changed}]")']
                return sorted(_run_cmake_script("\n".join(lines) + "\n")["changed"].split("|"))

            self.assertEqual(list_changed(verified), [f"{root.as_posix()}/{name}" for name in ("Source/Engine/Edited.cpp", "Source/Engine/가.cpp", "Test/Unit/Committed.cpp")])
            with self.assertRaisesRegex(AssertionError, "SW_UNITY_VERIFIED_COMMIT='no-such-commit'"):   # 읽지 못하는 커밋은 모두 묶는 쪽으로 넘어가지 않고 구성을 세운다
                list_changed("no-such-commit")


class PathPrefixFilterTest(unittest.TestCase):
    """`sw_remove_paths_under`(cmake/Modules/Config/CMakeUtility.cmake) — 에디터 View 의 빠짐 표(`[panelViewExempt]` · `[extensionViewExempt]`)가 이 함수로 가른다."""

    BASE = "D:/repo.x/Source/Editor"
    PREFIXES = ["Common/GUI/Panel", "Panels/Asset/AssetPanel.cpp", "Common/GUI", "Viewport/Gizmo", "Panels/Unused"]
    NAMES = ["Panels/Asset/AssetPanel.cpp", "Common/GUI/Panel/EditorPanel.cpp", "Panels/Asset/AssetPanelView.cpp", "Common/GUI/EditorChrome.cpp",
             "Common/GUIExtra/Other.cpp", "Viewport/GizmoDraw.cpp", "Viewport/Gizmo/Handle.cpp", "Panels/Level/LevelPanel.cpp"]

    def test_paths_match_the_per_path_rule(self) -> None:
        paths = [f"{self.BASE}/{name}" for name in self.NAMES]
        lines = ["cmake_minimum_required(VERSION 3.24)", f'include("{(PROJECT_ROOT / "cmake/Modules/Config/CMakeUtility.cmake").as_posix()}")',
                 f'sw_remove_paths_under(kept used "{self.BASE}" "{";".join(self.PREFIXES)}" {" ".join(f"[[{path}]]" for path in paths)})',
                 'string(REPLACE ";" "|" kept "${kept}")', 'string(REPLACE ";" "|" used "${used}")', 'message(NOTICE "kept=[${kept}]")', 'message(NOTICE "used=[${used}]")',
                 f'sw_remove_paths_under(kept used "{self.BASE}" "" [[{paths[0]}]])', 'message(NOTICE "no_table=[${kept}|${used}]")',
                 f'sw_remove_paths_under(kept used "{self.BASE}" "Panels")', 'message(NOTICE "no_path=[${kept}|${used}]")']
        found = _run_cmake_script("\n".join(lines) + "\n")
        # 경로마다 줄을 도는 기준 구현 — 마디 경계로 맞추고, 처음 맞는 줄 하나만 쓰인 것으로 센다
        kept, used = [], []
        for name in self.NAMES:
            row = next((prefix for prefix in self.PREFIXES if f"{name}/".startswith(f"{prefix}/")), None)
            if row is None:
                kept.append(f"{self.BASE}/{name}")
            elif row not in used:
                used.append(row)
        self.assertEqual(found["kept"].split("|"), kept)
        self.assertEqual(sorted(found["used"].split("|")), sorted(used))
        self.assertEqual(kept, [f"{self.BASE}/{name}" for name in ("Panels/Asset/AssetPanelView.cpp", "Common/GUIExtra/Other.cpp", "Viewport/GizmoDraw.cpp", "Panels/Level/LevelPanel.cpp")])
        self.assertNotIn("Panels/Unused", used)   # 파일을 하나도 빼지 않은 줄 — 부르는 쪽이 낡은 줄로 멈춘다
        self.assertEqual((found["no_table"], found["no_path"]), (f"{paths[0]}|", "|"))


class CMakeConstantsRoundTripTest(unittest.TestCase):
    def test_generated_constants_read_back_with_the_same_values(self) -> None:
        tricky = 'a "quoted" path\\with'
        with tempfile.TemporaryDirectory() as folder:
            constants = Path(folder) / "ConfigVars.cmake"
            generate_cmake_constants(constants)
            lines = ["cmake_minimum_required(VERSION 3.24)", f'include("{constants.as_posix()}")', format_cmake_set("SW_PROBE_TRICKY", [tricky, "x"])]
            names = [name for name in sorted(vars(project_constants)) if name.isupper() and isinstance(getattr(project_constants, name), str)][:8]
            self.assertTrue(names)
            for name in names:
                lines.append(f'message(NOTICE "{name}=[${{SW_{name}}}]")')
            lines += ['list(GET SW_PROBE_TRICKY 0 first)', 'list(LENGTH SW_PROBE_TRICKY count)', 'message(NOTICE "first=[${first}]")', 'message(NOTICE "count=[${count}]")']
            values = _run_cmake_script("\n".join(lines) + "\n")
        for name in names:
            self.assertEqual(values[name], getattr(project_constants, name), name)
        self.assertEqual(values["count"], "2")
        self.assertEqual(values["first"], tricky)


class SourceLineScanTest(unittest.TestCase):
    """줄 판정 — 표(`generators/cmake_tables.py`)와 직접 읽기(`sw_filter_files_with_line`)가 같은 답을 낸다."""

    FILES = {
        "Source/A.h": "// 한글 뒤 REFLECT(\n  ENUM( Flags )\nenum class E {};\n",
        "Source/B.cpp": "\t#include <X11/Xlib.h>\nREFLECT()\n",
        "Test/C.h": "int reflect; // ENUM(\n",
    }

    def test_table_and_direct_read_agree_and_change_is_seen(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name, text in self.FILES.items():
                (root / name).parent.mkdir(exist_ok=True)
                (root / name).write_text(text, encoding="utf-8")
            _, cache, matches = cmake_tables.scan(root, {})
            every_file = " ".join(f'"{(root / name).as_posix()}"' for name in self.FILES)

            def filter_files(rule: str, files: str, table: str = "") -> list[str]:
                found = _run_cmake_script("\n".join([
                    "cmake_minimum_required(VERSION 3.24)",
                    f'set(CMAKE_SOURCE_DIR "{root.as_posix()}")',
                    f'include("{(PROJECT_ROOT / "cmake/Modules/Build/SourceLineScan.cmake").as_posix()}")',
                    table,
                    f"set(SW_{rule} [==[{cmake_tables.RULES[rule]}]==])",
                    f"sw_filter_files_with_line(found {rule} {files})",
                    'message(NOTICE "found=[${found}]")',
                ]) + "\n")["found"]
                return [Path(item).relative_to(root).as_posix() for item in found.split(";") if item]

            for rule in cmake_tables.RULES:
                self.assertEqual(filter_files(rule, every_file), matches[rule], rule)
            self.assertEqual(matches["REFLECTION_MACRO_LINE_PATTERN"], ["Source/A.h", "Source/B.cpp"])

            # 표를 올린 구성: 뿌리 아래는 표를 따르고(B.cpp 만 적었다), 이름에 `Source` 가 든 뿌리 밖 경로는 직접 읽는다. 받은 순서를 지킨다.
            outside = root / "ThirdParty/x/Source/D.h"
            outside.parent.mkdir(parents=True)
            outside.write_text("REFLECT()\n", encoding="utf-8")
            (root / "Table.cmake").write_text(cmake_tables.make_table_text({"REFLECTION_MACRO_LINE_PATTERN": ["Source/B.cpp"]}), encoding="utf-8")
            found = filter_files("REFLECTION_MACRO_LINE_PATTERN", f'"{outside.as_posix()}" {every_file}', f'include("{(root / "Table.cmake").as_posix()}")')
            self.assertEqual(found, ["ThirdParty/x/Source/D.h", "Source/B.cpp"])

            (root / "Test/C.h").write_text("REFLECT()\n", encoding="utf-8")
            (root / "Source/B.cpp").unlink()
            _, _, matches = cmake_tables.scan(root, cache)
            self.assertEqual(matches["REFLECTION_MACRO_LINE_PATTERN"], ["Source/A.h", "Test/C.h"])

    def test_tree_table_lists_every_file_by_folder(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in ("Source/A.h", "Source/x/y/B.cpp", "Source/x/notes.md", "Test/C.h"):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text("", encoding="utf-8")
            list_file, _, _ = cmake_tables.scan(root, {})
            (root / "Table.cmake").write_text(cmake_tables.make_tree_table_text(list_file).replace("${CMAKE_SOURCE_DIR}", "R"), encoding="utf-8")
            names = ("SW_TREE_FILES:R/Source", "SW_TREE_FOLDERS:R/Source", "SW_TREE_FILES:R/Source/x",
                     "SW_TREE_FOLDERS:R/Source/x", "SW_TREE_FILES:R/Source/x/y", "SW_TREE_TABLE_COUNT:R/Source")
            lines = ["cmake_minimum_required(VERSION 3.24)", f'include("{(root / "Table.cmake").as_posix()}")']
            lines += [f'get_property(value GLOBAL PROPERTY "{name}")\nstring(APPEND found "${{value}}|")' for name in names]
            lines.append('message(NOTICE "found=[${found}]")')
            self.assertEqual(_run_cmake_script("\n".join(lines) + "\n")["found"],
                             "R/Source/A.h|R/Source/x|R/Source/x/notes.md|R/Source/x/y|R/Source/x/y/B.cpp|3|")


# ------------------------------------------------------------------------------
# 지다 만 ninja 재압축 보정 검사 — 옛 기록이 사라졌으면 .recompact 를 제자리로, 새로 열린 .ninja_log 면 완성본을 뒤에 잇고, 남은 .recompact 는 지운다
# (cmake/Modules/Build/NinjaBuildLogs.cmake 를 `cmake -P` 로 부른다).
# ------------------------------------------------------------------------------
ROOT = get_project_root()

MODULE_FILE = ROOT / "cmake/Modules/Build/NinjaBuildLogs.cmake"


def _restore(binary_dir: Path) -> None:
    script = binary_dir / "Probe.cmake"
    script.write_text(f'include("{MODULE_FILE.as_posix()}")\nsw_restore_ninja_build_logs_internal("{binary_dir.as_posix()}")\n', encoding="utf-8")
    result = run_process([find_cmake(), "-P", script])
    if result.succeeded is False:
        raise AssertionError(f"cmake -P failed ({result.return_code}):\n{result.stderr}")


class NinjaBuildLogsTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.addCleanup(self._folder.cleanup)
        self.binary_dir = Path(self._folder.name)

    def write(self, name: str, data: bytes) -> Path:
        path = self.binary_dir / name
        path.write_bytes(data)
        return path

    def test_missing_logs_come_back(self) -> None:
        self.write(".ninja_deps.recompact", b"\x00binary;[deps]")
        self.write(".ninja_log.recompact", b"# ninja log v6\n1\t2\t3\ta.obj\tff\n")
        _restore(self.binary_dir)
        self.assertEqual((self.binary_dir / ".ninja_deps").read_bytes(), b"\x00binary;[deps]")
        self.assertTrue((self.binary_dir / ".ninja_log").read_bytes().startswith(b"# ninja log v6"))
        self.assertEqual(list(self.binary_dir.glob("*.recompact")), [])

    def test_new_log_takes_complete_lines(self) -> None:
        self.write(".ninja_log", b"# ninja log v6\n0\t1\t2\tglobs.stamp\taa\n")
        self.write(".ninja_log.recompact", b"# ninja log v6\n" + b"1\t2\t3\tdir;x/[a].obj\tff\n" * 20)
        _restore(self.binary_dir)
        lines = (self.binary_dir / ".ninja_log").read_text(encoding="utf-8").splitlines()
        self.assertIn("0\t1\t2\tglobs.stamp\taa", lines)
        self.assertEqual(lines.count("1\t2\t3\tdir;x/[a].obj\tff"), 20)
        self.assertEqual(list(self.binary_dir.glob("*.recompact")), [])

    def test_leftover_beside_a_live_log_is_dropped(self) -> None:
        self.write(".ninja_deps", b"live deps that are longer")
        self.write(".ninja_deps.recompact", b"old")
        self.write(".ninja_log", b"# ninja log v6\n" + b"1\t2\t3\ta.obj\tff\n" * 5)
        self.write(".ninja_log.recompact", b"# ninja")
        _restore(self.binary_dir)
        self.assertEqual((self.binary_dir / ".ninja_deps").read_bytes(), b"live deps that are longer")
        self.assertEqual((self.binary_dir / ".ninja_log").read_bytes().count(b"a.obj"), 5)
        self.assertEqual(list(self.binary_dir.glob("*.recompact")), [])


# ------------------------------------------------------------------------------
# `sw_check_image_imports_copied`(cmake/Modules/Build/PEImports.cmake) 검사 — 이미지의 import 표를 따라가 설치 폴더의 DLL 이 모두 서드파티 폴더에 같은 바이트로 있는지 답한다. 표를 읽지 못하면 "아니다" 다.
# 링크 뒤 배포 스크립트(cmake/ScriptMode/DeployModuleRuntimeDLLs.cmake)는 "안 한다" 인 이미지에서 vcpkg 를 띄우지 않고 끝난다.
# ------------------------------------------------------------------------------
def _make_image(import_names: list[str], magic: int = 0x20B, delay_import: bool = False) -> bytes:
    """import 표만 든 가장 작은 PE32+ 이미지 — 머리, 절 하나(RVA 0x1000 → 파일 0x200), import 디렉터리 표(20 바이트 줄 + 0 으로 찬 끝 줄), 이름 글."""
    section_rva, section_offset = 0x1000, 0x200
    table_size = (len(import_names) + 1) * 20
    table, cursor = b"", table_size
    for name in import_names:
        table += struct.pack("<IIIII", 0, 0, 0, section_rva + cursor, section_rva)   # 넷째 칸이 이름 RVA
        cursor += len(name) + 1
    data = table + bytes(20) + b"".join(name.encode("ascii") + b"\0" for name in import_names)
    optional = bytearray(240)
    struct.pack_into("<H", optional, 0, magic)
    struct.pack_into("<I", optional, 108, 16)   # 데이터 디렉터리 수
    if import_names:
        struct.pack_into("<II", optional, 112 + 8 * 1, section_rva, table_size)
    if delay_import:
        struct.pack_into("<II", optional, 112 + 8 * 13, section_rva, 32)
    dos = bytearray(64)
    dos[:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, len(dos))   # e_lfanew
    coff = struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, len(optional), 0x2022)
    section = struct.pack("<8sIIIIIIHHI", b".rdata", len(data), section_rva, len(data), section_offset, 0, 0, 0, 0, 0x40000040)
    return (bytes(dos) + b"PE\0\0" + coff + bytes(optional) + section).ljust(section_offset, b"\0") + data


class ImageImportsTest(unittest.TestCase):
    """실제 모듈 DLL 과의 대조는 빌드 폴더가 있어야 해 여기 없다 — 지어 낸 이미지로 표 읽기 · 따라가기 · "모르면 한다" 를 본다."""

    # 설치 폴더: libpq 는 libssl 을 다시 import 한다. broken.dll 은 이미지가 아니다.
    INSTALLED = {"sqlite3.dll": _make_image(["KERNEL32.dll"]), "libpq.dll": _make_image(["LIBSSL.dll", "KERNEL32.dll"]),
                 "libssl.dll": _make_image([]), "broken.dll": b"not an image", "readme.txt": b""}

    def _write_folders(self, folder: Path, image: bytes, copied: dict[str, bytes]) -> None:
        for name, files in (("installed", self.INSTALLED), ("bin", copied)):
            (folder / name).mkdir()
            for file_name, content in files.items():
                (folder / name / file_name).write_bytes(content)
        (folder / "Module.dll").write_bytes(image)

    def _is_copied(self, image: bytes, copied: tuple[str, ...] = (), stale: tuple[str, ...] = ()) -> str:
        """서드파티 폴더에 `copied` 는 설치 폴더와 같은 바이트로, `stale` 은 다른 바이트(옛 판)로 둔다."""
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            self._write_folders(folder, image, {file_name: self.INSTALLED[file_name] for file_name in copied} | {file_name: b"old" for file_name in stale})
            return _run_cmake_script("\n".join([
                f'include("{(PROJECT_ROOT / "cmake/Modules/Build/PEImports.cmake").as_posix()}")',
                f'sw_check_image_imports_copied("{(folder / "Module.dll").as_posix()}" "{(folder / "installed").as_posix()}" "{(folder / "bin").as_posix()}" copied)',
                'message(NOTICE "copied=[${copied}]")',
            ]) + "\n")["copied"]

    def test_image_without_installed_imports_has_nothing_to_deploy(self) -> None:
        self.assertEqual("ON", self._is_copied(_make_image(["KERNEL32.dll", "Engine.dll", "VCRUNTIME140D.dll"])))
        self.assertEqual("ON", self._is_copied(_make_image([])))
        self.assertEqual("ON", self._is_copied(_make_image([f"api-ms-win-crt-{index}.dll" for index in range(70)])))   # 표를 두 번에 나눠 읽는다(64 줄씩)

    def test_missing_import_is_found_in_any_case_and_place(self) -> None:
        self.assertEqual("OFF", self._is_copied(_make_image(["KERNEL32.dll", "SQLite3.DLL"])))
        self.assertEqual("OFF", self._is_copied(_make_image(["libpq.dll", "KERNEL32.dll"])))
        self.assertEqual("OFF", self._is_copied(_make_image([f"api-ms-win-crt-{index}.dll" for index in range(70)] + ["sqlite3.dll"])))

    def test_copied_means_every_followed_import_has_the_same_bytes(self) -> None:
        self.assertEqual("ON", self._is_copied(_make_image(["KERNEL32.dll", "SQLite3.DLL"]), copied=("sqlite3.dll",)))
        self.assertEqual("ON", self._is_copied(_make_image(["libpq.dll"]), copied=("libpq.dll", "libssl.dll")))
        self.assertEqual("OFF", self._is_copied(_make_image(["libpq.dll"]), copied=("libpq.dll",)), "libpq 가 import 하는 libssl 이 빠졌다")
        self.assertEqual("OFF", self._is_copied(_make_image(["libpq.dll", "sqlite3.dll"]), copied=("libpq.dll", "libssl.dll")))
        self.assertEqual("OFF", self._is_copied(_make_image(["libpq.dll"]), copied=("libpq.dll",), stale=("libssl.dll",)), "이름은 있는데 바이트가 다르다")

    def test_unreadable_image_counts_as_not_copied(self) -> None:
        plain = _make_image(["KERNEL32.dll"])
        for label, image in (("not an image", b"not an image"), ("empty", b""), ("PE32", _make_image(["KERNEL32.dll"], magic=0x10B)),
                             ("delay import", _make_image(["KERNEL32.dll"], delay_import=True)), ("cut inside the table", plain[:0x200 + 10]),
                             ("cut inside the name", plain[:-6]), ("bad name", _make_image(["a;b.dll"]))):
            with self.subTest(case=label):
                self.assertEqual("OFF", self._is_copied(image))
        self.assertEqual("OFF", self._is_copied(_make_image(["broken.dll"]), copied=("broken.dll",)), "따라간 설치 DLL 의 표를 읽지 못했다")

    def test_deploy_script_leaves_before_vcpkg_when_nothing_is_left_to_copy(self) -> None:
        """없는 vcpkg 경로를 준다 — 띄우려 했다면 스크립트가 진다. 스테이지 폴더와 잠금 파일도 생기지 않는다."""
        for label, imports, copied in (("nothing imported", ["KERNEL32.dll", "Engine.dll"], ()), ("already copied", ["libpq.dll"], ("libpq.dll", "libssl.dll"))):
            with self.subTest(case=label), tempfile.TemporaryDirectory() as name:
                folder = Path(name)
                self._write_folders(folder, _make_image(imports), {file_name: self.INSTALLED[file_name] for file_name in copied})
                _run_cmake_script("\n".join([
                    f'set(MODULE_FILE "{(folder / "Module.dll").as_posix()}")', f'set(STAGE_DIR "{(folder / "stage" / "Module").as_posix()}")',
                    f'set(BIN_DIR "{(folder / "bin").as_posix()}")', f'set(VCPKG_EXECUTABLE "{(folder / "no-such-vcpkg").as_posix()}")',
                    f'set(INSTALLED_BIN_DIR "{(folder / "installed").as_posix()}")',
                    f'include("{(PROJECT_ROOT / "cmake/ScriptMode/DeployModuleRuntimeDLLs.cmake").as_posix()}")',
                ]) + "\n")
                self.assertEqual(sorted(path.name for path in folder.iterdir()), ["Module.dll", "bin", "installed"])
                self.assertEqual(sorted(path.name for path in (folder / "bin").iterdir()), sorted(copied))


if __name__ == "__main__":
    unittest.main()
