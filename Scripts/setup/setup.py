#!/usr/bin/env python3
"""
Scripts/setup/setup.py

개발 PC 설치의 입구 하나(언리얼 Setup.bat 자리). 도구 경로를 Config/Environment/toolchain_config.json · parser_config.json 에 적고
git 훅을 깔고, 프리셋의 웹 · Android Tools 경로가 설정의 판과 같은지 본다. 캐시가 유효하면 다시 쓰고, 비었거나 깨졌을 때만 탐색 · 다운로드한다.

  py -3 -m Scripts setup                       # configure 가 부르는 꼴(DetectToolchain.cmake)
  py -3 -m Scripts setup --install             # LLVM · vcpkg 가 없으면 Tools/ 에 받고, 있는 LLVM 키트에 빠진 clang-tidy · lldb 를 더한다
  py -3 -m Scripts setup --platform web        # Tools/emsdk (emsdk install · activate)
  py -3 -m Scripts setup --platform android    # Tools/JDK + Tools/Android (명령줄 도구 → NDK · 플랫폼 · 빌드 도구)
  py -3 -m Scripts setup --platform all
"""

from __future__ import annotations

import argparse
import json
import logging
import platform
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

# Scripts/ → sys.path (common 패키지 부트스트랩)
from common.command import Command, ScriptContext  # noqa: E402
from common.clang_format import ensure_clang_format
from common.config_file import read_optional_config, require_config
from common.toolchain_config import load_toolchain_config
from common.project_constants import (
    DIR_CONFIG_ENV,
    FILE_PARSER_CONFIG,
    FILE_PARSER_DEFAULTS,
    FILE_TOOLCHAIN_CONFIG,
    KEY_CLANG_FLAGS,
    KEY_LIBCLANG_DLL_PATH,
    KEY_LLVM_PATH,
    KEY_MSVC_TOOLS_DIR,
    KEY_NINJA_PATH,
    KEY_PARSER_ARGS_DEFAULT,
    KEY_PARSER_ARGS_EXTRA,
    KEY_PARSER_ARGS_FORCE_INCLUDE,
    KEY_PARSER_ARGS_PLATFORM,
    KEY_PARSER_ARGS_SECTION,
    KEY_PATHS,
    KEY_TUNING,
    KEY_VCPKG_ROOT,
    KEY_WINDOWS_SDK_DIR,
    KEY_WINDOWS_SDK_VERSION,
)
from common.paths import get_project_root, normalize_path
from common.host_platform import is_windows_host, HOST
from common.tool_search import get_or_find_cached, is_vcpkg_root
from common.exit_code import ExitCode  # noqa: E402
from generate.generator_output import write_generated_file
from generate.toolchain_variables import generate_toolchain_cmake
from setup.toolchain_detect import (
    find_msvc_path,
    find_windows_sdk_path,
    setup_ninja,
)
from setup.llvm import find_lib_clang_dll_path, is_minimal_llvm_root
from setup.platform_sdk import PlatformSdk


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
    """parser_args, paths, tuning 등 중첩 스키마 구조를 정규화합니다."""
    out = dict(raw)
    args_section = _as_dict(out.get(KEY_PARSER_ARGS_SECTION))
    out[KEY_PARSER_ARGS_SECTION] = {
        KEY_PARSER_ARGS_DEFAULT: list(args_section.get(KEY_PARSER_ARGS_DEFAULT, [])),
        KEY_PARSER_ARGS_PLATFORM: _as_dict(args_section.get(KEY_PARSER_ARGS_PLATFORM)),
        KEY_PARSER_ARGS_EXTRA: list(args_section.get(KEY_PARSER_ARGS_EXTRA, [])),
        KEY_PARSER_ARGS_FORCE_INCLUDE: list(args_section.get(KEY_PARSER_ARGS_FORCE_INCLUDE, [])),
    }
    out[KEY_PATHS] = _as_dict(out.get(KEY_PATHS))
    out[KEY_CLANG_FLAGS] = _as_dict(out.get(KEY_CLANG_FLAGS))
    out[KEY_TUNING] = _as_dict(out.get(KEY_TUNING))
    return out


