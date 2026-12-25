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
`late_join` 은 클라이언트를 일부러 어긋나게 하므로 중간 줄을 맞대지 않고 번호마다 서버의 마지막 (사건 수, 해시) 에 클라이언트도 닿았는지만 본다. 스냅숏 · 어긋남의 수는 시나리오가 감시 값으로 본다.
"""

from __future__ import annotations

import argparse
import socket
from dataclasses import dataclass, field
from pathlib import Path

from common import app_arguments
from common.http_server import free_port
from common.script_command import Command, ScriptContext
from common.script_read_keys import DestructionHashLineKey
from common.exit_code import ExitCode
from common.log_lines import payloads, read_log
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
_SERVER_TICKS = 1800  # 서버가 이 틱 수를 돈 뒤 끝난다(30 틱/초 기준 60 초)


@dataclass
class HashRecords:
    """한쪽 로그의 해시 기록 — `(번호, 사건 수) → (해시, 이름)`."""

    by_key: dict[tuple[int, int], tuple[str, str]] = field(default_factory=dict)
    conflicting_keys: list[tuple[int, int]] = field(default_factory=list)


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


def find_unreached_problems(server_text: str, client_text: str) -> list[str]:
    """번호마다 서버의 마지막 (사건 수, 해시)에 클라이언트도 닿았는지. 클라이언트의 같은 사건 수는 나중 줄(복구한 뒤)이 이긴다."""
    server, client = _parse_hash_log(server_text, "server"), _parse_hash_log(client_text, "client")
    problems = [] if server.by_key else ["the server logged no structure hash - nothing broke"]
    for key in sorted(_last_event_counts(server).items()):
        server_hash, name = server.by_key[key]
        client_hash = client.by_key.get(key, ("nothing", name))[0]
        if client_hash != server_hash:
            problems.append(f"id={key[0]} ({name}) ended at events={key[1]} hash {server_hash} on the server but the client has {client_hash}")
    return problems


def _report(result: CompareResult, logs: list[Path]) -> int:
    return report("destruction-session", result.problems, logs, f"{result.matched} (id, events) pairs matched between server and client")


def _run(preset: str) -> int:
    with MultiProcessSession("destruction-session", preset, "DestructionNetPair", budget_seconds=_RUN_ITEM.session_seconds) as group:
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
    with MultiProcessSession("destruction-session", preset, "DestructionLateJoin", budget_seconds=_LATE_JOIN_ITEM.session_seconds, frame_barrier_paced=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        port = free_port(socket.SOCK_DGRAM)
        server = group.start("server", [list_exe[0], *app_arguments.variables({"gv_firstScene": _SCENE, "gv_netListenPort": port})])
        if not server.wait_for_log(NET_LISTENING_ID, SESSION_EVENT_SECONDS):
            return group.fail(f"the server never opened its port (log: {server.log})")
        if not server.wait_for_log(_HASH_LOG_ID, SESSION_EVENT_SECONDS):
            return group.fail(f"nothing broke on the server before the client joined (log: {server.log})")
        client = group.start_scenario("client", list_exe[1], _LATE_JOIN_SCENARIO, {"gv_netConnectAddress": f"127.0.0.1:{port}"})
        if client.wait_for_log(_CLIENT_DAMAGED_LOG_ID, SESSION_SCENARIO_SECONDS):
            server.send_if_running(_SERVER_DAMAGE_LINE)
        else:
            problems.append("the client never damaged its own wall")
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    problems += find_unreached_problems(server.text(), client.text())
    return finish_session("destruction-session", [server], [client], problems, "late join by snapshot -> client drifts -> hash mismatch -> snapshot -> same structure as the server")


class DestructionSessionCommand(Command):
    name = "destruction-session"
    help = "파괴 복제 실제 세션 확인 — 서버 · 클라이언트 두 프로세스의 구조 해시 맞대기(run · late_join · compare)"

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
