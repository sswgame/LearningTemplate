"""
Scripts/common/tool_download.py

고정한 도구를 받아 푸는 자리 — 툴체인 경로 설정, 내려받기와 압축 풀기, PyPI 휠, 파이썬 패키지, clang-format.
"""

from __future__ import annotations

import contextlib
import json
import os
import shutil
import sys
import sysconfig
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import TYPE_CHECKING, Any, Callable, Iterator

if TYPE_CHECKING:
    import tarfile

from common.config_file import read_optional_config, require_config
from common.file_store import file_sha256, lock_shared_file, replace_text_atomically
from common.host_platform import host_machine, is_windows_host
from common.project_constants import (DIR_BUILD_ENV, DIR_CONFIG_ENV, DIR_TOOLS_CACHE, FILE_SEARCH_PATHS, FILE_SEARCH_PATHS_DEFAULTS, FILE_TOOLCHAIN_CONFIG,
                                      KEY_CLANG_FORMAT_VERSION, KEY_CLANG_FORMAT_WHEEL_SHA256, KEY_LLVM_PATH, KEY_LLVM_TOOLS_SUBDIR, KEY_NUMPY_WHEEL_SHA256)
from common.project_paths import get_project_root, get_python_package_dir, normalize_path
from common.run_process import run_process


# ------------------------------------------------------------------------------
# 툴체인 경로 캐시(ToolchainConfig.json)와 도구 검색 경로(SearchPaths.json) 읽기 · 쓰기. 설정 JSON 읽기 자체는 `config_file.py` 다.
# ------------------------------------------------------------------------------
def _merge_json_dict(base: dict[str, Any], override: dict[str, Any]) -> dict[str, Any]:
    """
    기본 설정값(base) 위에 로컬 사용자 설정값(override)을 덮어써서 병합합니다.

    - 중첩 딕셔너리(dict)는 재귀적으로 병합합니다.
    - 리스트나 일반 값은 로컬에 값이 있으면 로컬 값으로 완전히 교체합니다.
    - 로컬에 없는 새 키는 기본값(base)을 그대로 유지합니다.
    """
    merged = dict(base)
    for key, value in override.items():
        existing = merged.get(key)
        if isinstance(existing, dict) and isinstance(value, dict):
            merged[key] = _merge_json_dict(existing, value)
        else:
            merged[key] = value
    return merged


def load_toolchain_config(project_root: Path | None = None) -> dict[str, Any] | None:
    """
    개발 환경 툴체인 경로 캐시 파일(build/Environment/ToolchainConfig.json)을 읽어 반환합니다. @p project_root 가 없으면 이 작업 폴더의 것이다(워크트리에는 없다).

    이 파일은 Environment 가 채우는 캐시라 처음 실행에는 없다 — 없으면 None 이다. 빈 사전으로 바꾸지 않는다:
    호출부의 `.get(키, 기본값)` 이 "캐시 없음" 을 조용히 삼키지 못하게 호출부가 None 을 직접 다룬다. 깨졌으면 멈춘다.
    """
    config_file = (project_root or get_project_root()) / DIR_BUILD_ENV / FILE_TOOLCHAIN_CONFIG
    return read_optional_config(config_file)


def update_toolchain_config(key: str, value: Any) -> None:
    """
    ToolchainConfig.json에 특정 키-값을 기록합니다.
    (기존 값과 동일하면 디스크 쓰기를 생략하여 불필요한 CMake 재구성을 방지합니다.)
    읽기부터 쓰기까지 프로세스 사이 잠금 하나로 묶는다 — 워크트리마다 도는 setup 이 서로 다른 키를 쓰면 나중 쓰기가 앞 쓰기의 키를 지웠다.
    """
    config_dir = get_project_root() / DIR_BUILD_ENV
    config_file = config_dir / FILE_TOOLCHAIN_CONFIG
    config_dir.mkdir(parents=True, exist_ok=True)
    normalized_value = normalize_path(str(value)) if isinstance(value, (str, Path)) else value
    with lock_shared_file(config_file):
        cached = load_toolchain_config()
        config_data = {} if cached is None else cached  # 처음 기록이면 새 캐시를 만든다
        if config_data.get(key) == normalized_value:
            return
        config_data[key] = normalized_value
        replace_text_atomically(config_file, json.dumps(config_data, indent=4))


