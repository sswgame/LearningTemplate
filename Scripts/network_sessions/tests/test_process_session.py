"""
프로세스 묶음 실행기(network_sessions/process_session.py) 회귀 검사 — 로그 줄 기다리기 · 함께 띄우기 · 표준 입력 명령 · quit 정상 종료 · 블록을 나갈 때 남은 프로세스 멈추기 ·
없는 실행 파일 거절 · 허용 밖 경고 줄 모으기 · 판정 종료 코드.

실행: python -X utf8 Scripts/network_sessions/tests/test_process_session.py. 자식은 이 파이썬이고 파일은 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import socket
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from network_sessions import process_session  # noqa: E402
from common.project_constants import DIR_AUTOMATION  # noqa: E402
from common.key_tables import make_scenario_report  # noqa: E402
from common.run_process import ExitCode, run_process  # noqa: E402
from common.app_run import count_id, free_port, payloads, problem_lines  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from network_sessions.process_session import ChildProcess, Launch, MultiProcessSession, report  # noqa: E402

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
            with self.assertRaises(ValueError):
                group.start_together(Launch("server", _SLEEPING_CHILD), Launch("client", _SLEEPING_CHILD))
            self.assertEqual(list(group.out_dir.iterdir()), [])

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
                                                                          "failureKind": "WatchMismatch", "reason": "why", "step": "step 4",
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
        for kind in (socket.SOCK_DGRAM, socket.SOCK_STREAM):
            with self.subTest(kind=kind), socket.socket(socket.AF_INET, kind) as probe:
                probe.bind(("127.0.0.1", free_port(kind)))

    def test_free_port_is_not_given_to_another_process(self) -> None:
        """서버가 아직 묶지 않은 번호도 나란히 도는 세션이 받지 않는다 — 두 프로세스에게 번호 하나만 고르게 해 본다."""
        port = free_port(socket.SOCK_STREAM)
        for kind in ("SOCK_STREAM", "SOCK_DGRAM"):
            other = ("import socket, sys\nsys.path.insert(0, sys.argv[1])\nfrom common import app_run\n"
                     f"app_run._LAUNCH_PORTS = range({port}, {port + 1})\ntry:\n    print(app_run.free_port(socket.{kind}))\nexcept OSError:\n    print('taken')")
            result = run_process([sys.executable, "-X", "utf8", "-c", other, str(Path(__file__).resolve().parents[2])], timeout_seconds=60)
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


if __name__ == "__main__":
    unittest.main()
