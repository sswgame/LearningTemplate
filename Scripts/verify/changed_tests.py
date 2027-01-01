"""
새로 들어온 · 바뀐 테스트 · 시나리오를 먼저 도는 단계(`verify-history changed`, 묶음 검증의 `changed`).

`changed`. push 는 검증한 커밋만 하므로 `origin/main` 에 있는 것은 돈 적이 있고, 그 뒤에 더해지거나 바뀐 것은 돈 적이 없다 — 상태 파일 없이
`git diff --name-status <base>...HEAD` 로 가른다(이력 DB 는 기계마다 달라 쓰지 않는다). 묶음 검증이 build 와 cpu 사이에 부른다(`preflight.sh` 의 `changed` 단계).
  (a) 바뀐 테스트 파일 · 스냅숏과, 바뀐 소스를 (헤더 · 짝 .cpp 를 거쳐서라도) 포함하는 테스트 TU(`affected_tests`, merge-branch 와 같은 닿음 · 상한)를 그것을 싣는 단위 항목
      (`UnitTests` · `UnitTests.OnlineKits` — ctest 의 명령을 `ctest --show-only=json-v1` 에서 읽는다)에 `--test-source=` 로 좁혀 돈다.
      에디터 쪽(`/Editor/` 소스 · 그 소스가 닿는 에디터 테스트 · 편집기 시나리오 · `Content/editor/resource` 데이터)이나 리플렉션 선언(`REFLECT` 이 있는 헤더: 메타 `Icon=` · 분류 · 표시 이름)이 바뀌었으면 에디터 단위 테스트(`UnitTests.Editor`, 창 · GPU 없는 `App --test-editor`)를 돈다. 단위라 시나리오보다 먼저다.
  (b) 더해지거나 바뀐 `*.scenario.xml`(골든이 바뀌면 그 시나리오)을 그 시나리오가 든 ctest 항목으로 돈다. 새것 · 바뀐 것 · 옮긴 것 · 닿은 것 모두
      항목이 선언한 나누기(`-scenario-backend-split`)대로 돈다. 판정이 백엔드에 달린 것은 나누기에서도 모두 돌고, 나머지는 날마다 하나를 돌아가며 맡는다(gpu-release 와 같다).
      나머지 백엔드는 push 뒤의 주기 검증이 돈다(아래 `--every-scenario`, 상용 CI 의 presubmit / nightly 나누기). 새 시나리오를 네 백엔드 모두에서 돌던 때는 546 개 묶음에서 2,184 번이었다.
      `--full` 이면 모두 네 백엔드다(사용자 결정 2026-12-27 — 묶음 검증 전체가 20 분 안). 같은 항목의 시나리오는 `_changedScenarioBatch`
      (Scripts/verify/Verify.json) 개씩 한 프로세스(체인과 같은 `-scenario=a,b,c`)로 묶고, 표 · Crash 판정은 시나리오마다 낸다.
  돌 것이 있으면 먼저 프리셋을 증분 빌드한다 — HEAD 와 다른 옛 바이너리로 판정하지 않는다(지면 `CHANGED_FAILED`).
  둘 다 없는 기준 파일만 쓴다(`--record-missing-snapshots` · `-scenario-record-missing-golden`) — 쓴 케이스 · 시나리오는 `MissingBaseline` 으로 지고, 쓴 파일(추적 안 된
  `Test/Integration/Scenario/Fixtures/golden/` · `Snapshots/`)이 있으면 목록을 내고 멈춘다. 통합 담당이 보고 커밋한 뒤 `--from changed` 로 다시 돌려 기록 없이 통과해야 한다.
  통과는 실행이 끝나는 대로 항목마다 입력의 해시와 함께 남긴다(`item_inputs.PassedItems`). 입력이 같은 항목은 어느 커밋 · 끊긴 실행에서 통과했든 건너뛴다. 못 끝낸 몫도 그때마다
  다시 적으므로, 끊긴 실행을 잇는 실행은 진 실행을 이을 때처럼 못 끝낸 몫과 그 뒤 바뀐 것만 본다. `--full` 은 두 기록을 보지 않고 모두 돈다.
  단위 실행 · 체인 묶음 · ctest 항목은 CMake 의 선언(PROCESSORS · RUN_SERIAL · RESOURCE_LOCK · DEPENDS)을 읽어 `_ctestJobs` 슬롯 안에서 함께 겹쳐 돈다(`run_in_slots`, 단위가 먼저 뜬다).
  큰 묶음은 gpu-release 와 나눈다: 같은 실행의 gpu-release 가 돌 시나리오(`--gpu-release-scenarios`, `preflight_stages.ChangedStage` 가 적는다) 가운데 고른 것이 묶음 하나
  (`_changedScenarioBatch`)를 넘으면 그것은 gpu-release 가 돌고, 여기서는 단위 · 골든을 처음 쓰는 시나리오 · 결정성과 gpu-release 의 범위 밖인 것만 돈다(`_select_deferred`).
  새 시나리오의 결정성 실행(`DeterminismRun`, 백엔드 하나라 슬롯 하나)은 그것이 모두 끝난 뒤 같은 슬롯 안에서 겹쳐 돌고, 같은 시나리오를 도는 실행끼리는 겹치지 않는다.
  하나씩 돌면 새 시나리오 수만큼 기동이 줄을 서 약 16 분이었다(2026-12-27). 갈래마다(고르기 · 단위와 시나리오 · 결정성) 걸린 시간은 끝에 한 줄로 찍는다.
  실행 줄마다 `[HH:MM:SS] [Changed n/전체 · 남은 …]` 머리가 붙고, 실행이 끝나는 대로 진 줄을 실패 요약(`verify_record.append_failures`)에 덧붙인다.
  끝의 표는 진 줄만(항목 · 새것/바뀐 것 · 실패 종류 · 까닭 · 그 파일을 더한 갈래), 통과 · 돌지 않은 것은 수 한 줄이다. 끝 줄은 `CHANGED_OK=<sha>` 또는 `CHANGED_FAILED` 다. 새 시나리오가 모든 백엔드에서
  같은 단언으로 지면 `전제`, 한 백엔드만 지면 `백엔드 <이름>` 으로 묶는다.
  묶음 · 결정성 실행의 보고는 실행이 끝나는 대로 이력(`verify_record`)에 이 커밋으로 쌓는다. 묶음은 `verify`, 같은 시나리오를 일부러 되풀이하는 결정성 실행은 `rerun` 이다(흔들림 판정은 `verify` 만 본다).

`changed --every-scenario`. 주기 검증(`preflight_stages.PeriodicStage`)이 떼어 띄운다. 바뀐 것이 아니라 추적하는 시나리오 전부를 새것처럼 돈다: 모든 백엔드, 사진을 찍는 것은 결정성까지.
  단위 테스트는 돌지 않는다. 묶음 끝의 기록(못 끝낸 몫 · `passed.json` · 실패 요약)은 건드리지 않고(`ChangedRecords`), 결과 폴더는 `Periodic`, 통과 항목의 이름은 `every-backend:` 다.
  통과 항목 기록만으로 끊긴 실행을 잇는다. 진 줄은 나오는 대로 `FAILED_ROW_HEAD` 머리로 찍는다(다음 묶음 검증이 시작에서 읽는다).
  차례는 `--base`(마지막 주기 통과) 뒤 들어온 · 바뀐 시나리오가 든 묶음이 먼저다(`order_periodic_batches`).
"""

from __future__ import annotations

import contextlib
import datetime
import itertools
import json
import re
import shutil
import subprocess
import threading
import time
from concurrent.futures import FIRST_COMPLETED, Future, ThreadPoolExecutor, wait
from dataclasses import dataclass, field, replace
from pathlib import Path
from typing import AbstractSet, Callable, Iterable, Mapping, Sequence, TypeVar

from common.project_constants import DIR_AUTOMATION
from common.config_file import require_table
from common.content_layout import GOLDEN_ROOT, SCENARIO_SUFFIX, find_golden_scenario, find_unrecorded_goldens, is_golden_path
from common.app_run import (CRASH_RESULT, DUMP_PATH, PASSED_RESULTS, StageRun, flag, is_split_chain, make_stage_report_path, make_stage_run_command, read_dash, read_json_object,
                            read_last_result_line, read_result_value, read_stage_report, read_value, replace_value, to_stage_report, without)
from common.run_process import ExitCode, ProcessResult, run_process
from common.key_tables import ReportKey, ReportType, read_script_time_limit, read_test_report
from common.git import list_tracked_files, read_head_commit, run_git, run_git_or_raise
from common.project_paths import CODE_ROOTS, EDITOR_FOLDER, TEST_FOLDER, UNIT_TEST_ROOT, find_module_path, get_build_dir, to_source_form
from common.command_output import Problem, format_duration, format_remaining, format_table_row, output
from common.script_command import CommandError, require_preset_build
from common.verify_config import count_memory_jobs, read_verify_number
from verify.verify_record import DEFAULT_DATABASE, BackendRun, QuarantineEntry, ingest, open_database, read_parent_report, read_quarantine, read_reports
from verify.affected_tests import read_reach, select_reached
from verify.affected_tests import DEPENDENT_TEST_LIMIT, DependentSelection, UnitReach, find_dependent_tests, find_include_index_cache, select_nearest
from common.include_graph import make_include_index
from assets.asset_guid import CONTENT_FOLDER, LAYOUT, find_asset_id, make_source_disk_path
from verify.verify_record import (FAILURES_TABLE, VerifyFailure, append_failures, find_resume_point, format_progress_line, make_one_line,
                                  write_failed_tests)
from common.cpp_text import is_reflection_input
from common.file_store import replace_text_atomically
from verify.item_inputs import InputSnapshot, ItemInput, PassedItems
from network_sessions.process_session import read_items as read_net_items
from verify.ctest_items import EDITOR_UNIT_LABEL, UNIT_LABEL, CtestItem, list_evaluated_items, read_ctest_items, read_pair_scenarios

CHANGED_OUTPUT = Path("Bin") / DIR_AUTOMATION / "Changed"   # 빌드 폴더 아래 이 단계의 로그 · 보고 — 돌 때마다 비운다
# {"sha", "tests": 통째로 통과한 ctest 이름, "scenarios": 묶음에서 항목이 정한 백엔드로 통과한 시나리오}. 같은 sha 의 gpu-release 가 그 항목을 빼고,
# 그 시나리오는 체인 안에서 단계로 뺀다(stage_scope.read_changed_passed). 진 실행도 통과한 몫을 쓰고, 이어 도는 실행은 앞 실행 몫을 이어 받는다(`accumulate_passed`).
PASSED_TESTS_FILE = CHANGED_OUTPUT / "passed.json"
CHANGED_RECORD = "changed"   # 진 · 끊긴 몫을 `build/Verify/failed_tests.json` 에 적는 칸(`verify_record.find_resume_point` — 다른 단계와 같은 이어 돌기 기록)
CHANGED_STAGE = "changed"   # 실패 요약의 단계 이름 — 묶음 검증의 `ChangedStage` 가 이 상수를 제 이름으로 쓴다(그 단계의 줄로 묶인다)
PERIODIC_OUTPUT = Path("Bin") / DIR_AUTOMATION / "Periodic"   # `--every-scenario` 의 로그 · 보고 — 묶음 끝의 `Changed` 와 따로 둔다(같은 sha 의 gpu-release 가 `passed.json` 을 읽는다)
PERIODIC_RECORD = "periodic"   # 주기 검증의 통과 기록 이름(`PeriodicStage.record`) — `--base` 로 받는 범위 기준이 이 기록의 커밋이다
FAILED_ROW_HEAD = "[Changed] 졌다: "   # `--every-scenario` 가 진 줄을 찍는 머리 — 묶음 검증이 시작에서 이 줄을 읽어 찍는다
# Windows 명령줄 한도(32767 자)에서 다른 인자 몫을 뺀 값. 넘는 `--test-source` 는 좁히지 않고 그 항목을 통째로 돈다.
TEST_SOURCE_LIMIT = 30000
# `App --test` 이미지에 없는 케이스의 자리. 에디터 케이스는 `UnitTests.Editor` 가, 서버 실행 파일의 케이스는 cpu 단계의 `Server --test` 가 돈다. 여기를 거르개에 담으면 빈 실행이 진다.
OUTSIDE_APP_TEST_FOLDERS = (f"/{EDITOR_FOLDER}/", "Test/Unit/Host/Server/")
MERGE_SUBJECT = re.compile(r"^Merge (?:remote-tracking )?branch '(?:origin/)?([^']+)'")
SOURCE_PATH = re.compile(r"(?:^|/)((?:Source|Test)/.+)$")   # 케이스 파일(`__FILE__`)의 저장소 기준 경로 — 단위 테스트는 `Test/` 아래다
# 단계가 여럿인 체인에서 꺼낸 시나리오 하나만 체인 시한(단계 초 × 단계 수 × 물결)을 나눠 쓸 수 없어
# 단계 몫에는 기동 · 종료가 없다. App 의 단일 시나리오 프로세스 시한(`key_tables.get_chain_kill_seconds( 1 )`) 위에 기동 · 셰이더 여유를 둔 값을 쓴다(그보다 긴지는 생성기 time_limits 가 본다).
# 새 시나리오의 결정성 검사를 도는 백엔드 — 앞 단계에 달린 값은 게임 쪽에서 생겨 하나면 드러난다.
DETERMINISM_BACKEND = "dx12"
SINGLE_SCENARIO_TIMEOUT_SECONDS = int(read_script_time_limit("_singleScenarioCtestSeconds"))
# 단위 실행의 기준 파일 없음(`SnapshotMissing`)은 시나리오와 같은 이름으로 적는다 — 표의 한 칸이 "기록했으니 보고 커밋할 것" 을 뜻한다.
UNIT_TYPE_ALIAS = {"SnapshotMissing": "MissingBaseline"}
# 단위 케이스 선언의 인자(본문 `{` 앞까지): `SW_TEST_CASE` · `_STEPPED` · `_F` · `_EACH`. 인자에 `{` 가 들면 꺼짐을 못 보고 그 TU 를 고른다(도는 쪽으로 틀린다).
TEST_CASE_HEAD = re.compile(r"\bSW_TEST_CASE\w*\s*\(([^{;]*)")
ROW_BACKEND = re.compile(r"^\[(?:백엔드 )?([^\]]+)\]")   # 시나리오 줄 까닭의 머리 — `[백엔드 vk]` · `[전제]` · `[dx11,vk]`
_Job = TypeVar("_Job")


