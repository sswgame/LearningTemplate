"""
여러 프로세스가 고정 프레임 시간을 프레임 장벽으로 맞춰 돌게 하는 조정자(loopback TCP). C++ 쪽은 `Dev/Tools/Diagnostics/FrameBarrierClient` 다.

프로토콜은 줄 하나씩이다. 참가자는 프레임 경계마다 `done <이름> <지난 보고 뒤 흘린 ns>` 를 보내고 `go` 를 받아야 다음 프레임을 돈다. 첫 보고는 참가라 ns 가 0 이다. 보고하기 전에 그 프레임의 패킷을 소켓에 썼으므로,
`go` 를 받은 쪽의 소켓 버퍼에는 상대가 그 시각까지 보낸 루프백 데이터그램이 들어 있다.
  shortcut: 루프백 `sendto` 가 돌아오면 받는 소켓 버퍼에 있다고 본다(리눅스는 그렇고 Windows 는 문서로 보장하지 않는다). 흔들리면 보고에 목적지별 송신 수를 싣는다.

- 규칙: 참가자 P(끝낸 시각 T)는 다른 모두가 T 이상을 끝냈을 때 풀린다. 시각이 기준이라 틱 길이가 달라도(서버) 맞는다.
- 늦은 참가: `expect` 가 그때 가장 뒤처진 시각을 시작 시각으로 정하고, 그 참가자가 붙을 때까지 나머지는 선다. 돌려준 유닉스 시각은 명령줄(`gv_frameBarrierUnixTime`)로 간다 — 모든 프로세스의 만료 · 저장 시각이 같은 시계를 읽는다.
- 이탈 · 사망: 소켓이 닫히거나 `expect` 의 @p alive 가 거짓이면 뺀다.
- 멈춤: 남을 세워 둔 참가자가 벽시계 @p stall_seconds 안에 보고하지 않으면 뺀다. 빼는 까닭(틀린 줄 포함)은 `problems` 에 적고 세션 출력에 찍는다. 빠진 프로세스는 끊김을 보고 죽어 세션이 실패한다.
- 끝난 뒤: 스크립트가 끝나기를 기다리던 참가자(`hold_after`)가 나가면 나머지는 그 시각에 선다. 전속으로 풀어 두면 스크립트가 종료를 알아채기 전에 서버 혼자 수백 틱을 더 돈다.
- 속도: 벽시계에 묶지 않는다. 바깥 스크립트가 로그를 기다리는 동안만 `advance` 로 조금씩 나아간다 — 전속으로 풀어 두면 스크립트가 줄을 읽기 전에 시뮬레이션 몇십 초가 지난다.
"""

from __future__ import annotations

import socket
import threading
import time
from typing import Callable

CTEST_ITEMS = ()   # 판정 명령이 없는 도우미 모듈
_TICK_SECONDS = 0.002   # 사망 · 멈춤을 다시 보는 간격
_EPSILON_NANOS = 1000   # 1/60 과 2 × 1/120 같은 나눗셈의 반올림 차이


class _Participant:
    def __init__(self, time_nanos: int) -> None:
        self.alive: Callable[[], bool] = lambda: True
        self.connection: socket.socket | None = None   # None 이면 아직 붙지 않은 예정 참가자
        self.time = time_nanos             # 끝낸 시뮬레이션 시각(ns)
        self.waiting = False               # 보고하고 `go` 를 기다리는 중
        self.since = time.monotonic()      # 지금 상태(돌기 · 예정)에 들어선 벽시계 시각


