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
          (`_changedReachPerFile` · `_changedReachTotal`)을 넘은 시나리오만 여기서 처음 돈다.
  진 체인 통과가 유효한 단계를 진 이름과 함께 진 커밋에 적는다(`verify_record.write_failed_tests`): 진 체인의 부모 보고가 통과를 확인한 단계(`list_stage_results`),
          같은 목록의 다른 몫(`<이름>.onebackend` 와 그 짝)이 통과로 끝낸 실행의 단계, 앞선 통과가 덮어 이번 범위에서 뺀 단계다. 다음 실행은 그 체인에서 진 단계 · 돌지 못한 단계와 진 커밋 뒤 바뀐 것이 닿는 단계만 돈다(`merge_pending`). 앞 단계가 남긴 상태 때문에 지는 단계
          (체인에서만 진다)는 이 실행이 보지 못한다. 그것은 `scenario-bisect --rerun-failed` 가 앞 단계를 붙여 가른다.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import AbstractSet, Callable, Mapping, Sequence

from common.config_file import read_json
from common.app_run import CRASH_RESULT, PASSED_RESULTS, read_json_object, read_value
from common.git import get_main_working_tree, list_changed_files, list_tracked_files
from common.content_layout import find_golden_scenario
from common.key_tables import ReportKey
from common.project_paths import SCRIPT_TEST_ROOT, get_build_dir
from common.run_process import run_process
from common.verify_config import read_verify_list, read_verify_number
from assets.asset_guid import CONTENT_FOLDER, find_asset_id
from verify.affected_tests import (SCENARIO_SUFFIX, find_asset_of, find_referrer_closure, is_asset_change, map_referrers, read_reference_map, read_source_reach,
                                   select_source_scenarios)
from verify.changed_tests import CTEST_LIST_TIMEOUT_SECONDS, PASSED_TESTS_FILE, ChangedFile, CtestItem, list_evaluated_items, parse_ctest_items, read_pair_scenarios, select_scenarios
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
    unreached_list: tuple[str, ...]    # 시나리오에도 명령줄에도 닿지 않은 바뀐 에셋

    def is_reached(self, item: CtestItem, scenario_list: Sequence[str]) -> bool:
        """@p item 이 바뀐 에셋을 명령줄로 열거나 바뀐 것이 닿는 시나리오를 띄우나."""
        return bool(self.assets & _list_command_assets(item)) or not self.scenarios.isdisjoint(scenario_list)


@dataclass(frozen=True)
class GpuPlan:
    """gpu-release 가 돌 것. `list_run` 이 None 이면 전체다."""

    list_run: tuple[str, ...] | None
    excluded_list: tuple[str, ...]
    reason: str
    skip_scenario_list: tuple[str, ...] = ()   # 체인에서 뺄 시나리오(Content 기준, `-scenario=` 철자) — 앞선 통과가 덮는 단계라, 이번에 지면 통과가 유효한 단계로 이어 적는다

    def describe(self) -> str:
        """끝 줄 · 단계 시간 표의 한 칸 — `전체 · 뺀 항목 m` 또는 `범위(n 항목) · 뺀 항목 m`, 뺀 단계가 있으면 `· 뺀 단계 k` 를 붙인다."""
        scope = "전체" if self.list_run is None else f"범위({len(self.list_run)} 항목)"
        skipped = f" · 뺀 단계 {len(self.skip_scenario_list)}" if self.skip_scenario_list else ""
        return f"{scope} · 뺀 항목 {len(self.excluded_list)}{skipped}"


def _list_item_scenarios(item: CtestItem, net_test_map: Mapping[str, Sequence[str]]) -> list[str] | None:
    """항목이 띄우는 시나리오(Content 기준) — 체인 `-scenario=`, 쌍 `-DSCENARIOS=`, 여러 프로세스 항목은 세션 표. 모르면 None."""
    listed = read_value(item.command, "scenario")
    if listed:
        return listed.split(",")
    pair_list = read_pair_scenarios(item)
    if pair_list:
        return pair_list
    return list(net_test_map[item.name]) if item.name in net_test_map else None


