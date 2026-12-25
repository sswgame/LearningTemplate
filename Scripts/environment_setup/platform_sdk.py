#!/usr/bin/env python3
"""
Scripts/environment_setup/platform_sdk.py

웹 · Android 빌드 도구를 Tools/ 아래에 받는다(LLVM · Ninja 와 같은 자리, .gitignore 대상).
판과 주소는 Config/Environment/SearchPaths.defaults.json 이 정본이다.

  py -3 -m Scripts setup --platform web|android|all   # 명령은 setup 하나다(setup.py)

라이브러리(Dawn · Tint)는 여기가 아니라 ThirdParty/dawn 이 vcpkg 로 받는다.
프리셋은 JSON 이라 이 설정을 읽지 못한다. NDK 판이 경로에 한 번 더 적히므로 `setup` 이 돌 때마다 둘이 같은지 본다(require_presets_match).
"""

from __future__ import annotations

import os
import shutil
from pathlib import Path

from common.config_file import require_config, require_value  # noqa: E402
from common.tool_download import ensure_cached_download, extract_archive_safe, resolve_tools_subdir, tools_cache_dir  # noqa: E402
from common.toolchain_config import load_search_paths  # noqa: E402
from common.host_platform import is_windows_host  # noqa: E402
from common.git import checkout_pin_commit, require_commit_sha, run_git_or_raise  # noqa: E402
from common.run_process import ProcessResult, run_process  # noqa: E402
from common.project_constants import CMAKE_PRESETS_FILE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402


PRESET_FILE = get_project_root() / CMAKE_PRESETS_FILE


def _find_jdk_home(root: Path) -> Path | None:
    """@p root 아래 다 푼 JDK 의 홈(`<판 폴더>`, `lib/modules` 가 있다). 없으면 None."""
    return next((modules.parents[1] for modules in sorted(root.glob("*/lib/modules")) if modules.is_file()), None)


def _require_succeeded(result: ProcessResult, what: str) -> None:
    """설치 명령이 지면 멈춘다(`check=True` 와 같은 자리, 반만 깔린 도구로 빌드하지 않는다)."""
    if not result.succeeded:
        raise RuntimeError(f"[PlatformSdk] {what} 실패(종료 {result.return_code}) {result.stderr}".rstrip())


