"""
Scripts/lint/rules/docs_shape.py

할 일 문서(`docs/NEXT.md`)에 규칙 · 결정 절, 진행 상태 표, 하지 않기로 한 목록의 꼴이 오면 옮길 곳을 알린다 — docs 는 계획 · 할 일 · 규칙만이고 규칙은 `docs/agents/` 다(CLAUDE.md).
표는 `Config/Rules/Lint/DocsShape.json`(문서 경로 → 줄 정규식 → 옮길 곳).
왜 린트인가. 문서에 무엇을 적는지는 형식이 말하지 못한다. 규칙 · 결정 · 진행 상태가 할 일 문서에 다시 쌓이는 것을 머리말 · 표 머리 · 목록 꼴로만 막는다.
"""

from __future__ import annotations

import re
from typing import Mapping

from lint.lint_rule import LintRule
from lint.lint_scope import LintScope, read_text


def find_document_shape_problems(path: str, text: str, shapes: Mapping[str, str]) -> list[str]:
    """문서 @p path 의 줄 가운데 `shapes`(줄 정규식 → 옮길 곳)에 맞는 줄마다 안내 하나."""
    list_problem: list[str] = []
    for pattern, hint in shapes.items():
        for match in re.finditer(pattern, text, re.M):
            line = text.count("\n", 0, match.start()) + 1
            list_problem.append(f"{path}:{line}: {hint}(DocsShape.json _shapes)")
    return list_problem


class DocsShapeRule(LintRule):
    id = "docs-shape"
    group = "경계"
    blocks = "할 일 문서의 규칙 · 결정 · 진행 상태 꼴"
    why_not_type = "문서에 무엇을 적는지는 형식이 아니다"
    tables = ("",)

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        list_problem: list[str] = []
        for document, shapes in self.read_table()["_shapes"].items():
            text = read_text(self.root / document) if document in scope.list_file else None
            if text is not None:
                list_problem += find_document_shape_problems(document, text, shapes)
        return list_problem

    def self_check(self) -> None:
        shapes = {"^#{2,}\\s.*지킬 결정": "agents 로", "남김\\s*[(:]": "커밋으로"}
        assert find_document_shape_problems("docs/NEXT.md", "# 할 일\n\n## 지킬 결정\n- a. 남김(까닭)\n", shapes) == [   # 양성: 머리말 · 목록 꼴, 줄 번호
            "docs/NEXT.md:3: agents 로(DocsShape.json _shapes)",
            "docs/NEXT.md:4: 커밋으로(DocsShape.json _shapes)"]
        assert find_document_shape_problems("docs/NEXT.md", "## 0.1 통합\n- 결정을 지킬 곳을 본다. 남긴 몫\n", shapes) == []   # 음성: 머리말이 아닌 줄 · 다른 활용