@dataclass(frozen=True)
class ChangedFile:
    status: str   # git 의 A(새것) · M(바뀐 것)
    path: str     # 저장소 기준, `/` 구분


@dataclass
class ChangedRun:
    item: str                       # 표의 항목 이름
    files: list[ChangedFile]        # 이 실행을 고른 바뀐 파일
    command: list[str]
    working_directory: str
    output: Path                    # 단위: 보고 JSON, ctest 항목: 그 시나리오 폴더
    timeout_seconds: int
    result: ProcessResult | None = field(default=None)
    whole_test: str = ""            # 이 실행이 ctest 항목 하나를 통째로 돌면 그 이름(좁힌 단위 실행은 빈 글) — gpu-release 가 같은 sha 에서 뺀다
    ctest_item: CtestItem | None = field(default=None)   # 이 실행이 나온 항목 — 슬롯 · 잠금을 읽는다(`run_in_slots`)


@dataclass
class ScenarioBatch:
    """
    한 체인 항목에서 꺼낸 시나리오 여럿을 한 프로세스(`-scenario=a,b,c -scenario-keep-going`)로 도는 실행. 기동 · 셰이더 적재를 시나리오마다 치르지 않는다.
    보고는 폴더의 `report.json`(부모)과 단계 보고 `report.<백엔드>[.<단계>].json`(`AutomationScenarioChain::makeStageReportPath`)이고, 표 줄은 시나리오마다 낸다.
    자식이 중간에 죽으면 그 자식이 맡은 남은 단계를 그 백엔드에서 다시 돈다(`list_retry`). 뒤 시나리오가 앞 시나리오의 크래시에 묻히지 않게 한다.
    """
    item: CtestItem
    list_stage: list[tuple[str, list[ChangedFile]]]   # (시나리오, 그 시나리오를 고른 바뀐 파일), 체인 순서
    command: list[str]
    folder: Path
    timeout_seconds: int
    result: ProcessResult | None = field(default=None)
    list_retry: list["ScenarioBatch"] = field(default_factory=list)


@dataclass(frozen=True)
class DeterminismRun:
    """새 시나리오 하나의 결정성 실행 — 백엔드 하나(`DETERMINISM_BACKEND`)에서 기동 하나로 혼자 · 두 번 이어 · 앞 단계 하나를 돈다."""
    scenario: str
    # 체인 항목에서 슬롯을 하나로(백엔드 하나) 줄이고 잠금에 이 실행이 도는 시나리오를 더한 것. 판정은 제 단계 보고가 적은 산출물 폴더만 읽어
    # (`find_determinism_problems`) 겹쳐도 폴더가 섞이지 않는다. shortcut: 같은 시나리오를 두 프로세스가 함께 도는 실행은 실제 앱으로 확인한 적이 없어
    # 잠금(`run_in_slots` 가 RESOURCE_LOCK 처럼 가른다)을 남긴다, 결정성 단계가 changed 시간의 큰 몫이 되면 실행으로 확인하고 푼다.
    item: CtestItem
    name: str                    # 시나리오의 `name` 속성(산출물 폴더 이름)
    list_path: tuple[str, ...]   # 판정에 넘길 단계 경로(`select_determinism_stages`)
    target_index: int
    note: str                    # 실행 줄에 적을 말(나눠 주는 체인에서 앞 단계를 못 정한 까닭)
    folder: Path                 # 이 실행만 쓰는 보고 · 로그 폴더


@dataclass(frozen=True)
class ChangedRow:
    item: str
    change: str     # 새것 · 바뀐 것
    category: str       # 실패 종류(통과는 빈 글)
    reason: str
    branch: str


def narrow_to_dirty(list_changed: Sequence[ChangedFile], resume: tuple[str, tuple[str, ...]] | None, list_since: Sequence[str] | None) -> tuple[list[ChangedFile], str]:
    """
    기준 뒤 바뀐 파일(@p list_changed) 가운데 앞 실행 뒤 바뀐 것(@p list_since)과 앞 실행이 못 끝낸 몫(@p resume 의 (앞 실행 커밋, 파일 경로))만 남긴다.
    @p resume 이나 @p list_since 가 None 이면 전부다. 반환의 글은 좁혔을 때만 있다(빈 글이면 좁히지 않았다).
    """
    if resume is None or list_since is None:
        return list(list_changed), ""
    sha, list_pending = resume
    set_dirty = {*list_since, *list_pending}
    list_narrow = [changed for changed in list_changed if changed.path in set_dirty]
    return list_narrow, (f"앞 실행 {sha[:10]} 뒤 바뀐 파일 {len(list_since)} 개와 앞 실행이 못 끝낸 몫 {len(list_pending)} 개만 본다"
                         f"(기준 뒤 전체 {len(list_changed)} 개 가운데 {len(list_narrow)} 개, 전부 보려면 --full)")


def collect_pending_paths(list_run: Sequence[ChangedRun], list_batch: Sequence[ScenarioBatch], map_run_row: Mapping[int, Sequence[ChangedRow]]) -> list[str]:
    """아직 돌지 않았거나(@p map_run_row 에 없다) 진 줄이 있는 실행을 고른 바뀐 파일 경로 — 다음 실행이 그 실행을 다시 고르게 한다. 돈 묶음은 진 시나리오의 것만이다."""
    set_path: set[str] = set()
    for run in list_run:
        if id(run) not in map_run_row or any(row.category for row in map_run_row[id(run)]):
            set_path.update(changed.path for changed in run.files)
    for batch in list_batch:
        set_failed = {row.item for row in map_run_row.get(id(batch), ()) if row.category}
        set_path.update(changed.path for scenario, list_file in batch.list_stage if id(batch) not in map_run_row or scenario in set_failed for changed in list_file)
    return sorted(set_path)


def parse_name_status(text: str) -> list[ChangedFile]:
    """
    `git diff --name-status -M` — 지운 것은 돌 것이 없어 뺀다. 형식만 바뀐 것(T)은 바뀐 것이다.
    옮긴 것(`R<닮음>\t옛\t새`)과 복사한 것(`C…`)은 새 경로의 바뀐 것이다. 새것으로 보면 옮기기만 한 시나리오가 모두 새 시나리오의 결정성 실행에 든다
    (모델 임포트 이전 때 옮긴 시나리오 600 개가 들어, 옮기기 전부터 있던 누수 10 건으로 졌다). 옮긴 자리에서 경로가 깨졌는지는 바뀐 것으로 한 번 도는 실행이 본다.
    """
    list_file: list[ChangedFile] = []
    for line in text.splitlines():
        fields = line.split("\t")
        status = fields[0]
        path = fields[-1] if len(fields) >= 2 else ""
        if (status in ("A", "M", "T") or status[:1] in ("R", "C")) and path:
            list_file.append(ChangedFile("A" if status == "A" else "M", path.strip().replace("\\", "/")))
    return list_file


def _describe_change(list_file: Sequence[ChangedFile]) -> str:
    return "새것" if any(changed.status == "A" for changed in list_file) else "바뀐 것"


def _is_disabled_only(path: str, read_text: Callable[[str], str]) -> bool:
    """케이스가 모두 `._pDisabledReason` 을 단 테스트 TU(벤치). `--test-run-disabled` 없이는 아무것도 돌지 않아, 고르면 실행이 NO_TESTS 로 진다."""
    list_head = TEST_CASE_HEAD.findall(read_text(path))
    return bool(list_head) and all("_pDisabledReason" in head for head in list_head)


def select_unit_tests(list_changed: Sequence[ChangedFile], map_reach: Mapping[str, UnitReach], read_text: Callable[[str], str],
                      limit: int = DEPENDENT_TEST_LIMIT) -> tuple[dict[str, list[ChangedFile]], DependentSelection]:
    """
    단위 실행의 `--test-source` 항목(모듈 폴더 꼴 `Source/…`, TestRunner 가 케이스 파일 경로에서 찾는 글) → 그 항목을 고른 바뀐 파일.
    바뀐 테스트 TU 와 바뀐 스냅숏의 폴더(TestRunner 가 케이스 파일 옆 `Snapshots/` 에 둔다)는 그대로 돈다. 바뀐 소스에 닿는 테스트 TU(@p map_reach,
    `affected_tests.find_dependent_tests`)는 가까운 차례로 @p limit 개까지 돈다. `App --test` 에 등록되지 않는 케이스(`OUTSIDE_APP_TEST_FOLDERS`)는 뺀다.
    케이스가 모두 꺼진 TU(`_is_disabled_only`, 저장소 기준 경로를 @p read_text 로 읽는다)는 고르지 않는다.
    """
    map_changed_file = {changed.path: changed for changed in list_changed}
    map_source: dict[str, list[ChangedFile]] = {}
    for changed in list_changed:
        if not changed.path.startswith(UNIT_TEST_ROOT) or any(folder in changed.path for folder in OUTSIDE_APP_TEST_FOLDERS):
            continue
        if "/Snapshots/" in changed.path:
            map_source.setdefault(to_source_form(changed.path).split("/Snapshots/")[0] + "/", []).append(changed)
        elif changed.path.endswith(".cpp") and not _is_disabled_only(changed.path, read_text):
            map_source.setdefault(to_source_form(changed.path), []).append(changed)
    map_unit_reach = {to_source_form(unit): reach for unit, reach in map_reach.items()
                      if not any(folder in unit for folder in OUTSIDE_APP_TEST_FOLDERS) and not _is_disabled_only(unit, read_text)}
    selection = select_nearest(list(map_source), {unit: reach.rank for unit, reach in map_unit_reach.items()}, limit)
    for unit in selection.dependent[:selection.limit]:
        map_source[unit] = [map_changed_file[map_unit_reach[unit].origin]]
    return map_source, selection


def select_scenarios(list_changed: Sequence[ChangedFile], find_scenario: Callable[[str], str]) -> dict[str, list[ChangedFile]]:
    """
    시나리오(에셋 id) → 그 시나리오를 고른 바뀐 파일(시나리오 파일 · 그 골든 — 골든은 콘텐츠 뿌리 밖 `GOLDEN_ROOT` 아래다).
    @p find_scenario 는 골든 저장소 경로 → 시나리오 저장소 경로다(`content_layout.find_golden_scenario`, 메타가 선언하지 않으면 GoldenMetaError).
    """
    map_scenario: dict[str, list[ChangedFile]] = {}
    for changed in list_changed:
        if changed.path.endswith(SCENARIO_SUFFIX) and LAYOUT.is_asset_path(changed.path):
            scenario: str | None = changed.path
        elif is_golden_path(changed.path):
            scenario = find_scenario(changed.path)
        else:
            scenario = None
        if scenario is not None:
            map_scenario.setdefault(find_asset_id(scenario) or scenario, []).append(changed)
    return map_scenario


def _has_reflected_type(path: str, read_text: Callable[[str], str]) -> bool:
    """리플렉션 형식을 선언하는 헤더 · .cpp(`<이름>.cpp.gen.inl` 로 등록한다) — 에디터 단위 테스트가 그 메타(아이콘 · 색 · 분류)를 데이터 표와 대조한다."""
    return path.startswith(CODE_ROOTS) and is_reflection_input(path, read_text(path))


def select_editor_files(list_changed: Sequence[ChangedFile], read_text: Callable[[str], str]) -> list[ChangedFile]:
    """에디터 단위 테스트(`UnitTests.Editor`)를 돌게 하는 바뀐 파일 — 에디터 모듈 · 편집기 확장의 소스, 편집기 시나리오, 에디터 데이터, 리플렉션 헤더(어느 층이든)."""
    return [changed for changed in list_changed
            if (find_module_path(changed.path) is not None and f"/{EDITOR_FOLDER}/" in changed.path)
            or _has_reflected_type(changed.path, read_text)
            or (changed.path.endswith(SCENARIO_SUFFIX) and "/editor/" in changed.path and LAYOUT.is_asset_path(changed.path))
            or changed.path.startswith("Content/editor/resource/")]