def _list_command_assets(item: CtestItem) -> set[str]:
    """명령줄 값(`-이름=값`)의 글 — Content 경로면 그 에셋을 연다(`-gv_firstScene=game/…/editor_test.scene.xml`)."""
    return {part.partition("=")[2].lower() for part in item.command if "=" in part}


def _find_launched_tests(list_changed: Sequence[str], item_list: Sequence[CtestItem]) -> dict[str, list[str]]:
    """
    바뀐 스크립트 자체 테스트(`SCRIPT_TEST_ROOT` 아래, 저장소 기준) → 그 파일을 명령줄 인자로 받는 항목 이름(`Scripts.*`, Test/Integration/CMakeLists.txt).
    인자는 빌드한 폴더의 절대 경로라 끝이 `/<저장소 기준 경로>` 인지로 견준다. 어느 항목도 띄우지 않는 파일(테스트들이 함께 쓰는 도우미)은 싣지 않는다.
    다른 폴더의 파일은 항목이 인자로 받아도 보지 않는다(`cmake -P` 스크립트 · 봇 시나리오는 다른 항목 · 빌드도 읽을 수 있다).
    """
    file_name_map: dict[str, list[str]] = {}
    for path in list_changed:
        if path.startswith(SCRIPT_TEST_ROOT):
            file_name_map.setdefault(path.rpartition("/")[2], []).append(path)
    launched_map: dict[str, list[str]] = {}
    for item in item_list if file_name_map else ():
        for part in item.command:
            argument = part.replace("\\", "/")
            for path in file_name_map.get(argument.rpartition("/")[2], ()):
                if argument.endswith(f"/{path}"):
                    launched_map.setdefault(path, []).append(item.name)
    return launched_map


def _select_scope_tests(item_list: Sequence[CtestItem], scenario_set: AbstractSet[str], asset_set: AbstractSet[str], net_test_map: Mapping[str, Sequence[str]],
                        passed_scenario_set: AbstractSet[str] = frozenset(), launched_set: AbstractSet[str] = frozenset(), *, include_plain: bool = True) -> tuple[list[str], list[str]]:
    """
    (범위로 돌 항목, 체인에서 뺄 단계) — 시나리오를 띄우지 않는 항목 전부와, 고른 시나리오나 닿은 에셋을 여는 시나리오 항목. 시나리오를 모르는 시나리오 항목도 돈다.
    @p passed_scenario_set(같은 sha 에서 changed 가 통과시킨 시나리오)는 돌 단계에서 뺀다. 체인 항목은 돌 단계 밖을 모두 뺄 단계로 싣는다.
    @p include_plain 이 거짓이면 시나리오를 띄우지 않는 항목은 @p launched_set(바뀐 자체 테스트를 띄우는 항목)만 싣는다(진 항목을 잇는 실행의 진 이름은 호출한 쪽이 더한다).
    """
    name_list: list[str] = []
    skips: list[str] = []
    for item in list_evaluated_items(item_list):
        if not SCENARIO_LABELS & set(item.labels):
            if include_plain or item.name in launched_set:
                name_list.append(item.name)
            continue
        scenario_list = _list_item_scenarios(item, net_test_map)
        if scenario_list is None:
            name_list.append(item.name)
            continue
        whole = bool(asset_set & _list_command_assets(item))   # 명령줄 에셋은 모든 단계가 연다
        wanted_list = [scenario for scenario in scenario_list if (whole or scenario in scenario_set) and scenario not in passed_scenario_set]
        if not wanted_list:
            continue
        name_list.append(item.name)
        if read_value(item.command, "scenario"):
            skips += [scenario for scenario in scenario_list if scenario not in wanted_list]
    return name_list, skips


