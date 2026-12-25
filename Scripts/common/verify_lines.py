"""
Scripts/common/verify_lines.py

검증 명령이 찍고 묶음 검증(`preflight_stages`)이 읽는 끝 줄과, 거꾸로 묶음 검증이 넘기는 선택지 — 두 명령의 약속이라 어느 쪽에도 두지 않는다.
실행기가 찍는 `TEST_RESULT=` 꼴의 끝 줄은 C++ 가 주인이고 `log_lines.py` 가 읽는다.
"""

from __future__ import annotations

LINUX_FAILED_TESTS = "LINUX_FAILED_TESTS="   # `linux-verify all` 이 빌드 뒤 지면 찍는 줄 — 통과하지 못한 일 · 체인 이름(공백으로 잇는다). linux 단계가 읽는다
LINUX_ONLY_OPTION = "--only="                # `linux-verify all` 이 빌드 뒤 이 일 · 체인만 돈다(쉼표로 잇는다). linux 단계의 이어 돌기가 넘긴다
LOAD_FAILED_LINE = "LOAD_FAILED_GROUPS="     # `load-budget check` 가 다시 돌려도 같은 결함을 찾으면 찍는 끝 줄 — 문제가 있는 부하 묶음(규모를 뗀 ctest 이름, 공백으로 잇는다). load 단계가 읽는다
OVER_BUDGET_LINE = "LOAD_OVER_BUDGET="       # `load-budget check` 가 퇴행이면 찍는 끝 줄 — 다시 돌릴 ctest 항목(공백으로 잇는다). load 단계가 읽는다
