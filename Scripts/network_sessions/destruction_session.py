"""
파괴 복제의 실제 세션 확인 — 전용 서버와 클라이언트를 한 기계에서 두 프로세스로 띄워 구조 해시 로그를 맞댄다(ctest `Net.destruction.run` · `.late_join`).

  py -3 -m Scripts destruction-session run --preset Ninja-Release
  py -3 -m Scripts destruction-session late_join --preset Ninja-Release   # 구조가 부서진 뒤에 붙는 클라이언트 → 한쪽만 때려 어긋남 → 스냅숏으로 복구
  py -3 -m Scripts destruction-session compare <서버 로그> <클라이언트 로그>   # 다른 기계(다른 컴파일러 · 플랫폼)에서 띄운 두 로그를 맞댄다

해시 로그 한 줄은 id 가 `DestructionNetSession.HashLine` 이고 본문이 JSON(`side` · `netID` · `events` · `hash` · `name`)이다(`DestructionNetSession::formatHashLine`).
같은 그래프에 같은 사건을 같은 순서로 적용하면 같은 해시이므로, 서버와 클라이언트가 같은 (번호, 사건 수) 에서 같은 해시를 남겨야 한다.
줄은 갱신마다 하나다 — 서버는 한 틱에 난 사건 여럿을 모두 적용한 뒤 한 줄을 남기고, 클라이언트는 그 사건들을 패킷 · 프레임이 가른 만큼 나눠 적용한다. 그래서 한쪽에만 있는 중간 사건 수는 틀린 것이 아니다.
틀린 것: (1) 같은 (번호, 사건 수) 의 해시가 다름, (2) 클라이언트가 서버가 낸 적 없는 사건을 적용함(그 번호의 서버 마지막 사건 수를 넘거나 서버에 없는 번호), (3) 클라이언트가 아는 번호의 마지막 상태가 서버와 다름
(서버의 마지막 사건 수에 닿지 않았다), (4) 맞댄 쌍이 하나도 없음.
`late_join` 은 클라이언트를 일부러 어긋나게 하므로 중간 줄을 맞대지 않고 번호마다 클라이언트가 끝난 상태만 본다(서버가 벽을 맞은 때의 사건 수에 닿았고, 둘 다 남긴 가장 큰 사건 수의 해시가 같다). 스냅숏 · 어긋남의 수는 시나리오가 감시 값으로 본다.
"""

from __future__ import annotations

import argparse
import socket
from dataclasses import dataclass, field
from pathlib import Path

from common import app_run
from common.app_run import free_port, payloads, read_log
from common.script_command import Command, ScriptContext
from common.key_tables import DestructionHashLineKey
from common.run_process import ExitCode
from network_sessions.process_session import (DEFAULT_PRESET, NET_LISTENING_ID, PAIR_SCENARIO_FOLDER, SESSION_EVENT_SECONDS, SESSION_SCENARIO_SECONDS, MultiProcessSession, finish_session,
                                              pair_problems, report)
from network_sessions.network_test_items import CtestItem

_RUN_ITEM = CtestItem(("destruction-session", "run"), 480)
_LATE_JOIN_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/destruction_late_join.scenario.xml"
_LATE_JOIN_ITEM = CtestItem(("destruction-session", "late_join"), 600, (_LATE_JOIN_SCENARIO,))
CTEST_ITEMS = (_RUN_ITEM, _LATE_JOIN_ITEM)

_HASH_LOG_ID = "DestructionNetSession.HashLine"
_SCENE = "dev/game/maps/simulation/destruction_net.scene.xml"
_CLIENT_DAMAGED_LOG_ID = "SceneInspect.ObjectDamaged"   # 클라이언트 시나리오가 자기 벽만 때렸다
_SERVER_DAMAGE_LINE = "object.damage BrickWall 1.5 1.5 0 200 0.6"   # 클라이언트가 때린 자리(시나리오)와 다른 자리라야 같은 사건 수의 해시가 갈린다
_SERVER_TICKS = 1800  # 서버가 이 틱 수를 돈 뒤 끝난다(30 틱/초 기준 시뮬레이션 60 초)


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
    matched: int = 0
    problems: list[str] = field(default_factory=list)


def compare_logs(server_text: str, client_text: str) -> CompareResult:
    """서버 로그와 클라이언트 로그를 맞댄다. 규칙은 파일 머리말을 본다."""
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


def _report(result: CompareResult, logs: list[Path]) -> int:
    return report("destruction-session", result.problems, logs, f"{result.matched} (id, events) pairs matched between server and client")


def _run(preset: str) -> int:
    with MultiProcessSession("destruction-session", preset, "DestructionNetPair", budget_seconds=_RUN_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        pair = group.run_server_client_pair(*list_exe, _SCENE, _SERVER_TICKS)
    if pair is None:
        return int(ExitCode.FAILURE)
    server, client = pair
    result = compare_logs(server.text(), client.text())
    result.problems += pair_problems(server, client)
    return _report(result, [server.log, client.log])


def _run_late_join(preset: str) -> int:
    problems: list[str] = []
    with MultiProcessSession("destruction-session", preset, "DestructionLateJoin", budget_seconds=_LATE_JOIN_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        server = group.start("server", [list_exe[0], *app_run.variables({"gv_firstScene": _SCENE, "gv_netListenPort": port})])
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
            return _report(compare_logs(read_log(args.server_log), read_log(args.client_log)), [args.server_log, args.client_log])
        return _run_late_join(args.preset) if args.mode == "late_join" else _run(args.preset)
