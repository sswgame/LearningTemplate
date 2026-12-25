"""
Scripts/common/console_prompt.py

터미널에서 예 · 아니오를 묻는다. 답할 사람이 있는지(`sys.stdin.isatty()`)는 부르는 쪽이 먼저 본다.
"""

from __future__ import annotations


def ask(question: str) -> bool:
    """`y` · `yes` 만 참이다. 입력이 닫혔으면 거짓."""
    try:
        return input(f"{question} [y/N] ").strip().lower() in ("y", "yes")
    except EOFError:
        return False
