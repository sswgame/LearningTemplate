"""
칠하기 숨바꼭질 2 인 실행(ctest `Net.hideSeek.run`) — `dev/game/maps/gameplay/hide_seek` 의 판(GamePaint)을 리슨 호스트(0 번 자리)와 클라이언트(1 번 자리) 두 프로세스로 띄워,
클라이언트의 입력이 서버 몸을 움직이고 서버의 몸 · 붓칠이 클라이언트에 닿는지 본다.

  py -3 -m Scripts hide-seek-session run --preset Ninja-Release

값(두 몸의 자리 · 붓칠 수)은 두 시나리오(`net_pair/hide_seek_host` · `hide_seek_client`)가 감시 값으로 판정하고, 여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다.
두 프로세스는 프레임 장벽으로 같은 시뮬레이션 시각을 돈다(App 둘이라 전속).
"""

from __future__ import annotations

import argparse
import socket

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.log_lines import problem_lines
from network_sessions.process_session import DEFAULT_PRESET, PAIR_SCENARIO_FOLDER, SESSION_SCENARIO_SECONDS, MultiProcessSession, report
from common.http_server import free_port
from network_sessions.network_test_items import CtestItem

_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hide_seek_host.scenario.xml"
_CLIENT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hide_seek_client.scenario.xml"

_RUN_ITEM = CtestItem(("hide-seek-session", "run"), 600, (_HOST_SCENARIO, _CLIENT_SCENARIO))
CTEST_ITEMS = (_RUN_ITEM,)


def _run(preset: str) -> int:
    with MultiProcessSession("hide-seek-session", preset, "HideSeekPairRun", budget_seconds=_RUN_ITEM.session_seconds, frame_barrier_paced=False) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        common = {"gv_firstScene": "dev/game/maps/gameplay/hide_seek.scene.xml"}
        host = group.start_scenario("host", list_exe[0], _HOST_SCENARIO, {**common, "gv_netListenPort": port, "gv_userSettingsFile": group.out_dir / "host.usersettings.json"})
        client = group.start_scenario("client", list_exe[0], _CLIENT_SCENARIO,
                                      {**common, "gv_netConnectAddress": f"127.0.0.1:{port}", "gv_userSettingsFile": group.out_dir / "client.usersettings.json"})
        for process in (client, host):
            process.wait(SESSION_SCENARIO_SECONDS)
    problems = []
    for process in (host, client):
        problems += process.scenario_problems() + problem_lines(process.name, process.text())
    return report("hide-seek-session", problems, [host.log, client.log], "the client moved and painted its own body on the server and saw the host body move")


class HideSeekSessionCommand(Command):
    name = "hide-seek-session"
    help = "칠하기 숨바꼭질 2 인 — dev/game/maps/gameplay/hide_seek 를 호스트 · 클라이언트 두 프로세스로 띄워 입력 · 몸 · 붓칠 복제를 본다(run)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="호스트와 클라이언트를 띄워 판정한다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run(args.preset)
