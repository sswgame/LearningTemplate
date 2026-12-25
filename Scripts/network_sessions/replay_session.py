"""
전용 서버의 명령줄 리플레이 확인 — 서버 하나를 다섯 번 차례로 띄워 `-replayRecord` · `-replay` 의 결과가 종료 코드로 나오는지 본다(ctest `Net.replay.run`).

  py -3 -m Scripts replay-session run --preset Ninja-Release   # Linux 서버 장비는 `linux-verify server` 가 Linux-Release-Server 로 부른다

| 실행 | 종료 코드 | 함께 보는 로그 id |
| --- | --- | --- |
| `record` : 첫 씬부터 `REPLAY_RECORD_TICKS` 틱을 기록 | 0 | `ReplaySubsystem.LaunchRecordWritten` |
| `play` : 그 기록을 끝까지 재생(틱마다 상태 해시를 견준다) | 0 | |
| `cut` : 끝을 자른 사본을 재생 | 11 | `ReplaySubsystem.LaunchPlayRefused` |
| `quit` : 틱 수 없이 기록하다가 표준 입력 `quit` 로 끝냄 | 0 | `ReplaySubsystem.LaunchRecordWritten` |
| `unwritable` : 같은 길로 쓸 수 없는 경로에 기록 | 10 | `ReplaySubsystem.LaunchRecordNotWritten` |

끝 두 줄은 게임이 내려가는 중에 쓰는 길이다(`quit` 이 통과해야 `unwritable` 의 10 이 쓰기 실패다). 호스트가 종료 코드를 그 앞에 읽어, 기록 파일이 없는데 0 으로 끝난 적이 있다.
"""

from __future__ import annotations

import argparse
from pathlib import Path
from typing import Sequence

from common import app_arguments
from common.app_exit_codes import AppExitCode
from common.exit_code import ExitCode
from common.script_command import Command, ScriptContext
from network_sessions.network_test_items import CtestItem
from network_sessions.process_session import DEFAULT_PRESET, SESSION_SCENARIO_SECONDS, MultiProcessSession, report

_RUN_ITEM = CtestItem(("replay-session", "run"), 480)
CTEST_ITEMS = (_RUN_ITEM,)

#: 기록할 틱 수(`-replayRecordTicks`) — 키 간격(60 틱)을 세 번 넘겨 탐색 키 · 프레임 dt · 상태 해시가 모두 담긴다. 배포 App 확인(`shipping-check`)도 쓴다.
REPLAY_RECORD_TICKS = 180
_CUT_BYTES = 5
_RECORD_STARTED_ID = "ReplaySubsystem.LaunchRecordStarted"
_RECORD_WRITTEN_ID = "ReplaySubsystem.LaunchRecordWritten"


def cut_replay_end(data: bytes) -> bytes:
    """끝 표시(표 · 덩이 수 · CRC 12 바이트)의 가운데를 자른다."""
    return bytes(data[:-_CUT_BYTES])


def find_replay_problems(group: MultiProcessSession, server_command: Sequence[str | Path]) -> list[str]:
    """@p server_command 로 서버를 다섯 번 띄운다(파일 머리의 표). 어긋난 것마다 한 줄이고, 기록 파일이 없으면 나머지 실행을 하지 않는다."""
    replay_path = group.out_dir / "server.swreplay"
    cut_path = group.out_dir / "server.cut.swreplay"
    problems: list[str] = []

    def run_server(name: str, list_argument: list[str], expected_code: int, expected_id: str = "", quit_after_id: str = "") -> None:
        server = group.start(name, [*server_command, *list_argument], stdin=bool(quit_after_id))
        if quit_after_id:
            if not server.wait_for_log(quit_after_id, SESSION_SCENARIO_SECONDS):
                problems.append(f"{name} logged no {quit_after_id} line (log: {server.log})")
            server.stop()
        else:
            server.stop_requested = True   # 스스로 끝나는 실행이다 — 다음 실행이 그 끝남을 죽은 상대로 보지 않게
            server.wait(SESSION_SCENARIO_SECONDS)
        if server.return_code != expected_code:
            problems.append(f"{name} exited with code {server.return_code}, expected {expected_code} (log: {server.log})")
        if expected_id and server.count_log(expected_id) == 0:
            problems.append(f"{name} logged no {expected_id} line (log: {server.log})")

    run_server("record", [app_arguments.option("replayRecord", replay_path), app_arguments.option("replayRecordTicks", REPLAY_RECORD_TICKS)],
               AppExitCode.Passed, _RECORD_WRITTEN_ID)
    if not replay_path.is_file():
        return [*problems, f"{replay_path} was not written"]
    run_server("play", [app_arguments.option("replay", replay_path), app_arguments.flag("replayExit")], AppExitCode.Passed)
    cut_path.write_bytes(cut_replay_end(replay_path.read_bytes()))
    run_server("cut", [app_arguments.option("replay", cut_path), app_arguments.flag("replayExit")], AppExitCode.LoadError, "ReplaySubsystem.LaunchPlayRefused")
    run_server("quit", [app_arguments.option("replayRecord", group.out_dir / "server.quit.swreplay")], AppExitCode.Passed, _RECORD_WRITTEN_ID, _RECORD_STARTED_ID)
    # 보통 파일의 자식은 어느 플랫폼 · 권한(root 포함)에서도 만들 수 없다.
    run_server("unwritable", [app_arguments.option("replayRecord", replay_path / "child.swreplay")], AppExitCode.Failed, "ReplaySubsystem.LaunchRecordNotWritten", _RECORD_STARTED_ID)
    return problems


def _run(preset: str) -> int:
    with MultiProcessSession("replay-session", preset, "ReplayServer", clean=True, budget_seconds=_RUN_ITEM.session_seconds) as group:
        list_exe = group.require("Server")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        problems = find_replay_problems(group, list_exe)
    return report("replay-session", problems, [group.out_dir], "the server recorded, replayed and reported every replay failure in its exit code")


class ReplaySessionCommand(Command):
    name = "replay-session"
    help = "전용 서버의 명령줄 리플레이 확인 — 기록 · 재생 · 잘린 기록 · 쓸 수 없는 경로를 차례로 띄워 종료 코드를 본다(run)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="서버를 다섯 번 띄워 종료 코드와 로그 id 를 본다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 Server 를 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run(args.preset)
