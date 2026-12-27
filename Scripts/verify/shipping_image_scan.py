"""배포 이미지(실행 파일 + `Bin/Modules`)와 배포 `Bin` 에 남으면 안 되는 것을 찾는다 — 테스트용 전역 변수 이름 · 개발 등록 이름 · 빌드 기계의 저장소 경로 · 허용 목록 밖 DLL.
까닭과 판정 기준은 `shipping_check.py` 머리 글에 있다."""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from common.cpp_text import DEV_COMMAND, DEV_HUD, DEV_WATCH, find_dev_registrations
from common.host_platform import executable_name
from common.project_constants import HOST_SHIPPING_CLIENT_PRESET, SHIPPING_PRESETS
from common.project_paths import get_bin_dir, is_test_path
from generators.dev_source_folders import is_dev_kind_path, load_tables
from verify.shipping_result import SmokeResult

#: 테스트용 전역 변수 정의(`SW_TEST_GLOBAL_VARIABLE( 형, gv_이름, …)`) — 배포 실행 파일에 이 이름이 남으면 안 된다.
TEST_VARIABLE_PATTERN = re.compile(r"SW_TEST_GLOBAL_VARIABLE(?:_RANGE)?\(\s*[^,]+?,\s*(gv_\w+)")
#: 배포 실행 파일에 이름이 남으면 안 되는 개발 등록의 종류(개발 명령 · 감시 값 · 디버그 HUD) — 등록 줄 읽기는 린트 feature-refs 와 같은 `common.cpp_text.find_dev_registrations` 다.
#: 자동화 단계는 뺀다: 이름이 흔한 낱말(`Press` · `Fail`)이라 런타임 글과 겹쳐도 등록이 남은 것이 아니다.
ABSENT_DEV_REGISTRATION_KINDS = (DEV_COMMAND, DEV_WATCH, DEV_HUD)
#: 런타임 소스의 문자열 글 — 개발 등록 이름과 같은 글이면 실행 파일에 있어도 등록이 남은 것으로 보지 않는다.
STRING_LITERAL_PATTERN = re.compile(r'"((?:[^"\\\n]|\\.)*)"')   # 빈 글 `""` 도 먹어야 다음 글의 여는 따옴표를 닫는 따옴표로 읽지 않는다
#: 번역 키(`SW_LOCALIZED_MESSAGE( "Western", "Money" )` 는 `"Western" "." "Money"` 로 이어 붙인 글 `Western.Money` 다) — 감시 값 이름과 같은 꼴이라 런타임 글로 센다.
LOCALIZATION_KEY_PATTERN = re.compile(r'\bSW_LOC\w*\(\s*"([^"\\]+)"\s*,\s*"([^"\\]+)"')
#: 소스에 문자열 글이 없어도 배포 이미지에 있는 개발 등록 이름 — 이름 → 까닭.
NAMES_FROM_OTHER_TABLES = {
    "movement": "`FUNCTION` 매개변수 이름(`CommerceDemoComponent::moveCargo( int32 movement )`)을 리플렉션이 글로 싣는다",
    "audio": "정적으로 링크한 OpenSSL 의 OID 이름 표(X.500 속성 `audio`, `dITRedirect` 다음 줄)에 있다",
}
#: 이름을 훑는 소스(X 매크로 표 `.xxx` 도 런타임 글을 담는다).
NAME_SOURCE_SUFFIXES = (".cpp", ".h", ".inl", ".xxx")
#: 배포 `Bin` 에 남아도 되는 DLL 파일 이름(소문자). 비어 있다 — 더하려면 정적으로 링크할 수 없는 사유를 그 줄에 적는다.
ALLOWED_SHIPPING_DLL_NAMES: frozenset[str] = frozenset()


@dataclass(frozen=True)
class AbsentNames:
    """배포 실행 파일에 없어야 할 이름 — `Source/` 를 한 번 훑어 모은다(두 번 훑으면 그만큼 느리다)."""

    test_variables: list[str]      # `SW_TEST_GLOBAL_VARIABLE` 의 `gv_…`(.cpp)
    dev_registrations: list[str]   # 개발 명령 · 감시 값 · 디버그 HUD 의 등록 이름 가운데 런타임 소스에 같은 글이 없는 것


