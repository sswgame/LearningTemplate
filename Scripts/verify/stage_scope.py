"""
Scripts/verify/stage_scope.py

묶음 검증 gpu-release 가 돌 Release ctest 항목. 기본은 바뀐 것만이고(사용자 결정 2026-11-30: 묶음마다 전체를 돌지 않는다, 엔진 코드의 결함은 증분 빌드 · 단위가 드러낸다),
전체는 `preflight.sh --full` 로만 돈다. 언리얼 CI(Horde)가 제출마다 영향 범위 묶음을 돌고 전체 실행을 따로 두는 자리다.

  범위    마지막 gpu-release 통과 커밋 뒤 바뀐 파일(`_nonInputPaths` 는 뺀다)에서 시나리오가 없는 항목(단위 · 임포트) 전부와, 바뀐 시나리오 · 골든,
          바뀐 에셋에서 참조를 거꾸로 따라 닿는 시나리오나 명령줄 에셋(`-gv_firstScene=`)의 항목만 돈다(changed 와 같은 장치 — changed_tests ·
          affected_tests, 상한 없이). 바뀐 소스는 그 형식이 정의한 감시 값 · 단계 · 개발 명령 · 로그 id 를 쓰는 시나리오를 고른다 — 닿는 수가 `_gpuSourceReachWide` 이하면 전부,
          넘으면(자동화 단계 · 공용 감시 값) 표본만이다(`affected_tests.select_source_scenarios`). changed 는 파일마다 표본만 돌아, 여기서 고르지 않으면 형식의 나머지 시나리오는
          어디서도 돌지 않는다. 체인 항목은 닿은 단계만 돌고 나머지 단계는 App 이 뺀다(환경 변수 SW_SCENARIO_SKIP_FILE,
          `AutomationScenarioChain::applyPassedStageFile` — 체인의 첫 단계는 남는다). 시나리오가 쓰는 이름을 정의하지 않는 코드만 바뀌었으면 시나리오 항목은 돌지 않는다.
          이 단계의 바뀐 입력(지운 것 포함)이 모두 스크립트 자체 테스트면 그 파일을 띄우는 `Scripts.*` 항목만 돈다(`decide_scope`).
  전체    `--full` 이면 Release ctest 전부(재기만 하는 라벨 load · soak 만 뺀다).
  뺀 항목 같은 sha 에서 changed 가 통째로 돌아 통과시킨 ctest 항목(changed_tests.PASSED_TESTS_FILE). 이어 돈 changed 는 앞 실행에서 통과했고 그 뒤 입력이
          그대로인 항목 · 시나리오도 이 sha 의 기록에 이어 적는다(changed_tests.accumulate_passed).
  뺀 단계 같은 sha 에서 changed 가 통과시킨 시나리오(체인의 나누기 이상으로 돌았다) — changed 가 돈 것을 gpu-release 가 다시 돌지 않는다. changed 의 닿음 상한
          (`_changedReachPerFile` · `_changedReachTotal`)을 넘은 시나리오와, 큰 묶음에서 changed 가 여기 맡긴 시나리오(`changed_tests._select_deferred`, 이 범위의 `list_scenario` 안에서만 맡긴다)가 여기서 처음 돈다.
  진 체인 통과가 유효한 단계를 진 이름과 함께 진 커밋에 적는다(`verify_record.write_failed_tests`): 진 체인의 부모 보고가 통과를 확인한 단계(`list_stage_results`),
          같은 목록의 다른 몫(`<이름>.onebackend` 와 그 짝)이 통과로 끝낸 실행의 단계, 앞선 통과가 덮어 이번 범위에서 뺀 단계다. 다음 실행은 그 체인에서 진 단계 · 돌지 못한 단계와 진 커밋 뒤 바뀐 것이 닿는 단계만 돈다(`merge_pending`). 앞 단계가 남긴 상태 때문에 지는 단계
          (체인에서만 진다)는 이 실행이 보지 못한다. 그것은 `scenario-bisect --rerun-failed` 가 앞 단계를 붙여 가른다.
"""

from __future__ import annotations

from dataclasses import dataclass, replace
from pathlib import Path
from typing import AbstractSet, Callable, Mapping, Sequence

