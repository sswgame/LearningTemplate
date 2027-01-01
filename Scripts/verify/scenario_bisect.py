"""
Scripts/verify/scenario_bisect.py

시나리오 체인 실행의 보고 읽기 · 진 단계 고르기 · 앞 단계 이분 탐색 — Windows(`scenario-bisect`) · Linux(`linux-verify`) · 결정성 검사가 함께 쓴다.
골든 여유 · 골든 수 · 진행 목록처럼 체인을 돌리지 않는 보고도 여기다.

시나리오 하나가 앞서 무엇이 돌았든 같은 사진을 내는지 본다 — 혼자 · 앞 단계 하나 · 두 번 이어 돌려 찍은 사진을 바이트로 견준다.

  py -3 -m Scripts scenario-bisect <체인> <단계> --determinism [--backend dx12] [--preset Ninja-Release]

골든 비교는 상한(`Config/Dev/DevConfig.json:_goldenImage`) 안의 차이를 통과시키므로, 로딩 길이 · 핸들 번호 · 앞 단계에 달린 값은 우연히 상한을 넘는 날에야 보인다
(wild_west_mount 의 먼 캐릭터 갱신 시점이 그랬다). 같은 백엔드 · 같은 프로세스 모양의 사진은 바이트까지 같아야 한다. 묶음 검증의 changed 단계는 새 시나리오에 이것을 쓴다.

체인에서만 지는 단계의 범인(앞 단계)을 이분 탐색한다 — Windows · Linux 공용(py -3 -m Scripts scenario-bisect <체인> <단계> [옵션]).

체인을 처음부터 다시 돌리지 않고, 진 단계 앞의 단계들 중 뒤쪽 구간만 붙여 부분 체인을 돌려 가며 "어느 단계부터 붙이면 지는가" 를 찾는다.
단계 목록 · 나머지 인자(편집기 체인의 `-EnableEditor` 등)는 `Scenario.<체인>` 의 ctest 명령에서 그대로 가져오고(`common/AppArguments`) `-scenario=` 만 바꾼다 —
단계 이름은 시나리오 파일의 `name` 속성이고, 판정은 로그 문구가 아니라 실행마다 비운 보고 폴더(`build/<프리셋>/Bin/Automation/Culprit/run<N>` 에
`-scenario-report=<폴더>/report.json` — 체인 단계마다 `report[.<백엔드>].<단계>.json`)의 JSON `result` 다. 보고가 없는 단계(크래시 · 행)는 짐이다.

  py -3 -m Scripts scenario-bisect empty surface_footprint                      # Ninja-Debug, dx12, 무인
  py -3 -m Scripts scenario-bisect editor focus_loss --preset Ninja-Release --show
  py -3 -m Scripts scenario-bisect hub.shooter3d --rerun-failed --preset Ninja-Release   # 마지막 체인에서 진 단계: 혼자 → 앞을 붙여 → 이분 탐색
  py -3 -m Scripts scenario-bisect hub.shooter3d --from-stage shooter_3d_enemy_death --backend vk     # 그 단계부터 끝까지만
  py -3 -m Scripts scenario-bisect hub.shooter3d --advances                              # 진행(AdvanceSimulation) 목록(condition · photo · other, render)
  py -3 -m Scripts scenario-bisect hub wild_west_mount --determinism --preset Ninja-Release   # 혼자 · 앞 단계 하나 · 두 번 이어 돌린 사진을 바이트로 견준다
  py -3 -m Scripts scenario-bisect --golden-margins [보고 폴더…]                # 흔들리는 골든: 보고의 goldenSamples[] 를 모아 골든별 최대 · 여유

Linux 는 `linux_verify.py bisect` 가 같은 함수(`bisect_stages`)를 자기 실행기(Xvfb · lavapipe)로 부른다.
"""

from __future__ import annotations

import argparse
import datetime
from pathlib import Path
import pathlib
import re
import shutil
import sqlite3
import sys
from typing import Callable, Sequence, Iterable, NamedTuple

from common.command_output import output
from common.project_constants import DIR_AUTOMATION, DEBUG_PRESET
from common.config_file import read_json
from common.key_tables import ReportKey, read_script_time_limit
from common.git import list_changed_files, read_head_commit
from common.content_layout import make_scenario_path, read_scenario_name_text
from common.project_paths import get_bin_dir, get_project_root, get_build_dir
from common.app_run import PASSED_RESULTS, is_split_chain, to_stage_report
from verify.verify_record import DEFAULT_DATABASE, PARENT_REPORT_NAME, find_report_commits, ingest, open_database, read_parent_report, read_reports
from common.file_store import file_sha256
from common import app_run
from common.run_process import run_process
from common.script_command import Command, ScriptContext, require_preset_build


# ------------------------------------------------------------------------------
# 체인 실행의 보고 읽기 · 진 단계 고르기 · 이분 탐색
# ------------------------------------------------------------------------------
REPO = get_project_root()


def _record_rerun(run_dir: pathlib.Path) -> None:
    """다시 돌린 보고를 이력에 `rerun` 으로 넣는다 — 흔들림 판정(`verify-history flaky`)은 검증 실행만 본다. 같은 보고는 다시 들어가지 않아
    다음 검증의 ingest 가 이것을 검증 실행으로 덮지 못한다."""
    ingest(open_database(REPO / DEFAULT_DATABASE), read_reports([run_dir]), read_head_commit(REPO), 'rerun')


def resolve_target(names: dict[int, str], target: str) -> tuple[int, str]:
    """@p target 은 전체 이름(`game.outdoor.surface_footprint`)이나 끝 조각(`surface_footprint`)."""
    matches = _match_target(names, target)
    if len(matches) != 1:
        sys.exit(f'단계 {target!r} 를 체인 목록에서 {"찾지 못했다" if not matches else "하나로 정하지 못했다: " + ", ".join(n for _, n in matches)}')
    return matches[0]


