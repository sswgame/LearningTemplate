"""
묶음 검증 gpu-release 가 돌 Release ctest 항목. 언리얼 CI(Horde)가 영향 범위 묶음과 전체 실행을 나누는 자리다.

  전체    마지막 gpu-release 통과 커밋 뒤 바뀐 파일(`_nonInputPaths` 는 뺀다) 가운데 `_gpuScopePaths`(Config/Dev/Verify.json) 글롭 밖이 하나라도 있으면
          Release ctest 전부(부하 라벨 load 만 뺀다). 엔진 · 코어 · RHI 코드, Content/engine 의 셰이더 · 기본 에셋, 빌드 설정은 모든 시나리오에 닿는다.
  범위    모두 글롭 안이면 시나리오가 없는 항목(단위 · 임포트) 전부와, 바뀐 시나리오 · 골든의 항목, 바뀐 에셋에서 참조를 거꾸로 따라 닿는 시나리오나
          명령줄 에셋(`-gv_firstScene=`)의 항목만 돈다(affected_scenarios, 상한 없이). 바뀐 에셋이 어느 항목에도 닿지 않으면 코드가 이름으로 고르는
          에셋일 수 있어 전체를 돈다.
  뺀 항목 같은 sha 에서 changed 가 통째로 돌아 통과시킨 ctest 항목(changed_tests.PASSED_TESTS_FILE).
  뺀 단계 같은 sha 에서 changed 가 모든 백엔드로 통과시킨 시나리오. 큰 체인(Scenario.playground)은 남기고 그 단계만 App 이 뺀다(환경 변수
          SW_SCENARIO_SKIP_FILE, `AutomationScenarioChain::applyPassedStageFile` — 체인의 첫 단계는 남는다).
"""

from __future__ import annotations

import fnmatch
import json
from dataclasses import dataclass
from pathlib import Path
from typing import Mapping, Sequence

from common.app_arguments import read_value
from common.git import list_changed_files, list_tracked_files
from common.paths import get_build_dir
from common.run_process import run_process
from common.verify_config import read_verify_list
from verify.affected_scenarios import SCENARIO_SUFFIX, find_asset_of, find_referrer_closure, is_asset_change, map_referrers, read_reference_map
from verify.changed_tests import PASSED_TESTS_FILE, ChangedFile, CtestItem, parse_ctest_items, read_scenario_names, select_scenarios
from verify.verify_record import find_input_changes

SCENARIO_LABELS = frozenset({"hostgpu", "net"})   # 시나리오를 띄우는 항목 — 범위면 닿는 것만 돈다. 나머지(nogpu · import)는 늘 돈다
LOAD_LABEL = "load"                               # gpu-release 가 늘 빼는 부하 측정(LoadStage 가 따로 돈다)
PAIR_PREFIX = "-DPAIR="                           # 두 번 기동 쌍 항목(`cmake -P RunStateDirPair.cmake`)의 시나리오 앞머리


@dataclass(frozen=True)
class GpuPlan:
    """gpu-release 가 돌 것. `list_run` 이 None 이면 전체다."""

    list_run: tuple[str, ...] | None
    list_excluded: tuple[str, ...]
    reason: str
    list_skip_scenario: tuple[str, ...] = ()   # 체인에서 뺄 시나리오(Content 기준, `-scenario=` 철자)

    def describe(self) -> str:
        """끝 줄 · 단계 시간 표의 한 칸 — `전체 · 뺀 항목 m` 또는 `범위(n 항목) · 뺀 항목 m`, 뺀 단계가 있으면 `· 뺀 단계 k` 를 붙인다."""
        scope = "전체" if self.list_run is None else f"범위({len(self.list_run)} 항목)"
        skipped = f" · 뺀 단계 {len(self.list_skip_scenario)}" if self.list_skip_scenario else ""
        return f"{scope} · 뺀 항목 {len(self.list_excluded)}{skipped}"


def find_outside_change(list_changed: Sequence[str], list_glob: Sequence[str]) -> str | None:
    """글롭 밖의 첫 바뀐 파일(없으면 None, 범위로 돌아도 된다)."""
    return next((path for path in list_changed if not any(fnmatch.fnmatchcase(path, glob) for glob in list_glob)), None)


def list_item_scenarios(item: CtestItem, map_net_test: Mapping[str, Sequence[str]]) -> list[str] | None:
    """항목이 띄우는 시나리오(Content 기준) — 체인 `-scenario=`, 쌍 `-DPAIR=`, 여러 프로세스 항목은 세션 표. 모르면 None."""
    listed = read_value(item.command, "scenario")
    if listed:
        return listed.split(",")
    pair = next((part[len(PAIR_PREFIX):] for part in item.command if part.startswith(PAIR_PREFIX)), None)
    if pair is not None:
        return [f"{pair}.1{SCENARIO_SUFFIX}", f"{pair}.2{SCENARIO_SUFFIX}"]
    return list(map_net_test[item.name]) if item.name in map_net_test else None


def list_command_assets(item: CtestItem) -> set[str]:
    """명령줄 값(`-이름=값`)의 글 — Content 경로면 그 에셋을 연다(`-gv_firstScene=game/…/editortest.scene.xml`)."""
    return {part.partition("=")[2].lower() for part in item.command if "=" in part}


