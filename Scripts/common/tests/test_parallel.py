"""
parallel 의 회귀 검사: 스레드 풀 결과는 입력 차례, 예외는 그대로, 0 아닌 첫 결과는 입력 차례로 고른다.

실행: python -X utf8 Scripts/common/tests/test_parallel.py. 프로세스를 띄우지 않는다(부모가 죽을 때의 자식은 lint/tests/test_parallel_parent_death.py).
"""

from __future__ import annotations

import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.parallel import flat_map_in_processes, map_in_threads, run_until_non_zero  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
