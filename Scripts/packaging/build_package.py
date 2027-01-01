"""
Scripts/packaging/build_package.py

배포 패키지 만들기(`build-package`) — Shipping 빌드 · 쿠킹 · 스테이징과 플랫폼 묶기(Android APK · 웹 묶음과 로컬 서버).
"""

from __future__ import annotations

import argparse
import functools
import http.server
import json
import os
import re
import shutil
import sys
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from common.command_output import output
from common.config_file import require_config, require_standalone_config, require_value
from common.file_store import file_sha256
from common.git import list_tree_changes, read_head_commit
from common.host_platform import HOST, executable_name, is_windows_host
from common.project_constants import (ANDROID_RELEASE_PRESET, ANDROID_SHIPPING_PRESET, CMAKE_PRESETS_FILE, DIR_CACHE, GAME_NAME, HOST_SHIPPING_CLIENT_PRESET,
                                      HOST_SHIPPING_SERVER_PRESET, WEB_SHIPPING_PRESET)
from common.project_paths import BIN_THIRD_PARTY_FOLDER, SOURCE_FOLDER, get_bin_dir
from common.run_process import ExitCode, run_process
from common.script_command import Command, CommandError, ScriptContext, collect_preset_variables, run_cmake
from common.tool_download import load_search_paths, resolve_tools_subdir
from assets.pack_files import (BUILD_RECORD_FILE_NAME, CHUNK_FOLDER_NAME, COOK_RECORD_FILE_NAME, LIST_DOMAIN_FOLDER_NAME, NOTICE_FILE_NAME, PACK_FOLDER_NAME,
                               PackageError, require_notice_file, select_staged_packs)


# ------------------------------------------------------------------------------
# @file build_package.py
# @brief Android 빌드 산출물(`lib<이름>.so` + 쿠킹한 팩)을 서명한 디버그 APK 하나로 묶는다 — 배포 구성(Android-Shipping) · 개발 구성(Android-Release, 자동화 실행기가 있다).
#
# NativeActivity 앱에 얇은 Java 뷰(`SWInputView`: 입력기 조합, 감사 P-4)만 얹은 구성이라 Gradle 을 쓰지 않는다. Java 를 컴파일하는 javac(`Tools/JDK`),
# dex 로 바꾸는 d8, 매니페스트를 이진 XML 로 바꾸고 자산을 담는 aapt2, 정렬하는 zipalign, 서명하는 apksigner(넷 다 `Tools/Android/build-tools/<판>`)와
# 디버그 키를 만드는 keytool(`Tools/JDK`)이다. 언리얼 · Godot 은 Gradle 프로젝트를 만들지만 그것은 Java 쪽(결제 · 알림 플러그인 · 의존 라이브러리)을 붙이기 위해서다 —
# 외부 Java 라이브러리(aar)를 붙일 일이 생기면 Gradle 로 옮긴다. 도구가 하나라도 없으면 멈춘다(dex 없는 APK 는 입력 뷰 클래스를 못 찾아 창이 서지 않는다).
#
# | 단계 | 도구 | 하는 일 |
# | --- | --- | --- |
# | manifest | (이 스크립트) | `cmake/Templates/AndroidManifest.xml` 틀을 `Config/Environment/AndroidPackage.json` 값으로 채운다 |
# | java | javac | `Source/Engine/Platform/Window/Android/Java/**/*.java` 를 android.jar 위에서 Java 8 바이트코드로(d8 이 최소 API 에 맞춰 내린다) |
# | dex | d8 | 클래스 파일을 `classes.dex` 로(`--release`, `--min-api` = 프리셋 최소 API) — APK 뿌리에 넣는다 |
# | link | aapt2 | 이진 매니페스트 + `assets/Packs/<하위 폴더>/*.pack`(압축하지 않는다 — AAsset 으로 바로 읽는다) + 서드파티 고지 `assets/THIRD_PARTY_NOTICES.txt` |
# | native | (zipfile) | `lib/<ABI>/lib<이름>.so` 를 압축하지 않고 넣는다(`extractNativeLibs=false` — 설치가 풀지 않고 APK 에서 바로 연다) |
# | align | zipalign | 압축하지 않은 항목 4 바이트, .so 는 페이지(`page_size_kb`, Android 15 의 16KB 페이지 기기) 경계 |
# | sign | keytool · apksigner | 디버그 키(`debug_keystore`, build/ 아래 — 저장소에 두지 않는다)로 서명하고 검증 |
#
# 판 · 경로의 정본: 대상 API · SDK 플랫폼(android.jar) · build-tools 판은 `Config/Environment/SearchPaths.defaults.json`
# (`android_target_sdk` · `android_platform` · `android_build_tools`), 최소 API · ABI 는 `CMakePresets.json` 의 묶는 프리셋(상속 사슬을 따라)의 `ANDROID_PLATFORM` · `ANDROID_ABI` 다.
# 같은 값을 두 번 적지 않는다. 값이 없으면 멈춘다(폴백 없음).
#
# 입구는 `py -3 -m Scripts build-package --platform Android` 하나다(`build_package.py`).
# ------------------------------------------------------------------------------
#: 패키징 값 파일과 매니페스트 틀(저장소 기준).
PACKAGE_CONFIG_PATH = Path("Config") / "Environment" / "AndroidPackage.json"
MANIFEST_TEMPLATE_PATH = Path("cmake/Templates/AndroidManifest.xml")   # 한 글로 적는다 — 조각으로 쪼개면 경로 옮기기(move-source)가 찾지 못한다
#: 앱 dex 에 담는 Java 소스 뿌리(패키지 폴더가 그 아래) — 엔진의 Android 창이 액티비티 클래스 로더로 찾는 클래스(`AndroidWindow::InputView::kJavaClassName`)다.
JAVA_SOURCE_ROOT = Path("Source/Engine/Platform/Window/Android/Java")
#: javac 가 내는 바이트코드 판 — d8 이 받는 판이고, android.jar 를 부트 클래스 경로로 쓰려면 9 아래여야 한다(`--release` 는 JDK 의 java.* 를 쓴다).
JAVA_LANGUAGE_LEVEL = "8"
#: APK 뿌리의 dex 이름(첫 dex — 런타임이 이 이름부터 연다).
DEX_FILE_NAME = "classes.dex"
#: 팩 확장자 — aapt2 가 압축하지 않게 한다(AAsset 이 오프셋으로 바로 읽는다).
PACK_EXTENSION = "pack"
#: 매니페스트 `android:screen_orientation` 이 받는 값(Android 문서의 열거, 기억) — 오타가 설치 뒤 조용히 기본값이 되지 않게 패키징에서 막는다.
SET_SCREEN_ORIENTATION: frozenset[str] = frozenset({
    "unspecified", "behind", "landscape", "portrait", "reverseLandscape", "reversePortrait", "sensorLandscape", "sensorPortrait",
    "userLandscape", "userPortrait", "sensor", "fullSensor", "nosensor", "user", "fullUser", "locked",
})
#: 디버그 키의 고정 값 — Android SDK 의 debug.keystore 와 같은 이름 · 암호(기억). 배포 서명이 아니다.
DEBUG_KEY_ALIAS = "androiddebugkey"
DEBUG_KEY_PASSWORD = "android"
DEBUG_KEY_DISTINGUISHED_NAME = "CN=Android Debug,O=Android,C=US"
DEBUG_KEY_VALIDITY_DAYS = 10000
#: 매니페스트 틀의 자리 `${이름}`.
PLACEHOLDER_PATTERN = re.compile(r"\$\{([A-Za-z]+)\}")


class ApkError(CommandError):
    """단계 하나가 실패했다. 메시지가 `[package] FAILED` 줄의 이유다."""


@dataclass(frozen=True)
class ApkSettings:
    """APK 의 값. 설정 파일과 프리셋에서 모은다."""

    application_id: str
    label: str
    lib_name: str
    version_code: int
    version_name: str
    screen_orientation: str
    vulkan_version: str
    page_size_kb: int
    debug_keystore: Path
    min_sdk: int
    target_sdk: int
    abi: str


def _require_key(config: dict[str, Any], key: str, source: str) -> Any:
    """@p config 의 @p key 입니다. 없거나 비면 ApkError(폴백 없음)."""
    value = config.get(key)
    if value is None or value == "":
        raise ApkError(f"{source}: missing required key '{key}'")
    return value


def read_preset_android(list_preset: list[dict[str, Any]], preset_name: str) -> tuple[int, str]:
    """프리셋 @p preset_name(상속 사슬 포함)의 최소 API(`ANDROID_PLATFORM` = `android-<N>`)와 ABI 입니다."""
    cache_variables = collect_preset_variables(list_preset, preset_name)
    platform = str(_require_key(cache_variables, "ANDROID_PLATFORM", f"{preset_name}.cacheVariables"))
    match = re.fullmatch(r"android-(\d+)", platform)
    if match is None:
        raise ApkError(f"{preset_name}.cacheVariables.ANDROID_PLATFORM is '{platform}' - expected android-<api level>")
    return int(match.group(1)), str(_require_key(cache_variables, "ANDROID_ABI", f"{preset_name}.cacheVariables"))