@dataclass(frozen=True)
class UnitScope:
    """바뀐 파일이 닿는 단위 테스트 — changed 가 쓴다."""

    map_folder: dict[str, list[ChangedFile]]   # `--test-source` 항목 → 그 항목을 고른 바뀐 파일(`select_unit_tests`)
    selection: DependentSelection
    list_editor_file: list[ChangedFile]        # 에디터 단위 테스트를 돌게 하는 바뀐 파일(`select_editor_files` + 에디터 테스트 TU 에 닿은 것)


def select_unit_scope(project_root: Path, list_changed: Sequence[ChangedFile]) -> UnitScope:
    """@p list_changed 가 (헤더 · 짝 .cpp 를 거쳐서라도) 닿는 단위 테스트 TU 와 에디터 단위 테스트를 돌게 하는 파일을 고른다."""
    def read_text(path: str) -> str:
        return (project_root / path).read_text(encoding="utf-8", errors="replace")

    map_test_reach = find_dependent_tests([changed.path for changed in list_changed], make_include_index(project_root, find_include_index_cache(project_root)), project_root)
    map_folder, selection = select_unit_tests(list_changed, map_test_reach, read_text)
    map_changed_file = {changed.path: changed for changed in list_changed}
    list_editor_file = select_editor_files(list_changed, read_text)
    # 바뀐 소스가 에디터 테스트 TU 에 닿아도 에디터 단위 테스트를 돈다(그 케이스는 `App --test` 에 없다)
    list_editor_file += [changed for changed in dict.fromkeys(map_changed_file[reach.origin] for unit, reach in map_test_reach.items() if f"/{EDITOR_FOLDER}/" in unit)
                         if changed not in list_editor_file]
    return UnitScope(map_folder, selection, list_editor_file)


def _find_chain_item(list_item: Iterable[CtestItem], scenario: str) -> CtestItem | None:
    """@p scenario 를 `-scenario=` 로 띄우는 항목."""
    return next((item for item in list_item if scenario in (read_value(item.command, "scenario") or "").split(",")), None)


def _make_unit_run(item: CtestItem, name: str, list_changed: list[ChangedFile], command: Sequence[str], dash: str, output: Path, timeout_seconds: int,
                   whole_test: str = "") -> ChangedRun:
    """단위 항목 @p item 의 명령(@p command)에 이 실행의 보고 · 로그 자리를 주고, 없는 스냅숏은 쓰게 한다(`MissingBaseline`)."""
    report = output / f"{name}.json"
    command = replace_value(command, "test-report", report, dash)
    command = replace_value(command, "log-file", output / f"{name}.log")
    command.append(flag("record-missing-snapshots", dash))
    return ChangedRun(name, list_changed, command, item.working_directory, report, timeout_seconds, whole_test=whole_test, ctest_item=item)


def make_unit_runs(list_item: Sequence[CtestItem], map_folder: dict[str, list[ChangedFile]], output: Path) -> list[ChangedRun]:
    """
    `--test-source` 항목(테스트 파일 · 스냅숏 폴더, `select_unit_tests`)을 그것을 싣는 단위 항목(라벨 `unit`)에 나눈다 — `--test-source` 가 있는 항목(게임 · 온라인 키트)은 제 폴더 아래 것만, 나머지는 `--test-source` 가 없는 항목
    (엔진 · 활성 게임)이 돈다. 거르개 항목(`UnitTests.OtherWorkingFolder`)은 뺀다. 몫으로 나눈 항목(`UnitTests.<i>`)은 첫 몫 하나에서 몫 인자를 빼고 돈다.
    """
    list_unit: list[CtestItem] = []
    for item in list_item:
        if UNIT_LABEL not in item.labels or read_value(item.command, "test-filter") is not None:
            continue
        shard = read_value(item.command, "test-shard")
        if shard is not None and not shard.startswith("0/"):
            continue
        list_unit.append(item)
    list_sourced = [(item, [folder for folder in (read_value(item.command, "test-source") or "").split(",") if folder]) for item in list_unit]
    list_general = [item for item, list_owned in list_sourced if not list_owned]
    map_item_folder: dict[str, list[str]] = {}
    for folder in map_folder:
        list_owner = [item for item, list_owned in list_sourced if list_owned and any(folder.startswith(owned) for owned in list_owned)]
        for item in list_owner or list_general:
            map_item_folder.setdefault(item.name, []).append(folder)
    list_run: list[ChangedRun] = []
    for item in list_unit:
        list_folder = map_item_folder.get(item.name)
        if not list_folder:
            continue
        name = "UnitTests" if read_value(item.command, "test-shard") is not None else item.name
        dash = read_dash(item.command, "test")
        source = ",".join(list_folder)
        timeout = item.timeout_seconds
        if len(source) > TEST_SOURCE_LIMIT:
            command = without(item.command, "test-shard")
            timeout *= int((read_value(item.command, "test-shard") or "0/1").split("/")[1])   # 몫 전부를 한 프로세스가 돈다
        else:
            command = without(replace_value(item.command, "test-source", source, dash), "test-shard")
        list_changed = [changed for folder in list_folder for changed in map_folder[folder]]
        list_run.append(_make_unit_run(item, name, list_changed, command, dash, output, timeout))
    return list_run


def _is_new_scenario(scenario: str, list_changed: Sequence[ChangedFile]) -> bool:
    """시나리오 파일 자체가 새것인가. 골든만 새것이거나 옮긴 시나리오는 돈 적이 있어 바뀐 것이다."""
    return any(changed.status == "A" and changed.path == make_source_disk_path(scenario) for changed in list_changed)


def _make_batch_command(item: CtestItem, list_scenario: Sequence[str], folder: Path, backends: str | None = None, keep_split: bool = False) -> list[str]:
    """
    체인 항목의 명령을 시나리오 묶음 하나로. @p keep_split 이면 항목의 나누기대로 돌고, 아니면 나누기를 빼 모든 백엔드(@p backends 를 주면 그 백엔드만)가 묶음 전부를 돈다.
    앞 시나리오가 져도 뒤 것이 돈다(이어 가기).
    단계마다 세션이 빈 씬 · 전역 변수 되돌리기 · `<Launch>` · 새 게임 인스턴스로 시작한다(`AutomationSessionSubsystem::startStage`, ctest 체인과 같은 길).
    """
    command = make_stage_run_command(item.command, list_scenario, backends, report=folder / "report.json", log_file=folder / "parent.log", keep_split=keep_split)
    return [*command, flag("scenario-record-missing-golden")]


def _make_scenario_batches(item: CtestItem, list_scenario: Sequence[tuple[str, list[ChangedFile]]], folder: Path, batch_size: int, every_backend: bool = False) -> list[ScenarioBatch]:
    """
    한 항목의 고른 시나리오를 체인 순서대로 @p batch_size 개씩 묶는다. 시한은 단일 시나리오 시한에 체인의 단계 몫(항목 시한 / 단계 수)을 하나 더할 때마다 더한다.
    시나리오 하나짜리 항목(부하 등)은 제 시한 그대로다. 나누는 항목은 새 시나리오도 항목의 나누기대로 돈다. 판정이 백엔드에 달린 시나리오는 App 이 나누기에서도
    모든 백엔드에 주고(`AutomationPerBackend::assignScenarios`), 나머지 백엔드는 주기 검증이 돈다. @p every_backend 면 나누지 않는다.
    """
    list_chain = (read_value(item.command, "scenario") or "").split(",")
    ordered = sorted(list_scenario, key=lambda entry: list_chain.index(entry[0]))
    stage_seconds = item.timeout_seconds // max(1, len(list_chain))
    keep_split = is_split_chain(item.command) and not every_backend
    list_batch: list[ScenarioBatch] = []
    for number, start in enumerate(range(0, len(ordered), batch_size), 1):
        chunk = ordered[start:start + batch_size]
        batch_folder = folder / f"{item.name}.{number}"
        timeout = item.timeout_seconds if len(list_chain) == 1 else SINGLE_SCENARIO_TIMEOUT_SECONDS + stage_seconds * (len(chunk) - 1)
        list_batch.append(ScenarioBatch(item, chunk, _make_batch_command(item, [scenario for scenario, _ in chunk], batch_folder, keep_split=keep_split), batch_folder, timeout))
    return list_batch


def _read_batch_parent(batch: ScenarioBatch) -> list[BackendRun]:
    """
    묶음의 부모 보고(`read_parent_report`, 보고 없이 끝난 단계는 지은 `Crash`). 부모가 시한에 끊겨도 자식을 띄울 때 쓴 보고가 남는다(끝나지 않은 자식은 `is_unfinished`).
    파일이 없으면 빈 목록이다(자식을 띄우기 전에 끝났다).
    백엔드를 고르지 않은 체인(`-scenario-backends` 없이 한 백엔드로 도는 창 닫기 같은 시나리오)은 부모 없이 단계 보고 하나를 남긴다 — 다시 돌 자식이 없어 빈 목록이다.
    """
    parent_path = batch.folder / "report.json"
    if not parent_path.is_file():
        return []
    document = read_json_object(parent_path)
    if document is not None and to_stage_report(document, parent_path) is not None:
        return []
    return read_parent_report(parent_path)


def _find_first_missing_stage(list_report_path: Sequence[Path]) -> int:
    """단계 보고(@p list_report_path, 자식이 맡은 차례)가 처음 빠진 단계 번호(0 부터). 모두 있으면 단계 수."""
    return next((index for index, path in enumerate(list_report_path) if read_stage_report(path) is None), len(list_report_path))


def make_retry_batches(batch: ScenarioBatch) -> list[ScenarioBatch]:
    """
    자식이 묶음 중간에 끝났으면(크래시 · 시한) 그 백엔드에서 처음 빠진 단계 다음부터 끝까지를 다시 도는 묶음. 처음 빠진 단계는 그 자리의 판정(크래시)이라 다시 돌지 않는다.
    초기화에서 끝난 백엔드(`BackendRun.is_startup_failed`)는 다시 돌지 않는다 — 시나리오마다 같은 기동 실패를 되풀이할 뿐이고, 단계마다의 줄은 `_find_stage_report` 가 낸다.
    맡은 단계는 부모 보고가 정한다(나누면 백엔드마다 다르다). 부모 보고가 없으면(자식을 띄우기 전에 끝났다 · 백엔드를 고르지 않은 체인) 처음 빠진 단계 다음부터 같은 명령으로 다시 돈다.
    묶음이 줄어들기만 하므로 끝난다.
    """
    count = len(batch.list_stage)
    list_parent = _read_batch_parent(batch)
    plan: list[tuple[str | None, list[tuple[str, list[ChangedFile]]]]] = []
    if list_parent:
        map_stage = dict(batch.list_stage)
        for run in list_parent:
            if run.is_skipped() or run.is_startup_failed():
                continue
            start = _find_first_missing_stage([stage.report_path for stage in run.stages]) + 1
            plan.append((run.backend, [(stage.path, map_stage[stage.path]) for stage in run.stages[start:]]))
    else:
        start = _find_first_missing_stage([make_stage_report_path(batch.folder / "report.json", index, count) for index in range(count)]) + 1
        plan.append((None, batch.list_stage[start:]))
    list_retry: list[ScenarioBatch] = []
    for backend, chunk in plan:
        if not chunk:
            continue
        folder = batch.folder / f"retry.{backend or 'all'}"
        timeout = SINGLE_SCENARIO_TIMEOUT_SECONDS + (batch.timeout_seconds - SINGLE_SCENARIO_TIMEOUT_SECONDS) * (len(chunk) - 1) // max(1, count - 1)
        list_retry.append(ScenarioBatch(batch.item, chunk, _make_batch_command(batch.item, [scenario for scenario, _ in chunk], folder, backend,
                                                                                 keep_split=backend is None and is_split_chain(batch.command)), folder, timeout))
    return list_retry


def _read_manual_scenarios(project_root: Path) -> dict[str, str]:
    """ctest 가 띄울 수 없는 시나리오 → 까닭과 명령(`Config/Verify/ManualScenarios.json`)."""
    table = require_table(project_root / "Config" / "Verify" / "ManualScenarios.json")
    return {entry["path"]: f"손으로 돈다: {entry['reason']} — `{entry['command']}`" for entry in table["_scenarios"]}


