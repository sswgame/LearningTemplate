"""
Scripts/common/project_paths.py

프로젝트 루트 디렉터리 탐색, 경로 정규화, 템플릿 치환, 폴더 아래 파일 목록, 깔아 둔 파이썬 패키지 폴더. 호스트 플랫폼 판별은 `host_platform.py` 다.
"""

from __future__ import annotations

import functools
import json
import os
import re
import sys
from collections.abc import Iterable
from pathlib import Path, PurePosixPath
from typing import Any

from common.host_platform import HOST
from common.project_constants import DEV_FOLDERS_FILE, DIR_PYTHON_PACKAGES


PathLike = str | Path


@functools.lru_cache(maxsize=1)
def get_project_root() -> Path:
    """
    CMakeLists.txt 파일이 존재하는 디렉터리를 찾아 프로젝트 최상위 루트 경로를 반환합니다.
    """
    start_dir = Path(__file__).resolve().parents[1]
    for candidate in [start_dir, *start_dir.parents]:
        if (candidate / "CMakeLists.txt").is_file():
            return candidate
    return start_dir.parent


def get_python_package_dir() -> Path:
    """이 인터프리터의 서드파티 패키지(지금 numpy 하나) 폴더. `setup --install` 이 고정 휠을 여기에 푼다(`common/tool_download.py`)."""
    return Path(__file__).resolve().parents[2] / DIR_PYTHON_PACKAGES / f"{sys.implementation.cache_tag}-{HOST.key}"


def add_package_path() -> None:
    """깔린 패키지 폴더를 `sys.path` 앞에 올린다(전역에 깔린 다른 판이 고정 판을 가리지 않게). `common/__init__.py` 가 부르므로 numpy 는 `common` 을 import 한 뒤에 import 한다."""
    folder = get_python_package_dir()
    if folder.is_dir():
        sys.path.insert(0, str(folder))


def get_build_dir(preset: str, project_root: Path | None = None) -> Path:
    """빌드 프리셋의 빌드 폴더 — CMakePresets.json 의 `binaryDir`(`${sourceDir}/build/${presetName}`)와 같은 자리."""
    return (project_root or get_project_root()) / "build" / preset


def get_bin_dir(preset: str, project_root: Path | None = None) -> Path:
    """빌드 프리셋의 실행 파일 폴더(`build/<프리셋>/Bin`)."""
    return get_build_dir(preset, project_root) / "Bin"


# `Bin` 아래 폴더 이름 — CMake `SW_MODULE_FOLDER_NAME` · `SW_THIRD_PARTY_FOLDER_NAME`(cmake/Modules/Build/ModuleOutputs.cmake)과 같다. `Bin` 최상위에는 실행 파일만 둔다.
BIN_MODULE_FOLDER = "Modules"   # 우리 공유 라이브러리(엔진 계열 · 호스트 코드 이미지 · 모듈). 그 아래 성격 폴더(cmake `SW_MODULE_GROUPS`)에 둔다
BIN_THIRD_PARTY_FOLDER = "ThirdParty"   # 서드파티 DLL · 쿠킹 도구(tint)


def normalize_path(path_string: PathLike) -> str:
    """
    경로 문자열을 정규화하여 POSIX 스타일(슬래시 사용) 문자열로 반환합니다.

    게이트가 include 마다 부른다(트리 전체에서 수십만 번) — 이미 정규형인 글자(`\\` · `//` · `.` 조각 · 끝 `/` · 드라이브 `:` 가 없는 것)는
    `Path` 를 만들지 않고 그대로 돌려준다. 답은 `Path(x).as_posix()` 와 같다.
    """
    if isinstance(path_string, str):
        if not path_string:
            return ""
        if ("\\" not in path_string and "//" not in path_string and "/./" not in path_string and ":" not in path_string
                and not path_string.startswith("./") and not path_string.endswith(("/", "/."))):
            return path_string
    return Path(path_string).as_posix()


def _read_folder_names() -> dict[str, Any]:
    """소스 · 테스트 뿌리와 `Dev` · `Editor` 폴더 이름(`DevFolders.json` 의 `_folderNames` — C++ 생성 헤더와 CMake 가 읽는 같은 칸). 칸이 없으면 import 에서 멈춘다."""
    return json.loads((get_project_root() / DEV_FOLDERS_FILE).read_text(encoding="utf-8"))["_folderNames"]


