"""
프레임 장벽 조정자(network_sessions/frame_barrier.py) 회귀 검사 — 둘 · 셋 참가, 다른 프레임 길이, 늦은 참가와 시작 시각, 중간 이탈, 죽음, 멈춤 시한, 벽시계에 묶이지 않는 속도, 조금씩 나아가기.

실행: python -X utf8 Test/Scripts/network_sessions/test_frame_barrier.py. 참가자는 이 프로세스의 소켓이다.
"""

from __future__ import annotations

import socket
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.run_process import wait_until  # noqa: E402
from network_sessions.frame_barrier import FrameBarrier  # noqa: E402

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
        barrier = FrameBarrier(stall_seconds=stall_seconds)
        self.addCleanup(barrier.close)
        for name in names:
            barrier.expect(name)
        peers = [_Peer(barrier, name) for name in names]
        for peer in peers:
            self.addCleanup(peer.socket.close)
        self._join(*peers)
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


if __name__ == "__main__":
    unittest.main()
