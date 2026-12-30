"""
Scripts/network_sessions/game_sessions.py

온라인 서비스 없이 게임 프로세스만 띄우는 세션 명령 — 복제 맞대기(파괴 · 페어드 애니메이션), 호스트 · 클라이언트 두 프로세스 판(숨바꼭질 · 허브 판 · 락스텝), 혼자 도는 실행(로컬 저장 변조 · 리플레이 · 텔레메트리).
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import threading
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Sequence

from common import app_run
from common.app_run import QuietRequestHandler, count_id, free_port, make_server, payloads, problem_lines, read_log, read_request_body, serve_in_background
from common.key_tables import AppExitCode, CrashReportManifestKey, CrashReportsSentKey, DestructionHashLineKey, PairedAnimationEventLineKey, read_script_time_limit
from common.project_constants import ENV_SW_USER_DATA_ROOT
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from network_sessions.process_session import (ChildProcess, CtestItem, DEFAULT_PRESET, Launch, MultiProcessSession, NET_LISTENING_ID, PAIR_SCENARIO_FOLDER,
                                              SESSION_EVENT_SECONDS, SESSION_SCENARIO_SECONDS, finish_session, pair_problems, report)


# ------------------------------------------------------------------------------
# 파괴 복제의 실제 세션 확인(`DestructionSessionCommand`)
# ------------------------------------------------------------------------------
_DESTRUCTION_ITEM = CtestItem(("destruction-session", "run"), 480)
_LATE_JOIN_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/destruction_late_join.scenario.xml"
_LATE_JOIN_ITEM = CtestItem(("destruction-session", "late_join"), 600, (_LATE_JOIN_SCENARIO,))

_HASH_LOG_ID = "DestructionNetSession.HashLine"
_DESTRUCTION_SCENE = "dev/game/maps/simulation/destruction_net.scene.xml"
_CLIENT_DAMAGED_LOG_ID = "SceneInspect.ObjectDamaged"   # 클라이언트 시나리오가 자기 벽만 때렸다
_SERVER_DAMAGE_LINE = "object.damage BrickWall 1.5 1.5 0 200 0.6"   # 클라이언트가 때린 자리(시나리오)와 다른 자리라야 같은 사건 수의 해시가 갈린다
# 서버가 이 틱 수를 돈 뒤 끝난다(30 틱/초 기준 시뮬레이션 60 초). 클라이언트를 시나리오로 띄운 짝(페어드 애니메이션)에서는 시나리오가 끝나지 않을 때 서버가 스스로 끝나는 마감이다
# (세션 하나가 1.7 초라 시나리오가 기다리는 넷은 10 초 안이다).
_SERVER_TICKS = 1800


@dataclass
class HashRecords:
    """한쪽 로그의 해시 기록 — `(번호, 사건 수) → (해시, 이름)`."""

    by_key: dict[tuple[int, int], tuple[str, str]] = field(default_factory=dict)
    conflicting_keys: list[tuple[int, int]] = field(default_factory=list)
    ended_at: dict[int, int] = field(default_factory=dict)  # 번호 → 끝 줄의 사건 수(복구하면 앞선 수보다 작을 수 있다)


def _parse_hash_log(text: str, side: str) -> HashRecords:
    """`side` 줄만 읽는다. 같은 (번호, 사건 수) 가 다른 해시로 두 번 나오면 그 쪽 로그가 스스로 어긋난 것이라 따로 모은다."""
    records = HashRecords()
    for line in payloads(text, _HASH_LOG_ID):
        if line[DestructionHashLineKey.side] != side:
            continue
        key = (line[DestructionHashLineKey.netID], line[DestructionHashLineKey.events])
        previous = records.by_key.get(key)
        if previous is not None and previous[0] != line[DestructionHashLineKey.hash]:
            records.conflicting_keys.append(key)
        records.by_key[key] = (line[DestructionHashLineKey.hash], line[DestructionHashLineKey.name])
        records.ended_at[key[0]] = key[1]
    return records


def _last_event_counts(records: HashRecords) -> dict[int, int]:
    """번호마다 마지막(가장 큰) 사건 수."""
    last: dict[int, int] = {}
    for net_id, events in records.by_key:
        last[net_id] = max(last.get(net_id, -1), events)
    return last


@dataclass
class CompareResult:
    """서버 · 클라이언트 로그를 맞댄 결과 — 맞은 수(파괴는 두 쪽이 같은 해시를 남긴 (번호, 사건 수), 페어드 애니메이션은 이어 받은 세션)와 틀린 것."""

    matched: int = 0
    problems: list[str] = field(default_factory=list)


def compare_destruction_logs(server_text: str, client_text: str) -> CompareResult:
    """서버 로그와 클라이언트 로그를 맞댄다. 규칙은 `DestructionSessionCommand` 머리말을 본다."""
    server = _parse_hash_log(server_text, "server")
    client = _parse_hash_log(client_text, "client")
    result = CompareResult()
    for name, records in (("server", server), ("client", client)):
        result.problems += [f"{name} log repeats id={key[0]} events={key[1]} with different hashes" for key in records.conflicting_keys]
    server_last = _last_event_counts(server)
    client_last = _last_event_counts(client)
    for key in sorted(client.by_key):
        client_hash, name = client.by_key[key]
        server_entry = server.by_key.get(key)
        if server_entry is None:
            if key[1] > server_last.get(key[0], -1):
                result.problems.append(f"client has id={key[0]} events={key[1]} ({name}) that the server never reached (last {server_last.get(key[0], 'none')})")
        elif server_entry[0] != client_hash:
            result.problems.append(f"hash mismatch id={key[0]} events={key[1]} ({name}): server {server_entry[0]} client {client_hash}")
        else:
            result.matched += 1
    for net_id, events in sorted(client_last.items()):
        if net_id in server_last and events < server_last[net_id]:
            result.problems.append(f"client stopped at events={events} of id={net_id} but the server reached {server_last[net_id]}")
    if result.matched == 0:
        result.problems.append("no (id, events) pair was logged by both sides - nothing was compared")
    return result


def find_unreached_problems(server_text: str, client_text: str, server_floor_text: str) -> list[str]:
    """번호마다 클라이언트가 끝난 상태가 서버를 따라왔는지. 어긋났던 사이의 줄은 보지 않는다.

    서버의 마지막 줄까지 따라오기를 요구하지 않는다 — 클라이언트가 시나리오를 마친 뒤에도 서버의 벽은 무너지는 중이라 사건이 더 난다.
    그 대신 `server_floor_text`(클라이언트가 도는 동안 뜬 서버 로그)의 사건 수에는 닿아야 한다."""
    server, client = _parse_hash_log(server_text, "server"), _parse_hash_log(client_text, "client")
    floor = _parse_hash_log(server_floor_text, "server").ended_at
    problems = [] if server.by_key else ["the server logged no structure hash - nothing broke"]
    for net_id, server_events in sorted(server.ended_at.items()):
        name = server.by_key[(net_id, server_events)][1]
        label = f"id={net_id} ({name})"
        if net_id not in client.ended_at:
            problems.append(f"{label} broke on the server (events={server_events}) but the client has nothing")
            continue
        client_events = client.ended_at[net_id]
        if client_events > server_events:
            problems.append(f"{label} ended at events={client_events} on the client but the server only reached {server_events}")
            continue
        if client_events < floor.get(net_id, 0):
            problems.append(f"{label} stopped at events={client_events} on the client but the server was already at {floor[net_id]} while it ran")
            continue
        # 서버는 한 갱신의 사건 여럿을 한 줄로 남긴다 — 클라이언트가 그 사이에서 끝났으면 둘 다 남긴 가장 큰 사건 수에서 견준다.
        common = max((events for one, events in client.by_key if one == net_id and events <= client_events and (one, events) in server.by_key), default=None)
        if common is None:
            problems.append(f"{label} has no event count that both sides logged - nothing was compared")
            continue
        client_hash, server_hash = client.by_key[(net_id, common)][0], server.by_key[(net_id, common)][0]
        if client_hash != server_hash:
            problems.append(f"{label} has hash {client_hash} at events={common} on the client but the server had {server_hash} there")
    return problems


def _report_destruction(result: CompareResult, logs: list[Path]) -> int:
    return report("destruction-session", result.problems, logs, f"{result.matched} (id, events) pairs matched between server and client")


def _run_compared_pair(command: str, preset: str, session_name: str, item: CtestItem, scene: str,
                       compare: Callable[[str, str], CompareResult], report_result: Callable[[CompareResult, list[Path]], int], client_scenario: str = "") -> int:
    """서버 · 클라이언트 짝을 @p scene 으로 띄워 두 로그를 @p compare 로 맞대고 @p report_result 로 맺는다(파괴 · 페어드 애니메이션의 `run`).
    @p client_scenario 를 주면 클라이언트는 그 시나리오로 뜬다(`run_server_client_pair`)."""
    with MultiProcessSession(command, preset, session_name, budget_seconds=item.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        pair = group.run_server_client_pair(*list_exe, scene, _SERVER_TICKS, client_scenario)
    if pair is None:
        return int(ExitCode.FAILURE)
    server, client = pair
    result = compare(server.text(), client.text())
    result.problems += pair_problems(server, client)
    return report_result(result, [server.log, client.log])


def _run_late_join(preset: str) -> int:
    problems: list[str] = []
    with MultiProcessSession("destruction-session", preset, "DestructionLateJoin", budget_seconds=_LATE_JOIN_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        server = group.start("server", [list_exe[0], *app_run.variables({"gv_firstScene": _DESTRUCTION_SCENE, "gv_netListenPort": port})])
        if not server.wait_for_log(NET_LISTENING_ID, SESSION_EVENT_SECONDS):
            return group.fail(f"the server never opened its port (log: {server.log})")
        if not server.wait_for_log(_HASH_LOG_ID, SESSION_EVENT_SECONDS):
            return group.fail(f"nothing broke on the server before the client joined (log: {server.log})")
        client = group.start_scenario("client", list_exe[1], _LATE_JOIN_SCENARIO, {"gv_netConnectAddress": f"127.0.0.1:{port}"})
        if client.wait_for_log(_CLIENT_DAMAGED_LOG_ID, SESSION_SCENARIO_SECONDS):
            server.send_if_running(_SERVER_DAMAGE_LINE)
        else:
            problems.append("the client never damaged its own wall")
        server_floor_text = server.text()  # 어긋남을 풀려고 스냅숏을 다시 받기 전의 서버 — 클라이언트는 이 상태를 지나 끝나야 한다
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    problems += find_unreached_problems(server.text(), client.text(), server_floor_text)
    return finish_session("destruction-session", [server], [client], problems, "late join by snapshot -> client drifts -> hash mismatch -> snapshot -> same structure as the server")


class DestructionSessionCommand(Command):
    """
    파괴 복제의 실제 세션 확인 — 전용 서버와 클라이언트를 한 기계에서 두 프로세스로 띄워 구조 해시 로그를 맞댄다(ctest `Net.destruction.run` · `.late_join`).

      py -3 -m Scripts destruction-session run --preset Ninja-Release
      py -3 -m Scripts destruction-session late_join --preset Ninja-Release   # 구조가 부서진 뒤에 붙는 클라이언트 → 한쪽만 때려 어긋남 → 스냅숏으로 복구
      py -3 -m Scripts destruction-session compare <서버 로그> <클라이언트 로그>   # 다른 기계(다른 컴파일러 · 플랫폼)에서 띄운 두 로그를 맞댄다

    해시 로그 한 줄은 id 가 `DestructionNetSession.HashLine` 이고 본문이 JSON(`side` · `netID` · `events` · `hash` · `name`)이다(`DestructionNetSession::recordChangedHashes`).
    같은 그래프에 같은 사건을 같은 순서로 적용하면 같은 해시이므로, 서버와 클라이언트가 같은 (번호, 사건 수) 에서 같은 해시를 남겨야 한다.
    줄은 갱신마다 하나다 — 서버는 한 틱에 난 사건 여럿을 모두 적용한 뒤 한 줄을 남기고, 클라이언트는 그 사건들을 패킷 · 프레임이 가른 만큼 나눠 적용한다. 그래서 한쪽에만 있는 중간 사건 수는 틀린 것이 아니다.
    틀린 것: (1) 같은 (번호, 사건 수) 의 해시가 다름, (2) 클라이언트가 서버가 낸 적 없는 사건을 적용함(그 번호의 서버 마지막 사건 수를 넘거나 서버에 없는 번호), (3) 클라이언트가 아는 번호의 마지막 상태가 서버와 다름
    (서버의 마지막 사건 수에 닿지 않았다), (4) 맞댄 쌍이 하나도 없음.
    `late_join` 은 클라이언트를 일부러 어긋나게 하므로 중간 줄을 맞대지 않고 번호마다 클라이언트가 끝난 상태만 본다(서버가 벽을 맞은 때의 사건 수에 닿았고, 둘 다 남긴 가장 큰 사건 수의 해시가 같다). 스냅숏 · 어긋남의 수는 시나리오가 감시 값으로 본다.
    """

    name = "destruction-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        sub = parser.add_subparsers(dest="mode", required=True)
        run_parser = sub.add_parser("run", help="서버와 클라이언트를 띄워 해시를 맞댄다")
        run_parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 Server · App 을 쓴다)")
        late_parser = sub.add_parser("late_join", help="구조가 부서진 서버에 늦게 붙은 클라이언트의 스냅숏과 해시 복구를 본다")
        late_parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 Server · App 을 쓴다)")
        compare_parser = sub.add_parser("compare", help="이미 있는 서버 · 클라이언트 로그를 맞댄다")
        compare_parser.add_argument("server_log", type=Path)
        compare_parser.add_argument("client_log", type=Path)

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.mode == "compare":
            return _report_destruction(compare_destruction_logs(read_log(args.server_log), read_log(args.client_log)), [args.server_log, args.client_log])
        if args.mode == "late_join":
            return _run_late_join(args.preset)
        return _run_compared_pair(self.name, args.preset, "DestructionNetPair", _DESTRUCTION_ITEM, _DESTRUCTION_SCENE, compare_destruction_logs, _report_destruction)


# ------------------------------------------------------------------------------
# 페어드 애니메이션 복제의 실제 세션 확인(`PairedAnimationSessionCommand`)
# ------------------------------------------------------------------------------
_PAIRED_ANIMATION_CLIENT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/paired_animation_client.scenario.xml"
_PAIRED_ANIMATION_ITEM = CtestItem(("paired-animation-session", "run"), 480, (_PAIRED_ANIMATION_CLIENT_SCENARIO,))

_LOG_ID_PREFIX = "PairedAnimationReplication."
_PAIRED_ANIMATION_SCENE = "dev/common/maps/motion/paired_anim_net.scene.xml"
_DISTANCE_TOLERANCE = 0.05   # m
_MIN_RESTORED = 3     # 늦은 참가 하나와 처음부터 끝까지 받은 세션 둘


def _read_events(text: str, event: str) -> list[tuple[int, float]]:
    """사건 @p event 줄의 (세션, 앵커 시각)."""
    return [(line[PairedAnimationEventLineKey.session], line[PairedAnimationEventLineKey.anchor]) for line in payloads(text, _LOG_ID_PREFIX + event)]


def _read_distances(text: str, event: str) -> dict[int, float]:
    """사건 @p event 줄의 세션 → 두 배우 사이 거리(m)."""
    return {line[PairedAnimationEventLineKey.session]: line[PairedAnimationEventLineKey.distance] for line in payloads(text, _LOG_ID_PREFIX + event)}


def compare_paired_animation_logs(server_text: str, client_text: str) -> CompareResult:
    """서버 로그와 클라이언트 로그를 맞댄다. 규칙은 `PairedAnimationSessionCommand` 머리말을 본다."""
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


def _report_paired_animation(result: CompareResult, logs: list[Path]) -> int:
    return report("paired-animation-session", result.problems, logs, f"{result.matched} sessions restored at the time the server sent")


class PairedAnimationSessionCommand(Command):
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
            return _report_paired_animation(compare_paired_animation_logs(read_log(args.server_log), read_log(args.client_log)), [args.server_log, args.client_log])
        return _run_compared_pair(self.name, args.preset, "PairedAnimationNetPair", _PAIRED_ANIMATION_ITEM, _PAIRED_ANIMATION_SCENE, compare_paired_animation_logs, _report_paired_animation,
                                  _PAIRED_ANIMATION_CLIENT_SCENARIO)


# ------------------------------------------------------------------------------
# 칠하기 숨바꼭질 2 인 실행(`HideSeekSessionCommand`)
# ------------------------------------------------------------------------------
_HIDE_SEEK_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hide_seek_host.scenario.xml"
_HIDE_SEEK_CLIENT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hide_seek_client.scenario.xml"

_HIDE_SEEK_ITEM = CtestItem(("hide-seek-session", "run"), 600, (_HIDE_SEEK_HOST_SCENARIO, _HIDE_SEEK_CLIENT_SCENARIO))


def _run_scene_pair(command: str, preset: str, session_name: str, item: CtestItem, scene: str, success: str) -> int:
    """씬 하나를 리슨 호스트와 클라이언트로 띄운다. 항목의 시나리오는 호스트 · 클라이언트 차례다."""
    host_scenario, client_scenario = item.scenarios
    with MultiProcessSession(command, preset, session_name, budget_seconds=item.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        common = {"gv_firstScene": scene}
        host, client = group.start_together(group.make_scenario_launch("host", list_exe[0], host_scenario, {**common, "gv_netListenPort": port}),
                                            group.make_scenario_launch("client", list_exe[0], client_scenario, {**common, "gv_netConnectAddress": f"127.0.0.1:{port}"}))
        for process in (client, host):
            process.wait(SESSION_SCENARIO_SECONDS)
    problems = []
    for process in (host, client):
        problems += process.scenario_problems() + problem_lines(process.name, process.text())
    return report(command, problems, [host.log, client.log], success)


class HideSeekSessionCommand(Command):
    """
    칠하기 숨바꼭질 2 인 실행(ctest `Net.hideSeek.run`) — `dev/game/maps/gameplay/hide_seek` 의 판(GamePaint)을 리슨 호스트(0 번 자리)와 클라이언트(1 번 자리) 두 프로세스로 띄워,
    클라이언트의 입력이 서버 몸을 움직이고 서버의 몸 · 붓칠이 클라이언트에 닿는지 본다.

      py -3 -m Scripts hide-seek-session run --preset Ninja-Release

    값(두 몸의 자리 · 붓칠 수)은 두 시나리오(`net_pair/hide_seek_host` · `hide_seek_client`)가 감시 값으로 판정하고, 여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다.
    두 프로세스는 프레임 장벽으로 같은 시뮬레이션 시각을 전속으로 돈다.
    """

    name = "hide-seek-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="호스트와 클라이언트를 띄워 판정한다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_scene_pair(self.name, args.preset, "HideSeekPairRun", _HIDE_SEEK_ITEM, "dev/game/maps/gameplay/hide_seek.scene.xml",
                               "the client moved and painted its own body on the server and saw the host body move")


# ------------------------------------------------------------------------------
# 길드 협동 보스의 서버 판정 2 인 실행(`SquadGuildSessionCommand`)
# ------------------------------------------------------------------------------
_SQUAD_GUILD_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/squad_guild_host.scenario.xml"
_SQUAD_GUILD_CLIENT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/squad_guild_client.scenario.xml"

_SQUAD_GUILD_ITEM = CtestItem(("squad-guild-session", "run"), 600, (_SQUAD_GUILD_HOST_SCENARIO, _SQUAD_GUILD_CLIENT_SCENARIO))


class SquadGuildSessionCommand(Command):
    """
    길드 협동 보스의 서버 판정 2 인 실행(ctest `Net.squadGuild.run`) — `dev/game/maps/gameplay/squad_battle` 을 리슨 호스트와 클라이언트 두 프로세스로 띄워,
    서버가 클라이언트의 버튼 기록으로 판을 다시 돌려 피해 · 순위 · 남은 입장을 정하는지 본다.

      py -3 -m Scripts squad-guild-session run --preset Ninja-Release

    값(순위 · 가장 좋은 피해 · 남은 입장)은 두 시나리오(`net_pair/squad_guild_host` · `squad_guild_client`)가 감시 값으로 판정하고, 여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다.
    """

    name = "squad-guild-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="호스트와 클라이언트를 띄워 판정한다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_scene_pair(self.name, args.preset, "SquadGuildPairRun", _SQUAD_GUILD_ITEM, "dev/game/maps/gameplay/squad_battle.scene.xml",
                               "the server replayed the client's buttons and ranked its guild boss damage")


# ------------------------------------------------------------------------------
# 허브 판 상태 넷 메시지 2 프로세스 실행(`HubMatchSessionCommand`)
# ------------------------------------------------------------------------------
_HUB_MATCH_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hub_match_host.scenario.xml"
_FIGHTING_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/hub_match_fighting_host.scenario.xml"


#: 게임(= 허브 미니게임 이름) → 클라이언트 시나리오.
_CLIENT_SCENARIO_OF = {game: f"{PAIR_SCENARIO_FOLDER}/hub_match_{file_name}_client.scenario.xml" for game, file_name in (
    ("mecharena", "mech_arena"), ("asymmetrichorror", "asymmetric_horror"), ("battleroyale", "battle_royale"), ("fighting", "fighting"),
    ("seavoyage", "sea_voyage"), ("lanebattle", "lane_battle"), ("areasurvival", "area_survival"), ("coopscavenger", "coop_scavenger"),
    ("meadowvillage", "meadow_village"), ("emberkeep", "ember_keep"), ("hiddenrole", "hidden_role"))}


#: 게임 → 호스트 시나리오. 상태 알림 넷은 호스트 하나를 같이 쓰고, 격투(롤백 걸음) · 공격로 대전 · 구역 생존(원격 명령) · 협동 수집(음성) · 숨은 역할(역할 가림 · 회의)은 보는 값이 달라 호스트가 따로 있다.
_HOST_OF = {"mecharena": _HUB_MATCH_HOST_SCENARIO, "asymmetrichorror": _HUB_MATCH_HOST_SCENARIO, "battleroyale": _HUB_MATCH_HOST_SCENARIO, "fighting": _FIGHTING_HOST_SCENARIO,
            "seavoyage": _HUB_MATCH_HOST_SCENARIO, "lanebattle": f"{PAIR_SCENARIO_FOLDER}/hub_match_lane_battle_host.scenario.xml",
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


def _run_hub_match(game: str, preset: str) -> int:
    item = _ITEM_OF[game]
    host_scenario, client_scenario = _HOST_OF[game], _CLIENT_SCENARIO_OF[game]
    with MultiProcessSession("hub-match-session", preset, f"HubMatch_{game}", budget_seconds=item.session_seconds,
                             frame_barrier=True) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        manual_roles = _MANUAL_ROLES_OF.get(game, ())

        def make_launch(role: str, scenario: str, link: dict[str, object]) -> Launch:
            return group.make_scenario_launch(role, list_exe[0], scenario, {"gv_firstMinigame": game, "gv_hubAutoPlay": int(role not in manual_roles), **link})

        host, client = group.start_together(make_launch("host", host_scenario, {"gv_netListenPort": port}),
                                            make_launch("client", client_scenario, {"gv_netConnectAddress": f"127.0.0.1:{port}"}))
        for process in (client, host):
            process.wait(SESSION_SCENARIO_SECONDS)
    problems = []
    for process in (host, client):
        problems += process.scenario_problems() + problem_lines(process.name, process.text(), _ALLOWED_IDS_OF.get(game, frozenset()))
    return report("hub-match-session", problems, [host.log, client.log], f"the client of the {game} match received what the host sent")


class HubMatchSessionCommand(Command):
    """
    허브 판 상태 넷 메시지 2 프로세스 실행(ctest `Net.hubMatch.<게임>`) — 배틀로얄 · 메카 아레나 · 비대칭 호러 · 항해 · 레이드(호스트 권위 상태를 클라이언트에 알림)와 격투(롤백 2 인 대전) · 명령 기록 복제(공격로 대전 · 구역 생존) · 자리 음성(협동 수집) · 가린 판(숨은 역할) ·
    협동 자리와 떨군 픽업(초원 마을)을 리슨 호스트(0 번)와 클라이언트(1 번) 두 프로세스로 띄워 상태 · 입력이 건너가는지 본다.

      py -3 -m Scripts hub-match-session mecharena --preset Ninja-Release

    `_MANUAL_ROLES_OF` 에 적은 것 말고는 자동 플레이라 사람 입력이 없다. 값(받은 스냅샷 틱 · 자기장 반지름 · 롤백 걸음 · 들은 음성)은 짝 시나리오(`net_pair/hub_match_*`)가 감시 값으로 판정하고,
    여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다.
    """

    name = "hub-match-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("game", choices=tuple(_ITEM_OF), help="돌릴 허브 미니게임")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_hub_match(args.game, args.preset)


# ------------------------------------------------------------------------------
# 락스텝 2 인 대전 실행(`LockstepSessionCommand`)
# ------------------------------------------------------------------------------
_LOCKSTEP_HOST_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/lockstep_host.scenario.xml"
_LOCKSTEP_CLIENT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/lockstep_client.scenario.xml"
_LOCKSTEP_TIMEOUT_SECONDS = read_script_time_limit("_lockstepSessionSeconds")  # 시나리오 하나가 끝나기를 기다리는 최대 초

_LOCKSTEP_ITEM = CtestItem(("lockstep-session", "run"), 1200, (_LOCKSTEP_HOST_SCENARIO, _LOCKSTEP_CLIENT_SCENARIO))


def _run_lockstep(preset: str) -> int:
    with MultiProcessSession("lockstep-session", preset, "LockstepPairRun", budget_seconds=_LOCKSTEP_ITEM.session_seconds,
                             frame_barrier=True) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        common = {"gv_firstMinigame": "starskirmish", "gv_hubAutoPlay": 1}
        host, client = group.start_together(group.make_scenario_launch("host", list_exe[0], _LOCKSTEP_HOST_SCENARIO, {**common, "gv_netListenPort": port}),
                                            group.make_scenario_launch("client", list_exe[0], _LOCKSTEP_CLIENT_SCENARIO, {**common, "gv_netConnectAddress": f"127.0.0.1:{port}"}))
        for process in (client, host):
            process.wait(_LOCKSTEP_TIMEOUT_SECONDS)
    problems = []
    for process in (host, client):
        problems += process.scenario_problems() + problem_lines(process.name, process.text())
    return report("lockstep-session", problems, [host.log, client.log], "both processes advanced the same lockstep match with no desync and the same player 1 command")


class LockstepSessionCommand(Command):
    """
    락스텝 2 인 대전 실행(ctest `Net.lockstep.run`) — Hub 의 RTS 매치 미니게임(starskirmish)을 리슨 호스트(0 번)와 클라이언트(1 번) 두 프로세스로 띄워, 명령만 나누는 락스텝이 같은 판을 같은 걸음으로 돌리는지 본다.

      py -3 -m Scripts lockstep-session run --preset Ninja-Release

    두 프로세스 모두 자동 플레이라 사람 입력은 없다. 값(걸음 수 · 비동기 · 적용된 명령 수)은 두 시나리오(`net_pair/lockstep_host` · `lockstep_client`)가 감시 값으로 판정하고,
    여기는 두 프로세스의 종료 코드와 로그에 Error · Warning 이 없는지 본다. 판 해시는 세션이 `kChecksumInterval` 틱마다 맞춘다.
    """

    name = "lockstep-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="호스트와 클라이언트를 띄워 락스텝 대전을 돌리고 판정한다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_lockstep(args.preset)


# ------------------------------------------------------------------------------
# 로컬 저장 봉투의 변조 거절 로컬 실행(`LocalStoreSessionCommand`)
# ------------------------------------------------------------------------------
_SCENARIO_FOLDER = "dev/game/automation/kart_racing"
_RECORD_SCENARIO = f"{_SCENARIO_FOLDER}/kart_ghost.scenario.xml"  # 게임 체인이 이미 돈다 — 항목의 시나리오로 적지 않는다
_LOAD_SCENARIO = f"{_SCENARIO_FOLDER}/local_store/ghost_load.scenario.xml"
_BROKEN_SCENARIO = f"{_SCENARIO_FOLDER}/local_store/ghost_broken.scenario.xml"
_GHOST_PATTERN = "ghost/kart_*"  # 슬롯 `ghost/kart_<트랙>` 의 파일. 직전 세대 사본도 이 모양이라 함께 센다

_GHOST_ITEM = CtestItem(("local-store-session", "ghost"), 900, (_LOAD_SCENARIO, _BROKEN_SCENARIO))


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
    with MultiProcessSession("local-store-session", argument.preset, "LocalStoreRun", clean=True, budget_seconds=_GHOST_ITEM.session_seconds) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        user_data = group.make_shared_user_data()
        record = group.start_scenario("record", list_exe[0], _RECORD_SCENARIO, environment={ENV_SW_USER_DATA_ROOT: str(user_data)})
        record.wait(SESSION_SCENARIO_SECONDS)
        list_client: list[ChildProcess] = [record]
        if not record.scenario_problems():  # 기록 실행이 지면 읽을 파일이 없다
            # 두 읽기는 서로 모른다 — 고칠 파일은 방금 뜬 사본에 두고 함께 띄운다
            broken_data = user_data.with_name(f"{user_data.name}-broken")
            shutil.rmtree(broken_data, ignore_errors=True)
            shutil.copytree(user_data, broken_data)
            list_read = [("load", _LOAD_SCENARIO, user_data)]
            problem = corrupt_only_file(broken_data, _GHOST_PATTERN)
            if problem:
                problems.append(problem)
            else:
                list_read.append(("broken", _BROKEN_SCENARIO, broken_data))
            list_reader = group.start_together(*(group.make_scenario_launch(name, list_exe[0], scenario, environment={ENV_SW_USER_DATA_ROOT: str(root)}, independent=True)
                                                 for name, scenario, root in list_read))
            for reader in list_reader:
                reader.wait(SESSION_SCENARIO_SECONDS)
            list_client += list_reader
    return finish_session("local-store-session", [], list_client, problems, "ghost record saved -> loaded by a new process -> one flipped byte refused with a log and no ghost")


class LocalStoreSessionCommand(Command):
    """
    로컬 저장 봉투의 변조 거절 로컬 실행(ctest `Net.localStore.ghost`) — 게임이 쓴 저장 파일을 프로세스 밖에서 한 바이트 고치고 다시 띄워, 고친 기록을 싣지 않는지 본다. 시나리오는 파일을 고칠 수 없어 세션으로 둔다.

      py -3 -m Scripts local-store-session ghost --preset Ninja-Release

    `record`: `kart_ghost` — 한 경기를 끝내 고스트 기록 하나를 남긴다. 그 뒤 둘을 함께 띄운다.
    `load`: `ghost_load` — 새 프로세스가 그 기록을 읽어 고스트가 달린다(고치기 전 파일은 멀쩡하다는 대조).
    `broken`: 사용자 데이터 사본의 고스트 파일 가운데 한 바이트를 뒤집고 `ghost_broken` — 불러오기를 거절하는 로그(id `KartRacing.GhostNotRead`) 하나와 고스트 없음을 시나리오가 본다.
    고스트 봉투는 CRC 만 지닌다(`LocalStoreSeal::None`). 키로 봉인한 봉투(Authenticated · Encrypted)의 변조 · 다른 키는 단위 테스트(`LocalStoreContract`)가 본다.
    """

    name = "local-store-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("ghost",), help="ghost: 카트 고스트 기록을 남긴다 → 새 프로세스가 읽는다 → 한 바이트를 고치면 거절한다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_ghost(args)


# ------------------------------------------------------------------------------
# 전용 서버의 명령줄 리플레이 확인(`ReplaySessionCommand`)
# ------------------------------------------------------------------------------
_REPLAY_ITEM = CtestItem(("replay-session", "run"), 480, processes=4)

#: 기록할 틱 수(`-replayRecordTicks`) — 키 간격(60 틱)을 세 번 넘겨 탐색 키 · 프레임 dt · 상태 해시가 모두 담긴다. 배포 App 확인(`shipping-check`)도 쓴다.
REPLAY_RECORD_TICKS = 180
_CUT_BYTES = 5
_RECORD_STARTED_ID = "ReplaySubsystem.LaunchRecordStarted"
_RECORD_WRITTEN_ID = "ReplaySubsystem.LaunchRecordWritten"


def cut_replay_end(data: bytes) -> bytes:
    """끝 표시(표 · 덩이 수 · CRC 12 바이트)의 가운데를 자른다."""
    return bytes(data[:-_CUT_BYTES])


def find_replay_problems(group: MultiProcessSession, server_command: Sequence[str | Path]) -> list[str]:
    """@p server_command 로 서버를 다섯 번 띄운다(`ReplaySessionCommand` 의 표) — `record` 뒤에 나머지 넷을 함께 띄운다. 어긋난 것마다 한 줄이고, 기록 파일이 없으면 나머지 실행을 하지 않는다."""
    replay_path = group.out_dir / "server.swreplay"
    cut_path = group.out_dir / "server.cut.swreplay"
    problems: list[str] = []

    def make_launch(name: str, *list_argument: str, stdin: bool = False) -> Launch:
        # 전용 서버는 게임 포트를 늘 연다 — 함께 도는 실행이 설정의 기본 포트를 다투지 않게 실행마다 빈 포트를 준다
        port = app_run.variable("gv_netListenPort", free_port(socket.SOCK_DGRAM))
        return Launch(name, [*server_command, *list_argument, port], stdin=stdin, independent=True)

    def expect_exit(server: ChildProcess, expected_code: int, expected_id: str = "", quit_after_id: str = "") -> None:
        if quit_after_id:
            if not server.wait_for_log(quit_after_id, SESSION_SCENARIO_SECONDS):
                problems.append(f"{server.name} logged no {quit_after_id} line (log: {server.log})")
            server.stop()
        else:
            server.wait(SESSION_SCENARIO_SECONDS)
        if server.return_code != expected_code:
            problems.append(f"{server.name} exited with code {server.return_code}, expected {expected_code} (log: {server.log})")
        if expected_id and server.count_log(expected_id) == 0:
            problems.append(f"{server.name} logged no {expected_id} line (log: {server.log})")

    record, = group.start_together(make_launch("record", app_run.option("replayRecord", replay_path), app_run.option("replayRecordTicks", REPLAY_RECORD_TICKS)))
    expect_exit(record, AppExitCode.Passed, _RECORD_WRITTEN_ID)
    if not replay_path.is_file():
        return [*problems, f"{replay_path} was not written"]
    cut_path.write_bytes(cut_replay_end(replay_path.read_bytes()))
    quit_run, unwritable, play, cut = group.start_together(
        make_launch("quit", app_run.option("replayRecord", group.out_dir / "server.quit.swreplay"), stdin=True),
        # 보통 파일의 자식은 어느 플랫폼 · 권한(root 포함)에서도 만들 수 없다.
        make_launch("unwritable", app_run.option("replayRecord", replay_path / "child.swreplay"), stdin=True),
        make_launch("play", app_run.option("replay", replay_path), app_run.flag("replayExit")),
        make_launch("cut", app_run.option("replay", cut_path), app_run.flag("replayExit")))
    # 청해야 끝나는 둘을 먼저 본다 — 뒤에 보면 앞의 둘을 기다리는 동안 틱 상한 없이 기록이 늘어난다
    expect_exit(quit_run, AppExitCode.Passed, _RECORD_WRITTEN_ID, _RECORD_STARTED_ID)
    expect_exit(unwritable, AppExitCode.Failed, "ReplaySubsystem.LaunchRecordNotWritten", _RECORD_STARTED_ID)
    expect_exit(play, AppExitCode.Passed)
    expect_exit(cut, AppExitCode.LoadError, "ReplaySubsystem.LaunchPlayRefused")
    return problems


def _run_replay(preset: str) -> int:
    with MultiProcessSession("replay-session", preset, "ReplayServer", clean=True, budget_seconds=_REPLAY_ITEM.session_seconds) as group:
        list_exe = group.require("Server")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        problems = find_replay_problems(group, list_exe)
    return report("replay-session", problems, [group.out_dir], "the server recorded, replayed and reported every replay failure in its exit code")


class ReplaySessionCommand(Command):
    """
    전용 서버의 명령줄 리플레이 확인 — 서버를 다섯 번 띄워(`record` 뒤에 넷을 함께) `-replayRecord` · `-replay` 의 결과가 종료 코드로 나오는지 본다(ctest `Net.replay.run`).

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

    name = "replay-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="서버를 다섯 번 띄워 종료 코드와 로그 id 를 본다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 Server 를 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_replay(args.preset)


