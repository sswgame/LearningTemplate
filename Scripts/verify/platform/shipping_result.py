"""배포 확인(`shipping_check.py`)이 띄우거나 훑은 것 하나의 결과와, 그 실행 로그의 [Error] · [Warning] 줄 판정."""

from __future__ import annotations

import re
from dataclasses import dataclass, field, replace
from pathlib import Path

LOG_LINE_PATTERN = re.compile(r"\[(Error|Warning)\]")


@dataclass
class SmokeResult:
    """띄운 실행 하나의 결과."""

    name: str
    log_path: Path
    passed: bool
    reason: str
    list_expected_error: list[str] = field(default_factory=list)
    skipped: bool = False   # 이 기계에서 돌릴 수 없어 보지 않았다(까닭은 `reason`) — 통과로 찍지 않는다

    @property
    def label(self) -> str:
        return "SKIP" if self.skipped else "PASS" if self.passed else "FAIL"


def _count_log_lines(log_path: Path) -> dict[str, int]:
    """로그의 [Error] · [Warning] 줄(앞의 시각을 뗀 글)마다 나온 수. 로그가 없으면 빈 표다."""
    counts: dict[str, int] = {}
    if log_path.is_file() is False:
        return counts
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if LOG_LINE_PATTERN.search(line):
            body = line.split("] ", 1)[1] if line.startswith("[") and "] " in line else line
            counts[body] = counts.get(body, 0) + 1
    return counts


def _is_expected_line(result: SmokeResult, body: str) -> bool:
    return any(expected in body for expected in result.list_expected_error)


def _count_unexpected_errors(result: SmokeResult) -> int:
    """기대하지 않은 [Error] 줄 수. 종료 코드가 0 이어도 이 수가 있으면 그 실행은 진 것이다(게임 인스턴스가 지고도 App 은 창을 닫으면 0 으로 끝난다)."""
    return sum(count for body, count in _count_log_lines(result.log_path).items() if "[Error]" in body and _is_expected_line(result, body) is False)


def evaluate_result(result: SmokeResult) -> SmokeResult:
    """종료 코드 판정에 로그의 기대하지 않은 [Error] 줄을 더한 결과. 결과 줄이 PASS 인데 묶음이 지는 일이 없게 한 곳에서 정한다."""
    unexpected_error_count = _count_unexpected_errors(result)
    if unexpected_error_count == 0:
        return result
    return replace(result, passed=False, reason=f"{result.reason}, but the log has {unexpected_error_count} unexpected [Error] lines")


def report_log_lines(result: SmokeResult) -> None:
    """로그의 [Error] · [Warning] 줄을 같은 줄끼리 세어 찍는다."""
    if result.log_path.is_file() is False:
        print(f"  (no log at {result.log_path})")
        return
    for body, count in sorted(_count_log_lines(result.log_path).items(), key=lambda item: -item[1]):
        print(f"  {count:4} {body}{'  (expected)' if _is_expected_line(result, body) else ''}")
