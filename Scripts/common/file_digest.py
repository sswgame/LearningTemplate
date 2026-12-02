"""
Scripts/common/file_digest.py

파일 내용 SHA-256 한 곳 — 내려받은 도구 검증(`tool_download`) · 결과 캐시 키(`result_cache` · `tidy`) · 결정성 비교(`scenario_determinism`)가 함께 쓴다.
"""

from __future__ import annotations

import hashlib
from pathlib import Path


def file_sha256(path: Path) -> str:
    """파일 내용의 SHA-256 을 소문자 16진수 64 자로 돌려준다(큰 파일도 조각으로 읽는다)."""
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()
