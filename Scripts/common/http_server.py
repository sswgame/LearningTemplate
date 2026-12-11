"""
로컬 서버를 띄우는 스크립트(`pack-file-server` · `telemetry-session` · `web-package-check` · `shipping-check` · 세션 실행기)가 함께 쓰는 자리 — 빈 포트 받기, 요청 처리기의 접근 로그 · 본문 읽기와 서버 만들기 · 띄우기.
"""

from __future__ import annotations

import http.server
import socket
import sys
import threading
from typing import Callable


def free_port(kind: int) -> int:
    """지금 비어 있는 루프백 포트(@p kind 는 `socket.SOCK_STREAM` · `SOCK_DGRAM`)."""
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class QuietRequestHandler(http.server.BaseHTTPRequestHandler):
    """접근 로그를 내지 않는 요청 처리기 — `log_tag` 를 주면 그 이름표로 stderr 에 한 줄씩 낸다. 요청마다의 로그가 판정 줄을 가리지 않게 한다."""

    log_tag = ""

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002 — http.server 의 서명
        if self.log_tag:
            sys.stderr.write(f"[{self.log_tag}] {self.address_string()} {format % args}\n")


def read_request_body(handler: http.server.BaseHTTPRequestHandler) -> bytes:
    """`Content-Length` 만큼 본문을 읽는다(없으면 빈 바이트)."""
    return handler.rfile.read(int(handler.headers.get("Content-Length", "0")))


def make_server(handler: Callable[..., http.server.BaseHTTPRequestHandler], bind: str, port: int) -> http.server.ThreadingHTTPServer:
    """요청마다 스레드를 쓰는 서버(띄우지 않는다). 프로세스가 끝날 때 요청 스레드를 기다리지 않는다. @p port 가 0 이면 빈 포트를 고른다."""
    server = http.server.ThreadingHTTPServer((bind, port), handler)
    server.daemon_threads = True
    return server


def serve_in_background(server: http.server.ThreadingHTTPServer) -> None:
    """서버를 데몬 스레드에서 돌린다. 끝낼 때는 `server.shutdown()` 다음 `server.server_close()`."""
    threading.Thread(target=server.serve_forever, daemon=True).start()
