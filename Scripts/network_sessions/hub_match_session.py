"""
허브 판 상태 넷 메시지 2 프로세스 실행(ctest `Net.hubMatch.<게임>`) — 배틀로얄 · 메카 아레나 · 비대칭 호러 · 항해(호스트 권위 상태를 클라이언트에 알림)와 격투(롤백 2 인 대전) · 명령 기록 복제(공격로 대전 · 구역 생존)를
리슨 호스트(0 번)와 클라이언트(1 번) 두 프로세스로 띄워 상태 · 입력이 건너가는지 본다.

  py -3 -m Scripts hub-match-session mecharena --preset Ninja-Release

두 프로세스 모두 자동 플레이라 사람 입력은 없다. 항해 클라이언트만 자동 플레이를 끄고 시나리오가 갑판을 걷는 입력을 넣는다. 값(받은 스냅샷 틱 · 자기장 반지름 · 롤백 걸음)은 짝 시나리오(`net_pair/hub_match_*`)가 감시 값으로 판정하고,
여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다.
"""

from __future__ import annotations

import argparse
import socket

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.time_limits import read_script_time_limit
from common.log_lines import problem_lines
from network_sessions.process_session import DEFAULT_PRESET, PAIR_SCENARIO_FOLDER, MultiProcessSession, report
from common.http_server import free_port
from network_sessions.network_test_items import CtestItem

_TIMEOUT_SECONDS = read_script_time_limit("_sessionScenarioSeconds")  # 시나리오 하나가 끝나기를 기다리는 최대 초
_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hub_match_host.scenario.xml"
_FIGHTING_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hub_match_fighting_host.scenario.xml"


#: 게임(= 허브 미니게임 이름) → 클라이언트 시나리오.
_CLIENT_SCENARIO_OF = {game: f"{PAIR_SCENARIO_FOLDER}/hub_match_{file_name}_client.scenario.xml" for game, file_name in (
    ("mecharena", "mech_arena"), ("asymmetrichorror", "asymmetric_horror"), ("battleroyale", "battle_royale"), ("fighting", "fighting"),
    ("seavoyage", "sea_voyage"), ("lanebattle", "lane_battle"), ("areasurvival", "area_survival"))}


#: 게임 → 호스트 시나리오. 상태 알림 넷은 호스트 하나를 같이 쓰고, 격투(롤백 걸음)와 공격로 대전 · 구역 생존(원격 명령)은 보는 값이 달라 호스트가 따로 있다.
_HOST_OF = {"mecharena": _HOST_SCENARIO, "asymmetrichorror": _HOST_SCENARIO, "battleroyale": _HOST_SCENARIO, "fighting": _FIGHTING_HOST_SCENARIO,
            "seavoyage": _HOST_SCENARIO, "lanebattle": f"{PAIR_SCENARIO_FOLDER}/hub_match_lane_battle_host.scenario.xml",
            "areasurvival": f"{PAIR_SCENARIO_FOLDER}/hub_match_area_survival_host.scenario.xml"}
#: 항목의 시나리오는 ctest 등록 몫이라 같은 호스트 시나리오는 그것을 쓰는 첫 게임 항목에만 적는다(시험 목록에서 시나리오는 한 번만 나온다). 띄우기는 `_HOST_OF` 를 본다.
#: 게임 → 클라이언트에만 덮는 변수. 항해는 선원 입력이 호스트로 건너가는지 보므로 클라이언트의 자동 플레이를 끈다(자동 플레이는 입력을 받지 않는다).
_CLIENT_ARGS_OF = {"seavoyage": {"gv_hubAutoPlay": 0}}
_FIRST_GAME_OF_HOST ={host: game for game, host in reversed(list(_HOST_OF.items()))}
_ITEM_OF = {
    game: CtestItem(("hub-match-session", game), 600, ((host,) if _FIRST_GAME_OF_HOST[host] == game else ()) + (_CLIENT_SCENARIO_OF[game],))
    for game, host in _HOST_OF.items()}
CTEST_ITEMS = tuple(_ITEM_OF.values())


def _run(game: str, preset: str) -> int:
    item = _ITEM_OF[game]
    host_scenario, client_scenario = _HOST_OF[game], _CLIENT_SCENARIO_OF[game]
    with MultiProcessSession("hub-match-session", preset, f"HubMatch_{game}", budget_seconds=item.session_seconds,
                             frame_barrier_paced=False) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        common = {"gv_firstMinigame": game, "gv_hubAutoPlay": 1}
        host = group.start_scenario("host", list_exe[0], host_scenario, {**common, "gv_netListenPort": port, "gv_userSettingsFile": group.out_dir / "host.usersettings.json"})
        client = group.start_scenario("client", list_exe[0], client_scenario,
                                      {**common, **_CLIENT_ARGS_OF.get(game, {}), "gv_netConnectAddress": f"127.0.0.1:{port}", "gv_userSettingsFile": group.out_dir / "client.usersettings.json"})
        for process in (client, host):
            process.wait(_TIMEOUT_SECONDS)
    problems = []
    for process in (host, client):
        problems += process.scenario_problems() + problem_lines(process.name, process.text())
    return report("hub-match-session", problems, [host.log, client.log], f"the client of the {game} match received what the host sent")


class HubMatchSessionCommand(Command):
    name = "hub-match-session"
    help = "허브 판 넷 2 프로세스 — 호스트 · 클라이언트를 띄워 배틀로얄 자기장 · 메카 아레나 · 비대칭 호러 스냅샷 · 격투 롤백 · 공격로 대전 · 구역 생존 명령이 건너가는지 본다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("game", choices=tuple(_ITEM_OF), help="돌릴 허브 미니게임")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run(args.game, args.preset)