def make_scenario_runs(list_item: Sequence[CtestItem], map_scenario: dict[str, list[ChangedFile]], build_dir: Path,
                       output: Path, find_branch: Callable[[str], str],
                       map_quarantine: dict[str, QuarantineEntry] | None = None, map_net: dict[str, str] | None = None,
                       map_manual: dict[str, str] | None = None, batch_size: int = 1, every_backend: bool = False) -> tuple[list[ChangedRun], list[ScenarioBatch], list[ChangedRow]]:
    """
    체인 항목의 시나리오는 항목마다 @p batch_size 개씩 한 프로세스로 묶는다(`_make_scenario_batches`, @p every_backend 면 바뀐 시나리오도 모든 백엔드). 두 번 기동 쌍 · 여러 프로세스 시나리오(@p map_net — 시나리오 → ctest 이름) ·
    출력으로 판정하는 항목(`CtestItem.evaluated_by_output`, 음성 시나리오)은 ctest 항목 그대로(기록 없이) 돈다. 한 항목이 여러 시나리오를 띄워도 한 번만 돈다.
    ctest 실행은 고정 단계를 뺀다(`-FA`) — 겹쳐 도는 ctest 마다 임포트가 뜨면 같은 산출물을 함께 쓴다. 묶음처럼 임포트는 앞 build 단계가 했다.
    항목이 띄울 수 없는 시나리오(@p map_manual — 시나리오 → 까닭과 명령)는 표에 그렇다고 적고, 어느 쪽도 아니면 실패다(아무도 돌리지 않는 시나리오다).
    """
    list_run: list[ChangedRun] = []
    map_item_run: dict[str, ChangedRun] = {}
    list_row: list[ChangedRow] = []
    map_item_scenario: dict[str, tuple[CtestItem, list[tuple[str, list[ChangedFile]]]]] = {}
    for scenario, list_changed in sorted(map_scenario.items()):
        folder = output / "scenario" / scenario.replace("/", ".")
        item = _find_chain_item(list_item, scenario)
        quarantine = (map_quarantine or {}).get(item.name) if item is not None else None
        if quarantine is not None:
            # 격리한 ctest 의 시나리오는 묶음 검증이 빼고 돈다(gpu 단계의 `-E` 와 같은 표) — 표에 사유 · 만료를 남기고 돌리지 않는다.
            list_row.append(ChangedRow(scenario, _describe_change(list_changed), "", f"격리 `{item.name}` — {quarantine.reason} (만료 {quarantine.expires.isoformat()})",
                                       find_branch(list_changed[0].path)))
            continue
        if item is not None and not item.evaluated_by_output:
            map_item_scenario.setdefault(item.name, (item, []))[1].append((scenario, list_changed))
            continue
        # 묶음은 보고의 통과로 판정해 일부러 지는 시나리오를 실패로 적는다. 판정 규칙(PASS_REGULAR_EXPRESSION · WILL_FAIL)은 ctest 에만 있다
        item = (item or next((other for other in list_item if scenario in read_pair_scenarios(other)), None)
                or next((other for other in list_item if other.name == (map_net or {}).get(scenario)), None))
        if item is not None:
            run = map_item_run.get(item.name)
            if run is None:
                run = map_item_run[item.name] = ChangedRun(item.name, [], ["ctest", "-R", f"^{re.escape(item.name)}$", "-FA", ".*", "--output-on-failure"], str(build_dir),
                                                           folder, item.timeout_seconds, whole_test=item.name, ctest_item=item)
                list_run.append(run)
            run.files.extend(list_changed)   # 지면 이 항목을 고른 파일이 모두 못 끝낸 몫으로 남는다
            continue
        manual = (map_manual or {}).get(scenario)
        list_row.append(ChangedRow(scenario, _describe_change(list_changed), "" if manual else "NotRun", manual or "어느 ctest 항목도 띄우지 않는다 — 항목을 만들거나 Config/Verify/ManualScenarios.json 에 까닭을 적는다",
                                   find_branch(list_changed[0].path)))
    list_batch = [batch for item, list_entry in map_item_scenario.values() for batch in _make_scenario_batches(item, list_entry, output / "scenario", batch_size, every_backend)]
    return list_run, list_batch, list_row


def _select_deferred(set_candidate: AbstractSet[str], set_gpu_scenario: AbstractSet[str], set_kept: AbstractSet[str], limit: int) -> set[str]:
    """
    고른 시나리오(@p set_candidate) 가운데 이어 도는 gpu-release 에 맡길 것. 그 단계가 돌 시나리오(@p set_gpu_scenario)만 맡기므로 두 단계가 도는 시나리오의 합은 맡기지 않을 때와 같다.
    여기서 돌아야 하는 것(@p set_kept — 없는 골든을 쓰는 것은 이 단계뿐이다, 격리)은 뺀다. 맡길 수가 @p limit 이하면 하나도 맡기지 않는다: 작은 묶음은 여기서 먼저 도는 편이 실패를 일찍 낸다.
    """
    set_deferred = (set_candidate & set_gpu_scenario) - set_kept
    return set_deferred if len(set_deferred) > limit else set()


def make_editor_unit_run(list_item: Sequence[CtestItem], list_editor_file: list[ChangedFile], output: Path) -> ChangedRun | None:
    """
    에디터 쪽이 바뀌었으면 에디터 단위 테스트(라벨 `unit-editor` 항목 하나)를 통째로 도는 실행(13 초 안팎이라 좁히지 않는다).
    그 라벨의 항목이 하나가 아니면 RuntimeError(어느 것을 돌지 이름으로 짐작하지 않는다).
    """
    if not list_editor_file:
        return None
    list_editor_item = [item for item in list_item if EDITOR_UNIT_LABEL in item.labels]
    if len(list_editor_item) != 1:
        raise RuntimeError(f"ctest 에 라벨 {EDITOR_UNIT_LABEL} 항목이 {len(list_editor_item)} 개다(하나여야 한다) - 에디터 단위 테스트를 돌 수 없다")
    item = list_editor_item[0]
    return _make_unit_run(item, item.name, list_editor_file, item.command, read_dash(item.command, "test-editor"), output, item.timeout_seconds, whole_test=item.name)


CASE_MARKER = re.compile(r"\[ +(?:RUN|OK|FAILED|SKIPPED) +\]")   # 케이스의 시작 · 끝 줄(`TestRunner`)


def read_unit_rows(run: ChangedRun, map_changed: dict[str, ChangedFile], find_branch: Callable[[str], str]) -> list[ChangedRow]:
    """단위 실행 하나의 줄 — 진 케이스마다 한 줄(케이스 파일이 바뀐 파일이면 그 파일의 새것/바뀐 것 · 갈래), 보고가 없으면 끝 줄로 한 줄, 다 통과면 한 줄."""
    result = run.result or ProcessResult(return_code=-1, launched=False)
    first_branch = find_branch(run.files[0].path)
    try:
        report = read_test_report(run.output, ReportType.UnitTest)   # 옛 앱의 보고면 StaleReportError 로 멈춘다(다시 돌려야 읽는다)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):   # ValueError 로 넓히지 않는다 — StaleReportError 는 멈춰야 한다
        report = None
    list_row: list[ChangedRow] = []
    for case in (report or {}).get(ReportKey.items, []):
        if case.get(ReportKey.result) != "Failed":
            continue
        match = SOURCE_PATH.search(str(case.get(ReportKey.file, "")).replace("\\", "/"))
        changed = map_changed.get(match.group(1)) if match else None
        category = UNIT_TYPE_ALIAS.get(case.get(ReportKey.failureType, ""), case.get(ReportKey.failureType, "")) or "Assertion"
        list_row.append(ChangedRow(f"{run.item}: {case[ReportKey.name]}", "새것" if changed and changed.status == "A" else "바뀐 것", category,
                                   make_one_line((case.get(ReportKey.failures) or [""])[0]), find_branch(changed.path) if changed else first_branch))
    if list_row:
        return list_row
    end_line = read_last_result_line(result.stdout, "TEST_RESULT") or ""
    if result.succeeded and report is not None:
        return [ChangedRow(run.item, _describe_change(run.files), "", f"통과 — {report[ReportKey.run].get(ReportKey.runCount, 0)} 케이스", first_branch)]
    if result.timed_out:
        category = "Timeout"
    elif end_line:
        category = read_result_value(end_line)
    else:
        category = "Crash"
        last_marker = next((line for line in reversed((result.stdout or "").splitlines()) if CASE_MARKER.match(line)), "")
        if last_marker.startswith("[ RUN "):   # 표준 오류의 첫 줄은 앞 케이스가 일부러 낸 단언일 수 있다 — 죽은 자리는 끝내지 못한 케이스다
            return [ChangedRow(f"{run.item}: {last_marker.partition(']')[2].strip()}", _describe_change(run.files), category, f"이 케이스를 돌다 죽었다(종료 코드 {result.return_code}) — {run.output.with_suffix('.log')}", first_branch)]
    # 시한에 끊긴 실행은 보고 JSON 을 쓰지 않고 멈춘 케이스 이름을 표준 출력에만 남긴다(`TestRunner` 의 감시 스레드는 잠금 없이 찍는다)
    timeout_line = next((line.strip() for line in (result.stdout or "").splitlines() if line.startswith("[ TIMEOUT  ]")), "")
    reason = " · ".join(text for text in (end_line, make_one_line(timeout_line)) if text) or make_one_line(result.stderr) \
        or f"종료 코드 {result.return_code}, 끝 줄 없음 — {run.output.with_suffix('.log')}"
    return [ChangedRow(run.item, _describe_change(run.files), category, reason, first_branch)]


def fold_scenario_failures(list_report: Sequence[dict]) -> list[tuple[str, str, str]]:
    """(종류, 까닭, 묶음) — 같은 (종류 · 단계)로 진 백엔드를 접는다. 돈 백엔드가 둘 이상이고 모두 같이 졌으면 `전제`(시나리오의 가정이 틀렸다), 하나만 졌으면 `백엔드 <이름>`."""
    list_ran = [report for report in list_report if report.get(ReportKey.result) != "Skipped"]
    groups: dict[tuple[str, str], list[dict]] = {}
    for report in list_ran:
        if report.get(ReportKey.result) in PASSED_RESULTS:
            continue
        groups.setdefault((report.get(ReportKey.failureType) or report.get(ReportKey.result, ""), report.get(ReportKey.step, "")), []).append(report)
    list_fold: list[tuple[str, str, str]] = []
    for (category, _), group in groups.items():
        list_backend = sorted(str(report.get(ReportKey.backend, "")) for report in group)
        if len(list_ran) > 1 and len(group) == len(list_ran):
            label = "전제"
        elif len(list_ran) > 1 and len(group) == 1:
            label = f"백엔드 {list_backend[0]}"
        else:
            label = ",".join(list_backend)
        list_fold.append((category, make_one_line(group[0].get(ReportKey.reason, "")), label))
    return list_fold


def _read_ctest_rows(run: ChangedRun, find_branch: Callable[[str], str]) -> list[ChangedRow]:
    """ctest 항목 그대로 돈 시나리오(두 번 기동 쌍 · 여러 프로세스 · 출력 판정)의 줄 — ctest 의 성패만."""
    result = run.result or ProcessResult(return_code=-1, launched=False)
    change, branch = _describe_change(run.files), find_branch(run.files[0].path)
    if result.succeeded:
        return [ChangedRow(run.item, change, "", "통과(ctest 항목)", branch)]
    return [ChangedRow(run.item, change, "Assertion", "ctest 항목이 졌다 — Testing/Logs 의 그 항목 로그", branch)]


def _list_batch_attempts(batch: ScenarioBatch) -> list[ScenarioBatch]:
    """묶음과 그 다시 돌기(깊이 우선, 실행 순서)."""
    return [batch, *(attempt for retry in batch.list_retry for attempt in _list_batch_attempts(retry))]


def _find_assigned_stage(run: BackendRun, scenario: str) -> StageRun | None:
    """백엔드 자식 하나가 맡은 단계 가운데 @p scenario. 나누기가 다른 백엔드에 맡겼으면 None."""
    return next((stage for stage in run.stages if stage.path == scenario), None)


def _find_stage_report(run: BackendRun, stage: StageRun) -> dict | None:
    """그 단계의 보고. 초기화에서 끝난 백엔드는 모든 단계가 같은 까닭으로 진 것이다(첫 단계에 지은 `Crash` 보고) — 다른 백엔드만 보고 통과로 적지 않는다."""
    return run.stages[0].report if run.is_startup_failed() else stage.report


def _read_single_run_report(batch: ScenarioBatch, index: int) -> dict[str, dict]:
    """
    백엔드를 고르지 않은 체인(부모 없이 한 백엔드로 돈다)의 단계 보고 — `report.json`(단계가 여럿이면 `report.<n>.json`)이 단계 보고 자체다.
    부모 보고 체인이면 빈 사전이다(그 자식 보고는 부모 보고가 가리킨다).
    """
    report = read_stage_report(make_stage_report_path(batch.folder / "report.json", index, len(batch.list_stage)))
    return {str(report.get(ReportKey.backend, "")): report} if report is not None else {}


def _read_record_mismatches(batch: ScenarioBatch, scenario: str) -> list[str]:
    """부모가 백엔드 사이에 견준 `<Record>` 가운데 @p scenario 의 다른 것(`<경로>: <까닭>` 줄의 까닭). 단계 보고는 모두 통과여도 부모는 이것으로 진다."""
    document = read_json_object(batch.folder / "report.json") or {}
    head = f"{scenario}: "
    return [line.removeprefix(head) for line in document.get(ReportKey.run, {}).get(ReportKey.recordMismatches, []) if line.startswith(head)]


