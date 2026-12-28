"""
Scripts/common/verify_config.py

`Scripts/verify/Verify.json`(검증 · 테스트 도구의 정책 값) 읽기 한 곳 — preflight · 테스트 기록 · 바뀐 테스트 고르기 · 린트 · 세션 스크립트가 함께 쓴다.
값이 없거나 꼴이 다르면 멈춘다(폴백 없음, `config_file.ConfigError`).
"""

from __future__ import annotations

import atexit
import contextlib
import functools
import math
import os
import re
import tempfile
import threading
import time
from pathlib import Path
from typing import IO, Callable, Iterator, TypeVar

from common.run_process import wait_until
from common.config_file import ConfigError, require_table, require_value
from common.host_platform import read_available_commit_bytes
from common.project_paths import get_project_root
from common.file_store import try_lock_file, unlock_file

VERIFY_CONFIG_PATH = Path("Scripts/verify/Verify.json")
MEGABYTE = 1 << 20
RECHECK_SECONDS = 5.0   # 자리를 기다리는 일이 남은 메모리를 다시 재는 간격(도는 일이 끝나면 곧바로 깬다)
#: 기계 전체 CPU 토큰 폴더(잠금 파일 하나가 토큰 하나). 작업자 다섯이 저마다 C++ 구문 검사를 동시 8 로 돌리자 컴파일러 40 개가 코어 16 개를 나눠
#: 한 번에 26~51 분이 걸렸다(2026-12-13). GNU make jobserver 와 같은 자리이고, 프로세스가 죽으면 OS 가 잠금을 풀어 토큰이 새지 않는다.
CPU_SLOT_FOLDER = Path(tempfile.gettempdir()) / "sw-cpu-slots"
SLOT_RECHECK_SECONDS = 0.2
T = TypeVar("T")


class CpuSlots:
    """같은 @p folder 를 쓰는 모든 프로세스 · 인스턴스가 나누는 토큰 @p count 개(기본 코어 수). `hold` 가 하나를 쥐는 동안 컴파일러 하나를 띄운다."""

    def __init__(self, count: int | None = None, folder: Path = CPU_SLOT_FOLDER) -> None:
        self.count = max(1, count or os.cpu_count() or 1)
        self._folder = folder
        self._lock = threading.Lock()   # 같은 프로세스의 스레드끼리(flock 은 같은 프로세스 안에서 배타가 아니다)
        self._file_map: dict[int, IO[bytes]] = {}
        self._held_set: set[int] = set()

    def _try_take(self) -> int | None:
        with self._lock:
            self._folder.mkdir(parents=True, exist_ok=True)
            for index in range(self.count):
                if index in self._held_set:
                    continue
                if index not in self._file_map:
                    self._file_map[index] = open(self._folder / f"slot-{index}.lock", "a+b")
                if try_lock_file(self._file_map[index]):
                    self._held_set.add(index)
                    return index
        return None

    @contextlib.contextmanager
    def hold(self) -> Iterator[None]:
        """토큰이 날 때까지 기다렸다가 쥔다. 다른 프로세스가 놓는 사건은 받을 길이 없어 `SLOT_RECHECK_SECONDS` 마다 다시 본다."""
        taken: list[int] = []

        def take() -> bool:
            index = self._try_take()
            if index is not None:
                taken.append(index)
            return index is not None

        wait_until(take, math.inf, poll_seconds=SLOT_RECHECK_SECONDS)
        try:
            yield
        finally:
            with self._lock:
                unlock_file(self._file_map[taken[0]])
                self._held_set.discard(taken[0])

    @contextlib.contextmanager
    def hold_all(self) -> Iterator[None]:
        """토큰을 모두 쥔다. 도는 컴파일러가 끝나기를 기다렸다가, 쥐는 동안에는 토큰을 쓰는 도구(tidy · 셰이더 검사)가 새로 띄우지 못한다.
        부하 측정처럼 기계가 조용해야 하는 일이 쓴다(언리얼 Gauntlet 성능 실행이 전용 기계에서 도는 자리)."""
        with contextlib.ExitStack() as stack:
            for _ in range(self.count):
                stack.enter_context(self.hold())
            yield

    def close(self) -> None:
        with self._lock:
            for file in self._file_map.values():
                file.close()
            self._file_map.clear()


@functools.cache
def get_machine_slots() -> CpuSlots:
    """이 기계의 토큰(`CPU_SLOT_FOLDER`, 코어 수만큼). 프로세스마다 하나다."""
    slots = CpuSlots()
    atexit.register(slots.close)
    return slots
#: 병렬 실행에서 메모리가 바닥나 진 자식의 출력(ASan 할당기 · LLVM 의 bad_alloc 처리기 · C++ 런타임).
OUT_OF_MEMORY_PATTERN = re.compile(r"AddressSanitizer: out of memory|LLVM ERROR: out of memory|Allocation failed|std::bad_alloc")


