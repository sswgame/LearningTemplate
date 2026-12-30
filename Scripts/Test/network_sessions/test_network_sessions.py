"""
Scripts/Test/network_sessions/test_network_sessions.py

여러 프로세스 네트워크 실행(`Scripts/network_sessions`)의 회귀 검사 — 프레임 장벽 조정자, 프로세스 묶음 실행기, 세션 명령의 판정. 게임 프로세스는 띄우지 않고 파이썬으로 흉내 낸다.

실행: python -X utf8 Scripts/Test/network_sessions/test_network_sessions.py (CTest `Scripts.NetworkSessions`).
"""

from __future__ import annotations

import json
import socket
import sys
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.app_run import count_id, free_port, payloads, problem_lines  # noqa: E402
from common.config_file import CONFIG_BASE_KEY  # noqa: E402
from common.content_layout import make_scenario_path  # noqa: E402
from common.key_tables import CrashReportManifestKey, DestructionHashLineKey, PairedAnimationEventLineKey, ScriptMember, make_scenario_report  # noqa: E402
from common.project_constants import DIR_AUTOMATION  # noqa: E402
from common.run_process import ExitCode, run_process, wait_until  # noqa: E402
from common.script_command import Command, CommandError, ScriptContext  # noqa: E402
from network_sessions import game_sessions, login_connect_session, process_session  # noqa: E402
from network_sessions.game_sessions import HideSeekSessionCommand, HubMatchSessionCommand, LockstepSessionCommand, compare_destruction_logs  # noqa: E402
from network_sessions.online_service_session import OnlineServiceSessionCommand, find_external_store_problems, write_server_config  # noqa: E402
from network_sessions.process_session import ChildProcess, FrameBarrier, Launch, MultiProcessSession, RESPCacheServer, read_items, report  # noqa: E402


# ------------------------------------------------------------------------------
# 프레임 장벽 조정자(network_sessions/process_session.py) 회귀 검사 — 둘 · 셋 참가, 다른 프레임 길이, 늦은 참가와 시작 시각, 중간 이탈, 죽음, 멈춤 시한, 벽시계에 묶이지 않는 속도, 조금씩 나아가기.
# ------------------------------------------------------------------------------
_FRAME = 16_666_700   # 1/60 초(ns)
_HELD_SECONDS = 0.15  # 이 시간 동안 `go` 가 없으면 세워 둔 것으로 본다


class _Peer:
    def __init__(self, barrier: FrameBarrier, name: str) -> None:
        host, port = barrier.address.split(":")
        self.name = name
        self.socket = socket.create_connection((host, int(port)), timeout=5)

    def done(self, nanos: int = _FRAME) -> None:
        self.socket.sendall(f"done {self.name} {nanos}\n".encode())

    def released(self, seconds: float = 5.0) -> bool:
        self.socket.settimeout(seconds)
        try:
            return self.socket.recv(64).startswith(b"go")
        except TimeoutError:
            return False


