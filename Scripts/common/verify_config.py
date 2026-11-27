"""
Scripts/common/verify_config.py

`Config/Dev/Verify.json`(검증 · 테스트 도구의 정책 값) 읽기 한 곳 — preflight · 테스트 기록 · 바뀐 테스트 고르기 · 린트 · 세션 스크립트가 함께 쓴다.
값이 없거나 꼴이 다르면 멈춘다(폴백 없음, `config_file.ConfigError`).
"""

from __future__ import annotations

from pathlib import Path

from .config_file import ConfigError, require_config, require_value
from .paths import get_project_root

VERIFY_CONFIG_PATH = Path("Config") / "Dev" / "Verify.json"


def read_verify_number(key: str, project_root: Path | None = None) -> float:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    return float(require_value(require_config(path), key, (int, float), path))


def read_verify_list(key: str, project_root: Path | None = None) -> list[str]:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    value = require_value(require_config(path), key, list, path)
    if not all(isinstance(item, str) for item in value):
        raise ConfigError(path, f"`{key}` 가 글 목록이 아니다")
    return value
