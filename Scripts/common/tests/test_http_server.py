"""
http_server 의 회귀 검사: 본문 읽기가 `Content-Length` 를 10 진 숫자 · 상한 안으로만 받는다. 음수(`-1` 은 연결이 닫힐 때까지 읽기) · 숫자 아닌 값 · 상한 넘는 값은
읽지 않고 400 · 413 을 보낸다.

실행: python -X utf8 Scripts/common/tests/test_http_server.py. 소켓을 열지 않는다(처리기는 가짜다).
"""

from __future__ import annotations

import io
import sys
import unittest
from email.message import Message
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.http_server import MAX_REQUEST_BODY_BYTES, read_request_body  # noqa: E402


class FakeHandler:
    """`read_request_body` 가 쓰는 칸만 가진 처리기."""

    def __init__(self, length: str | None, body: bytes = b"") -> None:
        self.headers = Message()
        if length is not None:
            self.headers["Content-Length"] = length
        self.rfile = io.BytesIO(body)
        self.close_connection = False
        self.list_error: list[int] = []

    def send_error(self, code: int) -> None:
        self.list_error.append(code)


class HttpServerTest(unittest.TestCase):
    def test_body_length_is_checked_before_reading(self) -> None:
        self.assertEqual(read_request_body(FakeHandler("3", b"abcdef")), b"abc")
        self.assertEqual(read_request_body(FakeHandler(None, b"abc")), b"")
        for length, code in (("-1", 400), ("1_0", 400), ("x", 400), ("", 400), (str(MAX_REQUEST_BODY_BYTES + 1), 413)):
            with self.subTest(length=length):
                handler = FakeHandler(length, b"abc")
                self.assertIsNone(read_request_body(handler))
                self.assertEqual(handler.list_error, [code])
                self.assertTrue(handler.close_connection)
                self.assertEqual(handler.rfile.tell(), 0)

    def test_caller_sets_the_body_limit(self) -> None:
        self.assertEqual(read_request_body(FakeHandler("3", b"abc"), max_bytes=3), b"abc")
        handler = FakeHandler("4", b"abcd")
        self.assertIsNone(read_request_body(handler, max_bytes=3))
        self.assertEqual(handler.list_error, [413])


if __name__ == "__main__":
    unittest.main()
