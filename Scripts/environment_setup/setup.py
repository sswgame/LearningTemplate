#!/usr/bin/env python3
"""
Scripts/environment_setup/setup.py

개발 PC 설치의 입구 하나(언리얼 Setup.bat 자리). 도구 경로를 Config/Environment/toolchain_config.json · parser_config.json 에 적고
git 훅을 깔고, 프리셋의 웹 · Android Tools 경로가 설정의 판과 같은지 본다. 캐시가 유효하면 다시 쓰고, 비었거나 깨졌을 때만 탐색 · 다운로드한다.

  py -3 -m Scripts setup                       # configure 가 부르는 꼴(DetectToolchain.cmake)
  py -3 -m Scripts setup --install             # LLVM · vcpkg · RenderDoc(Windows) 이 없으면 Tools/ 에 받고, 있는 LLVM 키트에 빠진 clang-tidy · lldb 를 더한다
  py -3 -m Scripts setup --platform web        # Tools/emsdk (emsdk install · activate)
  py -3 -m Scripts setup --platform android    # Tools/JDK + Tools/Android (명령줄 도구 → NDK · 플랫폼 · 빌드 도구)
  py -3 -m Scripts setup --platform all
"""

from __future__ import annotations

import argparse
import json
import logging
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

# Scripts/ → sys.path (common 패키지 부트스트랩)
from common.script_command import Command, ScriptContext  # noqa: E402
from common.clang_format import ensure_clang_format
from common.config_file import read_optional_config, require_config
from common.shared_file_update import lock_shared_file
from common.toolchain_config import load_toolchain_config
from common.project_constants import (
    DIR_CONFIG_ENV,
    FILE_PARSER_CONFIG,
    FILE_PARSER_DEFAULTS,
    FILE_TOOLCHAIN_CONFIG,
    KEY_CLANG_FLAGS,
    KEY_LLVM_PATH,
    KEY_NINJA_PATH,
    KEY_PARSER_ARGS_DEFAULT,
    KEY_PARSER_ARGS_EXTRA,
    KEY_PARSER_ARGS_FORCE_INCLUDE,
    KEY_PARSER_ARGS_PLATFORM,
    KEY_PARSER_ARGS_SECTION,
    KEY_TUNING,
    KEY_VCPKG_ROOT,
    KEY_WINDOWS_SDK_DIR,
    KEY_WINDOWS_SDK_VERSION,
)
from common.project_paths import get_project_root, normalize_path
from common.host_platform import host_machine, is_windows_host, HOST
from environment_setup.tool_search import get_or_find_cached, is_vcpkg_root
from common.exit_code import ExitCode  # noqa: E402
from generators.generator_output import write_generated_file
from generators.toolchain_cmake_variables import generate_toolchain_cmake
from environment_setup.toolchain_detect import (
    find_manifest_tool_path,
    find_windows_sdk_path,
    setup_ninja,
    setup_render_doc,
)
from environment_setup.llvm import find_lib_clang_dll_path, is_minimal_llvm_root
from environment_setup.platform_sdk import PlatformSdk


def _as_dict(value: Any) -> dict:
    return value if isinstance(value, dict) else {}


def _union_str_list(base: Any, extra: Any) -> list[str]:
    combined: list[str] = []
    if isinstance(base, list):
        combined.extend(str(item) for item in base)
    if isinstance(extra, list):
        combined.extend(str(item) for item in extra)
    return list(dict.fromkeys(combined))


def _normalize_parser_config(raw: dict) -> dict:
    """parser_args, clang_flags, tuning 등 중첩 스키마 구조를 정규화합니다."""
    out = dict(raw)
    args_section = _as_dict(out.get(KEY_PARSER_ARGS_SECTION))
    out[KEY_PARSER_ARGS_SECTION] = {
        KEY_PARSER_ARGS_DEFAULT: list(args_section.get(KEY_PARSER_ARGS_DEFAULT, [])),
        KEY_PARSER_ARGS_PLATFORM: _as_dict(args_section.get(KEY_PARSER_ARGS_PLATFORM)),
        KEY_PARSER_ARGS_EXTRA: list(args_section.get(KEY_PARSER_ARGS_EXTRA, [])),
        KEY_PARSER_ARGS_FORCE_INCLUDE: list(args_section.get(KEY_PARSER_ARGS_FORCE_INCLUDE, [])),
    }
    out[KEY_CLANG_FLAGS] = _as_dict(out.get(KEY_CLANG_FLAGS))
    out[KEY_TUNING] = _as_dict(out.get(KEY_TUNING))
    return out