def read_target_sdk(search: dict[str, Any]) -> int:
    """
    매니페스트에 적을 대상 API(`android_target_sdk`)입니다. 묶는 SDK 플랫폼(`android_platform` — `37` · `37.2` 꼴, 앞 수가 API 레벨)보다 높으면 ApkError 입니다.
    android.jar 가 모르는 API 를 대상으로 적으면 그 판의 동작 변경은 받으면서 그 API 로 컴파일하지는 않은 APK 가 된다.
    """
    platform = re.fullmatch(r"(\d+)(?:\.\d+)?", str(search.get("android_platform") or ""))
    target_sdk = str(search.get("android_target_sdk") or "")
    if platform is None or not target_sdk.isdigit():
        raise ApkError("SearchPaths: android_platform (<api>[.<minor>]) and android_target_sdk (<api>) are required")
    if int(target_sdk) > int(platform.group(1)):
        raise ApkError(f"target API {target_sdk} (SearchPaths android_target_sdk) is above the SDK platform {platform.group(0)} (android_platform)")
    return int(target_sdk)


def resolve_settings(config: dict[str, Any], game: str, min_sdk: int, target_sdk: int, abi: str, project_root: Path) -> ApkSettings:
    """설정 @p config 의 값입니다(앱 id 는 접두사 + 게임 @p game). 틀린 방향 · 판 순서는 ApkError."""
    source = str(PACKAGE_CONFIG_PATH)
    orientation = str(_require_key(config, "screen_orientation", source))
    if orientation not in SET_SCREEN_ORIENTATION:
        raise ApkError(f"{source}: screen_orientation '{orientation}' is not an Android screenOrientation value")
    if target_sdk < min_sdk:
        raise ApkError(f"target API {target_sdk} (SearchPaths android_target_sdk) is below the minimum API {min_sdk} (preset ANDROID_PLATFORM)")
    application_id = str(_require_key(config, "application_id_prefix", source)) + re.sub(r"[^a-z0-9_]", "", game.lower())
    if re.fullmatch(r"[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+", application_id) is None:
        raise ApkError(f"{source}: application id '{application_id}' is not a valid Java package name")
    return ApkSettings(
        application_id=application_id,
        label=str(_require_key(config, "label", source)),
        lib_name=str(_require_key(config, "lib_name", source)),
        version_code=int(_require_key(config, "version_code", source)),
        version_name=str(_require_key(config, "version_name", source)),
        screen_orientation=orientation,
        vulkan_version=str(_require_key(config, "vulkan_version", source)),
        page_size_kb=int(_require_key(config, "page_size_kb", source)),
        debug_keystore=project_root / str(_require_key(config, "debug_keystore", source)),
        min_sdk=min_sdk,
        target_sdk=target_sdk,
        abi=abi,
    )


def render_manifest(template: str, settings: ApkSettings) -> str:
    """매니페스트 틀의 `${이름}` 자리를 채운 글입니다. 모르는 자리가 남으면 ApkError(빈 값으로 넘기지 않는다)."""
    map_value = {
        "applicationId": settings.application_id,
        "versionCode": str(settings.version_code),
        "versionName": settings.version_name,
        "vulkanVersion": settings.vulkan_version,
        "label": settings.label,
        "screenOrientation": settings.screen_orientation,
        "libName": settings.lib_name,
    }
    list_unknown = sorted({name for name in PLACEHOLDER_PATTERN.findall(template) if name not in map_value})
    if list_unknown:
        raise ApkError(f"{MANIFEST_TEMPLATE_PATH}: unknown placeholders {', '.join(list_unknown)}")
    return PLACEHOLDER_PATTERN.sub(lambda match: map_value[match.group(1)], template)


class AndroidTools:
    """build-tools · 플랫폼 · JDK 의 실행 파일입니다. 없으면 ApkError(설치 `py -3 -m Scripts setup --platform android`)."""

    def __init__(self, search: dict[str, Any]) -> None:
        sdk_root = resolve_tools_subdir("android_sdk_tools_subdir", search)
        build_tools_version = str(search.get("android_build_tools") or "")
        platform = str(search.get("android_platform") or "")
        if not build_tools_version or not platform:
            raise ApkError("SearchPaths: android_build_tools and android_platform are required")
        build_tools = sdk_root / "build-tools" / build_tools_version
        self.target_sdk = read_target_sdk(search)
        self.android_jar = sdk_root / "platforms" / f"android-{platform}" / "android.jar"
        self.aapt2 = build_tools / executable_name("aapt2")
        self.zipalign = build_tools / executable_name("zipalign")
        self.apksigner = build_tools / ("apksigner.bat" if is_windows_host() else "apksigner")
        self.d8 = build_tools / ("d8.bat" if is_windows_host() else "d8")
        list_java = sorted(resolve_tools_subdir("jdk_tools_subdir", search).glob("*/bin/java*"))
        if not list_java:
            raise ApkError("no JDK under Tools/JDK - install with py -3 -m Scripts setup --platform android")
        self.java_home = list_java[0].parents[1]
        self.keytool = self.java_home / "bin" / executable_name("keytool")
        self.javac = self.java_home / "bin" / executable_name("javac")
        list_missing = [str(path) for path in (self.android_jar, self.aapt2, self.zipalign, self.apksigner, self.d8, self.keytool, self.javac) if not path.is_file()]
        if list_missing:
            raise ApkError("missing Android tools (py -3 -m Scripts setup --platform android): " + ", ".join(list_missing))

    def run(self, step: str, command: list[str | Path]) -> None:
        """@p command 를 JDK 를 잡은 환경으로 돌립니다(apksigner 는 java 를 찾는다). 0 이 아니면 ApkError."""
        environment = dict(os.environ, JAVA_HOME=str(self.java_home))
        environment["PATH"] = str(self.java_home / "bin") + os.pathsep + environment.get("PATH", "")
        completed = run_process(command, environment=environment)
        if not completed.succeeded:
            raise ApkError(f"{step}: {Path(str(command[0])).name} exited {completed.return_code}: {(completed.stderr or completed.stdout).strip()}")


def _ensure_debug_keystore(tools: AndroidTools, keystore: Path) -> None:
    """디버그 키가 없으면 만듭니다(build/ 아래 — 저장소 밖이다). 있으면 그대로 씁니다."""
    if keystore.is_file():
        return
    keystore.parent.mkdir(parents=True, exist_ok=True)
    tools.run("keystore", [tools.keytool, "-genkeypair", "-keystore", keystore, "-storepass", DEBUG_KEY_PASSWORD, "-alias", DEBUG_KEY_ALIAS,
                           "-keypass", DEBUG_KEY_PASSWORD, "-keyalg", "RSA", "-keysize", "2048", "-validity", str(DEBUG_KEY_VALIDITY_DAYS),
                           "-dname", DEBUG_KEY_DISTINGUISHED_NAME])


def collect_java_sources(project_root: Path) -> list[Path]:
    """앱 dex 에 담을 Java 소스(`JAVA_SOURCE_ROOT` 아래, 이름 순)입니다. 없으면 ApkError — 창이 찾는 입력 뷰 클래스가 빠진 APK 를 만들지 않는다."""
    list_source = sorted((project_root / JAVA_SOURCE_ROOT).rglob("*.java"))
    if not list_source:
        raise ApkError(f"no Java sources under {JAVA_SOURCE_ROOT} - the Android window needs its input view class in classes.dex")
    return list_source


def make_javac_command(javac: Path, android_jar: Path, classes_dir: Path, list_source: list[Path]) -> list[str | Path]:
    """@p list_source 를 android.jar 위에서 컴파일해 @p classes_dir 에 클래스 파일을 내는 javac 명령입니다."""
    return [javac, "-source", JAVA_LANGUAGE_LEVEL, "-target", JAVA_LANGUAGE_LEVEL, "-bootclasspath", android_jar, "-classpath", android_jar,
            "-encoding", "UTF-8", "-Xlint:-options", "-Werror", "-d", classes_dir, *list_source]


def make_d8_command(d8: Path, android_jar: Path, min_sdk: int, dex_dir: Path, list_class: list[Path]) -> list[str | Path]:
    """@p list_class 를 최소 API @p min_sdk 의 `classes.dex` 하나로 @p dex_dir 에 내는 d8 명령입니다(`--release` — 디버그 정보 없이)."""
    return [d8, "--release", "--min-api", str(min_sdk), "--lib", android_jar, "--output", dex_dir, *list_class]


