"""
Scripts/verify/load_scope.py

묶음 검증의 load 단계가 이번에 돌 부하 항목(ctest 라벨 load). 규모마다 항목이 하나라 모두 돌면 단계 시한을 넘을 수 있다. 규모는 줄이지 않고 첫 측정 몫
(`Config/Dev/TimeLimits.json` 의 `_preflightLoadFirstPassSeconds`)에 드는 묶음만 돌고, 나머지는 다음 실행으로 미룬다. gpu-release 가 바뀐 것만 도는 것과 같은
자리다(gpu_scope.py — 언리얼 Horde 가 제출마다 영향 범위만 돌고 전체 실행을 따로 두는 것). `--full` 은 몫 대신 단계 시한을 주어 전부 돈다.

  묶음      한 시나리오의 규모는 함께 돌거나 함께 미룬다(증가율이 이웃한 두 규모를 견준다). 기록(`LoadGroupRecord`, build/Verify/load_groups.json)도 묶음마다 하나다
  차례      진 묶음 → `_loadMaxDeferred`(Verify.json) 번 넘게 미룬 묶음 → 바뀐 것이 닿는 묶음 → 많이 미룬 차례(같으면 이름 차례)
  진 묶음   ctest 나 예산 판정에 지면 표시가 남고, 판정까지 통과할 때까지 맨 앞에서 돈다. 커밋 · `--full` 과 무관하다. 진 묶음이 몫에 다 들지 않으면 남은 것이 있는 동안 load 가 진다(통과한
            만큼은 표시가 지워져 다음 실행이 나머지를 돈다. 몫을 넘겨 한 번에 돌리면 단계 시한이 끊을 때마다 처음부터다)
  굶지 않음 미룬 수는 load 가 통과한 실행마다 늘고 돌아서 통과한 묶음만 0 이 된다. 바뀐 것이 닿는 묶음이 늘 앞에 서도 상한을 넘은 묶음이 먼저 돈다
  걸린 초   항목마다 마지막으로 통과한 ctest 의 초를 쌓아 둔다. 기록이 없는 항목은 ctest 가 빌드 폴더에 쌓은 평균(`read_ctest_costs`)으로,
            그것도 없으면 아는 값의 중앙값으로 친다. 아는 값이 하나도 없으면(새 빌드 폴더의 첫 실행) 모두 돈다

미룬 항목은 `load-budget check --deferred` 가 판정에서 뺀다.
"""

from __future__ import annotations

import re
import statistics
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Iterable, Mapping, Sequence

from common.app_run import read_value
from common.git import get_main_working_tree
from common.content_layout import find_golden_scenario
from common.project_paths import get_build_dir
from common.verify_config import read_verify_number
from verify.changed_tests import LOAD_LABEL, CtestItem
from verify.gpu_scope import ContentReach, find_content_reach, read_ctest_items, read_scope_inputs
from verify.verify_record import LoadGroupRecord

CTEST_COST_FILE = Path("Testing") / "Temporary" / "CTestCostData.txt"   # ctest 가 차례를 정하려고 쌓는 `<항목> <돈 횟수> <평균 초>` 줄. `---` 뒤는 진 항목 이름이다
SCALE_SUFFIX = re.compile(r"\.x\d+$")   # 부하 항목 이름 끝의 규모(`Scenario.testbed.load.townsfolk.x50` · `OnlineLoadBot.load.chat_send_p99.x100`)


@dataclass(frozen=True)
class LoadPlan:
    """load 가 돌 것. `list_deferred` 가 비면 `list_run` 은 부하 항목 전부다."""

    list_run: tuple[str, ...]
    list_deferred: tuple[str, ...]   # 첫 측정 몫에 들지 않아 다음 실행으로 미룬 항목
    reason: str
    list_failed_left: tuple[str, ...] = ()   # 앞에서 졌는데 이번에도 몫에 들지 않은 묶음. 있으면 이번 것이 모두 통과해도 load 는 진다


def find_group(test: str) -> str:
    """부하 항목의 묶음 이름(규모를 뗀다. 묶음 이름은 그대로 돌려준다)."""
    return SCALE_SUFFIX.sub("", test)


def read_ctest_costs(build_dir: Path) -> dict[str, float]:
    """항목 → ctest 가 쌓은 평균 초. 파일이 없으면 빈 사전, 돈 적 없는 항목은 뺀다."""
    path = build_dir / CTEST_COST_FILE
    if not path.is_file():
        return {}
    list_fields = [line.split() for line in path.read_text(encoding="utf-8", errors="replace").partition("\n---")[0].splitlines()]
    return {fields[0]: float(fields[2]) for fields in list_fields if len(fields) == 3 and int(fields[1]) > 0}


