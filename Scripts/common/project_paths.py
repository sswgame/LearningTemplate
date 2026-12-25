"""
Scripts/common/project_paths.py

프로젝트 루트 디렉터리 탐색, 경로 정규화, 템플릿 치환, 폴더 아래 파일 목록. 호스트 플랫폼 판별은 `host_platform.py` 다.
"""

from __future__ import annotations

import functools
import os
import re
from collections.abc import Iterable
from pathlib import Path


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


UNIT_TEST_ROOT = "Test/Unit/"   # 단위 테스트 뿌리. 아래는 `Source/` 와 같은 모듈 경로다(`Test/Unit/Engine/Audio/<파일>.cpp` 는 `Source/Engine/Audio/` 의 테스트)
SOURCE_ROOT = "Source/"   # 제품 C++ 뿌리(저장소 기준 접두)
CODE_ROOTS = (SOURCE_ROOT, UNIT_TEST_ROOT, "Test/Framework/")   # 코드 규칙을 지키는 C++ 뿌리(제품 · 단위 테스트 · 테스트 틀). `Test/Integration/` 은 띄워 보는 드라이버 · 파서 픽스처(일부러 규칙을 어긴다)라 뺀다
THIRD_PARTY_FOLDER = "ThirdParty"   # 남의 코드 폴더 이름 — 경로 마디가 이것이면 우리 규칙을 보지 않는다
SKIP_THIRD_PARTY = frozenset({THIRD_PARTY_FOLDER})   # 린트 규칙의 `skip_parts` 에 그대로 둔다


def is_test_path(path_string: PathLike) -> bool:
    """저장소 기준 경로가 테스트 소스(`Test/` 아래)인지.
    CMake `SW_TEST_SOURCE_REGEX`(SourceTree.cmake) · C++ `isTestSourcePath`(Core/Base/DevSourcePath.h)와 같은 자리를 본다."""
    text = normalize_path(path_string)
    return text.startswith("Test/")


def find_module_path(path_string: PathLike) -> str | None:
    """저장소 기준 경로의 모듈 경로(`Engine/Audio/…`). `Source/` 아래면 그 뒤, `Test/Unit/` 아래면 그 뒤다. 둘 다 아니면 None."""
    text = normalize_path(path_string)
    for root in ("Source/", UNIT_TEST_ROOT):
        if text.startswith(root):
            return text[len(root):]
    return None


def to_source_form(path_string: PathLike) -> str:
    """단위 테스트 짝 경로(`Test/Unit/<모듈 경로>`)를 모듈 폴더 꼴(`Source/<모듈 경로>`)로 바꾼다. 나머지는 그대로다.
    모듈 폴더에 묶인 규칙(낱말 범위 · 기능 폴더 고르기)이 테스트를 그 모듈의 것으로 읽게 한다(실행기 TestRunner 도 두 꼴을 같게 읽는다)."""
    text = normalize_path(path_string)
    return f"Source/{text[len(UNIT_TEST_ROOT):]}" if text.startswith(UNIT_TEST_ROOT) else text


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
    """`root` 아래 모든 파일(경로 정렬 — `sorted(root.rglob("*"))` 의 파일과 같은 순서). 한 프로세스에서 폴더마다 한 번만 훑는다.

    configure 생성기(`Scripts/generators/run_generators.py`)는 한 프로세스에서 층 표 여럿 · 매니페스트가 같은 `Source/` 를
    따로 rglob 하고 항목마다 `is_file()` 을 물어 같은 트리를 네 번 훑었다. 부분 폴더는 그 폴더를 `root` 로 넘긴다 — `Source/` 목록을 `is_relative_to` 로
    거르면 부분 폴더마다 전체를 pathlib 비교로 다시 돌아 구성 생성기가 초 단위로 걸린다(2026-12-23).
    프로세스 안에서 트리가 바뀌지 않는 짧은 도구 전용이다(오래 도는 프로세스는 쓰지 않는다).
    """
    list_path: list[Path] = []
    for directory, _, list_file_name in os.walk(root):
        list_path.extend(Path(directory, name) for name in list_file_name)
    return tuple(sorted(list_path))