def _expand_self_references(config: dict[str, Any]) -> dict[str, Any]:
    """
    설정 안의 `${key}` 를 같은 설정의 최상위 스칼라 값으로 치환합니다.

    도구 버전이 URL 안에 두 번씩 박혀 있으면(`llvmorg-20.1.8/clang+llvm-20.1.8-…`) 올릴 때마다
    여러 줄을 손대야 하고, 플랫폼 하나를 빠뜨리면 그때부터 PC 마다 다른 버전을 쓰게 된다(Windows 20 /
    Linux 18 처럼). 버전을 키 하나로 두고 URL 은 그것을
    참조하게 하면 올릴 자리가 한 곳뿐이다.

    `${sourceDir}`·`${ProgramFiles}` 처럼 여기서 값을 알 수 없는 것은 건드리지 않는다 —
    경로 확장은 쓰는 자리에서 `expand_path_template` 이 맥락을 갖고 한다.
    """
    scalars = {key: str(value) for key, value in config.items() if isinstance(value, (str, int, float))}
    if not scalars:
        return config

    def _substitute(value: Any) -> Any:
        if isinstance(value, str):
            for key, replacement in scalars.items():
                value = value.replace(f"${{{key}}}", replacement)
            return value
        if isinstance(value, dict):
            return {k: _substitute(v) for k, v in value.items()}
        if isinstance(value, list):
            return [_substitute(v) for v in value]
        return value

    return {key: _substitute(value) for key, value in config.items()}


def load_search_paths() -> dict[str, Any]:
    """
    도구 탐색 경로 설정(SearchPaths.json)을 읽어 반환합니다.

    - SearchPaths.json 은 손으로 적는 선택 파일이다. 없으면 만들지 않는다.
    - 로컬 파일의 값이 기본값을 덮어씁니다(리스트는 통째로 교체, 없는 키는 기본값 유지).
    - SearchPaths.defaults.json 이 존재하지 않거나 유효하지 않으면 ConfigError 로 멈춥니다. 로컬 파일이 깨져도 멈춥니다.

    주의: defaults 를 통째로 복사해 두면 로컬 파일이 모든 키를 갖게 되고, 로컬이 우선이므로 defaults 를
    아무리 고쳐도 그 PC 에는 영원히 닿지 않는다. 그래서 로컬 파일에는 사용자가 실제로 바꾼 것만 남기고,
    나머지는 defaults 를 따른다. (통째로 복사된 파일이 있다면 지우면 기본값으로 돌아온다 — 도구 캐시일 뿐 잃을 것이 없다.)
    """
    config_dir = get_project_root() / DIR_CONFIG_ENV
    json_path = config_dir / FILE_SEARCH_PATHS
    defaults_path = config_dir / FILE_SEARCH_PATHS_DEFAULTS

    defaults = require_config(defaults_path)

    local = read_optional_config(json_path)
    if local is None:
        return _expand_self_references(defaults)  # 오버라이드는 선택이다 — 없으면 defaults 만 쓴다
    return _expand_self_references(_merge_json_dict(defaults, local))


def record_engine_path(key: str, path: str | Path) -> str:
    """
    주어진 엔진 관련 경로를 정규화하여 설정 파일에 기록한 후 반환합니다.
    """
    resolved = normalize_path(str(path))
    update_toolchain_config(key, resolved)
    return resolved


def auto_bootstrap_enabled(force: bool,
                         config_key: str,
                         env_key: str,
                         *,
                         search: dict[str, Any] | None = None) -> bool:
    """
    환경 변수나 설정 파일, 강제 옵션 등을 확인하여 자동 부트스트랩(다운로드 등)이 활성화되어 있는지 여부를 반환합니다.
    """
    if force:
        return True
    search_config = search if search is not None else load_search_paths()
    if bool(search_config[config_key]):   # SearchPaths.defaults 의 필수 키
        return True
    flag = os.environ.get(env_key)
    return flag is not None and flag.strip().lower() in ("1", "true", "on", "yes")


