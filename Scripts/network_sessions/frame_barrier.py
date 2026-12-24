"""
여러 프로세스가 고정 프레임 시간을 프레임 장벽으로 맞춰 돌게 하는 조정자(loopback TCP). C++ 쪽은 `Dev/Tools/Diagnostics/FrameBarrierClient` 다.

프로토콜은 줄 하나씩이다. 참가자는 프레임 경계마다 `done <이름> <지난 보고 뒤 흘린 ns>` 를 보내고 `go` 를 받아야 다음 프레임을 돈다. 첫 보고는 참가라 ns 가 0 이다. 보고하기 전에 그 프레임의 패킷을 소켓에 썼으므로,
`go` 를 받은 쪽의 소켓 버퍼에는 상대가 그 시각까지 보낸 루프백 데이터그램이 들어 있다.
  shortcut: 루프백 `sendto` 가 돌아오면 받는 소켓 버퍼에 있다고 본다(리눅스는 그렇고 Windows 는 문서로 보장하지 않는다). 흔들리면 보고에 목적지별 송신 수를 싣는다.

- 규칙: 참가자 P(끝낸 시각 T)는 다른 모두가 T 이상을 끝냈을 때 풀린다. 시각이 기준이라 틱 길이가 달라도(서버) 맞는다.
- 늦은 참가: `expect` 로 예정만 적은 참가자가 붙을 때까지 나머지는 선다. 붙으면 그때 가장 뒤처진 시각에서 시작한다.
- 이탈 · 사망: 소켓이 닫히거나 `expect` 의 @p alive 가 거짓이면 뺀다.
- 멈춤: 남을 세워 둔 참가자가 벽시계 @p stall_seconds 안에 보고하지 않으면 뺀다. 빼는 까닭(틀린 줄 포함)은 `problems` 에 적고 세션 출력에 찍는다. 빠진 프로세스는 끊김을 보고 죽어 세션이 실패한다.
- 속도 상한: @p paced 이거나 혼자 남은 참가자는 자기 프레임 길이보다 빨리 풀지 않는다. 장벽에 들 수 없는 바깥 일(서버의 저장소 · 해시 워커 · 캐시 TTL)이 벽시계로 끝나기 때문이다.
"""

from __future__ import annotations

import socket
import threading
import time
from typing import Callable

CTEST_ITEMS = ()   # 판정 명령이 없는 도우미 모듈
_TICK_SECONDS = 0.002   # 상한이 걸린 해제 · 사망 · 멈춤을 다시 보는 간격
_EPSILON_NANOS = 1000   # 1/60 과 2 × 1/120 같은 나눗셈의 반올림 차이


class _Participant:
    def __init__(self) -> None:
        self.alive: Callable[[], bool] = lambda: True
        self.connection: socket.socket | None = None   # None 이면 아직 붙지 않은 예정 참가자
        self.time = 0                      # 끝낸 시뮬레이션 시각(ns)
        self.waiting = False               # 보고하고 `go` 를 기다리는 중
        self.delta = 0                     # 마지막 프레임 길이(ns) — 속도 상한의 간격
        self.since = time.monotonic()      # 지금 상태(돌기 · 예정)에 들어선 벽시계 시각
        self.released = 0.0                # 마지막으로 `go` 를 보낸 벽시계 시각


