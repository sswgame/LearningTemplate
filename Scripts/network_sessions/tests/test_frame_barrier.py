"""
프레임 장벽 조정자(network_sessions/frame_barrier.py) 회귀 검사 — 둘 · 셋 참가, 다른 프레임 길이, 늦은 참가, 중간 이탈, 죽음, 멈춤 시한, 혼자 남은 참가자의 속도 상한.

실행: python -X utf8 Scripts/network_sessions/tests/test_frame_barrier.py. 참가자는 이 프로세스의 소켓이다.
"""

from __future__ import annotations

import socket
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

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
    def _barrier(self, *names: str, stall_seconds: float = 30.0, paced: bool = False) -> tuple[FrameBarrier, list[_Peer]]:
        barrier = FrameBarrier(stall_seconds=stall_seconds, paced=paced)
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
        barrier.expect("late")
        first.done()
        self.assertFalse(first.released(_HELD_SECONDS))
        late = _Peer(barrier, "late")
        self.addCleanup(late.socket.close)
        late.done(0)
        self.assertTrue(first.released() and late.released())   # 늦은 참가자는 상대의 시각에서 시작한다(0 이면 상대가 섰을 것이다)
        late.done()
        self.assertFalse(late.released(_HELD_SECONDS))          # 상대가 아직 이 프레임을 끝내지 않았다
        first.done()
        self.assertTrue(first.released() and late.released())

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

    def test_a_lone_participant_does_not_run_faster_than_its_frame_length(self) -> None:
        _, (server,) = self._barrier("server")
        start = time.monotonic()
        for _ in range(5):
            server.done(50_000_000)
            self.assertTrue(server.released())
        self.assertGreaterEqual(time.monotonic() - start, 0.19)   # 첫 해제는 바로, 뒤 넷은 50 ms 간격

    def test_wall_limited_barrier_holds_back_a_pair(self) -> None:
        _, (first, second) = self._barrier("first", "second", paced=True)
        start = time.monotonic()
        for _ in range(3):
            first.done(50_000_000)
            second.done(50_000_000)
            self.assertTrue(first.released() and second.released())
        self.assertGreaterEqual(time.monotonic() - start, 0.09)


if __name__ == "__main__":
    unittest.main()