# ------------------------------------------------------------------------------
# 네트워크 다운로드, 고정 SHA-256 검증, Zip/Tar 안전 압축 해제(Zip Slip 방지) 및 캐시 유틸리티.
# ------------------------------------------------------------------------------
#: 소켓 연산 하나의 시한(초). 전체 시간이 아니라 멈춤 시한이라 큰 압축본을 느린 회선으로 받아도 끊지 않는다.
DOWNLOAD_STALL_TIMEOUT_SECONDS = 60


def tools_cache_dir() -> Path:
    """
    외부 도구 다운로드 아카이브를 보관할 캐시 디렉터리(Tools/_cache) 경로를 반환합니다.
    """
    cache_directory = get_project_root() / DIR_TOOLS_CACHE
    cache_directory.mkdir(parents=True, exist_ok=True)
    return cache_directory


def resolve_tools_subdir(subdir_key: str,
                       search: dict[str, Any] | None = None) -> Path:
    """
    SearchPaths.json에서 도구 설치 하위 경로(예: Tools/Ninja)를 읽어 프로젝트 루트 기준 절대 경로로 반환합니다.
    설정 파일에 해당 키가 없으면 KeyError를 발생시킵니다.
    """
    search_config = search if search is not None else load_search_paths()
    subdir = search_config.get(subdir_key)
    if not subdir:
        raise KeyError(f"[Config Error] Missing required key '{subdir_key}' in SearchPaths config")
    return (get_project_root() / str(subdir)).resolve()


def download_url(url: str, dest_path: Path, *, label: str = "Download") -> None:
    """
    지정된 URL에서 파일을 다운로드하여 대상 경로에 저장하고 진행률(%)을 콘솔에 표시합니다.

    서버가 `DOWNLOAD_STALL_TIMEOUT_SECONDS` 동안 답이 없으면 TimeoutError, Content-Length 보다 짧게 끝나면 RuntimeError 다.
    """
    import urllib.request  # 받을 때만 — 모듈 머리에 두면 상수 하나 읽는 스크립트도 http · email 까지 불러온다(45 ms)
    dest_path.parent.mkdir(parents=True, exist_ok=True)
    print(f"[{label}] Downloading {url}")
    last_percent = -1
    received = 0

    # urlretrieve 는 시한을 받지 않는다. https://docs.python.org/3/library/urllib.request.html 의 urlopen(timeout=)
    with urllib.request.urlopen(url, timeout=DOWNLOAD_STALL_TIMEOUT_SECONDS) as response, open(dest_path, "wb") as out_file:
        total = int(response.headers.get("Content-Length") or 0)
        while chunk := response.read(1024 * 1024):
            out_file.write(chunk)
            received += len(chunk)
            percent = received * 100 // total if total else 0
            if total and (percent >= last_percent + 5 or percent == 100):
                last_percent = percent
                print(f"[{label}]   {percent}% ({received // (1024 * 1024)} / {total // (1024 * 1024)} MiB)")
    if received < total:   # read(n) 은 중간에 끊긴 응답을 예외 없이 끝낸다
        raise RuntimeError(f"[{label}] download of {url} ended at {received} of {total} bytes")


def _require_inside(path: Path, dest_root: Path, name: str) -> Path:
    """@p path 를 풀어(있는 링크는 따라가) @p dest_root 아래인지 본다. 밖이면 RuntimeError 로 멈춘다."""
    target = path.resolve()
    if target != dest_root and dest_root not in target.parents:
        raise RuntimeError(f"[Archive] '{name}' escapes the extraction folder {dest_root}: {target}")
    return target


def archive_member_target(name: str, dest_root: Path) -> Path:
    """
    압축 항목 이름을 풀 자리(@p dest_root 아래 절대 경로)로 바꾼다. 절대 경로 · 드라이브 · `..` 마디 · 밖으로 풀리는 이름이면
    RuntimeError 로 멈춘다(Zip Slip). 위험한 항목을 건너뛰고 나머지를 풀면 반쯤 풀린 도구가 남으므로 압축본 전체를 거절한다.
    @p dest_root 는 resolve 된 경로다.
    """
    normalized_name = name.replace("\\", "/")
    if normalized_name.startswith("/") or PureWindowsPath(normalized_name).drive or ".." in PurePosixPath(normalized_name).parts:
        raise RuntimeError(f"[Archive] unsafe member name: {name!r}")
    return _require_inside(dest_root / normalized_name, dest_root, name)