# ------------------------------------------------------------------------------
# 텔레메트리 · 크래시 업로드 로컬 실행(`TelemetrySessionCommand`)
# ------------------------------------------------------------------------------
_TELEMETRY_ITEM = CtestItem(("telemetry-session", "run"), 400, processes=1)

_TELEMETRY_LINKED_ID = "TelemetryUploadSubsystem.TelemetryLinked"
_CRASH_SENT_ID = "TelemetryUploadSubsystem.CrashReportsSent"  # 본문 JSON(CrashReportsSentKey)
_MAIN_LOOP_ID = "App.EnteringAppMainLoop"  # 기동을 마치고 프레임 루프에 들었다(`DevToolsModule::onMainLoopEntered`) — 무인 실행은 주 창을 띄우지 않아 창 줄이 없다
_CONSENT_GIVEN_ID = "Telemetry.TelemetryConsentGivenSession"
_FAKE_SESSION = "telemetrylocalrun"
_CRASH_TYPE_ACCESS_VIOLATION = "1"  # C++ `CrashInjectionType::AccessViolation`
_REFUSED_STATUS = 503


@dataclass
class ReceivedRequest:
    path: str
    headers: dict[str, str]
    body: bytes
    accepted: bool = True


@dataclass
class Sink:
    """루프백 수신기가 받은 요청입니다. 수신 스레드가 붙이고 판정이 읽는다. `refuse_crash` 인 동안 `/crash` 를 503 으로 거절한다."""

    list_request: list[ReceivedRequest] = field(default_factory=list)
    refuse_crash: bool = False
    lock: threading.Lock = field(default_factory=threading.Lock)

    def add(self, request: ReceivedRequest) -> None:
        with self.lock:
            self.list_request.append(request)

    def find(self, path: str) -> list[ReceivedRequest]:
        with self.lock:
            return [request for request in self.list_request if request.path == path]