def select_scope_tests(list_item: Sequence[CtestItem], set_scenario: set[str], set_asset: set[str], map_net_test: Mapping[str, Sequence[str]]) -> list[str]:
    """범위로 돌 항목 — 시나리오를 띄우지 않는 항목 전부와, 고른 시나리오나 닿은 에셋을 여는 시나리오 항목. 시나리오를 모르는 시나리오 항목도 돈다."""
    list_name: list[str] = []
    for item in list_item:
        if LOAD_LABEL in item.labels:
            continue
        if not SCENARIO_LABELS & set(item.labels):
            list_name.append(item.name)
            continue
        list_scenario = list_item_scenarios(item, map_net_test)
        if list_scenario is None or set_scenario & set(list_scenario) or set_asset & list_command_assets(item):
            list_name.append(item.name)
    return list_name


def decide_scope(list_changed: Sequence[str], map_scenario_name: Mapping[str, str], map_reference: Mapping[str, set[str]],
                 list_item: Sequence[CtestItem], map_net_test: Mapping[str, Sequence[str]]) -> tuple[list[str] | None, str]:
    """
    (범위로 돌 항목, 까닭) — 항목이 None 이면 전체. @p list_changed 는 모두 범위 글롭 안인 저장소 기준 경로, @p map_scenario_name 은 시나리오(저장소 경로) → 이름,
    @p map_reference 는 Content 기준 참조 표다.
    """
    set_scenario = set(select_scenarios([ChangedFile("M", path) for path in list_changed], list(map_scenario_name), map_scenario_name))
    set_command_asset = {asset for item in list_item for asset in list_command_assets(item)}
    map_referrer = map_referrers(map_reference)
    set_asset: set[str] = set()
    for path in list_changed:
        if not path.startswith("Content/") or not is_asset_change(path):
            continue
        closure = find_referrer_closure(find_asset_of(path[len("Content/"):]), map_referrer)
        reached = {asset for asset in closure if asset.endswith(SCENARIO_SUFFIX)}
        if not reached and not closure & set_command_asset:
            return None, f"{path} 이 닿는 시나리오 · 항목이 없다(코드가 이름으로 고르는 에셋일 수 있다) - 전체"
        set_scenario |= reached
        set_asset |= closure
    list_name = select_scope_tests(list_item, set_scenario, set_asset, map_net_test)
    return list_name, f"바뀐 {len(list_changed)} 개가 모두 범위 글롭 안이고 시나리오 {len(set_scenario)} 개에 닿는다"


def apply_changed_passed(list_run: Sequence[str] | None, list_passed: Sequence[str], reason: str, list_passed_scenario: Sequence[str] = ()) -> GpuPlan:
    """changed 가 통과시킨 항목을 뺀다. 전체면 ctest `-E` 로 뺄 이름, 범위면 돌 목록에서 지운 이름이다. 통과한 시나리오는 체인에서 뺄 단계로 싣는다."""
    set_passed = set(list_passed)
    list_skip = tuple(sorted(set(list_passed_scenario)))
    if list_run is None:
        return GpuPlan(None, tuple(sorted(set_passed)), reason, list_skip)
    return GpuPlan(tuple(name for name in list_run if name not in set_passed), tuple(sorted(set_passed & set(list_run))), reason, list_skip)


def read_changed_passed(build_dir: Path, sha: str) -> tuple[list[str], list[str]]:
    """
    같은 @p sha 에서 changed 가 통과시킨 (ctest 이름, 시나리오). 다른 sha 이거나 파일이 없으면 빈 목록이다(그 기록은 이 커밋을 보지 않았다).
    `scenarios` 칸이 없는 기록(이 칸 전의 changed)은 시나리오를 빼지 않는다.
    """
    path = build_dir / PASSED_TESTS_FILE
    if not path.is_file():
        return [], []
    document = json.loads(path.read_text(encoding="utf-8"))
    if document.get("sha") != sha:
        return [], []
    return list(document["tests"]), list(document.get("scenarios", []))


def read_ctest_items(build_dir: Path) -> list[CtestItem]:
    if not build_dir.is_dir():
        raise RuntimeError(f"{build_dir} 가 없다 - 빌드 뒤에 범위를 정한다")
    shown = run_process(["ctest", "--show-only=json-v1"], cwd=build_dir)
    if not shown.succeeded:
        raise RuntimeError(f"{build_dir} 의 ctest 항목을 읽지 못했다: {(shown.stderr or shown.stdout).strip()[:200]}")
    return parse_ctest_items(shown.stdout)


def read_gpu_plan(project_root: Path, preset: str, sha: str, base: str) -> GpuPlan:
    """`decide_scope` · `apply_changed_passed` 를 git · 빌드 폴더 · Config/Dev/Verify.json 으로 부른다. 읽지 못하면 RuntimeError."""
    build_dir = get_build_dir(preset, project_root)
    list_passed, list_passed_scenario = read_changed_passed(build_dir, sha)
    list_changed = find_input_changes(list_changed_files(project_root, f"{base}...{sha}"), read_verify_list("_nonInputPaths", project_root))
    outside = find_outside_change(list_changed, read_verify_list("_gpuScopePaths", project_root))
    if outside is not None:
        return apply_changed_passed(None, list_passed, f"{base[:10]} 뒤 범위 글롭(_gpuScopePaths) 밖이 바뀌었다(예: {outside}) - 전체", list_passed_scenario)
    from sessions.ctest_items import read_items as read_net_items
    list_content = list_tracked_files(project_root, "Content")
    _, map_reference = read_reference_map(project_root, list_content)
    map_net_test = {item.test_name: item.scenarios for item in read_net_items()}
    map_scenario_name = read_scenario_names(project_root, [path for path in list_content if path.endswith(SCENARIO_SUFFIX)])
    list_run, reason = decide_scope(list_changed, map_scenario_name, map_reference, read_ctest_items(build_dir), map_net_test)
    return apply_changed_passed(list_run, list_passed, f"{base[:10]} 뒤 {reason}", list_passed_scenario)