from common.config_file import read_json
from common.app_run import CRASH_RESULT, PASSED_RESULTS, read_json_object, read_value
from common.git import get_main_working_tree, list_changed_files, list_tracked_files
from common.content_layout import find_golden_scenario
from common.key_tables import ReportKey
from common.project_paths import SCRIPT_TEST_ROOT, get_build_dir
from common.verify_config import read_verify_list, read_verify_number
from assets.asset_guid import CONTENT_FOLDER, find_base_asset_id
from verify.affected_tests import (SCENARIO_SUFFIX, find_asset_of, find_referrer_closure, is_asset_change, map_referrers, read_reference_map, read_source_reach,
                                   select_source_scenarios)
from verify.changed_tests import PASSED_TESTS_FILE, ChangedFile, select_scenarios
from verify.ctest_items import CtestItem, list_evaluated_items, read_ctest_items, read_pair_scenarios
from verify.verify_record import (PARENT_REPORT_NAME, PASSED_RESULT, BackendRun, find_input_changes, list_stage_input_changes, read_parent_report,
                                  read_passed_stages)


# ------------------------------------------------------------------------------
# gpu-release 단계가 돌 ctest 항목
# ------------------------------------------------------------------------------
SCENARIO_LABELS = frozenset({"hostgpu", "net"})   # 시나리오를 띄우는 항목 — 범위면 닿는 것만 돈다. 나머지(nogpu · import)는 늘 돈다
GPU_RELEASE_RECORD = "gpu-release"   # 통과 기록 · 이어 돌기 기록의 칸 — 묶음 검증의 `GpuReleaseStage` 가 이 상수를 제 기록 이름으로 쓴다(`changed_tests.CHANGED_RECORD` 와 같은 자리)


@dataclass(frozen=True)
class ContentReach:
    """바뀐 파일이 닿는 것(Content 기준)."""

    scenarios: frozenset[str]
    assets: frozenset[str]             # 바뀐 에셋과 그것을 참조하는 에셋 전부 — 명령줄로 에셋을 여는 항목을 고른다
    list_unreached: tuple[str, ...]    # 시나리오에도 명령줄에도 닿지 않은 바뀐 에셋

    def is_reached(self, item: CtestItem, list_scenario: Sequence[str]) -> bool:
        """@p item 이 바뀐 에셋을 명령줄로 열거나 바뀐 것이 닿는 시나리오를 띄우나."""
        return bool(self.assets & _list_command_assets(item)) or not self.scenarios.isdisjoint(list_scenario)


@dataclass(frozen=True)
class GpuPlan:
    """gpu-release 가 돌 것. `list_run` 이 None 이면 전체다."""

    list_run: tuple[str, ...] | None
    list_excluded: tuple[str, ...]
    reason: str
    list_skip_scenario: tuple[str, ...] = ()   # 체인에서 뺄 시나리오(Content 기준, `-scenario=` 철자) — 앞선 통과가 덮는 단계라, 이번에 지면 통과가 유효한 단계로 이어 적는다
    list_scenario: tuple[str, ...] = ()        # 범위로 돌 시나리오 전부(전체면 비운다) — changed 가 이 가운데 것을 맡긴다

    def describe(self) -> str:
        """끝 줄 · 단계 시간 표의 한 칸 — `전체 · 뺀 항목 m` 또는 `범위(n 항목) · 뺀 항목 m`, 뺀 단계가 있으면 `· 뺀 단계 k` 를 붙인다."""
        scope = "전체" if self.list_run is None else f"범위({len(self.list_run)} 항목)"
        skipped = f" · 뺀 단계 {len(self.list_skip_scenario)}" if self.list_skip_scenario else ""
        return f"{scope} · 뺀 항목 {len(self.list_excluded)}{skipped}"


def _list_item_scenarios(item: CtestItem, map_net_test: Mapping[str, Sequence[str]]) -> list[str] | None:
    """항목이 띄우는 시나리오(Content 기준) — 체인 `-scenario=`, 쌍 `-DSCENARIOS=`, 여러 프로세스 항목은 세션 표. 모르면 None."""
    listed = read_value(item.command, "scenario")
    if listed:
        return listed.split(",")
    list_pair = read_pair_scenarios(item)
    if list_pair:
        return list_pair
    return list(map_net_test[item.name]) if item.name in map_net_test else None


