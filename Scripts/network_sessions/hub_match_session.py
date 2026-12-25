"""
허브 판 상태 넷 메시지 2 프로세스 실행(ctest `Net.hubMatch.<게임>`) — 배틀로얄 · 메카 아레나 · 비대칭 호러 · 항해 · 레이드(호스트 권위 상태를 클라이언트에 알림)와 격투(롤백 2 인 대전) · 명령 기록 복제(공격로 대전 · 구역 생존) · 자리 음성(협동 수집) · 가린 판(숨은 역할) ·
협동 자리와 떨군 픽업(초원 마을)을 리슨 호스트(0 번)와 클라이언트(1 번) 두 프로세스로 띄워 상태 · 입력이 건너가는지 본다.

  py -3 -m Scripts hub-match-session mecharena --preset Ninja-Release

`_MANUAL_ROLES_OF` 에 적은 것 말고는 자동 플레이라 사람 입력이 없다. 값(받은 스냅샷 틱 · 자기장 반지름 · 롤백 걸음 · 들은 음성)은 짝 시나리오(`net_pair/hub_match_*`)가 감시 값으로 판정하고,
여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다.
"""

from __future__ import annotations

import argparse
import socket

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.time_limits import read_script_time_limit
from common.log_lines import problem_lines
from network_sessions.process_session import DEFAULT_PRESET, PAIR_SCENARIO_FOLDER, ChildProcess, MultiProcessSession, report
from common.http_server import free_port
from network_sessions.network_test_items import CtestItem

_TIMEOUT_SECONDS = read_script_time_limit("_sessionScenarioSeconds")  # 시나리오 하나가 끝나기를 기다리는 최대 초
_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hub_match_host.scenario.xml"
_FIGHTING_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hub_match_fighting_host.scenario.xml"


#: 게임(= 허브 미니게임 이름) → 클라이언트 시나리오.
_CLIENT_SCENARIO_OF = {game: f"{PAIR_SCENARIO_FOLDER}/hub_match_{file_name}_client.scenario.xml" for game, file_name in (
    ("mecharena", "mech_arena"), ("asymmetrichorror", "asymmetric_horror"), ("battleroyale", "battle_royale"), ("fighting", "fighting"),
    ("seavoyage", "sea_voyage"), ("lanebattle", "lane_battle"), ("areasurvival", "area_survival"), ("coopscavenger", "coop_scavenger"),
    ("meadowvillage", "meadow_village"), ("emberkeep", "ember_keep"), ("hiddenrole", "hidden_role"))}


#: 게임 → 호스트 시나리오. 상태 알림 넷은 호스트 하나를 같이 쓰고, 격투(롤백 걸음) · 공격로 대전 · 구역 생존(원격 명령) · 협동 수집(음성) · 숨은 역할(역할 가림 · 회의)은 보는 값이 달라 호스트가 따로 있다.
_HOST_OF = {"mecharena": _HOST_SCENARIO, "asymmetrichorror": _HOST_SCENARIO, "battleroyale": _HOST_SCENARIO, "fighting": _FIGHTING_HOST_SCENARIO,
            "seavoyage": _HOST_SCENARIO, "lanebattle": f"{PAIR_SCENARIO_FOLDER}/hub_match_lane_battle_host.scenario.xml",
            "areasurvival": f"{PAIR_SCENARIO_FOLDER}/hub_match_area_survival_host.scenario.xml",
            "coopscavenger": f"{PAIR_SCENARIO_FOLDER}/hub_match_coop_scavenger_host.scenario.xml",
            "meadowvillage": f"{PAIR_SCENARIO_FOLDER}/hub_match_meadow_village_host.scenario.xml",
            "emberkeep": f"{PAIR_SCENARIO_FOLDER}/hub_match_ember_keep_host.scenario.xml",
            "hiddenrole": f"{PAIR_SCENARIO_FOLDER}/hub_match_hidden_role_host.scenario.xml"}
#: 게임 → 자동 플레이를 끄는 프로세스. 항해 클라이언트는 갑판을 걷는 입력이 호스트로 건너가는지 보고(자동 플레이는 입력을 받지 않는다),
#: 협동 수집은 둘이 같은 우주선에 머물러야 서로 들린다. 초원 마을은 협동 자리와 떨군 픽업만 본다(집 짓기 자동 플레이가 끼지 않게). 숨은 역할은 두 사람이 판을 열고 투표한다.
#: 레이드 클라이언트는 사람으로 들어가 제 공격대원을 몬 뒤 시나리오가 자동 플레이를 켠다(호스트는 자동 플레이로 토벌한다).
_MANUAL_ROLES_OF = {"seavoyage": ("client",), "coopscavenger": ("host", "client"), "meadowvillage": ("host", "client"), "emberkeep": ("client",),
                    "hiddenrole": ("host", "client")}
#: 게임 → 두 프로세스의 로그에 있어도 되는 경고 id. 격투 클라이언트는 판을 일부러 갈라놓고(rollback.corrupt) 서버가 한 번 고치는지 본다 — 수는 시나리오가 센다.
_ALLOWED_IDS_OF = {"fighting": frozenset({"Rollback.StateCorrected"})}
#: 항목의 시나리오는 ctest 등록 몫이라 같은 호스트 시나리오는 그것을 쓰는 첫 게임 항목에만 적는다(테스트 목록에서 시나리오는 한 번만 나온다). 띄우기는 `_HOST_OF` 를 본다.
_FIRST_GAME_OF_HOST = {host: game for game, host in reversed(list(_HOST_OF.items()))}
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
        manual_roles = _MANUAL_ROLES_OF.get(game, ())

        def start(role: str, scenario: str, link: dict[str, object]) -> ChildProcess:
            return group.start_scenario(role, list_exe[0], scenario, {"gv_firstMinigame": game, "gv_hubAutoPlay": int(role not in manual_roles), **link})

        host = start("host", host_scenario, {"gv_netListenPort": port})
        client = start("client", client_scenario, {"gv_netConnectAddress": f"127.0.0.1:{port}"})
        for process in (client, host):
            process.wait(_TIMEOUT_SECONDS)
    problems = []
    for process in (host, client):
        problems += process.scenario_problems() + problem_lines(process.name, process.text(), _ALLOWED_IDS_OF.get(game, frozenset()))
    return report("hub-match-session", problems, [host.log, client.log], f"the client of the {game} match received what the host sent")


class HubMatchSessionCommand(Command):
    name = "hub-match-session"
    help = "허브 판 넷 2 프로세스 — 호스트 · 클라이언트를 띄워 배틀로얄 자기장 · 메카 아레나 · 비대칭 호러 스냅샷 · 격투 롤백 · 공격로 대전 · 구역 생존 명령 · 협동 수집 음성 · 초원 마을 협동 자리 · 레이드 판 · 숨은 역할의 가린 판이 건너가는지 본다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("game", choices=tuple(_ITEM_OF), help="돌릴 허브 미니게임")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run(args.game, args.preset)