class PlatformSdk:
    """설정 한 벌(SearchPaths)을 읽어 웹 · Android 도구를 받는다. 값이 없으면 KeyError 로 멈춘다(폴백 없음)."""

    def __init__(self) -> None:
        self._search = load_search_paths()
        self._host_key = "windows" if is_windows_host() else "linux"

    def require(self, key: str) -> str:
        value = self._search.get(key)
        if not value:
            raise KeyError(f"[Config Error] Missing required key '{key}' in SearchPaths config")
        if isinstance(value, dict):
            value = value.get(self._host_key)
            if not value:
                raise KeyError(f"[Config Error] '{key}' has no '{self._host_key}' entry")
        return str(value)

    def install_web(self) -> Path:
        root = resolve_tools_subdir("emsdk_tools_subdir", self._search)
        version = self.require("emsdk_version")
        commit = require_commit_sha(self.require("emsdk_git_commit"), "PlatformSdk")
        if not (root / ".git").is_dir():
            root.mkdir(parents=True, exist_ok=True)
            run_git_or_raise(["init", "-q", str(root)])
            run_git_or_raise(["-C", str(root), "remote", "add", "origin", self.require("emsdk_git_url")])
        checkout_pin_commit(root, commit, shallow=True)
        tool = str(root / ("emsdk.bat" if is_windows_host() else "emsdk"))
        for action in ("install", "activate"):
            _require_succeeded(run_process([tool, action, version], cwd=root, capture=False), f"emsdk {action} {version}")
        print(f"[PlatformSdk] emsdk {version}: {root}")
        return root

    def install_jdk(self) -> Path:
        """
        `Tools/<jdk>` 에 JDK 를 받아 그 홈(`<판 폴더>`)을 돌려준다. 빈 임시 폴더에 다 푼 뒤 이름을 바꿔 옮긴다(`setup_render_doc` 과 같다) — 제자리에 풀다 끊기면
        `bin/java` 만 있는 반쪽 JDK 가 남고, `bin/java` 로 판정하면 다음 실행이 그것을 설치로 본다. 설치 판정은 다 푼 JDK 에만 있는 `lib/modules` 다.
        """
        root = resolve_tools_subdir("jdk_tools_subdir", self._search)
        folder_name = f"jdk-{self.require('jdk_version')}"   # Temurin 압축의 맨 위 폴더 이름
        if (home := _find_jdk_home(root)) is not None and home.name == folder_name:
            return home
        if root.exists() and any(root.iterdir()):   # 사람이 둔 것일 수 있다 — 지우지 않고 멈춘다
            raise RuntimeError(f"[PlatformSdk] {root} 가 있지만 다 푼 {folder_name}(lib/modules)가 없습니다. 폴더를 치운 뒤 다시 설치하세요")
        url = self.require("jdk_download_urls")
        archive = ensure_cached_download(url, tools_cache_dir() / f"jdk-{self.require('jdk_version').replace('+', '_')}-{self._host_key}{'.zip' if is_windows_host() else '.tar.gz'}",
                                         self.require("jdk_sha256"), label="JDK")
        staging = root.with_name(f"_{root.name}_staging")   # 같은 볼륨이라 rename 이 한 번에 옮긴다
        shutil.rmtree(staging, ignore_errors=True)
        extract_archive_safe(archive, staging)
        if _find_jdk_home(staging) is None:
            raise RuntimeError(f"[PlatformSdk] JDK 압축에 <판>/lib/modules 가 없습니다: {archive}")
        if root.exists():
            root.rmdir()   # 위에서 빈 폴더임을 봤다
        staging.rename(root)
        return _find_jdk_home(root)

    def install_android(self) -> Path:
        java_home = self.install_jdk()
        root = resolve_tools_subdir("android_sdk_tools_subdir", self._search)
        latest = root / "cmdline-tools" / "latest"
        # 폴더 이름(`latest`)에 판이 없어, 푼 압축본의 SHA-256 을 안에 적고 고정 값과 견준다.
        archive_sha256 = self.require("android_cmdline_tools_sha256")
        stamp = latest / ".sw_archive_sha256"
        if latest.is_dir() and (not stamp.is_file() or stamp.read_text(encoding="utf-8") != archive_sha256):
            raise RuntimeError(f"[PlatformSdk] {latest} 는 고정한 cmdline-tools 판이 아닙니다. 폴더를 치운 뒤 다시 설치하세요")
        if not latest.is_dir():
            archive = ensure_cached_download(self.require("android_cmdline_tools_urls"), tools_cache_dir() / f"android-cmdline-tools-{self._host_key}.zip",
                                             archive_sha256, label="Android")
            staging = root / "cmdline-tools" / "_staging"
            shutil.rmtree(staging, ignore_errors=True)
            extract_archive_safe(archive, staging)
            (staging / "cmdline-tools" / stamp.name).write_text(archive_sha256, encoding="utf-8")
            (staging / "cmdline-tools").rename(latest)
            shutil.rmtree(staging, ignore_errors=True)
        # sdkmanager 는 Android CLI(`android sdk`)로 넘기는 껍데기가 됐고, Windows 배치 인자 분리가 `ndk;<판>` 의 `;` 를 끊어 "not found" 를 내고도 0 으로 끝났다.
        # 새 CLI 를 셸 없이 부르고(꾸러미 경로는 `/`), 끝나면 폴더를 대조한다 — 종료 코드만 믿지 않는다.
        android_cli = latest / "bin" / ("android.exe" if is_windows_host() else "android")
        env = dict(os.environ, JAVA_HOME=str(java_home))
        packages = {
            f"ndk/{self.require('android_ndk_version')}": root / "ndk" / self.require("android_ndk_version"),
            f"platforms/android-{self.require('android_platform')}": root / "platforms" / f"android-{self.require('android_platform')}",
            f"build-tools/{self.require('android_build_tools')}": root / "build-tools" / self.require("android_build_tools"),
            "platform-tools": root / "platform-tools",
        }
        _require_succeeded(run_process([android_cli, f"--sdk={root}", "sdk", "install", *packages], capture=False, environment=env), "android sdk install")
        missing = [name for name, folder in packages.items() if not folder.is_dir()]
        if missing:
            raise RuntimeError(f"[PlatformSdk] Android packages not installed after `android sdk install`: {', '.join(missing)}")
        print(f"[PlatformSdk] Android SDK: {root} (NDK {self.require('android_ndk_version')}, JDK {java_home})")
        return root


    def require_presets_match(self) -> None:
        """프리셋의 Tools 경로가 설정의 판 · 폴더와 같은지 봅니다. 다르면 ValueError 로 멈춘다(엉뚱한 NDK · emsdk 로 짓지 않게)."""
        list_preset = require_value(require_config(PRESET_FILE), "configurePresets", list, PRESET_FILE)
        presets = {preset["name"]: preset for preset in list_preset}
        ndk_home = f"${{sourceDir}}/{self.require('android_sdk_tools_subdir')}/ndk/{self.require('android_ndk_version')}"
        emsdk_home = f"${{sourceDir}}/{self.require('emsdk_tools_subdir')}"
        list_expected = [
            ("Android-Shipping", "environment", "ANDROID_NDK_HOME", ndk_home),
            ("Android-Shipping", "cacheVariables", "VCPKG_CHAINLOAD_TOOLCHAIN_FILE", f"{ndk_home}/build/cmake/android.toolchain.cmake"),
            ("Web-Shipping", "environment", "EMSDK", emsdk_home),
            ("Web-Shipping", "cacheVariables", "VCPKG_CHAINLOAD_TOOLCHAIN_FILE", f"{emsdk_home}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake"),
        ]
        list_mismatch = []
        for preset_name, section, key, expected in list_expected:
            actual = presets[preset_name][section][key]
            if actual != expected:
                list_mismatch.append(f"{preset_name}.{section}.{key} = {actual} (expected {expected})")
        if list_mismatch:
            raise ValueError("[PlatformSdk] CMakePresets.json does not match Config/Environment/SearchPaths: " + "; ".join(list_mismatch))
        print("[PlatformSdk] presets match the configured emsdk · NDK")

