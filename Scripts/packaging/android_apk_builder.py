#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
@file android_apk_builder.py
@brief Android 빌드 산출물(`lib<이름>.so` + 쿠킹한 팩)을 서명한 디버그 APK 하나로 묶는다 — 배포 구성(Android-Shipping) · 개발 구성(Android-Release, 자동화 실행기가 있다).

NativeActivity 앱에 얇은 Java 뷰(`SWInputView`: 입력기 조합, 감사 P-4)만 얹은 구성이라 Gradle 을 쓰지 않는다. Java 를 컴파일하는 javac(`Tools/JDK`),
dex 로 바꾸는 d8, 매니페스트를 이진 XML 로 바꾸고 자산을 담는 aapt2, 정렬하는 zipalign, 서명하는 apksigner(넷 다 `Tools/Android/build-tools/<판>`)와
디버그 키를 만드는 keytool(`Tools/JDK`)이다. 언리얼 · Godot 은 Gradle 프로젝트를 만들지만 그것은 Java 쪽(결제 · 알림 플러그인 · 의존 라이브러리)을 붙이기 위해서다 —
외부 Java 라이브러리(aar)를 붙일 일이 생기면 Gradle 로 옮긴다. 도구가 하나라도 없으면 멈춘다(dex 없는 APK 는 입력 뷰 클래스를 못 찾아 창이 서지 않는다).

| 단계 | 도구 | 하는 일 |
| --- | --- | --- |
| manifest | (이 스크립트) | `cmake/Templates/AndroidManifest.xml` 틀을 `Config/Environment/AndroidPackage.json` 값으로 채운다 |
| java | javac | `Source/Engine/Platform/Window/Android/Java/**/*.java` 를 android.jar 위에서 Java 8 바이트코드로(d8 이 최소 API 에 맞춰 내린다) |
| dex | d8 | 클래스 파일을 `classes.dex` 로(`--release`, `--min-api` = 프리셋 최소 API) — APK 뿌리에 넣는다 |
| link | aapt2 | 이진 매니페스트 + `assets/Packs/<하위 폴더>/*.pack`(압축하지 않는다 — AAsset 으로 바로 읽는다) + 서드파티 고지 `assets/THIRD_PARTY_NOTICES.txt` |
| native | (zipfile) | `lib/<ABI>/lib<이름>.so` 를 압축하지 않고 넣는다(`extractNativeLibs=false` — 설치가 풀지 않고 APK 에서 바로 연다) |
| align | zipalign | 압축하지 않은 항목 4 바이트, .so 는 페이지(`page_size_kb`, Android 15 의 16KB 페이지 기기) 경계 |
| sign | keytool · apksigner | 디버그 키(`debug_keystore`, build/ 아래 — 저장소에 두지 않는다)로 서명하고 검증 |

판 · 경로의 정본: 대상 API · SDK 플랫폼(android.jar) · build-tools 판은 `Config/Environment/SearchPaths.defaults.json`
(`android_target_sdk` · `android_platform` · `android_build_tools`), 최소 API · ABI 는 `CMakePresets.json` 의 묶는 프리셋(상속 사슬을 따라)의 `ANDROID_PLATFORM` · `ANDROID_ABI` 다.
같은 값을 두 번 적지 않는다. 값이 없으면 멈춘다(폴백 없음).