# ==============================================================================
# 1) 설정용 Dataclass
# ==============================================================================
@dataclass
class EngineConfig:
    target_platform: str
    target_arch: str
    llvm_path: str
    libclang_dll_path: str
    windows_sdk_dir: str
    windows_sdk_version: str
    msvc_tools_dir: str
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
            from setup.llvm import setup_llvm

            path = setup_llvm(allow_bootstrap=self.install)
            llvm_path = normalize_path(path or "")

        libclang_path = get_or_find_cached(
            self.existing_config, KEY_LIBCLANG_DLL_PATH, find_lib_clang_dll_path, llvm_path
        )
        if llvm_path:
            ensure_clang_format(llvm_path, allow_download=True)
        return llvm_path, libclang_path

    def _resolve_windows_sdk(self) -> tuple[str, str, str]:
        sdk_directory = self.existing_config.get(KEY_WINDOWS_SDK_DIR, "")
        sdk_version = self.existing_config.get(KEY_WINDOWS_SDK_VERSION, "")

        if is_windows_host() and (not sdk_directory or not Path(sdk_directory).exists()):
            sdk_directory, sdk_version = find_windows_sdk_path()
        elif not is_windows_host():
            sdk_directory, sdk_version = "", ""

        msvc_path = get_or_find_cached(self.existing_config, KEY_MSVC_TOOLS_DIR, find_msvc_path)
        return sdk_directory, sdk_version, msvc_path

    def _resolve_tools(self) -> tuple[str, str]:
        cached_vcpkg = self.existing_config.get(KEY_VCPKG_ROOT, "")
        # --install 은 캐시를 건너뛴다. 다른 OS 에서 부트스트랩한 트리에 이 OS 의 실행 파일을 만드는 일은 setup_vcpkg 가 한다.
        if not self.install and cached_vcpkg and is_vcpkg_root(cached_vcpkg):
            vcpkg_path = normalize_path(str(cached_vcpkg))
        else:
            from setup.vcpkg import setup_vcpkg

            path = setup_vcpkg(allow_bootstrap=self.install)   # 허락이 없어도 vcpkg_auto_bootstrap · SW_VCPKG_AUTO_BOOTSTRAP 을 본다
            vcpkg_path = normalize_path(str(path)) if path else ""

        ninja_found = get_or_find_cached(self.existing_config, KEY_NINJA_PATH, lambda: normalize_path(setup_ninja() or ""))
        ninja_path = normalize_path(str(ninja_found)) if ninja_found else ""

        return vcpkg_path, ninja_path

    def _install_pre_commit_hook(self) -> None:
        # 훅 설치 실패를 경고로 넘기면 커밋 검사 없이 커밋하게 된다 — 멈춘다.
        from setup.git_hooks import install_pre_commit_hook

        if install_pre_commit_hook(self.project_root):
            self.logger.info("[Environment] Installed git pre-commit hook (Scripts/lint/lint.py).")

    def run(self) -> EngineConfig:
        llvm_path, libclang_path = self._resolve_llvm()
        sdk_directory, sdk_version, msvc_path = self._resolve_windows_sdk()
        vcpkg_path, ninja_path = self._resolve_tools()

        config = EngineConfig(
            target_platform=HOST.key,
            target_arch=platform.machine().lower(),
            llvm_path=llvm_path,
            libclang_dll_path=libclang_path,
            windows_sdk_dir=sdk_directory,
            windows_sdk_version=sdk_version,
            msvc_tools_dir=msvc_path,
            vcpkg_root=vcpkg_path,
            ninja_path=ninja_path,
        )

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
        로컬 parser_config.json 에 이 기계에 딸린 값만 씁니다 — paths.* 와 parser_args.extra · force_include 중 기본값과 다른 것.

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

        seed_paths = _as_dict(seed.get(KEY_PATHS))
        local_paths = {key: value for key, value in _as_dict(local.get(KEY_PATHS)).items() if seed_paths.get(key) != value}

        parser_data: dict[str, Any] = {}
        if args_data:
            parser_data[KEY_PARSER_ARGS_SECTION] = args_data
        if local_paths:
            parser_data[KEY_PATHS] = local_paths

        # 바뀌었을 때만 쓴다 — 모든 리플렉션 단계가 이 파일에 기대므로(ReflectionCodeGen.cmake), 같은 내용을 configure 마다 다시 쓰면
        # 프리셋 하나를 구성할 때마다 모든 빌드 트리의 파서가 전부 다시 돌았다(파일은 소스 트리 하나를 빌드 트리 여럿이 같이 본다).
        written = write_generated_file(self.parser_config_file, json.dumps(parser_data, indent=4), tag="Environment", quiet=True)
        self.logger.info(
            f"[Environment] {'Wrote' if written else 'Unchanged'} {DIR_CONFIG_ENV}/{FILE_PARSER_CONFIG} "
            f"(platform '{target_os}', machine-local: {len(local_paths)} path(s), {len(args_data)} argument list(s); "
            f"everything else comes from {FILE_PARSER_DEFAULTS})."
        )


