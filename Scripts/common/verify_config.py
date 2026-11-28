"""
Scripts/common/verify_config.py

`Config/Dev/Verify.json`(검증 · 테스트 도구의 정책 값) 읽기 한 곳 — preflight · 테스트 기록 · 바뀐 테스트 고르기 · 린트 · 세션 스크립트가 함께 쓴다.
값이 없거나 꼴이 다르면 멈춘다(폴백 없음, `config_file.ConfigError`).
"""

from __future__ import annotations

import re
from pathlib import Path

from .config_file import ConfigError, require_config, require_value
from .host_platform import read_available_commit_bytes
from .paths import get_project_root

VERIFY_CONFIG_PATH = Path("Config") / "Dev" / "Verify.json"
MEGABYTE = 1 << 20
#: 병렬 실행에서 메모리가 바닥나 진 자식의 출력(ASan 할당기 · LLVM 의 bad_alloc 처리기 · C++ 런타임).
OUT_OF_MEMORY_PATTERN = re.compile(r"AddressSanitizer: out of memory|LLVM ERROR: out of memory|Allocation failed|std::bad_alloc")


def count_memory_jobs(kind: str, cpu_limit: int, project_root: Path | None = None) -> int:
    """
    동시 수: @p cpu_limit 를 넘지 않고, 남은 커밋 메모리에서 `_memoryReserveMegabytes` 를 뺀 몫에 @p kind 작업 하나의 추정치(`_jobMegabytes`)가 들어가는 만큼(적어도 1).
    코어 수만 보면 tidy · ASan ctest · 다른 작업자의 syntax 가 겹칠 때 커밋 한도가 바닥난다(2026-11-29). 언리얼 UBT 도 코어 수와 메모리(MemoryPerActionBytes) 가운데 작은 쪽으로 동시 수를 정한다.
    shortcut: 시작 때 한 번 잰다. 뒤에 뜬 다른 일의 몫은 모른다. 겹침이 늘면 남은 양을 다시 재며 띄우는 대기열로 바꾼다.
    """
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    data = require_config(path)
    per_job = require_value(require_value(data, "_jobMegabytes", dict, path), kind, (int, float), path)
    reserve = require_value(data, "_memoryReserveMegabytes", (int, float), path)
    return max(1, min(cpu_limit, int((read_available_commit_bytes() / MEGABYTE - reserve) // per_job)))


def read_verify_number(key: str, project_root: Path | None = None) -> float:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    return float(require_value(require_config(path), key, (int, float), path))


def read_verify_list(key: str, project_root: Path | None = None) -> list[str]:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    value = require_value(require_config(path), key, list, path)
    if not all(isinstance(item, str) for item in value):
        raise ConfigError(path, f"`{key}` 가 글 목록이 아니다")
    return value