def _list_command_assets(item: CtestItem) -> set[str]:
    """명령줄 값(`-이름=값`)의 글 — Content 경로면 그 에셋을 연다(`-gv_firstScene=game/…/editor_test.scene.xml`)."""
    return {part.partition("=")[2].lower() for part in item.command if "=" in part}


def _find_launched_tests(list_changed: Sequence[str], list_item: Sequence[CtestItem]) -> dict[str, list[str]]:
    """
    바뀐 스크립트 자체 테스트(`SCRIPT_TEST_ROOT` 아래, 저장소 기준) → 그 파일을 명령줄 인자로 받는 항목 이름(`Scripts.*`, Test/Integration/CMakeLists.txt).
    인자는 빌드한 폴더의 절대 경로라 끝이 `/<저장소 기준 경로>` 인지로 견준다. 어느 항목도 띄우지 않는 파일(테스트들이 함께 쓰는 도우미)은 싣지 않는다.
    다른 폴더의 파일은 항목이 인자로 받아도 보지 않는다(`cmake -P` 스크립트 · 봇 시나리오는 다른 항목 · 빌드도 읽을 수 있다).
    """
    map_file_name: dict[str, list[str]] = {}
    for path in list_changed:
        if path.startswith(SCRIPT_TEST_ROOT):
            map_file_name.setdefault(path.rpartition("/")[2], []).append(path)
    map_launched: dict[str, list[str]] = {}
    for item in list_item if map_file_name else ():
        for part in item.command:
            argument = part.replace("\\", "/")
            for path in map_file_name.get(argument.rpartition("/")[2], ()):
                if argument.endswith(f"/{path}"):
                    map_launched.setdefault(path, []).append(item.name)
    return map_launched


def _select_scope_tests(list_item: Sequence[CtestItem], set_scenario: AbstractSet[str], set_asset: AbstractSet[str], map_net_test: Mapping[str, Sequence[str]],
                        set_passed_scenario: AbstractSet[str] = frozenset(), set_launched: AbstractSet[str] = frozenset(), *, include_plain: bool = True) -> tuple[list[str], list[str]]:
    """
    (범위로 돌 항목, 체인에서 뺄 단계) — 시나리오를 띄우지 않는 항목 전부와, 고른 시나리오나 닿은 에셋을 여는 시나리오 항목. 시나리오를 모르는 시나리오 항목도 돈다.
    @p set_passed_scenario(같은 sha 에서 changed 가 통과시킨 시나리오)는 돌 단계에서 뺀다. 체인 항목은 돌 단계 밖을 모두 뺄 단계로 싣는다.
    @p include_plain 이 거짓이면 시나리오를 띄우지 않는 항목은 @p set_launched(바뀐 자체 테스트를 띄우는 항목)만 싣는다(진 항목을 잇는 실행의 진 이름은 호출한 쪽이 더한다).
    """
    list_name: list[str] = []
    list_skip: list[str] = []
    for item in list_evaluated_items(list_item):
        if not SCENARIO_LABELS & set(item.labels):
            if include_plain or item.name in set_launched:
                list_name.append(item.name)
            continue
        list_scenario = _list_item_scenarios(item, map_net_test)
        if list_scenario is None:
            list_name.append(item.name)
            continue
        whole = bool(set_asset & _list_command_assets(item))   # 명령줄 에셋은 모든 단계가 연다
        list_wanted = [scenario for scenario in list_scenario if (whole or scenario in set_scenario) and scenario not in set_passed_scenario]
        if not list_wanted:
            continue
        list_name.append(item.name)
        if read_value(item.command, "scenario"):
            list_skip += [scenario for scenario in list_scenario if scenario not in list_wanted]
    return list_name, list_skip