def read_batch_rows(batch: ScenarioBatch, find_branch: Callable[[str], str]) -> list[ChangedRow]:
    """
    묶음의 시나리오마다 줄. 다시 돈 묶음의 보고가 앞 것을 덮는다(같은 백엔드는 마지막 것). 크래시는 그 백엔드에서 처음 빠진 단계에만 적힌다(`read_parent_report`). 뒤 단계는 다시 돌기가 맡았다.
    시한에 끊긴 묶음은 끝나지 않은 자식의 처음 빠진 단계를 `Hang` 으로 적는다.
    """
    list_attempt = _list_batch_attempts(batch)
    list_row: list[ChangedRow] = []
    for scenario, list_changed in batch.list_stage:
        change, branch = _describe_change(list_changed), find_branch(list_changed[0].path)
        by_backend: dict[str, dict] = {}
        list_hang: list[ChangedRow] = []
        list_mismatch: list[ChangedRow] = []
        list_skipped_backend: list[str] = []
        last_result = ProcessResult(return_code=-1, launched=False)
        last_folder = batch.folder
        for attempt in list_attempt:
            list_name = [name for name, _ in attempt.list_stage]
            if scenario not in list_name:
                continue
            index = list_name.index(scenario)
            last_result, last_folder = attempt.result or last_result, attempt.folder
            by_backend.update(_read_single_run_report(attempt, index))
            list_mismatch += [ChangedRow(scenario, change, "RecordMismatch", f"백엔드 사이 기록이 다르다 — {make_one_line(line)}", branch) for line in _read_record_mismatches(attempt, scenario)]
            for run in _read_batch_parent(attempt):
                stage = _find_assigned_stage(run, scenario)
                report = _find_stage_report(run, stage) if stage is not None else None
                if report is None:
                    list_skipped_backend += [run.backend] if stage is not None and run.is_skipped() else []
                elif run.is_unfinished() and report.get(ReportKey.result) == CRASH_RESULT:
                    list_hang.append(ChangedRow(scenario, change, "Hang", f"[백엔드 {run.backend}] 끝나지 않은 채 끊겼다(시한 {attempt.timeout_seconds} 초) — {run.log or attempt.folder / 'parent.log'}", branch))
                else:
                    by_backend[run.backend] = report
        if not by_backend and list_hang:
            list_row += list_hang
            continue
        if not by_backend and list_skipped_backend:
            list_row.append(ChangedRow(scenario, change, "NotRun", f"맡은 백엔드({','.join(list_skipped_backend)})를 이 기계에서 열 수 없다 — {last_folder / 'parent.log'}", branch))
            continue
        if not by_backend:
            end_line = read_last_result_line(last_result.stdout, "SCENARIO_RESULT") or ""
            category = "Hang" if last_result.timed_out else "LoadError"
            list_row.append(ChangedRow(scenario, change, category, end_line or f"보고가 없다(종료 코드 {last_result.return_code}) — {last_folder / 'parent.log'}", branch))
            continue
        list_fold = fold_scenario_rows(scenario, change, branch, by_backend)
        list_row += list_hang + list_mismatch + [row for row in list_fold if row.category or not list_mismatch]
    return list_row


def fold_scenario_rows(item: str, change: str, branch: str, by_backend_all: dict[str, dict]) -> list[ChangedRow]:
    """
    백엔드별 보고를 표 줄로 만든다. 보고 없이 죽은 백엔드(`read_parent_report` 가 지은 `Crash` 보고)는 접지 않고 백엔드마다 한 줄이다.
    모든 백엔드가 건너뛰었으면 `NotRun`(새 · 바뀐 시나리오가 한 번도 돌지 않았으므로 통과로 적으면 거짓 통과다), 일부만이면 통과 줄에 건너뛴 백엔드를 적는다.
    """
    list_crash_row = [ChangedRow(item, change, CRASH_RESULT, f"[백엔드 {backend}] {report.get(ReportKey.reason, '')}", branch)
                      for backend, report in by_backend_all.items() if report.get(ReportKey.result) == CRASH_RESULT]
    by_backend = {backend: report for backend, report in by_backend_all.items() if report.get(ReportKey.result) != CRASH_RESULT}
    list_report = list(by_backend.values())
    list_skipped = sorted(backend for backend, report in by_backend.items() if report.get(ReportKey.result) == "Skipped")
    if len(list_skipped) == len(list_report):
        # 보고를 낸 백엔드가 모두 건너뛰었어도 죽은 백엔드가 있으면 진 것이다(dx11 만 건너뛰고 나머지가 크래시한 경우)
        return list_crash_row or [ChangedRow(item, change, "NotRun", f"모든 백엔드가 건너뛰었다 — {make_one_line(list_report[0].get(ReportKey.reason, ''))}", branch)]
    list_fold = fold_scenario_failures(list_report)
    if not list_fold and not list_crash_row:
        list_ran = sorted(backend for backend in by_backend if backend not in list_skipped)
        skipped_note = f" (건너뜀: {','.join(list_skipped)})" if list_skipped else ""
        return [ChangedRow(item, change, "", "통과 — " + ",".join(list_ran) + skipped_note, branch)]
    return list_crash_row + [ChangedRow(item, change, category, f"[{label}] {reason}", branch) for category, reason, label in list_fold]


def parse_branch(subject: str) -> str:
    """first-parent 커밋 제목 → 갈래 이름. 병합이 아니면 직접 커밋이다."""
    match = MERGE_SUBJECT.match(subject)
    if match:
        return match.group(1)
    return f"(직접) {make_one_line(subject, 40)}" if subject else "?"


def _make_find_branch(project_root: Path, base: str) -> Callable[[str], str]:
    """
    파일 → 그 파일을 마지막으로 더한 갈래(`<base>..HEAD` 의 first-parent 커밋 — 병합이면 그 갈래 이름). 커밋마다 바꾼 파일을 git 한 번으로 읽는다.
    파일마다 `git log -1 -- <파일>` 을 띄우면 표 줄 수만큼 git 이 뜬다(한 번에 50 ms 남짓).
    """
    result = run_git(["log", "--first-parent", "--diff-merges=first-parent", "--no-renames", "--name-only", "-z", "--format=%x1e%s", f"{base}..HEAD"], cwd=project_root)
    map_branch: dict[str, str] = {}
    for chunk in result.stdout.split("\x1e")[1:] if result.succeeded else ():   # 커밋마다 `\x1e제목\0\n파일\0파일\0…`, 새 커밋부터
        subject, *list_path = chunk.split("\0")
        for path in filter(None, (path.lstrip("\n") for path in list_path)):
            map_branch.setdefault(path, parse_branch(subject.strip()))
    return lambda path: map_branch.get(path, "?")


def format_changed_table(list_row: Sequence[ChangedRow]) -> list[str]:
    list_line = ["| 항목 | 새것/바뀐 것 | 실패 종류 | 까닭 | 갈래 |", "| --- | --- | --- | --- | --- |"]
    list_line += [format_table_row((row.item, row.change, row.category or "-", row.reason, row.branch)) for row in list_row]
    return list_line


def format_changed_summary(list_row: Sequence[ChangedRow]) -> list[str]:
    """진 줄만 표로, 통과 · 돌지 않은 줄(격리 · 손으로 돈다)은 수만 한 줄로 — 시나리오 수백 개의 통과 줄이 표를 덮지 않게."""
    list_failed = [row for row in list_row if row.category]
    passed = sum(1 for row in list_row if not row.category and row.reason.startswith("통과"))
    summary = f"진 것 {len(list_failed)} · 통과 {passed} · 돌지 않음 {len(list_row) - len(list_failed) - passed}"
    return [*(format_changed_table(list_failed) if list_failed else []), summary + (f" - 실패 요약 {FAILURES_TABLE.as_posix()}" if list_failed else "")]


def make_row_failures(list_row: Sequence[ChangedRow], log: str, rerun: str) -> list[VerifyFailure]:
    """표의 진 줄 → 실패 요약 줄. 백엔드는 까닭 머리의 묶음, 덤프는 까닭에 적힌 경로(크래시 줄), @p rerun 은 그 줄을 낸 실행 하나를 다시 띄우는 명령."""
    list_failure: list[VerifyFailure] = []
    for row in list_row:
        if row.category:
            backend, dump = ROW_BACKEND.match(row.reason), DUMP_PATH.search(row.reason)
            list_failure.append(VerifyFailure(CHANGED_STAGE, row.item, row.category, row.reason, backend.group(1) if backend else "", log, dump.group() if dump else "", rerun=rerun))
    return list_failure


def list_new_references(status_text: str) -> list[str]:
    """`git status --porcelain --untracked-files=all` 의 추적 안 된 골든 · 스냅숏 — 이 단계가 처음 쓴 기준 파일이다(앞 실행이 남긴 것도 아직 사람이 보지 않았다)."""
    return sorted(line[3:].strip() for line in status_text.splitlines()
                  if line.startswith("?? ") and (is_golden_path(line[3:].strip()) or "/Snapshots/" in line))


def list_passed_whole_tests(list_run: Sequence[ChangedRun], map_run_row: Mapping[int, Sequence[ChangedRow]]) -> list[str]:
    """진 줄 없이 끝난 실행(@p map_run_row 에 있는 것)이 통째로 돈 ctest 항목(`whole_test` — 에디터 단위 · 쌍 · 여러 프로세스). 좁힌 단위 실행은 들지 않는다. 체인은 `accumulate_passed` 가 시나리오에서 고른다."""
    return sorted({run.whole_test for run in list_run if run.whole_test and id(run) in map_run_row and not any(row.category for row in map_run_row[id(run)])})


def list_passed_batch_scenarios(list_batch: Sequence[ScenarioBatch], map_run_row: Mapping[int, Sequence[ChangedRow]]) -> list[str]:
    """
    묶음이 돌아 진 줄이 없는 시나리오(`-scenario=` 철자). 묶음은 체인과 같은 나누기로 돌아 gpu-release 의 체인 단계와 같은 범위다.
    gpu-release 는 이 단계를 체인에서 뺀다(SW_SCENARIO_SKIP_FILE).
    """
    set_passed: set[str] = set()
    for batch in list_batch:
        if id(batch) not in map_run_row:
            continue   # 아직 돌지 않았다
        set_failed = {row.item for row in map_run_row[id(batch)] if row.category}
        set_passed.update(scenario for scenario, _ in batch.list_stage if scenario not in set_failed)
    return sorted(set_passed)


def list_session_scenarios(list_item: Sequence[CtestItem], map_net: Mapping[str, str]) -> dict[str, list[str]]:
    """체인이 아닌 시나리오 항목(두 번 기동 쌍 · 여러 프로세스) → 그 항목이 띄우는 시나리오. @p map_net 은 시나리오 → ctest 이름이다."""
    map_session: dict[str, list[str]] = {}
    for item in list_item:
        list_pair = read_pair_scenarios(item)
        if list_pair:
            map_session[item.name] = list_pair
    for scenario, name in map_net.items():
        map_session.setdefault(name, []).append(scenario)
    return map_session


def select_carried_passed(previous: Mapping[str, object] | None, list_since_previous: Sequence[ChangedFile] | None, list_changed: Sequence[ChangedFile]) -> Mapping[str, object]:
    """
    이어 받을 앞 기록(`passed.json`), 없으면 빈 것. 앞 기록의 커밋 뒤 바뀐 파일(@p list_since_previous, 못 견줬으면 None)을 이번 실행이 모두 봤을 때만(@p list_changed) 이어 받는다 —
    그래야 이번에 닿지 않은 항목의 입력이 그대로라고 말할 수 있다. 앞 실행이 통과한 커밋이 이번 범위 기준이거나, 진 앞 실행을 잇는 실행이 그렇다.
    """
    if previous is None or list_since_previous is None:
        return {}
    return previous if {changed.path for changed in list_since_previous} <= {changed.path for changed in list_changed} else {}


def accumulate_passed(carried: Mapping[str, object], sha: str, set_selected_test: AbstractSet[str], set_touched_scenario: AbstractSet[str],
                      list_passed_test: Sequence[str], list_passed_scenario: Sequence[str], map_chain: Mapping[str, Sequence[str]],
                      map_session: Mapping[str, Sequence[str]]) -> dict[str, object]:
    """
    `passed.json` 에 쓸 글 — 이번 실행의 통과 몫(@p list_passed_test · @p list_passed_scenario)에 이어 받은 앞 기록(@p carried, `select_carried_passed`)의 몫을 더한다.

    입력이 바뀐 항목은 앞 몫에서 뺀다: 이번에 다시 고른 통째 항목(@p set_selected_test), 바뀐 파일이 닿은 시나리오(@p set_touched_scenario — 닿음 상한에 걸려 이번에
    돌지 않은 것도 든다), 그런 시나리오를 띄우는 쌍 · 여러 프로세스 항목(@p map_session). 다시 골라 통과한 것은 이번 몫으로 다시 든다.
    체인 항목(@p map_chain — ctest 이름 → `-scenario=` 시나리오)은 쌓인 시나리오가 그 체인을 모두 덮을 때 통째 항목에 든다. 표가 비면(돌 것이 없어 ctest 항목을
    읽지 않은 실행) 앞 기록의 이름을 그대로 둔다.
    """
    set_scenario = {scenario for scenario in carried.get("scenarios", []) if scenario not in set_touched_scenario} | set(list_passed_scenario)
    set_test = {name for name in carried.get("tests", [])
                if name not in set_selected_test and name not in map_chain and not set_touched_scenario.intersection(map_session.get(name, ()))}
    set_test |= {*list_passed_test, *(name for name, list_scenario in map_chain.items() if set(list_scenario) <= set_scenario)}
    return {"sha": sha, "tests": sorted(set_test), "scenarios": sorted(set_scenario)}