class FrameBarrierTest(unittest.TestCase):
    def _barrier(self, *names: str, stall_seconds: float = 30.0) -> tuple[FrameBarrier, list[_Peer]]:
        barrier = FrameBarrier(stall_seconds=30.0)   # 참가는 넉넉한 시한으로 받는다 — 짧은 시한(0.3 초)이면 부하가 큰 기계에서 참가 보고가 닿기 전에 멈춘 것으로 빠졌다
        self.addCleanup(barrier.close)
        for name in names:
            barrier.expect(name)
        peers = [_Peer(barrier, name) for name in names]
        for peer in peers:
            self.addCleanup(peer.socket.close)
        self._join(*peers)
        barrier._stall_seconds = stall_seconds
        return barrier, peers

    def _join(self, *peers: _Peer) -> None:
        for peer in peers:
            peer.done(0)
        for peer in peers:
            self.assertTrue(peer.released())

    def test_nobody_runs_ahead_of_the_slowest(self) -> None:
        _, (first, second, third) = self._barrier("first", "second", "third")
        first.done()
        second.done()
        self.assertFalse(first.released(_HELD_SECONDS))   # 셋째가 아직이다
        third.done()
        self.assertTrue(first.released() and second.released() and third.released())
        first.done()
        self.assertFalse(first.released(_HELD_SECONDS))

    def test_participants_with_different_frame_lengths_stay_on_time(self) -> None:
        _, (server, client) = self._barrier("server", "client")
        server.done(2 * _FRAME)
        client.done(_FRAME)
        self.assertTrue(client.released())
        self.assertFalse(server.released(_HELD_SECONDS))   # 클라이언트가 아직 한 프레임 뒤다
        client.done(_FRAME)
        self.assertTrue(server.released() and client.released())

    def test_expected_participant_holds_the_others_until_joined(self) -> None:
        barrier, (first,) = self._barrier("first")
        for _ in range(3):
            first.done()
            self.assertTrue(first.released())
        origin = barrier.expect("late")
        first.done()
        self.assertFalse(first.released(_HELD_SECONDS))
        late = _Peer(barrier, "late")
        self.addCleanup(late.socket.close)
        late.done(0)
        self.assertTrue(late.released())   # 적힌 때의 시각(세 프레임)에서 시작한다
        self.assertFalse(first.released(_HELD_SECONDS))
        late.done()
        self.assertTrue(first.released() and late.released())
        late.socket.close()
        first.done()
        self.assertTrue(first.released())
        self.assertEqual(5 * _FRAME // 1_000_000 - 3 * _FRAME // 1_000_000, barrier.expect("later") - origin)   # 시작 유닉스 시각도 같은 시계다

    def test_the_clock_goes_on_after_everyone_left(self) -> None:
        barrier, (first,) = self._barrier("first")
        first.done(1_000_000_000)
        self.assertTrue(first.released())
        first.socket.close()
        self.assertTrue(wait_until(lambda: not barrier._map_participant, 5))
        self.assertEqual(1.0, barrier.clock())
        origin = barrier._unix_start
        self.assertEqual(origin + 1000, barrier.expect("next"))   # 다음에 띄우는 프로세스의 시각이 되돌아가지 않는다

    def test_a_leaving_participant_releases_the_others(self) -> None:
        _, (first, second) = self._barrier("first", "second")
        first.done()
        second.socket.close()
        self.assertTrue(first.released())

    def test_dead_process_never_joined_is_dropped(self) -> None:
        barrier, (first,) = self._barrier("first")
        alive = [True]
        barrier.expect("crashing")
        barrier.watch("crashing", lambda: alive[0])
        first.done()
        self.assertFalse(first.released(_HELD_SECONDS))
        alive[0] = False
        self.assertTrue(first.released())
        self.assertEqual([], barrier.problems)

    def test_a_stalled_participant_is_named_and_dropped(self) -> None:
        barrier, (first, _stuck) = self._barrier("first", "stuck", stall_seconds=0.3)
        first.done()
        self.assertTrue(first.released())
        self.assertEqual(1, len(barrier.problems))
        self.assertIn("'stuck'", barrier.problems[0])

    def test_nobody_waits_for_the_wall_clock(self) -> None:
        for names in (("server",), ("server", "client")):
            with self.subTest(names=names):
                barrier, peers = self._barrier(*names)
                start = time.monotonic()
                for _ in range(20):
                    for peer in peers:
                        peer.done(10_000_000_000)
                    self.assertTrue(all(peer.released() for peer in peers))
                self.assertEqual(200.0, barrier.clock())
                self.assertLess(time.monotonic() - start, 60)   # 시뮬레이션 200 초

    def test_advance_stops_at_its_limit_until_clear_limit(self) -> None:
        barrier, (first, second) = self._barrier("first", "second")
        barrier.advance(2 * _FRAME / 1e9)   # 아직 아무도 끝내지 않아 벽시계 시한에 돌아온다. 한계는 남는다
        for frame in range(2):
            first.done()
            second.done()
            if frame == 0:
                self.assertTrue(first.released() and second.released())
        self.assertTrue(wait_until(lambda: barrier.clock() == 2 * _FRAME / 1e9, 5))   # 마지막 보고는 `go` 가 없어 조정자가 읽었는지 시각으로 안다
        self.assertFalse(first.released(_HELD_SECONDS) or second.released(_HELD_SECONDS))
        barrier.clear_limit()
        self.assertTrue(first.released() and second.released())

    def test_others_hold_when_the_awaited_participant_leaves(self) -> None:
        barrier, (server, client, other) = self._barrier("server", "client", "other")
        barrier.hold_after("client")
        other.socket.close()   # 기다리지 않는 참가자가 나가는 것은 아무도 세우지 않는다
        for _ in range(2):
            server.done()
            client.done()
            self.assertTrue(server.released() and client.released())
        server.done()
        client.socket.close()
        self.assertFalse(server.released(_HELD_SECONDS))
        barrier.hold_after("client")   # 이미 나갔다
        self.assertFalse(server.released(_HELD_SECONDS))
        barrier.clear_limit()
        self.assertTrue(server.released())
        for _ in range(3):
            server.done()
            self.assertTrue(server.released())

    def test_a_new_participant_releases_the_held(self) -> None:
        barrier, (server, client) = self._barrier("server", "client")
        barrier.hold_after("client")
        client.socket.close()
        server.done()
        self.assertFalse(server.released(_HELD_SECONDS))
        barrier.expect("late")
        late = _Peer(barrier, "late")
        self.addCleanup(late.socket.close)
        late.done(0)
        self.assertTrue(late.released())


# ------------------------------------------------------------------------------
# 프로세스 묶음 실행기(network_sessions/process_session.py) 회귀 검사 — 로그 줄 기다리기 · 함께 띄우기 · 표준 입력 명령 · quit 정상 종료 · 블록을 나갈 때 남은 프로세스 멈추기 ·
# 없는 실행 파일 거절 · 허용 밖 경고 줄 모으기 · 판정 종료 코드.
# ------------------------------------------------------------------------------
# 준비 줄을 찍고 표준 입력 줄을 되울리다 quit 에 0 으로 끝나는 자식.
_ECHO_CHILD = "import sys\nprint('[t] [x] [Info] - [id:Child.Ready] ready', flush=True)\nfor line in sys.stdin:\n    print('[t] [x] [Info] - [id:Child.Got] ' + line.strip(), flush=True)\n    if line.strip() == 'quit':\n        sys.exit(0)\n"
_SLEEPING_CHILD = [sys.executable, "-c", "import time\ntime.sleep(600)"]


class MultiProcessSessionTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        root = Path(self._folder.name)
        (root / "Bin").mkdir()
        self._patches = [mock.patch.object(process_session, "get_bin_dir", return_value=root / "Bin")]
        for patch in self._patches:
            patch.start()

    def tearDown(self) -> None:
        for patch in self._patches:
            patch.stop()
        self._folder.cleanup()

    def test_each_child_starts_with_its_own_empty_user_data(self) -> None:
        stale = Path(self._folder.name) / "Bin" / DIR_AUTOMATION / "UserData" / "Run" / "child" / "slot0.info"
        stale.parent.mkdir(parents=True)
        stale.write_text("old build", encoding="utf-8")   # 앞선 실행이 남긴 세이브
        printer = "import os\nprint(os.environ['SW_USER_DATA_ROOT'])\nprint(len(os.listdir(os.environ['SW_USER_DATA_ROOT'])))"
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            first = group.start("child", [sys.executable, "-c", printer], stdin=False)
            second = group.start("other", [sys.executable, "-c", printer], stdin=False)
            first.process.wait(30)
            second.process.wait(30)
        first_lines = first.text().split()
        second_lines = second.text().split()
        self.assertEqual(str(stale.parent), first_lines[0])
        self.assertEqual("0", first_lines[1])              # 남은 세이브가 지워졌다
        self.assertNotEqual(first_lines[0], second_lines[0])

    def test_a_scenario_never_shares_a_user_settings_file(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            with self.assertRaises(ValueError):
                group.start_scenario("host", Path(sys.executable), "a.scenario.xml", {"gv_userSettingsFile": group.out_dir / "host.usersettings.json"})

    def test_wait_send_and_quit(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            child = group.start("child", [sys.executable, "-c", _ECHO_CHILD])
            self.assertTrue(child.wait_for_log("Child.Ready", 30))
            child.send("hello")
            self.assertTrue(child.wait_for_log("Child.Got", 30))
            child.send("again")
            self.assertTrue(child.wait_for_log("Child.Got", 30, 2))
            child.stop(timeout_seconds=30)
        self.assertEqual(child.return_code, 0)
        self.assertIn("[id:Child.Got] quit", child.text())
        self.assertEqual(child.log, Path(self._folder.name) / "Bin" / DIR_AUTOMATION / "Run" / "child.log")

    def test_start_together_has_everyone_expected_before_anyone_is_spawned(self) -> None:
        """함께 띄우는 참가자는 모두 프레임 장벽에 적힌 뒤에 뜬다 — 먼저 뜬 쪽이 붙어 혼자 앞서 가지 않고, 모두 같은 시각에서 시작한다. 준비 줄은 남이 붙기 전에도 기다려진다."""
        events: list[str] = []
        list_command: list[list[str]] = []
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600, frame_barrier=True) as group:
            expect, spawn = group.barrier.expect, process_session.spawn_process

            def record_expect(name: str) -> int:
                events.append(f"expect {name}")
                return expect(name)

            def record_spawn(list_argument: list[str], **options: object) -> object:
                events.append("spawn")
                list_command.append(list_argument)
                return spawn(list_argument, **options)

            with mock.patch.object(group.barrier, "expect", record_expect), mock.patch.object(process_session, "spawn_process", record_spawn):
                list_child = group.start_together(Launch("server", [sys.executable, "-c", _ECHO_CHILD], ready_log_id="Child.Ready"),
                                                  *(Launch(name, _SLEEPING_CHILD, stdin=False) for name in ("first", "second")))
        self.assertEqual(events, ["expect server", "expect first", "expect second", "spawn", "spawn", "spawn"])
        self.assertEqual([child.name for child in list_child], ["server", "first", "second"])
        self.assertEqual(len({argument for command in list_command for argument in command if argument.startswith("-gv_frameBarrierUnixTime=")}), 1)

    def test_start_together_stops_without_the_ready_line(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            server, = group.start_together(Launch("server", [sys.executable, "-c", _ECHO_CHILD], ready_log_id="Child.Ready"))
            self.assertEqual(server.count_log("Child.Ready"), 1)
            server.stop(timeout_seconds=30)
            with self.assertRaises(CommandError) as raised:
                group.start_together(Launch("broken", [sys.executable, "-c", "print('bye')"], stdin=False, ready_log_id="Child.Ready"))
        self.assertIn("broken never logged Child.Ready", str(raised.exception))

    def test_start_together_needs_the_frame_barrier(self) -> None:
        """장벽이 없으면 먼저 뜬 쪽이 상대가 서기를 기다리지 않는다 — 여럿을 받지 않고 아무것도 띄우지 않는다."""
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            for independent in (False, True):   # 하나라도 상대가 있으면 거절한다
                with self.assertRaises(ValueError):
                    group.start_together(Launch("server", _SLEEPING_CHILD), Launch("client", _SLEEPING_CHILD, independent=independent))
            self.assertEqual(list(group.out_dir.iterdir()), [])

    def test_independent_launches_skip_the_barrier_and_do_not_stop_each_other(self) -> None:
        """서로 모르는 실행(`Launch.independent`)은 장벽 없이 함께 뜨고, 하나가 져도 남과 뒤에 띄운 프로세스의 기다림은 그치지 않는다."""
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            failed, alive = group.start_together(Launch("failed", [sys.executable, "-c", "raise SystemExit(3)"], stdin=False, independent=True),
                                                 Launch("alive", [sys.executable, "-c", _ECHO_CHILD], independent=True))
            self.assertTrue(failed.wait(60))
            later = group.start("later", [sys.executable, "-c", _ECHO_CHILD])
            for child in (alive, later):
                self.assertTrue(child.wait_for_log("Child.Ready", 60))
                self.assertIsNone(child.find_lost_peer())
                child.stop(timeout_seconds=30)
                self.assertIsNone(child.lost_peer)

    def test_wait_for_stops_when_the_process_exits(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            child = group.start("child", [sys.executable, "-c", "print('bye')"], stdin=False)
            self.assertFalse(child.wait_for_log("Child.Never", 30))
            self.assertTrue(child.wait(30))

    def test_waiting_stops_at_once_when_a_peer_fails(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            failed = group.start("failed", [sys.executable, "-c", "import sys\nsys.exit(3)"], stdin=False, report_path=group.out_dir / "failed.report.json")
            waiting = group.start("waiting", [sys.executable, "-c", "import time\ntime.sleep(600)"], stdin=False, report_path=group.out_dir / "waiting.report.json")
            started = time.monotonic()
            self.assertFalse(waiting.wait(300))
            self.assertFalse(waiting.wait_for_log("Child.Never", 300))
            self.assertLess(time.monotonic() - started, 120)
            self.assertIs(waiting.lost_peer, failed)
            self.assertEqual(waiting.scenario_problems(), [f"waiting was stopped because failed ended first with code 3 (log: {failed.log})"])

    def test_passed_scenario_peer_is_not_lost(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            passed = group.start("passed", [sys.executable, "-c", "print('bye')"], stdin=False, report_path=group.out_dir / "passed.report.json")
            server = group.start("server", [sys.executable, "-c", _ECHO_CHILD])
            self.assertTrue(passed.wait(60))
            self.assertTrue(server.wait_for_log("Child.Ready", 60))
            self.assertIsNone(server.find_lost_peer())
            server.stop(timeout_seconds=30)
            self.assertFalse(server.ended_early())   # 실행기가 멈췄다

    def test_server_ending_by_itself_is_lost(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            server = group.start("server", [sys.executable, "-c", "print('bye')"], stdin=False)
            client = group.start("client", [sys.executable, "-c", "import time\ntime.sleep(600)"], stdin=False, report_path=group.out_dir / "client.report.json")
            self.assertFalse(client.wait(300))
            self.assertIs(client.lost_peer, server)

    def test_session_budget_cuts_every_wait(self) -> None:
        """기다림마다 시한이 길어도 묶음 마감(`budget_seconds`)에서 그친다 — 기다림의 합이 ctest TIMEOUT 을 넘지 않게."""
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=2) as group:
            first = group.start("first", [sys.executable, "-c", "import time\ntime.sleep(600)"], stdin=False)
            started = time.monotonic()
            self.assertFalse(first.wait_for_log("Child.Never", 300))
            self.assertFalse(first.wait(300))
            second = group.start("second", [sys.executable, "-c", "import time\ntime.sleep(600)"], stdin=False)
            self.assertFalse(second.wait(300), "마감 뒤에 띄운 프로세스도 기다리지 않는다")
            self.assertLess(time.monotonic() - started, 60)
        self.assertIsNotNone(first.return_code)
        self.assertIsNotNone(second.return_code)

    def test_leaving_the_block_stops_running_processes(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            child = group.start("child", [sys.executable, "-c", "import time\ntime.sleep(600)"], stdin=False)
        self.assertIsNotNone(child.return_code)

    def test_missing_executable_is_rejected(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            self.assertIsNone(group.require("NoSuchProgram"))

    def test_problem_lines_and_report(self) -> None:
        text = "[t] [s] [Info] - fine\n[t] [s] [Warning] - [id:A.Allowed] one\n[t] [s] [Error] [tick=3] - [id:A.Broken] two - dash\n[Error] [id:A.Assert] f.cpp:3: x\n -> f.cpp:4\n"
        problems = problem_lines("server", text, frozenset({"A.Allowed"}))
        self.assertEqual(problems, ["server log: [Error] A.Broken: two - dash", "server log: [Error] A.Assert: f.cpp:3: x"])
        self.assertEqual(report("test", problems, [], "ok"), ExitCode.FAILURE)
        self.assertEqual(report("test", [], [], "ok"), ExitCode.PASSED)

    def test_ids_and_json_payloads(self) -> None:
        text = '[t] [s] [Info] - [id:A.Value] {"x":-1.4305115e-06}\n[t] [s] [Info] - [id:A.Other] x\n'
        self.assertEqual(count_id(text, "A.Value"), 1)
        self.assertEqual(payloads(text, "A.Value"), [{"x": -1.4305115e-06}])
        with self.assertRaises(ValueError):
            payloads(text, "A.Other")

    def test_scenario_report_records_and_failure(self) -> None:
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            child = group.start("child", [sys.executable, "-c", "raise SystemExit(10)"], stdin=False)
            child.report_path = group.out_dir / "child.report.json"
            child.report_path.write_text(json.dumps(make_scenario_report({"name": "child", "result": "Failed", "startedAtUnixMs": 1,
                                                                          "records": [{"frame": 3, "watch": "Hub.PawnFloorX", "value": "-1.4305115e-06", "measured": False},
                                                                                      {"frame": 4, "watch": "Object.X(Player)", "value": "2", "measured": False}],
                                                                          "failureType": "WatchMismatch", "reason": "why", "step": "step 4",
                                                                          "unhandledLogs": ["[Warning] (id=A.Lost) lost"]})), encoding="utf-8")
            child.wait(30)
        self.assertEqual(child.records(), {"Hub.PawnFloorX": -1.4305115e-06, "Object.X(Player)": 2.0})
        self.assertIn("WatchMismatch why at step 4", child.scenario_problems()[0])
        self.assertEqual(child.scenario_problems()[1:], ["child log: [Warning] (id=A.Lost) lost"])
        self.assertEqual(ChildProcess("none", child.process, child.log).records(), {})

    def test_exit_zero_without_report_is_a_crash(self) -> None:
        # 띄운 단계(하나) 대 보고로 센다 — 종료 코드 0 이어도 보고가 없거나 형식이 다르면 통과가 아니다(`read_stage_runs`).
        with MultiProcessSession("test", "Preset", "Run", budget_seconds=600) as group:
            child = group.start("child", [sys.executable, "-c", "print('bye')"], stdin=False, report_path=group.out_dir / "child.report.json", scenario="a.scenario")
            child.wait(30)
            self.assertIn("Crash", child.scenario_problems()[0])
            child.report_path.write_text(json.dumps({"records": []}), encoding="utf-8")
            self.assertIn("Crash", child.scenario_problems()[0])
            child.report_path.write_text(json.dumps(make_scenario_report({"name": "child", "result": "Passed", "startedAtUnixMs": 1, "records": []})), encoding="utf-8")
            self.assertEqual(child.scenario_problems(), [])

    def test_free_port_can_be_bound(self) -> None:
        for category in (socket.SOCK_DGRAM, socket.SOCK_STREAM):
            with self.subTest(category=category), socket.socket(socket.AF_INET, category) as probe:
                probe.bind(("127.0.0.1", free_port(category)))

    def test_free_port_is_not_given_to_another_process(self) -> None:
        """서버가 아직 묶지 않은 번호도 나란히 도는 세션이 받지 않는다 — 두 프로세스에게 번호 하나만 고르게 해 본다."""
        port = free_port(socket.SOCK_STREAM)
        for category in ("SOCK_STREAM", "SOCK_DGRAM"):
            other = ("import socket, sys\nsys.path.insert(0, sys.argv[1])\nfrom common import app_run\n"
                     f"app_run._LAUNCH_PORTS = range({port}, {port + 1})\ntry:\n    print(app_run.free_port(socket.{category}))\nexcept OSError:\n    print('taken')")
            result = run_process([sys.executable, "-X", "utf8", "-c", other, str(Path(__file__).resolve().parents[3] / "Scripts")], timeout_seconds=60)
            self.assertEqual(result.stdout.strip(), "taken", result.stderr)

    def test_sessions_with_the_same_last_folder_keep_their_own_user_data(self) -> None:
        printer = "import os\nprint(os.environ['SW_USER_DATA_ROOT'])"
        list_root = []
        for out_name in ("NetPairRun/room", "OnlineLocalRun/room"):
            with MultiProcessSession("test", "Preset", out_name, budget_seconds=600) as group:
                child = group.start("client", [sys.executable, "-c", printer], stdin=False)
                child.process.wait(30)
            list_root.append(child.text().strip())
        self.assertNotEqual(*list_root)


# ------------------------------------------------------------------------------
# 여러 프로세스 실행기의 판정 회귀 검사 — 파괴 해시 로그(JSON 본문) 맞대기, 바닥 위 자리 견주기(보고 records), 서버 설정 사본의 빈 포트, 서버 리플레이의 종료 코드 판정, ctest 항목 모으기.
# ------------------------------------------------------------------------------
SCRIPTS_ROOT = Path(__file__).resolve().parents[3] / "Scripts"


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
                ("kick", [*hub_first, "start match + hub_kick1 + hub_kick2", match_ready, f"hub logs {login._HUB_ENTERED_ID} x2", "start hub_kick3",
                          f"hub logs {login._KICK_REFUSED_ID} x1", "start hub_kick4"]),
                ("room", [*hub_first, "start match + owner", match_ready, "owner logs JoinedLobby.Entered x1", "start guest"]),
                ("cards_return", [*hub_first, "start match + returning", match_ready, "hub logs Hub.CardSeatTaken x1", "start partner"]),
                ("mod_refusal", ["start 0_app + 1_app + 2_app + 3_server"])):
            with self.subTest(session="login-connect", mode=mode):
                self.assertEqual(_record_launch_order(login.LoginConnectSessionCommand, mode=mode), expected)
        server_ready = f"server logs {services} x1"
        for mode, expected in (
                ("run", ["start server + client"]),
                ("people", ["start server + client1 + client2"]),
                ("raid", ["start server + client1 + client2"]),
                ("friends", ["start server + client1 + client2"]),
                ("chat", ["start server + client1", server_ready, "client1 logs Hub.ChatStepAnswered x1", "start client2"]),
                ("lobby", ["start server + client1", server_ready, "client1 logs JoinedLobby.Entered x1", "start client2", "client2 logs JoinedLobby.Entered x1", "start client3"])):
            with self.subTest(session="online-service", mode=mode):
                self.assertEqual(_record_launch_order(OnlineServiceSessionCommand, mode=mode, server_config=process_session.HUB_SERVER_CONFIG), expected)
        for command, arguments in ((HubMatchSessionCommand, {"game": "fighting"}), (LockstepSessionCommand, {"mode": "run"}), (HideSeekSessionCommand, {"mode": "run"})):
            with self.subTest(session=command.name):
                self.assertEqual(_record_launch_order(command, **arguments), ["start host + client"])
        # 고스트 파일 변조는 파일이 없는 흉내에서 건너뛴다 — 읽기 둘은 기록 실행 뒤에 함께 띄운다
        with self.subTest(session="local-store"), mock.patch.object(game_sessions, "corrupt_only_file", return_value=""):
            self.assertEqual(_record_launch_order(game_sessions.LocalStoreSessionCommand, mode="ghost"), ["start record", "start load + broken"])

    def test_destruction_hashes_are_compared_by_event_count(self) -> None:
        server = _hash_line("server", 1, "aa") + _hash_line("server", 3, "cc")
        self.assertEqual(compare_destruction_logs(server, _hash_line("client", 1, "aa") + _hash_line("client", 2, "bb") + _hash_line("client", 3, "cc")).problems, [])
        self.assertIn("hash mismatch", compare_destruction_logs(server, _hash_line("client", 1, "ab") + _hash_line("client", 3, "cc")).problems[0])
        self.assertIn("the server never reached", compare_destruction_logs(server, _hash_line("client", 3, "cc") + _hash_line("client", 4, "dd")).problems[0])
        self.assertIn("client stopped", compare_destruction_logs(server, _hash_line("client", 1, "aa")).problems[0])
        self.assertIn("nothing was compared", compare_destruction_logs(server, "").problems[0])

    def test_a_mismatched_client_must_end_at_a_server_hash(self) -> None:
        find = game_sessions.find_unreached_problems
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
        compare = game_sessions.compare_paired_animation_logs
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

        scenario = game_sessions._PAIRED_ANIMATION_CLIENT_SCENARIO
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(process_session, "get_bin_dir", return_value=Path(folder) / "Bin"):
            for client_scenario, expected in ((scenario, ["start server stdin=True", f"scenario client {scenario} ['gv_firstScene', 'gv_netConnectAddress']", "wait client", "stop server"]),
                                              ("", ["start server stdin=False", "start client stdin=True", "wait server", "stop client"])):
                with self.subTest(client_scenario=client_scenario), RecordedSession("test", "Preset", "Run", budget_seconds=600) as group:
                    events.clear()
                    self.assertIsNotNone(group.run_server_client_pair(Path("Server"), Path("App"), "scene.xml", 10, client_scenario))
                    self.assertEqual(events, expected)
        self.assertIn(scenario, game_sessions._PAIRED_ANIMATION_ITEM.scenarios)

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
            self.assertNotEqual(game_sessions.corrupt_only_file(root, "ghost/kart_*"), "")
            saved = root / "hub/SaveGames/ghost/kart_a.swls"
            saved.parent.mkdir(parents=True)
            saved.write_bytes(bytes(8))
            self.assertEqual(game_sessions.corrupt_only_file(root, "ghost/kart_*"), "")
            self.assertEqual(sum(byte != 0 for byte in saved.read_bytes()), 1)
            (saved.parent / "kart_a.swls.prev").write_bytes(b"old")
            self.assertIn("found", game_sessions.corrupt_only_file(root, "ghost/kart_*"))

    def test_match_servers_are_copies_of_the_hub_config(self) -> None:
        """세션 설정은 저장소 설정의 사본이라 필수 칸이 늘어도 따라온다. 두 서버가 달라야 하는 칸(신원 · 배정 주소 · 게임 서버 여부)과 시드 계정만 본다."""
        online, account, kit = ScriptMember.OnlineServerConfig, ScriptMember.AccountKitConfig, ScriptMember.MatchmakingKitConfig
        hub, match = login_connect_session.make_match_online_configs((("someone", "secret"),), "floor")
        self.assertNotIn(online._publicAddress, hub)
        self.assertEqual((match[online._publicAddress], match[online._serverType]), ("127.0.0.1", "floor"))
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
                    game_sessions.run_once(group, Path(sys.executable), 1, 1, True, {}, problems)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("run 1 logged no", problems[0])

    def test_refused_crash_report_stays_queued(self) -> None:
        """거절당한 크래시 묶음은 보낼 줄에 시도 수 1 로 남아야 한다. 새 묶음이 없거나 상태 · 시도 수가 다르면 문제다."""
        def manifest(state: str, attempts: int) -> dict:
            return {CrashReportManifestKey.state: state, CrashReportManifestKey.attempts: attempts}

        old = {"old": manifest("local", 0)}
        for after, session, problem_count in (({"new": manifest("queued", 1)}, "new", 0), ({"new": manifest("sent", 0)}, "new", 1), ({"new": manifest("queued", 0)}, "new", 1), ({}, "", 1)):
            problems: list[str] = []
            self.assertEqual(game_sessions.find_refused_report(old, {**old, **after}, problems), session)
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
                        problems = game_sessions.find_replay_problems(group, [sys.executable, fake_server, broken])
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