def _find_content_reach(list_changed: Sequence[str], find_scenario: Callable[[str], str], map_reference: Mapping[str, set[str]], list_item: Sequence[CtestItem],
                        set_source_scenario: AbstractSet[str] = frozenset()) -> ContentReach:
    """
    바뀐 파일(@p list_changed, 저장소 기준)이 닿는 시나리오 · 에셋. @p find_scenario 는 골든 저장소 경로 → 시나리오 저장소 경로
    (`content_layout.find_golden_scenario`), @p map_reference 는 Content 기준 참조 표, @p set_source_scenario 는 바뀐 소스가 정의한 이름을 쓰는 시나리오(`read_scope_inputs`)다.
    """
    set_scenario = set(select_scenarios([ChangedFile("M", path) for path in list_changed], find_scenario)) | set_source_scenario
    set_command_asset = {asset for item in list_item for asset in _list_command_assets(item)}
    map_referrer = map_referrers(map_reference)
    set_asset: set[str] = set()
    list_unreached: list[str] = []
    for path in list_changed:
        asset_id = find_base_asset_id(path)
        if asset_id is None or not is_asset_change(path):
            continue
        closure = find_referrer_closure(find_asset_of(asset_id), map_referrer)
        reached = {asset for asset in closure if asset.endswith(SCENARIO_SUFFIX)}
        if not reached and not closure & set_command_asset:
            list_unreached.append(path)
        set_scenario |= reached
        set_asset |= closure
    return ContentReach(frozenset(set_scenario), frozenset(set_asset), tuple(list_unreached))


def decide_scope(list_changed: Sequence[str], find_scenario: Callable[[str], str], map_reference: Mapping[str, set[str]],
                 list_item: Sequence[CtestItem], map_net_test: Mapping[str, Sequence[str]], list_passed_scenario: Sequence[str] = (),
                 *, include_plain: bool = True, list_input: Sequence[str] | None = None, set_source_scenario: AbstractSet[str] = frozenset()) -> tuple[list[str], list[str], str]:
    """
    (범위로 돌 항목, 체인에서 뺄 단계, 까닭). 인자는 `_find_content_reach` 와 같다.
    시나리오를 띄우지 않는 항목은 @p include_plain 이면 모두, 아니면 바뀐 자체 테스트를 띄우는 것(`_find_launched_tests`)만 돈다.
    @p list_input 은 이 단계의 바뀐 입력이다(지운 것 포함, `verify_record.list_stage_input_changes`). 모두 항목이 띄우는 자체 테스트면 그 항목만 돈다 —
    시나리오를 모르는 시나리오 항목(초상화 굽기)도 뺀다. 지운 파일은 띄우는 항목이 없어 좁히지 않는다(지운 것이 소스나 테스트들이 함께 쓰는 도우미일 수 있다).
    입력이 비어도(None 포함) 좁히지 않는다.
    """
    list_evaluated = list_evaluated_items(list_item)
    reach = _find_content_reach(list_changed, find_scenario, map_reference, list_evaluated, set_source_scenario)
    map_launched = _find_launched_tests(list_changed, list_evaluated)
    set_launched = {name for list_test in map_launched.values() for name in list_test}
    is_narrowed = include_plain and bool(list_input) and all(path in map_launched for path in list_input)
    list_name, list_skip = _select_scope_tests(list_item, reach.scenarios, reach.assets, map_net_test, set(list_passed_scenario), set_launched, include_plain=include_plain)
    if is_narrowed:
        list_name, list_skip = [name for name in list_name if name in set_launched], []
    # 코드가 이름으로 고르는 에셋은 참조 표에 없다 — 그 시나리오가 필요하면 --full
    unreached = f" · 닿는 항목이 없는 에셋 {len(reach.list_unreached)} 개(예: {reach.list_unreached[0]} - 필요하면 --full)" if reach.list_unreached else ""
    narrowed = f" · 바뀐 입력 {len(list_input or ())} 개가 모두 자체 테스트라 그것을 띄우는 항목 {len(list_name)} 개만 돈다" if is_narrowed else ""
    return list_name, list_skip, f"바뀐 {len(list_changed)} 개가 시나리오 {len(reach.scenarios)} 개에 닿는다{unreached}{narrowed}"