def count_memory_jobs(category: str, cpu_limit: int, project_root: Path | None = None) -> int:
    """
    동시 수: @p cpu_limit 를 넘지 않고, 남은 커밋 메모리에서 `_memoryReserveMegabytes` 를 뺀 몫에 @p type 작업 하나의 추정치(`_jobMegabytes`)가 들어가는 만큼(적어도 1).
    코어 수만 보면 tidy · ASan ctest · 다른 작업자의 C++ 구문 검사가 겹칠 때 커밋 한도가 바닥난다(2026-11-29). 언리얼 UBT 도 코어 수와 메모리(MemoryPerActionBytes) 가운데 작은 쪽으로 동시 수를 정한다.
    시작 때 한 번 잰다. 자식을 스스로 띄우는 도구(ctest -j)에 넘길 값이라서다. 일을 직접 띄우는 쪽(tidy)은 `MemoryAdmission` 으로 일마다 다시 잰다.
    """
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    data = require_table(path)
    per_job = require_value(require_value(data, "_jobMegabytes", dict, path), category, (int, float), path)
    reserve = require_value(data, "_memoryReserveMegabytes", (int, float), path)
    return max(1, min(cpu_limit, int((read_available_commit_bytes() / MEGABYTE - reserve) // per_job)))


class MemoryAdmission:
    """
    일 하나를 띄울 때마다 남은 커밋 메모리를 다시 재는 동시 수 문(`run` 이 한 자리). 시작 때 한 번 재면(`count_memory_jobs`) 겹친 빌드 · ASan ctest 가 끝난 뒤에도
    그 몫을 놓지 않는다. 2026-11-29 tidy 는 시작 때 잰 동시 3 으로 TU 1050 개를 몇 시간 돌았다. 몫 계산은 `count_memory_jobs` 와 같고, 막 띄운 일은 아직 메모리를
    다 잡지 않았으므로 `_jobWarmupSeconds` 동안은 추정치만큼 더 빼고 센다. 코어 상한은 @p cpu_limit, 도는 것이 없으면 모자라도 하나는 띄운다.
    자리를 받은 일은 기계 전체 토큰(@p cpu_slots, 기본 `get_machine_slots`)도 쥐고 돈다. 도구 여럿이 함께 떠도 컴파일러 수의 합이 코어 수를 넘지 않는다.
    """

    def __init__(self, category: str, cpu_limit: int, project_root: Path | None = None, *, clock: Callable[[], float] = time.monotonic,
                 cpu_slots: CpuSlots | None = None) -> None:
        path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
        data = require_table(path)
        self._per_job = float(require_value(require_value(data, "_jobMegabytes", dict, path), category, (int, float), path))
        self._reserve = float(require_value(data, "_memoryReserveMegabytes", (int, float), path))
        self._warmup = float(require_value(data, "_jobWarmupSeconds", (int, float), path))
        self.cpu_limit = max(1, cpu_limit)
        self.peak = 0   # 토큰까지 쥐고 실제로 함께 돈 가장 큰 수(보고에 적는다)
        self._running = 0
        self._clock = clock
        self._slots = cpu_slots or get_machine_slots()
        self._started_list: list[float] = []
        self._condition = threading.Condition()

    @staticmethod
    def decide(started_list: list[float], now: float, available_megabytes: float, per_job: float, reserve: float, warmup: float, cpu_limit: int) -> bool:
        """하나 더 띄워도 되나 — @p started_list 는 도는 일의 시작 시각."""
        if not started_list:
            return True
        if len(started_list) >= cpu_limit:
            return False
        warming = sum(now - started < warmup for started in started_list)
        return available_megabytes - reserve - warming * per_job >= per_job

    def run(self, function: Callable[..., T], *arguments: object) -> T:
        """자리가 날 때까지 기다렸다가 @p function 을 부른다. 다른 프로세스가 놓은 메모리도 보도록 `RECHECK_SECONDS` 마다 다시 잰다.
        기계 토큰은 조건 잠금 밖에서 기다린다. 안에서 기다리면 끝난 일이 자리를 돌려주지 못해 멈춘다."""
        with self._condition:
            while not self.decide(self._started_list, self._clock(), read_available_commit_bytes() / MEGABYTE, self._per_job, self._reserve, self._warmup, self.cpu_limit):
                self._condition.wait(RECHECK_SECONDS)
            started = self._clock()
            self._started_list.append(started)
        try:
            with self._slots.hold():
                with self._condition:
                    self._running += 1
                    self.peak = max(self.peak, self._running)
                try:
                    return function(*arguments)
                finally:
                    with self._condition:
                        self._running -= 1
        finally:
            with self._condition:
                self._started_list.remove(started)
                self._condition.notify_all()


def read_verify_number(key: str, project_root: Path | None = None) -> float:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    return float(require_value(require_table(path), key, (int, float), path))


def read_verify_list(key: str, project_root: Path | None = None) -> list[str]:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    value = require_value(require_table(path), key, list, path)
    if not all(isinstance(item, str) for item in value):
        raise ConfigError(path, f"`{key}` 가 글 목록이 아니다")
    return value


def read_verify_list_table(key: str, project_root: Path | None = None) -> dict[str, list[str]]:
    path = (project_root or get_project_root()) / VERIFY_CONFIG_PATH
    value = require_value(require_table(path), key, dict, path)
    if not all(isinstance(item, list) and all(isinstance(name, str) for name in item) for item in value.values()):
        raise ConfigError(path, f"`{key}` 가 글 → 글 목록 표가 아니다")
    return value
