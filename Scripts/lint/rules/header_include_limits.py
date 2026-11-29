"""
Scripts/lint/rules/header_include_limits.py

헤더 포함 상한(래칫) — 다이어트한 헤더(docs/agents/CppStyle.md Includes and layers)가 pch 밖에서 (전이적으로) 끌어오는 헤더 수를
표(`Config/Rules/Lint/HeaderIncludeLimits.json` 의 `_limits` — 헤더 → 상한 · 까닭)의 상한과 견준다.
pch(`Engine/pch.h` · `Core/pch.h`)가 끄는 헤더는 TU 마다 이미 읽히므로 세지 않고, include 는 `#include "..."` 만 본다(조건부 포함은 모두 포함한 것으로 센다).
- 수가 상한보다 늘면 진다 — 전방 선언(`Engine/Object/ObjectFwd.h` · `Engine/Reflection/ReflectionFwd.h`)이나 `.inl` · .cpp 로 옮긴다.
- 수가 줄면 표도 같이 낮춰야 선다 — 옮긴 자리에 포함이 다시 들어오지 못한다(`magic-literals` 래칫과 같은 꼴).
- 표의 상한을 커밋된 값(HEAD)보다 올린 변경은 까닭이 있어도 진다. 낮추는 길은 `--ratchet` 하나이고 올리는 길은 없다. 헤더 구조를 고친다.

    py -3 -m Scripts lint header-include-limits [--self-check | --ratchet]
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path
from typing import Iterable, Mapping, Sequence
from common.git import run_git
from common.project_constants import CPP_HEADER_SUFFIXES, CPP_TEXT_SUFFIXES
from common.compile_database import QUOTED_INCLUDE

from lint.index_cache import open_facts
from lint.lint_rule import LintRule
from lint.lint_scope import LintScope, list_repo_files
from lint.rule_tables import ExceptionTable

_PCH_HEADERS = ("Engine/pch.h", "Core/pch.h")


def find_includes(text: str) -> list[str]:
    """`#include "..."` 의 글(경로를 풀기 전)."""
    return QUOTED_INCLUDE.findall(text)


def resolve_edges(map_include: dict[str, list[str]]) -> dict[str, list[str]]:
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


def compute_closures(edges: dict[str, list[str]]) -> dict[str, frozenset[str]]:
    """파일마다 전이적으로 포함하는 파일 집합(순환은 끊는다)."""
    closures: dict[str, frozenset[str]] = {}

    def visit(node: str, stack: frozenset[str]) -> frozenset[str]:
        if node in closures:
            return closures[node]
        result: set[str] = set()
        for target in edges.get(node, []):
            if target in stack:
                continue
            result.add(target)
            result |= visit(target, stack | {node})
        closures[node] = frozenset(result)
        return closures[node]

    sys.setrecursionlimit(max(10000, sys.getrecursionlimit()))
    for node in edges:
        visit(node, frozenset())
    return closures


def collect_pch_closure(closures: dict[str, frozenset[str]]) -> set[str]:
    """pch 가 끄는 헤더(pch 자신 포함) — TU 마다 이미 읽혀 세지 않는다."""
    pch_closure: set[str] = set()
    for pch in _PCH_HEADERS:
        if pch in closures:
            pch_closure |= closures[pch] | {pch}
    return pch_closure


def measure_non_pch(edges: dict[str, list[str]], headers: Iterable[str]) -> dict[str, int | None]:
    """헤더마다 pch 밖에서 끌어오는 헤더 수(`non_pch` 칸) — 없는 헤더는 None."""
    closures = compute_closures(edges)
    pch_closure = collect_pch_closure(closures)
    return {header: (len(closures[header] - pch_closure) if header in closures else None) for header in headers}


def list_limits(table: ExceptionTable) -> dict[str, int]:
    """헤더(Source 기준) → 상한."""
    return {header: int(entry["_limit"]) for header, entry in table.get("_limits").items()}


RATCHET_COMMAND = "py -3 -m Scripts lint header-include-limits --ratchet"
_LIMIT_LINE = re.compile(r'^(\s*"([^"]+)":\s*\{"_limit":\s*)(\d+)')


def find_raised(map_head: Mapping[str, int], map_now: Mapping[str, int], path: str) -> list[str]:
    """커밋된 표(HEAD)보다 상한이 늘어난 줄. 까닭 칸이 있어도 진다. 새로 더한 헤더 줄은 제약을 더하는 것이라 받는다."""
    list_problem = []
    for header, old in sorted(map_head.items()):
        new = map_now.get(header)
        if new is not None and new > old:
            list_problem.append(f"{path}: `{header}` 상한 {old} -> {new} — 상한은 올리지 않는다. 표가 아니라 헤더 구조를 고친다(전방 선언 `ObjectFwd.h` · `ReflectionFwd.h`, `.inl` · .cpp 로 옮기기)")
    return list_problem


def read_head_limits(project_root: Path, path: str) -> dict[str, int]:
    """HEAD 에 커밋된 표의 상한(헤더 → 상한). HEAD 에 표가 없으면(처음 만드는 커밋) 빈 표."""
    result = run_git(["show", f"HEAD:{path}"], cwd=project_root)
    if result.return_code != 0:
        return {}
    return {header: int(entry["_limit"]) for header, entry in json.loads(result.stdout)["_limits"].items()}


def lower_text(text: str, map_count: Mapping[str, int | None]) -> str:
    """실측이 상한보다 작은 줄의 `_limit` 만 실측으로 낮춘다. 줄 모양과 까닭은 그대로 둔다."""
    list_line = []
    for line in text.split("\n"):
        match = _LIMIT_LINE.match(line)
        count = map_count.get(match.group(2)) if match else None
        if match and count is not None and count < int(match.group(3)):
            line = match.group(1) + str(count) + line[match.end():]
        list_line.append(line)
    return "\n".join(list_line)


def find_problems(map_count: Mapping[str, int | None], table: ExceptionTable) -> list[str]:
    list_problem = table.list_problems(whole_repo=False)   # 까닭 빈 줄 — 낡은 줄은 아래 "Source 에 없다" 가 낸다
    for header, limit in sorted(list_limits(table).items()):
        count = map_count.get(header)
        if count is None:
            list_problem.append(f"{table.path}: `{header}` 가 Source 에 없다 — 표에서 지운다")
        elif count > limit:
            list_problem.append(f"Source/{header}: pch 밖 포함 {count} > 상한 {limit} — 전방 선언(`ObjectFwd.h` · `ReflectionFwd.h`) · `.inl` · .cpp 로 옮긴다")
        elif count < limit:
            list_problem.append(f"Source/{header}: pch 밖 포함 {count} < 상한 {limit} — `{RATCHET_COMMAND}` 로 상한을 {count} 로 낮추고 함께 커밋한다")
    return list_problem


def read_edges(project_root: Path) -> dict[str, list[str]]:
    """Source 의 include 그래프 — 파일마다의 include 글은 색인(`index_cache`)에 두고, 판정은 저장소 전체 (파일, include) 요약으로 푼다."""
    head = "Source/"
    list_path = [path for path in list_repo_files(project_root) if path.startswith(head) and path.endswith(CPP_TEXT_SUFFIXES) and "ThirdParty" not in path.split("/")]
    facts = open_facts(project_root, "header-include-limits", [__file__], list_path,
                       lambda _, text: find_includes(text), errors="replace", contribute=lambda path, list_include: [f"{path[len(head):]}	{include}" for include in list_include])
    map_include: dict[str, list[str]] = {path[len(head):]: [] for path in list_path}
    for token in facts.summary:
        relative, _, include = token.partition("	")
        if relative in map_include:
            map_include[relative].append(include)
    return resolve_edges(map_include)


class HeaderIncludeLimitsRule(LintRule):
    id = "header-include-limits"
    group = "래칫"
    blocks = "다이어트한 헤더가 pch 밖에서 끌어오는 헤더 수가 상한 표보다 늘어남(줄면 표를 낮춘다)"
    why_not_type = "포함 사슬이 다시 길어지는 것을 막는 형식이 C++17 에 없다"
    tables = ("",)

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        # 상한은 헤더의 포함 사슬만 본다 — .cpp 만 바뀐 커밋은 수가 바뀌지 않는다
        table = self.load_exceptions("_limits")
        if not scope.whole_repo and not scope.touches(roots=("Source",), suffixes=CPP_HEADER_SUFFIXES, files=(table.path,)):
            return []
        return find_raised(read_head_limits(self.root, table.path), list_limits(table), table.path) + find_problems(measure_non_pch(read_edges(self.root), list_limits(table)), table)

    def update_baseline(self, list_accept: Sequence[str] | None) -> None:
        """`--ratchet`: 줄어든 상한만 낮춘다. 올리는 길(`--accept`)은 없다."""
        if list_accept is not None:
            raise SystemExit(f"[lint] {self.id} 는 --accept 가 없다 — 상한을 올리지 않고 헤더 구조를 고친다")
        table = self.load_exceptions("_limits")
        path = self.root / table.path
        path.write_text(lower_text(path.read_text(encoding="utf-8"), measure_non_pch(read_edges(self.root), list_limits(table))), encoding="utf-8", newline="\n")
        print(f"[lint] 상한 -> {table.path}")

    def self_check(self) -> None:
        table = ExceptionTable.make(self.id, _limits={"A.h": {"_limit": 3, "_reason": "까닭"}})
        assert find_problems({"A.h": 3}, table) == [], "상한과 같으면 통과해야 한다"
        assert "> 상한" in find_problems({"A.h": 4}, table)[0], "상한보다 늘면 져야 한다"
        assert "--ratchet" in find_problems({"A.h": 2}, table)[0], "줄면 표를 낮추게 해야 한다(래칫)"
        assert "없다" in find_problems({"A.h": None}, table)[0], "없는 헤더의 항목은 낡은 줄이다"
        assert "올리지 않는다" in find_raised({"A.h": 3}, {"A.h": 4}, "T.json")[0], "표의 상한을 올리면 져야 한다"
        assert find_raised({"A.h": 3}, {"A.h": 2, "B.h": 9}, "T.json") == [], "낮추기 · 새 줄은 받는다"
        text = '  "A.h": {"_limit": 5, "_reason": "r"},\n  "B.h": {"_limit": 2, "_reason": "r"}'
        assert lower_text(text, {"A.h": 3, "B.h": 4}) == text.replace('"_limit": 5', '"_limit": 3'), "줄어든 줄만 낮추고 늘어난 실측은 올리지 않는다"