def _match_target(names: dict[int, str], target: str) -> list[tuple[int, str]]:
    """@p target 에 맞는 (번호, 이름)들. 전체 이름이나 끝 조각이 같은 것이다."""
    return sorted({(index, name) for index, name in names.items() if name == target or name.endswith('.' + target)})


def choose_split_chain_stages(backend_order: list[str], chain_paths: list[str], target: str, determinism: bool,
                              read_name: Callable[[str], str] | None = None) -> tuple[list[str], str]:
    """나눠 주는 체인(`-scenario-backend-split`)에서 돌릴 단계 순서와 출력에 적을 말. 순서의 정본은 그 백엔드의 체인 로그(@p backend_order)다.
    대상이 로그에 없고 ctest 명령(@p chain_paths)에만 있으면 로그가 그 시나리오보다 오래됐거나 다른 백엔드 몫이다. 이웃 단계는 짐작하지 않으므로
    결정성 판정(@p determinism)은 대상 하나만 넘겨 혼자 · 두 번 이어만 돌고, 이분 탐색은 앞 단계를 몰라 멈춘다."""
    read_name = read_name or read_scenario_name
    # 로그가 옛 Content 의 경로(옮기거나 지운 시나리오)를 적었으면 지금 단계 목록에 있는 것만 순서로 쓴다 — 없는 파일의 이름은 읽을 수 없다.
    set_chain_path = set(chain_paths)
    backend_order = [path for path in backend_order if path in set_chain_path]
    if _match_target({index: read_name(path) for index, path in enumerate(backend_order)}, target):
        return backend_order, ''
    matches = _match_target({index: read_name(path) for index, path in enumerate(chain_paths)}, target)
    if len(matches) != 1:
        return backend_order, ''   # 어디에도 없거나 여럿이면 resolve_target 이 까닭을 내고 멈춘다
    name, path = matches[0][1], chain_paths[matches[0][0]]
    missing = f'{name} 이 백엔드 체인 로그에 없다(ctest 단계 목록에는 있다. 로그가 이 시나리오보다 오래됐거나 다른 백엔드 몫이다)'
    if not determinism:
        sys.exit(f'{missing}. 그 백엔드로 체인을 다시 돌려 실제 순서를 남긴 뒤 찾는다')
    return [path], f'{missing}. ctest 단계 목록의 {path} 하나로 혼자 · 두 번 이어만 돈다(앞 단계는 짐작하지 않는다)'



def find_first_bad_step(before: Sequence[str], fails: Callable[[list[str]], bool]) -> int | None:
    """@p before (진 단계 앞의 단계들) 중 범인의 순번. @p fails(앞 단계 묶음) 는 그 묶음 + 진 단계를 돌려 졌는지 돌려준다.

    before[low:] 는 지고 before[high:] 는 통과하는 경계를 좁힌다. 앞 단계 전부를 붙여도 지지 않으면 None(재현 안 됨).
    """
    if not fails(list(before)):
        return None
    low, high = 0, len(before)
    while high - low > 1:
        middle = (low + high) // 2
        if fails(list(before[middle:])):
            low = middle
        else:
            high = middle
    return low


def minimize_stages(stages: Sequence[str], fails: Callable[[list[str]], bool]) -> list[str]:
    """지는 앞 단계 묶음 @p stages 에서 빼도 여전히 지는 단계를 하나씩 버려 남은 묶음을 돌려준다(첫 단계인 시작 단계는 남긴다).

    시작 단계 하나만으로는 지지 않을 때(뒤 단계와 함께 상태를 만든다) 쓴다. 단계마다 한 번 돈다.
    결함이 확률로 나오면(같은 묶음이 실행마다 갈린다) 결과가 수렴하지 않는다 — 그때는 묶음이 아니라 쌓인 상태 · 타이밍을 본다.
    """
    kept = list(stages)
    index = 1
    while index < len(kept):
        candidate = kept[:index] + kept[index + 1:]
        if fails(candidate):
            kept = candidate
        else:
            index += 1
    return kept


def bisect_stages(before: Sequence[str], fails: Callable[[list[str]], bool]) -> int:
    """체인에서만 지는 단계의 앞 단계 @p before 에서 범인을 찾고, 시작 단계 혼자 붙여도 지는지, 아니면 지는 최소 묶음을 낸다.
    Windows(`scenario-bisect`)와 Linux(`linux_verify.py bisect`)가 자기 실행기(@p fails)로 부른다. 재현되지 않으면 1."""
    first_bad = find_first_bad_step(before, fails)
    if first_bad is None:
        output.data('재현 안 됨 — 단독으로 지는지(단계만 -scenario= 로) · 다른 백엔드 · 체인 밖 상태를 본다')
        return 1
    output.data(f"시작 단계: {before[first_bad]}")
    output.data('단독 쌍으로도 지는가(아니면 뒤 단계들과 함께 만드는 상태다):')
    if fails([before[first_bad]]):
        return 0
    output.data('뒤 단계와 함께 만드는 상태다. 빼도 지는 단계를 하나씩 버린다:')
    output.data(f"지는 최소 묶음: {', '.join(minimize_stages(before[first_bad:], fails))}")
    return 0


def read_backend_chain_order(log_text: str) -> list[str]:
    """백엔드 체인 로그(`Scenario.<체인>.<백엔드>.log`)가 실제로 돈 단계 순서 — 시나리오를 백엔드에 나눠 주는 체인(`-scenario-backend-split`)은
    백엔드마다 ctest 명령의 일부만 돈다. 로그의 `loaded from <경로>` 줄이 그 순서다(같은 경로가 다시 나오면 처음 것만)."""
    list_path: list[str] = []
    for match in re.finditer(r'loaded from (\S+\.scenario\.xml)', log_text):
        if match.group(1) not in list_path:
            list_path.append(match.group(1))
    return list_path