class SetupCommand(Command):
    name = "setup"
    help = "개발 PC 설치 입구 — 도구체인 탐색 · 캐시, git 훅, 프리셋 대조(--install: LLVM · vcpkg 받기, --platform web|android|all: 플랫폼 SDK 받기)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument(
            "--force",
            action="store_true",
            help="기존 캐시를 무시하고 설정을 처음부터 다시 탐색합니다.",
        )
        parser.add_argument("--install", action="store_true", help="LLVM · vcpkg 가 없으면 Tools/ 에 받는다. 못 받으면 실패로 끝난다.")
        parser.add_argument("--platform", choices=["web", "android", "all"], help="웹 · Android 빌드 도구도 Tools/ 아래에 받는다(판은 search_paths.defaults.json)")
        parser.add_argument("--sync-claude-json", action="store_true", help="~/.claude.json 의 드라이브 글자 대소문자만 다른 프로젝트 키들의 mcpServers 를 합집합으로 맞춘다(setup/mcp_config_sync.py)")
        # configure 는 이 뒤에 늘 ToolchainVars.cmake 를 만든다 — 같은 프로세스에서 해 파이썬을 한 번 덜 띄운다(DetectToolchain.cmake).
        parser.add_argument("--cmake-vars", type=Path, help="toolchain_config.json 을 CMake set() 목록으로도 쓴다(generate/toolchain_variables.py)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        logging.basicConfig(level=logging.INFO, format="%(message)s")
        if args.sync_claude_json:
            from setup.mcp_config_sync import sync_mcp_config

            logging.info(f"[Environment] ~/.claude.json: 맞춘 키 {sync_mcp_config(Path.home() / '.claude.json')} 개")
            return ExitCode.PASSED

        # 프리셋은 JSON 이라 search_paths 를 못 읽는다. NDK · emsdk 판이 경로에 한 번 더 적히므로 configure 마다 둘이 같은지 본다.
        sdk = PlatformSdk()
        sdk.require_presets_match()

        config = EnvironmentSetupManager(force_refresh=args.force, install=args.install).run()
        if args.install and not (config.llvm_path and config.vcpkg_root):
            logging.error("[Environment] --install: LLVM 또는 vcpkg 를 얻지 못했다(위 줄이 이유다)")
            return ExitCode.FAILURE
        if args.platform in ("web", "all"):
            sdk.install_web()
        if args.platform in ("android", "all"):
            sdk.install_android()
        if args.cmake_vars:
            generate_toolchain_cmake(args.cmake_vars)
        return ExitCode.PASSED