def _compile_dex(tools: AndroidTools, project_root: Path, work_dir: Path, min_sdk: int) -> Path:
    """Java 소스를 javac · d8 로 `classes.dex` 하나로 만들고 그 경로를 돌려줍니다."""
    list_source = collect_java_sources(project_root)
    classes_dir = work_dir / "classes"
    dex_dir = work_dir / "dex"
    classes_dir.mkdir(parents=True)
    dex_dir.mkdir(parents=True)
    tools.run("java", make_javac_command(tools.javac, tools.android_jar, classes_dir, list_source))
    list_class = sorted(classes_dir.rglob("*.class"))
    if not list_class:
        raise ApkError(f"java: javac produced no class files from {len(list_source)} sources")
    tools.run("dex", make_d8_command(tools.d8, tools.android_jar, min_sdk, dex_dir, list_class))
    dex = dex_dir / DEX_FILE_NAME
    if not dex.is_file():
        raise ApkError(f"dex: d8 did not write {dex}")
    return dex


def _add_dex(apk_path: Path, dex: Path) -> None:
    """@p dex 를 APK 뿌리(`classes.dex`)에 더합니다. 압축해도 된다 — 런타임이 풀어 최적화한다."""
    with zipfile.ZipFile(apk_path, "a") as archive:
        archive.write(dex, DEX_FILE_NAME, compress_type=zipfile.ZIP_DEFLATED)


def _add_native_library(apk_path: Path, library: Path, abi: str) -> None:
    """@p library 를 `lib/<ABI>/` 에 압축하지 않고 더합니다(`extractNativeLibs=false` 는 저장 항목만 바로 연다)."""
    with zipfile.ZipFile(apk_path, "a") as archive:
        archive.write(library, f"lib/{abi}/{library.name}", compress_type=zipfile.ZIP_STORED)


def stage_assets(assets_dir: Path, packs_dir: Path, list_pack: list[Path], notice: Path) -> None:
    """APK 의 `assets/` 가 될 폴더에 팩(`Bin/Packs` 와 같은 하위 폴더 배치)과 서드파티 고지를 베낍니다."""
    for pack in list_pack:
        destination = assets_dir / PACK_FOLDER_NAME / pack.relative_to(packs_dir)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(pack, destination)
    shutil.copy2(notice, assets_dir / notice.name)


def _make_apk(game: str, preset_name: str, build_dir: Path, packs_dir: Path, project_root: Path, *, include_automation: bool) -> Path:
    """프리셋 @p preset_name 으로 지은 게임 @p game 의 서명한 디버그 APK 를 `<buildDir>/Apk/<게임>-debug.apk` 에 만들고 그 경로를 돌려줍니다.

    @p include_automation 은 자동화 전용 팩(dev)을 담을지다 — 배포 묶기는 거짓, 자동화 실행기가 있는 개발 구성(`--development`)은 참.
    """
    try:
        notice = require_notice_file(build_dir / "Bin")
    except PackageError as error:
        raise ApkError(str(error)) from error
    search = load_search_paths()
    tools = AndroidTools(search)
    preset_path = project_root / CMAKE_PRESETS_FILE
    min_sdk, abi = read_preset_android(require_value(require_config(preset_path), "configurePresets", list, preset_path), preset_name)
    config = require_config(project_root / PACKAGE_CONFIG_PATH)
    settings = resolve_settings(config, game, min_sdk, tools.target_sdk, abi, project_root)

    library = build_dir / "Intermediate" / "Lib" / f"lib{settings.lib_name}.so"  # 공유 라이브러리는 CMAKE_LIBRARY_OUTPUT_DIRECTORY(cmake/Modules/Config/BuildFolders.cmake 의 SW_LINK_LIBRARY_DIR)로 간다
    if not library.is_file():
        raise ApkError(f"{library} not found - build the {preset_name} preset first")
    try:
        list_pack = select_staged_packs(project_root, packs_dir, game, include_automation=include_automation)
    except PackageError as error:
        raise ApkError(str(error)) from error

    work_dir = build_dir / "Apk" / game
    shutil.rmtree(work_dir, ignore_errors=True)
    assets_dir = work_dir / "assets"
    stage_assets(assets_dir, packs_dir, list_pack, notice)
    manifest = work_dir / "AndroidManifest.xml"
    manifest.write_text(render_manifest((project_root / MANIFEST_TEMPLATE_PATH).read_text(encoding="utf-8"), settings), encoding="utf-8")

    output.detail(f"[package] apkjava + dex (min API {settings.min_sdk})")
    dex = _compile_dex(tools, project_root, work_dir, settings.min_sdk)

    unaligned = work_dir / "unaligned.apk"
    aligned = work_dir / "aligned.apk"
    signed = build_dir / "Apk" / f"{game}-debug.apk"
    output.detail(f"[package] apklink {settings.application_id} (API {settings.min_sdk}..{settings.target_sdk}, {settings.screen_orientation})")
    tools.run("link", [tools.aapt2, "link", "-o", unaligned, "-I", tools.android_jar, "--manifest", manifest, "--min-sdk-version", str(settings.min_sdk),
                       "--target-sdk-version", str(settings.target_sdk), "--debug-mode", "-A", assets_dir, "-0", PACK_EXTENSION])
    _add_dex(unaligned, dex)
    _add_native_library(unaligned, library, settings.abi)
    output.detail(f"[package] apkalign ({settings.page_size_kb} KB pages)")
    tools.run("align", [tools.zipalign, "-f", "-P", str(settings.page_size_kb), "4", unaligned, aligned])
    _ensure_debug_keystore(tools, settings.debug_keystore)
    output.detail("[package] apk sign (debug key)")
    tools.run("sign", [tools.apksigner, "sign", "--ks", settings.debug_keystore, "--ks-pass", f"pass:{DEBUG_KEY_PASSWORD}", "--key-pass", f"pass:{DEBUG_KEY_PASSWORD}",
                       "--ks-key-alias", DEBUG_KEY_ALIAS, "--out", signed, aligned])
    tools.run("verify", [tools.apksigner, "verify", signed])
    return signed


# ------------------------------------------------------------------------------
# @file build_package.py
# @brief Web-Shipping 빌드 산출물(App.js · App.wasm + 쿠킹한 팩)을 브라우저에 올릴 폴더 하나로 묶고, 로컬에서 띄울 서버를 연다.
#
# | 단계 | 도구 | 하는 일 |
# | --- | --- | --- |
# | packs | Emscripten `tools/file_packager.py` | 기동 필수 팩(도메인 폴더의 공용 팩 · 그 게임 팩, 청크 목록은 기본 팩 안에 있다)과 빌드 기록을 `packs.data` 와 로더 `packs.js` 로 — 가상 파일 시스템 `/Packs/<하위 폴더>`(웹의 실행 파일은 `/App`, PosixFileSystem) |
# | chunks | (shutil) | 미룬 청크 팩(`Bin/Packs/chunks` 의 씬 청크 · 공유 청크)은 `Packs/chunks/` 에 낱개 파일로 — 씬을 열 때 엔진이 fetch 한다(`WebPackChunkSource`) |
# | page | (이 스크립트) | `index.html` — `#canvas`(WebWindow::kCanvasSelector) 하나, `Module` → 팩 로더(`packs*.js`) 모두 → `App.js` 순서 |
# | copy | (shutil) | `App.js` · `App.wasm` · 서드파티 고지(`THIRD_PARTY_NOTICES.txt`) |
#
# `_serve` 는 교차 출처 격리 헤더(COOP `same-origin` · COEP `require-corp`)를 주는 정적 서버다 — 엔진이 pthread(SharedArrayBuffer)라 그 헤더가 없으면 기동하지 못한다.
# 배포 서버도 같은 두 헤더를 줘야 한다. 유니티 WebGL 의 Build 폴더(.data + 로더 + .wasm)와 같은 모양이다(기억).
# 첫 화면은 기동 필수 팩만 받는다. 나머지는 언리얼 청크 pak · 유니티 Addressables 처럼 씬을 열 때 받는다(쿠커가 씬 단위로 나눈다, `PackSceneChunkPlan`).
#
# 입구는 `py -3 -m Scripts build-package --platform Web [--serve]` 하나다(`build_package.py`). 배포 확인 `web-package-check` 도 같은 묶기를 쓴다.
# ------------------------------------------------------------------------------
PRESET_NAME = WEB_SHIPPING_PRESET
#: 빌드가 내는 두 파일 — pthread 판 Emscripten 은 작업자 JS 를 따로 두지 않고 App.js 가 작업자도 띄운다.
LIST_APP_FILE_NAME = ("App.js", "App.wasm")
#: 팩이 놓일 가상 파일 시스템 자리 — 웹의 실행 파일 경로가 `/App` 이라 실행 파일 옆 `Packs` 다(App 이 exeDir/Packs 를 먼저 찾는다).
VIRTUAL_PACK_FOLDER = f"/{PACK_FOLDER_NAME}"
PACK_DATA_NAME = "packs.data"
#: `file_packager` 는 한 묶음이 2046 MB 를 넘으면 나눠 `packs_1.data` · `packs_1.js` … 를 더 낸다(emsdk `tools/file_packager.py` PRELOAD_DATA_FILE_LIMIT) — 페이지는 나온 로더를 모두 싣는다(`write_web_page`).
PACK_LOADER_NAME = "packs.js"
FILE_PACKAGER_PATH = Path("Tools") / "emsdk" / "upstream" / "emscripten" / "tools" / "file_packager.py"
DEFAULT_PORT = 8080
#: WebAssembly SIMD 확인 모듈 — `() -> v128` 함수 하나(i32.const 0 · i8x16.splat · i8x16.popcnt). 빌드가 `-msimd128` 이라(Architecture.cmake)
#: SIMD 가 없는 브라우저는 App.wasm 을 컴파일하지 못하고 빈 화면이 된다 — 띄우기 전에 이것을 검증해 안내를 보인다(wasm-feature-detect 의 simd 검사와 같은 바이트).
SIMD_PROBE_BYTES = "0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10, 10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11"
#: 페이지 틀. `reporter` 는 배포 페이지에서 비고, 확인 페이지(`web-package-check` 의 check.html)만 보고 스크립트를 넣는다 — Module 을 만든 뒤 · App.js 앞.
#: 팩 로더 · App.js 는 SIMD 확인을 지난 뒤 차례대로(async = false) 붙인다.
INDEX_HTML = """<!doctype html>
<html lang="ko">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title}</title>
<style>html, body {{ margin: 0; height: 100%; background: #000; overflow: hidden; }} #canvas {{ display: block; width: 100%; height: 100%; }}</style>
</head>
<body>
<canvas id="canvas" tabindex="-1"></canvas>
<script>
var Module = {{
    canvas: document.getElementById("canvas"),
    print: (text) => console.log(text),
    printErr: (text) => console.error(text),
}};
</script>
{reporter}<script>
(function () {{
    var simdProbe = new Uint8Array([{simd_probe}]);
    if (typeof WebAssembly !== "object" || WebAssembly.validate(simdProbe) === false) {{
        document.body.innerHTML = '<p id="unsupported" style="color: #ddd; font: 16px sans-serif; padding: 24px;">'
            + "이 브라우저는 WebAssembly SIMD 를 지원하지 않아 게임을 열 수 없습니다. 최신 Chrome · Edge · Firefox · Safari 로 여세요.</p>";
        console.error("WebAssembly SIMD is not supported - App.wasm is built with -msimd128");
        return;
    }}
    {scripts}.forEach(function (source) {{
        var script = document.createElement("script");
        script.src = source;
        script.async = false;
        document.body.appendChild(script);
    }});
}})();
</script>
</body>
</html>
""".replace("{simd_probe}", SIMD_PROBE_BYTES)


