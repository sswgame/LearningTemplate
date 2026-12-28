"""
Scripts/environment_setup/toolchain_detect.py

도구 · SDK 경로 찾기 — 검색 루트 템플릿 확장 · 판 고르기 · vcpkg 루트 검증(`find_program` 의 PATHS 자리)과, 그것으로 찾은 도구체인 경로의 탐색 · 캐시.
"""

from __future__ import annotations

import logging
import os
import shutil
import sys
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path
from typing import Any, Callable, Iterable, Iterator

from common.host_platform import download_key, is_windows_host, platform_key
from common.project_constants import KEY_NINJA_DOWNLOAD_URLS, KEY_NINJA_PATH, KEY_NINJA_SEARCH_ROOTS, KEY_NINJA_SHA256, KEY_NINJA_TOOLS_SUBDIR, KEY_NINJA_VERSION
from common.project_paths import expand_path_template, normalize_path
from common.run_process import run_process
from common.tool_download import ensure_cached_download, extract_archive_safe, load_search_paths, record_engine_path, resolve_tools_subdir, tools_cache_dir


# ------------------------------------------------------------------------------
# 도구 설치 위치 찾기 — 검색 루트 템플릿 확장, 판 고르기, vcpkg 루트 검증(CMake find_program 의 PATHS 자리).
# ------------------------------------------------------------------------------
_RGLOB_SKIP_DIR_NAMES = {"buildtrees", "downloads", "packages"}


def get_or_find_cached(existing: dict[str, Any],
                    key: str,
                    find_func: Callable[..., Any],
                    *args: Any,
                    validate: Any | None = None) -> Any:
    """
    설정 파일에서 기존에 캐시된 값을 확인하고, 유효하지 않으면 탐색 함수(find_func)를 실행하여 새 값을 찾아 반환합니다.
    """
    cached_value = existing.get(key)
    if isinstance(cached_value, list) and cached_value:
        return cached_value
    if cached_value and isinstance(cached_value, str):
        is_valid_value = validate(cached_value) if callable(validate) else Path(cached_value).exists()
        if is_valid_value:
            return cached_value
    elif cached_value and not isinstance(cached_value, str):
        return cached_value
    return find_func(*args)


def find_first_existing_file(search_dirs: list[Path], file_names: list[str]) -> str:
    """
    지정된 디렉터리 목록을 순서대로 확인하여, 후보 파일명 중 가장 먼저 발견된 파일의 절대 경로를 반환합니다.
    """
    for directory in search_dirs:
        if not directory.is_dir():
            continue
        for file_name in file_names:
            if (candidate := directory / file_name).is_file():
                return str(candidate)
    return ""


def find_first_existing_file_recursive(search_dirs: list[Path], file_names: list[str]) -> str:
    """
    지정된 디렉터리들을 재귀적으로 탐색하여 일치하는 파일 경로를 찾습니다.
    (단, vcpkg의 buildtrees, downloads, packages 등 임시 빌드 폴더는 탐색에서 건너뜁니다.)
    """
    for directory in search_dirs:
        if not directory.is_dir():
            continue
        for file_name in file_names:
            try:
                for candidate in directory.rglob(file_name):
                    if not candidate.is_file():
                        continue
                    if any(part in _RGLOB_SKIP_DIR_NAMES for part in candidate.parts):
                        continue
                    return str(candidate)
            except (OSError, PermissionError):
                pass
    return ""


def _iter_search_root_templates(templates: Iterable[str],
                            *,
                            extras: dict[str, str] | None = None,
                            skip: Path | None = None) -> Iterator[Path]:
    """
    경로 템플릿 목록(${sourceDir}, 환경변수 등)을 실제 절대 경로로 치환하고, 실제로 존재하는 디렉터리만 순회(yield)합니다.
    """
    skip_resolved: Path | None = None
    if skip is not None:
        try:
            skip_resolved = skip.resolve()
        except OSError:
            skip_resolved = None

    for template in templates:
        root = Path(expand_path_template(str(template), extras=extras))
        if not root.exists():
            continue
        if skip_resolved is not None:
            try:
                if root.resolve() == skip_resolved:
                    continue
            except OSError:
                pass
        yield root


def _find_first_valid_root(templates: Iterable[str],
                       is_valid: Callable[[Path], bool],
                       *,
                       extras: dict[str, str] | None = None,
                       skip: Path | None = None) -> Path | None:
    """
    경로 템플릿 목록에서 유효성 검사 함수(isValid)를 통과하는 첫 번째 디렉터리의 절대 경로를 반환합니다.
    """
    return next(
        (
            root.resolve()
            for root in _iter_search_root_templates(templates, extras=extras, skip=skip)
            if is_valid(root)
        ),
        None,
    )