def read_scenario_name(path: str) -> str:
    """시나리오 에셋 id(`dev/<도메인>/automation/<폴더>/<이름>.scenario.xml`)의 `name` 속성. 없으면 멈춘다(체인 목록이 지금 Content 와 다르다)."""
    name = read_scenario_name_text((REPO / make_scenario_path(path)).read_text(encoding='utf-8'))
    if name is None:
        sys.exit(f'{path}: <Scenario name="…"> 이 없다')
    return name


def make_run_report_folder(build_dir: pathlib.Path, run_number: int) -> pathlib.Path:
    """부분 체인 실행 하나의 보고 폴더(`build/<프리셋>/Bin/Automation/Culprit/run<N>`) — 실행마다 새로 비워, 앞 실행의 보고를 다음 판정이 읽지 않는다."""
    run_dir = build_dir / 'Bin' / DIR_AUTOMATION / 'Culprit' / f'run{run_number}'
    shutil.rmtree(run_dir, ignore_errors=True)
    run_dir.mkdir(parents=True)
    return run_dir


def describe_result(report: dict) -> str:
    """편 단계 보고 하나의 판정 한 줄: 진 판정은 `<failureType> - <reason>`, 아니면 `result - reason`(까닭이 없으면 결과 이름)."""
    reason = report.get(ReportKey.reason, '')
    if report.get(ReportKey.failureType):
        return f"{report[ReportKey.failureType]} - {reason}"
    return f"{report.get(ReportKey.result, '?')} - {reason}" if reason else str(report.get(ReportKey.result, '?'))


def describe_stage_failures(list_report: Sequence[dict], stage_name: str) -> str:
    """그 단계 보고들의 판정 한 줄(진 것만, 보고가 없으면 그 사실) — 진 단계 줄에 붙인다."""
    lines = [describe_result(report) for report in list_report if report.get(ReportKey.name) == stage_name and report.get(ReportKey.result) not in PASSED_RESULTS]
    if not any(report.get(ReportKey.name) == stage_name for report in list_report):
        return '보고 없음(크래시 · 행 — 자식 로그를 본다)'
    return '; '.join(dict.fromkeys(lines))


def stage_failed_in_reports(list_report: Sequence[dict], stage_name: str) -> bool:
    """그 단계의 보고가 통과 · 건너뜀이 아니면 짐. 보고가 없으면(크래시 · 행으로 못 씀) 짐이다 — 통과로 치지 않는다."""
    list_result = [report[ReportKey.result] for report in list_report if report[ReportKey.name] == stage_name]
    return not list_result or any(result not in PASSED_RESULTS for result in list_result)


def describe_stage_skip(list_report: Sequence[dict], stage_name: str) -> str:
    """그 단계 보고가 모두 건너뜀이면 그 까닭(중복 없이 `; ` 로 이음), 하나라도 돌았거나 보고가 없으면 빈 글."""
    list_stage = [report for report in list_report if report.get(ReportKey.name) == stage_name]
    if not list_stage or any(report.get(ReportKey.result) != 'Skipped' for report in list_stage):
        return ''
    return '; '.join(dict.fromkeys(str(report.get(ReportKey.reason) or 'Skipped') for report in list_stage))


# ------------------------------------------------------------------------------
# 진 단계 다시 돌기(--rerun-failed) · 단계부터 끝까지(--from-stage) · 진행 목록(--advances)
# ------------------------------------------------------------------------------

def find_latest_per_backend_folder(automation_dir: pathlib.Path, stage_names: set[str], chain_log: pathlib.Path) -> pathlib.Path | None:
    """마지막 체인 실행의 백엔드 보고 폴더. `-scenario-report` 없는 체인은 `<Automation>/<시나리오>/per-backend-<pid>/` 에
    부모 보고(`parent.json`)와 단계 보고를 남긴다(AutomationPerBackend. 폴더 이름의 시나리오는 나눠 주는 체인이면 첫 단계가 아니다).
    체인 로그(`Scenario.<체인>.log`)보다 늦지 않고 부모 보고의 단계가 모두 이 체인의 것인 폴더 중 가장 새것. 없으면 None(부모 보고 없는 옛 폴더도 고르지 않는다).
    체인 뒤에 혼자 다시 돌린 실행은 로그보다 늦어 빠지고, 앞선 실행은 체인 폴더보다 오래돼 고르지 않는다."""
    latest_mtime = chain_log.stat().st_mtime + 5.0 if chain_log.is_file() else float('inf')   # 체인 로그는 자식 보고 뒤에 닫힌다. 몇 초 여유
    candidates = sorted((path for path in automation_dir.glob('*/per-backend-*') if (path / PARENT_REPORT_NAME).is_file() and path.stat().st_mtime <= latest_mtime),
                        key=lambda path: path.stat().st_mtime, reverse=True)
    for folder in candidates:
        names = [stage.name for run in read_parent_report(folder / PARENT_REPORT_NAME) for stage in run.stages]
        if names and all(name in stage_names for name in names):
            return folder
    return None


def read_chain_failures(parent_path: pathlib.Path) -> tuple[list[tuple[str, str]], list[dict]]:
    """부모 보고가 띄운 실행에서 진 (백엔드, 단계)와 읽은 보고. 백엔드마다 돌았어야 할 단계는 부모가 자식에게 맡긴 목록(나눠 주는 체인이면 그 몫)이고,
    건너뛴 백엔드(13 · 77)는 맡은 단계가 돌지 않아도 지지 않는다. Windows(`scenario-bisect --rerun-failed`)와 Linux(`linux_verify.py rerun`)가 함께 쓴다."""
    list_run = [run for run in read_parent_report(parent_path) if not run.is_skipped()]
    expected = {run.backend: [stage.name for stage in run.stages] for run in list_run}
    list_report = [(run.backend, stage.report) for run in list_run for stage in run.stages if stage.report is not None]
    return select_failed_stages(expected, list_report), [report for _, report in list_report]