_MAX_REPORT_BYTES = 256 * 1024 * 1024   # 업로더의 파일당 상한과 같다(Debug 덤프는 공용 상한 64 MB 에 가깝다)


def _make_handler(sink: Sink) -> type[QuietRequestHandler]:
    class Handler(QuietRequestHandler):
        def do_POST(self) -> None:  # noqa: N802 - http.server 의 이름이다
            body = read_request_body(self, _MAX_REPORT_BYTES)
            if body is None:
                return   # 400 · 413 을 보냈다
            accepted = not (sink.refuse_crash and self.path == "/crash")
            sink.add(ReceivedRequest(self.path, {key: value for key, value in self.headers.items()}, body, accepted))
            self.send_response(200 if accepted else _REFUSED_STATUS)
            self.send_header("Content-Length", "0")
            self.end_headers()

    return Handler


def _find_run_problems(sink: Sink, crash_session: str, list_log_text: list[str]) -> list[str]:
    """받은 요청과 세 로그를 판정한다. 규칙은 파일 머리말을 본다."""
    problems: list[str] = []
    list_telemetry = sink.find("/telemetry")
    if not list_telemetry:
        problems.append("the sink got no telemetry POST - the uploader was not linked or the spool file was not closed at shutdown")
    elif not any(b"session.start" in request.body for request in list_telemetry):
        problems.append("no telemetry POST carried session.start - consent did not reach the telemetry service")
    list_crash = sink.find("/crash")
    for session in (_FAKE_SESSION, crash_session):
        list_mine = [request for request in list_crash if request.accepted and session.encode("utf-8") in request.body]
        if len(list_mine) != 1:
            problems.append(f"the sink accepted {len(list_mine)} crash POST(s) for the queued bundle '{session}' - expected exactly 1")
        elif b"attachment_crash.txt" not in list_mine[0].body:
            problems.append(f"the crash POST for '{session}' carried no crash.txt")
    if not any(request.accepted is False and crash_session.encode("utf-8") in request.body for request in list_crash):
        problems.append(f"the crash bundle '{crash_session}' was not tried while the sink refused it")
    for index, text in enumerate(list_log_text):
        if count_id(text, _TELEMETRY_LINKED_ID) == 0:
            problems.append(f"run {index + 1}: no telemetry link line - TelemetryUploadSubsystem did not take the endpoint")
        problems += problem_lines(f"run {index + 1}", text)
    return problems


