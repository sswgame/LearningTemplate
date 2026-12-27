"""
여러 프로세스 실행기의 판정 회귀 검사 — 파괴 해시 로그(JSON 본문) 맞대기, 바닥 위 자리 견주기(보고 records), 서버 설정 사본의 빈 포트, 서버 리플레이의 종료 코드 판정, ctest 항목 모으기.

실행: python -X utf8 Scripts/network_sessions/tests/test_sessions.py (CTest `Scripts.Sessions`). 게임 프로세스는 띄우지 않고 파이썬으로 흉내 낸다.
"""

from __future__ import annotations

import json
import socket
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

SCRIPTS_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SCRIPTS_ROOT))

from common.config_file import CONFIG_BASE_KEY  # noqa: E402
from common.content_layout import make_scenario_path  # noqa: E402
from common.key_tables import CrashReportManifestKey, DestructionHashLineKey, PairedAnimationEventLineKey, ScriptMember  # noqa: E402
from common.script_command import Command, ScriptContext  # noqa: E402
from network_sessions import destruction_session, local_store_session, login_connect_session, paired_animation_session, process_session, replay_session, telemetry_session  # noqa: E402
from network_sessions.hide_seek_session import HideSeekSessionCommand  # noqa: E402
from network_sessions.hub_match_session import HubMatchSessionCommand  # noqa: E402
from network_sessions.lockstep_session import LockstepSessionCommand  # noqa: E402
from network_sessions.network_test_items import read_items  # noqa: E402
from network_sessions.destruction_session import compare_logs  # noqa: E402
from network_sessions.online_service_session import OnlineServiceSessionCommand, find_external_store_problems, write_server_config  # noqa: E402
from network_sessions.resp_cache_server import RESPCacheServer  # noqa: E402


def _hash_line(side: str, events: int, value: str) -> str:
    body = {DestructionHashLineKey.side: side, DestructionHashLineKey.netID: 1, DestructionHashLineKey.events: events, DestructionHashLineKey.hash: value, DestructionHashLineKey.name: 'Wall "A"'}
    return f"[t] [Game] [Info] [tick=3] - [id:DestructionNetSession.HashLine] {json.dumps(body, separators=(',', ':'))}\n"


def _paired_line(event: str, session: int, anchor: float = 0.0, distance: float = 1.5) -> str:
    body = {PairedAnimationEventLineKey.session: session, PairedAnimationEventLineKey.anchor: anchor, PairedAnimationEventLineKey.distance: distance}
    return f"[t] [Game] [Info] [tick=3] - [id:PairedAnimationReplication.{event}] {json.dumps(body, separators=(',', ':'))}\n"


#: 서버의 명령줄 리플레이를 흉내 낸다. 첫 인자는 어긋나게 할 실행이다(`late` 는 종료 코드를 게임이 내려가기 전에 읽던 결함).
_FAKE_REPLAY_SERVER = '''
import sys
from pathlib import Path
broken, *arguments = sys.argv[1:]
option = dict(argument.lstrip("-").partition("=")[::2] for argument in arguments)
def log(name):
    print(f"[t] [Game] [Info] [tick=3] - [id:ReplaySubsystem.{name}] x", flush=True)
if "replay" in option:
    data = Path(option["replay"]).read_bytes()
    if data != b"replay-bytes" and broken != "reads-cut":
        log("LaunchPlayRefused")
        sys.exit(11)
    sys.exit(10 if broken == "diverges" else 0)
if "replayRecordTicks" not in option:
    log("LaunchRecordStarted")
    sys.stdin.readline()
    if broken == "fails-at-quit":
        sys.exit(10)
try:
    if broken != "no-file":
        Path(option["replayRecord"]).write_bytes(b"replay-bytes")
    log("LaunchRecordWritten")
except OSError:
    log("LaunchRecordNotWritten")
    sys.exit(0 if broken == "late" else 10)
'''