def _member_parts(name: str) -> tuple[str, ...]:
    return tuple(part for part in name.replace("\\", "/").split("/") if part not in ("", "."))


def _require_no_link_on_the_way(parts: tuple[str, ...], set_link: set[tuple[str, ...]], name: str) -> None:
    """@p parts 의 앞 마디(끝 마디 빼고)에 압축본의 심볼릭 링크가 있으면 멈춘다. 링크를 폴더처럼 지나가면 이름만으로는 실제 자리를 알 수 없다."""
    for length in range(1, len(parts)):
        if parts[:length] in set_link:
            raise RuntimeError(f"[Archive] {name!r} passes through the symlink {'/'.join(parts[:length])!r}")


def _require_safe_tar_members(list_member: list[tarfile.TarInfo], dest_root: Path) -> None:
    """
    풀 tar 항목 전부를 풀기 전에 검사한다. 이름은 `archive_member_target` 를 거치고, 심볼릭 링크는 가리키는 곳이 @p dest_root 안,
    하드 링크는 원본 이름이 안전해야 하며, 장치 · FIFO 는 받지 않는다. 이름도 링크 대상도 다른 링크를 폴더처럼 지나면 안 된다
    (`a` → `.` 가 있으면 `b` → `a/..` 는 글자로는 안쪽이어도 실제로는 밖이다). 파일 시스템을 보지 않고 이름만으로 판정한다.
    """
    set_link = {_member_parts(member.name) for member in list_member if member.issym()}
    for member in list_member:
        target = archive_member_target(member.name, dest_root)
        parts = _member_parts(member.name)
        _require_no_link_on_the_way(parts, set_link, member.name)
        if member.issym():
            link_name = member.linkname.replace("\\", "/")
            if link_name.startswith("/") or PureWindowsPath(link_name).drive:
                raise RuntimeError(f"[Archive] symlink {member.name!r} points to an absolute path: {member.linkname!r}")
            _require_no_link_on_the_way(parts[:-1] + _member_parts(link_name), set_link, member.name)
            _require_inside(Path(os.path.normpath(target.parent / link_name)), dest_root, member.name)
        elif member.islnk():
            archive_member_target(member.linkname, dest_root)
            _require_no_link_on_the_way(_member_parts(member.linkname), set_link, member.name)
        elif not (member.isfile() or member.isdir()):
            raise RuntimeError(f"[Archive] unsupported member type (device · FIFO): {member.name!r}")


def extract_archive_safe(archive_path: Path, dest_path: Path, select: Callable[[str], bool] | None = None) -> int:
    """
    zip · tar(.gz · .xz · .bz2)를 @p dest_path 에 푼다. @p select 가 있으면 이름이 참인 항목만 푼다. 푼 항목 수를 돌려준다.
    고른 항목을 모두 먼저 검사해, 하나라도 위험하면(절대 경로 · 드라이브 · `..` · 밖을 가리키거나 다른 링크를 지나는 링크 · 장치)
    아무것도 풀지 않고 RuntimeError 로 멈춘다. 건너뛰고 나머지를 풀면 반쯤 풀린 도구가 남기 때문이다.
    zipfile 은 심볼릭 링크를 만들지 않는다(링크 글을 보통 파일로 쓴다). tar 는 표준 `data` 필터(3.11.4 · 3.12 부터)가 있으면 겹쳐 건다.
    """
    import tarfile  # 풀 때만
    import zipfile
    dest_path.mkdir(parents=True, exist_ok=True)
    dest_root = dest_path.resolve()
    if zipfile.is_zipfile(archive_path):
        with zipfile.ZipFile(archive_path, "r") as zip_handle:
            list_info = [info for info in zip_handle.infolist() if select is None or select(info.filename)]
            for info in list_info:
                archive_member_target(info.filename, dest_root)
            for info in list_info:
                zip_handle.extract(info, dest_root)
        return len(list_info)
    with tarfile.open(archive_path, "r:*") as tar_handle:
        tar_handle.extraction_filter = getattr(tarfile, "data_filter", None)
        list_member = [member for member in tar_handle if select is None or select(member.name)]
        _require_safe_tar_members(list_member, dest_root)
        for member in list_member:   # 압축본 순서대로라 압축 스트림은 처음으로 한 번만 되감는다
            tar_handle.extract(member, dest_root)
    return len(list_member)


