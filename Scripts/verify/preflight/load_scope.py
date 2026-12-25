"""
Scripts/verify/preflight/load_scope.py

묶음 검증의 load 단계가 이번에 돌 부하 항목(ctest 라벨 load). 규모마다 항목이 하나라 모두 돌면 단계 시한을 넘을 수 있다. 규모는 줄이지 않고 첫 측정 몫
(`Config/Dev/TimeLimits.json` 의 `_preflightLoadFirstPassSeconds`)에 드는 시나리오만 돌고, 나머지는 다음 묶음으로 미룬다. gpu-release 가 바뀐 것만 도는 것과 같은
자리다(gpu_scope.py — 언리얼 Horde 가 제출마다 영향 범위만 돌고 전체 실행을 따로 두는 것).

  차례      바뀐 것이 닿는 시나리오 → 지난 load 실행이 돌지 않은 시나리오(미뤘거나 새것) → 나머지(이름 차례). 미룬 것이 다음 묶음에서 앞에 서므로 굶지 않는다
  묶음      한 시나리오의 규모는 함께 돌거나 함께 미룬다(증가율이 이웃한 두 규모를 견준다)
  걸린 초   지난 load 실행의 ctest 로그. 돈 적 없는 항목은 아는 값의 중앙값으로 치고, 아는 값이 하나도 없으면(첫 실행) 모두 돈다

미룬 항목은 `load-budget check --deferred` 가 판정에서 뺀다. 엔진 코드만 바뀐 묶음은 닿는 시나리오가 없어 둘째 · 셋째 차례로만 고른다.
"""

from __future__ import annotations

import re
import statistics
from dataclasses import dataclass
from pathlib import Path
from typing import Mapping, Sequence

from common.app_arguments import read_value
from common.git import get_main_working_tree
from common.golden_names import find_golden_scenario
from common.project_paths import get_build_dir
from verify.preflight.changed_tests import LOAD_LABEL, CtestItem
from verify.preflight.gpu_scope import ContentReach, find_content_reach, read_ctest_items, read_scope_inputs

SCALE_SUFFIX = re.compile(r"\.x\d+$")   # 부하 항목 이름 끝의 규모(`Scenario.testbed.load.townsfolk.x50` · `OnlineLoadBot.load.chat_send_p99.x100`)


@dataclass(frozen=True)
class LoadPlan:
    """load 가 돌 것. `list_run` 이 None 이면 부하 항목 전부다."""

    list_run: tuple[str, ...] | None
    list_deferred: tuple[str, ...]   # 첫 측정 몫에 들지 않아 다음 묶음으로 미룬 항목
    reason: str


def decide_load_plan(list_item: Sequence[CtestItem], map_seconds: Mapping[str, float], seconds: float, reach: ContentReach | None = None) -> LoadPlan:
    """
    부하 항목 @p list_item 가운데 @p seconds 안에 돌 것. @p map_seconds 는 지난 실행에서 항목마다 걸린 초, @p reach 는 바뀐 것이 닿는 범위(없으면 차례에 쓰지 않는다)다.
    첫 시나리오는 몫을 넘어도 돈다(아무것도 돌지 않는 묶음을 만들지 않는다).
    """
    map_group: dict[str, list[CtestItem]] = {}
    for item in list_item:
        map_group.setdefault(SCALE_SUFFIX.sub("", item.name), []).append(item)
    list_known = [map_seconds[item.name] for item in list_item if item.name in map_seconds]
    unknown_seconds = statistics.median(list_known) if list_known else 0.0

    def rank(group: str) -> tuple[bool, bool, str]:
        reached = reach is not None and any(reach.is_reached(item, (read_value(item.command, "scenario") or "").split(",")) for item in map_group[group])
        return not reached, all(item.name in map_seconds for item in map_group[group]), group

    list_run: list[str] = []
    list_deferred: list[str] = []
    total = 0.0
    for group in sorted(map_group, key=rank):
        cost = sum(map_seconds.get(item.name, unknown_seconds) for item in map_group[group])
        fits = not list_run or total + cost <= seconds
        (list_run if fits else list_deferred).extend(item.name for item in map_group[group])
        total += cost if fits else 0.0
    if not list_deferred:
        return LoadPlan(None, (), f"부하 항목 {len(list_item)} 개 전부(어림 {total:.0f} 초 · 첫 측정 몫 {seconds:.0f} 초)")
    return LoadPlan(tuple(list_run), tuple(list_deferred),
                    f"부하 항목 {len(list_item)} 개 가운데 {len(list_run)} 개(어림 {total:.0f} 초) · 미룬 항목 {len(list_deferred)} 개(첫 측정 몫 {seconds:.0f} 초를 넘는다)")


def read_load_plan(project_root: Path, preset: str, sha: str, base: str | None, seconds: float, map_seconds: Mapping[str, float]) -> LoadPlan:
    """
    `decide_load_plan` 을 git · 빌드 폴더로 부른다. 읽지 못하면 RuntimeError. @p base 는 마지막 load 통과 커밋이고 None(`--full`)이면 닿는 범위를 차례에 쓰지 않는다.
    참조 표를 읽는 일은 미룰 것이 있을 때만 한다. 빌드 폴더는 메인 작업 폴더의 것이다(`gpu_scope.read_gpu_plan` 과 같다).
    """
    list_item = [item for item in read_ctest_items(get_build_dir(preset, get_main_working_tree(project_root))) if LOAD_LABEL in item.labels]
    plan = decide_load_plan(list_item, map_seconds, seconds)
    if base is None or not plan.list_deferred:
        return plan
    list_changed, map_reference = read_scope_inputs(project_root, sha, base)
    reach = find_content_reach(list_changed, lambda golden: find_golden_scenario(project_root, golden), map_reference, list_item)
    return decide_load_plan(list_item, map_seconds, seconds, reach)
