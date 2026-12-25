"""
Scripts/lint/rules/header_include_limits/header_include_limits.py

헤더 포함 상한(래칫) — 다이어트한 헤더(docs/agents/CppStyle.md Includes and layers)가 pch 밖에서 (전이적으로) 끌어오는 헤더 수를
기준선(`Scripts/lint/rules/header_include_limits/HeaderIncludeLimitsBaseline.json` — 헤더 → `non-pch` 상한 · `_reason` 까닭)과 견준다.
pch(`Engine/pch.h` · `Core/pch.h`)가 끄는 헤더는 TU 마다 이미 읽히므로 세지 않고, include 는 `#include "..."` 만 본다(조건부 포함은 모두 포함한 것으로 센다).
- 수가 상한보다 늘면 진다 — 전방 선언(`Engine/World/Object/ObjectFwd.h` · `Foundation/Reflection/ReflectionFwd.h`)이나 `.inl` · .cpp 로 옮긴다.
- 수가 줄면 기준선도 같이 낮춰야 선다 — 옮긴 자리에 포함이 다시 들어오지 못한다(`magic-literals` 와 같은 `Baseline` 형식).
- 상한을 커밋된 값(HEAD)보다 올린 변경은 까닭이 있어도 진다. 낮추는 길은 `--ratchet` 하나이고 올리는 길(`--accept`)은 없다. 헤더 구조를 고친다.

    py -3 -m Scripts lint header-include-limits [--self-check | --ratchet]
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Iterable, Mapping, Sequence
from common.git import run_git
from common.project_constants import CPP_HEADER_SUFFIXES, CPP_TEXT_SUFFIXES
from common.compile_database import QUOTED_INCLUDE
from common.project_paths import SOURCE_ROOT, THIRD_PARTY_FOLDER

from lint.index_cache import open_facts
from lint.lint_rule import LintRule
from lint.lint_scope import LintScope, list_repo_files
from lint.rule_tables import Baseline

_PCH_HEADERS = ("Engine/pch.h", "Core/pch.h")
KIND = "non-pch"
_BRACKET_NAME = re.compile(r"\(([A-Za-z_]\w*(?:\.h)?)\)")
GROWN_ADVICE = "전방 선언(`ObjectFwd.h` · `ReflectionFwd.h`) · `.inl` · .cpp 로 옮긴다"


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


def _collect_pch_closure(edges: dict[str, list[str]]) -> set[str]:
    """pch 가 끄는 헤더(pch 자신 포함) — TU 마다 이미 읽혀 세지 않는다."""
    pch_closure: set[str] = set()
    for pch in _PCH_HEADERS:
        if pch in edges:
            pch_closure |= compute_closure(edges, pch) | {pch}
    return pch_closure


def _measure_non_pch(edges: dict[str, list[str]], list_path: Iterable[str]) -> dict[str, dict[str, int]]:
    """저장소 기준 헤더 경로마다 pch 밖에서 끌어오는 헤더 수(`Baseline` 꼴, 0 이면 빈 사전) — Source 에 없는 헤더는 뺀다(`list_missing` 이 낸다)."""
    pch_closure = _collect_pch_closure(edges)
    result: dict[str, dict[str, int]] = {}
    for path in list_path:
        header = path[len(SOURCE_ROOT):]
        if path.startswith(SOURCE_ROOT) and header in edges:
            count = len(compute_closure(edges, header) - pch_closure)
            result[path] = {KIND: count} if count else {}
    return result


def _find_raised(head: Baseline | None, now: Baseline) -> list[str]:
    """커밋된 기준선(HEAD)보다 상한이 늘어난 줄. 까닭이 있어도 진다. 새로 더한 헤더 줄은 제약을 더하는 것이라 받는다."""
    if head is None:
        return []
    list_problem = []
    for path in sorted(head.files.keys() & now.files.keys()):
        old, new = head.files[path].get(KIND, 0), now.files[path].get(KIND, 0)
        if new > old:
            list_problem.append(f"{now.path}: `{path}` 상한 {old} -> {new} — 상한은 올리지 않는다. 표가 아니라 헤더 구조를 고친다({GROWN_ADVICE})")
    return list_problem


def _read_head_baseline(project_root: Path, path: str) -> Baseline | None:
    """HEAD 에 커밋된 기준선. HEAD 에 없으면(처음 만드는 커밋) None."""
    result = run_git(["show", f"HEAD:{path}"], cwd=project_root)
    return Baseline(path, json.loads(result.stdout)) if result.return_code == 0 else None


def _find_problems(actual: Mapping[str, Mapping[str, int]], baseline: Baseline) -> list[str]:
    """까닭 빈 줄, 없는 헤더, 상한과 다른 수 — 상한은 기준선에 적힌 헤더만 잰다."""
    list_problem = [f"{baseline.path}: `{path}` 의 `_reason` 이 비었다 — 그 헤더를 다이어트한 까닭을 적는다"
                    for path in sorted(baseline.files) if not baseline.reasons.get(path, "").strip()]
    list_problem += baseline.list_missing(set(actual))
    return list_problem + baseline.compare(actual, [path for path in baseline.files if path in actual], {}, (KIND,), lambda _: GROWN_ADVICE, HeaderIncludeLimitsRule.id)


def _drop_missing_parts(reason: str, set_existing: set[str]) -> str:
    """@p reason 의 마디(`, `) 가운데 괄호에 적은 이름이 @p set_existing 에 없는 것을 뺀다. 끝 마디를 빼면 서술어(마지막 낱말)는 남는 끝 마디로 옮긴다."""
    list_clause = reason.split(", ")
    list_kept = [clause for clause in list_clause if all(name in set_existing for name in _BRACKET_NAME.findall(clause))]
    if not list_kept:
        return reason   # 까닭을 통째로 지우면 손으로 되살릴 길이 없다(기준선은 손으로 고치지 않는다)
    if list_kept[-1] != list_clause[-1]:
        list_kept[-1] += " " + list_clause[-1].split()[-1]
    return ", ".join(list_kept)


def _collect_source_names(project_root: Path) -> set[str]:
    """Source 에 있는 파일 이름과 식별자 — `_reason` 이 가리키는 이름이 아직 있는지 본다(`--ratchet` 만 부른다)."""
    set_name: set[str] = set()
    for path in list_repo_files(project_root):
        if path.startswith(SOURCE_ROOT) and path.endswith(CPP_TEXT_SUFFIXES):
            set_name.add(path.rpartition("/")[2])
            set_name.update(re.findall(r"[A-Za-z_]\w*", (project_root / path).read_text(encoding="utf-8", errors="replace")))
    return set_name


def read_edges(project_root: Path) -> dict[str, list[str]]:
    """Source 의 include 그래프 — 파일마다의 include 글은 색인(`index_cache`)에 두고, 판정은 저장소 전체 (파일, include) 요약으로 푼다."""
    list_path = [path for path in list_repo_files(project_root) if path.startswith(SOURCE_ROOT) and path.endswith(CPP_TEXT_SUFFIXES) and THIRD_PARTY_FOLDER not in path.split("/")]
    facts = open_facts(project_root, "header-include-limits", [__file__], list_path,
                       lambda _, text: _find_includes(text), errors="replace", contribute=lambda path, list_include: [f"{path[len(SOURCE_ROOT):]}	{include}" for include in list_include])
    map_include: dict[str, list[str]] = {path[len(SOURCE_ROOT):]: [] for path in list_path}
    for token in facts.summary:
        relative, _, include = token.partition("	")
        if relative in map_include:
            map_include[relative].append(include)
    return _resolve_edges(map_include)


class HeaderIncludeLimitsRule(LintRule):
    id = "header-include-limits"
    group = "래칫"
    blocks = "다이어트한 헤더가 pch 밖에서 끌어오는 헤더 수가 기준선보다 늘어남(줄면 기준선을 낮춘다)"
    why_not_type = "포함 사슬이 다시 길어지는 것을 막는 형식이 C++17 에 없다"
    tables = ("Baseline",)

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        # 상한은 헤더의 포함 사슬만 본다 — .cpp 만 바뀐 커밋은 수가 바뀌지 않는다
        baseline = Baseline.load(self.root, self.id)
        if not scope.whole_repo and not scope.touches(roots=("Source",), suffixes=CPP_HEADER_SUFFIXES, files=(baseline.path,)):
            return []
        actual = _measure_non_pch(read_edges(self.root), baseline.files)
        return _find_raised(_read_head_baseline(self.root, baseline.path), baseline) + _find_problems(actual, baseline)

    def update_baseline(self, list_accept: Sequence[str] | None) -> None:
        """`--ratchet`: 줄어든 상한만 낮추고, `_reason` 에서 사라진 이름을 적은 마디를 뺀다. 올리는 길(`--accept`)은 없다."""
        if list_accept is not None:
            raise SystemExit(f"[lint] {self.id} 는 --accept 가 없다 — 상한을 올리지 않고 헤더 구조를 고친다")
        baseline = Baseline.load(self.root, self.id)
        set_existing = _collect_source_names(self.root)
        baseline.reasons = {path: _drop_missing_parts(reason, set_existing) for path, reason in baseline.reasons.items()}
        baseline.update(self.root, _measure_non_pch(read_edges(self.root), baseline.files), None)

    def self_check(self) -> None:
        baseline = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/A.h": {KIND: 3, "_reason": "까닭"}, "Source/Z.h": {"_reason": "상한 0"}}})
        assert _find_problems({"Source/A.h": {KIND: 3}, "Source/Z.h": {}}, baseline) == [], "상한과 같으면 통과해야 한다"
        assert "늘었다" in _find_problems({"Source/A.h": {KIND: 4}, "Source/Z.h": {}}, baseline)[0], "상한보다 늘면 져야 한다"
        assert "늘었다" in _find_problems({"Source/A.h": {KIND: 3}, "Source/Z.h": {KIND: 1}}, baseline)[0], "상한 0 인 헤더도 늘면 져야 한다"
        assert "--ratchet" in _find_problems({"Source/A.h": {KIND: 2}, "Source/Z.h": {}}, baseline)[0], "줄면 기준선을 낮추게 해야 한다(래칫)"
        assert "없는 파일" in _find_problems({"Source/Z.h": {}}, baseline)[0], "없는 헤더의 줄은 낡은 줄이다"
        assert "비었다" in _find_problems({"Source/A.h": {KIND: 3}, "Source/Z.h": {}}, Baseline("T.json", {"_comment": "테스트", "_files": {"Source/A.h": {KIND: 3}, "Source/Z.h": {"_reason": "r"}}}))[0], "까닭 없는 줄은 진다"
        raised = Baseline("T.json", {"_comment": "테스트", "_files": {"Source/A.h": {KIND: 4, "_reason": "r"}}})
        assert "올리지 않는다" in _find_raised(baseline, raised)[0], "기준선의 상한을 올리면 져야 한다"
        assert _find_raised(raised, baseline) == [], "낮추기 · 새 줄은 받는다"
        assert _drop_missing_parts("가(A.h)를 뺐고, 나(IGone)는 선언만 쓴다", {"A.h"}) == "가(A.h)를 뺐고 쓴다", "없는 이름의 마디를 빼고 서술어를 남긴다"
        assert _drop_missing_parts("가(A.h)를 뺐고, 나(INow)는 선언만 쓴다", {"A.h", "INow"}) == "가(A.h)를 뺐고, 나(INow)는 선언만 쓴다", "있는 이름은 그대로 둔다"
        assert _drop_missing_parts("다(IGone)는 선언만 쓴다", set()) == "다(IGone)는 선언만 쓴다", "마디가 다 빠지면 까닭을 그대로 둔다"
        baseline.lower({"Source/A.h": {}, "Source/Z.h": {}}, {"Source/A.h", "Source/Z.h"})
        assert '"Source/A.h": {"_reason": "까닭"}' in baseline.dump(), "까닭이 있는 줄은 상한이 0 이 되어도 남는다"
