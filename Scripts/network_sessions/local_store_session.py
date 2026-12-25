"""
로컬 저장 봉투의 변조 거절 로컬 실행(ctest `Net.localStore.ghost`) — 게임이 쓴 저장 파일을 프로세스 밖에서 한 바이트 고치고 다시 띄워, 고친 기록을 싣지 않는지 본다. 시나리오는 파일을 고칠 수 없어 세션으로 둔다.

  py -3 -m Scripts local-store-session ghost --preset Ninja-Release

세 실행이 사용자 데이터 뿌리 하나를 나눠 쓴다.
1 회: `kart_ghost` — 한 경기를 끝내 고스트 기록 하나를 남긴다.
2 회: `ghost_load` — 새 프로세스가 그 기록을 읽어 고스트가 달린다(고치기 전 파일은 멀쩡하다는 대조).
3 회: 파일 가운데 한 바이트를 뒤집고 `ghost_broken` — 불러오기를 거절하는 로그(id `KartRacing.GhostNotRead`) 하나와 고스트 없음을 시나리오가 본다.
고스트 봉투는 CRC 만 지닌다(`LocalStoreSeal::None`). 키로 봉인한 봉투(Authenticated · Encrypted)의 변조 · 다른 키는 단위 테스트(`LocalStoreContract`)가 본다.
"""

from __future__ import annotations

import argparse
from pathlib import Path

from common.exit_code import ExitCode
from common.project_constants import ENV_SW_USER_DATA_ROOT
from common.script_command import Command, ScriptContext
from network_sessions.network_test_items import CtestItem
from network_sessions.process_session import DEFAULT_PRESET, SESSION_SCENARIO_SECONDS, ChildProcess, MultiProcessSession, finish_session

_SCENARIO_FOLDER = "dev/game/automation/kart_racing"
_RECORD_SCENARIO = f"{_SCENARIO_FOLDER}/kart_ghost.scenario.xml"  # 게임 체인이 이미 돈다 — 항목의 시나리오로 적지 않는다
_LOAD_SCENARIO = f"{_SCENARIO_FOLDER}/local_store/ghost_load.scenario.xml"
_BROKEN_SCENARIO = f"{_SCENARIO_FOLDER}/local_store/ghost_broken.scenario.xml"
_GHOST_PATTERN = "ghost/kart_*"  # 슬롯 `ghost/kart_<트랙>` 의 파일. 직전 세대 사본도 이 모양이라 함께 센다

_GHOST_ITEM = CtestItem(("local-store-session", "ghost"), 900, (_LOAD_SCENARIO, _BROKEN_SCENARIO))
CTEST_ITEMS = (_GHOST_ITEM,)


def corrupt_only_file(root: Path, pattern: str) -> str:
    """@p root 아래 @p pattern 에 맞는 파일 하나의 가운데 바이트를 뒤집는다. 하나가 아니면 고치지 않고 까닭을 돌려준다 — 직전 세대 사본이 있으면 저장소가 그것으로 되돌아가 거절을 볼 수 없다."""
    list_file = sorted(path for path in root.rglob(pattern) if path.is_file())
    if len(list_file) != 1:
        return f"expected exactly one '{pattern}' file under {root}, found {[path.name for path in list_file]}"
    data = bytearray(list_file[0].read_bytes())
    if not data:
        return f"{list_file[0]} is empty"
    data[len(data) // 2] ^= 0xFF
    list_file[0].write_bytes(data)
    return ""


def _run_ghost(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    list_client: list[ChildProcess] = []
    with MultiProcessSession("local-store-session", argument.preset, "LocalStoreRun", clean=True, budget_seconds=_GHOST_ITEM.session_seconds) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        user_data = group.make_shared_user_data()
        for name, scenario in (("record", _RECORD_SCENARIO), ("load", _LOAD_SCENARIO), ("broken", _BROKEN_SCENARIO)):
            if scenario == _BROKEN_SCENARIO:
                problem = corrupt_only_file(user_data, _GHOST_PATTERN)
                if problem:
                    problems.append(problem)
                    break
            client = group.start_scenario(name, list_exe[0], scenario, environment={ENV_SW_USER_DATA_ROOT: str(user_data)})
            list_client.append(client)
            client.wait(SESSION_SCENARIO_SECONDS)
            if client.scenario_problems():
                break  # 앞 실행이 지면 뒤 실행은 볼 파일이 없다
    return finish_session("local-store-session", [], list_client, problems, "ghost record saved -> loaded by a new process -> one flipped byte refused with a log and no ghost")


class LocalStoreSessionCommand(Command):
    name = "local-store-session"
    help = "로컬 저장 변조 거절 로컬 실행 — 게임이 남긴 고스트 기록 파일을 한 바이트 고치고 다시 띄워 거절하는지 본다(ghost)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("ghost",), help="ghost: 카트 고스트 기록을 남긴다 → 새 프로세스가 읽는다 → 한 바이트를 고치면 거절한다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_ghost(args)