class WebPackageError(CommandError):
    """단계 하나가 실패했다. 메시지가 `[package] FAILED` 줄의 이유다."""


def write_web_page(folder: Path, page_name: str, title: str, reporter: str = "") -> None:
    """묶음 폴더에 페이지를 쓴다 — 그 폴더에 있는 팩 로더를 모두, 그 뒤에 App.js 를 싣는다."""
    loader = Path(PACK_LOADER_NAME)
    list_loader = sorted((path.name for path in folder.glob(f"{loader.stem}*{loader.suffix}")), key=lambda name: (len(name), name))
    if PACK_LOADER_NAME not in list_loader:
        raise WebPackageError(f"{folder / PACK_LOADER_NAME} not found - the page cannot load the packs")
    (folder / page_name).write_text(INDEX_HTML.format(title=title, scripts=json.dumps([*list_loader, "App.js"]), reporter=reporter), encoding="utf-8", newline="\n")


def make_web_package(game: str, build_dir: Path, packs_dir: Path, out_dir: Path, project_root: Path, *, include_automation: bool) -> Path:
    """`outDir` 에 브라우저 폴더를 만든다. 산출물이 없으면 멈춘다(빠진 것을 둔 폴더는 기동하지 못한다).

    @p include_automation 은 자동화 전용 팩(dev)을 담을지다 — 배포 묶기는 거짓, 시나리오를 돌리는 개발 빌드 묶기(`web-package-check --scenario`)는 참.
    """
    list_app_file = [build_dir / "Bin" / name for name in LIST_APP_FILE_NAME]
    list_missing = [str(path) for path in list_app_file if path.is_file() is False]
    if list_missing:
        raise WebPackageError(f"{', '.join(list_missing)} not found - build the {PRESET_NAME} preset first")
    try:
        notice = require_notice_file(build_dir / "Bin")
        list_pack = select_staged_packs(project_root, packs_dir, game, include_automation=include_automation)
    except PackageError as error:
        raise WebPackageError(str(error)) from error
    file_packager = project_root / FILE_PACKAGER_PATH
    if file_packager.is_file() is False:
        raise WebPackageError(f"{file_packager} not found - install the web SDK (py -3 -m Scripts setup --platform web)")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True)
    # file_packager 는 `원본@가상경로` 로 파일마다 자리를 받는다 — 팩 폴더의 다른 팩(다른 게임 · 지난 쿠킹)은 담지 않는다.
    # 미룬 청크는 낱개 파일로 `Packs/chunks/` 에 둔다 — 엔진이 씬을 열 때 페이지 기준 `Packs/chunks/<팩>` 을 fetch 해 같은 가상 자리에 쓴다.
    list_deferred = [pack for pack in list_pack if pack.parent.name == CHUNK_FOLDER_NAME]
    list_preload = [f"{pack.as_posix()}@{VIRTUAL_PACK_FOLDER}/{pack.relative_to(packs_dir).as_posix()}" for pack in list_pack if pack not in list_deferred]
    command = [sys.executable, str(file_packager), str(out_dir / PACK_DATA_NAME), "--preload", *list_preload, f"--js-output={out_dir / PACK_LOADER_NAME}", "--no-node"]
    result = run_process(command)
    if not result.succeeded:
        raise WebPackageError(f"file_packager failed ({result.return_code}): {result.stderr.strip() or result.stdout.strip()}")
    for file in (*list_app_file, notice):
        shutil.copy2(file, out_dir / file.name)
    if list_deferred:
        chunk_dir = out_dir / PACK_FOLDER_NAME / CHUNK_FOLDER_NAME
        chunk_dir.mkdir(parents=True)
        for pack in list_deferred:
            shutil.copy2(pack, chunk_dir / pack.name)
    write_web_page(out_dir, "index.html", game)
    return out_dir


class IsolatedRequestHandler(http.server.SimpleHTTPRequestHandler):
    """교차 출처 격리 헤더를 붙이는 정적 파일 처리기 — SharedArrayBuffer(pthread)가 그 헤더를 요구한다. `log_access` 를 끄면 접근 로그를 내지 않는다."""

    log_access = True

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002 — http.server 의 서명
        if self.log_access:
            super().log_message(format, *args)

    def end_headers(self) -> None:
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")  # 다시 묶은 App.wasm 을 브라우저가 옛것으로 쓰지 않게
        super().end_headers()


def _serve(folder: Path, port: int) -> None:
    """`folder` 를 localhost:`port` 로 띄운다(Ctrl+C 로 끝). localhost 는 보안 출처라 WebGPU 가 열린다."""
    handler = functools.partial(IsolatedRequestHandler, directory=str(folder))
    with http.server.ThreadingHTTPServer(("127.0.0.1", port), handler) as server:
        output.data(f"[package] serving {folder} at http://localhost:{port}/")
        server.serve_forever()


