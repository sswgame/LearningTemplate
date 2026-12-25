#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
@file build_package.py
@brief 배포 패키지 하나를 만든다 — Shipping 빌드, 팩 쿠킹, 스테이징(실행 파일 · DLL · 팩 · 서버 설정 · 서드파티 고지), 검사.
데스크톱 · 웹 · Android 패키지의 입구는 이 명령 하나다(언리얼 BuildCookRun 의 -platform). 게임은 하나뿐이라 `GAME_NAME` 이다.

에디터의 Packaging 창과 사람이 같은 진입점을 쓴다(언리얼 Package Project, 유니티 Build Settings 의 Build). 단계마다
`[package] step k/4 <단계>` 한 줄을 찍고, 끝나면 `[package] done <폴더> <바이트>` 또는 `[package] FAILED <단계> <이유>` 와 종료 코드(0 · 1)다.
창은 이 줄을 읽어 진행과 결과를 보인다(`PackagingProgress::parseLine`).

| 타깃 | 프리셋 | 실행 파일 | 쿠킹에서 빠지는 것 |
| --- | --- | --- | --- |
| `Client` | `Ninja-Shipping` | `App.exe` | 없음 |
| `Server` | `Ninja-Shipping-Server`(Linux 호스트는 `Linux-Shipping-Server`) | `Server.exe` | `CookContract.json` 의 `target_excluded_asset_kinds`(텍스처 · 셰이더 바이너리 · 오디오) |

| 플랫폼 | 프리셋 | 묶는 도구 | 패키지 |
| --- | --- | --- | --- |
| `Desktop` | 위 표(이 호스트) | 이 스크립트 | `<산출 폴더>/<게임>-<타깃>` |
| `Web` | `Web-Shipping` | `web_package_builder.make_web_package` | `<산출 폴더>/<게임>-Web`(브라우저 폴더) |
| `Android` | `Android-Shipping` | `android_apk_builder.make_apk` | `<산출 폴더>/<게임>-Android`(서명한 디버그 APK) |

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
    py -3 -m Scripts build-package --target Client --skip-build --skip-cook --bin-dir build/Ninja-Debug/Bin   # 스테이징만(창의 시나리오)
    python3 Scripts build-package --target Server --packs ~/x64/Hub-Server/Packs                          # ARM64 장비: x64 Linux 에서 구운 팩을 담는다
