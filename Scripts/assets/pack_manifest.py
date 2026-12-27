"""
Scripts/assets/pack_manifest.py

팩 매니페스트(`<도메인>.pack.xml`)의 `<Data>` 줄 읽기와 차례: owner 없는 줄이 먼저, 그다음 owner · kind 순. 명령 `sort-pack-manifest` 와 린트 `assets` 의 `packManifest` 갈래가 함께 쓴다.
"""

from __future__ import annotations

import re

MANIFEST_SUFFIX = ".pack.xml"   # C++ `ContentPackManifest::kFileSuffix`
DATA_LINE = re.compile(r"^[ \t]*<Data\b[^\n]*$", re.M)
ATTRIBUTE = re.compile(r'\b(\w+)="([^"]*)"')


def read_data_rows(text: str) -> list[dict[str, str]]:
    """매니페스트 글의 `<Data>` 줄마다 속성 표."""
    return [dict(ATTRIBUTE.findall(line)) for line in DATA_LINE.findall(text)]


def sort_data_lines(text: str) -> str:
    """`<Data>` 줄만 owner · kind 순으로 다시 놓은 글. 다른 줄(주석 · `<Depends>`)의 자리는 그대로다."""
    def make_key(line: str) -> tuple[str, str, str]:
        row = dict(ATTRIBUTE.findall(line))
        return row.get("owner", ""), row.get("kind", ""), line

    list_sorted = iter(sorted(DATA_LINE.findall(text), key=make_key))
    return DATA_LINE.sub(lambda _: next(list_sorted), text)