def _find_content_reach(list_changed: Sequence[str], find_scenario: Callable[[str], str], reference_map: Mapping[str, set[str]], item_list: Sequence[CtestItem],
                        source_scenario_set: AbstractSet[str] = frozenset()) -> ContentReach:
    """
    바뀐 파일(@p list_changed, 저장소 기준)이 닿는 시나리오 · 에셋. @p find_scenario 는 골든 저장소 경로 → 시나리오 저장소 경로
    (`content_layout.find_golden_scenario`), @p reference_map 는 Content 기준 참조 표, @p source_scenario_set 는 바뀐 소스가 정의한 이름을 쓰는 시나리오(`read_scope_inputs`)다.
    """
    scenario_set = set(select_scenarios([ChangedFile("M", path) for path in list_changed], find_scenario)) | source_scenario_set
    command_asset_set = {asset for item in item_list for asset in _list_command_assets(item)}
    referrer_map = map_referrers(reference_map)
    asset_set: set[str] = set()
    unreached_list: list[str] = []
    for path in list_changed:
        asset_id = find_asset_id(path)
        if asset_id is None or not is_asset_change(path):
            continue
        closure = find_referrer_closure(find_asset_of(asset_id), referrer_map)
        reached = {asset for asset in closure if asset.endswith(SCENARIO_SUFFIX)}
        if not reached and not closure & command_asset_set:
            unreached_list.append(path)
        scenario_set |= reached
        asset_set |= closure
    return ContentReach(frozenset(scenario_set), frozenset(asset_set), tuple(unreached_list))


def decide_scope(list_changed: Sequence[str], find_scenario: Callable[[str], str], reference_map: Mapping[str, set[str]],
                 item_list: Sequence[CtestItem], net_test_map: Mapping[str, Sequence[str]], passed_scenarios: Sequence[str] = (),
                 *, include_plain: bool = True, input_list: Sequence[str] | None = None, source_scenario_set: AbstractSet[str] = frozenset()) -> tuple[list[str], list[str], str]:
    """
    (범위로 돌 항목, 체인에서 뺄 단계, 까닭). 인자는 `_find_content_reach` 와 같다.
    시나리오를 띄우지 않는 항목은 @p include_plain 이면 모두, 아니면 바뀐 자체 테스트를 띄우는 것(`_find_launched_tests`)만 돈다.
    @p input_list 은 이 단계의 바뀐 입력이다(지운 것 포함, `verify_record.list_stage_input_changes`). 모두 항목이 띄우는 자체 테스트면 그 항목만 돈다 —
    시나리오를 모르는 시나리오 항목(초상화 굽기)도 뺀다. 지운 파일은 띄우는 항목이 없어 좁히지 않는다(지운 것이 소스나 테스트들이 함께 쓰는 도우미일 수 있다).
    입력이 비어도(None 포함) 좁히지 않는다.
    """
    evaluated_list = list_evaluated_items(item_list)
    reach = _find_content_reach(list_changed, find_scenario, reference_map, evaluated_list, source_scenario_set)
    launched_map = _find_launched_tests(list_changed, evaluated_list)
    launched_set = {name for test_list in launched_map.values() for name in test_list}
    is_narrowed = include_plain and bool(input_list) and all(path in launched_map for path in input_list)
    name_list, skips = _select_scope_tests(item_list, reach.scenarios, reach.assets, net_test_map, set(passed_scenarios), launched_set, include_plain=include_plain)
    if is_narrowed:
        name_list, skips = [name for name in name_list if name in launched_set], []
    # 코드가 이름으로 고르는 에셋은 참조 표에 없다 — 그 시나리오가 필요하면 --full
    unreached = f" · 닿는 항목이 없는 에셋 {len(reach.unreached_list)} 개(예: {reach.unreached_list[0]} - 필요하면 --full)" if reach.unreached_list else ""
    narrowed = f" · 바뀐 입력 {len(input_list or ())} 개가 모두 자체 테스트라 그것을 띄우는 항목 {len(name_list)} 개만 돈다" if is_narrowed else ""
    return name_list, skips, f"바뀐 {len(list_changed)} 개가 시나리오 {len(reach.scenarios)} 개에 닿는다{unreached}{narrowed}"


