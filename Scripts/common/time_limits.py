"""
Scripts/common/time_limits.py

`Config/Dev/TimeLimits.json`(자동화 · 검증 시한의 정본) 읽기 — C++ 상수 헤더 생성기(`generators/time_limits_header.py`)와 세션 · 검증 스크립트가 함께 쓴다.
칸이 없거나 음수가 아닌 수가 아니면 멈춘다(폴백 없음, `config_file.ConfigError`).
"""

from __future__ import annotations

import functools
from pathlib import Path

from .config_file import ConfigError, require_table, require_value
from .project_paths import get_project_root

TIME_LIMITS_PATH = Path("Config") / "Dev" / "TimeLimits.json"
SECTIONS = ("_scenario", "_devTools", "_scripts")


def read_time_limit_sections(project_root: Path | None = None) -> dict[str, dict[str, int | float]]:
    """칸 셋의 사본. 파일은 프로세스마다 한 번 읽는다(세션 스크립트가 칸마다 부른다)."""
    return {section: dict(rows) for section, rows in _read_sections((project_root or get_project_root()) / TIME_LIMITS_PATH).items()}


@functools.lru_cache(maxsize=None)
def _read_sections(path: Path) -> dict[str, dict[str, int | float]]:
    data = require_table(path)
    sections: dict[str, dict[str, int | float]] = {}
    for section in SECTIONS:
        rows = require_value(data, section, dict, path)
        if not rows:
            raise ConfigError(path, f"`{section}` 가 비었다")
        for key, value in rows.items():
            if isinstance(value, bool) or not isinstance(value, (int, float)) or value < 0:
                raise ConfigError(path, f"`{section}.{key}` 가 0 이상의 수가 아니다")
        sections[section] = rows
    return sections


def _read_time_limit(section: str, key: str, project_root: Path | None = None) -> float:
    value = read_time_limit_sections(project_root)[section].get(key)
    if value is None:
        raise ConfigError((project_root or get_project_root()) / TIME_LIMITS_PATH, f"`{section}.{key}` 가 없다")
    return float(value)


def read_script_time_limit(key: str) -> float:
    """`_scripts` 칸 하나(초)."""
    return _read_time_limit("_scripts", key)


def get_chain_kill_seconds(stage_count: int, project_root: Path | None = None) -> float:
    """단계가 @p stage_count 개인 시나리오 체인의 프로세스 시한(초). 이 식은 여기 한 곳이다(C++ 은 칸 값 `kChainStageSeconds` · `kProcessKillSeconds` 만 쓴다)."""
    scenario = read_time_limit_sections(project_root)["_scenario"]
    return float(stage_count * scenario["_chainStageSeconds"] + scenario["_processKillSeconds"])
