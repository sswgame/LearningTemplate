"""
Scripts/lint/rules/cmake_log_prefix.py

우리 CMake 파일이 `message()` 를 직접 부르는지 본다. 로그는 `sw_log()`(cmake/Modules/Config/Log.cmake)로 찍어 `[SW-<단계>] ` 가 붙는다.

왜 린트인가: CMake 는 내장 명령을 가릴 수 없어 `message()` 를 못 쓰게 만들 방법이 없다.
"""

from __future__ import annotations

import re
from typing import Mapping

from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope
from lint.name_collection import is_cmake_path

# CHECK_PASS · CHECK_FAIL 은 CHECK_START 줄에 이어 붙어 접두어가 없다.
_MESSAGE_RE = re.compile(r"^[ \t]*message\s*\(\s*(?!CHECK_PASS\b|CHECK_FAIL\b)", re.MULTILINE | re.IGNORECASE)
_CALL_RE = re.compile(r"^[ \t]*sw_log\(", re.MULTILINE)
_LOG_MODULE ="cmake/Modules/Config/Log.cmake"


class CMakeLogPrefixRule(LintRule):
    id = "cmake-log-prefix"
    group = "모양"
    blocks = "`sw_log()` 를 거치지 않는 CMake message()"
    why_not_type = "CMake 는 내장 명령을 가릴 수 없다"

    caches_inspect = True

    def selects(self, path: str) -> bool:
        return is_cmake_path(path) and path != _LOG_MODULE and "/vcpkg-port/" not in path   # vcpkg 포트는 받아 온 코드다

    def inspect(self, file: SourceFile) -> list[str]:
        problems = [f"{file.path}:{file.text.count(chr(10), 0, match.start()) + 1}: `message()` 대신 `sw_log()` 를 쓴다(`[SW-<단계>]` 접두어)"
                    for match in _MESSAGE_RE.finditer(file.text)]
        # 모듈은 `cmake -P` 가 하나만 include 해 쓴다 — 창구를 스스로 들이지 않으면 오류 경로에서야 "Unknown CMake command" 로 선다.
        if file.path.endswith(".cmake") and _CALL_RE.search(file.text) and 'Log.cmake")' not in file.text:
            problems.append(f"{file.path}: `sw_log()` 를 쓰는 모듈이 Log.cmake 를 include 하지 않는다")
        return problems

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        return [problem for problems in found.values() for problem in problems]

    def self_check(self) -> None:
        text = 'sw_log(STATUS "a")\nmessage(CHECK_PASS "found")\n  message("c")\nMessage(FATAL_ERROR\n  "d")\n'
        assert [match.group(0).strip() for match in _MESSAGE_RE.finditer(text)] == ["message(", "Message("], "CHECK_PASS 와 sw_log 는 통과한다"