def _natural_version_key(text: str) -> list[Any]:
    """`llvm-9` 와 `llvm-21` 을 사전순이 아니라 숫자로 비교하기 위한 정렬 키입니다."""
    parts: list[Any] = []
    digits = ""
    for ch in text:
        if ch.isdigit():
            digits += ch
            continue
        if digits:
            parts.append(int(digits))
            digits = ""
        parts.append(ch)
    if digits:
        parts.append(int(digits))
    # int 와 str 이 섞이면 비교가 터진다 — 종류를 앞에 붙여 같은 종류끼리만 비교되게 한다.
    return [(0, v, "") if isinstance(v, int) else (1, 0, v) for v in parts]


def _select_latest_version(list_version: list[str]) -> str:
    """버전 폴더 이름들 중 최신(자연순 — `14.44.x` 가 `14.9.x` 보다 새것). 비면 빈 문자열."""
    return max(list_version, key=_natural_version_key, default="")


def expand_search_root_globs(roots: list[str]) -> list[str]:
    """
    `*` 가 든 절대 경로 항목을 실제로 존재하는 디렉터리들로 펼칩니다.

    손으로 `/usr/lib/llvm-20 … llvm-14` 를 나열해 두면 배포판이 새 메이저를 올릴 때마다 목록
    밖으로 조용히 비켜간다(예: 새로 나온 llvm-21). 펼친 결과는 높은 버전이 먼저 오도록
    자연순 내림차순으로 둔다 — 먼저 찾은 것을 쓰는 탐색이므로 최신이 앞이어야 한다.

    `${sourceDir}` 같은 템플릿이 든 항목은 여기서 건드리지 않는다 — 확장은 뒷단이 한다.
    """
    expanded: list[str] = []
    for root in roots:
        if "*" not in root or "${" in root:
            expanded.append(root)
            continue
        # 절대 경로는 뿌리(`/` · `C:\\`)부터 펼친다. `Path(".").glob` 은 Windows 드라이브 경로(`C:/Program Files/LLVM*`)를 NotImplementedError 로 거절했다
        pattern = Path(root)
        base = Path(pattern.anchor) if pattern.anchor else Path(".")
        try:
            matches = [str(m) for m in base.glob(str(pattern.relative_to(base))) if m.is_dir()]
        except OSError:
            matches = []
        expanded.extend(sorted(matches, key=_natural_version_key, reverse=True))
    return expanded


def _platform_search_roots(search: dict[str, Any], roots_key: str) -> list[str]:
    """
    설정 파일(SearchPaths.json)에서 현재 OS 플랫폼(windows, linux)에 해당하는 탐색 경로 목록을 가져옵니다.

    `*` 가 든 항목은 실제 디렉터리로 펼쳐진다(자연순 내림차순).
    """
    raw = search[roots_key]   # SearchPaths.defaults 의 필수 키 — 플랫폼 표면 이 플랫폼 칸도 필수
    if isinstance(raw, dict):
        return expand_search_root_globs(list(raw[platform_key()]))
    if isinstance(raw, list):
        return expand_search_root_globs([str(item) for item in raw])
    return []


def is_vcpkg_root(path: Path | str) -> bool:
    """
    vcpkg.cmake 파일의 존재 여부를 확인하여, 지정된 경로가 올바른 vcpkg 설치 루트인지 검사합니다.
    """
    try:
        return (Path(path) / "scripts" / "buildsystems" / "vcpkg.cmake").is_file()
    except OSError:
        return False