def apply_changed_passed(list_run: Sequence[str] | None, passed_list: Sequence[str], reason: str, skip_scenario_list: Sequence[str] = ()) -> GpuPlan:
    """
    changed 가 통과시킨 항목을 뺀다. 전체면 ctest `-E` 로 뺄 이름, 범위면 돌 목록에서 지운 이름이다. @p skip_scenario_list 는 체인에서 뺄 단계다
    (전체면 changed 가 통과시킨 시나리오, 범위면 `_select_scope_tests` 가 고른 것).
    """
    passed_set = set(passed_list)
    skips = tuple(sorted(set(skip_scenario_list)))
    if list_run is None:
        return GpuPlan(None, tuple(sorted(passed_set)), reason, skips)
    return GpuPlan(tuple(name for name in list_run if name not in passed_set), tuple(sorted(passed_set & set(list_run))), reason, skips)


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


def _read_ctest_items(build_dir: Path) -> list[CtestItem]:
    if not build_dir.is_dir():
        raise RuntimeError(f"{build_dir} 가 없다 - 빌드 뒤에 범위를 정한다")
    shown = run_process(["ctest", "--show-only=json-v1"], cwd=build_dir, timeout_seconds=CTEST_LIST_TIMEOUT_SECONDS)
    if not shown.succeeded:
        raise RuntimeError(f"{build_dir} 의 ctest 항목을 읽지 못했다: {(shown.stderr or shown.stdout).strip()[:200]}")
    return parse_ctest_items(shown.stdout)


def read_scope_inputs(project_root: Path, sha: str, base: str) -> tuple[list[str], dict[str, set[str]], set[str]]:
    """
    (@p base 뒤 더하거나 바뀐 입력 파일, Content 참조 표, 바뀐 소스가 정의한 이름을 쓰는 시나리오) — 범위 판정의 입력. 지운 파일은 뺀다: 지운(옮긴) 골든은 메타가 없어 시나리오를 물을 수 없고,
    지운 에셋을 여는 시나리오는 참조를 고친 파일이 바뀐 것으로 든다. 소스가 닿는 시나리오는 changed 와 같은 읽기(`affected_tests.read_source_reach`)이고 넓게 닿는 파일만 표본이다(`select_source_scenarios`).
    """
    list_changed = find_input_changes(list_changed_files(project_root, f"{base}...{sha}", diff_filter="d"), read_verify_list("_nonInputPaths", project_root))
    file_use_map, reference_map = read_reference_map(project_root, list_tracked_files(project_root, CONTENT_FOLDER))
    source_scenario_set = select_source_scenarios(read_source_reach(project_root, list_changed, file_use_map, reference_map), int(read_verify_number("_gpuSourceReachWide", project_root)),
                                                  int(read_verify_number("_changedReachPerFile", project_root)))
    return list_changed, reference_map, source_scenario_set


def merge_pending(list_run: Sequence[str], skips: Sequence[str], pending_list: Sequence[str], item_list: Sequence[CtestItem],
                  net_test_map: Mapping[str, Sequence[str]], passed_scenario_set: AbstractSet[str] = frozenset(),
                  passed_stage_set: AbstractSet[str] = frozenset()) -> tuple[list[str], list[str], list[str]]:
    """
    (돌 항목, 체인에서 뺄 단계, 지금 없는 진 이름). 진 체인은 진 단계 · 돌지 못한 단계와 진 커밋 뒤 바뀐 것이 닿는 단계(@p list_run 에 든 체인에서 @p skips 에 없는 것)만 돈다.
    빼는 것은 진 커밋까지 통과가 유효하다고 적힌 단계(@p passed_stage_set)와 같은 sha 에서 changed 가 통과시킨 단계(@p passed_scenario_set)뿐이다.
    통과 기록이 없는 체인과 단계를 나누지 않는 항목(쌍 · 여러 프로세스 · 단위)은 통째로 돈다.
    """
    item_map = {item.name: item for item in item_list}
    known_list = [name for name in pending_list if name in item_map]
    skip_set = set(skips)
    pending_stage_set: set[str] = set()
    pending_skips: list[str] = []
    for name in known_list:
        scenario_list = _list_item_scenarios(item_map[name], net_test_map) or []
        pending_stage_set.update(scenario_list)
        if not read_value(item_map[name].command, "scenario"):
            continue
        wanted_set = set(scenario_list) - skip_set if name in list_run else set()
        pending_skips += [scenario for scenario in scenario_list
                              if scenario in passed_scenario_set or (scenario in passed_stage_set and scenario not in wanted_set)]
    kept_list = [scenario for scenario in skips if scenario not in pending_stage_set]
    return list(dict.fromkeys([*list_run, *known_list])), list(dict.fromkeys([*kept_list, *pending_skips])), [name for name in pending_list if name not in item_map]