@contextlib.contextmanager
def extracted_archive(archive_path: Path, staging: Path, select: Callable[[str], bool] | None = None) -> Iterator[Path]:
    """
    @p archive_path 를 비운 @p staging 에 `extract_archive_safe` 로 풀어 넘기고, 블록이 끝나면(예외 포함) 그 폴더를 지운다.
    설치하는 쪽은 블록 안에서 검사한 뒤 필요한 것만 제자리로 옮긴다 — 제자리에 풀다 끊기면 반쪽 도구가 남아 다음 실행이 설치로 본다.
    """
    shutil.rmtree(staging, ignore_errors=True)
    try:
        extract_archive_safe(archive_path, staging, select)
        yield staging
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def require_sha256(value: Any, label: str) -> str:
    """설정의 고정 해시 값을 소문자 64 자리 16진수로 돌려준다. 비었거나 꼴이 틀리면 RuntimeError(폴백 없음)."""
    digest = str(value or "").strip().lower()
    if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
        raise RuntimeError(f"[{label}] pinned SHA-256 in Config/Environment/SearchPaths is missing or malformed: {value!r}")
    return digest


def ensure_cached_download(url: str,
                         dest_path: Path,
                         sha256: str | None,
                         *,
                         label: str = "Download") -> Path:
    """
    @p url 을 @p dest_path 로 받는다. 받은 파일의 SHA-256 이 설정에 고정한 @p sha256 과 다르면 파일을 지우고 RuntimeError 로 멈춘다.
    캐시에 같은 해시의 파일이 있으면 다시 받지 않는다. 해시는 공식 배포 값이다(SearchPaths.defaults.json 의 `*_sha256`).

    Returns:
        다운로드되었거나 캐시에서 재사용된 파일 경로
    """
    expected = require_sha256(sha256, label)
    if dest_path.is_file() and file_sha256(dest_path) == expected:
        print(f"[{label}] Reusing cached: {dest_path}")
        return dest_path

    download_url(url, dest_path, label=label)
    actual = file_sha256(dest_path)
    if actual != expected:
        dest_path.unlink(missing_ok=True)
        raise RuntimeError(f"[{label}] SHA-256 mismatch for {url}: expected {expected}, got {actual} — download deleted")
    return dest_path


# ------------------------------------------------------------------------------
# 해시를 고정한 PyPI 휠 하나를 고르고 받는다. pip 을 쓰지 않는다: WSL 배포판의 python3 는 pip · ensurepip 이 없을 수 있다.
# 고정 표(SearchPaths.defaults.json 의 `*_wheel_sha256`)는 휠 파일 이름 → PyPI 가 밝힌 SHA-256 이다.
# ------------------------------------------------------------------------------
def _host_wheel_tags() -> list[str]:
    """이 호스트의 휠 파일 이름에 모두 들어 있어야 하는 플랫폼 조각."""
    machine = host_machine()
    arm = machine in ("arm64", "aarch64")
    if is_windows_host():
        # `arm64` 도 64 로 끝난다 — 아키텍처를 먼저 가르지 않으면 ARM64 Windows 가 x64 휠을 받는다
        return ["win_arm64"] if arm else ["win_amd64"] if machine.endswith("64") else ["win32"]
    return ["manylinux", "aarch64" if arm else machine]


def find_pinned_wheel(hash_by_name: dict[str, str], list_part: list[str]) -> str:
    """고정 표에서 @p list_part 가 모두 든 휠 이름 하나. 없거나 둘 이상이면 RuntimeError(다른 판 · 플랫폼으로 대신하지 않는다)."""
    list_name = [name for name in hash_by_name if all(part in name for part in list_part)]
    if len(list_name) != 1:
        raise RuntimeError(f"[PyPI] {list_part} 에 맞는 고정 휠이 {len(list_name)} 개다 — Config/Environment/SearchPaths.defaults.json 의 *_wheel_sha256 표: {list_name}")
    return list_name[0]