# ------------------------------------------------------------------------------
# @file build_package.py(`PackageCommand`)
# ------------------------------------------------------------------------------
#: 단계 이름 — 창이 `[package] step k/n <이름>` 으로 읽는다. 순서가 진행 순서다.
LIST_STEP_NAME: tuple[str, ...] = ("build", "cook", "stage", "verify")
#: 타깃마다 이 호스트의 Shipping 프리셋.
MAP_TARGET_PRESET: dict[str, str] = {"Client": HOST_SHIPPING_CLIENT_PRESET, "Server": HOST_SHIPPING_SERVER_PRESET}
#: 플랫폼마다 타깃의 Shipping 프리셋. Desktop 은 이 호스트다.
DESKTOP_PLATFORM = "Desktop"
WEB_PLATFORM = "Web"
ANDROID_PLATFORM = "Android"
MAP_PLATFORM_PRESET: dict[str, dict[str, str]] = {
    DESKTOP_PLATFORM: MAP_TARGET_PRESET,
    WEB_PLATFORM: {"Client": WEB_SHIPPING_PRESET},
    ANDROID_PLATFORM: {"Client": ANDROID_SHIPPING_PRESET},
}
#: `--development` 가 짓는 개발 구성 프리셋 — 자동화 실행기 · 콘솔이 있고 시나리오 팩을 담는, 배포하지 않는 기기 확인용 패키지다. 없는 플랫폼은 실패다.
MAP_DEVELOPMENT_PRESET: dict[str, dict[str, str]] = {
    ANDROID_PLATFORM: {"Client": ANDROID_RELEASE_PRESET},
}
MAP_TARGET_EXECUTABLE: dict[str, str] = {"Client": executable_name("App"), "Server": executable_name("Server")}
#: `ThirdParty/` 에서 담는 공유 라이브러리 확장자. Windows 배포는 정적 링크라 담는 DLL 이 없다(cmake/Toolchain/Vcpkg.cmake).
LIST_LIBRARY_SUFFIX: tuple[str, ...] = () if is_windows_host() else (HOST.shared_library_suffix,)
#: 쿠킹에만 쓰는 공유 라이브러리(파일 이름의 `lib` 를 뗀 줄기) — 셰이더 컴파일러(DXC). 개발 빌드만 `Bin/ThirdParty` 에 두고(`sw_deploy_runtime_dependencies`),
#: 배포 App 은 미리 쿠킹한 셰이더만 읽어 패키지에는 넣지 않는다(옛 빌드 폴더 · 개발 Bin 을 스테이징할 때를 거른다).
LIST_COOK_ONLY_LIBRARY_STEM: tuple[str, ...] = ("dxcompiler", "dxil", "dxildll")
#: 서버 실행 파일과 팩을 만드는 입력(저장소 기준). 여기에 고친 것 · 새 파일이 있으면 그 산출물은 HEAD 커밋의 것이 아니다. 문서 · 테스트와 저장소 안에 복사해 둔 팩은 보지 않는다.
LIST_BUILD_INPUT_PATH: tuple[str, ...] = (
    SOURCE_FOLDER, "Content", "Config", "cmake", "Scripts", "ThirdParty", "Tools", "CMakeLists.txt", "CMakePresets.json", "vcpkg.json",
)
#: 모드 설치 폴더(실행 파일 옆)와 배포 형태의 파일 — `ModSession` · `ModManifest::kFileName` · `ModPackBuilder::kPackFileName` 과 같은 이름.
MOD_FOLDER_NAME = "Mods"
#: 개발 명령 `mod.pack` 이 묶는 자리(Bin 기준) — 엔진 `ModSession` 의 내보내기 폴더(`kExportFolderName`)인 `<Bin>/ModPacks` 와 같다.
MOD_EXPORT_FOLDER = Path("ModPacks")
LIST_MOD_FILE_NAME: tuple[str, ...] = ("mod.xml", "content.pack")
#: 모드 id 의 형식(`ModManifest::isValidID` — 소문자 · 숫자 · `_`, 64 자까지). 경로를 id 로만 만들므로 형식부터 본다.
MOD_ID_PATTERN = re.compile(r"^[a-z0-9_]{1,64}$")


@dataclass
class PackageRequest:
    """한 번의 패키징 요청."""

    target: str
    rhi: str
    output_root: Path
    platform: str = DESKTOP_PLATFORM
    bin_dir: Path | None = None
    skip_build: bool = False
    skip_cook: bool = False
    received_pack_dir: Path | None = None   # 다른 기계에서 구운 팩 폴더(`--packs`). 있으면 이 빌드는 굽지 않는다
    development: bool = False   # `--development` — Shipping 대신 개발 구성(`MAP_DEVELOPMENT_PRESET`)
    list_mod_id: list[str] = field(default_factory=list)
    current_step: str = LIST_STEP_NAME[0]
    list_copied: list[Path] = field(default_factory=list)


def _begin_step(request: PackageRequest, step_index: int) -> None:
    """`[package] step k/n <이름>` 한 줄을 찍고 지금 단계를 적는다(창의 진행 막대가 읽고, 실패 줄이 단계 이름을 쓴다)."""
    request.current_step = LIST_STEP_NAME[step_index]
    output.data(f"[package] step {step_index + 1}/{len(LIST_STEP_NAME)} {request.current_step}")


def make_staging_dir(request: PackageRequest, output_root: Path) -> Path:
    """`<산출 폴더>/<게임>-<타깃>` 입니다. 데스크톱이 아니면 타깃 대신 플랫폼 이름이다(그 플랫폼은 클라이언트뿐이다).
    개발 구성은 `-Development` 를 붙인다 — 배포 패키지를 덮지 않는다."""
    name = request.target if request.platform == DESKTOP_PLATFORM else request.platform
    return output_root / f"{GAME_NAME}-{name}{'-Development' if request.development else ''}"


def find_preset(request: PackageRequest) -> str:
    """요청의 프리셋(Shipping, `--development` 면 개발 구성)입니다. 그 플랫폼이 짓지 않는 구성 · 타깃 · 백엔드를 고르면 실패다(조용히 다른 것으로 짓지 않는다)."""
    map_preset = MAP_DEVELOPMENT_PRESET if request.development else MAP_PLATFORM_PRESET
    if request.platform not in map_preset:
        raise PackageError(f"platform {request.platform} has no development package (--development is for {', '.join(map_preset)})")
    preset = map_preset[request.platform].get(request.target)
    if preset is None:
        raise PackageError(f"platform {request.platform} does not build the {request.target} target")
    if request.platform != DESKTOP_PLATFORM and request.rhi:
        raise PackageError(f"platform {request.platform} has its own backend - leave --rhi empty (got '{request.rhi}')")
    return preset


def _is_cook_only_library(path: Path) -> bool:
    """쿠킹에만 쓰는 공유 라이브러리(`LIST_COOK_ONLY_LIBRARY_STEM`)면 True 입니다."""
    return path.stem.lower().removeprefix("lib") in LIST_COOK_ONLY_LIBRARY_STEM


def _is_third_party_library(path: Path) -> bool:
    """`ThirdParty/` 에서 패키지에 담는 공유 라이브러리(쿠킹 전용이 아닌 것)면 True 입니다."""
    return path.suffix.lower() in LIST_LIBRARY_SUFFIX and _is_cook_only_library(path) is False


def select_staged_entries(bin_dir: Path, target: str) -> list[Path]:
    """스테이징이 베끼는 Bin 의 항목입니다(그 타깃의 실행 파일, 쿠킹 전용을 뺀 `ThirdParty/` 공유 라이브러리, 서드파티 고지 — 없으면 실패). 팩은 `select_staged_packs` 가 고른다."""
    list_entry: list[Path] = []
    executable = bin_dir / MAP_TARGET_EXECUTABLE[target]
    if executable.is_file():
        list_entry.append(executable)
    third_party_dir = bin_dir / BIN_THIRD_PARTY_FOLDER
    if third_party_dir.is_dir():
        list_entry.extend(path for path in sorted(third_party_dir.iterdir()) if path.is_file() and _is_third_party_library(path))
    list_entry.append(require_notice_file(bin_dir))
    return list_entry


def select_staged_mods(bin_dir: Path, list_mod_id: list[str]) -> list[tuple[str, list[Path]]]:
    """패키지에 담는 모드입니다 — 모드마다 배포 형태(`mod.xml` + `content.pack`)의 파일. 형식이 틀린 id · 묶지 않은 모드는 실패다."""
    list_mod: list[tuple[str, list[Path]]] = []
    for mod_id in list_mod_id:
        if MOD_ID_PATTERN.match(mod_id) is None:
            raise PackageError(f"'{mod_id}' is not a mod id (lowercase letters, digits and _)")
        folder = bin_dir / MOD_EXPORT_FOLDER / mod_id
        list_file = [folder / name for name in LIST_MOD_FILE_NAME]
        list_missing = [path.name for path in list_file if path.is_file() is False]
        if list_missing:
            raise PackageError(f"mod '{mod_id}' is not packed ({', '.join(list_missing)} missing in {folder}) - run the dev command `mod.pack {mod_id}` first")
        list_mod.append((mod_id, list_file))
    return list_mod


def _measure_bytes(path: Path) -> int:
    """폴더 안 파일 크기의 합입니다."""
    return sum(file.stat().st_size for file in path.rglob("*") if file.is_file())


def _make_configure_definitions(request: PackageRequest) -> list[str]:
    """백엔드와 굽기 여부를 고르는 구성 값입니다(게임은 하나라 configure 가 `GAME_NAME` 을 쓴다). 굽기는 늘 적는다 — 빼면 앞서 `--packs` 로 끈 값이 캐시에 남아 다음 빌드가 팩을 굽지 않는다."""
    list_definition = [f"-DSW_COOK_PACKS={'ON' if request.received_pack_dir is None else 'OFF'}"]
    if request.rhi and request.target == "Client":
        list_definition.append(f"-DSW_SHIPPING_RHI_BACKEND={request.rhi}")
    return list_definition