_FOLDER_NAMES = _read_folder_names()
SOURCE_FOLDER: str = _FOLDER_NAMES["_source"]
TEST_FOLDER: str = _FOLDER_NAMES["_test"]
UNIT_TEST_FOLDER: str = _FOLDER_NAMES["_unitTest"]
DEV_FOLDER: str = _FOLDER_NAMES["_dev"]
EDITOR_FOLDER: str = _FOLDER_NAMES["_editor"]
TEST_SUBFOLDERS: tuple[str, ...] = (UNIT_TEST_FOLDER, _FOLDER_NAMES["_testFramework"], *_FOLDER_NAMES["_otherTests"])   # 테스트 뿌리 바로 아래 폴더 전부
SOURCE_ROOT = f"{SOURCE_FOLDER}/"   # 제품 C++ 뿌리(저장소 기준 접두)
TEST_ROOT = f"{TEST_FOLDER}/"   # 테스트 뿌리
UNIT_TEST_ROOT = f"{TEST_ROOT}{UNIT_TEST_FOLDER}/"   # 단위 테스트 뿌리. 아래는 `Source/` 와 같은 모듈 경로다(`Test/Unit/Engine/Audio/<파일>.cpp` 는 `Source/Engine/Audio/` 의 테스트)
TEST_FRAMEWORK_ROOT = f"{TEST_ROOT}{_FOLDER_NAMES['_testFramework']}/"   # 개발 구성의 Core 가 함께 짓는 테스트 틀(Source/Core/CMakeLists.txt)
SCRIPT_TEST_ROOT = "Scripts/Test/"   # 스크립트 테스트 뿌리(도구 옆 한곳 — 사용자 결정 2026-12-27). 아래는 `Scripts/` 와 같은 폴더 이름이다(`Scripts/Test/lint/test_*.py` 는 `Scripts/lint/` 의 테스트)
CODE_ROOTS = (SOURCE_ROOT, UNIT_TEST_ROOT, TEST_FRAMEWORK_ROOT)   # 코드 규칙을 지키는 C++ 뿌리(제품 · 단위 테스트 · 테스트 틀). `Test/Integration/` 은 띄워 보는 드라이버 · 파서 픽스처(일부러 규칙을 어긴다)라 뺀다
THIRD_PARTY_FOLDER = "ThirdParty"   # 남의 코드 폴더 이름 — 경로 마디가 이것이면 우리 규칙을 보지 않는다
SKIP_THIRD_PARTY = frozenset({THIRD_PARTY_FOLDER})   # 린트 규칙의 `skip_parts` 에 그대로 둔다


def is_test_path(path_string: PathLike) -> bool:
    """저장소 기준 경로가 테스트 소스(`Test/` 아래 전부, 스크립트는 `SCRIPT_TEST_ROOT` 아래)인지.
    C++ 쪽 짝은 CMake `SW_TEST_SOURCE_REGEX`(SourceTree.cmake) · C++ `SourcePathUtil::isTestSourcePath`(Core/Base/SourcePathUtil.h)다."""
    text = normalize_path(path_string)
    return text.startswith((TEST_ROOT, SCRIPT_TEST_ROOT))


def find_module_path(path_string: PathLike) -> str | None:
    """저장소 기준 경로의 모듈 경로(`Engine/Audio/…`). `Source/` 아래면 그 뒤, `Test/Unit/` 아래면 그 뒤다. 둘 다 아니면 None."""
    text = normalize_path(path_string)
    for root in (SOURCE_ROOT, UNIT_TEST_ROOT):
        if text.startswith(root):
            return text[len(root):]
    return None


def to_source_form(path_string: PathLike) -> str:
    """단위 테스트 짝 경로(`Test/Unit/<모듈 경로>`)를 모듈 폴더 꼴(`Source/<모듈 경로>`)로 바꾼다. 나머지는 그대로다.
    모듈 폴더에 묶인 규칙(낱말 범위 · 기능 폴더 고르기)이 테스트를 그 모듈의 것으로 읽게 한다(실행기 TestRunner 도 두 꼴을 같게 읽는다)."""
    text = normalize_path(path_string)
    return f"{SOURCE_ROOT}{text[len(UNIT_TEST_ROOT):]}" if text.startswith(UNIT_TEST_ROOT) else text


def expand_path_template(template: str, extras: dict[str, str] | None = None) -> str:
    """
    경로 템플릿 내의 예약된 변수(${sourceDir}, ${ProjectRoot})와
    추가 변수(extras), 환경 변수를 실제 값으로 확장하여 반환합니다.
    """
    if not template:
        return ""
    project_root = str(get_project_root())
    expanded = template.replace("${sourceDir}", project_root).replace("${ProjectRoot}", project_root)
    if extras:
        for key, value in extras.items():
            expanded = expanded.replace(f"${{{key}}}", str(value))

    def _replace_brace_env(match: re.Match[str]) -> str:
        key = match.group(1)
        env_value = os.environ.get(key)
        return env_value if env_value is not None else match.group(0)

    expanded = re.sub(r"\$\{([A-Za-z0-9_()]+)\}", _replace_brace_env, expanded)
    return os.path.expandvars(expanded)


def _append_file_entries(directory: str, case_sensitive: bool, list_entry: list[os.DirEntry[str]]) -> None:
    """`directory` 아래 파일 항목을 `Path` 정렬 순서로 @p list_entry 에 잇는다 — 이름 순으로 돌며 폴더는 그 자리에서 내려간다."""
    try:
        with os.scandir(directory) as entries:
            list_child = sorted(entries, key=(lambda entry: entry.name) if case_sensitive else (lambda entry: entry.name.lower()))
    except OSError:   # 없는 폴더 · 읽지 못하는 폴더는 `os.walk` 처럼 건너뛴다
        return
    for entry in list_child:
        if not entry.is_dir():
            list_entry.append(entry)
        elif not entry.is_symlink():
            _append_file_entries(entry.path, case_sensitive, list_entry)


