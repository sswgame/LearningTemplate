"""
페어드 애니메이션 복제의 실제 세션 확인 — 전용 서버와 클라이언트를 한 기계에서 두 프로세스로 띄워 세션 사건 로그를 맞댄다(ctest `Net.pairedAnimation.run`).

  py -3 -m Scripts paired-animation-session run --preset Ninja-Release
  py -3 -m Scripts paired-animation-session compare <서버 로그> <클라이언트 로그>   # 다른 기계에서 띄운 두 로그를 맞댄다

씬(`dev/common/maps/motion/paired_anim_net.scene.xml`)의 서버는 기사 둘의 세션을 끝날 때마다 다시 시작한다. 클라이언트는 서버가 도는 도중에 붙으므로 첫 세션은 늦은 참가로 받는다.
클라이언트는 시나리오(`net_pair/paired_animation_client`)로 뜬다 — 복원한 세션 수와 거절 0 을 클라이언트 안에서 단언하고 끝나면, 실행기가 서버를 닫고 두 로그를 맞댄다.
사건 줄은 id 가 사건 이름이고 본문이 JSON(`session` · `anchor` · `distance`)이다(`NetPairedAnimationMessage::formatEventLine`).
틀린 것: (1) 클라이언트가 이어 받은 (세션, 앵커 시각) 을 서버가 보낸 적이 없음, (2) 처음 받은 세션 뒤로 서버가 시작한 세션이 빠짐, (3) 다음 세션을 받았는데 앞 세션의 끝을 받지 못함,
(4) 클라이언트가 서버보다 둘 이상 앞에서 멈춤, (5) 이어 받은 세션이 `_MIN_RESTORED` 보다 적음,
(6) 이어 받은 때의 두 배우 사이 거리가 서버의 것과 `_DISTANCE_TOLERANCE` 넘게 다름, (7) 서버가 잰 거리가 0(두 배우를 재지 못했다). 서버가 끝나는 순간의 마지막 세션 하나는 길 위에 있을 수 있어 묻지 않는다.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from pathlib import Path

from common.script_command import Command, ScriptContext
from common.key_tables import PairedAnimationEventLineKey
from common.run_process import ExitCode
from common.app_run import payloads, read_log
from network_sessions.process_session import DEFAULT_PRESET, PAIR_SCENARIO_FOLDER, MultiProcessSession, pair_problems, report
from network_sessions.network_test_items import CtestItem

_CLIENT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/paired_animation_client.scenario.xml"
_RUN_ITEM = CtestItem(("paired-animation-session", "run"), 480, (_CLIENT_SCENARIO,))
CTEST_ITEMS = (_RUN_ITEM,)

_LOG_ID_PREFIX = "PairedAnimationReplication."
_SCENE = "dev/common/maps/motion/paired_anim_net.scene.xml"
_SERVER_TICKS = 1800  # 클라이언트 시나리오가 끝나지 않을 때 서버가 스스로 끝나는 틱 수(30 틱/초 기준 시뮬레이션 60 초 — 세션 하나가 1.7 초라 시나리오가 기다리는 넷은 10 초 안이다)
_DISTANCE_TOLERANCE = 0.05   # m
_MIN_RESTORED = 3     # 늦은 참가 하나와 처음부터 끝까지 받은 세션 둘


@dataclass
class CompareResult:
    restored: int = 0
    problems: list[str] = field(default_factory=list)


def _read_events(text: str, event: str) -> list[tuple[int, float]]:
    """사건 @p event 줄의 (세션, 앵커 시각)."""
    return [(line[PairedAnimationEventLineKey.session], line[PairedAnimationEventLineKey.anchor]) for line in payloads(text, _LOG_ID_PREFIX + event)]


def _read_distances(text: str, event: str) -> dict[int, float]:
    """사건 @p event 줄의 세션 → 두 배우 사이 거리(m)."""
    return {line[PairedAnimationEventLineKey.session]: line[PairedAnimationEventLineKey.distance] for line in payloads(text, _LOG_ID_PREFIX + event)}


def compare_logs(server_text: str, client_text: str) -> CompareResult:
    """서버 로그와 클라이언트 로그를 맞댄다. 규칙은 파일 머리말을 본다."""
    list_start = _read_events(server_text, "ServerStart")
    set_sent = {*list_start, *_read_events(server_text, "ServerJoin")}
    list_restored = _read_events(client_text, "ClientRestore")
    set_restored = {session for session, _ in list_restored}
    map_server_distance = {**_read_distances(server_text, "ServerStart"), **_read_distances(server_text, "ServerJoin")}
    set_ended = {session for session, _ in _read_events(client_text, "ClientEnd")}
    result = CompareResult(len(set_restored))
    if len(set_restored) < _MIN_RESTORED:
        result.problems.append(f"the client restored {len(set_restored)} session(s), expected at least {_MIN_RESTORED}")
    result.problems += [f"client restored session {session} at anchor {anchor} that the server never sent" for session, anchor in list_restored if (session, anchor) not in set_sent]
    result.problems += [f"the server measured no distance between the two actors of session {session}" for session, distance in map_server_distance.items() if distance <= 0.0]
    for session, distance in _read_distances(client_text, "ClientRestore").items():
        server_distance = map_server_distance.get(session, distance)   # 서버가 보낸 적 없는 세션은 위에서 틀린 것으로 적었다
        if abs(distance - server_distance) > _DISTANCE_TOLERANCE:
            result.problems.append(f"the actors of session {session} stand {distance:g} m apart on the client but {server_distance:g} m on the server")
    if not set_restored:
        return result
    first, last = min(set_restored), max(set_restored)
    result.problems += [f"the client never restored session {session} that the server started" for session, _ in list_start if first < session < last and session not in set_restored]
    result.problems += [f"the client never ended session {session}" for session in sorted(set_restored - set_ended) if session < last]
    server_last = max((session for session, _ in list_start), default=0)
    if last < server_last - 1:
        result.problems.append(f"client stopped at session {last} but the server reached {server_last}")
    return result


def _report(result: CompareResult, logs: list[Path]) -> int:
    return report("paired-animation-session", result.problems, logs, f"{result.restored} sessions restored at the time the server sent")


def _run(preset: str) -> int:
    with MultiProcessSession("paired-animation-session", preset, "PairedAnimationNetPair", budget_seconds=_RUN_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        pair = group.run_server_client_pair(*list_exe, _SCENE, _SERVER_TICKS, _CLIENT_SCENARIO)
    if pair is None:
        return int(ExitCode.FAILURE)
    server, client = pair
    result = compare_logs(server.text(), client.text())
    result.problems += pair_problems(server, client)
    return _report(result, [server.log, client.log])


class PairedAnimationSessionCommand(Command):
    name = "paired-animation-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        sub = parser.add_subparsers(dest="mode", required=True)
        run_parser = sub.add_parser("run", help="서버와 클라이언트를 띄워 세션 사건을 맞댄다")
        run_parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 Server · App 을 쓴다)")
        compare_parser = sub.add_parser("compare", help="이미 있는 서버 · 클라이언트 로그를 맞댄다")
        compare_parser.add_argument("server_log", type=Path)
        compare_parser.add_argument("client_log", type=Path)

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.mode == "compare":
            return _report(compare_logs(read_log(args.server_log), read_log(args.client_log)), [args.server_log, args.client_log])
        return _run(args.preset)