# ==============================================================================
# 1) 설정용 Dataclass
# ==============================================================================
# CMake 는 도구 경로를 이 표(toolchain_config.json → ToolchainVars.cmake)로만 받고 스스로 찾지 않는다. 키는 늘 모두 쓰고, 빈 값은 "이 호스트에 없다" 다.
# 언리얼 UBT 가 SDK 경로를 플랫폼 SDK 설정 한 곳에서 읽는 자리다. 탐색이 CMake 에도 있으면 두 쪽이 다른 도구를 집는다.
@dataclass
class EngineConfig:
    target_platform: str
    target_arch: str
    llvm_path: str
    libclang_dll_path: str
    windows_sdk_dir: str
    windows_sdk_version: str
    manifest_tool_path: str
    vcpkg_root: str
    ninja_path: str


# ==============================================================================
# 2) 통합 환경 구성 매니저 (Class)
# ==============================================================================
class EnvironmentSetupManager:
    def __init__(self, force_refresh: bool = False, install: bool = False) -> None:
        self.force_refresh = force_refresh
        self.install = install
        self.project_root = get_project_root()
        self.config_dir = self.project_root / DIR_CONFIG_ENV
        self.toolchain_config_file = self.config_dir / FILE_TOOLCHAIN_CONFIG
        self.parser_config_file = self.config_dir / FILE_PARSER_CONFIG

        self.logger = logging.getLogger("Environment")
        self.existing_config: dict[str, Any] = {}
        if not self.force_refresh:
            self.existing_config = load_toolchain_config() or {}  # 처음 실행은 캐시가 없다

    # 도구 탐색 함수는 "없음" 을 빈 값으로 돌려준다. 예외는 탐색 중 실패(받기 · 풀기 · 잘못된 설정)이므로 삼키지 않고 멈춘다 —
    # 경고 한 줄로 넘기면 빈 경로가 toolchain_config 에 적혀 다음 configure 가 엉뚱한 자리에서 깨진다.
    def _resolve_llvm(self) -> tuple[str, str]:
        cached_llvm = self.existing_config.get(KEY_LLVM_PATH, "")
        # --install 은 캐시를 건너뛴다. setup_llvm 만 이미 있는 키트에 빠진 clang-tidy · 디버거를 더한다.
        if not self.install and cached_llvm and is_minimal_llvm_root(cached_llvm):
            llvm_path = normalize_path(str(cached_llvm))
        else:
            from environment_setup.llvm import setup_llvm

            path = setup_llvm(allow_bootstrap=self.install)
            llvm_path = normalize_path(path or "")

        # 캐시에서 받지 않는다 — LLVM 이 바뀌면 옛 키트의 DLL 이 새 키트의 libclang.lib 와 짝지어진다. 고른 LLVM 안에서만 찾는다.
        libclang_path = find_lib_clang_dll_path(llvm_path) if llvm_path else ""
        if llvm_path:
            ensure_clang_format(llvm_path, allow_download=True)
        return llvm_path, libclang_path

    def _resolve_windows_sdk(self) -> tuple[str, str]:
        sdk_directory = self.existing_config.get(KEY_WINDOWS_SDK_DIR, "")
        sdk_version = self.existing_config.get(KEY_WINDOWS_SDK_VERSION, "")

        # 캐시의 판은 그 판의 헤더 폴더(Include/<판>)가 있을 때만 쓴다 — SDK 를 올리고 옛 판을 지우면 폴더는 남아도 판이 사라진다
        is_cached_usable = bool(sdk_directory and sdk_version and (Path(sdk_directory) / "Include" / sdk_version).is_dir())
        if is_windows_host() and is_cached_usable is False:
            sdk_directory, sdk_version = find_windows_sdk_path()
        elif not is_windows_host():
            sdk_directory, sdk_version = "", ""
        return sdk_directory, sdk_version

    def _resolve_tools(self) -> tuple[str, str]:
        cached_vcpkg = self.existing_config.get(KEY_VCPKG_ROOT, "")
        # --install 은 캐시를 건너뛴다. 다른 OS 에서 부트스트랩한 트리에 이 OS 의 실행 파일을 만드는 일은 setup_vcpkg 가 한다.
        if not self.install and cached_vcpkg and is_vcpkg_root(cached_vcpkg):
            vcpkg_path = normalize_path(str(cached_vcpkg))
        else:
            from environment_setup.vcpkg import setup_vcpkg

            path = setup_vcpkg(allow_bootstrap=self.install)   # 허락이 없어도 vcpkg_auto_bootstrap · SW_VCPKG_AUTO_BOOTSTRAP 을 본다
            vcpkg_path = normalize_path(str(path)) if path else ""

        ninja_found = get_or_find_cached(self.existing_config, KEY_NINJA_PATH, lambda: normalize_path(setup_ninja() or ""))
        ninja_path = normalize_path(str(ninja_found)) if ninja_found else ""

        return vcpkg_path, ninja_path

    def _install_pre_commit_hook(self) -> None:
        # 훅 설치 실패를 경고로 넘기면 커밋 검사 없이 커밋하게 된다 — 멈춘다.
        from environment_setup.git_hooks import install_pre_commit_hook

        if install_pre_commit_hook(self.project_root):
            self.logger.info("[Environment] Installed git pre-commit hook (Scripts/lint/lint.py).")

    def run(self) -> EngineConfig:
        llvm_path, libclang_path = self._resolve_llvm()
        sdk_directory, sdk_version = self._resolve_windows_sdk()
        vcpkg_path, ninja_path = self._resolve_tools()

        config = EngineConfig(
            target_platform=HOST.key,
            target_arch=host_machine(),
            llvm_path=llvm_path,
            libclang_dll_path=libclang_path,
            windows_sdk_dir=sdk_directory,
            windows_sdk_version=sdk_version,
            # 캐시에서 받지 않고 매번 푼다 — LLVM · SDK 가 바뀌면 옛 값이 남는다(파일 몇 개만 본다)
            manifest_tool_path=find_manifest_tool_path(sdk_directory, sdk_version),
            vcpkg_root=vcpkg_path,
            ninja_path=ninja_path,
        )

        with lock_shared_file(self.toolchain_config_file):   # update_toolchain_config 와 같은 잠금 — 나란히 도는 setup 의 한 키 쓰기와 엇갈리지 않게
            should_write = write_generated_file(self.toolchain_config_file, json.dumps(asdict(config), indent=4), tag="Environment", quiet=True)

        self._update_parser_config(config.target_platform)
        self._install_pre_commit_hook()

        self.logger.info(
            f"[Environment] Resolved {DIR_CONFIG_ENV}/{FILE_TOOLCHAIN_CONFIG} for OS '{HOST.name}':"
        )
        for key, value in asdict(config).items():
            self.logger.info(f"  - {key:22}: {value}")
        self.logger.info(
            f"  - config_file          : {normalize_path(str(self.toolchain_config_file))} "
            f"({'updated' if should_write else 'unchanged'})"
        )
        return config

    def _update_parser_config(self, target_os: str) -> None:
        """
        로컬 parser_config.json 에 이 기계에 딸린 값만 씁니다 — parser_args.extra · force_include 중 기본값과 다른 것.

        주의: 기본값 전체를 로컬에 복사하면 로컬이 키마다 이기므로, 나중에 커밋된 기본값을 고쳐도 이 기계는 옛 값을 계속 쓴다
        (예: `flag_ops_marker` 가 바뀌면 옛 로컬 값 때문에 FlagOps 우산이 비어 Engine 빌드가 깨진다). 파서도 같은 규칙으로 읽는다
        (ParserConfig::load — 다른 키는 경고하고 버린다). 나머지는 모두 parser_config.defaults.json 에서 온다.
        """
        seed_raw = require_config(self.project_root / DIR_CONFIG_ENV / FILE_PARSER_DEFAULTS)
        local_raw = read_optional_config(self.parser_config_file)

        seed = _normalize_parser_config(seed_raw)
        local = _normalize_parser_config({} if local_raw is None else local_raw)   # 로컬 오버라이드는 처음엔 없다

        seed_args = _as_dict(seed.get(KEY_PARSER_ARGS_SECTION))
        local_args = _as_dict(local.get(KEY_PARSER_ARGS_SECTION))
        args_data: dict[str, list[str]] = {}
        for list_key in (KEY_PARSER_ARGS_EXTRA, KEY_PARSER_ARGS_FORCE_INCLUDE):
            seed_items = set(_union_str_list(seed_args.get(list_key), []))
            local_only = [item for item in _union_str_list(local_args.get(list_key), []) if item not in seed_items]
            if local_only:
                args_data[list_key] = local_only

        parser_data: dict[str, Any] = {}
        if args_data:
            parser_data[KEY_PARSER_ARGS_SECTION] = args_data

        # 바뀌었을 때만 쓴다 — 모든 리플렉션 단계가 이 파일에 기대므로(ReflectionCodeGen.cmake), 같은 내용을 configure 마다 다시 쓰면
        # 프리셋 하나를 구성할 때마다 모든 빌드 트리의 파서가 전부 다시 돌았다(파일은 소스 트리 하나를 빌드 트리 여럿이 같이 본다).
        written = write_generated_file(self.parser_config_file, json.dumps(parser_data, indent=4), tag="Environment", quiet=True)
        self.logger.info(
            f"[Environment] {'Wrote' if written else 'Unchanged'} {DIR_CONFIG_ENV}/{FILE_PARSER_CONFIG} "
            f"(platform '{target_os}', machine-local: {len(args_data)} argument list(s); "
            f"everything else comes from {FILE_PARSER_DEFAULTS})."
        )


