"""
Scripts/lint/rules/cmake_function_visibility/cmake_function_visibility.py

CMake 함수의 `_internal` 접미가 실제 호출 범위와 맞는지 본다: 정의한 파일 안에서만 부르면 `_internal`, 다른 파일이 부르면 없다.

왜 린트인가: CMake 에는 private 함수가 없어 어느 파일에서나 부를 수 있다. 이름이 말하지 않으면 고치는 사람이 함수 하나의 영향 범위를 저장소 전체에서 찾아야 한다.
"""

from __future__ import annotations

import json
import re
from typing import Mapping

from lint.index_cache import open_facts
from lint.lint_rule import LintRule
from lint.lint_scope import LintScope, list_repo_files
from lint.name_collection import is_cmake_path

_COMMENT_LINE_RE = re.compile(r"^\s*#.*$", re.MULTILINE)
_DEFINITION_RE = re.compile(r"^\s*(?:function|macro)\s*\(\s*(sw_\w+)", re.MULTILINE | re.IGNORECASE)
_NAME_RE = re.compile(r"\bsw_\w+")
_SUFFIX = "_internal"


def _extract_names(text: str) -> dict[str, list[str]]:
    """CMake 글 하나가 정의한 `sw_` 함수와 적은 `sw_` 낱말(주석 줄 제외). 색인(`index_cache`)에 둔다."""
    code = _COMMENT_LINE_RE.sub("", text)
    return {"defined": _DEFINITION_RE.findall(code), "used": sorted(set(_NAME_RE.findall(code)))}


def _evaluate_visibility(map_fact: Mapping[str, Mapping[str, list[str]]]) -> list[str]:
    """CMake 파일(경로 → `_extract_names`) 전부에서 접미와 호출 범위가 어긋난 함수를 "파일: 까닭" 줄로 돌려준다."""
    map_user: dict[str, set[str]] = {}
    for path, fact in map_fact.items():
        for name in fact.get("used", ()):
            map_user.setdefault(name, set()).add(path)

    list_violation: list[str] = []
    for path, fact in sorted(map_fact.items()):
        for name in fact.get("defined", ()):
            list_outside = sorted(map_user.get(name, set()) - {path})
            if list_outside and name.endswith(_SUFFIX):
                list_violation.append(f"{path}: '{name}' 을 다른 파일({list_outside[0]})이 부른다 — `_internal` 을 뗀다")
            elif not list_outside and not name.endswith(_SUFFIX):
                list_violation.append(f"{path}: '{name}' 은 이 파일만 부른다 — `_internal` 을 붙인다")
    return list_violation


class CMakeFunctionVisibilityRule(LintRule):
    id = "cmake-function-visibility"
    group = "이름"
    blocks = "호출 범위와 어긋난 CMake 함수의 `_internal` 접미"
    why_not_type = "CMake 에는 private 함수가 없다"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """판정이 다른 파일의 호출에 달려 있어 늘 CMake 파일 전부를 읽는다. 커밋 훅은 CMake 파일이 바뀌었거나 지워졌을 때만 돈다."""
        if not scope.whole_repo and not scope.list_removed and not scope.touches(("",), suffixes=(".cmake", "CMakeLists.txt")):
            return []
        list_cmake = [file for file in list_repo_files(self.root) if is_cmake_path(file)]
        facts = open_facts(self.root, self.id, [__file__], list_cmake, lambda _, text: _extract_names(text), errors="ignore",
                           contribute=lambda file, fact: [json.dumps([file, kind, name]) for kind in ("defined", "used") for name in fact[kind]])
        map_fact: dict[str, dict[str, list[str]]] = {}
        for token in facts.summary:
            file, kind, name = json.loads(token)
            map_fact.setdefault(file, {}).setdefault(kind, []).append(name)
        return _evaluate_visibility(map_fact)

    def self_check(self) -> None:
        def evaluate(map_text: Mapping[str, str]) -> list[str]:
            return _evaluate_visibility({path: _extract_names(text) for path, text in map_text.items()})

        map_text = {"a.cmake": "function(sw_helper_internal)\nendfunction()\nfunction(sw_add_tool)\n  sw_helper_internal()\nendfunction()\n",
                    "CMakeLists.txt": "sw_add_tool()\n# sw_helper_internal 은 주석이다\n"}
        assert evaluate(map_text) == [], evaluate(map_text)
        list_violation = evaluate({"a.cmake": "function(sw_helper)\nendfunction()\nfunction(sw_shared_internal)\nendfunction()\n",
                                   "b.cmake": "sw_shared_internal()\n"})
        assert len(list_violation) == 2 and "붙인다" in list_violation[0] and "뗀다" in list_violation[1], list_violation
