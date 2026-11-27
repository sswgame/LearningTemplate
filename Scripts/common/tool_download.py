"""
Scripts/common/tool_download.py

네트워크 다운로드, 고정 SHA-256 검증, Zip/Tar 안전 압축 해제(Zip Slip 방지) 및 캐시 유틸리티.
"""

from __future__ import annotations

import hashlib
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import TYPE_CHECKING, Any, Callable

if TYPE_CHECKING:
    import tarfile

from .toolchain_config import load_search_paths
from .project_constants import DIR_TOOLS_CACHE
from .paths import get_project_root

#: 해시를 계산할 때 한 번에 읽는 크기입니다. 수백 MB 압축 파일도 메모리에 통째로 올리지 않습니다.
_HASH_CHUNK_BYTES = 1 << 20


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
    search_paths.json에서 도구 설치 하위 경로(예: Tools/Ninja)를 읽어 프로젝트 루트 기준 절대 경로로 반환합니다.
    설정 파일에 해당 키가 없으면 KeyError를 발생시킵니다.
    """
    search_config = search if search is not None else load_search_paths()
    subdir = search_config.get(subdir_key)
    if not subdir:
        raise KeyError(f"[Config Error] Missing required key '{subdir_key}' in search_paths config")
    return (get_project_root() / str(subdir)).resolve()


def file_sha256(path: Path) -> str:
    """
    파일의 무결성 검증을 위해 SHA-256 해시값을 계산하여 소문자 16진수 문자열로 반환합니다.
    `hashlib.file_digest` 는 3.11 에 생겨 최소 버전(`MINIMUM_PYTHON_VERSION`)에서 쓸 수 없으므로, 청크로 읽어 갱신합니다.

    Args:
        path: 해시를 계산할 파일 경로

    Returns:
        64자리 16진수 SHA-256 해시 문자열
    """
    digest = hashlib.new("sha256")
    with path.open("rb") as handle:
        while chunk := handle.read(_HASH_CHUNK_BYTES):
            digest.update(chunk)
    return digest.hexdigest()


def download_url(url: str, dest_path: Path, *, label: str = "Download") -> None:
    """
    지정된 URL에서 파일을 다운로드하여 대상 경로에 저장하고 진행률(%)을 콘솔에 표시합니다.
    """
    import urllib.request  # 받을 때만 — 모듈 머리에 두면 상수 하나 읽는 스크립트도 http · email 까지 불러온다(45 ms)
    dest_path.parent.mkdir(parents=True, exist_ok=True)
    print(f"[{label}] Downloading {url}")
    last_percent = -1

    def _hook(block_number: int, block_size: int, total_size: int) -> None:
        nonlocal last_percent
        if total_size <= 0:
            return
        downloaded_bytes = block_number * block_size
        percent = min(100, int(downloaded_bytes * 100 / total_size))
        if percent >= last_percent + 5 or percent == 100:
            last_percent = percent
            print(
                f"[{label}]   {percent}% "
                f"({downloaded_bytes // (1024 * 1024)} / {total_size // (1024 * 1024)} MiB)"
            )

    urllib.request.urlretrieve(url, dest_path, reporthook=_hook)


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


def _require_safe_tar_member(member: tarfile.TarInfo, dest_root: Path) -> None:
    """tar 항목 하나를 검사한다. 심볼릭 링크는 가리키는 곳까지, 하드 링크는 원본 이름까지 @p dest_root 안이어야 하고, 장치 · FIFO 는 받지 않는다."""
    target = archive_member_target(member.name, dest_root)
    if member.issym():
        link_name = member.linkname.replace("\\", "/")
        if link_name.startswith("/") or PureWindowsPath(link_name).drive:
            raise RuntimeError(f"[Archive] symlink {member.name!r} points to an absolute path: {member.linkname!r}")
        _require_inside(target.parent / link_name, dest_root, member.name)
    elif member.islnk():
        archive_member_target(member.linkname, dest_root)
    elif not (member.isfile() or member.isdir()):
        raise RuntimeError(f"[Archive] unsupported member type (device · FIFO): {member.name!r}")


def extract_zip_safe(archive_path: Path, dest_path: Path) -> None:
    """Zip 을 @p dest_path 에 푼다. 항목 하나라도 밖으로 풀리면 아무것도 풀지 않고 멈춘다(`archive_member_target`)."""
    import zipfile  # 풀 때만
    dest_path.mkdir(parents=True, exist_ok=True)
    dest_root = dest_path.resolve()
    with zipfile.ZipFile(archive_path, "r") as zip_handle:
        for info in zip_handle.infolist():
            archive_member_target(info.filename, dest_root)
        zip_handle.extractall(dest_root)   # zipfile 은 심볼릭 링크를 만들지 않는다(링크 글을 보통 파일로 쓴다)


def extract_tar_safe(archive_path: Path, dest_path: Path, select: Callable[[tarfile.TarInfo], bool] | None = None) -> int:
    """
    tar(.gz · .xz · .bz2)를 @p dest_path 에 푼다. @p select 가 있으면 참인 항목만 푼다. 위험한 항목(`_require_safe_tar_member`)을 만나면 멈춘다.
    항목마다 바로 앞에서 검사하고 푼다. 앞서 푼 링크를 따라가야 밖으로 나가는 이름(`a` → `..` 뒤의 `a/x`)도 resolve 가 잡는다.
    Python 3.12 부터는 표준 `data` 필터도 겹쳐 건다(최소 판 3.10 에는 없을 수 있다). 푼 항목 수를 돌려준다.
    """
    import tarfile  # 풀 때만
    dest_path.mkdir(parents=True, exist_ok=True)
    dest_root = dest_path.resolve()
    count = 0
    with tarfile.open(archive_path, "r:*") as tar_handle:
        tar_handle.extraction_filter = getattr(tarfile, "data_filter", None)
        for member in tar_handle:
            if select is not None and not select(member):
                continue
            _require_safe_tar_member(member, dest_root)
            tar_handle.extract(member, dest_root)
            count += 1
    return count


def require_sha256(value: Any, label: str) -> str:
    """설정의 고정 해시 값을 소문자 64 자리 16진수로 돌려준다. 비었거나 꼴이 틀리면 RuntimeError(폴백 없음)."""
    digest = str(value or "").strip().lower()
    if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
        raise RuntimeError(f"[{label}] pinned SHA-256 in Config/Environment/search_paths is missing or malformed: {value!r}")
    return digest


def ensure_cached_download(url: str,
                         dest_path: Path,
                         sha256: str | None,
                         *,
                         label: str = "Download") -> Path:
    """
    @p url 을 @p dest_path 로 받는다. 받은 파일의 SHA-256 이 설정에 고정한 @p sha256 과 다르면 파일을 지우고 RuntimeError 로 멈춘다.
    캐시에 같은 해시의 파일이 있으면 다시 받지 않는다. 해시는 공식 배포 값이다(search_paths.defaults.json 의 `*_sha256`).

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
