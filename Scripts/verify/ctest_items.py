"""
Scripts/verify/ctest_items.py

빌드 폴더의 ctest 항목 목록(`ctest --show-only=json-v1`)과 라벨 — changed · gpu-release 범위 · load-budget 이 함께 쓴다. 항목을 무엇으로 고르고 어떻게 도는지는 쓰는 쪽이 정한다.
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

from common.app_run import expand_response_files
from common.key_tables import read_script_time_limit
from common.run_process import run_process
from common.script_command import CommandError

# 항목의 종류는 ctest 라벨이 정한다(Test/Integration/CMakeLists.txt). 이름 꼴로 고르면 이름을 바꾼 항목이 조용히 빠진다.
UNIT_LABEL = "unit"                 # 단위 테스트 항목(`App --test` 몫 · 게임 · 온라인 키트)
# 에디터 단위 테스트(창 · GPU 없는 `App --test-editor`) — 시나리오 읽기 검사 · 아이콘 · 테마 · 현지화 검사가 모두 여기다.
EDITOR_UNIT_LABEL = "unit-editor"
LOAD_LABEL = "load"                 # 부하 측정 — load 단계가 예산과 함께 돈다
SOAK_LABEL = "soak"                 # 긴 부하 실행 — `load-budget soak` 만 돈다
MEASURE_LABELS = frozenset({LOAD_LABEL, SOAK_LABEL})   # 재기만 하는 항목. 같은 시나리오의 판정은 체인(`Scenario.load_check`, hostgpu)이 검증 층을 켜고 본다
LOAD_LABEL_REGEX = f"^{LOAD_LABEL}$"                                   # ctest `-L` 로 고른다
SOAK_LABEL_REGEX = f"^{SOAK_LABEL}$"
MEASURE_LABEL_REGEX = f"^({'|'.join(sorted(MEASURE_LABELS))})$"   # ctest `-LE` 로 재기만 하는 항목을 뺀다
SCENARIOS_DEFINE = "-DSCENARIOS="   # 두 번 기동 쌍(`cmake -P RunStateDirPair.cmake`)이 도는 시나리오 둘(쉼표로 잇는다)
# 시한은 ctest 항목의 TIMEOUT 속성이다(없으면 ctest 의 기본 1500 초).
CTEST_DEFAULT_TIMEOUT_SECONDS = 1500
CTEST_LIST_TIMEOUT_SECONDS = read_script_time_limit("_ctestListSeconds")   # `ctest --show-only` — 항목만 읽는다


@dataclass(frozen=True)
class CtestItem:
    name: str
    command: tuple[str, ...]
    working_directory: str
    timeout_seconds: int = CTEST_DEFAULT_TIMEOUT_SECONDS   # ctest TIMEOUT 속성
    labels: tuple[str, ...] = ()                           # ctest LABELS 속성
    evaluated_by_output: bool = False                      # ctest 가 PASS_REGULAR_EXPRESSION · WILL_FAIL 로 판정한다(음성 시나리오는 보고의 실패가 통과다)
    slots: int = 1                                         # ctest PROCESSORS 속성(체인은 함께 도는 백엔드 수)
    is_serial: bool = False                                # ctest RUN_SERIAL 속성
    locks: tuple[str, ...] = ()                            # ctest RESOURCE_LOCK 속성
    depends: tuple[str, ...] = ()                          # ctest DEPENDS 속성(CPU 를 다 쓰는 항목 뒤에 돌 것)


def parse_ctest_items(json_text: str) -> list[CtestItem]:
    """`ctest --show-only=json-v1` 의 항목(이름 · 명령 · 작업 폴더 · 시한 · 출력 판정). 명령이 없는 항목(꺼 둔 것)은 뺀다."""
    item_list: list[CtestItem] = []
    for test in json.loads(json_text).get("tests", []):
        if not test.get("command"):
            continue
        properties = {prop.get("name"): prop.get("value") for prop in test.get("properties", [])}
        timeout = int(float(properties.get("TIMEOUT", CTEST_DEFAULT_TIMEOUT_SECONDS)))
        labels = properties.get("LABELS") or ()
        evaluated_by_output = bool(properties.get("PASS_REGULAR_EXPRESSION")) or properties.get("WILL_FAIL") is True
        item_list.append(CtestItem(test["name"], tuple(expand_response_files(test["command"])), properties.get("WORKING_DIRECTORY", ""), timeout,
                                   tuple(labels) if isinstance(labels, list) else (str(labels),), evaluated_by_output,
                                   int(properties.get("PROCESSORS", 1)), properties.get("RUN_SERIAL") is True,
                                   tuple(properties.get("RESOURCE_LOCK") or ()), tuple(properties.get("DEPENDS") or ())))
    return item_list


def read_ctest_items(build_dir: Path, label_regex: str = "") -> list[CtestItem]:
    """@p build_dir 의 ctest 항목(@p label_regex 를 주면 그 라벨만). 빌드 폴더가 없거나 ctest 가 지면 CommandError."""
    if not build_dir.is_dir():
        raise CommandError(f"{build_dir} 가 없다 - 빌드 뒤에 ctest 항목을 읽는다")
    filters = ["-L", label_regex] if label_regex else []
    shown = run_process(["ctest", "--show-only=json-v1", *filters], cwd=build_dir, timeout_seconds=CTEST_LIST_TIMEOUT_SECONDS)
    if not shown.succeeded:
        raise CommandError(f"{build_dir} 의 ctest 항목을 읽지 못했다: {(shown.stderr or shown.stdout).strip()[:200]}")
    return parse_ctest_items(shown.stdout)


def list_evaluated_items(item_list: Iterable[CtestItem]) -> list[CtestItem]:
    """측정만 하는 항목을 뺀 것. 측정 항목으로 돈 부하 시나리오를 통과로 적으면 gpu-release 가 검증 층을 켠 체인에서 그 단계를 뺀다."""
    return [item for item in item_list if not MEASURE_LABELS & set(item.labels)]


def read_pair_scenarios(item: CtestItem) -> list[str]:
    """두 번 기동 쌍 항목이 선언한 시나리오(`-DSCENARIOS=a,b`, Content 기준). 쌍 항목이 아니면 빈 목록."""
    listed = next((part[len(SCENARIOS_DEFINE):] for part in item.command if part.startswith(SCENARIOS_DEFINE)), "")
    return [scenario for scenario in listed.split(",") if scenario]