def _make_cook_origin(project_root: Path) -> str:
    """굽기 기록의 첫 줄 `<커밋> <플랫폼>` 입니다. 입력(`LIST_BUILD_INPUT_PATH`)을 고친 채 구웠으면 커밋 뒤에 `+modified` 가 붙어 어느 기계도 받지 않는다."""
    modified = "+modified" if list_tree_changes(project_root, *LIST_BUILD_INPUT_PATH) else ""
    return f"{read_head_commit(project_root)}{modified} {HOST.name}"


def _list_pack_file_lines(pack_dir: Path) -> list[str]:
    """굽기 기록의 파일 줄 `<팩 폴더 기준 경로> <바이트> <sha256>` 들입니다. 굽는 쪽이 적고 받는 쪽이 받은 폴더에서 다시 만들어 견준다."""
    list_file = sorted((path.relative_to(pack_dir).as_posix(), path) for path in pack_dir.rglob("*") if path.is_file())
    return [f"{relative} {path.stat().st_size} {file_sha256(path)}" for relative, path in list_file if relative != COOK_RECORD_FILE_NAME]


def _require_sources_outside_staging(list_source: list[Path], staging_dir: Path) -> None:
    """스테이징이 베낄 폴더가 산출 폴더 안에 있으면 실패다 — 스테이징은 산출 폴더부터 비워, 베낄 것을 지운다."""
    for source in list_source:
        if source.resolve().is_relative_to(staging_dir.resolve()):
            raise PackageError(f"{source} is inside the package folder {staging_dir}, which staging empties first - move it elsewhere or pass another --output")


def _validate_received_packs(request: PackageRequest, project_root: Path) -> None:
    """다른 기계에서 구운 팩(`--packs`)이 이 체크아웃 · 플랫폼의 서버 팩이고 파일이 구운 그대로인지 빌드 앞에서 본다. 어긋나면 실패다."""
    pack_dir = request.received_pack_dir
    if pack_dir is None:
        return
    if request.target != "Server" or request.platform != DESKTOP_PLATFORM:
        raise PackageError(f"--packs takes server packs only (got --target {request.target} --platform {request.platform})")
    record_path = pack_dir / COOK_RECORD_FILE_NAME
    if record_path.is_file() is False:
        raise PackageError(f"{record_path} is missing - pass the {PACK_FOLDER_NAME}/ folder of a server package made by build-package --target Server on the cooking machine")
    if list_change := list_tree_changes(project_root, *LIST_BUILD_INPUT_PATH):   # 고친 형식 코드로 지은 서버가 커밋의 형식으로 구운 팩을 읽게 된다
        raise PackageError(f"this checkout has uncommitted changes - commit or revert them before taking packs: {', '.join(list_change)}")
    cooked_origin, *list_cooked_line = record_path.read_text(encoding="utf-8", errors="replace").splitlines() or [""]
    origin = _make_cook_origin(project_root)
    if cooked_origin != origin:
        raise PackageError(f"{pack_dir} was cooked from {cooked_origin!a} and this checkout is '{origin}' - cook the same commit on the same platform")
    if list_different := sorted({line.rsplit(" ", 2)[0] for line in set(list_cooked_line) ^ set(_list_pack_file_lines(pack_dir))}):
        raise PackageError(f"{pack_dir} is not the folder that was cooked (missing, extra or changed: {', '.join(list_different)}) - copy it again")
    select_staged_packs(project_root, pack_dir, GAME_NAME, include_automation=False)


def _run_build(request: PackageRequest, project_root: Path) -> None:
    """요청의 프리셋을 그 게임 · 백엔드로 구성하고 빌드한다(빌드에 팩 쿠킹이 든다)."""
    preset = find_preset(request)
    if run_cmake(["--preset", preset, *_make_configure_definitions(request)], cwd=project_root).return_code != 0:
        raise PackageError(f"cmake --preset {preset} failed")
    if run_cmake(["--build", "--preset", preset], cwd=project_root).return_code != 0:
        raise PackageError(f"cmake --build --preset {preset} failed")


def _run_cook(request: PackageRequest, project_root: Path, bin_dir: Path) -> None:
    """팩을 그 빌드의 쿠킹 타깃(`CookAssets`)으로 다시 쿠킹해 Bin/Packs 에 둔다(빌드를 건너뛰고 쿠킹만 새로 할 때).

    배포 실행 파일에는 쿠커가 없다 — 빌드와 같은 길(호스트 개발 빌드가 굽는다, cmake/Modules/Build/CookTargets.cmake)을 지난다. 구성되지 않은 폴더면 다른 빌드로 대신하지 않고 멈춘다.
    """
    build_dir = bin_dir.parent
    if (build_dir / "CMakeCache.txt").is_file() is False:
        raise PackageError(f"{build_dir} is not a configured build folder - configure the {request.target} preset before cooking")
    if run_cmake([str(build_dir), *_make_configure_definitions(request)], cwd=project_root).return_code != 0:
        raise PackageError(f"cmake configure of {build_dir} failed")
    if run_cmake(["--build", str(build_dir), "--target", "CookAssets"], cwd=project_root).return_code != 0:
        raise PackageError(f"cooking ({build_dir} CookAssets) failed")


def _stage_platform_package(request: PackageRequest, project_root: Path, bin_dir: Path, staging_dir: Path) -> None:
    """플랫폼 묶음 도구로 패키지 폴더를 만든다 — 웹은 브라우저 폴더, Android 는 APK 하나. 팩은 빌드가 구운 `Bin/Packs` 다."""
    # 두 도구가 이 모듈의 팩 고르기를 쓴다 — 여기서 부를 때 읽는다.
    build_dir = bin_dir.parent
    pack_dir = bin_dir / PACK_FOLDER_NAME
    try:
        if request.platform == WEB_PLATFORM:
            make_web_package(GAME_NAME, build_dir, pack_dir, staging_dir, project_root, include_automation=False)
            return
        apk = _make_apk(GAME_NAME, find_preset(request), build_dir, pack_dir, project_root, include_automation=request.development)
    except (WebPackageError, ApkError) as error:
        raise PackageError(str(error)) from error
    if staging_dir.exists():
        shutil.rmtree(staging_dir)
    staging_dir.mkdir(parents=True)
    shutil.copy2(apk, staging_dir / apk.name)


def stage_package(request: PackageRequest, project_root: Path, bin_dir: Path, staging_dir: Path) -> None:
    """스테이징 폴더를 비우고 Bin 의 배포 항목, 그 게임의 팩, 서버 설정을 베낀다. 데스크톱이 아니면 그 플랫폼의 묶음 도구가 만든다."""
    if request.platform != DESKTOP_PLATFORM:
        _stage_platform_package(request, project_root, bin_dir, staging_dir)
        return
    # 멈출 까닭은 옛 패키지를 지우기 전에 모두 본다 — 틀린 모드 id · 빠진 서버 설정으로 멈춰도 앞 패키지는 남는다.
    list_mod = select_staged_mods(bin_dir, request.list_mod_id)
    server_config = project_root / make_server_config_path()
    if request.target == "Server" and server_config.is_file() is False:
        raise PackageError(f"{server_config} is missing - the server reads its operations config from disk even in Shipping")
    if request.target == "Server":
        require_standalone_config(server_config)
    # 소스 트리 밖의 실행은 팩만 읽는다(`ProcessRoots` 가 Packs/ 없는 배포본을 멈춘다) — 팩 없는 패키지는 뜨지 못한다.
    # 받은 팩은 Bin/Packs 로 옮기지 않고 그 폴더에서 바로 담는다 — 옮기면 앞서 구운 팩과 섞인다.
    pack_dir = request.received_pack_dir or bin_dir / PACK_FOLDER_NAME
    if pack_dir.is_dir() is False:
        raise PackageError(f"no {PACK_FOLDER_NAME}/ in {bin_dir} - cook first (a package reads its content only from packs)")
    list_entry = select_staged_entries(bin_dir, request.target)
    if staging_dir.exists():
        shutil.rmtree(staging_dir)
    staging_dir.mkdir(parents=True)
    for entry in list_entry:
        destination = staging_dir / entry.relative_to(bin_dir)   # Bin 과 같은 배치 — `ThirdParty/` 는 실행 파일 폴더 기준으로 찾는다
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(entry, destination)
        request.list_copied.append(destination)
    for pack in select_staged_packs(project_root, pack_dir, GAME_NAME, include_automation=False):   # Shipping 이라 자동화 실행기가 없다
        destination = staging_dir / PACK_FOLDER_NAME / pack.relative_to(pack_dir)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(pack, destination)
        request.list_copied.append(destination)
    # 모드 설치 폴더는 늘 둔다(플레이어가 묶은 모드를 넣는 자리). 고른 모드는 배포 형태만 담는다.
    (staging_dir / MOD_FOLDER_NAME).mkdir()
    for mod_id, list_file in list_mod:
        mod_dir = staging_dir / MOD_FOLDER_NAME / mod_id
        mod_dir.mkdir()
        for path in list_file:
            shutil.copy2(path, mod_dir / path.name)
            request.list_copied.append(mod_dir / path.name)
    if request.target == "Server":
        destination = staging_dir / make_server_config_path()
        destination.parent.mkdir(parents=True)
        shutil.copy2(server_config, destination)
        request.list_copied.append(destination)