# ------------------------------------------------------------------------------
# 도구 · SDK 경로 탐색. 두 층이다.
#
# 1. 선언적 도구 탐색(`ToolDesc` · `find_tool_root` — Ninja · LLVM · vcpkg 가 같이 쓴다): OS 환경 변수 → 시스템 PATH →
#    SearchPaths.json 탐색 루트 → 프로젝트 로컬 `Tools/<subdir>` 키트. 없으면 부르는 쪽이 부트스트랩 · 다운로드한다.
# 2. 호스트 SDK · 빌드 도구 경로 탐색(Windows SDK, 매니페스트 도구, Ninja 설치).
# ------------------------------------------------------------------------------
@dataclass(frozen=True)
class ToolDesc:
    """
    외부 빌드/호스트 도구의 탐색 및 설정 규격을 정의하는 데이터클래스입니다.

    Attributes:
        name: 도구 표시명 (예: 'Ninja', 'LLVM', 'vcpkg').
        tools_subdir_key: SearchPaths 내 로컬 서브디렉터리 키 (예: 'ninja_tools_subdir').
        search_roots_key: SearchPaths 내 탐색 루트 배열 키 (예: 'ninja_search_roots').
        bin_names: 시스템 PATH 상에서 탐색할 실행 파일 이름 튜플 (예: ('ninja.exe', 'ninja')).
        env_vars: 우선 검사할 환경 변수 이름 튜플 (예: ('VCPKG_ROOT',)).
        download_urls_key: 자동 다운로드 URL 딕셔너리 키 (선택 사항).
        auto_bootstrap_key: SearchPaths 내 자동 부트스트랩 활성화 키 (선택 사항).
        env_auto_bootstrap_key: 환경 변수 자동 부트스트랩 오버라이드 키 (선택 사항).
        validate_func: 특정 디렉터리가 해당 도구의 유효한 루트인지 검증하는 콜백.
    """

    name: str
    tools_subdir_key: str
    search_roots_key: str
    bin_names: tuple[str, ...] = ()
    env_vars: tuple[str, ...] = ()
    download_urls_key: str | None = None
    auto_bootstrap_key: str | None = None
    env_auto_bootstrap_key: str | None = None
    validate_func: Callable[[Path], bool] | None = None


def find_tool_root(
    desc: ToolDesc,
    search: dict[str, Any] | None = None,
    *,
    logger: logging.Logger | None = None,
) -> Path | None:
    """
    선언된 ToolDesc에 따라 환경변수 -> 시스템 PATH -> SearchPaths -> 로컬 Tools 디렉터리 순서로
    도구의 설치 루트 디렉터리를 탐색합니다.

    Args:
        desc: 도구 명세 (ToolDesc).
        search: SearchPaths 딕셔너리 (None일 경우 load_search_paths() 호출).
        logger: 로깅에 사용할 Logger 객체 (선택 사항).

    Returns:
        유효한 도구 루트 Path 객체. 찾지 못한 경우 None.
    """
    search_config = search if search is not None else load_search_paths()
    log = logger or logging.getLogger(desc.name)
    tools_dir = resolve_tools_subdir(desc.tools_subdir_key, search_config)
    extras = {desc.tools_subdir_key: search_config[desc.tools_subdir_key]}

    def is_valid(candidate: Path) -> bool:
        if desc.validate_func is not None:
            return desc.validate_func(candidate)
        return candidate.is_dir()

    # 1. 환경변수 확인
    for env_var in desc.env_vars:
        if (env_val := os.environ.get(env_var)) and is_valid(Path(env_val)):
            log.info(f"[{desc.name}] Using {env_var}: {env_val}")
            return Path(normalize_path(env_val))

    # 2. 시스템 PATH 상의 바이너리 확인
    for bin_name in desc.bin_names:
        if found_bin := shutil.which(bin_name):
            bin_path = Path(found_bin).resolve()
            for parent_candidate in (bin_path.parent, bin_path.parent.parent):
                if is_valid(parent_candidate):
                    log.info(f"[{desc.name}] Using PATH: {parent_candidate}")
                    return Path(normalize_path(str(parent_candidate)))

    # 3. SearchPaths.json 탐색 루트 확인
    found = _find_first_valid_root(
        _platform_search_roots(search_config, desc.search_roots_key),
        is_valid,
        extras=extras,
        skip=tools_dir,
    )
    if found:
        log.info(f"[{desc.name}] Using search root: {found}")
        return Path(normalize_path(str(found)))

    # 4. 로컬 Tools/<subdir> 키트 확인
    if is_valid(tools_dir):
        log.info(f"[{desc.name}] Using project kit: {tools_dir}")
        return tools_dir

    return None


# ==============================================================================
# 호스트 SDK / 컴파일러 / 빌드 도구 경로
# ==============================================================================

def find_manifest_tool_path(sdk_dir: str, sdk_version: str) -> str:
    """
    Windows SDK 의 mt.exe 경로. SDK `bin/<판>/` 다음 SDK `bin/10.*`(높은 판부터)를 보고 판마다 x64 → x86 차례다.
    본 프로젝트와 vcpkg 포트가 이 값 하나(ToolchainConfig.json `manifest_tool_path`)를 읽는다. Windows 가 아니거나 못 찾으면 빈 문자열이다.
    llvm-mt 는 보지 않는다: libxml2 없이 지은 llvm-mt 는 매니페스트를 합치지 못하고(고정 키트에는 없다), clang-cl 이 Windows 를 겨냥하면 SDK 는 늘 있다.
    """
    if not is_windows_host() or not sdk_dir:
        return ""
    bin_root = Path(sdk_dir) / "bin"
    # 레지스트리가 고른 Include 판에 bin 이 없는 설치가 있어 bin 의 다른 판도 본다.
    list_installed = sorted((entry.name for entry in bin_root.glob("10.*") if entry.is_dir()), key=_natural_version_key, reverse=True)
    for version in ([sdk_version] if sdk_version else []) + list_installed:
        for arch in ("x64", "x86"):
            candidate = bin_root / version / arch / "mt.exe"
            if candidate.is_file():
                return normalize_path(candidate)
    return ""