입구는 `py -3 -m Scripts build-package --platform Android` 하나다(`build_package.py`).
"""

from __future__ import annotations

import os
import re
import shutil
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from common.script_command import CommandError
from common.host_platform import executable_name, is_windows_host
from common.run_process import run_process
from common.tool_download import load_search_paths, resolve_tools_subdir
from common.config_file import require_config, require_value
from common.project_constants import CMAKE_PRESETS_FILE
from assets.pack_files import PackageError, PACK_FOLDER_NAME, require_notice_file, select_staged_packs

#: 패키징 값 파일과 매니페스트 틀(저장소 기준).
PACKAGE_CONFIG_PATH = Path("Config") / "Environment" / "AndroidPackage.json"
MANIFEST_TEMPLATE_PATH = Path("cmake/Templates/AndroidManifest.xml")   # 한 글로 적는다 — 조각으로 쪼개면 경로 옮기기(move-source)가 찾지 못한다
#: 앱 dex 에 담는 Java 소스 뿌리(패키지 폴더가 그 아래) — 엔진의 Android 창이 액티비티 클래스 로더로 찾는 클래스(`AndroidInputView::kJavaClassName`)다.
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


def _collect_preset_cache_variables(list_preset: list[dict[str, Any]], preset_name: str) -> dict[str, Any]:
    """프리셋 @p preset_name 의 cacheVariables 를 상속(`inherits` — 글 하나 또는 목록, 앞의 부모가 이긴다) 사슬을 따라 모은다. 자식 값이 부모를 덮는다(CMake 프리셋 규칙)."""
    by_name = {entry.get("name"): entry for entry in list_preset}

    def collect(name: str, visiting: tuple[str, ...]) -> dict[str, Any]:
        if name in visiting:
            raise ApkError(f"{CMAKE_PRESETS_FILE}: preset '{name}' inherits itself ({' -> '.join(visiting + (name,))})")
        preset = by_name.get(name)
        if preset is None:
            raise ApkError(f"{CMAKE_PRESETS_FILE}: no configure preset '{name}'")
        parents = preset.get("inherits", [])
        list_parent = [parents] if isinstance(parents, str) else list(parents)
        merged: dict[str, Any] = {}
        for parent in reversed(list_parent):  # 앞의 부모가 뒤의 부모를 이긴다
            merged.update(collect(parent, visiting + (name,)))
        merged.update(preset.get("cacheVariables", {}))
        return merged

    return collect(preset_name, ())


def read_preset_android(list_preset: list[dict[str, Any]], preset_name: str) -> tuple[int, str]:
    """프리셋 @p preset_name(상속 사슬 포함)의 최소 API(`ANDROID_PLATFORM` = `android-<N>`)와 ABI 입니다."""
    cache_variables = _collect_preset_cache_variables(list_preset, preset_name)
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


def make_apk(game: str, preset_name: str, build_dir: Path, packs_dir: Path, project_root: Path) -> Path:
    """프리셋 @p preset_name 으로 지은 게임 @p game 의 서명한 디버그 APK 를 `<buildDir>/Apk/<게임>-debug.apk` 에 만들고 그 경로를 돌려줍니다."""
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
        list_pack = select_staged_packs(project_root, packs_dir, game, include_automation=False)   # 배포 패키지(`build-package`)만 APK 를 묶는다 — 자동화 실행기가 없다
    except PackageError as error:
        raise ApkError(str(error)) from error

    work_dir = build_dir / "Apk" / game
    shutil.rmtree(work_dir, ignore_errors=True)
    assets_dir = work_dir / "assets"
    stage_assets(assets_dir, packs_dir, list_pack, notice)
    manifest = work_dir / "AndroidManifest.xml"
    manifest.write_text(render_manifest((project_root / MANIFEST_TEMPLATE_PATH).read_text(encoding="utf-8"), settings), encoding="utf-8")

    print(f"[package] apkjava + dex (min API {settings.min_sdk})")
    dex = _compile_dex(tools, project_root, work_dir, settings.min_sdk)

    unaligned = work_dir / "unaligned.apk"
    aligned = work_dir / "aligned.apk"
    signed = build_dir / "Apk" / f"{game}-debug.apk"
    print(f"[package] apklink {settings.application_id} (API {settings.min_sdk}..{settings.target_sdk}, {settings.screen_orientation})")
    tools.run("link", [tools.aapt2, "link", "-o", unaligned, "-I", tools.android_jar, "--manifest", manifest, "--min-sdk-version", str(settings.min_sdk),
                       "--target-sdk-version", str(settings.target_sdk), "--debug-mode", "-A", assets_dir, "-0", PACK_EXTENSION])
    _add_dex(unaligned, dex)
    _add_native_library(unaligned, library, settings.abi)
    print(f"[package] apkalign ({settings.page_size_kb} KB pages)")
    tools.run("align", [tools.zipalign, "-f", "-P", str(settings.page_size_kb), "4", unaligned, aligned])
    _ensure_debug_keystore(tools, settings.debug_keystore)
    print("[package] apk sign (debug key)")
    tools.run("sign", [tools.apksigner, "sign", "--ks", settings.debug_keystore, "--ks-pass", f"pass:{DEBUG_KEY_PASSWORD}", "--key-pass", f"pass:{DEBUG_KEY_PASSWORD}",
                       "--ks-key-alias", DEBUG_KEY_ALIAS, "--out", signed, aligned])
    tools.run("verify", [tools.apksigner, "verify", signed])
    return signed