"""

from __future__ import annotations

import argparse
import re
import shutil
from dataclasses import dataclass, field
from pathlib import Path

from common.script_command import Command, ScriptContext  # noqa: E402
from common.config_file import require_standalone_config  # noqa: E402
from common.project_paths import BIN_THIRD_PARTY_FOLDER, get_bin_dir  # noqa: E402
from common.cmake_build import run_cmake  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.file_digest import file_sha256  # noqa: E402
from common.git import list_tree_changes, read_head_commit  # noqa: E402
from common.host_platform import executable_name, is_windows_host, HOST  # noqa: E402
from common.project_constants import (  # noqa: E402
    ANDROID_SHIPPING_PRESET, DIR_CACHE, GAME_NAME, HOST_SHIPPING_SERVER_PRESET, SHIPPING_CLIENT_PRESET, WEB_SHIPPING_PRESET,
)
from packaging.pack_files import (  # noqa: E402
    BUILD_RECORD_FILE_NAME, CHUNK_FOLDER_NAME, COOK_RECORD_FILE_NAME, LIST_DOMAIN_FOLDER_NAME, PACK_FOLDER_NAME, PackageError, select_staged_packs,
)

#: 단계 이름 — 창이 `[package] step k/n <이름>` 으로 읽는다. 순서가 진행 순서다.
LIST_STEP_NAME: tuple[str, ...] = ("build", "cook", "stage", "verify")
#: 타깃마다 이 호스트의 Shipping 프리셋.
MAP_TARGET_PRESET: dict[str, str] = {"Client": SHIPPING_CLIENT_PRESET, "Server": HOST_SHIPPING_SERVER_PRESET}
#: 플랫폼마다 타깃의 Shipping 프리셋. Desktop 은 이 호스트다.
DESKTOP_PLATFORM = "Desktop"
WEB_PLATFORM = "Web"
ANDROID_PLATFORM = "Android"
MAP_PLATFORM_PRESET: dict[str, dict[str, str]] = {
    DESKTOP_PLATFORM: MAP_TARGET_PRESET,
    WEB_PLATFORM: {"Client": WEB_SHIPPING_PRESET},
    ANDROID_PLATFORM: {"Client": ANDROID_SHIPPING_PRESET},
}
MAP_TARGET_EXECUTABLE: dict[str, str] = {"Client": executable_name("App"), "Server": executable_name("Server")}
#: `ThirdParty/` 에서 담는 공유 라이브러리 확장자. Windows 배포는 정적 링크라 담는 DLL 이 없다(cmake/Toolchain/Vcpkg/Vcpkg.cmake).
LIST_LIBRARY_SUFFIX: tuple[str, ...] = () if is_windows_host() else (HOST.shared_library_suffix,)
#: 쿠킹에만 쓰는 공유 라이브러리(파일 이름의 `lib` 를 뗀 줄기) — 셰이더 컴파일러(DXC). 개발 빌드만 `Bin/ThirdParty` 에 두고(`sw_deploy_runtime_dependencies`),
#: 배포 App 은 미리 쿠킹한 셰이더만 읽어 패키지에는 넣지 않는다(옛 빌드 폴더 · 개발 Bin 을 스테이징할 때를 거른다).
LIST_COOK_ONLY_LIBRARY_STEM: tuple[str, ...] = ("dxcompiler", "dxil", "dxildll")
#: 서버 실행 파일과 팩을 만드는 입력(저장소 기준). 여기에 고친 것 · 새 파일이 있으면 그 산출물은 HEAD 커밋의 것이 아니다. 문서 · 테스트와 저장소 안에 복사해 둔 팩은 보지 않는다.
LIST_BUILD_INPUT_PATH: tuple[str, ...] = (
    "Source", "Content", "Config", "cmake", "Scripts", "ThirdParty", "Tools", "CMakeLists.txt", "CMakePresets.json", "vcpkg.json",
)
#: Bin 에서 베끼는 파일.
NOTICE_FILE_NAME = "THIRD_PARTY_NOTICES.txt"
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
    list_mod_id: list[str] = field(default_factory=list)
    current_step: str = LIST_STEP_NAME[0]
    list_copied: list[Path] = field(default_factory=list)


def _begin_step(request: PackageRequest, step_index: int) -> None:
    """`[package] step k/n <이름>` 한 줄을 찍고 지금 단계를 적는다(창의 진행 막대가 읽고, 실패 줄이 단계 이름을 쓴다)."""
    request.current_step = LIST_STEP_NAME[step_index]
    print(f"[package] step {step_index + 1}/{len(LIST_STEP_NAME)} {request.current_step}", flush=True)


def make_staging_dir(request: PackageRequest, output_root: Path) -> Path:
    """`<산출 폴더>/<게임>-<타깃>` 입니다. 데스크톱이 아니면 타깃 대신 플랫폼 이름이다(그 플랫폼은 클라이언트뿐이다)."""
    return output_root / f"{GAME_NAME}-{request.target if request.platform == DESKTOP_PLATFORM else request.platform}"


def find_preset(request: PackageRequest) -> str:
    """요청의 Shipping 프리셋입니다. 그 플랫폼이 짓지 않는 타깃 · 백엔드를 고르면 실패다(조용히 다른 것으로 짓지 않는다)."""
    preset = MAP_PLATFORM_PRESET[request.platform].get(request.target)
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
    """스테이징이 베끼는 Bin 의 항목입니다(그 타깃의 실행 파일, 쿠킹 전용을 뺀 `ThirdParty/` 공유 라이브러리, 서드파티 고지). 팩은 `select_staged_packs` 가 고른다."""
    list_entry: list[Path] = []
    executable = bin_dir / MAP_TARGET_EXECUTABLE[target]
    if executable.is_file():
        list_entry.append(executable)
    third_party_dir = bin_dir / BIN_THIRD_PARTY_FOLDER
    if third_party_dir.is_dir():
        list_entry.extend(path for path in sorted(third_party_dir.iterdir()) if path.is_file() and _is_third_party_library(path))
    notice = bin_dir / NOTICE_FILE_NAME
    if notice.exists():
        list_entry.append(notice)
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
    """Shipping 프리셋을 그 게임 · 백엔드로 구성하고 빌드한다(빌드에 팩 쿠킹이 든다)."""
    preset = find_preset(request)
    if run_cmake(["--preset", preset, *_make_configure_definitions(request)], cwd=project_root, capture=False).return_code != 0:
        raise PackageError(f"cmake --preset {preset} failed")
    if run_cmake(["--build", "--preset", preset], cwd=project_root, capture=False).return_code != 0:
        raise PackageError(f"cmake --build --preset {preset} failed")


def _run_cook(request: PackageRequest, project_root: Path, bin_dir: Path) -> None:
    """팩을 그 빌드의 쿠킹 타깃(`CookAssets`)으로 다시 쿠킹해 Bin/Packs 에 둔다(빌드를 건너뛰고 쿠킹만 새로 할 때).

    배포 실행 파일에는 쿠커가 없다 — 빌드와 같은 길(호스트 개발 빌드가 굽는다, cmake/Modules/Build/CookTargets.cmake)을 지난다. 구성되지 않은 폴더면 다른 빌드로 대신하지 않고 멈춘다.
    """
    build_dir = bin_dir.parent
    if (build_dir / "CMakeCache.txt").is_file() is False:
        raise PackageError(f"{build_dir} is not a configured build folder - configure the {request.target} preset before cooking")
    if run_cmake([str(build_dir), *_make_configure_definitions(request)], cwd=project_root, capture=False).return_code != 0:
        raise PackageError(f"cmake configure of {build_dir} failed")
    if run_cmake(["--build", str(build_dir), "--target", "CookAssets"], cwd=project_root, capture=False).return_code != 0:
        raise PackageError(f"cooking ({build_dir} CookAssets) failed")


def _stage_platform_package(request: PackageRequest, project_root: Path, bin_dir: Path, staging_dir: Path) -> None:
    """플랫폼 묶음 도구로 패키지 폴더를 만든다 — 웹은 브라우저 폴더, Android 는 APK 하나. 팩은 빌드가 구운 `Bin/Packs` 다."""
    # 두 도구가 이 모듈의 팩 고르기를 쓴다 — 여기서 부를 때 읽는다.
    from packaging.android_apk_builder import ApkError, make_apk
    from packaging.web_package_builder import make_web_package, WebPackageError
    build_dir = bin_dir.parent
    pack_dir = bin_dir / PACK_FOLDER_NAME
    try:
        if request.platform == WEB_PLATFORM:
            make_web_package(GAME_NAME, build_dir, pack_dir, staging_dir, project_root, include_automation=False)
            return
        apk = make_apk(GAME_NAME, find_preset(request), build_dir, pack_dir, project_root)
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
    if staging_dir.exists():
        shutil.rmtree(staging_dir)
    staging_dir.mkdir(parents=True)
    for entry in select_staged_entries(bin_dir, request.target):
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
    name = "build-package"
    help = "Shipping 빌드 · 쿠킹 · 스테이징으로 배포 패키지 하나를 만든다(--platform Desktop · Web · Android, 웹은 --serve 로 로컬 서버까지)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--platform", choices=list(MAP_PLATFORM_PRESET), default=DESKTOP_PLATFORM, help="패키지를 돌릴 플랫폼(Desktop 은 이 호스트)")
        parser.add_argument("--target", choices=sorted(MAP_TARGET_PRESET), default="Client", help="빌드 타깃(Client · Server)")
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
            print(f"[package] FAILED {LIST_STEP_NAME[0]} --serve needs --platform {WEB_PLATFORM}", flush=True)
            return ExitCode.USAGE_ERROR
        request = PackageRequest(target=args.target, rhi=args.rhi, output_root=Path(args.output), platform=args.platform,
                                 bin_dir=Path(args.bin_dir) if args.bin_dir else None, skip_build=args.skip_build, skip_cook=args.skip_cook,
                                 received_pack_dir=Path(args.packs) if args.packs else None,
                                 list_mod_id=[part.strip() for part in args.mods.split(",") if part.strip()])
        try:
            staging_dir = _make_package(request, context.root)
        except (PackageError, OSError, RuntimeError) as error:   # RuntimeError 는 git 실패(굽기 기록)
            print(f"[package] FAILED {request.current_step} {error}", flush=True)   # 에디터 패키징 창이 이 줄을 읽는다
            return ExitCode.FAILURE
        print(f"[package] done {staging_dir} {_measure_bytes(staging_dir)}", flush=True)
        if args.serve:
            from packaging.web_package_builder import DEFAULT_PORT, serve
            serve(staging_dir, DEFAULT_PORT)
        return ExitCode.PASSED