class _RecordedChild:
    """띄운 것으로 치는 프로세스 — 기다린 로그 줄을 적고 모든 기다림에 곧바로 참을 답한다."""

    return_code = 0

    def __init__(self, name: str, events: list[str]) -> None:
        self.name, self.log, self.stop_requested, self._events = name, Path(f"{name}.log"), False, events

    def wait_for_log(self, log_id: str, timeout_seconds: float, count: int = 1, **_: object) -> bool:
        self._events.append(f"{self.name} logs {log_id} x{count}")
        return True

    def wait(self, timeout_seconds: float) -> bool:
        return True

    def stop(self) -> None:
        pass

    def send_if_running(self, line: str) -> None:
        pass

    def count_log(self, log_id: str) -> int:
        return 0

    def text(self) -> str:
        return ""

    def records(self) -> dict[str, float]:
        return {}

    def scenario_problems(self) -> list[str]:
        return []


def _record_launch_order(command: type[Command], **arguments: object) -> list[str]:
    """세션 명령을 프로세스 없이 돌려 마지막 띄우기까지를 차례대로 돌려준다 — 한 번에 띄운 묶음(`start A + B`)과 그 사이에 기다린 로그 줄(`A logs <id> x<수>`)."""
    events: list[str] = []

    class RecordedSession(process_session.MultiProcessSession):
        def require(self, *stems: str) -> list[Path]:
            return [Path(stem) for stem in stems]

        def start_together(self, *launches: process_session.Launch) -> list:
            events.append("start " + " + ".join(launch.name for launch in launches))
            return super().start_together(*launches)

        def _spawn(self, launch: process_session.Launch, barrier_unix_time: int | None) -> _RecordedChild:
            return _RecordedChild(launch.name, events)

    with tempfile.TemporaryDirectory() as folder, mock.patch.object(process_session, "get_bin_dir", return_value=Path(folder) / "Bin"), \
            mock.patch.object(sys.modules[command.__module__], "MultiProcessSession", RecordedSession):
        command().run(ScriptContext(SCRIPTS_ROOT.parent), SimpleNamespace(preset="Preset", **arguments))
    last_start = max(index for index, event in enumerate(events) if event.startswith("start "))
    return events[:last_start + 1]