def _download_pinned_wheel(file_name: str, sha256: str, *, label: str) -> Path:
    """@p file_name 휠을 Tools/_cache 에 받는다. URL 에는 저장소 경로 해시가 들어 손으로 적을 수 없어 PyPI JSON API 에 묻는다."""
    import urllib.request  # PyPI 를 물을 때만(tool_download.download_url 과 같은 이유)

    project, version = file_name.split("-")[:2]
    url = f"https://pypi.org/pypi/{project.replace('_', '-')}/{version}/json"
    try:
        with urllib.request.urlopen(url, timeout=DOWNLOAD_STALL_TIMEOUT_SECONDS) as response:
            payload = json.loads(response.read().decode("utf-8"))
    except (OSError, ValueError) as error:
        raise RuntimeError(f"[{label}] PyPI 조회 실패 ({url}): {error}") from error
    for entry in payload["urls"]:
        if entry["filename"] == file_name:
            return ensure_cached_download(str(entry["url"]), tools_cache_dir() / file_name, sha256, label=label)
    raise RuntimeError(f"[{label}] PyPI 에 {file_name} 이 없습니다 ({url})")


# ------------------------------------------------------------------------------
# Scripts 가 쓰는 서드파티 파이썬 패키지(지금 numpy 하나)의 자리. `py -3 -m Scripts setup --install` 이 고정 휠을 `Tools/Python/<인터프리터>` 에 풀고,
# `common/__init__.py` 가 그 폴더를 `sys.path` 앞에 올린다(`project_paths.add_package_path`). 그래서 numpy 는 `common` 을 import 한 뒤에 import 한다.
#
# shortcut: 설치를 돌린 인터프리터 판에만 깔린다. CMake 의 Python3_EXECUTABLE 이 `py -3` 과 다른 판이면 그 파이썬으로 `-m Scripts setup --install` 을 한 번 더
# 돌려야 한다. 같은 일이 되풀이되면 configure 가 자기 인터프리터에 깔게 한다. 폴더 이름에 CPU 아키텍처가 없어 한 PC 의 x64 · ARM64 파이썬은 번갈아 다시 깐다.
# ------------------------------------------------------------------------------
def _numpy_wheel_parts() -> list[str]:
    """이 인터프리터가 쓸 numpy 휠 이름의 조각. free-threaded 빌드(ABI `cp3XXt`)의 휠은 고정하지 않았다."""
    if sysconfig.get_config_var("Py_GIL_DISABLED"):
        raise RuntimeError(f"[Numpy] free-threaded 파이썬의 numpy 휠은 고정하지 않았다 ({sys.executable})")
    abi = f"cp{sys.version_info.major}{sys.version_info.minor}"
    return ["numpy-", f"-{abi}-{abi}-", *_host_wheel_tags()]


def install_python_packages() -> Path:
    """고정 휠을 `get_python_package_dir()` 에 푼다. 같은 휠이 이미 풀려 있으면 아무것도 하지 않는다."""
    hash_by_name = load_search_paths()[KEY_NUMPY_WHEEL_SHA256]
    wheel_name = find_pinned_wheel(hash_by_name, _numpy_wheel_parts())
    folder = get_python_package_dir()
    if (folder / wheel_name).is_file():   # 다 푼 뒤에 옮기므로 이 표시가 있으면 온전하다
        return folder
    wheel = _download_pinned_wheel(wheel_name, hash_by_name[wheel_name], label="Numpy")
    with extracted_archive(wheel, folder.with_name(f"_{folder.name}_staging")) as staging:
        (staging / wheel_name).touch()
        if folder.exists():
            shutil.rmtree(folder)
        staging.rename(folder)
    print(f"[Numpy] Installed {folder}")
    return folder