def apply_changed_passed(list_run: Sequence[str] | None, list_passed: Sequence[str], reason: str, list_skip_scenario: Sequence[str] = ()) -> GpuPlan:
    """
    changed 가 통과시킨 항목을 뺀다. 전체면 ctest `-E` 로 뺄 이름, 범위면 돌 목록에서 지운 이름이다. @p list_skip_scenario 는 체인에서 뺄 단계다
    (전체면 changed 가 통과시킨 시나리오, 범위면 `_select_scope_tests` 가 고른 것).
    """
    set_passed = set(list_passed)
    list_skip = tuple(sorted(set(list_skip_scenario)))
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
    document = read_json(path)
    if document.get("sha") != sha:
        return [], []
    return list(document["tests"]), list(document.get("scenarios", []))


def read_scope_inputs(project_root: Path, sha: str, base: str) -> tuple[list[str], dict[str, set[str]], set[str]]:
    """
    (@p base 뒤 더하거나 바뀐 입력 파일, Content 참조 표, 바뀐 소스가 정의한 이름을 쓰는 시나리오) — 범위 판정의 입력. 지운 파일은 뺀다: 지운(옮긴) 골든은 메타가 없어 시나리오를 물을 수 없고,
    지운 에셋을 여는 시나리오는 참조를 고친 파일이 바뀐 것으로 든다. 소스가 닿는 시나리오는 changed 와 같은 읽기(`affected_tests.read_source_reach`)이고 넓게 닿는 파일만 표본이다(`select_source_scenarios`).
    """
    list_changed = find_input_changes(list_changed_files(project_root, f"{base}...{sha}", diff_filter="d"), read_verify_list("_nonInputPaths", project_root))
    map_file_use, map_reference = read_reference_map(project_root, list_tracked_files(project_root, CONTENT_FOLDER))
    set_source_scenario = select_source_scenarios(read_source_reach(project_root, list_changed, map_file_use, map_reference), int(read_verify_number("_gpuSourceReachWide", project_root)),
                                                  int(read_verify_number("_changedReachPerFile", project_root)))
    return list_changed, map_reference, set_source_scenario


def merge_pending(list_run: Sequence[str], list_skip: Sequence[str], list_pending: Sequence[str], list_item: Sequence[CtestItem],
                  map_net_test: Mapping[str, Sequence[str]], set_passed_scenario: AbstractSet[str] = frozenset(),
                  set_passed_stage: AbstractSet[str] = frozenset()) -> tuple[list[str], list[str], list[str]]:
    """
    (돌 항목, 체인에서 뺄 단계, 지금 없는 진 이름). 진 체인은 진 단계 · 돌지 못한 단계와 진 커밋 뒤 바뀐 것이 닿는 단계(@p list_run 에 든 체인에서 @p list_skip 에 없는 것)만 돈다.
    빼는 것은 진 커밋까지 통과가 유효하다고 적힌 단계(@p set_passed_stage)와 같은 sha 에서 changed 가 통과시킨 단계(@p set_passed_scenario)뿐이다.
    통과 기록이 없는 체인과 단계를 나누지 않는 항목(쌍 · 여러 프로세스 · 단위)은 통째로 돈다.
    """
    map_item = {item.name: item for item in list_item}
    list_known = [name for name in list_pending if name in map_item]
    set_skip = set(list_skip)
    set_pending_stage: set[str] = set()
    list_pending_skip: list[str] = []
    for name in list_known:
        list_scenario = _list_item_scenarios(map_item[name], map_net_test) or []
        set_pending_stage.update(list_scenario)
        if not read_value(map_item[name].command, "scenario"):
            continue
        set_wanted = set(list_scenario) - set_skip if name in list_run else set()
        list_pending_skip += [scenario for scenario in list_scenario
                              if scenario in set_passed_scenario or (scenario in set_passed_stage and scenario not in set_wanted)]
    list_kept = [scenario for scenario in list_skip if scenario not in set_pending_stage]
    return list(dict.fromkeys([*list_run, *list_known])), list(dict.fromkeys([*list_kept, *list_pending_skip])), [name for name in list_pending if name not in map_item]