def collect_absent_names(project_root: Path) -> AbsentNames:
    """
    배포 구성은 개발 등록 매크로를 짓지 않으니 등록 이름 글도 배포 실행 파일에 없어야 한다. 다만 런타임 소스(Dev · Editor 종류 밖, DevFolders.json)가
    같은 글을 쓰면(`"object.destroy"` 게임 액션 · `"pause"` 기믹 인자) 실행 파일에 있어도 등록이 남은 것이 아니라 뺀다. 테스트 폴더는 배포 구성이 짓지 않는다.
    """
    tables = load_tables(project_root)
    set_test: set[str] = set()
    set_dev: set[str] = set()
    set_runtime_literal: set[str] = set()
    for path in (project_root / "Source").rglob("*"):
        if path.suffix not in NAME_SOURCE_SUFFIXES or is_test_path(path.relative_to(project_root)):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if path.suffix == ".cpp":
            set_test.update(TEST_VARIABLE_PATTERN.findall(text))
        set_dev.update(registration.name for registration in find_dev_registrations(text) if registration.kind in ABSENT_DEV_REGISTRATION_KINDS)
        if not is_dev_kind_path(path.relative_to(project_root).as_posix(), tables):
            set_runtime_literal.update(STRING_LITERAL_PATTERN.findall(text))
            set_runtime_literal.update(f"{namespace}.{key}" for namespace, key in LOCALIZATION_KEY_PATTERN.findall(text))
    return AbsentNames(sorted(set_test), sorted(set_dev - set_runtime_literal - NAMES_FROM_OTHER_TABLES.keys()))


#: 실행 파일 안의 C 문자열 하나(앞이 글자가 아니고 NUL 로 끝나는 두 바이트 이상의 글). UTF-8 이름도 맞게 0x80 위 바이트를 글자로 센다.
C_STRING_PATTERN = re.compile(rb"(?<![\x20-\x7e\x80-\xff])([\x20-\x7e\x80-\xff]{2,})\x00")


def find_names_left(data: bytes, list_name: list[str], whole_string: bool) -> list[str]:
    """@p data 에 남은 @p list_name 의 이름. 이름마다 실행 파일 전체를 훑으면 이름 수 × 실행 파일 크기라 한 번만 훑는다.
    @p whole_string 이면 C 문자열 하나와 같은 이름만 남은 것이다(짧은 명령 이름 `help` 가 다른 글 속에 든 것은 아니다). 아니면 글 어디든 맞고(긴 이름 먼저),
    다른 이름을 품은 긴 이름이 남으면 긴 이름만 적힌다."""
    if not list_name:
        return []
    if whole_string:
        set_name = {name.encode("utf-8") for name in list_name}
        return sorted({text.decode("utf-8", errors="replace") for text in C_STRING_PATTERN.findall(data) if text in set_name})
    name_pattern = re.compile(b"|".join(re.escape(name.encode("utf-8")) for name in sorted(list_name, key=len, reverse=True)))
    return sorted({match.decode("utf-8") for match in name_pattern.findall(data)})


def list_shipping_binaries(project_root: Path) -> list[Path]:
    """배포 프리셋 둘에서 우리가 지은 이미지 — 실행 파일과 `Bin/Modules` 의 라이브러리(Windows 는 코드가 거기 있고 `App.exe` 는 부트스트랩이다).
    `Bin/ThirdParty` 는 vcpkg 산출물이라 뺀다. 없는 실행 파일도 목록에 남겨 부르는 쪽이 진다."""
    list_binary: list[Path] = []
    for preset, stem in zip(SHIPPING_PRESETS, ("App", "Server")):
        bin_dir = get_bin_dir(preset, project_root)
        list_binary.append(bin_dir / executable_name(stem))
        list_binary += sorted(path for path in (bin_dir / "Modules").rglob("*") if path.suffix in (".dll", ".so"))
    return list_binary