def list_stage_results(list_run: Sequence[BackendRun], mismatches: Sequence[str] = ()) -> dict[str, bool]:
    """
    체인 실행 하나(부모 보고의 백엔드 자식들 `history_store.read_parent_report`)의 단계(시나리오 경로) → 통과했나.
    참이면 다음 실행이 그 단계를 다시 돌지 않으므로 확인한 것만 참이다: 맡은 백엔드가 모두 통과 · 건너뜀 보고를 냈고 하나 이상은 `Passed` 다.
    보고가 없거나(크래시 · 끊김 · 돌지 못함) 백엔드 사이 기록이 다른 단계(@p mismatches 의 `<경로>: <까닭>` 줄)는 거짓이다.
    끝 단계의 지은 `Crash` 말고 진 단계가 없는 자식은 맡은 단계가 모두 거짓이다 — 종료 중에 진 것(오류 줄 · 누수)이면 어느 단계 탓인지 모른다.
    """
    passed_set: set[str] = set()
    failed_set: set[str] = set()
    for run in list_run:
        if run.is_skipped():
            continue
        results = [None if stage.report is None else stage.report.get(ReportKey.result) for stage in run.stages]
        is_unblamed = bool(results) and results[-1] == CRASH_RESULT and all(result in PASSED_RESULTS for result in results[:-1])
        for stage, result in zip(run.stages, results, strict=True):
            if is_unblamed or result not in PASSED_RESULTS:
                failed_set.add(stage.path)
            elif result == PASSED_RESULT:
                passed_set.add(stage.path)
    seen_set = {stage.path for run in list_run for stage in run.stages}
    for line in mismatches:
        named_list = [path for path in seen_set if line.startswith(f"{path}: ")]
        failed_set.update(named_list or seen_set)   # 어느 단계의 줄인지 못 읽으면 모두 진 것으로 둔다
    return {path: path in passed_set and path not in failed_set for path in seen_set}


def read_failed_chain_stages(automation_dir: Path, since: float) -> dict[str, bool]:
    """
    @p since(ctest 시작 표지의 수정 시각) 뒤에 쓰인 체인 부모 보고(`<Automation>/<시나리오>/per-backend-<pid>/parent.json`) 가운데 진 단계가 있는 것의 단계 → 통과했나(`list_stage_results`).
    통과한 체인은 다음 실행이 다시 돌지 않아 싣지 않는다. 다만 진 체인과 선언 목록이 같은 통과 실행은 통과 단계를 싣는다 — `<이름>` 과 `<이름>.onebackend` 는 같은 목록을
    한 몫씩 돌아, 빼면 다음 실행이 통과한 짝의 몫까지 돌 단계로 센다. 보고를 못 읽었거나 진 단계를 짚지 못한 체인(모든 단계가 참)은 싣지 않아, 그 체인이 지면 이번에 돈 단계를 모두 다시 돈다.
    두 보고에 나온 단계는 하나라도 거짓이면 거짓이다.
    """
    result_map: dict[str, bool] = {}
    failed_list_set: set[str] = set()                           # 진 단계가 있는 체인의 선언 목록(`-scenario=`)
    passed_chains: list[tuple[str, dict[str, bool]]] = []   # 통과로 끝난 실행의 (선언 목록, 단계 → 통과)
    for parent_path in automation_dir.glob(f"*/per-backend-*/{PARENT_REPORT_NAME}"):
        try:
            if parent_path.stat().st_mtime < since:
                continue
            list_run = read_parent_report(parent_path)
        except (OSError, ValueError, KeyError):   # 쓰는 중이거나 옛 앱의 보고 — 통과로 읽지 않는다
            continue
        run = (read_json_object(parent_path) or {}).get(ReportKey.run, {})
        stage_map = list_stage_results(list_run, run.get(ReportKey.recordMismatches, []))
        listed = str(run.get(ReportKey.scenario, ""))
        if run.get(ReportKey.exitCode) == 0:
            passed_chains.append((listed, stage_map))
            continue
        if all(stage_map.values()):
            continue
        failed_list_set.add(listed)
        for path, passed in stage_map.items():
            result_map[path] = passed and result_map.get(path, True)
    for listed, stage_map in passed_chains:
        if listed in failed_list_set:
            for path in (path for path, passed in stage_map.items() if passed):
                result_map.setdefault(path, True)
    return result_map


