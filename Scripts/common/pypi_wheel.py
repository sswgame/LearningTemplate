"""
Scripts/common/pypi_wheel.py

해시를 고정한 PyPI 휠 하나를 고르고 받는다. pip 을 쓰지 않는다: WSL 배포판의 python3 는 pip · ensurepip 이 없을 수 있다.
고정 표(SearchPaths.defaults.json 의 `*_wheel_sha256`)는 휠 파일 이름 → PyPI 가 밝힌 SHA-256 이다.
"""

from __future__ import annotations

import json
from pathlib import Path

from .host_platform import host_machine, is_windows_host
from .tool_download import DOWNLOAD_STALL_TIMEOUT_SECONDS, ensure_cached_download, tools_cache_dir


def host_wheel_tags() -> list[str]:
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


def download_pinned_wheel(file_name: str, sha256: str, *, label: str) -> Path:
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