def list_stage_results(list_run: Sequence[BackendRun], list_mismatch: Sequence[str] = ()) -> dict[str, bool]:
    """
    체인 실행 하나(부모 보고의 백엔드 자식들 `history_store.read_parent_report`)의 단계(시나리오 경로) → 통과했나.
    참이면 다음 실행이 그 단계를 다시 돌지 않으므로 확인한 것만 참이다: 맡은 백엔드가 모두 통과 · 건너뜀 보고를 냈고 하나 이상은 `Passed` 다.
    보고가 없거나(크래시 · 끊김 · 돌지 못함) 백엔드 사이 기록이 다른 단계(@p list_mismatch 의 `<경로>: <까닭>` 줄)는 거짓이다.
    끝 단계의 지은 `Crash` 말고 진 단계가 없는 자식은 맡은 단계가 모두 거짓이다 — 종료 중에 진 것(오류 줄 · 누수)이면 어느 단계 탓인지 모른다.
    """
    set_passed: set[str] = set()
    set_failed: set[str] = set()
    for run in list_run:
        if run.is_skipped():
            continue
        list_result = [None if stage.report is None else stage.report.get(ReportKey.result) for stage in run.stages]
        is_unblamed = bool(list_result) and list_result[-1] == CRASH_RESULT and all(result in PASSED_RESULTS for result in list_result[:-1])
        for stage, result in zip(run.stages, list_result, strict=True):
            if is_unblamed or result not in PASSED_RESULTS:
                set_failed.add(stage.path)
            elif result == PASSED_RESULT:
                set_passed.add(stage.path)
    set_seen = {stage.path for run in list_run for stage in run.stages}
    for line in list_mismatch:
        list_named = [path for path in set_seen if line.startswith(f"{path}: ")]
        set_failed.update(list_named or set_seen)   # 어느 단계의 줄인지 못 읽으면 모두 진 것으로 둔다
    return {path: path in set_passed and path not in set_failed for path in set_seen}


def read_failed_chain_stages(automation_dir: Path, since: float) -> dict[str, bool]:
    """
    @p since(ctest 시작 표지의 수정 시각) 뒤에 쓰인 체인 부모 보고(`<Automation>/<시나리오>/per-backend-<pid>/parent.json`) 가운데 진 단계가 있는 것의 단계 → 통과했나(`list_stage_results`).
    통과한 체인은 다음 실행이 다시 돌지 않아 싣지 않는다. 다만 진 체인과 선언 목록이 같은 통과 실행은 통과 단계를 싣는다 — `<이름>` 과 `<이름>.onebackend` 는 같은 목록을
    한 몫씩 돌아, 빼면 다음 실행이 통과한 짝의 몫까지 돌 단계로 센다. 보고를 못 읽었거나 진 단계를 짚지 못한 체인(모든 단계가 참)은 싣지 않아, 그 체인이 지면 이번에 돈 단계를 모두 다시 돈다.
    두 보고에 나온 단계는 하나라도 거짓이면 거짓이다.
    """
    map_result: dict[str, bool] = {}
    set_failed_list: set[str] = set()                           # 진 단계가 있는 체인의 선언 목록(`-scenario=`)
    list_passed_chain: list[tuple[str, dict[str, bool]]] = []   # 통과로 끝난 실행의 (선언 목록, 단계 → 통과)
    for parent_path in automation_dir.glob(f"*/per-backend-*/{PARENT_REPORT_NAME}"):
        try:
            if parent_path.stat().st_mtime < since:
                continue
            list_run = read_parent_report(parent_path)
        except (OSError, ValueError, KeyError):   # 쓰는 중이거나 옛 앱의 보고 — 통과로 읽지 않는다
            continue
        run = (read_json_object(parent_path) or {}).get(ReportKey.run, {})
        map_stage = list_stage_results(list_run, run.get(ReportKey.recordMismatches, []))
        listed = str(run.get(ReportKey.scenario, ""))
        if run.get(ReportKey.exitCode) == 0:
            list_passed_chain.append((listed, map_stage))
            continue
        if all(map_stage.values()):
            continue
        set_failed_list.add(listed)
        for path, passed in map_stage.items():
            map_result[path] = passed and map_result.get(path, True)
    for listed, map_stage in list_passed_chain:
        if listed in set_failed_list:
            for path in (path for path, passed in map_stage.items() if passed):
                map_result.setdefault(path, True)
    return map_result


