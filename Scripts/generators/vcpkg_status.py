"""
vcpkg 설치 기록(`<installed>/vcpkg/status`)을 읽는 한 곳 — 쿠커 도구 판(`cook_code_digest`)과 서드파티 고지(`third_party_notices`)가 같은 단락 규칙으로 읽는다(`read_installed_status`).

기록은 데비안 dpkg status 꼴이다. 빈 줄로 나뉜 단락 하나가 포트의 핵심이나 기능 하나(`Feature:` 칸)이고, 한 파일에 트리플릿 여럿(`Architecture:`)과
지운 판(`Status: … not-installed`)이 함께 남는다. 트리플릿과 설치 상태로 거르지 않으면 다른 트리플릿 · 지운 판의 줄을 읽는다.
"""

from __future__ import annotations

from pathlib import Path


def read_installed_status(status_path: Path, triplet: str) -> list[dict[str, str]]:
    """@p triplet 에 깔린 단락(핵심 · 기능)마다 칸 이름 → 값. 다른 트리플릿 · 지운 판(`not-installed`)의 단락은 뺀다. 이어지는 줄(앞이 공백)은 읽지 않는다."""
    list_paragraph: list[dict[str, str]] = []
    for paragraph in status_path.read_text(encoding="utf-8").replace("\r\n", "\n").split("\n\n"):
        map_field: dict[str, str] = {}
        for line in paragraph.split("\n"):
            if ": " in line and line[0] != " ":
                key, value = line.split(": ", 1)
                map_field[key] = value
        # 깔린 상태는 `install ok installed` 다. `purge ok not-installed` 는 `-installed` 로 끝나 공백 붙은 끝말과 갈린다.
        if map_field.get("Architecture") == triplet and map_field.get("Status", "").endswith(" installed"):
            list_paragraph.append(map_field)
    return list_paragraph