def select_failed_stages(expected_by_backend: dict[str, list[str]], list_report: Sequence[tuple[str, dict]]) -> list[tuple[str, str]]:
    """백엔드마다 돌았어야 할 단계 중 진 것(통과 · 건너뜀이 아니거나 보고가 없는 것 — 크래시 · 행)을 (백엔드, 단계) 체인 순서로 돌려준다."""
    failed = []
    for backend, list_stage in expected_by_backend.items():
        reports = [report for report_backend, report in list_report if report_backend == backend]
        for stage in list_stage:
            if stage_failed_in_reports(reports, stage):
                failed.append((backend, stage))
    return failed


StageRunner = Callable[[list[str], str, str], bool]   # (돌릴 단계 경로들, 판정할 단계 이름, 백엔드) → 졌는가


def describe_code_change(list_report: Sequence[dict], project_root: pathlib.Path, connection: sqlite3.Connection | None = None) -> str | None:
    """
    체인 보고(@p list_report)가 돈 뒤 코드가 바뀌었으면 그 까닭, 같은 코드면 None. 보고의 커밋은 이력(@p connection — 묶음 검증이 붙인 것)에서, 없으면 그 시각의 HEAD(reflog)에서
    읽어 지금 HEAD 와 견준다. 커밋이 같아도 보고 뒤에 고친 추적 파일이 있으면 바뀐 것이다(지금 빌드는 그 파일을 담는다).
    """
    if not list_report:
        return None   # 모든 백엔드가 건너뛰어 견줄 보고 시각이 없다
    started_ms = min(int(report[ReportKey.startedAtUnixMs]) for report in list_report)
    head = read_head_commit(project_root)
    started_at = datetime.datetime.fromtimestamp(started_ms / 1000, datetime.timezone.utc).strftime('%Y-%m-%d %H:%M:%S +0000')
    commits = (find_report_commits(connection, list_report) if connection is not None else set()) or {read_head_commit(project_root, f'HEAD@{{{started_at}}}')}
    if commits != {head}:
        return f'보고는 {", ".join(sorted(commit[:10] for commit in commits))}, 지금은 {head[:10]}'
    for relative in list_changed_files(project_root, 'HEAD'):
        path = project_root / relative
        if not path.exists() or path.stat().st_mtime * 1000 > started_ms:
            return f'보고 뒤에 고친 파일이 있다({relative})'
    return None


def retry_failed_stages(paths: list[str], failed: Sequence[tuple[str, str]], run: StageRunner, code_change: str | None) -> int:
    """진 단계마다: 혼자 돌려 지면 "단독으로 진다", 통과하면 "체인에서만 진다" — 앞 단계를 모두 붙여 다시 돌리고, 지면 이분 탐색으로 넘어간다.
    보고 뒤에 코드가 바뀌었으면(@p code_change, `describe_code_change`) 혼자 통과한 단계는 고쳐졌을 수 있으므로 앞 단계를 붙이지 않는다(고친 뒤 확인이 단계마다 앞 160 여 개를 다시 돌았다).
    Windows(`main`)와 Linux(`linux_verify.py rerun`)가 자기 실행기(@p run)로 같은 함수를 부른다. 진 단계가 하나라도 남으면 1."""
    names = [read_scenario_name(path) for path in paths]
    still_failing = 0
    for backend, stage in failed:
        index = names.index(stage)
        if run([paths[index]], stage, backend):
            output.data(f'{backend} {stage}: 단독으로 진다 — scenario-debug 의 단독 재현으로 본다')
            still_failing += 1
            continue
        if code_change is not None:
            output.data(f'{backend} {stage}: 고쳤을 수 있다 — 혼자 통과({code_change}). 체인에서만 지는지는 체인을 다시 돌려 본다')
            continue
        output.data(f'{backend} {stage}: 체인에서만 진다 — 앞 {index} 단계를 붙여 다시 돈다')
        # 앞 단계 전부를 붙인 실행은 이분 탐색의 첫 걸음이 한다 — 따로 돌리면 가장 긴 묶음을 두 번 돈다
        first_bad = find_first_bad_step(paths[:index], lambda prefix: run(prefix + [paths[index]], stage, backend))
        if first_bad is None:
            output.data(f'{backend} {stage}: 앞 단계를 붙여도 통과 — 흔들림(같은 체인을 한 번 더 돌려 확인한다)')
            continue
        still_failing += 1
        output.data(f'{backend} {stage}: 시작 단계 {paths[first_bad]}')
    return 1 if still_failing else 0


WAIT_PHOTO_STEPS = frozenset({'Screenshot', 'ExpectImage', 'ExpectImagesDiffer', 'CaptureEditorUI'})
STEP_TAG = re.compile(r'<!--.*?-->|<([A-Za-z]\w*)\b([^>]*)>', re.S)