class FrameBarrier:
    """조정자 하나 — `with FrameBarrier(...) as barrier:` 안에서 `expect` 하고 프로세스를 띄운다."""

    def __init__(self, *, stall_seconds: float, paced: bool) -> None:
        self.problems: list[str] = []
        self._stall_seconds = stall_seconds
        self._paced = paced
        self._map_participant: dict[str, _Participant] = {}
        self._lock = threading.Lock()
        self._closed = False
        self._listener = socket.create_server(("127.0.0.1", 0))
        self.address = f"127.0.0.1:{self._listener.getsockname()[1]}"
        for target in (self._accept, self._tick):
            threading.Thread(target=target, daemon=True).start()

    def __enter__(self) -> FrameBarrier:
        return self

    def __exit__(self, *_exc: object) -> None:
        self.close()

    def expect(self, name: str) -> None:
        """프로세스를 띄우기 전에 예정 참가자를 적는다. 이 참가자가 붙어 보고할 때까지 나머지는 선다."""
        with self._lock:
            self._map_participant[name] = _Participant()

    def watch(self, name: str, alive: Callable[[], bool]) -> None:
        """띄운 프로세스가 살아 있는지 묻는 법을 단다. 붙지 못하고 죽은 참가자를 뺀다."""
        with self._lock:
            participant = self._map_participant.get(name)
            if participant is not None:
                participant.alive = alive

    def close(self) -> None:
        with self._lock:
            self._closed = True
            for name in list(self._map_participant):
                self._drop(name)
        self._listener.close()

    def _add_problem(self, text: str) -> None:
        self.problems.append(f"frame barrier: {text}")
        print(self.problems[-1])

    def _accept(self) -> None:
        while True:
            try:
                connection, _ = self._listener.accept()
            except OSError:
                return   # 닫혔다
            threading.Thread(target=self._read, args=(connection,), daemon=True).start()

    def _read(self, connection: socket.socket) -> None:
        name = ""
        try:
            with connection.makefile("r", encoding="utf-8", newline="\n") as lines:
                for line in lines:
                    command, name, nanos = line.split()
                    if command != "done":
                        raise ValueError(f"unknown command '{command}'")
                    self._report(name, connection, int(nanos))
        except ValueError as error:
            self._add_problem(f"bad line from '{name}': {error}")
        except OSError:
            pass   # 끊김 — 아래에서 뺀다
        finally:
            with self._lock:
                participant = self._map_participant.get(name)
                if participant is not None and participant.connection is connection:
                    self._drop(name)
                    self._release()
            connection.close()

    def _report(self, name: str, connection: socket.socket, nanos: int) -> None:
        with self._lock:
            participant = self._map_participant.get(name)
            if participant is None:
                raise ValueError("not an expected participant")
            if participant.connection is None:
                participant.time = min((other.time for other in self._map_participant.values() if other.connection is not None), default=0)
                participant.connection = connection
            participant.time += nanos
            participant.delta = nanos
            participant.waiting = True
            self._release()

    def _release(self) -> None:
        """풀 수 있는 참가자에게 `go` 를 보낸다(잠금을 쥔 채 부른다)."""
        if any(participant.connection is None for participant in self._map_participant.values()):
            return   # 붙지 않은 예정 참가자가 있다
        now = time.monotonic()
        lowest = min((participant.time for participant in self._map_participant.values()), default=0)
        paced = self._paced or len(self._map_participant) == 1
        for name, participant in list(self._map_participant.items()):
            if not participant.waiting or participant.time > lowest + _EPSILON_NANOS:
                continue
            if paced and now < participant.released + participant.delta / 1e9:
                continue
            participant.waiting = False
            participant.since = participant.released = now
            try:
                participant.connection.sendall(b"go\n")
            except OSError:
                self._drop(name)

    def _drop(self, name: str) -> None:
        participant = self._map_participant.pop(name, None)
        if participant is not None and participant.connection is not None:
            try:
                participant.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def _tick(self) -> None:
        while not self._closed:
            time.sleep(_TICK_SECONDS)
            with self._lock:
                now = time.monotonic()
                someone_waits = any(participant.waiting for participant in self._map_participant.values())
                lowest = min((participant.time for participant in self._map_participant.values() if participant.connection is not None), default=0)
                for name, participant in list(self._map_participant.items()):
                    if not participant.alive():
                        self._drop(name)
                        continue
                    holds_others = participant.connection is None or (not participant.waiting and participant.time <= lowest + _EPSILON_NANOS)
                    if someone_waits and holds_others and now - participant.since > self._stall_seconds:
                        self._add_problem(f"'{name}' reported no frame for {self._stall_seconds:g} s while the others waited")
                        self._drop(name)
                self._release()