def _describe_pending_chains(list_pending: Sequence[str], list_item: Sequence[CtestItem], list_skip: Sequence[str]) -> str:
    """진 체인마다 `<항목> <돌 단계>/<전체> 단계` — 범위 줄에 붙여 진 단계만 고른 것을 보인다(뺀 첫 단계는 App 이 그래도 돈다)."""
    set_skip = set(list_skip)
    list_note = [f"{item.name} {sum(scenario not in set_skip for scenario in listed.split(','))}/{len(listed.split(','))} 단계"
                 for item in list_item if item.name in list_pending and (listed := read_value(item.command, "scenario"))]
    return f"({', '.join(list_note)})" if list_note else ""


def list_plan_scenarios(plan: GpuPlan, list_item: Sequence[CtestItem], map_net_test: Mapping[str, Sequence[str]]) -> tuple[str, ...]:
    """범위 @p plan 의 항목이 띄우는 시나리오에서 체인에서 뺄 단계를 뺀 것. 뺄 단계는 체인만 읽는다(쌍 · 여러 프로세스 항목은 통째로 돈다)."""
    set_run, set_skip = set(plan.list_run or ()), set(plan.list_skip_scenario)
    return tuple(sorted({scenario for item in list_evaluated_items(list_item) if item.name in set_run for scenario in _list_item_scenarios(item, map_net_test) or ()
                         if scenario not in set_skip or not read_value(item.command, "scenario")}))


def read_gpu_plan(project_root: Path, preset: str, sha: str, base: str | None, list_pending: Sequence[str] = ()) -> GpuPlan:
    """
    `decide_scope` · `apply_changed_passed` 를 git · 빌드 폴더 · Scripts/verify/Verify.json 으로 부른다. @p base 가 None 이면 전체(`--full`)다. 읽지 못하면 RuntimeError · CommandError.
    @p list_pending 은 앞 실행이 진 항목이다: 비어 있지 않으면 @p base 는 그 진 커밋이고, 이번 범위는 그 뒤 바뀐 것이 닿는 시나리오 항목 + 진 항목뿐이다
    (단위 · 임포트 항목은 진 것과 그 뒤 바뀐 자체 테스트를 띄우는 것만 다시 돈다). 진 체인은 그 진 커밋의 기록에 통과가 유효하다고 적힌 단계(`verify_record.read_passed_stages`)를 뺀다.
    진 항목 없이 도는 범위는 이 단계의 바뀐 입력(`verify_record.list_stage_input_changes` — 단계 건너뛰기와 같은 판정, 지운 파일 포함)이 자체 테스트뿐인지 본다(`decide_scope`).
    빌드 폴더는 메인 작업 폴더의 것이다(빌드는 그 폴더에서만 한다) — 워크트리의 `--dry-run` 도 같은 항목으로 찍는다.
    """
    build_dir = get_build_dir(preset, get_main_working_tree(project_root))
    list_passed, list_passed_scenario = read_changed_passed(build_dir, sha)
    if base is None:
        return apply_changed_passed(None, list_passed, "--full - 전체", list_passed_scenario)
    from network_sessions.process_session import read_items as read_net_items
    list_changed, map_reference, set_source_scenario = read_scope_inputs(project_root, sha, base)
    map_net_test = {item.test_name: item.scenarios for item in read_net_items()}
    list_item = read_ctest_items(build_dir)
    list_input = None if list_pending else list_stage_input_changes(project_root, GPU_RELEASE_RECORD, base, sha)
    list_run, list_skip, reason = decide_scope(list_changed, lambda golden: find_golden_scenario(project_root, golden), map_reference, list_item, map_net_test, list_passed_scenario,
                                               include_plain=not list_pending, list_input=list_input, set_source_scenario=set_source_scenario)
    if list_pending:
        list_run, list_skip, list_gone = merge_pending(list_run, list_skip, list_pending, list_item, map_net_test, set(list_passed_scenario),
                                                       set(read_passed_stages(project_root, GPU_RELEASE_RECORD, base)))
        reason += (f" · 앞 실행의 진 항목 {len(list_pending) - len(list_gone)} 개 더함{_describe_pending_chains(list_pending, list_item, list_skip)}"
                   + (f"(없어진 {len(list_gone)} 개는 뺌)" if list_gone else ""))
    plan = apply_changed_passed(list_run, list_passed, f"{base[:10]} 뒤 {reason}", list_skip)
    return replace(plan, list_scenario=list_plan_scenarios(plan, list_item, map_net_test))