def list_advance_steps(scenario_text: str) -> list[dict]:
    """시나리오 글의 진행(`<AdvanceSimulation frames="N" [render="true"]/>`)마다 프레임 수 · render · 다음 단계 종류 · 분류를 낸다.
    분류: condition(바로 뒤가 `<Expect watch>`. 조건 대기로 바꿀 후보이거나 "아무 일도 안 일어난다" 확인), judged(condition 인데 같은 줄 주석이 까닭을 적었다 —
    "시간이 내용" 처럼 이미 따져 남긴 진행), photo(바로 뒤가 사진, 사진 앞 진행 시간), other.
    render 는 모든 프레임을 그리는 진행이다(측정 창 · 비교 기준) — 그리는 비용이 그대로 든다."""
    tokens = list(STEP_TAG.finditer(scenario_text))
    steps = [(match.group(1), match.group(2), position) for position, match in enumerate(tokens) if match.group(1) and match.group(1) != 'Scenario']
    rows = []
    for index, (tag, attributes, position) in enumerate(steps):
        frames = re.search(r'\bframes="(\d+)"', attributes)
        if tag != 'AdvanceSimulation' or frames is None:
            continue
        next_tag, next_attributes, _ = steps[index + 1] if index + 1 < len(steps) else ('-', '', 0)
        category = 'condition' if next_tag == 'Expect' and re.search(r'\bwatch=', next_attributes) else ('photo' if next_tag in WAIT_PHOTO_STEPS else 'other')
        following = tokens[position + 1] if position + 1 < len(tokens) else None
        if category == 'condition' and following is not None and following.group(1) is None and '\n' not in scenario_text[tokens[position].end():following.start()]:
            category = 'judged'
        rows.append({'frames': int(frames.group(1)), 'render': re.search(r'\brender="true"', attributes) is not None, 'next': next_tag, 'type': category})
    return rows


def _print_advance_steps(paths: list[str]) -> int:
    """체인의 진행 목록과 분류별 프레임 합 — 조건 대기로 바꿀 후보(condition) · 사진 앞 진행 시간(photo) · 모두 그리는 진행(render)을 가른다."""
    totals: dict[str, int] = {}
    for path in paths:
        for row in list_advance_steps((REPO / make_scenario_path(path)).read_text(encoding='utf-8')):
            category = row['type'] + (' render' if row['render'] else '')
            totals[category] = totals.get(category, 0) + row['frames']
            output.data(f'{category:16s} {row["frames"]:5d}  → {row["next"]:18s} {path}')
    output.data(f"프레임 합: {', '.join((f'{category} {frames}' for category, frames in sorted(totals.items()))) or '없음'}")
    return 0


GOLDEN_AXES = ((ReportKey.differingFraction, ReportKey.maxDifferingFraction), (ReportKey.meanDistance, ReportKey.maxMeanDistance),
               (ReportKey.largestDeepRegionPixels, ReportKey.maxDeepRegionPixels))


def summarize_golden_margins(list_report: Sequence[dict]) -> list[dict]:
    """보고들(`goldenSamples[]`)을 골든마다 모아 축마다 최대값 · 상한 · 여유(상한 / 최대값, 최대가 0 이면 inf)를 낸다. 여유가 작은 골든부터.

    흔들리는 골든을 고칠 때 보는 표다 — 같은 골든을 여러 번 돌린 보고(체인 여러 번 · 백엔드마다)를 넣으면 실행 사이 흔들림이 최대값에 드러난다.
    """
    by_golden: dict[str, dict] = {}
    for report in list_report:
        for sample in report.get(ReportKey.goldenSamples, []):
            row = by_golden.setdefault(sample[ReportKey.golden], {ReportKey.golden: sample[ReportKey.golden], 'runs': 0})
            row['runs'] += 1
            for value_key, limit_key in GOLDEN_AXES:
                row[value_key] = max(row.get(value_key, 0), sample[value_key])
                row[limit_key] = sample[limit_key]   # 상한은 실행마다 같다(정책 · 단계 속성) — 마지막 것을 쓴다
    for row in by_golden.values():
        row['margin'] = min((row[limit_key] / row[value_key]) if row[value_key] > 0 else float('inf') for value_key, limit_key in GOLDEN_AXES)
    return sorted(by_golden.values(), key=lambda row: (row['margin'], row[ReportKey.golden]))


def _print_golden_margins(folders: Sequence[str], preset: str) -> int:
    roots = [pathlib.Path(folder) for folder in folders] or [get_bin_dir(preset) / DIR_AUTOMATION]
    list_report = []
    for root in roots:
        for path in sorted(root.rglob('*.json')) if root.is_dir() else [root]:
            try:
                document = read_json(path)
            except (OSError, ValueError):
                continue   # 보고가 아닌 JSON(설정 · 메타) · 쓰다 만 보고는 건너뛴다
            report = to_stage_report(document, path) if isinstance(document, dict) else None   # 옛 앱의 단계 보고면 StaleReportError(다시 돌린다)
            if report is not None and ReportKey.goldenSamples in report:
                list_report.append(report)
    rows = summarize_golden_margins(list_report)
    if not rows:
        output.data(f'goldenSamples 가 있는 보고가 없다: {", ".join(str(root) for root in roots)} — 기록 모드가 아닌 실행의 보고를 넣는다')
        return 1
    output.data(f'보고 {len(list_report)} · 골든 {len(rows)} — 여유 = 상한 / 실행 중 최대값(가장 작은 축), 1 미만이면 진 실행이 있다')
    output.data(f'{"margin":>7} {"runs":>4} {"frac%":>7} {"mean":>8} {"region":>6}  golden')
    for row in rows:
        output.data(f'{row["margin"]:7.2f} {row["runs"]:4d} {row[ReportKey.differingFraction] * 100:7.3f} {row[ReportKey.meanDistance]:8.5f} {row[ReportKey.largestDeepRegionPixels]:6d}  {row[ReportKey.golden]}')
    regions = sorted(row[ReportKey.largestDeepRegionPixels] for row in rows)
    output.data(f'덩어리 최대 {regions[-1]} px · p99 {regions[min(len(regions) - 1, int(0.99 * len(regions)))]} px (상한 {rows[0][ReportKey.maxDeepRegionPixels]} px)')
    return 0