def decide_load_plan(list_item: Sequence[CtestItem], map_record: Mapping[str, LoadGroupRecord], seconds: float, max_deferred: int, reach: ContentReach | None = None,
                     map_cost: Mapping[str, float] | None = None) -> LoadPlan:
    """
    부하 항목 @p list_item 가운데 @p seconds 안에 돌 것. @p map_record 는 묶음 → 앞 실행들의 기록, @p reach 는 바뀐 것이 닿는 범위(없으면 차례에 쓰지 않는다),
    @p map_cost 는 기록이 없는 항목의 초(`read_ctest_costs`)다.
    맨 앞 묶음은 몫을 넘어도 돈다(아무것도 돌지 않는 실행을 만들지 않는다).
    """
    map_group: dict[str, list[CtestItem]] = {}
    for item in list_item:
        map_group.setdefault(find_group(item.name), []).append(item)
    records = {group: map_record.get(group, LoadGroupRecord()) for group in map_group}
    map_seconds = {**(map_cost or {}), **{test: value for record in records.values() for test, value in record.seconds.items()}}
    list_known = [map_seconds[item.name] for item in list_item if item.name in map_seconds]
    unknown_seconds = statistics.median(list_known) if list_known else 0.0

    def rank(group: str) -> tuple[bool, bool, bool, int, str]:
        record = records[group]
        reached = reach is not None and any(reach.is_reached(item, (read_value(item.command, "scenario") or "").split(",")) for item in map_group[group])
        return not record.failed, record.deferred <= max_deferred, not reached, -record.deferred, group

    list_run: list[str] = []
    list_deferred: list[str] = []
    total = 0.0
    for group in sorted(map_group, key=rank):
        cost = sum(map_seconds.get(item.name, unknown_seconds) for item in map_group[group])
        fits = not list_run or total + cost <= seconds
        (list_run if fits else list_deferred).extend(item.name for item in map_group[group])
        total += cost if fits else 0.0
    failed_count = sum(record.failed for record in records.values())
    failed_note = f" · 앞에서 진 묶음 {failed_count} 개" if failed_count else ""
    if not list_deferred:
        reason = f"부하 항목 {len(list_item)} 개 전부(어림 {total:.0f} 초 · 첫 측정 몫 {seconds:.0f} 초){failed_note}"
    else:
        reason = f"부하 항목 {len(list_item)} 개 가운데 {len(list_run)} 개(어림 {total:.0f} 초) · 미룬 항목 {len(list_deferred)} 개(첫 측정 몫 {seconds:.0f} 초를 넘는다){failed_note}"
    return LoadPlan(tuple(list_run), tuple(list_deferred), reason, tuple(sorted({group for group in map(find_group, list_deferred) if records[group].failed})))


def mark_failed(map_record: dict[str, LoadGroupRecord], list_test: Iterable[str]) -> None:
    """@p list_test(항목이나 묶음 이름)의 묶음을 진 것으로 적는다."""
    for group in {find_group(test) for test in list_test}:
        map_record[group] = replace(map_record.get(group, LoadGroupRecord()), failed=True)


def add_seconds(map_record: dict[str, LoadGroupRecord], map_seconds: Mapping[str, float]) -> None:
    """이번에 통과한 항목의 걸린 초로 바꾼다. 돌지 않은 항목의 초는 남는다."""
    for test, value in map_seconds.items():
        record = map_record.get(find_group(test), LoadGroupRecord())
        map_record[find_group(test)] = replace(record, seconds={**record.seconds, test: value})


def mark_passed(map_record: dict[str, LoadGroupRecord], plan: LoadPlan) -> None:
    """load 가 @p plan 으로 예산 판정까지 통과했다. 돈 묶음은 진 표시와 미룬 수를 지우고, 미룬 묶음은 진 표시를 둔 채 미룬 수만 하나 늘린다. 계획에 없는 묶음(지운 시나리오)의 기록은 버린다."""
    set_run, set_deferred = {find_group(test) for test in plan.list_run}, {find_group(test) for test in plan.list_deferred}
    for group in set(map_record) - set_run - set_deferred:
        del map_record[group]
    for group in set_run:
        map_record[group] = replace(map_record.get(group, LoadGroupRecord()), deferred=0, failed=False)
    for group in set_deferred:
        record = map_record.get(group, LoadGroupRecord())
        map_record[group] = replace(record, deferred=record.deferred + 1)


def read_load_plan(project_root: Path, preset: str, sha: str, base: str | None, seconds: float, map_record: Mapping[str, LoadGroupRecord]) -> LoadPlan:
    """
    `decide_load_plan` 을 git · 빌드 폴더 · Verify.json 으로 부른다. 읽지 못하면 RuntimeError. @p base 는 마지막 load 통과 커밋이고 None(`--full`)이면 닿는 범위를 차례에 쓰지 않는다.
    참조 표를 읽는 일은 미룰 것이 있을 때만 한다. 빌드 폴더는 메인 작업 폴더의 것이다(`gpu_scope.read_gpu_plan` 과 같다).
    """
    build_dir = get_build_dir(preset, get_main_working_tree(project_root))
    list_item, map_cost = [item for item in read_ctest_items(build_dir) if LOAD_LABEL in item.labels], read_ctest_costs(build_dir)
    max_deferred = int(read_verify_number("_loadMaxDeferred", project_root))
    plan = decide_load_plan(list_item, map_record, seconds, max_deferred, map_cost=map_cost)
    if base is None or not plan.list_deferred:
        return plan
    list_changed, map_reference = read_scope_inputs(project_root, sha, base)
    reach = find_content_reach(list_changed, lambda golden: find_golden_scenario(project_root, golden), map_reference, list_item)
    return decide_load_plan(list_item, map_record, seconds, max_deferred, reach, map_cost)
