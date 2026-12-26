"""
온라인 세션이 띄우는 루프백 캐시 서버(RESP2) - 전용 서버의 `resp` 캐시 드라이버(`RESPCacheStore`)와 그 위의 서버 버스(`CacheServerBus`)를 바깥 Valkey 없이 실제 소켓으로 돌린다.
`login-connect-session`(서버 둘이 나눠 가짐)과 `online-service-session external_store` 가 함께 쓴다. 판정 명령이 아니라 도구다.
"""

from __future__ import annotations

import socketserver
import threading
import time
from collections import Counter
from typing import Callable

from common.key_tables import ScriptMember

_CacheField = ScriptMember.ServerCacheEntry


class _CacheState:
    """RESP 서버의 값 - 모든 연결이 나눠 가진다(명령 하나가 잠금 하나 안에서 끝난다)."""

    def __init__(self) -> None:
        self.lock = threading.RLock()
        self.clock: Callable[[], float] = time.monotonic   # 만료를 재는 초
        self.command_counts: Counter[str] = Counter()   # 받은 명령 이름 → 수. 서버가 이 캐시를 정말 썼는지 판정이 본다
        self.values: dict[bytes, bytes] = {}
        self.scores: dict[bytes, dict[bytes, float]] = {}
        self.expires: dict[bytes, float] = {}
        self.channels: dict[bytes, set[_CacheHandler]] = {}
        self.watchers: dict[bytes, set[_CacheHandler]] = {}

    def drop_expired(self, key: bytes) -> None:
        if key in self.expires and self.clock() >= self.expires[key]:
            self.remove(key)

    def remove(self, key: bytes) -> bool:
        self.expires.pop(key, None)
        return (self.values.pop(key, None) is not None) | (self.scores.pop(key, None) is not None)

    def touch(self, key: bytes) -> None:
        for handler in self.watchers.pop(key, set()):
            handler.watch_broken = True


