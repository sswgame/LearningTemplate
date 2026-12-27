"""
Scripts/lint/banned_names.py

이름 이력 표(`Scripts/lint/tables/NamingWordsBannedNames.json` 의 `_bannedNames`)의 줄 꼴 — 막는 규칙(`naming-words`)과 줄을 더하는 개명 도구(`rename-symbol`)가 함께 쓴다.
"""

from __future__ import annotations

import re

#: 이름 이력 표 맨 끝에 고정하는 표지 줄. 갈래 둘이 끝 줄을 따로 더하면 병합이 쉼표 없이 이어 붙여 표가 깨졌다(2026-11-28). 새 줄은 늘 이 위에 들어간다.
BANNED_NAMES_END_KEY = "~"
BANNED_NAMES_ADVICE = re.compile(r"^([A-Za-z_]\w*) — ")   # 이름 이력 줄의 안내 `새 이름 — 까닭`
BANNED_NAMES_END_TEXT = "끝 표지 — 이 줄은 늘 맨 끝에 둔다. 새 줄은 이 위에 쉼표와 함께 더한다(갈래 둘이 끝 줄을 따로 더하면 병합이 쉼표 없이 이어 붙여 표가 깨졌다, 2026-11-28)"


def get_banned_new_name(advice: str) -> str | None:
    """이름 이력 줄의 안내(`새 이름 — 까닭`)가 가리키는 새 이름. 식별자로 시작하지 않는 안내(`지움 — …`)는 None."""
    match = BANNED_NAMES_ADVICE.match(advice)
    return match.group(1) if match is not None else None
