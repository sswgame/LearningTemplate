"""
여러 프로세스 네트워크 실행의 ctest 항목 — 이 폴더의 모듈을 훑어 `CTEST_ITEMS` 를 모은다. `Test/Integration/Net/CMakeLists.txt` 가 `network-test-items` 명령의 줄로 항목을 만든다.

모듈마다 `CTEST_ITEMS` 를 반드시 둔다(없으면 구성이 멈춘다) — 판정 명령을 만들고 등록을 잊으면 아무도 돌리지 않아 썩는다(`online-service-session people` 의 거래 단계는 한 번도 통과할 수 없던 기대를 품고 있었다).
"""

from __future__ import annotations

import argparse
import importlib
from dataclasses import dataclass
from pathlib import Path

from common.script_command import Command, ScriptContext

_SESSIONS_FOLDER = Path(__file__).resolve().parent
_NOT_TOOLS = frozenset({"__init__", "network_test_items","process_session"})   # 도구가 아니라 도구들이 쓰는 실행기
#: ctest 시한 가운데 세션 마감 뒤에 남겨 두는 초 — 남은 프로세스를 멈추고(프로세스마다 10 ~ 20 초) 판정 줄을 찍을 몫이다.
SESSION_STOP_MARGIN_SECONDS = 60


@dataclass(frozen=True)
class CtestItem:
    """항목 하나 — `py -3 -m Scripts` 뒤의 인자(명령 · 하위 명령), 시한, 띄우는 시나리오(`Content/` 기준)."""

    arguments: tuple[str, ...]
    timeout_seconds: int
    scenarios: tuple[str, ...] = ()

    @property
    def session_seconds(self) -> float:
        """세션 하나의 마감(`MultiProcessSession` 의 `budget_seconds`). 기다림마다 시한을 따로 더하면 ctest TIMEOUT 을 넘겨 ctest 가 판정 줄 없이 죽였다."""
        return float(self.timeout_seconds - SESSION_STOP_MARGIN_SECONDS)

    @property
    def test_name(self) -> str:
        """`Net.<세션>.<하위 명령>` — 명령 이름에서 짓는다(`login-connect-session mmo` → `Net.loginConnect.mmo`). 따로 적으면 명령과 어긋났다."""
        command, subcommand = self.arguments[0], self.arguments[1]
        first, *rest = command.removesuffix("-session").split("-")
        return f"Net.{first}{''.join(word.capitalize() for word in rest)}.{subcommand}"


def read_items() -> list[CtestItem]:
    list_item: list[CtestItem] = []
    for path in sorted(_SESSIONS_FOLDER.glob("*.py")):
        if path.stem in _NOT_TOOLS:
            continue
        module = importlib.import_module(f"network_sessions.{path.stem}")
        if not hasattr(module, "CTEST_ITEMS"):
            raise RuntimeError(f"{path.name} 에 CTEST_ITEMS 가 없다 - 이 도구의 판정 명령을 ctest 항목으로 적는다(판정이 없으면 빈 튜플)")
        list_item += module.CTEST_ITEMS
    return list_item


class CtestItemsCommand(Command):
    name = "network-test-items"
    help = "여러 프로세스 네트워크 실행의 ctest 항목 줄(이름|시한|시나리오|인자) — Test/Integration/Net/CMakeLists.txt 가 읽는다"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        for item in read_items():
            print("|".join((item.test_name, str(item.timeout_seconds), ",".join(item.scenarios), ",".join(item.arguments))))
        return 0