def make_server_config_path() -> Path:
    """서버 패키지가 담는 운영 설정의 저장소 · 패키지 상대 경로(`Config/Server/<게임>.json`)입니다. 서버는 Shipping 에서도 이 파일을 디스크에서 읽는다(`ServerApp::loadServerConfig`)."""
    return Path("Config") / "Server" / f"{GAME_NAME}.json"


def _is_allowed_package_file(relative: Path, target: str) -> bool:
    """데스크톱 패키지의 파일 @p relative(패키지 상대)가 허용 목록에 들면 True 입니다.

    허용: 그 타깃의 실행 파일 · 서드파티 고지, `ThirdParty/` 의 쿠킹 전용이 아닌 공유 라이브러리(Windows 는 없다), `Packs/<도메인>/` · `Packs/chunks/` 의 팩과 `Packs/` 의 빌드 기록(서버는 굽기 기록도),
    `Mods/<id>/` 의 배포 형태 두 파일, 서버면 운영 설정 하나(클라이언트 전용 형식 표는 Engine 이미지에 구워져 파일이 없다). 맨 위 공유 라이브러리는 없다(`Bin` 최상위에는 실행 파일만 둔다).
    그 밖의 JSON · 설정 · 데이터 파일은 팩 밖에 드러난 것이라 실패다(언리얼 Staging 의 허용 목록 자리).
    """
    parts = relative.parts
    if len(parts) == 1:
        return parts[0] in (MAP_TARGET_EXECUTABLE[target], NOTICE_FILE_NAME)
    if len(parts) == 2 and parts[0] == BIN_THIRD_PARTY_FOLDER:
        return _is_third_party_library(relative)
    if len(parts) == 2 and parts[0] == PACK_FOLDER_NAME:
        # 빌드 기록(`SWPB`)은 모든 기본 팩에서 나오는 빌드 하나의 기록이라 팩 밖에 둔다.
        return relative.name == BUILD_RECORD_FILE_NAME or (target == "Server" and relative.name == COOK_RECORD_FILE_NAME)
    if len(parts) == 3 and parts[0] == PACK_FOLDER_NAME:
        return parts[1] in (*LIST_DOMAIN_FOLDER_NAME, CHUNK_FOLDER_NAME) and relative.suffix.lower() == ".pack"
    if len(parts) == 3 and parts[0] == MOD_FOLDER_NAME:
        return MOD_ID_PATTERN.match(parts[1]) is not None and parts[2] in LIST_MOD_FILE_NAME
    return target == "Server" and relative == make_server_config_path()


def _find_unlisted_package_files(staging_dir: Path, target: str) -> list[str]:
    """데스크톱 패키지에서 허용 목록(`_is_allowed_package_file`) 밖의 파일을 패키지 상대 경로로 돌려줍니다."""
    list_file = sorted(path.relative_to(staging_dir) for path in staging_dir.rglob("*") if path.is_file())
    return [relative.as_posix() for relative in list_file if _is_allowed_package_file(relative, target) is False]


def verify_package(request: PackageRequest, staging_dir: Path) -> None:
    """실행 파일이 있고 패키지의 파일이 모두 허용 목록 안인지 본다(쿠킹 전용 라이브러리 · 소스 모드 · 다른 타깃 실행 파일 · 팩 밖 설정은 목록 밖이다).
    웹은 첫 화면 파일, Android 는 APK 가 있는지 본다."""
    if request.platform != DESKTOP_PLATFORM:
        pattern = "index.html" if request.platform == WEB_PLATFORM else "*.apk"
        if not any(staging_dir.glob(pattern)):
            raise PackageError(f"{pattern} is missing from the {request.platform} package")
        return
    if (staging_dir / MAP_TARGET_EXECUTABLE[request.target]).is_file() is False:
        raise PackageError(f"{MAP_TARGET_EXECUTABLE[request.target]} is missing from the package")
    list_unlisted = _find_unlisted_package_files(staging_dir, request.target)
    if list_unlisted:
        raise PackageError(f"files outside the {request.target} package allowlist (data belongs in packs): {', '.join(list_unlisted)}")


def _resolve_bin_dir(request: PackageRequest, project_root: Path) -> Path:
    """`--bin-dir` 이 있으면 그것, 없으면 타깃 프리셋의 빌드 폴더 `Bin` 입니다."""
    if request.bin_dir is not None:
        return request.bin_dir if request.bin_dir.is_absolute() else project_root / request.bin_dir
    return get_bin_dir(find_preset(request), project_root)


def _make_package(request: PackageRequest, project_root: Path) -> Path:
    """네 단계를 돌리고 스테이징 폴더를 돌려준다. 실패하면 `PackageError` 이고, 실패한 단계는 `request.currentStep` 이다."""
    bin_dir = _resolve_bin_dir(request, project_root)
    output_root = request.output_root if request.output_root.is_absolute() else project_root / request.output_root
    staging_dir = make_staging_dir(request, output_root)
    if request.received_pack_dir is not None:
        request.received_pack_dir = project_root / request.received_pack_dir.expanduser()   # 절대 경로면 그대로다

    # 굽지 않은 실행은 팩이 어느 커밋의 것인지 모른다 — 기록을 남기지 않는다
    leaves_cook_record = request.target == "Server" and request.received_pack_dir is None and (request.skip_build is False or request.skip_cook is False)

    _begin_step(request, 0)
    find_preset(request)   # `--skip-build` · `--bin-dir` 은 빌드 단계가 프리셋을 묻지 않는다 — 없는 조합은 여기서 멈춘다
    _require_sources_outside_staging([bin_dir, *([request.received_pack_dir] if request.received_pack_dir else [])], staging_dir)
    _validate_received_packs(request, project_root)
    cook_origin = _make_cook_origin(project_root) if leaves_cook_record else ""
    if request.skip_build is False:
        _run_build(request, project_root)
    if bin_dir.is_dir() is False:
        raise PackageError(f"no build output at {bin_dir}")

    _begin_step(request, 1)
    if request.skip_cook is False and request.skip_build and request.received_pack_dir is None:
        _run_cook(request, project_root, bin_dir)

    if leaves_cook_record and (origin := _make_cook_origin(project_root)) != cook_origin:   # 굽는 사이 커밋 · 파일이 바뀌면 팩이 어느 쪽의 것인지 모른다
        raise PackageError(f"the checkout changed from '{cook_origin}' to '{origin}' while building - run it again")

    _begin_step(request, 2)
    stage_package(request, project_root, bin_dir, staging_dir)
    if leaves_cook_record:
        pack_dir = staging_dir / PACK_FOLDER_NAME
        (pack_dir / COOK_RECORD_FILE_NAME).write_text("\n".join([cook_origin, *_list_pack_file_lines(pack_dir)]) + "\n", encoding="utf-8", newline="\n")

    _begin_step(request, 3)
    verify_package(request, staging_dir)
    return staging_dir