class NetChecks(unittest.TestCase):
    def test_sessions_start_together_and_keep_the_required_order(self) -> None:
        """함께 도는 참가자는 한 번에 띄우고(기동 대기가 겹친다), 들어온 차례가 판정인 참가자는 앞의 로그를 본 뒤에 띄운다. 허브 서버는 매치 서버보다 먼저 선다."""
        login = login_connect_session
        listening, services = process_session.NET_LISTENING_ID, "OnlineServerRuntime.OnlineServicesListeningPort"
        hub_first = ["start hub", f"hub logs {listening} x1"]
        match_ready = f"match logs {listening} x1"

        def make_left_events(count: int) -> list[str]:   # 앞 클라이언트가 나가고 진행이 저장된 것을 본 뒤에 다음을 띄운다
            return [f"server logs {login._DISCONNECTED_ID} x{count}", f"server logs {login._HUB_SAVED_ID} x1"]

        for mode, expected in (
                ("cards", ["start server + hub_north + hub_south"]),
                ("mmo", ["start server + client1", f"server logs {listening} x1", f"client1 logs {login._MMO_STATUS_ID} x1", f"client1 logs {login._MMO_STATUS_ID} x2", *make_left_events(1),
                         "start client2", *make_left_events(2), "start hub_north + hub_south"]),
                ("match", [*hub_first, "start match + client"]),
                ("respawn", [*hub_first, "start match + first", match_ready, "first logs MinigameSubsystem.Entered x1", "start second"]),
                ("kick", [*hub_first, "start match + hub_kick1", match_ready, f"hub logs {login._HUB_ENTERED_ID} x1", "start hub_kick2", f"hub logs {login._HUB_ENTERED_ID} x2", "start hub_kick3",
                          f"hub logs {login._KICK_REFUSED_ID} x1", "start hub_kick4"]),
                ("room", [*hub_first, "start match + owner", match_ready, "owner logs Hub.LobbyEntered x1", "start guest"]),
                ("cards_return", [*hub_first, "start match + returning", match_ready, "hub logs Hub.CardSeatTaken x1", "start partner"])):
            with self.subTest(session="login-connect", mode=mode):
                self.assertEqual(_record_launch_order(login.LoginConnectSessionCommand, mode=mode), expected)
        server_ready = f"server logs {services} x1"
        for mode, expected in (
                ("run", ["start server + client"]),
                ("people", ["start server + client1 + client2"]),
                ("raid", ["start server + client1 + client2"]),
                ("friends", ["start server + client1 + client2"]),
                ("chat", ["start server + client1", server_ready, "client1 logs Hub.ChatStepAnswered x1", "start client2"]),
                ("lobby", ["start server + client1", server_ready, "client1 logs Hub.LobbyEntered x1", "start client2", "client2 logs Hub.LobbyEntered x1", "start client3"])):
            with self.subTest(session="online-service", mode=mode):
                self.assertEqual(_record_launch_order(OnlineServiceSessionCommand, mode=mode, server_config=process_session.HUB_SERVER_CONFIG), expected)
        for command, arguments in ((HubMatchSessionCommand, {"game": "fighting"}), (LockstepSessionCommand, {"mode": "run"}), (HideSeekSessionCommand, {"mode": "run"})):
            with self.subTest(session=command.name):
                self.assertEqual(_record_launch_order(command, **arguments), ["start host + client"])

    def test_destruction_hashes_are_compared_by_event_count(self) -> None:
        server = _hash_line("server", 1, "aa") + _hash_line("server", 3, "cc")
        self.assertEqual(compare_logs(server, _hash_line("client", 1, "aa") + _hash_line("client", 2, "bb") + _hash_line("client", 3, "cc")).problems, [])
        self.assertIn("hash mismatch", compare_logs(server, _hash_line("client", 1, "ab") + _hash_line("client", 3, "cc")).problems[0])
        self.assertIn("the server never reached", compare_logs(server, _hash_line("client", 3, "cc") + _hash_line("client", 4, "dd")).problems[0])
        self.assertIn("client stopped", compare_logs(server, _hash_line("client", 1, "aa")).problems[0])
        self.assertIn("nothing was compared", compare_logs(server, "").problems[0])

    def test_a_mismatched_client_must_end_at_a_server_hash(self) -> None:
        find = destruction_session.find_unreached_problems
        server = _hash_line("server", 1, "aa") + _hash_line("server", 2, "bb")
        mismatched = _hash_line("client", 1, "aa") + _hash_line("client", 2, "xx") + _hash_line("client", 3, "yy")
        recovered = mismatched + _hash_line("client", 2, "bb")
        later = server + _hash_line("server", 5, "ee")
        self.assertEqual(find(server, recovered, server), [])
        self.assertEqual(find(later, recovered, server), [])  # 클라이언트가 끝난 뒤 난 사건
        self.assertEqual(find(later, recovered + _hash_line("client", 4, "dd"), server), [])  # 서버가 한 줄로 묶은 사건들 사이에서 끝남
        self.assertIn("the server was already at 5", find(later, recovered, later)[0])  # 클라이언트가 적용을 멈춤
        self.assertIn("the server only reached 2", find(server, mismatched, server)[0])
        self.assertIn("hash xx at events=2 on the client but the server had bb", find(server, mismatched + _hash_line("client", 2, "xx"), server)[0])
        self.assertIn("nothing was compared", find(later, _hash_line("client", 4, "dd"), server)[0])
        self.assertIn("the client has nothing", find(server, "", server)[0])
        self.assertIn("nothing broke", find("", "", "")[0])

    def test_paired_animation_sessions_are_compared_by_session(self) -> None:
        compare = paired_animation_session.compare_logs
        server = "".join(_paired_line("ServerStart", session, session * 0.5) + _paired_line("ServerEnd", session) for session in range(1, 6)) + _paired_line("ServerJoin", 2, 1.25)
        joined = _paired_line("ClientRestore", 2, 1.25) + _paired_line("ClientEnd", 2)
        client = joined + "".join(_paired_line("ClientRestore", session, session * 0.5) + _paired_line("ClientEnd", session) for session in range(3, 6))
        self.assertEqual(compare(server, client).problems, [])
        self.assertIn("never sent", compare(server, client.replace('"anchor":1.25', '"anchor":1.5')).problems[0])
        apart = _paired_line("ClientRestore", 4, 2.0)
        self.assertEqual(compare(server, client.replace(apart, _paired_line("ClientRestore", 4, 2.0, 1.54))).problems, [])
        self.assertIn("the actors of session 4 stand 1.6 m apart", compare(server, client.replace(apart, _paired_line("ClientRestore", 4, 2.0, 1.6))).problems[0])
        self.assertIn("measured no distance", compare(server.replace('"distance":1.5', '"distance":0.0'), client).problems[0])
        self.assertIn("never restored session 4", compare(server, client.replace(_paired_line("ClientRestore", 4, 2.0), "")).problems[0])
        self.assertIn("never ended session 3", compare(server, client.replace(_paired_line("ClientEnd", 3), "")).problems[0])
        self.assertIn("stopped at session 2", compare(server, joined).problems[-1])
        self.assertIn("restored 0 session(s)", compare(server, "").problems[0])

    def test_pair_with_a_client_scenario_closes_the_server_after_the_client(self) -> None:
        """클라이언트를 시나리오로 띄우면 시나리오가 끝난 뒤 서버를 `quit` 으로 닫는다(그래서 서버의 표준 입력을 연다). 시나리오가 없으면 서버가 틱 상한에 끝난 뒤 클라이언트를 닫는다."""
        events: list[str] = []

        def make_child(name: str) -> SimpleNamespace:
            return SimpleNamespace(name=name, wait_for_log=lambda *_: True, wait=lambda _: events.append(f"wait {name}") or True, stop=lambda: events.append(f"stop {name}"))

        class RecordedSession(process_session.MultiProcessSession):
            def start(self, name: str, command: list, **options: object) -> SimpleNamespace:
                events.append(f"start {name} stdin={options.get('stdin', True)}")
                return make_child(name)

            def start_scenario(self, name: str, app: Path, scenario: str, variables: dict | None = None, **options: object) -> SimpleNamespace:
                events.append(f"scenario {name} {scenario} {sorted(variables or {})}")
                return make_child(name)

        scenario = paired_animation_session._CLIENT_SCENARIO
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(process_session, "get_bin_dir", return_value=Path(folder) / "Bin"):
            for client_scenario, expected in ((scenario, ["start server stdin=True", f"scenario client {scenario} ['gv_firstScene', 'gv_netConnectAddress']", "wait client", "stop server"]),
                                              ("", ["start server stdin=False", "start client stdin=True", "wait server", "stop client"])):
                with self.subTest(client_scenario=client_scenario), RecordedSession("test", "Preset", "Run", budget_seconds=600) as group:
                    events.clear()
                    self.assertIsNotNone(group.run_server_client_pair(Path("Server"), Path("App"), "scene.xml", 10, client_scenario))
                    self.assertEqual(events, expected)
        self.assertIn(scenario, paired_animation_session.CTEST_ITEMS[0].scenarios)

    def test_pair_problems_read_the_report_of_a_scenario_client(self) -> None:
        server = SimpleNamespace(name="server", return_code=0, report_path=None, log=Path("server.log"), text=lambda: "")
        plain = SimpleNamespace(name="client", return_code=3, report_path=None, log=Path("client.log"))
        self.assertEqual(process_session.pair_problems(server, plain), [f"the client exited with code 3 (log: {plain.log})"])
        for list_problem in (["client exited with code 3: Timeout"], []):   # 시나리오 클라이언트의 종료 코드는 보고가 까닭과 함께 한 번만 알린다
            scenario_client = SimpleNamespace(name="client", return_code=3 if list_problem else 0, report_path=Path("client.report.json"), log=Path("client.log"), scenario_problems=lambda: list_problem)
            self.assertEqual(process_session.pair_problems(server, scenario_client), list_problem)

    def test_floor_spots_are_compared_as_numbers(self) -> None:
        rider = SimpleNamespace(name="first", records=lambda: {"F.X": -1.4305115e-06, "F.Z": 2.0})
        near = SimpleNamespace(name="second", records=lambda: {"R.X": 0.1, "R.Z": 2.1})
        far = SimpleNamespace(name="second", records=lambda: {"R.X": 0.1, "R.Z": 2.5})
        self.assertEqual(login_connect_session.find_same_spot_problems(rider, ("F.X", "F.Z"), near, ("R.X", "R.Z")), [])
        self.assertEqual(len(login_connect_session.find_same_spot_problems(rider, ("F.X", "F.Z"), far, ("R.X", "R.Z"))), 1)

    def test_poker_results_of_two_seats_are_compared(self) -> None:
        def seat(winner: float, chips: float) -> SimpleNamespace:
            return SimpleNamespace(records=lambda: {"Hub.CardsWinnerSeat": winner, "Hub.CardsChips": chips})

        self.assertEqual(login_connect_session.find_card_result_problems(seat(1.0, 88.0), seat(1.0, 112.0)), [])
        self.assertEqual(len(login_connect_session.find_card_result_problems(seat(1.0, 88.0), seat(0.0, 100.0))), 2)

    def test_server_config_copy_takes_free_ports(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            field = ScriptMember.ServerConfig
            source, out = Path(folder) / "Source", Path(folder) / "Out"
            source.mkdir()
            out.mkdir()
            (source / "Game.json").write_text(json.dumps({CONFIG_BASE_KEY: "../Base.json", field._gamePort: 1, field._servicePort: 2, "_keep": 3}), encoding="utf-8")
            (source / "Game.online.json").write_text(json.dumps({CONFIG_BASE_KEY: "Base.online.json"}), encoding="utf-8")
            (Path(folder) / "Base.json").write_text(json.dumps({field._adminServicePort: 4}), encoding="utf-8")
            copied, service_port = write_server_config(out, source / "Game.json")
            config = json.loads(copied.read_text(encoding="utf-8"))
            self.assertEqual((config[field._servicePort], config["_keep"]), (service_port, 3))
            self.assertEqual(Path(config[CONFIG_BASE_KEY]), (Path(folder) / "Base.json").resolve())
            online = json.loads((out / "Game.online.json").read_text(encoding="utf-8"))
            self.assertEqual(Path(online[CONFIG_BASE_KEY]), (source / "Base.online.json").resolve())
            self.assertNotIn(config[field._gamePort], (1, 2))
            self.assertNotIn(config.get(field._adminServicePort), (None, 4), "바탕에만 적힌 고정 GM 포트가 사본에 남는다")

    def test_login_server_copy_finds_its_base(self) -> None:
        """허브 서버 설정의 `_base` 는 상대 경로다 - 사본이 그대로 베끼면 서버가 Config.BaseMissing 으로 뜨지 못한다."""
        repository = SCRIPTS_ROOT.parent / process_session.HUB_SERVER_CONFIG
        relative_base = json.loads(repository.read_text(encoding="utf-8"))[CONFIG_BASE_KEY]
        with tempfile.TemporaryDirectory() as folder:
            copied = login_connect_session.write_server(Path(folder), "Hub", 1, 2, {}, {}, {})
            base = Path(json.loads(copied.read_text(encoding="utf-8"))[CONFIG_BASE_KEY])
        self.assertTrue(base.is_absolute())
        self.assertEqual(base, (repository.parent / relative_base).resolve())
        self.assertTrue(base.is_file())

    def test_external_store_replaces_every_store_line_of_the_copy(self) -> None:
        field, cache_field = ScriptMember.ServerConfig, ScriptMember.ServerCacheEntry
        with tempfile.TemporaryDirectory() as folder, RESPCacheServer() as cache_server:
            out, now = Path(folder), [0.0]
            source = SCRIPTS_ROOT.parent / process_session.HUB_SERVER_CONFIG
            store = {ScriptMember.ServerStoreEntry._driver: "sqlite"}
            copied, _ = write_server_config(out, source, store=store, cache=cache_server.make_config_entry("test", lambda: now[0]))
            config, original = json.loads(copied.read_text(encoding="utf-8")), json.loads(source.read_text(encoding="utf-8"))
            self.assertEqual(config[field._mapStore], {name: store for name in original[field._mapStore]})
            self.assertEqual(set(config[field._mapCache]), set(original[field._mapCache]))
            self.assertTrue(all(entry[cache_field._driver] == "resp" for entry in config[field._mapCache].values()))

            database = out / "online.sqlite"
            self.assertEqual(len(find_external_store_problems(database, cache_server.state.command_counts)), 3)
            database.write_bytes(b"x")
            with socket.create_connection(cache_server.server_address) as client, client.makefile("rb") as reply:
                for command in (b"*2\r\n$3\r\nGET\r\n$1\r\nk\r\n", b"*2\r\n$9\r\nSUBSCRIBE\r\n$1\r\nc\r\n"):
                    client.sendall(command)
                    reply.readline()
                self.assertEqual(find_external_store_problems(database, cache_server.state.command_counts), [])

                def ask(*parts: bytes) -> bytes:
                    client.sendall(b"*%d\r\n" % len(parts) + b"".join(b"$%d\r\n%s\r\n" % (len(part), part) for part in parts))
                    return reply.readline()

                for _ in range(5):   # SUBSCRIBE 답의 나머지 줄
                    reply.readline()
                ask(b"SET", b"k", b"v", b"PX", b"5000")
                now[0] = 4.9
                self.assertEqual(ask(b"GET", b"k"), b"$1\r\n")
                reply.readline()
                now[0] = 5.0   # 만료는 준 시계로 잰다
                self.assertEqual(ask(b"GET", b"k"), b"$-1\r\n")

    def test_only_one_saved_file_is_corrupted(self) -> None:
        """직전 세대 사본이 있으면 저장소가 되돌아가 거절을 볼 수 없으므로 고치지 않고 까닭을 낸다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self.assertNotEqual(local_store_session.corrupt_only_file(root, "ghost/kart_*"), "")
            saved = root / "hub/SaveGames/ghost/kart_a.swls"
            saved.parent.mkdir(parents=True)
            saved.write_bytes(bytes(8))
            self.assertEqual(local_store_session.corrupt_only_file(root, "ghost/kart_*"), "")
            self.assertEqual(sum(byte != 0 for byte in saved.read_bytes()), 1)
            (saved.parent / "kart_a.swls.prev").write_bytes(b"old")
            self.assertIn("found", local_store_session.corrupt_only_file(root, "ghost/kart_*"))

    def test_match_servers_are_copies_of_the_hub_config(self) -> None:
        """세션 설정은 저장소 설정의 사본이라 필수 칸이 늘어도 따라온다. 두 서버가 달라야 하는 칸(신원 · 배정 주소 · 게임 서버 여부)과 시드 계정만 본다."""
        online, account, kit = ScriptMember.OnlineServerConfig, ScriptMember.AccountKitConfig, ScriptMember.MatchmakingKitConfig
        hub, match = login_connect_session.make_match_online_configs((("someone", "secret"),), "floor")
        self.assertNotIn(online._publicAddress, hub)
        self.assertEqual((match[online._publicAddress], match[online._serverKind]), ("127.0.0.1", "floor"))
        self.assertNotEqual(hub[online._serverID], match[online._serverID])
        self.assertEqual([config[online._mapKit]["matchmaking"][kit._bGameServer] for config in (hub, match)], [False, True])
        self.assertEqual([len(config[online._mapKit]["account"][account._listSeedTestAccount]) for config in (hub, match)], [1, 0])
        repository = json.loads((SCRIPTS_ROOT.parent / process_session.HUB_SERVER_CONFIG).with_suffix(".online.json").read_text(encoding="utf-8"))
        self.assertEqual(set(hub), set(repository) - {online._publicAddress})
        self.assertEqual(set(match[online._mapKit]["matchmaking"]), set(repository[online._mapKit]["matchmaking"]))

    def test_bots_config_raises_only_the_shared_address_limits(self) -> None:
        """봇은 한 주소에서 함께 로그인한다 - 상한은 사본에서만 봇 수보다 크고, 티켓은 봇이 청하는 서버 이름을 가리킨다."""
        online, account = ScriptMember.OnlineServerConfig, ScriptMember.AccountKitConfig
        config = login_connect_session.make_bots_online_config()
        login = config[online._mapKit]["account"][account._login]
        self.assertGreater(config[online._maxConnectionsPerRemote], login_connect_session._BOT_COUNT)
        self.assertGreater(config[online._requestBurstPerRemote], login_connect_session._BOT_COUNT)
        self.assertGreater(login[ScriptMember.LoginSettings._attemptBurst], login_connect_session._BOT_COUNT)
        self.assertEqual(config[online._mapKit]["gameConnect"][ScriptMember.AccountGameConnectKitConfig._serverName], login_connect_session._MMO_SERVER_NAME)
        self.assertTrue((SCRIPTS_ROOT.parent / login_connect_session._BOT_SCENARIO).is_file())

    def test_telemetry_run_failure_is_a_problem(self) -> None:
        """기다린 줄이 오지 않은 실행은 판정 문제로 남는다(찍기만 하면 수신기 판정만으로 OK 가 났다). 띄우는 것은 곧 끝나는 이 파이썬이다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Bin").mkdir()
            with mock.patch.object(process_session, "get_bin_dir", return_value=root / "Bin"):
                problems: list[str] = []
                with process_session.MultiProcessSession("test", "Preset", "Run", budget_seconds=120) as group:
                    telemetry_session.run_once(group, Path(sys.executable), 1, 1, True, {}, problems)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("run 1 logged no", problems[0])

    def test_refused_crash_report_stays_queued(self) -> None:
        """거절당한 크래시 묶음은 보낼 줄에 시도 수 1 로 남아야 한다. 새 묶음이 없거나 상태 · 시도 수가 다르면 문제다."""
        def manifest(state: str, attempts: int) -> dict:
            return {CrashReportManifestKey.state: state, CrashReportManifestKey.attempts: attempts}

        old = {"old": manifest("local", 0)}
        for after, session, problem_count in (({"new": manifest("queued", 1)}, "new", 0), ({"new": manifest("sent", 0)}, "new", 1), ({"new": manifest("queued", 0)}, "new", 1), ({}, "", 1)):
            problems: list[str] = []
            self.assertEqual(telemetry_session.find_refused_report(old, {**old, **after}, problems), session)
            self.assertEqual(len(problems), problem_count, problems)

    def test_replay_session_reads_every_exit_code(self) -> None:
        for broken, expected in (("none", ""), ("no-file", "was not written"), ("diverges", "play exited with code 10, expected 0"), ("reads-cut", "cut exited with code 0, expected 11"),
                                 ("fails-at-quit", "quit exited with code 10, expected 0"), ("late", "unwritable exited with code 0, expected 10")):
            with self.subTest(broken=broken), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                (root / "Bin").mkdir()
                fake_server = root / "server.py"
                fake_server.write_text(_FAKE_REPLAY_SERVER, encoding="utf-8")
                with mock.patch.object(process_session, "get_bin_dir", return_value=root / "Bin"):
                    with process_session.MultiProcessSession("test", "Preset", "Run", budget_seconds=120) as group:
                        problems = replay_session.find_replay_problems(group, [sys.executable, fake_server, broken])
                self.assertEqual(problems == [], expected == "", problems)
                self.assertIn(expected, "\n".join(problems))

    def test_every_item_session_ends_before_its_ctest_timeout(self) -> None:
        for item in read_items():
            self.assertGreater(item.session_seconds, 0, item.test_name)
            self.assertLess(item.session_seconds, item.timeout_seconds, item.test_name)

    def test_every_item_names_existing_scenarios_once(self) -> None:
        list_item = read_items()
        self.assertEqual(len({item.test_name for item in list_item}), len(list_item))
        list_scenario = [scenario for item in list_item for scenario in item.scenarios]
        self.assertEqual(len(set(list_scenario)), len(list_scenario))
        for scenario in list_scenario:
            self.assertTrue((SCRIPTS_ROOT.parent / make_scenario_path(scenario)).is_file(), scenario)


if __name__ == "__main__":
    unittest.main()
