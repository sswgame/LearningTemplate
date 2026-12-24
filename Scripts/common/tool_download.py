"""
Scripts/common/tool_download.py

네트워크 다운로드, 고정 SHA-256 검증, Zip/Tar 안전 압축 해제(Zip Slip 방지) 및 캐시 유틸리티.
"""

from __future__ import annotations

import os
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import TYPE_CHECKING, Any, Callable

if TYPE_CHECKING:
    import tarfile

from .file_digest import file_sha256
from .toolchain_config import load_search_paths
from .project_constants import DIR_TOOLS_CACHE
from .project_paths import get_project_root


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


def _require_no_link_on_the_way(parts: tuple[str, ...], link_set: set[tuple[str, ...]], name: str) -> None:
    """@p parts 의 앞 마디(끝 마디 빼고)에 압축본의 심볼릭 링크가 있으면 멈춘다. 링크를 폴더처럼 지나가면 이름만으로는 실제 자리를 알 수 없다."""
    for length in range(1, len(parts)):
        if parts[:length] in link_set:
            raise RuntimeError(f"[Archive] {name!r} passes through the symlink {'/'.join(parts[:length])!r}")


def _require_safe_tar_members(list_member: list[tarfile.TarInfo], dest_root: Path) -> None:
    """
    풀 tar 항목 전부를 풀기 전에 검사한다. 이름은 `archive_member_target` 를 거치고, 심볼릭 링크는 가리키는 곳이 @p dest_root 안,
    하드 링크는 원본 이름이 안전해야 하며, 장치 · FIFO 는 받지 않는다. 이름도 링크 대상도 다른 링크를 폴더처럼 지나면 안 된다
    (`a` → `.` 가 있으면 `b` → `a/..` 는 글자로는 안쪽이어도 실제로는 밖이다). 파일 시스템을 보지 않고 이름만으로 판정한다.
    """
    link_set = {_member_parts(member.name) for member in list_member if member.issym()}
    for member in list_member:
        target = archive_member_target(member.name, dest_root)
        parts = _member_parts(member.name)
        _require_no_link_on_the_way(parts, link_set, member.name)
        if member.issym():
            link_name = member.linkname.replace("\\", "/")
            if link_name.startswith("/") or PureWindowsPath(link_name).drive:
                raise RuntimeError(f"[Archive] symlink {member.name!r} points to an absolute path: {member.linkname!r}")
            _require_no_link_on_the_way(parts[:-1] + _member_parts(link_name), link_set, member.name)
            _require_inside(Path(os.path.normpath(target.parent / link_name)), dest_root, member.name)
        elif member.islnk():
            archive_member_target(member.linkname, dest_root)
            _require_no_link_on_the_way(_member_parts(member.linkname), link_set, member.name)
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
