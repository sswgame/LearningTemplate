"""
로컬 서버를 띄우는 스크립트(`pack-file-server` · `telemetry-session` · `web-package-check` · `shipping-check` · 세션 실행기)가 함께 쓰는 자리 — 빈 포트 받기, 요청 처리기의 접근 로그 · 본문 읽기와 서버 만들기 · 띄우기.
"""

from __future__ import annotations

import http.server
import re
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


MAX_REQUEST_BODY_BYTES = 64 * 1024 * 1024
"""본문 상한. 가장 큰 본문은 웹 확인의 캔버스 PNG(수 MB)다. 넘으면 읽지 않는다 — 큰 길이 하나로 서버 메모리를 다 쓰게 하지 않는다."""
CONTENT_LENGTH = re.compile(r"[0-9]{1,20}")


def read_request_body(handler: http.server.BaseHTTPRequestHandler, max_bytes: int = MAX_REQUEST_BODY_BYTES) -> bytes | None:
    """
    `Content-Length` 만큼 본문을 읽는다(머리가 없으면 빈 바이트). 길이가 10 진 숫자가 아니면 400, @p max_bytes 를 넘으면 413 을 보내고
    연결을 닫은 뒤 None 이다 — 부르는 쪽은 None 이면 응답을 더 보내지 않고 돌아간다. `int()` 는 `-1`(끝까지 읽기 — 연결이 닫힐 때까지 멈춘다) ·
    `1_0` · 앞뒤 공백을 받아 그대로 넘기지 않는다.
    """
    text = handler.headers.get("Content-Length", "0").strip()
    if CONTENT_LENGTH.fullmatch(text) is None:
        handler.close_connection = True
        handler.send_error(400)   # 상태 줄은 latin-1 이라 한국어 까닭을 싣지 않는다
        return None
    length = int(text)
    if length > max_bytes:
        handler.close_connection = True
        handler.send_error(413)
        return None
    return handler.rfile.read(length)


def make_server(handler: Callable[..., http.server.BaseHTTPRequestHandler], bind: str, port: int) -> http.server.ThreadingHTTPServer:
    """요청마다 스레드를 쓰는 서버(띄우지 않는다). 프로세스가 끝날 때 요청 스레드를 기다리지 않는다. @p port 가 0 이면 빈 포트를 고른다."""
    server = http.server.ThreadingHTTPServer((bind, port), handler)
    server.daemon_threads = True
    return server


def serve_in_background(server: http.server.ThreadingHTTPServer) -> None:
    """서버를 데몬 스레드에서 돌린다. 끝낼 때는 `server.shutdown()` 다음 `server.server_close()`."""
    threading.Thread(target=server.serve_forever, daemon=True).start()
