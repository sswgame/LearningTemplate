"""
App · Server 로그 줄의 읽기 하나 — 줄 모양 `[시각] [태그] [수준] … - [id:영역.사건] 본문`(C++ 의 정본 `Core/Log/Backend/AsyncLogBackend` · `LogIDTag` · `ParsedLogLine`).

판정은 로그 id 로만 한다. 본문 글은 사람이 읽는 것이라 문구 · 수 표기가 바뀐다(좌표가 `-1.4305115e-06` 으로 찍히자 판정 정규식이 졌다).
값 판정은 시나리오의 `<Expect>` · `<Record>` (보고 JSON)이고, 로그로 값을 나를 수밖에 없는 자리는 본문이 JSON 인 줄(`payloads`)이다.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

_LEVEL = re.compile(r"\[(Error|Warning|Info|Trace)\] (.*)$")  # 수준 앞(시각 · 태그)은 보지 않는다 — 로거가 서기 전의 stderr 단언 줄도 `[Error] [id:…] …` 다
_ID = re.compile(r"\[id:([^\]]+)\] (.*)$")

# 전용 서버를 클라이언트 · 다른 테스트와 같은 기계에서 돌리는 세션이 허용하는 id. 운영에는 남겨야 하는 경고지만 테스트 판정은 OS 스케줄링과 무관해야 한다
# (에디터 넷 시나리오들의 `<AllowLog id="Server.ServerBehindDroppedTicks">` 와 같은 까닭 — 병렬 ctest 에서 floor · mmo 가 이 경고로만 졌다).
SERVER_ON_SHARED_HOST_LOG_IDS = frozenset({"Server.ServerBehindDroppedTicks"})

# 실행기가 판정 값 하나에서 찍는 끝 줄(C++ 정본 `Core/TestFramework/TestResultLine.h`). 단위 실행은 `TEST_RESULT=<결과> run=… failed=… skipped=…`(`TestRunner`),
# 시나리오 부모는 `SCENARIO_RESULT=<결과> stages=… failed=… notRun=…`(`AutomationPerBackend::makeResultLine`), 에디터 자체 테스트는
# `EDITOR_TEST_RESULT=<결과> run=… failed=… skipped=…`(에디터 로그) 이다. 로그 머리가 붙은 줄에서도 찾는다. 앞말 앞에 대문자 · `_` 가 오면 다른 앞말의 꼬리라 건너뛴다.
_RESULT_LINE = re.compile(r"(?<![A-Z_])(TEST_RESULT|SCENARIO_RESULT|EDITOR_TEST_RESULT)=(\w+)(?: \w+=\d+)*")
_PASSED_RESULTS = frozenset({("TEST_RESULT", "PASSED"), ("SCENARIO_RESULT", "PASSED"), ("SCENARIO_RESULT", "SKIPPED"), ("EDITOR_TEST_RESULT", "PASSED")})


def find_result_lines(text: str) -> list[str]:
    """@p text 의 끝 줄들(차례대로)."""
    return [match.group() for match in _RESULT_LINE.finditer(text)]


def read_last_result_line(text: str, kind: str = "") -> str | None:
    """마지막 끝 줄(@p kind 가 `TEST_RESULT` · `SCENARIO_RESULT` · `EDITOR_TEST_RESULT` 면 그 종류만). 없으면 None이고, 끝 줄 없이 끝난 실행(크래시)은 통과가 아니다."""
    found = [line for line in find_result_lines(text) if not kind or line.startswith(f"{kind}=")]
    return found[-1] if found else None


def read_result_value(line: str) -> str:
    """끝 줄의 결과 값(`PASSED` · `FAILED` · `TIMEOUT` …)."""
    return line.partition("=")[2].partition(" ")[0]


def is_passed_result(line: str) -> bool:
    """통과로 치는 끝 줄인가(단위 · 에디터 자체 테스트는 `PASSED`, 시나리오는 `PASSED` · `SKIPPED`)."""
    return (line.partition("=")[0], read_result_value(line)) in _PASSED_RESULTS


@dataclass(frozen=True)
class LogLine:
    level: str
    id: str       # 없으면 빈 글
    message: str

    @property
    def is_problem(self) -> bool:
        return self.level in ("Error", "Warning")


def read_log(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def parse_log(text: str) -> Iterator[LogLine]:
    """로그 줄을 차례로 — 여러 줄 본문의 이어진 줄과 ` -> 파일:줄` 은 로그 줄이 아니라 건너뛴다."""
    for raw in text.splitlines():
        level = _LEVEL.search(raw)
        if level is None:
            continue
        tagged = _ID.search(level.group(2))
        if tagged is not None:
            yield LogLine(level.group(1), tagged.group(1), tagged.group(2))
        else:
            yield LogLine(level.group(1), "", level.group(2).partition("- ")[2] or level.group(2))


def count_id(text: str, log_id: str) -> int:
    """id 가 @p log_id 인 줄 수."""
    return sum(line.id == log_id for line in parse_log(text))


def payloads(text: str, log_id: str) -> list[dict]:
    """id 가 @p log_id 인 줄의 JSON 본문들. JSON 이 아니면 ValueError — 값을 글로 나르는 줄로 바뀌었다는 뜻이다."""
    return [json.loads(line.message) for line in parse_log(text) if line.id == log_id]


def problem_lines(name: str, text: str, allowed_ids: frozenset[str] = frozenset()) -> list[str]:
    """@p text 의 Error · Warning 줄(id 가 @p allowed_ids 인 줄은 뺀다)을 `<name> log: [수준] [id] <본문>` 으로."""
    return [f"{name} log: [{line.level}] {line.id or '(no id)'}: {line.message}" for line in parse_log(text) if line.is_problem and line.id not in allowed_ids]
