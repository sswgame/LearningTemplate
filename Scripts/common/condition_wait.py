"""
조건 대기 하나 — 스크립트 · 도구 · 테스트가 프로세스 준비 줄 · 파일 · 소켓 · 잠금이 서기를 기다릴 때 쓴다(C++ 의 `Test/Framework/TestWait.h` 와 같은 자리).

고정 초를 자고 "이제 됐겠지" 로 넘어가지 않는다. 통과는 조건이 서는 것이고, 시한은 멈춘 실행을 잡는 안전판이다(넘으면 거짓 — 부르는 쪽이 오류로 멈춘다).
"""

from __future__ import annotations

import time
from typing import Callable

#: 조건을 다시 보는 간격(초). 조건을 내는 쪽이 사건(파이프 줄 · Event)을 주면 그것을 기다리고, 이 함수는 사건이 없는 상태(파일 · 소켓 · 로그 줄)에 쓴다.
POLL_SECONDS = 0.05


def wait_until(condition: Callable[[], bool], timeout_seconds: float, *, stop: Callable[[], bool] | None = None, poll_seconds: float = POLL_SECONDS) -> bool:
    """
    @p condition 이 참이 되면 참. @p stop 이 참이 되거나(기다리는 대상이 먼저 끝났다) @p timeout_seconds 를 넘기면 거짓.
    @p stop 은 조건보다 먼저 본다 — 대상이 끝난 뒤 마지막으로 남긴 것(로그 끝 줄)까지 조건으로 읽고 정한다.
    """
    deadline = time.monotonic() + timeout_seconds
    while True:
        stopped = stop is not None and stop()
        if condition():
            return True
        if stopped or time.monotonic() >= deadline:
            return False
        time.sleep(poll_seconds)