# ------------------------------------------------------------------------------
# 결정성 — 같은 시나리오의 사진을 바이트로 견준다
# ------------------------------------------------------------------------------
#: 묶음 하나(단계 둘까지)의 시한 — 단일 시나리오 프로세스 시한(`key_tables.get_chain_kill_seconds( 1 )`)의 두 배에 기동 여유(그보다 긴지는 생성기 time_limits 가 본다).
SEQUENCE_TIMEOUT_SECONDS = int(read_script_time_limit("_sequenceCtestSeconds"))
#: 견주는 사진은 `<Screenshot>` 이 쓰는 `.ppm` 뿐이다. `<CaptureEditorUI>` 의 `.png` 는 출력 로그의 벽시계 시각 · FPS 글이 든 창 전체라 실행마다 다르고, 사람이 읽는 산출물이다(docs/agents/Testing.md "시나리오").
COMPARED_PHOTO_SUFFIX = ".ppm"
#: 견줄 사진을 남기는 단계. 이 단계가 없는 시나리오는 결정성을 보지 않는다.
COMPARED_PHOTO_STEPS = frozenset({'Screenshot', 'ExpectImage'})


class SequenceResult(NamedTuple):
    """
    묶음 실행 하나의 판정. `problem` 은 진 까닭(통과면 빈 글), `skip_reason` 은 대상 단계가 모두 건너뛴 까닭(`<SkipUnless>` · 백엔드 없음, 돌았으면 빈 글).
    `list_output_folder` 는 대상 단계가 돈 차례대로 그 단계 보고가 적은 산출물 폴더(`outputFolder`)다.
    """
    problem: str = ""
    skip_reason: str = ""
    list_output_folder: tuple[Path, ...] = ()


class DeterminismResult(NamedTuple):
    """시나리오 하나의 결정성 판정. `problems` 가 비면 통과이고, `note` 는 통과 줄에 적을 말이다(건너뛰었으면 그 까닭)."""
    problems: list[str]
    note: str = "통과"


#: (돌릴 단계 경로들) → 실행 판정.
SequenceRunner = Callable[[Sequence[str]], SequenceResult]


def takes_compared_photo(scenario_text: str) -> bool:
    """시나리오 글에 견줄 사진을 남기는 단계가 있으면 True. 주석 안의 단계 이름은 세지 않는다."""
    return any(match.group(1) in COMPARED_PHOTO_STEPS for match in STEP_TAG.finditer(scenario_text))


def make_stage_runs(list_path: Sequence[str], target_index: int) -> tuple[list[str], list[str]]:
    """
    (한 프로세스로 돌릴 단계들, 대상 단계가 나올 때마다의 이름). 대상 → 대상 → 앞 단계 → 대상 차례라 새 프로세스의 첫 단계 · 자기 뒤 · 앞 단계 뒤를 한 번 기동으로 본다.
    앞 단계는 체인에서 바로 앞, 첫 단계면 바로 뒤의 것이다. 체인에 하나뿐이면 앞 단계 몫이 없다. 단계마다 세션이 게임을 새로 세우므로(`startStage`) 셋을 따로 띄울 까닭이 없다.
    """
    target = list_path[target_index]
    list_neighbor = [path for path in (list_path[target_index - 1:target_index] or list_path[target_index + 1:target_index + 2]) if path != target]
    if list_neighbor:
        return [target, target, list_neighbor[0], target], ["혼자", "두 번 이어", "앞 단계 하나"]
    return [target, target], ["혼자", "두 번 이어"]


def list_stage_output_folders(list_report: Sequence[dict], stage_name: str) -> tuple[Path, ...]:
    """
    그 단계 보고들이 적은 산출물 폴더(`outputFolder`, `AutomationRunner` 의 `makeOutputFolder`)를 돈 차례대로. 건너뛴 단계와 폴더를 적지 않은 보고(행 감시 · 옛 앱)는 뺀다.
    폴더를 시나리오 산출물 폴더에 새로 생긴 것으로 세면 같은 시나리오를 도는 다른 실행(손으로 띄운 `--determinism` 과 묶음 검증)의 폴더가 섞인다.
    """
    list_stage = [report for report in list_report if report.get(ReportKey.name) == stage_name and report.get(ReportKey.result) != 'Skipped' and report.get(ReportKey.outputFolder)]
    return tuple(Path(report[ReportKey.outputFolder]) for report in sorted(list_stage, key=lambda report: report.get(ReportKey.startedAtUnixMs, 0)))


def _read_images(folder: Path) -> dict[str, str]:
    """폴더의 사진(상대 경로 → 내용 해시)."""
    return {path.relative_to(folder).as_posix(): file_sha256(path)
            for path in sorted(folder.rglob("*")) if path.suffix.lower() == COMPARED_PHOTO_SUFFIX}


def _describe_differences(list_run: Iterable[tuple[str, dict[str, str]]]) -> list[str]:
    """첫 실행의 사진과 다른 실행의 것이 다르면 한 줄씩."""
    list_difference: list[str] = []
    baseline: tuple[str, dict[str, str]] | None = None
    for run_name, images in list_run:
        if baseline is None:
            baseline = (run_name, images)
            continue
        for name in sorted(baseline[1].keys() | images.keys()):
            if baseline[1].get(name) == images.get(name):
                continue
            if name not in images:
                list_difference.append(f"{name}: '{run_name}' 실행에 없다")
            elif name not in baseline[1]:
                list_difference.append(f"{name}: '{baseline[0]}' 실행에 없다")
            else:
                list_difference.append(f"{name}: '{baseline[0]}' 와 '{run_name}' 의 바이트가 다르다")
    return list_difference


def make_sequence_command(chain_command: Sequence[str], list_stage: Sequence[str], backend: str, report: Path, log_file: Path) -> list[str]:
    """체인 명령을 단계 묶음 하나로(`app_run.make_stage_run_command`). `<Launch>` 값은 App 이 첫 시나리오에서 읽는다."""
    from common.app_run import make_stage_run_command
    return make_stage_run_command(chain_command, list_stage, backend, report=report, log_file=log_file)


