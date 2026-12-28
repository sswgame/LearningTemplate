# -*- coding: utf-8 -*-
"""
내보낸 glTF 를 엔진 메시로 임포트하는 명령 — `App --import-models`. **bpy 를 쓰지 않는다.**

App 은 작업 폴더에서 위로 올라가며 `Content/` 를 찾으므로 `build/<프리셋>/Bin` 에서 띄운다(저장소 스크립트와 같은 규칙).
임포트는 원본 폴더(`Content/<도메인>/raw/…/models/`)의 `import.stamp` 와 원본 해시를 대조해 바뀐 원본만 다시 쓴다 — 방금 내보낸 파일이 그 하나다.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

#: App 이 있을 수 있는 빌드 폴더(찾는 차례, Dev 빌드만: 임포트는 에디터 모듈의 일이다).
APP_BUILD_BIN_DIRS: tuple[str, ...] = (
    "build/Ninja-Debug/Bin",
    "build/Ninja-Release/Bin",
)

APP_EXECUTABLE_NAMES: tuple[str, ...] = ("App.exe", "App")


def find_app_executable(repository_root: str, explicit_path: str = "") -> str:
    """App 실행 파일 경로입니다. 명시한 경로가 있으면 그것만 봅니다. 못 찾으면 빈 문자열입니다."""
    if explicit_path:
        return explicit_path if Path(explicit_path).is_file() else ""
    for bin_dir in APP_BUILD_BIN_DIRS:
        for name in APP_EXECUTABLE_NAMES:
            candidate = os.path.normpath(Path(repository_root, bin_dir, name))
            if Path(candidate).is_file():
                return candidate
    return ""


def _make_import_command(app_path: str) -> tuple[list[str], str]:
    """(명령 인자 목록, 작업 폴더) — 작업 폴더는 App 이 있는 `Bin` 이다."""
    return [app_path, "--import-models"], str(Path(app_path).parent)


def start_import(app_path: str) -> subprocess.Popen:
    """임포트를 띄웁니다. 끝은 부른 쪽이 `communicate()` 로 기다립니다."""
    arguments, working_folder = _make_import_command(app_path)
    return subprocess.Popen(arguments, cwd=working_folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            encoding="utf-8", errors="replace")


def summarize_import_output(output: str) -> tuple[bool, list[str]]:
    """App 출력에서 (오류가 없었나, 알릴 줄들) 을 고릅니다 — `[Error]` 줄과 임포트 요약 줄(`Model import: …`)."""
    lines = [line.strip() for line in output.splitlines() if "[Error]" in line or "Model import" in line or "Model check" in line]
    clean = not any("[Error]" in line for line in lines)
    return clean, lines
