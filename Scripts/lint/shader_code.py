"""셰이더 글을 보는 규칙이 함께 쓰는 것 — 대상 확장자와 주석 · 전처리 줄 모양."""

from __future__ import annotations

import re

from common.project_constants import SHADER_SOURCE_EXTENSIONS

EXTENSIONS = tuple(sorted(SHADER_SOURCE_EXTENSIONS))   # `str.endswith` 는 튜플을 받는다
COMMENT_PATTERN = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
PREPROCESSOR_PATTERN = re.compile(r"^[ \t]*#[^\n]*(?:\\\n[^\n]*)*", re.M)
