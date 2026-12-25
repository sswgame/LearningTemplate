"""
Scripts/lint/rules/cpp_style/finding.py

cpp-style 의 inspect 가 내는 자리의 꼴과 예외 안내 — 규칙 모듈과 판정 모듈(`member_shapes` · `type_shapes` · `statement_shapes`)이 함께 쓴다.
"""

from __future__ import annotations

from lint.rule_tables import get_table_path


RULE_ID = "cpp-style"
HINT = get_table_path(RULE_ID) + " 의 {} 에 까닭과 함께"   # 예외를 어디에 적는가
Finding = tuple[int, str, str, str]   # 줄 · 글 · 예외 칸 · 예외 열쇠(칸이 빈 것은 예외가 없는 판정)