def _write_passed(build_dir: Path, document: Mapping[str, object]) -> None:
    (build_dir / PASSED_TESTS_FILE).parent.mkdir(parents=True, exist_ok=True)
    replace_text_atomically(build_dir / PASSED_TESTS_FILE, json.dumps(document, indent=2) + "\n")   # 실행마다 쓴다 — 쓰다가 끊겨도 앞 기록이 남는다


def decide_changed(list_row: Sequence[ChangedRow], list_recorded: Sequence[str], sha: str) -> str:
    return "CHANGED_FAILED" if list_recorded or any(row.category for row in list_row) else f"CHANGED_OK={sha}"


def _is_exclusive(item: CtestItem, running: CtestItem) -> bool:
    """
    두 실행이 겹치면 안 되나 — CMake 의 선언(RUN_SERIAL · RESOURCE_LOCK · DEPENDS)을 읽는다.
    같은 항목의 두 실행은 백엔드마다 실행하는 체인만 겹친다. 그 부모는 실행 뿌리(`Runs/<pid>-<시각>`)와 산출물 폴더를 새로 잡고 자식의 사용자 데이터 · 에디터 상태가 그 아래라
    같은 파일을 쓰지 않는다. 백엔드를 차례로 돌라고 선언한 체인(`-scenario-backend-slots`, GPU 가 무겁다)은 겹치지 않는다.
    """
    if item.is_serial or running.is_serial or running.name in item.depends or item.name in running.depends or set(item.locks) & set(running.locks):
        return True
    return item.name == running.name and (read_value(item.command, "scenario-backends") is None or read_value(item.command, "scenario-backend-slots") is not None)


def run_in_slots(list_job: Sequence[_Job], find_item: Callable[[_Job], CtestItem], slot_count: int, execute: Callable[[_Job], None]) -> None:
    """
    실행(@p list_job, 그 ctest 항목은 @p find_item)을 ctest -j@p slot_count 처럼 겹쳐 돈다. 앞에서부터 띄울 수 있는 것을 띄우고, 도는 것이 없으면 슬롯이 모자라도 하나는 띄운다.
    하나씩 돌리면 백엔드를 차례로 도는 체인 하나가 GPU 를 놀린 채 십여 분을 잡았다(2026-12-27). 예외는 도는 것이 끝난 뒤 올라온다.
    """
    list_pending = list(list_job)
    map_running: dict[Future[None], CtestItem] = {}
    with ThreadPoolExecutor(max_workers=max(1, slot_count)) as executor:
        while list_pending or map_running:
            for job in list(list_pending):
                item = find_item(job)
                if not map_running or (item.slots + sum(running.slots for running in map_running.values()) <= slot_count
                                       and not any(_is_exclusive(item, running) for running in map_running.values())):
                    list_pending.remove(job)
                    map_running[executor.submit(execute, job)] = item
            for future in wait(map_running, return_when=FIRST_COMPLETED).done:
                del map_running[future]
                future.result()


def select_determinism_stages(item: CtestItem, scenario: str, name: str, build_dir: Path) -> tuple[list[str], int, str]:
    """결정성 판정에 넘길 (단계 경로들, 대상 번호, 출력에 적을 말). 나눠 주는 체인(`-scenario-backend-split`)은 ctest 목록의 이웃이 그 백엔드에서 앞서 돈 단계가 아니다.
    그래서 백엔드 체인 로그(`Testing/Logs/<항목>.<백엔드>.log`)의 순서를 쓰고, 로그에서 대상을 못 찾으면 대상 하나만 넘긴다(`choose_split_chain_stages`)."""
    from verify.scenario_bisect import choose_split_chain_stages, read_backend_chain_order, read_scenario_name
    list_path = (read_value(item.command, "scenario") or "").split(",")
    if not is_split_chain(item.command):
        return list_path, list_path.index(scenario), ""
    backend_log = build_dir / "Testing" / "Logs" / f"{item.name}.{DETERMINISM_BACKEND}.log"
    backend_order = read_backend_chain_order(backend_log.read_text(encoding="utf-8", errors="replace")) if backend_log.is_file() else []
    list_path, note = choose_split_chain_stages(backend_order, list_path, name, True)
    return list_path, next(index for index, path in enumerate(list_path) if read_scenario_name(path) == name), note


def _select_new_scenario_runs(list_item: Sequence[CtestItem], map_scenario: Mapping[str, list[ChangedFile]], project_root: Path,
                              map_quarantine: Mapping[str, QuarantineEntry]) -> list[tuple[str, CtestItem]]:
    """결정성을 볼 새 시나리오와 그 체인 항목(사진을 찍지 않는 시나리오는 뺀다).

    바뀐 시나리오는 빼고 새것만, 백엔드 하나에서 돈다 — 앞 단계에 달린 값은 게임 쪽에서 생겨 백엔드와 무관하고, 시나리오 하나에 기동 하나 · 단계 넷이 든다.
    나머지 시나리오는 체인이 위치를 섞어 돌므로 골든이 본다."""
    from verify.scenario_bisect import takes_compared_photo
    list_new: list[tuple[str, CtestItem]] = []
    for scenario, list_changed in sorted(map_scenario.items()):
        if not _is_new_scenario(scenario, list_changed):
            continue   # 새 시나리오만 — 바뀐 시나리오는 파일을 읽지도 않는다
        item = _find_chain_item(list_item, scenario)
        text = (project_root / make_source_disk_path(scenario)).read_text(encoding="utf-8")
        if item is None or not takes_compared_photo(text) or item.name in map_quarantine or item.evaluated_by_output:
            continue
        list_new.append((scenario, item))
    return list_new


def _make_determinism_run(item: CtestItem, scenario: str, build_dir: Path, output: Path) -> DeterminismRun:
    """새 시나리오 @p scenario 의 결정성 실행. 보고 폴더는 @p output 아래 시나리오마다 하나다."""
    from verify.scenario_bisect import make_stage_runs
    from verify.scenario_bisect import read_scenario_name
    name = read_scenario_name(scenario)
    list_path, target_index, note = select_determinism_stages(item, scenario, name, build_dir)
    list_stage = make_stage_runs(list_path, target_index)[0]
    return DeterminismRun(scenario, replace(item, slots=1, locks=(*item.locks, *dict.fromkeys(list_stage))), name, tuple(list_path), target_index, note,
                          output / "determinism" / scenario.replace("/", "."))


def _run_new_scenario_determinism(run: DeterminismRun, list_changed: Sequence[ChangedFile], build_dir: Path, find_branch: Callable[[str], str]) -> ChangedRow:
    """새 시나리오 하나를 혼자 · 앞 단계 하나 · 두 번 이어 돌려 사진을 바이트로 견준 줄."""
    from verify.scenario_bisect import find_determinism_problems, make_runner
    run.folder.mkdir(parents=True)   # 이미 있으면 멈춘다 — 두 실행이 한 폴더에 보고를 쓰면 서로의 판정을 읽는다
    runner = make_runner(run.item.command, run.name, DETERMINISM_BACKEND, run.folder, Path(run.item.working_directory or build_dir))
    verdict = find_determinism_problems(run.list_path, run.target_index, runner)
    return ChangedRow(f"{run.scenario} (결정성)", _describe_change(list_changed), "Determinism" if verdict.problems else "",
                      "; ".join(verdict.problems) or verdict.note, find_branch(list_changed[0].path))


def _make_scenario_input(category: str, item: CtestItem, scenario: str) -> ItemInput:
    """체인 항목 @p item 의 시나리오 하나. @p category 는 무엇으로 돌았는지다(`scenario` 는 묶음 끝의 묶음 — 항목의 나누기대로, `every-backend` 는 주기 검증의 묶음, `determinism` 은 결정성 실행).
    나누기로 통과한 기록이 모든 백엔드로 도는 주기 검증의 항목을 건너뛰게 하면 안 되므로 이름을 가른다. 결정성 실행은 두 층이 같은 실행이라 한 기록을 쓴다."""
    # 체인의 시나리오 목록은 뺀다 — 목록에 하나를 더하면 그 체인 모두가 바뀐 것이 된다
    return ItemInput(f"{category}:{scenario}", (item.working_directory, *without(item.command, "scenario")), (scenario,))


def _make_run_input(run: ChangedRun, map_item: Mapping[str, CtestItem], map_session: Mapping[str, Sequence[str]]) -> ItemInput:
    """단위 실행 · ctest 항목 하나. 띄우는 시나리오를 모르면(단위 테스트) 모든 시나리오가 입력이다."""
    item = map_item.get(run.whole_test)
    command = item.command if item is not None else ()
    listed = read_value(command, "scenario")
    list_scenario = listed.split(",") if listed else map_session.get(run.whole_test)
    return ItemInput(f"test:{run.whole_test or run.item}", (run.working_directory, *run.command, *command), None if list_scenario is None else tuple(list_scenario))


@dataclass(frozen=True)
class ChangedRecords:
    """
    실행이 뒤 단계 · 다음 실행에 남기는 것 — 못 끝낸 몫(이어 돌기 칸 `CHANGED_RECORD`), 통과 몫(`PASSED_TESTS_FILE`, 같은 sha 의 gpu-release 가 뺀다), 실패 요약.
    주기 검증의 실행(`is_written` 거짓)은 셋 다 남기지 않는다. 묶음 끝의 기록에 섞이면 push 를 막지 않는 실행이 다음 묶음의 범위 · 실패로 읽힌다.
    주기 검증의 진 줄(`FAILED_ROW_HEAD`)은 나오는 대로 제 로그에 남는다 — 다음 묶음 검증이 읽는다.
    """

    project_root: Path
    build_dir: Path
    sha: str
    is_written: bool

    def write_pending(self, list_path: Sequence[str]) -> None:
        if self.is_written:
            write_failed_tests(self.project_root, CHANGED_RECORD, self.sha, list_path)

    def write_passed(self, document: Mapping[str, object]) -> None:
        if self.is_written:
            _write_passed(self.build_dir, document)

    def append_failures(self, list_failure: Sequence[VerifyFailure]) -> None:
        if self.is_written:
            append_failures(self.project_root, list_failure)
        for failure in list_failure:
            if not self.is_written:
                output.detail(f"{FAILED_ROW_HEAD}{failure.item} {failure.category} - {make_one_line(failure.reason)}")
            for problem in failure.find_problems(self.project_root):
                output.problem(problem)


def order_periodic_batches(list_batch: Sequence[ScenarioBatch], set_recent: AbstractSet[str], sha: str) -> list[ScenarioBatch]:
    """
    주기 검증의 묶음 차례. 마지막 주기 통과 뒤 들어온 · 바뀐 시나리오(@p set_recent)가 든 묶음이 먼저다 — 묶음 끝이 나누기로 한 백엔드에서만 돈 것의 나머지 백엔드다.
    나머지는 커밋(@p sha)마다 다른 자리에서 시작해 한 바퀴 돈다. 다음 묶음 검증이 이 실행을 끊을 때마다 같은 앞쪽만 돌고 뒤쪽이 굶는 일을 막는다.
    """
    list_first = [batch for batch in list_batch if any(scenario in set_recent for scenario, _ in batch.list_stage)]
    list_rest = [batch for batch in list_batch if not any(batch is first for first in list_first)]
    offset = int(sha[:8], 16) % max(1, len(list_rest))
    return [*list_first, *list_rest[offset:], *list_rest[:offset]]


def _ingest_reports(project_root: Path, folder: Path, sha: str, category: str) -> None:
    """실행 하나의 보고(@p folder 아래)를 이력에 이 커밋 · @p category 로 쌓는다. 끝나는 대로 쌓아 끊긴 실행의 것도 남는다. 같은 보고는 한 번만 들어가므로
    뒤 단계가 보고 폴더 전체를 쌓을 때(`StageContext.run_tests`) sha 없는 손 실행으로 바뀌지 않는다."""
    with contextlib.closing(open_database(project_root / DEFAULT_DATABASE)) as connection:
        ingest(connection, read_reports([folder]), sha, category)


