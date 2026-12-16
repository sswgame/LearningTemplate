"""
run_process 의 회귀 검사: 줄마다 부르는 함수(`on_line`)가 예외로 나가면 자식 트리를 끝낸 뒤 예외를 그대로 낸다.

실행: python -X utf8 Scripts/common/tests/test_run_process.py. 자식을 띄우지 않는다(띄우기 · 끝내기는 가짜다). 시한이 트리를 끝내는 실제 자식 검사는
verify/tests/test_preflight.py 의 test_timeout_kills_real_child_tree 다.
"""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import run_process as run_process_module  # noqa: E402


class FakeProcess:
    """줄 둘을 내고 기다리면 끝나지 않는 자식(끝내기를 받았는지만 적는다)."""

    def __init__(self) -> None:
        self.stdout = io.BytesIO(b"first\nsecond\n")
        self.returncode: int | None = None
        self.killed = False

    def __enter__(self) -> "FakeProcess":
        return self

    def __exit__(self, *_: object) -> None:
        if not self.killed:
            raise AssertionError("트리를 끝내지 않고 Popen.__exit__ 의 wait 에 들어갔다(실제 자식이면 여기서 멈춘다)")

    def wait(self) -> int:
        self.returncode = 0
        return 0


class RunProcessTest(unittest.TestCase):
    def test_on_line_exception_kills_the_tree_before_leaving(self) -> None:
        process = FakeProcess()

        def kill(target: FakeProcess) -> None:
            target.killed = True

        def on_line(line: str) -> None:
            raise RuntimeError(f"줄 처리 실패: {line}")

        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(run_process_module, "spawn_process", return_value=process), \
                mock.patch.object(run_process_module, "kill_process_tree", side_effect=kill) as kill_tree:
            with self.assertRaisesRegex(RuntimeError, "first"):
                run_process_module.run_process(["child"], log=Path(folder) / "child.log", on_line=on_line)
        kill_tree.assert_called_once_with(process)


if __name__ == "__main__":
    unittest.main()
