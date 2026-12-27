"""
프로세스 띄우기 · 나란히 돌리기(`common/run_process.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_run_process.py (CTest `Scripts.RunProcess`). `--run` 은 부모가 죽을 때의 자식을 보는 테스트가 제 파일을 자식으로 띄울 때 쓴다.
"""

from __future__ import annotations

import io
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import run_process as run_process_module  # noqa: E402
from common.host_platform import is_windows_host  # noqa: E402
from common.run_process import flat_map_in_processes, map_in_threads, run_until_non_zero, spawn_process  # noqa: E402


# run_process 의 회귀 검사: 줄마다 부르는 함수(`on_line`)가 예외로 나가면 자식 트리를 끝낸 뒤 예외를 그대로 낸다.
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


class MemoryLimitTest(unittest.TestCase):
    @unittest.skipUnless(is_windows_host(), "Linux 는 cgroup 을 밖에서 건다")
    def test_child_inherits_the_commit_limit(self) -> None:
        """상한을 건 프로세스가 띄운 자식에서 상한보다 큰 할당은 실패하고 작은 할당은 된다."""
        child = "import sys\nfor size in (50, 900):\n    try:\n        bytearray(size << 20); print(size)\n    except MemoryError:\n        print('over')"
        parent = f"import subprocess, sys\nsys.path.insert(0, {str(Path(__file__).resolve().parents[3] / "Scripts")!r})\nfrom common.host_platform import limit_process_memory\n" \
                 f"limit_process_memory(400 << 20)\nsubprocess.run([sys.executable, '-c', {child!r}], check=True)"
        result = run_process_module.run_process([sys.executable, "-X", "utf8", "-c", parent], timeout_seconds=60)
        self.assertEqual((result.return_code, result.stdout.split()), (0, ["50", "over"]), result.stderr)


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


# parallel 의 회귀 검사: 스레드 풀 결과는 입력 차례, 예외는 그대로, 0 아닌 첫 결과는 입력 차례로 고른다.
def _fail_on_two(item: int) -> int:
    if item == 2:
        raise ValueError(item)
    return item


class ParallelTest(unittest.TestCase):
    def test_threads_keep_input_order(self) -> None:
        # 앞 항목이 늦게 끝나도 결과는 입력 차례다
        self.assertEqual(list(map_in_threads(lambda item: (time.sleep(0.05 * (3 - item)), item)[1], range(4), 4)), [0, 1, 2, 3])
        self.assertEqual(list(map_in_threads(lambda item: item, [], 0)), [])

    def test_thread_exception_reaches_caller(self) -> None:
        with self.assertRaises(ValueError):
            list(map_in_threads(_fail_on_two, range(4), 2))

    def test_first_non_zero_in_input_order(self) -> None:
        self.assertEqual(run_until_non_zero(lambda item: item, [0, 0, 7, 3], worker_count=4), 7)
        self.assertEqual(run_until_non_zero(lambda item: item, [0, 0]), 0)

    def test_small_flat_map_runs_in_process(self) -> None:
        self.assertEqual(flat_map_in_processes(lambda item: [item, item], [1, 2]), [1, 1, 2, 2])


# flat_map_in_processes 의 회귀 검사 — 부모가 강제로 끝나면 풀의 자식도 끝난다.
SLEEP_SECONDS = 600


def _sleep_item(item: int) -> list[int]:
    print("started", flush=True)
    time.sleep(SLEEP_SECONDS)
    return [item]


class ParallelParentDeathTest(unittest.TestCase):
    def test_children_exit_with_killed_parent(self) -> None:
        process = spawn_process([sys.executable, "-X", "utf8", __file__, "--run"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertEqual(process.stdout.readline().strip(), b"started")
        process.kill()
        # 자식이 하나라도 남으면 물려받은 표준 출력을 쥐고 있어 끝(EOF)이 오지 않는다.
        process.communicate(timeout=60)


if __name__ == "__main__":
    if "--run" in sys.argv:
        flat_map_in_processes(_sleep_item, range(1000), worker_count=2)
    else:
        unittest.main()