def find_root_paths(data: bytes, root: str) -> list[str]:
    """@p data 에 남은 저장소 루트 @p root 아래 경로 글(종류마다 하나씩). 구분자는 `/` · `\\`(겹친 것 포함), 대소문자는 무시하고, 좁은 글 · UTF-16LE(`_CRT_WIDE`)를 본다."""
    list_part = [part for part in re.split(r"[\\/]+", root) if part]
    set_found: set[str] = set()
    for encoding, separator, tail, end in (("utf-8", rb"[\\/]+", rb"[^\x00-\x1f\"]{0,80}", rb"(?![\w.-])"),
                                           ("utf-16-le", rb"(?:[\\/]\x00)+", rb"(?:[^\x00-\x1f\"]\x00){0,80}", rb"(?![\w.-]\x00)")):
        pattern = re.compile(separator.join(re.escape(part.encode(encoding)) for part in list_part) + end + tail, re.IGNORECASE)
        set_found.update(match.decode(encoding, errors="replace") for match in pattern.findall(data))
    return sorted(set_found)


@dataclass(frozen=True)
class ImageScan:
    """배포 이미지에 남으면 안 되는 것 한 가지."""

    name: str                                 # 결과 줄의 이름
    passed_reason: str
    find: Callable[[bytes], list[str]]        # 이미지 바이트 → 남은 것


def validate_shipping_images(project_root: Path) -> list[SmokeResult]:
    """
    배포 이미지에 테스트용 전역 변수 이름 · 개발 등록 이름 · 빌드 기계의 저장소 경로가 남지 않았는지 본다. 이미지는 한 번씩만 읽어 검사 셋이 같은 바이트를 본다(검사마다 읽으면 이미지를 세 번 연다).
    테스트용 전역 변수 이름(`gv_` 로 시작해 다른 글과 섞이지 않는다)은 글 어디에 있든 남은 것이고, 개발 등록 이름은 C 문자열 하나와 같아야 남은 것이다.
    저장소 경로는 `__FILE__` · `__builtin_FILE` 이 남긴다(cmake 의 -fmacro-prefix-map 이 상대 경로로 적는다).
    """
    names = collect_absent_names(project_root)
    root = str(project_root.resolve())
    list_scan = [ImageScan("NoTestVariables", f"{len(names.test_variables)} test variable names checked", lambda data: find_names_left(data, names.test_variables, False)),
                 ImageScan("NoDevRegistrations", f"{len(names.dev_registrations)} dev registration names checked", lambda data: find_names_left(data, names.dev_registrations, True)),
                 ImageScan("NoBuildMachinePaths", "no repository path in the shipping binaries", lambda data: find_root_paths(data, root))]
    list_left: list[list[str]] = [[] for _ in list_scan]
    for binary in list_shipping_binaries(project_root):
        if binary.is_file() is False:
            return [SmokeResult(scan.name, binary, False, f"{binary} is missing") for scan in list_scan]
        data = binary.read_bytes()
        for left, scan in zip(list_left, list_scan):
            left += [f"{binary.name}:{text}" for text in scan.find(data)]
    folder = get_bin_dir(HOST_SHIPPING_CLIENT_PRESET, project_root)
    return [SmokeResult(scan.name, folder, not left, scan.passed_reason if not left else f"{len(left)} left in the shipping binaries: {', '.join(left[:20])}")
            for left, scan in zip(list_left, list_scan)]


def find_unlisted_libraries(bin_dir: Path) -> list[str]:
    """@p bin_dir 아래의 `.dll` 가운데 허용 목록 밖의 것을 상대 경로로 돌려줍니다."""
    return sorted(path.relative_to(bin_dir).as_posix() for path in bin_dir.rglob("*")
                  if path.suffix.lower() == ".dll" and path.name.lower() not in ALLOWED_SHIPPING_DLL_NAMES)


def validate_no_libraries(project_root: Path) -> SmokeResult:
    """배포 프리셋 둘의 `Bin` 에 허용 목록 밖의 DLL 이 없는지 본다."""
    list_left = [f"{preset}: {name}" for preset in SHIPPING_PRESETS for name in find_unlisted_libraries(get_bin_dir(preset, project_root))]
    reason = "no unlisted DLL in the shipping Bin folders" if not list_left else f"unlisted DLLs: {', '.join(list_left)}"
    return SmokeResult("NoLibraries", get_bin_dir(HOST_SHIPPING_CLIENT_PRESET, project_root), not list_left, reason)