def make_runner(chain_command: Sequence[str], target_name: str, backend: str, run_dir: Path, working_directory: Path) -> SequenceRunner:
    """
    실제 앱으로 묶음을 돌리는 실행기 — 판정은 보고 폴더 @p run_dir 의 단계 보고다(`scenario_bisect` 와 같다).
    @p run_dir 는 부르는 쪽이 이 판정 하나에만 주는 빈 폴더다. 단계 수로 이름을 지은 폴더를 함께 쓰면 겹쳐 도는 판정이 서로의 보고를 지운다.
    """
    from common.app_run import pack_response_file
    from common.run_process import run_process
    from verify.verify_record import read_reports

    def run(list_stage: Sequence[str]) -> SequenceResult:
        command = make_sequence_command(chain_command, list_stage, backend, run_dir / "report.json", run_dir / "parent.log")
        run_process(pack_response_file(command, run_dir), cwd=working_directory, timeout_seconds=SEQUENCE_TIMEOUT_SECONDS * ((len(list_stage) + 1) // 2))   # 시한은 두 단계 몫이다
        list_report = read_reports([run_dir])
        if stage_failed_in_reports(list_report, target_name):
            return SequenceResult(problem=describe_stage_failures(list_report, target_name))
        return SequenceResult(skip_reason=describe_stage_skip(list_report, target_name), list_output_folder=list_stage_output_folders(list_report, target_name))

    return run


def find_determinism_problems(list_path: Sequence[str], target_index: int, run: SequenceRunner) -> DeterminismResult:
    """
    시나리오 하나의 판정. 진 실행은 문제다. 대상 단계가 모두 건너뛰었으면(이 기기 · 백엔드가 받지 않는다) 견줄 것이 없어 통과로 두고 까닭을 남긴다.
    돌았는데 사진이 하나도 없으면 문제다 — 사진 단계가 있는 시나리오만 여기 오므로(`_run_new_scenario_determinism`) 사진이 빠진 것은 거짓 통과다.
    견주는 폴더는 이 실행의 단계 보고가 적은 것뿐이다(`SequenceResult.list_output_folder`). 같은 시나리오를 도는 다른 실행이 겹쳐도 그 폴더를 읽지 않는다.
    """
    list_stage, list_name = make_stage_runs(list_path, target_index)
    result = run(list_stage)
    if result.problem:
        return DeterminismResult([f"'{' → '.join(list_name)}' 실행이 졌다: {result.problem}"])
    if result.skip_reason:
        return DeterminismResult([], f"건너뜀(견줄 사진 없음): {result.skip_reason}")
    list_folder = result.list_output_folder
    if len(list_folder) != len(list_name):
        return DeterminismResult([f"대상 단계의 보고가 적은 산출물 폴더가 {len(list_folder)} 개다(대상 단계 {len(list_name)} 번) — 단계 보고의 `{ReportKey.outputFolder}` 칸을 본다"])
    list_run = [(name, _read_images(folder)) for name, folder in zip(list_name, list_folder)]
    if not any(images for _, images in list_run):
        return DeterminismResult(["돌았는데 사진을 하나도 남기지 않았다 — 견줄 것이 없다"])
    return DeterminismResult(_describe_differences(list_run))


# ------------------------------------------------------------------------------
# scenario-bisect 명령
# ------------------------------------------------------------------------------
class ScenarioBisectCommand(Command):
    name = "scenario-bisect"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('chain', nargs='?')
        parser.add_argument('stage', nargs='?')
        parser.add_argument('--preset', default=DEBUG_PRESET)
        parser.add_argument('--backend', default='dx12')
        parser.add_argument('--show', action='store_true', help='창을 띄워 돈다(-unattended 를 뺀다 — 판정은 같다)')
        parser.add_argument('--golden-margins', nargs='*', metavar='보고 폴더 · 파일',
                            help='체인 대신: 시나리오 보고(goldenSamples[])를 모아 골든마다 실행 사이 최대 차이와 여유를 낸다(기본 build/<preset>/Bin/Automation)')
        parser.add_argument('--rerun-failed', action='store_true',
                            help='단계 대신: 마지막 체인 실행(Bin/Automation 의 per-backend 보고)에서 진 단계를 그 백엔드로 혼자 → 앞 단계를 붙여 → 이분 탐색으로 다시 돈다(보고 뒤에 코드가 바뀌었으면 혼자만)')
        parser.add_argument('--from-stage', metavar='단계', help='단계 대신: 그 단계부터 체인 끝까지만 --backend 로 돌고 진 단계를 낸다')
        parser.add_argument('--determinism', action='store_true',
                            help='이분 탐색 대신: 그 단계를 혼자 · 앞 단계 하나 · 두 번 이어 --backend 로 돌려 찍은 사진이 바이트까지 같은지 본다(scenario_bisect)')
        parser.add_argument('--advances', action='store_true', help='단계 대신: 체인의 진행(<AdvanceSimulation>)마다 프레임 수 · render · 다음 단계 · 분류(condition · photo · other)')

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.golden_margins is not None:
            return _print_golden_margins(args.golden_margins, args.preset)
        chain_mode = args.rerun_failed or args.from_stage or args.advances
        if not args.chain or (not args.stage and not chain_mode):
            self.parser.error('체인과 단계를 적는다 (예: empty surfacefootprint) — 또는 체인과 --rerun-failed · --from-stage · --advances')

        build_dir = get_build_dir(args.preset)
        log_dir = build_dir / 'Testing' / 'Logs'
        command = app_run.find_chain_command(build_dir, args.chain)
        paths = app_run.read_chain_stages(command)
        if args.advances:
            return _print_advance_steps(paths)
        require_preset_build(args.preset, cwd=REPO)
        base = app_run.without(command, 'unattended') if args.show else command
        run_log = log_dir / 'Culprit.log'
        run_counter = [0]

        def run_part(stage_paths: list[str], backend: str) -> pathlib.Path:
            run_counter[0] += 1
            run_dir = make_run_report_folder(build_dir, run_counter[0])
            # 판정은 보고 폴더의 JSON 이라 콘솔 출력은 그 폴더에 남기기만 한다. 시한은 App 의 백엔드별 프로세스 시한(AutomationPerBackend)이 맡는다.
            run_process(app_run.pack_response_file(app_run.make_stage_run_command(base, stage_paths, backend, report=run_dir / 'report.json', log_file=run_log), run_dir), cwd=build_dir / 'Bin', log=run_dir / 'console.out')
            return run_dir

        def run_stage(stage_paths: list[str], target_name: str, backend: str) -> bool:
            run_dir = run_part(stage_paths, backend)
            list_report = read_reports([run_dir])
            bad = stage_failed_in_reports(list_report, target_name)
            cause = f' — {describe_stage_failures(list_report, target_name)}' if bad else ''
            output.step(f'{backend} {len(stage_paths):3d} 단계 (첫 {stage_paths[0]}) → {target_name} {"짐" if bad else "통과"}{cause}  ({run_dir})')
            _record_rerun(run_dir)
            return bad

        if args.rerun_failed:
            names = [read_scenario_name(path) for path in paths]
            automation_dir = build_dir / 'Bin' / DIR_AUTOMATION
            folder = find_latest_per_backend_folder(automation_dir, set(names), log_dir / f'Scenario.{args.chain}.log')
            if folder is None:
                self.parser.error(f'{args.chain} 의 체인 보고(부모 보고 {PARENT_REPORT_NAME})가 {automation_dir} 에 없다. 체인을 지금 앱으로 먼저 돌린다')
            failed, list_report = read_chain_failures(folder / PARENT_REPORT_NAME)
            code_change = describe_code_change(list_report, REPO, open_database(REPO / DEFAULT_DATABASE))
            output.data(f'{args.chain}: {folder} 에서 진 단계 {len(failed)} 개{f" — 코드가 바뀌었다: {code_change}" if code_change else ""}')
            return retry_failed_stages(paths, failed, run_stage, code_change)
        if args.from_stage:
            names = [read_scenario_name(path) for path in paths]
            start_index, _ = resolve_target(dict(enumerate(names)), args.from_stage)
            run_dir = run_part(paths[start_index:], args.backend)
            failed, _ = read_chain_failures(run_dir / 'report.json')
            output.data(f'{args.chain}: {names[start_index]} 부터 {len(paths) - start_index} 단계 · {args.backend} → 진 단계 {len(failed)} 개  ({run_dir})')
            for _, stage in failed:
                output.data(f"  짐: {stage}")
            return 1 if failed else 0
        if is_split_chain(command):
            # 나눠 주는 체인은 백엔드마다 다른 부분만 돌았다. 그 백엔드의 체인 로그가 실제 순서의 정본이고, 대상이 로그에 없으면 choose_split_chain_stages 가 정한다.
            backend_log = log_dir / f'Scenario.{args.chain}.{args.backend}.log'
            if not backend_log.is_file() and not args.determinism:
                self.parser.error(f'{backend_log} 가 없다. 나눠 주는 체인은 그 백엔드로 체인을 한 번 돌려 실제 순서를 남긴 뒤 찾는다')
            backend_order = read_backend_chain_order(backend_log.read_text(encoding='utf-8', errors='replace')) if backend_log.is_file() else []
            paths, note = choose_split_chain_stages(backend_order, paths, args.stage, args.determinism)
            if note:
                output.data(f'{args.backend}: {note}')
        # 단계 이름은 시나리오 파일의 name 속성이 정본이다(로그 문구를 읽지 않는다 — 체인을 먼저 돌려 둘 필요도 없다).
        target_index, target_name = resolve_target({index: read_scenario_name(path) for index, path in enumerate(paths)}, args.stage)
        if args.determinism:
            # 주기 검증이 대상을 고르는 판정과 같다(`changed_tests.py`) — 견줄 사진이 없는 단계는 띄워도 견줄 것이 없어 "사진이 없다" 로 진다.
            if not takes_compared_photo((REPO / make_scenario_path(paths[target_index])).read_text(encoding='utf-8')):
                output.data(f'{target_name}: 견줄 사진 단계({" · ".join(sorted(COMPARED_PHOTO_STEPS))})가 없어 결정성 비교 대상이 아니다. 앱을 띄우지 않았다')
                return 0
            runner = make_runner(command, target_name, args.backend, make_run_report_folder(build_dir, 1), build_dir / 'Bin')
            verdict = find_determinism_problems(paths, target_index, runner)
            for problem in verdict.problems:
                output.data(f'{args.backend} {target_name}: {problem}')
            runs = '혼자 · 두 번 이어 · 앞 단계 하나' if len(paths) > 1 else '혼자 · 두 번 이어'
            passed = verdict.note if verdict.note != '통과' else f'대상 단계마다({runs})의 사진이 바이트까지 같다'
            output.data(f'{args.backend} {target_name}: {"앞 단계에 따라 다르다" if verdict.problems else passed}')
            return 1 if verdict.problems else 0

        def fails(prefix: list[str]) -> bool:
            return run_stage(prefix + [paths[target_index]], target_name, args.backend)

        before = paths[:target_index]
        output.data(f'{args.chain}: {target_name} (단계 {target_index + 1}/{len(paths)}) · {args.preset} {args.backend}')
        return bisect_stages(before, fails)