class SetupCommand(Command):
    name = "setup"
    help = "개발 PC 설치 입구 — 도구체인 탐색 · 캐시, git 훅, 프리셋 대조(--install: LLVM · vcpkg · RenderDoc 받기, --platform web|android|all: 플랫폼 SDK 받기)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument(
            "--force",
            action="store_true",
            help="기존 캐시를 무시하고 설정을 처음부터 다시 탐색합니다.",
        )
        parser.add_argument("--install", action="store_true", help="LLVM · vcpkg · RenderDoc(Windows) 이 없으면 Tools/ 에 받는다. 못 받으면 실패로 끝난다.")
        parser.add_argument("--platform", choices=["web", "android", "all"], help="웹 · Android 빌드 도구도 Tools/ 아래에 받는다(판은 search_paths.defaults.json)")
        # configure 는 이 뒤에 늘 ToolchainVars.cmake 를 만든다 — 같은 프로세스에서 해 파이썬을 한 번 덜 띄운다(DetectToolchain.cmake).
        parser.add_argument("--cmake-vars", type=Path, help="toolchain_config.json 을 CMake set() 목록으로도 쓴다(generators/toolchain_cmake_variables.py)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        logging.basicConfig(level=logging.INFO, format="%(message)s")
        # 프리셋은 JSON 이라 search_paths 를 못 읽는다. NDK · emsdk 판이 경로에 한 번 더 적히므로 configure 마다 둘이 같은지 본다.
        sdk = PlatformSdk()
        sdk.require_presets_match()

        config = EnvironmentSetupManager(force_refresh=args.force, install=args.install).run()
        if args.install and not (config.llvm_path and config.vcpkg_root):
            logging.error("[Environment] --install: LLVM 또는 vcpkg 를 얻지 못했다(위 줄이 이유다)")
            return ExitCode.FAILURE
        if args.install:   # 100MB 라 configure(--cmake-vars) 마다 받지 않고 --install 에서만 받는다
            setup_render_doc()
        if args.platform in ("web", "all"):
            sdk.install_web()
        if args.platform in ("android", "all"):
            sdk.install_android()
        if args.cmake_vars:
            generate_toolchain_cmake(args.cmake_vars)
        else:   # configure 가 부를 때(--cmake-vars)는 건너뛴다 — 프리셋마다 캐시 수십만 파일을 다시 훑게 된다
            from verify.clean_dev_caches import CacheEvictCommand

            try:
                CacheEvictCommand.main([])
            except SystemExit as stopped:   # 정책 칸 결함(ConfigError) — 캐시 정리라 설치를 막지 않는다
                logging.warning(f"[Environment] clean-dev-caches 가 멈췄다: {stopped} - 설치는 잇는다")
        return ExitCode.PASSED