def scan_file_entries_under(root: Path) -> list[os.DirEntry[str]]:
    """`root` 아래 모든 파일의 `os.DirEntry` 를 지금 디스크에서 읽는다(캐시 없음, `Path` 정렬 순서 — `sorted(root.rglob("*"))` 의 파일과 같다).

    폴더마다 이름을 정렬해 깊이 우선으로 내려가면 곧 `Path` 정렬 순서다(경로 마디를 차례로 견준다 — Windows 는 소문자로). 모은 뒤 `Path` 를 통째로 정렬하면
    견줄 때마다 마디를 다시 풀어 파일 7 천 개에 0.2 초가 들었다. 심볼릭 링크 폴더는 `os.walk` 처럼 따라 들어가지 않는다.
    항목은 크기 · 수정 시각을 함께 든다(`entry.stat()` — Windows 는 폴더를 읽을 때 받은 값이라 파일마다 다시 묻지 않는다).
    """
    list_entry: list[os.DirEntry[str]] = []
    _append_file_entries(str(root), isinstance(root, PurePosixPath), list_entry)
    return list_entry


def _make_child_prefix(folder: str) -> str:
    """폴더 글 뒤에 구분자를 붙인 것 — 그 아래 항목의 `entry.path` 는 모두 이 글로 시작한다(뿌리 `D:\\` · `/` 는 이미 구분자로 끝난다)."""
    return folder if folder.endswith(os.sep) else folder + os.sep


#: 폴더(글) → 그 아래 파일 항목. `list_file_entries_under` 가 프로세스 동안 쥔다.
_map_file_entries: dict[str, tuple[os.DirEntry[str], ...]] = {}


def list_file_entries_under(root: Path) -> tuple[os.DirEntry[str], ...]:
    """`scan_file_entries_under` 의 결과를 프로세스 동안 쥔다 — 폴더마다 한 번만 디스크를 훑는다. 이미 훑은 폴더의 하위 폴더는 그 목록에서 잘라 낸다.

    configure 생성기(`Scripts/generators/run_generators.py`)는 한 프로세스에서 소스 표 · 층 표 여럿 · 매니페스트가 같은 `Source/` · `Test/` 를 읽는다. 저마다 훑으면
    폴더 열기(Windows 에서 폴더마다 0.2 ms)가 생성기 시간의 절반이었다. 잘라 낸 것이 비면 직접 훑는다(빈 폴더이거나 넘긴 경로의 대소문자가 디스크와 다르다).
    프로세스 안에서 트리가 바뀌지 않는 짧은 도구 전용이다(오래 도는 프로세스 · 트리를 고치는 테스트는 `scan_file_entries_under` 를 쓴다).
    """
    key = str(root)
    if key not in _map_file_entries:
        prefix = _make_child_prefix(key)
        list_entry: list[os.DirEntry[str]] = []
        for cached_root, list_cached in _map_file_entries.items():
            if key.startswith(_make_child_prefix(cached_root)):
                list_entry = [entry for entry in list_cached if entry.path.startswith(prefix)]
                break
        _map_file_entries[key] = tuple(list_entry or scan_file_entries_under(root))
    return _map_file_entries[key]


def collect_folders(list_path: Iterable[str]) -> frozenset[str]:
    """@p list_path(posix 상대 경로)의 파일이 든 폴더 모두(뿌리는 뺀다)."""
    set_folder: set[str] = set()
    for path in list_path:
        cut = path.rfind("/")
        while cut > 0 and (folder := path[:cut]) not in set_folder:   # 이미 든 폴더의 위 폴더는 모두 들어 있다
            set_folder.add(folder)
            cut = folder.rfind("/")
    return frozenset(set_folder)


@functools.lru_cache(maxsize=None)
def list_files_under(root: Path) -> tuple[Path, ...]:
    """`root` 아래 모든 파일(경로 정렬 — `sorted(root.rglob("*"))` 의 파일과 같은 순서). 한 프로세스에서 폴더마다 한 번만 훑는다(`list_file_entries_under`)."""
    return tuple(Path(entry.path) for entry in list_file_entries_under(root))


@functools.lru_cache(maxsize=None)
def list_relative_files_under(root: Path) -> tuple[str, ...]:
    """`list_files_under` 와 같은 파일 · 같은 차례의 `root` 기준 경로(`/` 구분자). 파일마다 `Path.relative_to` 를 부르면 파일 하나에 30 µs 가 든다 — 글자만 자른다."""
    prefix_length = len(_make_child_prefix(str(root)))
    return tuple(entry.path[prefix_length:].replace(os.sep, "/") for entry in list_file_entries_under(root))