@dataclass(frozen=True)
class ChangedPlan:
    """고르기(`_select_plan`)가 정한 것 — 띄울 실행과 돌리는 쪽이 기록에 쓰는 값. 돌리는 동안 바뀌는 상태는 `ChangedProgress` 가 든다."""

    records: ChangedRecords                        # 저장소 · 빌드 폴더 · 커밋과 남기는 기록
    preset: str
    rerun_command: str                             # 실패 요약에 적는, 이 단계를 다시 도는 명령
    entered_at: float                              # 단계에 들어온 때(`time.monotonic`)
    find_branch: Callable[[str], str]
    passed_items: PassedItems
    carried_passed: Mapping[str, object]           # 이어 받는 앞 실행의 통과 몫(`select_carried_passed`)
    map_changed_file: dict[str, ChangedFile]       # 저장소 경로 → 이 실행이 보는 바뀐 파일
    map_scenario: dict[str, list[ChangedFile]]
    set_touched_scenario: set[str]                 # 입력이 바뀐 시나리오(이번에 돌지 않는 것도 든다)
    map_item: dict[str, CtestItem]
    map_session: dict[str, list[str]]
    scenario_type: str                             # 묶음의 통과 기록 이름(`_make_scenario_input`)
    list_unit_run: list[ChangedRun]
    list_scenario_run: list[ChangedRun]
    list_batch: list[ScenarioBatch]
    determinism_runs: list[DeterminismRun]
    set_selected_test: set[str]                    # 다시 고른 통째 ctest 항목(건너뛰는 것도 든다)
    list_same_scenario: list[str]                      # 입력이 같은 앞 실행에서 통과해 건너뛰는 시나리오
    same_tests: list[str]                          # 같은 까닭으로 건너뛰는 통째 ctest 항목
    set_unstarted: set[str]                        # 띄울 항목이 없어 진 시나리오
    list_row: list[ChangedRow]                     # 띄우기 전에 정해진 표 줄(격리 · 손 실행 · 건너뜀)


class ChangedProgress:
    """
    돌리는 동안의 상태 — 끝난 실행의 줄(못 끝낸 몫 · 통과 몫이 여기서 나온다) · 통과 기록 · 진 실행 수 · 실행 줄 번호. 실행이 겹쳐 돌아 잠그고 바꾼다.
    만들면 띄울 것의 옛 통과 기록을 지우고 앞 실행 몫을 이 커밋의 기록으로 적는다.
    """

    def __init__(self, plan: ChangedPlan) -> None:
        self.plan = plan
        self.map_run_row: dict[int, list[ChangedRow]] = {}   # id(끝난 실행 · 묶음) → 그 줄
        self.failed_count = 0
        self.list_unstarted_name: list[str] = []   # 진 실행이 문턱에 닿아 띄우지 않은 것
        self._lock = threading.Lock()
        self._map_chain = {name: listed.split(",") for name, item in plan.map_item.items() if (listed := read_value(item.command, "scenario"))}
        self._failure_stop = int(read_verify_number("_changedFailureStop", plan.records.project_root))
        plan.passed_items.remove_records([*(_make_run_input(run, plan.map_item, plan.map_session) for run in [*plan.list_unit_run, *plan.list_scenario_run]),
                                          *(_make_scenario_input(plan.scenario_type, batch.item, scenario) for batch in plan.list_batch for scenario, _ in batch.list_stage),
                                          *(_make_scenario_input("determinism", run.item, run.scenario) for run in plan.determinism_runs)])
        self.save()   # 도중에 끊겨도 앞 실행 몫이 이 커밋의 기록으로 남는다
        self._total = len(plan.list_unit_run) + len(plan.list_batch) + len(plan.list_scenario_run) + len(plan.determinism_runs)
        self._counter = itertools.count(1)
        self._started_at = time.monotonic()

    def save(self) -> tuple[list[str], dict[str, object]]:
        """못 끝낸 몫과 통과 몫을 지금까지로 적는다. 실행마다 부르므로 끊겨도 다음 실행이 끝난 실행을 다시 고르지 않는다."""
        plan = self.plan
        with self._lock:
            # 결정성을 아직 못 봤거나 진 새 시나리오
            set_undetermined = {run.scenario for run in plan.determinism_runs
                                if id(run) not in self.map_run_row or any(row.category for row in self.map_run_row[id(run)])}
            list_pending = sorted({*collect_pending_paths([*plan.list_unit_run, *plan.list_scenario_run], plan.list_batch, self.map_run_row),
                                   *(changed.path for scenario in plan.set_unstarted | set_undetermined for changed in plan.map_scenario[scenario])})
            # 다 돌았어도 이 단계가 통과로 끝나기 전에는 기록을 지우지 않는다. 지우면 다음 실행이 기준 뒤 전부를 다시 본다
            plan.records.write_pending(list_pending or list(plan.map_changed_file))
            document = accumulate_passed(plan.carried_passed, plan.records.sha, plan.set_selected_test, plan.set_touched_scenario,
                                         [*list_passed_whole_tests([*plan.list_unit_run, *plan.list_scenario_run], self.map_run_row), *plan.same_tests],
                                         [*list_passed_batch_scenarios(plan.list_batch, self.map_run_row), *plan.list_same_scenario], self._map_chain, plan.map_session)
            plan.records.write_passed(document)
            return list_pending, document

    def is_stopped(self, name: str) -> bool:
        """진 실행이 문턱에 닿았으면 @p name 을 띄우지 않는다 — 안 띄운 몫은 못 끝낸 몫으로 남아 다음 실행이 이어 돈다."""
        with self._lock:
            if self.failed_count < self._failure_stop:
                return False
            self.list_unstarted_name.append(name)
            return True

    def print_run_line(self, name: str, detail: str) -> None:
        index = next(self._counter)
        remaining = format_remaining(index - 1, self._total, time.monotonic() - self._started_at)
        output.progress(index, self._total, f"{name}{f' · 남은 {remaining}' if remaining else ''}")
        output.detail(format_progress_line(f"Changed {index}/{self._total}", f"run {name}: {detail}"))

    def record_rows(self, key: ChangedRun | ScenarioBatch, before: InputSnapshot, run_rows: list[ChangedRow], log: Path, command: Sequence[str]) -> None:
        """실행 하나가 끝나면 곧바로 통과 · 못 끝낸 몫을 적고 진 줄을 실패 요약에 덧붙인다(단계 끝의 표를 기다리지 않게). @p before 는 띄울 때의 입력이다."""
        plan = self.plan
        if isinstance(key, ScenarioBatch):
            set_passed = set(list_passed_batch_scenarios([key], {id(key): run_rows}))
            plan.passed_items.record(before, {_make_scenario_input(plan.scenario_type, key.item, scenario): scenario in set_passed for scenario, _ in key.list_stage})
            _ingest_reports(plan.records.project_root, key.folder, plan.records.sha, "verify")   # 다시 돈 묶음(`retry.*`)은 앞 묶음이 못 돈 단계라 같은 실행의 것이다
        else:
            plan.passed_items.record(before, {_make_run_input(key, plan.map_item, plan.map_session): not any(row.category for row in run_rows)})
        with self._lock:
            self.map_run_row[id(key)] = run_rows
            if any(row.category for row in run_rows):
                self.failed_count += 1
        self.save()
        plan.records.append_failures(make_row_failures(run_rows, str(log), subprocess.list2cmdline([str(part) for part in command])))

    def record_determinism_row(self, run: DeterminismRun, before: InputSnapshot, row: ChangedRow) -> None:
        """결정성 실행 하나의 `record_rows`. 진 실행의 문턱에는 세지 않는다."""
        plan = self.plan
        plan.passed_items.record(before, {_make_scenario_input("determinism", run.item, run.scenario): not row.category})
        # 같은 시나리오를 일부러 되풀이해 돈 것이라 `rerun` 이다 — `verify` 로 넣으면 묶음의 통과와 이 실행의 실패가 한 커밋의 흔들림으로 세인다(진 것은 이미 Determinism 줄이다).
        _ingest_reports(plan.records.project_root, run.folder, plan.records.sha, "rerun")
        with self._lock:
            self.map_run_row[id(run)] = [row]
        self.save()
        plan.records.append_failures(make_row_failures([row], str(run.folder / "parent.log"), plan.rerun_command))


