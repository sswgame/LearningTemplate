"""
Scripts/lint/include_edges.py

Source 의 include 그래프 — 헤더 포함 상한(`header-include-limits`)과 전방 선언 판정(`cpp-style`)이 함께 쓴다. `#include "..."` 만 보고 조건부 포함은 모두 포함한 것으로 센다.
"""

from __future__ import annotations

from pathlib import Path

from common.compile_database import QUOTED_INCLUDE
from common.project_constants import CPP_TEXT_SUFFIXES
from common.project_paths import SOURCE_ROOT, THIRD_PARTY_FOLDER
from lint.index_cache import Facts, open_facts
from lint.lint_scope import list_repo_files


def _find_includes(text: str) -> list[str]:
    """`#include "..."` 의 글(경로를 풀기 전)."""
    return QUOTED_INCLUDE.findall(text)


def _resolve_edges(map_include: dict[str, list[str]]) -> dict[str, list[str]]:
    """Source 기준 상대 경로 → include 글 목록을 저장소 파일 목록으로 푼다(Source 기준 경로, 없으면 같은 폴더 기준 — 저장소 밖 헤더는 뺀다)."""
    edges: dict[str, list[str]] = {}
    for relative, list_include in map_include.items():
        targets = []
        folder = relative.rpartition("/")[0]   # Path 를 include 마다 만들면 커밋 훅마다 수만 개라 글로 잇는다(`Path(relative).parent / include` 와 같은 답)
        for include in list_include:
            sibling = f"{folder}/{include}" if folder else include
            if include in map_include:
                targets.append(include)
            elif sibling in map_include:
                targets.append(sibling)
        edges[relative] = targets
    return edges


def compute_closure(edges: dict[str, list[str]], start: str) -> set[str]:
    """@p start 가 전이적으로 포함하는 파일 집합(자신은 뺀다). 묻는 헤더만 걷는다 — 저장소의 모든 파일을 걷던 닫힘이 커밋 훅의 이 규칙 시간 대부분이었다."""
    result: set[str] = set()
    list_pending = [start]
    while list_pending:
        for target in edges.get(list_pending.pop(), ()):
            if target not in result:
                result.add(target)
                list_pending.append(target)
    result.discard(start)
    return result


def _list_sources(project_root: Path) -> list[str]:
    return [path for path in list_repo_files(project_root) if path.startswith(SOURCE_ROOT) and path.endswith(CPP_TEXT_SUFFIXES) and THIRD_PARTY_FOLDER not in path.split("/")]


def open_include_facts(project_root: Path) -> Facts:
    """Source 파일마다의 include 글 요약((파일, include) 토큰). 그래프는 `resolve_edges` 가 푼다 — 지문(`Facts.digest`)만 필요한 쪽은 풀지 않는다."""
    return open_facts(project_root, "include-edges", [__file__], _list_sources(project_root),
                      lambda _, text: _find_includes(text), errors="replace", contribute=lambda path, list_include: [f"{path[len(SOURCE_ROOT):]}	{include}" for include in list_include])


def resolve_edges(project_root: Path, facts: Facts) -> dict[str, list[str]]:
    """`open_include_facts` 의 요약을 include 그래프(Source 기준 경로 → 그 파일이 include 하는 저장소 파일)로 푼다."""
    map_include: dict[str, list[str]] = {path[len(SOURCE_ROOT):]: [] for path in _list_sources(project_root)}
    for token in facts.summary:
        relative, _, include = token.partition("	")
        if relative in map_include:
            map_include[relative].append(include)
    return _resolve_edges(map_include)


def read_edges(project_root: Path) -> dict[str, list[str]]:
    """Source 의 include 그래프 — 파일마다의 include 글은 색인(`index_cache`)에 두고, 판정은 저장소 전체 (파일, include) 요약으로 푼다."""
    return resolve_edges(project_root, open_include_facts(project_root))