class FrameBarrier:
    """조정자 하나 — `with FrameBarrier(...) as barrier:` 안에서 `expect` 하고 프로세스를 띄운다."""

    def __init__(self, *, stall_seconds: float) -> None:
        self.problems: list[str] = []
        self._stall_seconds = stall_seconds
        self._unix_start = time.time_ns() // 1_000_000   # 시뮬레이션 시각 0 의 유닉스 시각(ms)
        self._now = 0                    # 모두가 끝낸 시뮬레이션 시각(ns). 참가자가 모두 나가도 되돌아가지 않는다
        self._limit: int | None = None   # 이 시각을 끝낸 참가자는 풀지 않는다(`advance`)
        self._awaited = ""               # 이 참가자가 나가면 그 시각을 `_limit` 으로 건다(`hold_after`)
        self._map_participant: dict[str, _Participant] = {}
        self._lock = threading.Lock()
        self._advanced = threading.Condition(self._lock)
        self._closed = False
        self._listener = socket.create_server(("127.0.0.1", 0))
        self.address = f"127.0.0.1:{self._listener.getsockname()[1]}"
        for target in (self._accept, self._tick):
            threading.Thread(target=target, daemon=True).start()

    def __enter__(self) -> FrameBarrier:
        return self

    def __exit__(self, *_exc: object) -> None:
        self.close()

    def expect(self, name: str) -> int:
        """프로세스를 띄우기 전에 예정 참가자를 적는다. 이 참가자가 붙어 보고할 때까지 나머지는 선다. 그 프로세스가 시작할 유닉스 시각(ms)을 돌려준다."""
        with self._lock:
            self._limit = None   # 세워 둔 나머지는 새 참가자가 붙은 뒤 함께 간다
            start = min((other.time for other in self._map_participant.values()), default=self._now)
            self._map_participant[name] = _Participant(start)
            return self._unix_start + start // 1_000_000

    def watch(self, name: str, alive: Callable[[], bool]) -> None:
        """띄운 프로세스가 살아 있는지 묻는 법을 단다. 붙지 못하고 죽은 참가자를 뺀다."""
        with self._lock:
            participant = self._map_participant.get(name)
            if participant is not None:
                participant.alive = alive

    def clock(self) -> float:
        """시뮬레이션 시각(초) — 세션이 띄운 도우미(캐시 서버의 TTL)가 벽시계 대신 읽는다."""
        with self._lock:
            return self._now / 1e9

    def advance(self, seconds: float) -> None:
        """시뮬레이션 @p seconds 만큼만 나아가고 선다. 벽시계로도 @p seconds 까지만 기다린다(참가자가 읽는 중이거나 모두 나갔다). 푸는 것은 `clear_limit` · `hold_after` 다."""
        with self._lock:
            limit = self._limit = self._now + round(seconds * 1e9)
            self._release()
            self._advanced.wait_for(lambda: self._closed or self._now >= limit, seconds)

    def clear_limit(self) -> None:
        with self._lock:
            self._limit = None
            self._awaited = ""
            self._release()

    def hold_after(self, name: str) -> None:
        """참가자 @p name 이 나갈 때까지 전속으로 돌고, 나가면 나머지를 그 시각에 세운다. 이미 나갔으면 지금 세운다. 푸는 것은 `clear_limit` 다."""
        with self._lock:
            joined = name in self._map_participant
            self._limit = None if joined else self._now
            self._awaited = name if joined else ""
            self._release()

    def close(self) -> None:
        with self._lock:
            self._closed = True
            self._advanced.notify_all()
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
                participant.connection = connection
            participant.time += nanos
            participant.waiting = True
            self._release()

    def _release(self) -> None:
        """풀 수 있는 참가자에게 `go` 를 보낸다(잠금을 쥔 채 부른다)."""
        if any(participant.connection is None for participant in self._map_participant.values()):
            return   # 붙지 않은 예정 참가자가 있다
        lowest = min((participant.time for participant in self._map_participant.values()), default=self._now)
        if lowest > self._now:
            self._now = lowest
            self._advanced.notify_all()
        for name, participant in list(self._map_participant.items()):
            if not participant.waiting or participant.time > lowest + _EPSILON_NANOS:
                continue
            if self._limit is not None and participant.time >= self._limit:
                continue
            participant.waiting = False
            participant.since = time.monotonic()
            try:
                participant.connection.sendall(b"go\n")
            except OSError:
                self._drop(name)

    def _drop(self, name: str) -> None:
        participant = self._map_participant.pop(name, None)
        if name == self._awaited:
            self._limit = self._now
            self._awaited = ""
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