# ------------------------------------------------------------------------------
# clang-format 을 찾고, 고정 버전이 없으면 설치합니다. 포맷을 돌리는 쪽과 설치하는 쪽이 같은 규칙을 쓰도록 한 곳에 둡니다.
#
# 주의: 두 쪽이 규칙을 따로 들면 포맷하는 쪽이 toolchain 의 LLVM 경로나 PATH 를 버전 확인 없이 먼저 쓰게 된다 —
# toolchain 이 시스템 LLVM(21.x)을 가리키는 PC 는 고정 버전(`Tools/LLVM/bin`, 23.1.8)이 설치돼 있어도 다른 판으로 포맷한다.
# 그래서 고정본을 먼저 보는 규칙이 여기 하나뿐이고, `setup` 도 이 모듈을 부른다(`common` 은 `setup` 을 import 하지 않는다).
#
#   resolve_clang_format()   포맷을 돌릴 clang-format — 고정본, 없으면 설치, 그래도 없으면 RuntimeError
#   ensure_clang_format()    설치까지 하는 같은 규칙(부트스트랩이 부른다)
#
# 고정본을 못 구했을 때 "아무 clang-format" 으로 대신하지 않는다 — 판이 다르면 포맷이 달라져 두 PC 의 커밋이 서로를 되돌린다.
# ------------------------------------------------------------------------------
_CLANG_FORMAT_WIN = "clang-format.exe"
_CLANG_FORMAT_POSIX = "clang-format"


def _clang_format_file_name() -> str:
    return _CLANG_FORMAT_WIN if is_windows_host() else _CLANG_FORMAT_POSIX


def _pinned_clang_format_version() -> str:
    """SearchPaths.json 이 고정한 clang-format 버전입니다(필수 키 — 없으면 KeyError)."""
    return str(load_search_paths()[KEY_CLANG_FORMAT_VERSION]).strip()


def _clang_format_version_of(path: Path | str) -> str:
    """`clang-format --version` 이 찍는 버전 문자열을 뽑습니다. 못 뜨면 빈 문자열."""
    completed = run_process([path, "--version"], timeout_seconds=20)
    if not completed.succeeded:
        return ""
    for token in (completed.stdout or "").split():
        if token and token[0].isdigit():
            return token
    return ""


def _find_clang_format_path(llvm_path: str = "") -> str:
    """
    고정 버전으로 설치해 둔 clang-format 을 찾습니다 (주어진 LLVM 경로, 그다음 Tools/LLVM/bin).

    PATH 의 clang-format 은 마지막 수단이다. 그 버전은 PC 마다 다르고, clang-format 은 버전이
    다르면 결과가 달라진다 — 실제로 18 과 20 은 이 저장소 400 파일 중 2 개를 다르게 포맷한다
    (동아시아 문자 폭 계산이 달라져 한글 주석 정렬이 갈린다). 포매터만은 "설치된 것" 이 아니라
    "정해진 것" 을 써야 두 PC 의 커밋이 서로를 되돌리지 않는다.
    """
    name = _clang_format_file_name()
    want = _pinned_clang_format_version()

    list_candidate: list[Path] = []
    if llvm_path:
        list_candidate.append(Path(llvm_path) / "bin" / name)
    list_candidate.append(resolve_tools_subdir(KEY_LLVM_TOOLS_SUBDIR, load_search_paths()) / "bin" / name)

    for candidate in list_candidate:
        if candidate.is_file() and _clang_format_version_of(candidate) == want:
            return normalize_path(candidate)
    return ""


def _download_clang_format_wheel(version: str) -> Path:
    """
    이 플랫폼용 고정 clang-format 휠을 받습니다.

    LLVM 공식 릴리스는 전체 배포판만 올린다 — clang-format 하나를 얻자고 335 MB(리눅스 18) 나
    2 GB(20.1.8 의 `LLVM-*-Linux-X64.tar.xz`) 를 받아야 했고, 게다가 그 바이너리는 빌드된 배포판의
    `libtinfo.so.5` 를 요구해 요즘 리눅스에서는 실행조차 안 됐다. PyPI 의 `clang-format` 패키지는
    바이너리 하나만 담은 휠(약 1.4~1.7 MB)을 플랫폼별로 내고 버전이 LLVM 릴리스를 그대로 따른다.

    URL 에는 저장소 경로 해시가 들어 있어 손으로 적어 둘 수 없으므로 URL 은 여기서 받아 오고, 받은 휠은 설정의
    `clang_format_wheel_sha256`(PyPI 가 밝힌 값)과 대조한다. 판을 올리면 그 해시도 함께 바꾼다.
    """
    hash_by_name = load_search_paths()[KEY_CLANG_FORMAT_WHEEL_SHA256]
    wheel_name = find_pinned_wheel(hash_by_name, [f"clang_format-{version}-", *_host_wheel_tags()])   # 해시는 휠 이름마다 있다(x86_64 · aarch64 휠이 다르다)
    return _download_pinned_wheel(wheel_name, hash_by_name[wheel_name], label="ClangFormat")