class _CacheHandler(socketserver.StreamRequestHandler):
    """RESP2 연결 하나 - `RESPCacheStore` 가 보내는 명령만 안다(모르는 명령은 오류로 답해 판정에 드러난다)."""

    state: _CacheState

    def setup(self) -> None:
        super().setup()
        self.watch_broken = False
        self.queue: list[list[bytes]] | None = None
        self.send_lock = threading.Lock()

    def handle(self) -> None:
        try:
            while True:
                command = self._read_command()
                if command is None:
                    return
                with self.state.lock:
                    self.state.command_counts[command[0].decode("ascii", "replace").upper()] += 1
                    reply = self._answer(command)
                self.write(reply)
        except (ConnectionError, OSError, ValueError):
            return
        finally:
            with self.state.lock:
                for group in (*self.state.channels.values(), *self.state.watchers.values()):
                    group.discard(self)

    def write(self, data: bytes) -> None:
        with self.send_lock:
            self.wfile.write(data)

    def _read_command(self) -> list[bytes] | None:
        head = self.rfile.readline()
        if not head:
            return None
        list_part = []
        for _ in range(int(head[1:])):
            size = int(self.rfile.readline()[1:])
            list_part.append(self.rfile.read(size + 2)[:size])
        return list_part

    @staticmethod
    def _bulk(value: bytes | None) -> bytes:
        return b"$-1\r\n" if value is None else b"$%d\r\n%s\r\n" % (len(value), value)

    @staticmethod
    def _array(list_item: list[bytes]) -> bytes:
        return b"*%d\r\n" % len(list_item) + b"".join(list_item)

    @staticmethod
    def _number(value: float) -> bytes:
        return b"%d" % int(value)

    def _answer(self, command: list[bytes]) -> bytes:
        name = command[0].upper()
        if self.queue is not None and name not in (b"EXEC", b"MULTI"):
            self.queue.append(command)
            return b"+QUEUED\r\n"
        if name == b"MULTI":
            self.queue = []
            return b"+OK\r\n"
        if name == b"EXEC":
            list_queued, self.queue = self.queue or [], None
            broken, self.watch_broken = self.watch_broken, False
            self._unwatch()
            return b"*-1\r\n" if broken else self._array([self._run(queued) for queued in list_queued])
        if name == b"WATCH":
            self.state.drop_expired(command[1])
            self.state.watchers.setdefault(command[1], set()).add(self)
            return b"+OK\r\n"
        if name == b"UNWATCH":
            self.watch_broken = False
            self._unwatch()
            return b"+OK\r\n"
        return self._run(command)

    def _unwatch(self) -> None:
        for group in self.state.watchers.values():
            group.discard(self)

    def _run(self, command: list[bytes]) -> bytes:
        state, name = self.state, command[0].upper()
        if name == b"PING":
            return self._array([self._bulk(b"pong"), self._bulk(b"")])
        if name in (b"SUBSCRIBE", b"UNSUBSCRIBE"):
            group = state.channels.setdefault(command[1], set())
            group.add(self) if name == b"SUBSCRIBE" else group.discard(self)
            return self._array([self._bulk(name.lower()), self._bulk(command[1]), b":%d\r\n" % len(group)])
        if name == b"PUBLISH":
            list_handler = list(state.channels.get(command[1], set()))
            for handler in list_handler:
                try:
                    handler.write(self._array([self._bulk(b"message"), self._bulk(command[1]), self._bulk(command[2])]))
                except OSError:
                    state.channels[command[1]].discard(handler)
            return b":%d\r\n" % len(list_handler)
        key = command[1]
        state.drop_expired(key)
        if name == b"GET":
            return self._bulk(state.values.get(key))
        if name == b"SET":
            list_option = [option.upper() for option in command[3:]]
            exists = key in state.values or key in state.scores
            if (b"NX" in list_option and exists) or (b"XX" in list_option and not exists):
                return b"$-1\r\n"
            state.remove(key)
            state.values[key] = command[2]
            if b"PX" in list_option:
                state.expires[key] = state.clock() + int(command[3 + list_option.index(b"PX") + 1]) / 1000.0
            state.touch(key)
            return b"+OK\r\n"
        if name == b"DEL":
            removed = state.remove(key)
            state.touch(key)
            return b":%d\r\n" % removed
        if name == b"PEXPIRE":
            exists = key in state.values or key in state.scores
            if exists:
                state.expires[key] = state.clock() + int(command[2]) / 1000.0
            return b":%d\r\n" % exists
        if name == b"INCRBY":
            value = int(state.values.get(key, b"0")) + int(command[2])
            state.values[key] = b"%d" % value
            state.touch(key)
            return b":%d\r\n" % value
        table = state.scores.get(key, {})
        order = sorted(table, key=lambda member: (table[member], member), reverse=True)  # Valkey 의 ZREV* 차례(같은 점수는 멤버 역순)
        if name in (b"ZADD", b"ZINCRBY"):
            score, member = int(command[2]), command[3]
            added = member not in table
            table[member] = score if name == b"ZADD" else table.get(member, 0) + score
            state.scores[key] = table
            state.touch(key)
            return b":%d\r\n" % added if name == b"ZADD" else self._bulk(self._number(table[member]))
        if name == b"ZREM":
            removed = table.pop(command[2], None) is not None
            if not table:
                state.remove(key)
            state.touch(key)
            return b":%d\r\n" % removed
        if name == b"ZREVRANK":
            return b":%d\r\n" % order.index(command[2]) if command[2] in table else b"$-1\r\n"
        if name == b"ZSCORE":
            return self._bulk(self._number(table[command[2]]) if command[2] in table else None)
        if name == b"ZREVRANGE":
            first, last = int(command[2]), int(command[3])
            list_member = order[first:] if last < 0 else order[first:last + 1]
            return self._array([part for member in list_member for part in (self._bulk(member), self._bulk(self._number(table[member])))])
        return b"-ERR unknown command '%s'\r\n" % name


class RESPCacheServer(socketserver.ThreadingTCPServer):
    """세션의 캐시 서버(RESP) - 서버 프로세스들이 `resp` 드라이버로 나눠 가진다. 블록을 나가면 닫는다."""

    daemon_threads = True

    def __init__(self) -> None:
        self.state = _CacheState()
        super().__init__(("127.0.0.1", 0), type("_BoundCacheHandler", (_CacheHandler,), {"state": self.state}))
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def make_config_entry(self, prefix: str, clock: Callable[[], float]) -> dict:
        """서버 설정 `_mapCache` 의 한 줄 - 이 서버를 가리키고 키에 `<prefix>:` 를 붙인다. 만료는 그 서버들이 읽는 시계 @p clock(초, `MultiProcessSession.clock`)으로 잰다."""
        self.state.clock = clock
        return {_CacheField._driver: "resp", _CacheField._endpoint: f"127.0.0.1:{self.server_address[1]}?prefix={prefix}:"}

    def __exit__(self, *exc: object) -> None:
        self.shutdown()
        super().__exit__(*exc)
