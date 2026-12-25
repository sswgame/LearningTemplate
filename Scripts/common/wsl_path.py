"""
Scripts/common/wsl_path.py

Windows 경로를 WSL 경로로 바꾼다 — 서버 배포 묶음의 설정 검사(`packaging/server_image.py`)와 Linux 검증(`verify/platform/linux_verify.py`)이 함께 쓴다.
`/mnt/<드라이브>` 를 직접 짓지 않고 배포판의 `wslpath -a` 에 묻는다. 마운트 자리를 바꾼 배포판(`/etc/wsl.conf` 의 `root`)과 UNC 경로도 맞게 바뀐다.
"""

from __future__ import annotations

from pathlib import Path
from typing import Mapping

from .script_command import CommandError
from .run_process import run_process


def to_wsl_path(windows_path: Path, distro: str | None = None, env: Mapping[str, str] | None = None) -> str:
    """@p distro 가 없으면 기본 배포판에 묻는다. 못 바꾸면 멈춘다(고정 경로로 대신하지 않는다)."""
    command = ["wsl.exe", *(["-d", distro] if distro else []), "--", "wslpath", "-a", windows_path.resolve().as_posix()]
    result = run_process(command, environment=env)
    if not result.launched:
        raise CommandError(f"wslpath 를 띄우지 못했다({windows_path}): {result.stderr}")
    converted = result.stdout.strip()
    if result.return_code != 0 or not converted.startswith("/"):
        raise CommandError(f"wslpath 가 {windows_path} 를 바꾸지 못했다 ({result.stderr.strip()})")
    return converted