@lru_cache(maxsize=1)
def find_windows_sdk_path() -> tuple[str, str]:
    """
    시스템에 설치된 최신 Windows 10/11 SDK 경로와 버전을 레지스트리에서 탐색하여 반환합니다.

    Returns:
        (SDK 설치 경로, SDK 버전) 튜플. (Windows 환경이 아니거나 찾지 못하면 빈 문자열 튜플)
    """
    if not is_windows_host():
        return "", ""
    # 개발자 셸의 두 변수가 함께 있을 때만 쓴다 — 버전 없이 폴더만 돌려주면 쓰는 쪽이 판을 모른다. 아니면 레지스트리가 정본이다.
    env_sdk_dir, env_sdk_version = os.environ.get("WindowsSdkDir"), os.environ.get("WindowsSDKVersion")
    if env_sdk_dir and env_sdk_version and Path(env_sdk_dir).exists():
        return normalize_path(env_sdk_dir), env_sdk_version.strip("\\")
    import winreg

    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows Kits\Installed Roots") as key:
            kits_root, _ = winreg.QueryValueEx(key, "KitsRoot10")
        include_dir = Path(kits_root) / "Include"
        latest_version = _select_latest_version([entry.name for entry in include_dir.iterdir() if entry.name.startswith("10.")]) if kits_root and include_dir.is_dir() else ""
    except OSError as error:
        # 레지스트리 키가 없거나 폴더를 못 읽음 — "설치 안 됨" 과 구별되도록 이유를 남긴다.
        print(f"[ToolchainDetect] Windows SDK 위치를 레지스트리에서 찾지 못했습니다: {error}", file=sys.stderr)
        return "", ""
    return (normalize_path(kits_root), latest_version) if latest_version else ("", "")


# ==============================================================================
# 빌드 도구 탐색 및 다운로드 (Ninja)
# ==============================================================================

def _setup_build_tool(tool_name: str,
                           exe_name: str,
                           subdir_key: str,
                           search_roots_key: str,
                           download_urls_key: str,
                           sha256_key: str,
                           path_key: str,
                           is_current: Callable[[Path], bool]) -> str:
    """도구 탐색 및 다운로드(zip 으로 받아 `Tools/<이름>` 에 푼다). 찾은 실행 파일은 툴체인 캐시의 @p path_key 에 적는다(CMake · setup 이 읽는 키)."""
    import logging
    logger = logging.getLogger("Environment")
    logger.info(f"[{tool_name}] Checking {tool_name}...")

    search = load_search_paths()
    tools_dir = resolve_tools_subdir(subdir_key, search)
    local_exe_path = tools_dir / exe_name

    def _is_usable(root: Path) -> bool:
        exe_path = root if root.is_file() else root / exe_name
        return exe_path.is_file() and is_current(exe_path)

    desc = ToolDesc(
        name=tool_name,
        tools_subdir_key=subdir_key,
        search_roots_key=search_roots_key,
        bin_names=(exe_name, exe_name.replace(".exe", "") if is_windows_host() else exe_name),
        validate_func=_is_usable,
    )
    if found := find_tool_root(desc, search, logger=logger):
        resolved_exe = found if found.is_file() else (found / exe_name if (found / exe_name).is_file() else found)
        return record_engine_path(path_key, resolved_exe)

    url = search[download_urls_key][download_key()]   # SearchPaths.defaults 의 필수 키 — 없으면 KeyError

    logger.info(f"[{tool_name}] Downloading into {tools_dir}")
    tools_dir.mkdir(parents=True, exist_ok=True)
    archive_name = url.rsplit("/", 1)[-1]
    archive_path = ensure_cached_download(url, tools_cache_dir() / archive_name, search[sha256_key][download_key()], label=tool_name)

    # 받은 압축을 풀다 실패하면 "도구 없음" 이 아니라 오류다 — 예외 그대로 멈춘다. 빈 임시 폴더에 푼 뒤 실행 파일을 한 번에 옮긴다:
    # 제자리에 풀다 끊기면 반쯤 쓴 실행 파일이 남고, 다음 실행의 탐색(`_is_usable` — 파일이 있는가)이 그것을 쓴다.
    staging = tools_dir.with_name(f"_{tools_dir.name}_staging")
    shutil.rmtree(staging, ignore_errors=True)
    extract_archive_safe(archive_path, staging)
    if not (staging / exe_name).is_file():
        raise RuntimeError(f"[{tool_name}] 압축을 풀었지만 {exe_name} 가 없습니다: {archive_path}")
    os.replace(staging / exe_name, local_exe_path)
    shutil.rmtree(staging, ignore_errors=True)
    if not is_windows_host():
        os.chmod(local_exe_path, 0o755)
    logger.info(f"[{tool_name}] Installed: {local_exe_path}")
    return record_engine_path(path_key, local_exe_path)