class PackageCommand(Command):
    """
    @file build_package.py
    @brief 배포 패키지 하나를 만든다 — Shipping 빌드, 팩 쿠킹, 스테이징(실행 파일 · DLL · 팩 · 서버 설정 · 서드파티 고지), 검사.
    데스크톱 · 웹 · Android 패키지의 입구는 이 명령 하나다(언리얼 BuildCookRun 의 -platform). 게임은 하나뿐이라 `GAME_NAME` 이다.

    에디터의 Packaging 창과 사람이 같은 진입점을 쓴다(언리얼 Package Project, 유니티 Build Settings 의 Build). 단계마다
    `[package] step k/4 <단계>` 한 줄을 찍고, 끝나면 `[package] done <폴더> <바이트>` 또는 `[package] FAILED <단계> <이유>` 와 종료 코드(0 · 1)다.
    창은 이 줄을 읽어 진행과 결과를 보인다(`PackagingViewModel::Progress::parseLine`).

    | 타깃 | 프리셋 | 실행 파일 | 쿠킹에서 빠지는 것 |
    | --- | --- | --- | --- |
    | `Client` | `Ninja-Shipping`(Linux 호스트는 `Linux-Shipping`) | `App.exe` | 없음 |
    | `Server` | `Ninja-Shipping-Server`(Linux 호스트는 `Linux-Shipping-Server`) | `Server.exe` | `CookContract.json` 의 `target_excluded_asset_types`(텍스처 · 셰이더 바이너리 · 오디오) |

    | 플랫폼 | 프리셋 | 묶는 도구 | 패키지 |
    | --- | --- | --- | --- |
    | `Desktop` | 위 표(이 호스트) | 이 스크립트 | `<산출 폴더>/<게임>-<타깃>` |
    | `Web` | `Web-Shipping` | `make_web_package` | `<산출 폴더>/<게임>-Web`(브라우저 폴더) |
    | `Android` | `Android-Shipping` | `_make_apk` | `<산출 폴더>/<게임>-Android`(서명한 디버그 APK) |
    | `Android --development` | `Android-Release` | `_make_apk` | `<산출 폴더>/<게임>-Android-Development`(서명한 디버그 APK, 자동화 팩 포함) |

    `--development` 는 배포 대신 개발 구성을 짓는다(언리얼 `-clientconfig=Development`, 유니티 Development Build). 자동화 실행기 · 콘솔이 있고 `-scenario` 를 받는다.
    개발 패키지는 Android 뿐이다(데스크톱 개발 빌드는 `Bin` 에서 바로 돌고, 웹 개발 묶음은 `web-package-check --scenario` 다). 다른 플랫폼에 주면 실패다.
    앱 id 가 배포 APK 와 같아 기기에는 둘 중 하나만 깔린다.

    Web · Android 는 클라이언트뿐이고 백엔드가 프리셋에 묶여 있다. `--target Server` · `--rhi` 는 실패다. 쿠킹은 데스크톱과 같은 길(호스트 개발 빌드)이다.
    `--serve` 는 웹 패키지를 교차 출처 격리 헤더를 주는 로컬 서버(http://localhost:8080)로 띄운다. 다른 플랫폼에 주면 실패다.

    스테이징은 그 타깃의 실행 파일, Windows 밖이면 `ThirdParty/` 의 공유 라이브러리(쿠킹 전용 셰이더 컴파일러는 뺀다. Windows 배포는 실행 파일 하나에 정적으로 링크해 DLL 이 없다),
    `THIRD_PARTY_NOTICES.txt`, 그리고 `Packs/` 가운데 공용 팩과 그 게임의 팩만 빌드 폴더 `Bin` 과 같은 배치로 베낀다
    (`Bin/Packs` 에는 모든 게임의 팩이 구워져 있다 — 이름은 `list_pack_name_of_game` 이 게임 프리셋의 `_packRoot` 로 정한다). 쿠킹은 빌드의 `CookAssets`
    타깃이 호스트 개발 빌드의 `--cook-all` 로 한다(DevTools 의 `PackCooker`, 팩 파일 이름 규칙 `PackCooker::makePackFileName`). 이름이 어긋나면 스테이징이 빠진 팩을 알리고 멈춘다.
    Dev 산출물(`Modules/` · 실행 산출물 폴더 · `Symbols/`)과 다른 실행 파일(테스트 · 부하 봇)은 들이지 않는다. 서버는 `Config/Server/<게임>.json` 을 함께 둔다
    (서버는 Shipping 에서도 운영 설정을 디스크에서 읽는다). 검사 단계는 패키지의 파일이 모두 허용 목록(`_is_allowed_package_file`) 안인지 본다 — 게임 데이터 · 설정은
    팩 안에만 있고 날 파일로 드러나지 않는다. `Packs/` 가 없는 Bin 은 실패다(팩 없는 배포본은 뜨지 못한다).
    모드 설치 폴더 `Mods/`(실행 파일 옆, `ModSession::getInstallFolder`)는 늘 만든다. `--mods a,b` 로 고른 모드는 묶은 배포 형태(`mod.xml` + `content.pack`)만 담는다 —
    배포 게임은 소스 모드(`content/`)를 읽지 않는다. 묶은 형태는 개발 빌드의 개발 명령 `mod.pack <id>` 가 `<Bin>/ModPacks/<id>/` 에 만든다(없으면 실패 — 짐작해 묶지 않는다).
    서버 패키지에도 같은 모드를 담는다 — 서버와 클라이언트의 구성 해시가 같아야 핸드셰이크가 통한다.

    `--packs <폴더>` 는 다른 기계에서 구운 서버 패키지의 `Packs/` 를 담는다(ARM64 서버 장비 — 굽기는 x64 Linux 에서 하고 결과만 가져간다). 이 빌드는 굽지 않고(`SW_COOK_PACKS=OFF`)
    호스트 개발 빌드도 요구하지 않는다. 팩 형식에는 아키텍처가 없지만 커밋 · 플랫폼 조건(`_when`)은 팩에 풀려 있어, 서버 패키지에 남긴 `Packs/cook.record` 의 커밋 · 플랫폼이 이 체크아웃과,
    파일 목록 · 크기 · SHA-256 이 받은 폴더와 같아야 받는다. 받은 폴더는 산출 폴더 밖에 둔다(스테이징이 산출 폴더를 비운다).

    사용법:
        py -3 -m Scripts build-package --target Client
        py -3 -m Scripts build-package --target Server --rhi DirectX12 --output build/Cache/Packages
        py -3 -m Scripts build-package --platform Web --serve
        py -3 -m Scripts build-package --platform Android --skip-build                                         # build/Android-Shipping 을 APK 로 묶기만
        py -3 -m Scripts build-package --platform Android --development                                        # 시나리오를 돌리는 개발 APK(build/Android-Release)
        py -3 -m Scripts build-package --target Client --skip-build --skip-cook --bin-dir build/Ninja-Debug/Bin   # 스테이징만(창의 시나리오)
        python3 Scripts build-package --target Server --packs ~/x64/Hub-Server/Packs                          # ARM64 장비: x64 Linux 에서 구운 팩을 담는다
    """

    name = "build-package"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--platform", choices=list(MAP_PLATFORM_PRESET), default=DESKTOP_PLATFORM, help="패키지를 돌릴 플랫폼(Desktop 은 이 호스트)")
        parser.add_argument("--target", choices=sorted(MAP_TARGET_PRESET), default="Client", help="빌드 타깃(Client · Server)")
        parser.add_argument("--development", action="store_true", help="Shipping 대신 개발 구성을 묶는다(자동화 실행기 · 시나리오 팩 포함, --platform Android 만)")
        parser.add_argument("--rhi", default="", help="Shipping 이 정적으로 링크할 백엔드(쿠킹 표 이름 — DirectX12 · DirectX11 · Vulkan · OpenGL)")
        parser.add_argument("--output", default=f"{DIR_CACHE}/Packages", help="산출 폴더(저장소 기준 상대 경로 가능). 패키지는 <산출 폴더>/<게임>-<타깃>")
        parser.add_argument("--bin-dir", default="", help="스테이징할 빌드의 Bin(기본: 타깃 프리셋의 build/<프리셋>/Bin)")
        parser.add_argument("--skip-build", action="store_true", help="구성 · 빌드를 건너뛴다(이미 빌드된 Bin 을 쓴다)")
        parser.add_argument("--skip-cook", action="store_true", help="쿠킹을 건너뛴다(Bin/Packs 를 그대로 쓴다). 빌드를 하면 빌드가 쿠킹한다")
        parser.add_argument("--packs", default="", help="다른 기계에서 구운 서버 패키지의 Packs 폴더를 담는다(이 빌드는 굽지 않는다. 같은 커밋 · 같은 플랫폼에서 구운 그대로여야 하고 산출 폴더 밖에 둔다, --target Server 만)")
        parser.add_argument("--mods", default="", help="담을 모드 id(쉼표로 가른다). 개발 명령 `mod.pack <id>` 로 <Bin>/ModPacks/<id> 에 묶어 둔 것을 Mods/<id> 로 담는다")
        parser.add_argument("--serve", action="store_true", help="웹 패키지를 묶은 뒤 교차 출처 격리 헤더를 주는 로컬 서버로 띄운다(--platform Web 만)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.serve and args.platform != WEB_PLATFORM:
            output.data(f"[package] FAILED {LIST_STEP_NAME[0]} --serve needs --platform {WEB_PLATFORM}")
            return ExitCode.USAGE_ERROR
        request = PackageRequest(target=args.target, rhi=args.rhi, output_root=Path(args.output), platform=args.platform,
                                 bin_dir=Path(args.bin_dir) if args.bin_dir else None, skip_build=args.skip_build, skip_cook=args.skip_cook,
                                 received_pack_dir=Path(args.packs) if args.packs else None, development=args.development,
                                 list_mod_id=[part.strip() for part in args.mods.split(",") if part.strip()])
        try:
            staging_dir = _make_package(request, context.root)
        except (PackageError, OSError, RuntimeError) as error:   # RuntimeError 는 git 실패(굽기 기록)
            output.data(f"[package] FAILED {request.current_step} {error}")   # 에디터 패키징 창이 이 줄을 읽는다
            return ExitCode.FAILURE
        output.data(f"[package] done {staging_dir} {_measure_bytes(staging_dir)}")
        if args.serve:
            _serve(staging_dir, DEFAULT_PORT)
        return ExitCode.PASSED
