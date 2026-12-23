"""
Scripts/lint/rules/json_duplicate_keys/json_duplicate_keys.py

추적 JSON(Config · Content · Source · 린트 규칙 폴더의 `*.json` · `*.module.json`)의 같은 객체 안 중복 키를 막는다.

왜 린트인가. 표준 `json` 은 뒤 값을 조용히 남기지만 엔진의 JSON 읽기(`JSONDocument`)는 중복 키를 `JSON.ParseError` 로 거절한다. 파이썬이 읽는 표는
`common.config_file` 이 같은 판정으로 멈추지만, 엔진만 읽는 JSON(`Config/Editor/EditorToolDefaults.json`)은 아무도 검사하지 않아 런타임에서야 에디터가 시작하지 못했다.
파일 글이 곧 데이터라 형식으로는 막지 못한다. 판정은 `common.config_file.reject_duplicate_keys` 하나다.

  py -3 -m Scripts lint json-duplicate-keys [--self-check]
"""

from __future__ import annotations

import json
from typing import Mapping

from common.config_file import DuplicateKeyError, reject_duplicate_keys
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope
from lint.rule_tables import RULE_FOLDER


def find_duplicate_key(text: str) -> str | None:
    """@p text 의 첫 중복 키 문구(없거나 다른 이유로 JSON 이 아니면 None — 문법 오류는 이 규칙의 일이 아니다)."""
    try:
        json.loads(text, object_pairs_hook=reject_duplicate_keys)
    except DuplicateKeyError as error:
        return str(error)
    except ValueError:
        return None
    return None


class JsonDuplicateKeysRule(LintRule):
    id = "json-duplicate-keys"
    group = "모양"
    blocks = "JSON 객체의 중복 키(엔진 JSON 읽기가 거절한다)"
    why_not_type = "JSON 파일 글이 곧 데이터다 — 엔진 읽기만 중복을 거절하고 표준 파이썬 읽기는 조용히 넘긴다"
    roots = ("Config/", "Content/", "Content_Dev/", "Source/", RULE_FOLDER)
    suffixes = (".json",)
    caches_inspect = True

    def inspect(self, file: SourceFile) -> str | None:
        return find_duplicate_key(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, str]) -> list[str]:
        return [f"{path}: {problem} — 엔진 JSON 읽기가 거절한다. 한 키만 남긴다" for path, problem in found.items()]

    def self_check(self) -> None:
        assert find_duplicate_key('{"a": 1, "b": {"c": 1}}') is None
        assert find_duplicate_key('{"a": 1, "a": 2}') is not None
        assert find_duplicate_key('{"a": {"x": 1, "x": 2}}') is not None, "안쪽 객체도 본다"
        assert find_duplicate_key('{"a": {"x": 1}, "b": {"x": 2}}') is None, "다른 객체의 같은 키는 중복이 아니다"
        assert find_duplicate_key('{"a": [{"x": 1}, {"x": 2}]}') is None
        assert find_duplicate_key("{ broken") is None