def is_current_ninja(executable: str | Path) -> bool:
    """`ninja --version` 이 `ninja_version` 이상인가. 판을 올려도 PATH · Tools · 툴체인 캐시의 옛 ninja 가 계속 쓰이지 않게 한다."""
    result = run_process([executable, "--version"], timeout_seconds=20)
    return result.succeeded and _natural_version_key(result.stdout.strip()) >= _natural_version_key(str(load_search_paths()[KEY_NINJA_VERSION]))


def setup_ninja() -> str:
    """시스템 PATH 또는 SearchPaths.json에서 Ninja 빌드 도구를 탐색하며, 없을 경우 다운로드하여 Tools/Ninja에 설치합니다."""
    exe_name = "ninja.exe" if is_windows_host() else "ninja"

    return _setup_build_tool("Ninja", exe_name, KEY_NINJA_TOOLS_SUBDIR, KEY_NINJA_SEARCH_ROOTS, KEY_NINJA_DOWNLOAD_URLS, KEY_NINJA_SHA256, KEY_NINJA_PATH, is_current_ninja)


def setup_render_doc() -> Path | None:
    """
    RenderDoc 휴대용 판(zip, 관리자 권한 없음)을 `Tools/RenderDoc` 에 받는다. 이미 있으면 그대로 둔다. Windows 만 받고 다른 OS 는 None 이다.
    압축 안에 `RenderDoc_<판>_64/` 폴더가 하나 있어 빈 임시 폴더에 푼 뒤 그 폴더를 옮긴다(반쯤 풀린 폴더를 남기지 않는다).
    런타임 `RenderDocCapture` 는 같은 표 칸(`renderdoc_tools_subdir`)을 configure 때 읽는다(`config::kDirToolsRenderDoc`).
    """
    if not is_windows_host():
        return None   # Linux 는 배포판 꾸러미(librenderdoc.so)를 동적 링커가 찾는다
    search = load_search_paths()
    tools_dir = resolve_tools_subdir("renderdoc_tools_subdir", search)
    url = search["renderdoc_download_urls"][platform_key()]   # 필수 키 — 없으면 KeyError
    archive_sha256 = search["renderdoc_sha256"][platform_key()]
    # 폴더 이름에 판이 없어, 푼 압축본의 SHA-256 을 안에 적고 고정 값과 견준다(cmdline-tools 설치와 같다).
    stamp = tools_dir / ".sw_archive_sha256"
    if (tools_dir / "renderdoc.dll").is_file() and stamp.is_file() and stamp.read_text(encoding="utf-8") == archive_sha256:
        return tools_dir
    if tools_dir.exists():   # 사람이 둔 것일 수 있다 — 지우지 않고 멈춘다
        raise RuntimeError(f"[RenderDoc] {tools_dir} 가 있지만 고정한 판이 아닙니다. 폴더를 치운 뒤 다시 설치하세요")
    archive_name = url.rsplit("/", 1)[-1]
    archive_path = ensure_cached_download(url, tools_cache_dir() / archive_name, archive_sha256, label="RenderDoc")
    staging = tools_dir.with_name(f"_{tools_dir.name}_staging")   # 같은 볼륨이라 rename 이 한 번에 옮긴다
    shutil.rmtree(staging, ignore_errors=True)
    extract_archive_safe(archive_path, staging)
    unpacked = staging / Path(archive_name).stem
    for required in ("renderdoc.dll", "renderdoccmd.exe"):
        if not (unpacked / required).is_file():
            raise RuntimeError(f"[RenderDoc] 압축을 풀었지만 {unpacked / required} 가 없습니다: {archive_path}")
    (unpacked / stamp.name).write_text(archive_sha256, encoding="utf-8")
    unpacked.rename(tools_dir)
    shutil.rmtree(staging, ignore_errors=True)
    logging.getLogger("Environment").info(f"[RenderDoc] Installed {search['renderdoc_version']}: {tools_dir}")
    return tools_dir
