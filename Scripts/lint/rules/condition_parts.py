"""
Scripts/lint/rules/condition_parts.py

조건 부분 수 래칫. C++ 의 `if` · `while` 조건에 `&&` · `||` 로 이은 부분이 셋 이상이면 파일마다 센다(CppStyle "C++ style": 세 부분인 조건은 지역 변수로 이름을 붙인다).
람다 몸통(`{ … }`) 안의 연산자는 그 조건의 부분이 아니라 세지 않는다. 범위 검사(`kMin <= value && value <= kMax`)는 두 부분이라 걸리지 않는다.

수가 기준선(`Config/Rules/Lint/ConditionPartsBaseline.json`)보다 늘면 커밋이 멈추고, 줄면 `--ratchet` 으로 낮춘다(`dev-macros` 와 같은 `Baseline` 형식).

    py -3 -m Scripts lint condition-parts               # 래칫 검사
    py -3 -m Scripts lint condition-parts --ratchet     # 줄어든 파일의 기준선을 낮춘다
    py -3 -m Scripts lint condition-parts --self-check
"""

from __future__ import annotations

import re
from typing import Mapping

from common.project_constants import ENGINE_CPP_SUFFIXES
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, read_staged_renames
from lint.rule_tables import Baseline

GROWN_ADVICE = "조건의 부분에 지역 변수로 이름을 붙여 둘 이하로 줄인다(`const bool bPlainFolder = …; if ( bPlainFolder && … )`)"
RATCHET_COMMAND = "py -3 -m Scripts lint condition-parts --ratchet"
KIND = "long-condition"
MAX_OPERATOR_COUNT = 1   # 부분 둘까지

CONDITION_HEAD = re.compile(r"\b(?:if|while)\b(?:\s*constexpr)?\s*\(")
LOGICAL_OPERATOR = re.compile(r"&&|\|\|")


def count_long_conditions(code: str) -> int:
    """주석 · 문자열 · 전처리 줄을 지운 글에서 부분이 셋 이상인 조건의 수."""
    count = 0
    for head in CONDITION_HEAD.finditer(code):
        paren_depth, brace_depth, operator_count, position = 1, 0, 0, head.end()
        while position < len(code) and paren_depth > 0:
            letter = code[position]
            if letter == "{":
                brace_depth += 1
            elif letter == "}":
                brace_depth -= 1
            elif brace_depth == 0:
                if letter == "(":
                    paren_depth += 1
                elif letter == ")":
                    paren_depth -= 1
                elif LOGICAL_OPERATOR.match(code, position):
                    operator_count += 1
                    position += 1
            position += 1
        if operator_count > MAX_OPERATOR_COUNT:
            count += 1
    return count


class ConditionPartsRule(LintRule):
    id = "condition-parts"
    group = "래칫"
    blocks = "`if` · `while` 조건에 `&&` · `||` 로 이은 부분이 셋 이상인 자리가 파일마다 늘어남"
    why_not_type = "조건식의 길이는 형식 · 컴파일러가 막지 못한다. 있던 자리를 줄이는 동안 늘지 않게 막는다"
    tables = ("Baseline",)
    baseline_comment = ("조건 부분 수 래칫 기준선(Scripts/lint/rules/condition_parts.py). 파일마다 부분이 셋 이상인 if · while 조건의 수다. "
                        "늘면 커밋이 멈추고, 줄면 `py -3 -m Scripts lint condition-parts --ratchet` 으로 낮춘다. 손으로 올리지 않는다.")

    roots = ("Source/", "Test/")
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = frozenset({"ThirdParty"})

    def inspect(self, file: SourceFile) -> dict[str, int]:
        count = count_long_conditions(file.code)
        return {KIND: count} if count else {}

    def evaluate(self, scope: LintScope, found: Mapping[str, dict[str, int]]) -> list[str]:
        """늘면 이름 붙이기를, 줄면 기준선 낮추기를 요구한다. 저장소 전체일 때는 없어진 파일의 기준선 줄도 낸다."""
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = baseline.compare(found, list_path, read_staged_renames(self.root, scope), (KIND,), lambda _: GROWN_ADVICE, RATCHET_COMMAND) if list_path else []
        return list_problem + (baseline.list_missing(set(list_path)) if scope.whole_repo else [])

    def self_check(self) -> None:
        for code, expected in (("if ( a && b ) {}", 0), ("if ( a && b && c ) {}", 1), ("while ( a || f( b && c ) ) {}", 1), ("if ( kMin <= value && value <= kMax ) {}", 0),
                               ("if ( a && any( list, []( int x ) { return x > 0 && x < 9 && x != 5; } ) ) {}", 0), ("if constexpr ( a || b || c ) {}", 1),
                               ("else if ( a && ( b || c ) ) {}", 1), ("return a && b && c;", 0), ("if ( a ) {} if ( b && c && d && e ) {}", 1)):
            assert count_long_conditions(code) == expected, f"{code}: long conditions should be {expected}"