def _install_clang_format_from_wheel(wheel: Path, dest_bin: Path) -> bool:
    """휠(zip)에서 clang-format 실행 파일만 dest_bin 으로 꺼냅니다."""
    import zipfile  # 휠을 풀 때만
    want_name = _clang_format_file_name()
    dest_bin.mkdir(parents=True, exist_ok=True)
    try:
        with zipfile.ZipFile(wheel) as archive:
            for member in archive.namelist():
                if member.endswith("/"):
                    continue
                if Path(member).name != want_name:
                    continue
                out_path = dest_bin / want_name
                with archive.open(member) as source, open(out_path, "wb") as out_file:
                    shutil.copyfileobj(source, out_file)
                if not is_windows_host():
                    out_path.chmod(out_path.stat().st_mode | 0o111)
                print(f"[ClangFormat] Installed {out_path}", file=sys.stderr)
                return True
    except (OSError, zipfile.BadZipFile) as error:
        sys.stderr.write(f"[ClangFormat] clang-format 휠을 열 수 없습니다: {error}\n")
    return False


def ensure_clang_format(llvm_path: str = "", *, allow_download: bool = True) -> str:
    """
    `clang_format_version` 이 고정한 clang-format 을 확보합니다 (없으면 PyPI 휠로 설치).

    Returns:
        clang-format 실행 파일의 절대 경로. 고정본을 찾지도 설치하지도 못하면 RuntimeError.
    """
    if found := _find_clang_format_path(llvm_path):
        return found

    version = _pinned_clang_format_version()
    if not version:
        raise RuntimeError(f"[ClangFormat] SearchPaths 의 {KEY_CLANG_FORMAT_VERSION} 이 비어 있습니다")

    if allow_download:
        dest_bin = resolve_tools_subdir(KEY_LLVM_TOOLS_SUBDIR, load_search_paths()) / "bin"
        if _install_clang_format_from_wheel(_download_clang_format_wheel(version), dest_bin):
            if found := _find_clang_format_path(llvm_path):
                return found
            sys.stderr.write(f"[ClangFormat] 설치한 clang-format 이 {version} 이 아닙니다.\n")

    raise RuntimeError(f"[ClangFormat] 고정 버전 clang-format {version} 을 찾지도 설치하지도 못했습니다 "
                       f"(위 줄이 이유다) — 'py -3 -m Scripts setup' 으로 설치하십시오")


def resolve_clang_format(llvm_path: str = "", *, allow_download: bool = True) -> str:
    """
    포맷을 돌릴 clang-format 실행 파일 경로입니다. `ensure_clang_format` 과 같은 규칙이고, LLVM 경로를 주지 않으면
    ToolchainConfig.json 의 것을 씁니다.

    `.clang-format` 은 규칙만 고정하지 도구 버전은 고정하지 못합니다. 한쪽에서 커밋한 줄을 다른 쪽 pre-commit 훅이
    거부하고, 고쳐서 올리면 원래 PC 가 다시 되돌리는 왕복이 생깁니다(판마다 이어붙인 줄의 정렬 칸 수가 다릅니다).
    """
    if not llvm_path:
        cache = load_toolchain_config()
        # 캐시가 없으면 LLVM 경로를 모른다 — 빈 경로는 고정본 탐색 · 설치로 넘어간다(ensure_clang_format).
        llvm_path = "" if cache is None else str(cache.get(KEY_LLVM_PATH, "") or "")
    return ensure_clang_format(llvm_path, allow_download=allow_download)