def _write_fake_crash_report(reports_folder: Path) -> Path:
    """보낼 줄(queued)의 묶음 하나를 둔다. 매니페스트 모양은 `CrashReportSubsystem::createReportFolder` 과 같다(파일은 글 하나)."""
    bundle = reports_folder / f"crash_{_FAKE_SESSION}"
    bundle.mkdir(parents=True, exist_ok=True)
    (bundle / "crash.txt").write_text("reason : TelemetryLocalRun fake crash\n", encoding="utf-8")
    manifest = {
        CrashReportManifestKey.schema: 1,
        CrashReportManifestKey.session: _FAKE_SESSION,
        CrashReportManifestKey.crashTime: 0,
        CrashReportManifestKey.reason: "TelemetryLocalRun fake crash",
        CrashReportManifestKey.files: [{CrashReportManifestKey.name: "crash.txt", CrashReportManifestKey.bytes: (bundle / "crash.txt").stat().st_size}],
        CrashReportManifestKey.breadcrumbCount: 0,
        CrashReportManifestKey.attempts: 0,
        CrashReportManifestKey.state: "queued",
    }
    (bundle / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return bundle


def _make_app_command(group: MultiProcessSession, app_exe: Path, port: int, name: str) -> list[str | Path]:
    # 크래시 파일은 로그 폴더에, 묶음은 그 옆 `Crashes` 에 선다(`CrashReportStartupSubsystem::start`). 기본 자리(`Bin/Logs`)는 겹쳐 도는 다른 App 과 함께 쓰는 폴더라
    # 그쪽 기동이 이 크래시를 제 동의(local)로 먼저 묶거나 보낼 줄을 거둔다 — 이 세션의 실행끼리만 함께 쓰는 자리를 준다.
    return [
        app_exe,
        app_run.option("log-file", group.out_dir / "Run" / "Logs" / f"{name}.log"),
        app_run.flag("unattended"),
        app_run.variable("gv_standardInputCommands", "1"),
        app_run.variable("gv_userSettingsFile", group.out_dir / "usersettings.json"),
        app_run.variable("gv_telemetryUploadEndpoint", f"http://127.0.0.1:{port}/telemetry"),
        app_run.variable("gv_crashUploadEndpoint", f"http://127.0.0.1:{port}/crash"),
    ]


def _run_until_crash(group: MultiProcessSession, app_exe: Path, port: int, environment: dict[str, str], problems: list[str]) -> Path:
    """게임을 띄워 일부러 죽인다. 죽지 않으면 @p problems 에 더한다."""
    # 죽는 것이 이 실행의 할 일이다 — `independent` 라 뒤 실행의 기다림이 이 끝남을 잃은 상대로 보고 그치지 않는다
    client = group.start("crash", [*_make_app_command(group, app_exe, port, "crash"), app_run.variable("gv_crashTest", _CRASH_TYPE_ACCESS_VIOLATION)], environment=environment, independent=True)
    if not client.wait(SESSION_EVENT_SECONDS):
        problems.append(f"the crash run did not end within {SESSION_EVENT_SECONDS}s (log: {client.log})")
    elif client.return_code == 0:
        problems.append(f"the crash run exited with code 0 - the crash was not injected (log: {client.log})")
    return client.log


def _read_manifests(reports_folder: Path) -> dict[str, dict]:
    """묶음 폴더의 매니페스트들(세션 id → 본문)."""
    list_manifest = [json.loads(path.read_text(encoding="utf-8")) for path in reports_folder.glob("crash_*/manifest.json")]
    return {manifest[CrashReportManifestKey.session]: manifest for manifest in list_manifest}


def find_refused_report(before: dict[str, dict], after: dict[str, dict], problems: list[str]) -> str:
    """크래시 뒤 새로 생긴 묶음의 세션 id(없으면 빈 글). 거절당한 묶음이 보낼 줄에 시도 수 1 로 남지 않았으면 @p problems 에 더한다."""
    list_new = sorted(set(after) - set(before))
    if len(list_new) != 1:
        problems.append(f"the run after the crash bundled {len(list_new)} new crash report(s) - expected exactly 1")
        return ""
    manifest = after[list_new[0]]
    state, attempts = manifest[CrashReportManifestKey.state], manifest[CrashReportManifestKey.attempts]
    if (state, attempts) != ("queued", 1):
        problems.append(f"the refused crash bundle '{list_new[0]}' is '{state}' after {attempts} attempt(s) - expected 'queued' after 1")
    return list_new[0]


def run_once(group: MultiProcessSession, app_exe: Path, port: int, index: int, consent: bool, environment: dict[str, str], problems: list[str]) -> Path:
    """게임을 한 번 띄워 끝낸다. 기다린 줄이 오지 않거나 명령을 받기 전에 끝났으면 @p problems 에 더한다(찍기만 하면 판정이 통과로 끝났다)."""
    name = f"run{index}"
    client = group.start(name, _make_app_command(group, app_exe, port, name), environment=environment)
    # 프레임 루프에 들면 게임 인스턴스 · 동의 설정 연결이 서 있고, 루프가 표준 입력 줄을 개발 콘솔로 넘긴다.
    for log_id in (_CRASH_SENT_ID, _MAIN_LOOP_ID):
        if not client.wait_for_log(log_id, SESSION_EVENT_SECONDS):
            problems.append(f"run {index} logged no {log_id} line within {SESSION_EVENT_SECONDS}s (log: {client.log})")
            client.stop()
            return client.log
    if consent:
        try:
            # 크래시 보고 동의의 기본은 local 이라, 주지 않으면 다음 기동이 보낼 줄의 묶음을 도로 거둔다(`applyConsentToExisting`).
            client.send("settings.apply telemetry.crashReports=send")
            client.send("settings.apply telemetry.enabled=true")
        except OSError:
            problems.append(f"run {index} exited before it took the commands (log: {client.log})")
        # 동의 줄은 session.start 를 기록한 뒤에 나온다(`TelemetrySubsystem::setConsent` 의 미룬 로그) — 그 뒤 종료가 스풀 파일을 닫아 보낸다.
        if not client.wait_for_log(_CONSENT_GIVEN_ID, SESSION_EVENT_SECONDS):
            problems.append(f"run {index} logged no {_CONSENT_GIVEN_ID} line within {SESSION_EVENT_SECONDS}s (log: {client.log})")
    client.stop()
    return client.log


def _run_telemetry(argument: argparse.Namespace) -> int:
    run_problems: list[str] = []
    with MultiProcessSession("telemetry-session", argument.preset, "TelemetryLocalRun", clean=True, budget_seconds=_TELEMETRY_ITEM.session_seconds) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        app_exe = list_exe[0]
        # 무인 실행(-unattended)의 사용자 데이터 뿌리 — 네 실행이 한 사용자의 이어진 기동이므로 프로세스마다 새 폴더(기본)가 아니라 하나를 함께 쓴다.
        environment = {ENV_SW_USER_DATA_ROOT: str(group.make_shared_user_data())}
        sink = Sink()
        server = make_server(_make_handler(sink), "127.0.0.1", 0)
        serve_in_background(server)
        port = server.server_address[1]
        list_log: list[Path] = []
        bundle: Path | None = None
        crash_session = ""
        crash_log: Path | None = None
        try:
            list_log.append(run_once(group, app_exe, port, 1, True, environment, run_problems))
            sent = payloads(read_log(list_log[0]), _CRASH_SENT_ID)
            if not sent:
                return group.fail(f"run 1 logged no crash report line - the crash uploader was not linked (log: {list_log[0]})")
            reports_folder = Path(sent[0][CrashReportsSentKey.folder])
            before = _read_manifests(reports_folder)
            crash_log = _run_until_crash(group, app_exe, port, environment, run_problems)
            sink.refuse_crash = True
            list_log.append(run_once(group, app_exe, port, 2, False, environment, run_problems))
            sink.refuse_crash = False
            crash_session = find_refused_report(before, _read_manifests(reports_folder), run_problems)
            if not crash_session:
                return report("telemetry-session", run_problems, [*list_log, crash_log], "")
            bundle = _write_fake_crash_report(reports_folder)
            list_log.append(run_once(group, app_exe, port, 3, False, environment, run_problems))
        finally:
            server.shutdown()
            if bundle is not None:
                shutil.rmtree(bundle, ignore_errors=True)
    return report("telemetry-session", run_problems + _find_run_problems(sink, crash_session, [read_log(log) for log in list_log]), [*list_log, crash_log],
                  "telemetry spool file and crash bundles (a real crash kept across a refused upload) reached the loopback sink over HTTP")


class TelemetrySessionCommand(Command):
    """
    텔레메트리 · 크래시 업로드 로컬 실행(ctest `Net.telemetry.run`) — 루프백 HTTP 수신기를 띄우고 게임을 네 번 띄워, 동의한 텔레메트리 스풀 파일과 크래시 묶음이 실제 HTTP 로 오는지 본다.

      py -3 -m Scripts telemetry-session run                 # 게임은 활성 게임(Hub), 프리셋 Ninja-Release

    끝점은 gamesettings 칸(`_telemetryUploadEndpoint` · `_crashUploadEndpoint`)이고 저장소의 팩은 적지 않는다 - 이 스크립트는 `-gv_telemetryUploadEndpoint` ·
    `-gv_crashUploadEndpoint` 로 수신기를 가리킨다. 사용자 설정은 `-gv_userSettingsFile` 로 출력 폴더에 따로 두어 사람의 동의 설정을 바꾸지 않는다.
    1 회: 동의를 켜고(`settings.apply telemetry.enabled=true`) 끝낸다. 종료가 업로더를 떼며 스풀 파일을 닫아 보낸다(`TelemetrySubsystem::releaseUploader`).
         로그의 크래시 보고 줄(id `TelemetryUploadSubsystem.CrashReportsSent`, 본문 JSON)에서 묶음 폴더를 읽는다.
    크래시: `-gv_crashTest=1` 로 렌더러가 선 뒤 일부러 죽인다. 시나리오는 제 프로세스가 죽으면 판정을 남기지 못해 이 세션이 본다.
    2 회: 수신기가 `/crash` 를 503 으로 거절한다. 기동이 지난 크래시를 묶어 올리지만, 묶음은 보낼 줄(queued)에 시도 수 1 로 남아야 한다.
    3 회: 수신기가 받는다. 그 폴더에 가짜 묶음도 하나 두고 띄운다. 기동이 전용 스레드로 둘을 올린다(`TelemetryUploadSubsystem`).
    판정: 수신기가 `/telemetry` 로 문맥 줄과 `session.start` 를 담은 ndjson 을, `/crash` 로 두 묶음 세션의 multipart(진짜 크래시는 크래시 본문까지)를 받았고, 크래시 실행을 뺀 세 로그에
    허용 밖 `[Error]` · `[Warning]` 이 없다.
    """

    name = "telemetry-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="수신기를 띄우고 게임을 네 번 띄워 텔레메트리 · 크래시 업로드를 본다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run_telemetry(args)


CTEST_ITEMS = (_DESTRUCTION_ITEM, _LATE_JOIN_ITEM, _PAIRED_ANIMATION_ITEM, _HIDE_SEEK_ITEM, _SQUAD_GUILD_ITEM, *tuple(_ITEM_OF.values()), _LOCKSTEP_ITEM, _GHOST_ITEM, _REPLAY_ITEM,
               _TELEMETRY_ITEM)
