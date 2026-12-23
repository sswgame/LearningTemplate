"""
Scripts/lint/rules/merge_conflict_marker/merge_conflict_marker.py

추적 텍스트 파일에 커밋된 병합 충돌 표지를 막는다 — 줄 맨 앞의 `<<<<<<<` · `>>>>>>>`(뒤는 공백이거나 줄 끝), 그리고 `<<<<<<<` 로 열린 구간 안의 단독 `=======` 줄.
단독 `=======` 는 Markdown 제목 밑줄과 같은 모양이라 열린 구간 밖에서는 보지 않는다.

왜 린트인가. 충돌 표지는 파일 글이다. C++ 은 컴파일이 멈추지만 문서 · 스크립트 · 데이터 · 셰이더는 빌드가 늦게 또는 엉뚱한 자리에서 깨져, 린트를 통과한 채 커밋된 표지가
빌드를 막은 적이 있다. 형식으로 막지 못하는 파일 글의 틈이다.

  py -3 -m Scripts lint merge-conflict-marker [--self-check]
"""

from __future__ import annotations

import re
from typing import Mapping

from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope

TEXT_SUFFIXES = (".md", ".h", ".hpp", ".inl", ".cpp", ".py", ".json", ".xml", ".toml", ".hlsl", ".hlsli", ".cmake", ".txt", ".sh", ".yml", ".yaml", ".js", ".ts",
                 ".c", ".xxx", ".sql", ".java", ".rc", ".meta")
EDGE_MARKER = re.compile(r"(<<<<<<<|>>>>>>>)(?: |$)")
MIDDLE_MARKER = "======="


def find_marker_lines(text: str) -> list[int]:
    """충돌 표지 줄 번호(1 부터)."""
    list_line: list[int] = []
    is_open = False
    for number, line in enumerate(text.split("\n"), 1):
        edge = EDGE_MARKER.match(line)
        if edge is not None:
            is_open = edge.group(1).startswith("<")
            list_line.append(number)
        elif is_open and line == MIDDLE_MARKER:
            list_line.append(number)
    return list_line


class MergeConflictMarkerRule(LintRule):
    id = "merge-conflict-marker"
    group = "모양"
    blocks = "커밋된 병합 충돌 표지(`<<<<<<<` · `=======` · `>>>>>>>` 줄)"
    why_not_type = "충돌 표지는 파일 글이라 형식이 말하지 못하고, 컴파일러는 C++ 만 본다(문서 · 스크립트 · 데이터는 늦게 깨진다)"
    roots = ("",)
    suffixes = TEXT_SUFFIXES
    caches_inspect = True

    def inspect(self, file: SourceFile) -> list[int]:
        return find_marker_lines(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[int]]) -> list[str]:
        return [f"{path}:{lines[0]}: 병합 충돌 표지가 남았다(줄 {', '.join(map(str, lines))}) — 충돌을 풀고 표지를 지운다" for path, lines in found.items()]

    def self_check(self) -> None:
        conflict = "a\n<<<<<<< HEAD\nx\n=======\ny\n>>>>>>> w-ro\nb\n"
        assert find_marker_lines(conflict) == [2, 4, 6], find_marker_lines(conflict)
        assert find_marker_lines("제목\n=======\n본문\n") == [], "제목 밑줄은 충돌이 아니다"
        assert find_marker_lines("  <<<<<<< x\nx <<<<<<< y\n<<<<<<<<\n") == [], "줄 맨 앞의 표지만 본다"
        assert find_marker_lines("<<<<<<<\n=======\n>>>>>>>") == [1, 2, 3]
        assert find_marker_lines(">>>>>>> left\n=======\n") == [1], "열리지 않은 단독 ======= 는 보지 않는다"