def _select_plan(project_root: Path, preset: str, base: str, *, full: bool, every_scenario: bool, set_gpu_scenario: AbstractSet[str]) -> ChangedPlan | ExitCode:
    """무엇을 띄울지 고르고 빌드를 맞춘다. 띄울 것이 없거나 띄울 수 없으면 끝 줄까지 찍고 종료 코드를 돌려준다."""
    entered_at = time.monotonic()
    build_dir = get_build_dir(preset, project_root)
    if not build_dir.is_dir():
        output.problem(Problem(f"{build_dir} 가 없다 — 빌드 뒤에 돈다"))
        output.result("CHANGED_FAILED")
        return ExitCode.USAGE_ERROR
    sha = read_head_commit(project_root)
    records = ChangedRecords(project_root, build_dir, sha, is_written=not every_scenario)
    list_changed_since_base = parse_name_status(run_git_or_raise(["diff", "--name-status", "-M", f"{base}...HEAD"], cwd=project_root))
    # 앞 실행에서 통과한 몫은 그 뒤 입력이 같으면 다시 돌지 않는다(`--full` 이면 기록을 보지 않는다). 못 끝낸 몫은 이 실행의 첫 줄에서 기록해 도중에 끊겨도 잇는다.
    resume = None if full or every_scenario else find_resume_point(project_root, sha, CHANGED_RECORD, base)
    list_since = None if resume is None else run_git_or_raise(["diff", "--name-only", "-M", f"{resume[0]}...{sha}"], cwd=project_root).splitlines()
    list_changed, narrow_note = narrow_to_dirty(list_changed_since_base, resume, list_since)
    if narrow_note:
        output.detail(f"[Changed] {narrow_note}")
    # 앞 실행의 통과 몫 — 결과 폴더를 비우기 전에 읽는다. 없거나 깨졌으면 잇지 않는다(다시 돌 뿐인 기록이다). 두 커밋의 트리를 바로 견줘 갈래가 갈렸어도 맞다.
    previous_passed = None if full or every_scenario else read_json_object(build_dir / PASSED_TESTS_FILE)
    since_previous = None if previous_passed is None else run_git(["diff", "--name-status", "-M", str(previous_passed.get("sha")), sha], cwd=project_root)
    carried_passed = select_carried_passed(previous_passed, parse_name_status(since_previous.stdout) if since_previous is not None and since_previous.succeeded else None, list_changed)
    records.write_pending([changed.path for changed in list_changed])
    list_content_file = list_tracked_files(project_root, CONTENT_FOLDER)
    set_recent_scenario: set[str] = set()   # 주기 검증이 먼저 돌 시나리오(`order_periodic_batches`)
    list_dirty = list_changed               # 단위 테스트와 닿는 시나리오를 고를 바뀐 파일
    if every_scenario:
        # 시나리오 전부를 새것으로 본다 — 모든 백엔드와 결정성이 그 길이다. 단위 테스트와 닿음은 묶음 끝의 몫이라 고르지 않는다.
        set_recent_scenario = set(select_scenarios(list_changed, lambda golden: find_golden_scenario(project_root, golden)))
        list_changed = [ChangedFile("A", path) for path in list_content_file if path.endswith(SCENARIO_SUFFIX) and LAYOUT.is_asset_path(path)]
        list_dirty = []
    unit_scope = select_unit_scope(project_root, list_dirty)
    map_folder, unit_selection, list_editor_file = unit_scope.map_folder, unit_scope.selection, unit_scope.list_editor_file
    map_scenario = select_scenarios(list_changed, lambda golden: find_golden_scenario(project_root, golden))
    # 시나리오 · 골든이 그대로여도 그 시나리오가 여는 에셋 · 쓰는 감시 값이 바뀌었으면 돈다(affected_tests).
    list_reach = read_reach(project_root, [changed.path for changed in list_dirty], list_content_file)
    map_reached, list_reach_line = select_reached(list_reach, set(map_scenario),
                                              int(read_verify_number("_changedReachPerFile", project_root)), int(read_verify_number("_changedReachTotal", project_root)))
    for line in list_reach_line:
        output.detail(f"[Changed] {line}")
    map_changed_file = {changed.path: changed for changed in list_changed}
    for scenario, list_path in map_reached.items():
        # 닿음은 에셋 id 로 온다(저장소 경로는 `make_source_disk_path`)
        map_scenario[scenario] = [map_changed_file.get(path) or map_changed_file[make_source_disk_path(path)] for path in list_path]
    # 닿음 상한에 걸려 이번에 돌지 않는 시나리오도 입력은 바뀌었다 — 앞 실행의 통과 몫에서 뺀다.
    set_touched_scenario = {*map_scenario, *(scenario for reach in list_reach for scenario in reach.list_scenario)}
    output.detail(f"[Changed] {base}...HEAD: 바뀐 파일 {len(list_changed)} · 단위: {unit_selection.describe()} · 시나리오 {len(map_scenario)}(닿음 {len(map_reached)}) · "
          f"에디터 파일 {len(list_editor_file)}")
    if not map_folder and not map_scenario and not list_editor_file:
        records.write_pending([])
        records.write_passed(accumulate_passed(carried_passed, sha, set(), set_touched_scenario, [], [], {}, {}))
        output.result(f"CHANGED_OK={sha}")
        return ExitCode.PASSED
    # ctest 항목도 이 빌드가 정한다(구성이 CMake 파일의 바뀜을 다시 읽는다). 묶음 검증은 앞 단계가 이미 지어 몇 초다.
    try:
        require_preset_build(preset, cwd=project_root)
        list_item = list_evaluated_items(read_ctest_items(build_dir))
    except CommandError as problem:
        output.problem(problem.problem)
        output.result("CHANGED_FAILED")
        return ExitCode.FAILURE
    out_folder = build_dir / (PERIODIC_OUTPUT if every_scenario else CHANGED_OUTPUT)
    shutil.rmtree(out_folder, ignore_errors=True)
    out_folder.mkdir(parents=True)
    find_branch = _make_find_branch(project_root, base)
    list_unit_run = make_unit_runs(list_item, map_folder, out_folder)
    list_quarantine, list_quarantine_problem = read_quarantine(project_root, datetime.date.today())
    if list_quarantine_problem:
        records.append_failures(VerifyFailure.from_quarantine_problems(CHANGED_STAGE, list_quarantine_problem))
        output.result("CHANGED_FAILED")
        return ExitCode.FAILURE
    rerun_command = f"py -3 -m Scripts verify-history changed --preset {preset}"
    scenario_type = "every-backend" if every_scenario else "scenario"
    map_quarantine = {entry.test: entry for entry in list_quarantine}
    map_net = {scenario: item.test_name for item in read_net_items() for scenario in item.scenarios}

    def is_in_chain(passed_sha: str) -> bool:
        """통과한 커밋이 이번 범위 기준의 자손이고 HEAD 의 조상인가."""
        return all(run_git(["merge-base", "--is-ancestor", older, newer], cwd=project_root).return_code == 0 for older, newer in ((base, passed_sha), (passed_sha, sha)))

    passed_items = PassedItems(project_root, build_dir / "Bin", full=full, sha=sha, is_in_chain=is_in_chain)
    set_since = set(list_since or ())
    set_recent = {scenario for scenario, list_file in map_scenario.items() if any(changed.path in set_since for changed in list_file)}

    def is_passed(item_input: ItemInput) -> bool:
        """앞에서 통과해 다시 돌지 않나. 진 실행을 이을 때는 앞 실행 뒤 바뀐 것이 닿지 않는 시나리오를 빌드가 바뀌어도 잇는다(`item_inputs` 의 carry)."""
        carry = resume is not None and item_input.scenarios is not None and set_recent.isdisjoint(item_input.scenarios)
        return passed_items.is_passed(item_input, carry=carry)

    map_item = {item.name: item for item in list_item}
    map_session = list_session_scenarios(list_item, map_net)
    list_same_scenario = [scenario for scenario in map_scenario
                      if (item := _find_chain_item(list_item, scenario)) is not None and not item.evaluated_by_output and item.name not in map_quarantine
                      and is_passed(_make_scenario_input(scenario_type, item, scenario))]
    map_left_scenario = {scenario: list_file for scenario, list_file in map_scenario.items() if scenario not in set(list_same_scenario)}
    batch_size = int(read_verify_number("_changedScenarioBatch", project_root))
    set_quarantined = {scenario for name in map_quarantine if name in map_item
                       for scenario in [*(read_value(map_item[name].command, "scenario") or "").split(","), *map_session.get(name, ())]}   # gpu-release 도 `-E` 로 뺀다
    map_text = {scenario: (project_root / make_source_disk_path(scenario)).read_text(encoding="utf-8") for scenario in map_left_scenario if scenario in set_gpu_scenario}
    set_unrecorded = set(find_unrecorded_goldens(project_root, map_text, list_tracked_files(project_root, GOLDEN_ROOT) if map_text else ()))
    set_deferred = _select_deferred(set(map_left_scenario), set_gpu_scenario, set_quarantined | set_unrecorded, batch_size)
    if set_deferred:
        output.detail(f"[Changed] 시나리오 {len(set_deferred)} 개는 이어 도는 gpu-release 가 돈다 - 여기서는 나머지 {len(map_left_scenario) - len(set_deferred)} 개"
              f"(골든을 처음 쓰는 것 {len(set_unrecorded)})와 단위 · 결정성만 돈다")
    map_left_scenario = {scenario: list_file for scenario, list_file in map_left_scenario.items() if scenario not in set_deferred}
    list_scenario_run, list_batch, list_row = make_scenario_runs(list_item, map_left_scenario, build_dir, out_folder, find_branch, map_quarantine, map_net,
                                                          _read_manual_scenarios(project_root), batch_size,
                                                          full or every_scenario)
    if every_scenario:
        list_batch = order_periodic_batches(list_batch, set_recent_scenario, sha)
    records.append_failures(make_row_failures(list_row, "", rerun_command))   # 띄울 항목이 없는 시나리오(NotRun)
    set_unstarted = {row.item for row in list_row if row.category}
    editor_unit_run = make_editor_unit_run(list_item, list_editor_file, out_folder)
    if editor_unit_run is not None:
        list_unit_run.append(editor_unit_run)   # 단위와 함께 — 시나리오 읽기 오류 · 없는 이름을 시나리오보다 먼저 알린다
    set_selected_test = {run.whole_test for run in [*list_unit_run, *list_scenario_run] if run.whole_test}
    list_same_run = [run for run in [*list_unit_run, *list_scenario_run] if is_passed(_make_run_input(run, map_item, map_session))]
    list_unit_run = [run for run in list_unit_run if run not in list_same_run]
    list_scenario_run = [run for run in list_scenario_run if run not in list_same_run]
    list_new_scenario = _select_new_scenario_runs(list_item, map_scenario, project_root, map_quarantine)
    determinism_runs = [_make_determinism_run(item, scenario, build_dir, out_folder) for scenario, item in list_new_scenario
                        if not is_passed(_make_scenario_input("determinism", item, scenario))]
    if list_same_scenario or list_same_run or len(determinism_runs) < len(list_new_scenario):
        output.detail(f"[Changed] 입력이 같은 앞 실행에서 통과해 건너뛴다: 시나리오 {len(list_same_scenario)} · 단위와 ctest 항목 {len(list_same_run)} · "
              f"결정성 {len(list_new_scenario) - len(determinism_runs)} (모두 돌려면 --full)")
    list_row += [ChangedRow(name, _describe_change(list_file), "", "통과 — 입력이 같은 앞 실행", find_branch(list_file[0].path))
                 for name, list_file in [*((scenario, map_scenario[scenario]) for scenario in list_same_scenario), *((run.item, run.files) for run in list_same_run)]]
    list_row += [ChangedRow(scenario, _describe_change(map_scenario[scenario]), "", "gpu-release 가 돈다", find_branch(map_scenario[scenario][0].path)) for scenario in sorted(set_deferred)]
    return ChangedPlan(records, preset, rerun_command, entered_at, find_branch, passed_items, carried_passed, map_changed_file, map_scenario,
                       set_touched_scenario, map_item, map_session, scenario_type, list_unit_run, list_scenario_run, list_batch, determinism_runs, set_selected_test,
                       list_same_scenario, [run.whole_test for run in list_same_run if run.whole_test], set_unstarted, list_row)


def _run_plan(plan: ChangedPlan) -> int:
    """고른 것을 돌고 표 · 끝 줄을 찍는다."""
    project_root, build_dir = plan.records.project_root, plan.records.build_dir
    progress = ChangedProgress(plan)

    def execute(run: ChangedRun) -> None:
        if progress.is_stopped(run.item):
            return
        progress.print_run_line(run.item, " ".join(run.command))
        before = plan.passed_items.snapshot
        run.result = run_process(run.command, cwd=Path(run.working_directory or build_dir), timeout_seconds=run.timeout_seconds)
        if any(run is unit for unit in plan.list_unit_run):
            progress.record_rows(run, before, read_unit_rows(run, plan.map_changed_file, plan.find_branch), run.output.with_suffix(".log"), run.command)
        else:
            progress.record_rows(run, before, _read_ctest_rows(run, plan.find_branch), run.output, run.command)

    def run_batch(batch: ScenarioBatch) -> None:
        batch.result = run_process(batch.command, cwd=Path(batch.item.working_directory or build_dir), timeout_seconds=batch.timeout_seconds)
        batch.list_retry = make_retry_batches(batch)
        for retry in batch.list_retry:
            output.detail(format_progress_line("Changed 다시 돌기", f"run {retry.folder.name} ({len(retry.list_stage)} 시나리오): {' '.join(retry.command)}"))
            run_batch(retry)

    def execute_batch(batch: ScenarioBatch) -> None:
        if progress.is_stopped(batch.folder.name):
            return
        progress.print_run_line(f"{batch.folder.name} ({len(batch.list_stage)} 시나리오)", " ".join(batch.command))
        before = plan.passed_items.snapshot
        run_batch(batch)
        progress.record_rows(batch, before, read_batch_rows(batch, plan.find_branch), batch.folder / "parent.log", batch.command)

    def execute_determinism(run: DeterminismRun) -> None:
        name = f"{run.scenario} (결정성)"
        if progress.is_stopped(name):
            return
        progress.print_run_line(name, f"{DETERMINISM_BACKEND}{f' — {run.note}' if run.note else ''}")
        before = plan.passed_items.snapshot
        progress.record_determinism_row(run, before, _run_new_scenario_determinism(run, plan.map_scenario[run.scenario], build_dir, plan.find_branch))

    list_phase = [("고르기 · 빌드 확인", time.monotonic() - plan.entered_at)]   # (갈래, 걸린 초) — 어디서 시간이 드는지 끝에 한 줄로 찍는다

    def run_phase(name: str, run: Callable[[], object]) -> None:
        phase_started = time.monotonic()
        run()
        list_phase.append((name, time.monotonic() - phase_started))

    slot_count = count_memory_jobs(plan.preset, int(read_verify_number("_ctestJobs", project_root)), project_root)
    output.detail(f"[Changed] 동시 슬롯 {slot_count}(_ctestJobs 와 남은 커밋 메모리 가운데 작은 쪽)")
    # gpu-release 의 `ctest -j` 처럼 단위와 시나리오가 같은 슬롯에서 겹친다. 단위를 앞에 둬 먼저 뜬다 — 읽기 오류 · 없는 이름이 시나리오보다 먼저 나온다.
    run_phase("단위와 시나리오", lambda: run_in_slots([*plan.list_unit_run, *plan.list_batch, *plan.list_scenario_run],
                                               lambda job: job.item if isinstance(job, ScenarioBatch) else job.ctest_item,
                                               slot_count, lambda job: execute_batch(job) if isinstance(job, ScenarioBatch) else execute(job)))
    # 결정성은 묶음이 모두 끝난 뒤에 같은 슬롯 안에서 겹쳐 돈다. 묶음도 같은 시나리오의 산출물 폴더를 만들어, 함께 돌면 결정성 실행의 폴더를 가릴 수 없다.
    run_phase("결정성", lambda: run_in_slots(plan.determinism_runs, lambda run: run.item, slot_count, execute_determinism))
    output.detail("[Changed] 걸린 시간: " + " · ".join(f"{name} {format_duration(seconds)}" for name, seconds in list_phase))
    list_row = list(plan.list_row)
    for key in [*plan.list_unit_run, *plan.list_batch, *plan.list_scenario_run, *plan.determinism_runs]:
        list_row += progress.map_run_row.get(id(key), [])
    if progress.list_unstarted_name:
        output.step(f"[Changed] 진 실행이 {progress.failed_count} 개라 남은 {len(progress.list_unstarted_name)} 개는 띄우지 않았다 — 고친 뒤 다시 돌면 이어 돈다")
    *list_table, summary = format_changed_summary(list_row)
    for line in list_table:
        output.detail(line)
    output.add_summary(summary)
    list_recorded = list_new_references(run_git_or_raise(["status", "--porcelain", "--untracked-files=all", "--", TEST_FOLDER], cwd=project_root))
    if list_recorded:
        for path in list_recorded:
            output.problem(Problem("처음 쓴 기준 파일이다 — 커밋돼 있어야 통과한다", path, fix="그림 · 글을 보고 커밋한 뒤 `preflight.sh --from changed` 로 기록 없이 통과시킨다"))
    final = decide_changed(list_row, list_recorded, plan.records.sha)
    list_pending, passed = progress.save()
    # 처음 쓴 기준 파일은 커밋하면 바뀐 파일로 든다 — 그 시나리오 · 케이스를 다음 실행이 고른다
    plan.records.write_pending([] if final.startswith("CHANGED_OK=") else [*list_pending, *list_recorded])
    if plan.records.is_written:
        output.detail(f"[Changed] 통째로 통과한 ctest 항목 {len(passed['tests'])} 개 · 체인 단계 {len(passed['scenarios'])} 개(이어 받은 앞 실행 몫 포함) - "
              f"같은 sha 의 gpu-release 가 뺀다({PASSED_TESTS_FILE.as_posix()})")
    output.result(final)
    return ExitCode.PASSED if final.startswith("CHANGED_OK=") else ExitCode.FAILURE


def run_changed(project_root: Path, preset: str, base: str, *, full: bool = False, every_scenario: bool = False,
                set_gpu_scenario: AbstractSet[str] = frozenset()) -> int:
    """@p set_gpu_scenario 는 이 실행 뒤에 이어 도는 gpu-release 가 돌 시나리오다(`_select_deferred`). 비면 고른 것을 모두 여기서 돈다."""
    plan = _select_plan(project_root, preset, base, full=full, every_scenario=every_scenario, set_gpu_scenario=set_gpu_scenario)
    return plan if isinstance(plan, ExitCode) else _run_plan(plan)