def _describe_pending_chains(pending_list: Sequence[str], item_list: Sequence[CtestItem], skips: Sequence[str]) -> str:
    """진 체인마다 `<항목> <돌 단계>/<전체> 단계` — 범위 줄에 붙여 진 단계만 고른 것을 보인다(뺀 첫 단계는 App 이 그래도 돈다)."""
    skip_set = set(skips)
    notes = [f"{item.name} {sum(scenario not in skip_set for scenario in listed.split(','))}/{len(listed.split(','))} 단계"
                 for item in item_list if item.name in pending_list and (listed := read_value(item.command, "scenario"))]
    return f"({', '.join(notes)})" if notes else ""


def read_gpu_plan(project_root: Path, preset: str, sha: str, base: str | None, pending_list: Sequence[str] = ()) -> GpuPlan:
    """
    `decide_scope` · `apply_changed_passed` 를 git · 빌드 폴더 · Scripts/verify/Verify.json 으로 부른다. @p base 가 None 이면 전체(`--full`)다. 읽지 못하면 RuntimeError.
    @p pending_list 은 앞 실행이 진 항목이다: 비어 있지 않으면 @p base 는 그 진 커밋이고, 이번 범위는 그 뒤 바뀐 것이 닿는 시나리오 항목 + 진 항목뿐이다
    (단위 · 임포트 항목은 진 것과 그 뒤 바뀐 자체 테스트를 띄우는 것만 다시 돈다). 진 체인은 그 진 커밋의 기록에 통과가 유효하다고 적힌 단계(`verify_record.read_passed_stages`)를 뺀다.
    진 항목 없이 도는 범위는 이 단계의 바뀐 입력(`verify_record.list_stage_input_changes` — 단계 건너뛰기와 같은 판정, 지운 파일 포함)이 자체 테스트뿐인지 본다(`decide_scope`).
    빌드 폴더는 메인 작업 폴더의 것이다(빌드는 그 폴더에서만 한다) — 워크트리의 `--dry-run` 도 같은 항목으로 찍는다.
    """
    build_dir = get_build_dir(preset, get_main_working_tree(project_root))
    passed_list, passed_scenarios = read_changed_passed(build_dir, sha)
    if base is None:
        return apply_changed_passed(None, passed_list, "--full - 전체", passed_scenarios)
    from network_sessions.process_session import read_items as read_net_items
    list_changed, reference_map, source_scenario_set = read_scope_inputs(project_root, sha, base)
    net_test_map = {item.test_name: item.scenarios for item in read_net_items()}
    item_list = _read_ctest_items(build_dir)
    input_list = None if pending_list else list_stage_input_changes(project_root, GPU_RELEASE_RECORD, base, sha)
    list_run, skips, reason = decide_scope(list_changed, lambda golden: find_golden_scenario(project_root, golden), reference_map, item_list, net_test_map, passed_scenarios,
                                               include_plain=not pending_list, input_list=input_list, source_scenario_set=source_scenario_set)
    if pending_list:
        list_run, skips, gone_list = merge_pending(list_run, skips, pending_list, item_list, net_test_map, set(passed_scenarios),
                                                       set(read_passed_stages(project_root, GPU_RELEASE_RECORD, base)))
        reason += (f" · 앞 실행의 진 항목 {len(pending_list) - len(gone_list)} 개 더함{_describe_pending_chains(pending_list, item_list, skips)}"
                   + (f"(없어진 {len(gone_list)} 개는 뺌)" if gone_list else ""))
    return apply_changed_passed(list_run, passed_list, f"{base[:10]} 뒤 {reason}", skips)
