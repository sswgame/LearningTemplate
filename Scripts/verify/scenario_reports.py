"""
시나리오 체인 실행의 보고 읽기 · 진 단계 고르기 · 앞 단계 이분 탐색 — Windows(`scenario-bisect`) · Linux(`linux-verify`) · 결정성 검사가 함께 쓴다.
골든 여유 · 골든 수 · 진행 목록처럼 체인을 돌리지 않는 보고도 여기다.
"""

from __future__ import annotations

import datetime
import re
import shutil
import sqlite3
import sys
import pathlib
from typing import Callable, Sequence

from common.config_file import read_json
from common.automation_report_keys import ReportKey
from common.git import list_changed_files, list_tracked_files, read_head_commit
from common.golden_names import PLATFORM_SUFFIX, parse_golden_image, read_scenario_name_text
from common.paths import get_bin_dir
from common.stage_report import PASSED_RESULTS, to_stage_report
from verify.history_store import DEFAULT_DATABASE, PARENT_REPORT_NAME, find_report_commits, ingest, open_database, read_parent_report, read_reports

REPO = pathlib.Path(__file__).resolve().parents[2]


def record_rerun(run_dir: pathlib.Path) -> None:
    """다시 돌린 보고를 이력에 `rerun` 으로 넣는다 — 흔들림 판정(`verify-history flaky`)은 검증 실행만 본다. 같은 보고는 다시 들어가지 않아
    다음 검증의 ingest 가 이것을 검증 실행으로 덮지 못한다."""
    ingest(open_database(REPO / DEFAULT_DATABASE), read_reports([run_dir]), read_head_commit(REPO), 'rerun')


def resolve_target(names: dict[int, str], target: str) -> tuple[int, str]:
    """@p target 은 전체 이름(`game.playground.surfacefootprint`)이나 끝 조각(`surfacefootprint`)."""
    matches = match_target(names, target)
    if len(matches) != 1:
        sys.exit(f'단계 {target!r} 를 체인 목록에서 {"찾지 못했다" if not matches else "하나로 정하지 못했다: " + ", ".join(n for _, n in matches)}')
    return matches[0]


def match_target(names: dict[int, str], target: str) -> list[tuple[int, str]]:
    """@p target 에 맞는 (번호, 이름)들. 전체 이름이나 끝 조각이 같은 것이다."""
    return sorted({(index, name) for index, name in names.items() if name == target or name.endswith('.' + target)})


def choose_split_chain_stages(backend_order: list[str], chain_paths: list[str], target: str, determinism: bool,
                              read_name: Callable[[str], str] | None = None) -> tuple[list[str], str]:
    """나눠 주는 체인(`-scenario-backend-split`)에서 돌릴 단계 순서와 출력에 적을 말. 순서의 정본은 그 백엔드의 체인 로그(@p backend_order)다.
    대상이 로그에 없고 ctest 명령(@p chain_paths)에만 있으면 로그가 그 시나리오보다 오래됐거나 다른 백엔드 몫이다. 이웃 단계는 짐작하지 않으므로
    결정성 판정(@p determinism)은 대상 하나만 넘겨 혼자 · 두 번 이어만 돌고, 이분 탐색은 앞 단계를 몰라 멈춘다."""
    read_name = read_name or read_scenario_name
    if match_target({index: read_name(path) for index, path in enumerate(backend_order)}, target):
        return backend_order, ''
    matches = match_target({index: read_name(path) for index, path in enumerate(chain_paths)}, target)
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
        print('재현 안 됨 — 단독으로 지는지(단계만 -scenario= 로) · 다른 백엔드 · 체인 밖 상태를 본다')
        return 1
    print('시작 단계:', before[first_bad])
    print('단독 쌍으로도 지는가(아니면 뒤 단계들과 함께 만드는 상태다):')
    if fails([before[first_bad]]):
        return 0
    print('뒤 단계와 함께 만드는 상태다. 빼도 지는 단계를 하나씩 버린다:')
    print('지는 최소 묶음:', ', '.join(minimize_stages(before[first_bad:], fails)))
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
    """시나리오 에셋 id(`game/x/automation/y.scenario.xml`)의 `name` 속성. 없으면 멈춘다(체인 목록이 지금 Content 와 다르다)."""
    name = read_scenario_name_text((REPO / 'Content' / path).read_text(encoding='utf-8'))
    if name is None:
        sys.exit(f'{path}: <Scenario name="…"> 이 없다')
    return name


def make_run_report_folder(build_dir: pathlib.Path, run_number: int) -> pathlib.Path:
    """부분 체인 실행 하나의 보고 폴더(`build/<프리셋>/Saved/Culprit/run<N>`) — 실행마다 새로 비워, 앞 실행의 보고를 다음 판정이 읽지 않는다."""
    import shutil
    run_dir = build_dir / 'Saved' / 'Culprit' / f'run{run_number}'
    shutil.rmtree(run_dir, ignore_errors=True)
    run_dir.mkdir(parents=True)
    return run_dir


def describe_result(report: dict) -> str:
    """편 단계 보고 하나의 판정 한 줄: 진 판정은 `<failureKind> - <reason>`, 아니면 `result - reason`(까닭이 없으면 결과 이름)."""
    reason = report.get(ReportKey.reason, '')
    if report.get(ReportKey.failureKind):
        return f"{report[ReportKey.failureKind]} - {reason}"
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
    """마지막 체인 실행의 백엔드 보고 폴더. `-scenario-report` 없는 체인은 `<Saved/Automation>/<시나리오>/per-backend-<pid>/` 에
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
            print(f'{backend} {stage}: 단독으로 진다 — scenario-debug 의 단독 재현으로 본다', flush=True)
            still_failing += 1
            continue
        if code_change is not None:
            print(f'{backend} {stage}: 고쳤을 수 있다 — 혼자 통과({code_change}). 체인에서만 지는지는 체인을 다시 돌려 본다', flush=True)
            continue
        print(f'{backend} {stage}: 체인에서만 진다 — 앞 {index} 단계를 붙여 다시 돈다', flush=True)
        if not run(paths[:index + 1], stage, backend):
            print(f'{backend} {stage}: 앞 단계를 붙여도 통과 — 흔들림(같은 체인을 한 번 더 돌려 확인한다)', flush=True)
            continue
        still_failing += 1
        first_bad = find_first_bad_step(paths[:index], lambda prefix: run(prefix + [paths[index]], stage, backend))
        print(f'{backend} {stage}: 시작 단계 {paths[first_bad] if first_bad is not None else "재현 안 됨"}', flush=True)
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
        kind = 'condition' if next_tag == 'Expect' and re.search(r'\bwatch=', next_attributes) else ('photo' if next_tag in WAIT_PHOTO_STEPS else 'other')
        following = tokens[position + 1] if position + 1 < len(tokens) else None
        if kind == 'condition' and following is not None and following.group(1) is None and '\n' not in scenario_text[tokens[position].end():following.start()]:
            kind = 'judged'
        rows.append({'frames': int(frames.group(1)), 'render': re.search(r'\brender="true"', attributes) is not None, 'next': next_tag, 'kind': kind})
    return rows


def print_advance_steps(paths: list[str]) -> int:
    """체인의 진행 목록과 분류별 프레임 합 — 조건 대기로 바꿀 후보(condition) · 사진 앞 진행 시간(photo) · 모두 그리는 진행(render)을 가른다."""
    totals: dict[str, int] = {}
    for path in paths:
        for row in list_advance_steps((REPO / 'Content' / path).read_text(encoding='utf-8')):
            kind = row['kind'] + (' render' if row['render'] else '')
            totals[kind] = totals.get(kind, 0) + row['frames']
            print(f'{kind:16s} {row["frames"]:5d}  → {row["next"]:18s} {path}')
    print('프레임 합:', ', '.join(f'{kind} {frames}' for kind, frames in sorted(totals.items())) or '없음')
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
            row = by_golden.setdefault(sample[ReportKey.golden], {'golden': sample[ReportKey.golden], 'runs': 0})
            row['runs'] += 1
            for value_key, limit_key in GOLDEN_AXES:
                row[value_key] = max(row.get(value_key, 0), sample[value_key])
                row[limit_key] = sample[limit_key]   # 상한은 실행마다 같다(정책 · 단계 속성) — 마지막 것을 쓴다
    for row in by_golden.values():
        row['margin'] = min((row[limit_key] / row[value_key]) if row[value_key] > 0 else float('inf') for value_key, limit_key in GOLDEN_AXES)
    return sorted(by_golden.values(), key=lambda row: (row['margin'], row['golden']))


def print_golden_margins(folders: Sequence[str], preset: str) -> int:
    import json
    roots = [pathlib.Path(folder) for folder in folders] or [get_bin_dir(preset) / 'Saved' / 'Automation']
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
        print(f'goldenSamples 가 있는 보고가 없다: {", ".join(str(root) for root in roots)} — 기록 모드가 아닌 실행의 보고를 넣는다')
        return 1
    print(f'보고 {len(list_report)} · 골든 {len(rows)} — 여유 = 상한 / 실행 중 최대값(가장 작은 축), 1 미만이면 진 실행이 있다')
    print(f'{"margin":>7} {"runs":>4} {"frac%":>7} {"mean":>8} {"region":>6}  golden')
    for row in rows:
        print(f'{row["margin"]:7.2f} {row["runs"]:4d} {row["differingFraction"] * 100:7.3f} {row["meanDistance"]:8.5f} {row["largestDeepRegionPixels"]:6d}  {row["golden"]}')
    regions = sorted(row['largestDeepRegionPixels'] for row in rows)
    print(f'덩어리 최대 {regions[-1]} px · p99 {regions[min(len(regions) - 1, int(0.99 * len(regions)))]} px (상한 {rows[0]["maxDeepRegionPixels"]} px)')
    return 0


def count_golden_coverage(list_golden_path: Sequence[str], tag_by_backend: dict[str, str]) -> tuple[dict[tuple[str, str], int], int, list[str]]:
    """골든 파일 경로들(`<폴더>/golden/<시나리오>.<이름>.<꼬리>[.linux].ppm`)을 (플랫폼, 백엔드)마다 센다.

    돌려주는 것: (플랫폼, 백엔드) → 골든 수, 골든 열쇠(폴더 · 시나리오 · 이름) 수, 쿠킹 표에 없는 꼬리의 파일(지운 백엔드의 골든).
    """
    backend_by_tag = {tag: backend for backend, tag in tag_by_backend.items()}
    counts: dict[tuple[str, str], int] = {}
    keys: set[str] = set()
    unknown: list[str] = []
    for path in list_golden_path:
        golden = parse_golden_image(path)
        if golden is None or golden.backend_tag not in backend_by_tag:
            unknown.append(path)
            continue
        keys.add(golden.key)
        slot = (golden.platform, backend_by_tag[golden.backend_tag])
        counts[slot] = counts.get(slot, 0) + 1
    return counts, len(keys), unknown


def print_golden_coverage() -> int:
    """플랫폼 · 만들 수 있는 백엔드마다 골든 수를 낸다 — 체인 백엔드 집합(쿠킹 표 `scenario_backends`, 한 곳)과 골든 폴더를 대조한다.

    체인 밖 백엔드(데스크톱 WebGPU)의 골든 0 이 여기서 드러난다. 체인 백엔드가 모든 열쇠를 갖췄는지는 단위 테스트 `ScenarioGoldensTest` 가
    `<SkipUnless>` 를 보아 판정한다 — 여기는 집계와, 쿠킹 표에 없는 꼬리(지운 백엔드의 골든)를 실패로 내는 일만 한다.
    """
    from common.cook_contract_config import CookContractConfig
    spec = CookContractConfig.load(REPO)
    tag_by_backend = {backend.name: backend.command_line_name for backend in spec.list_backend}
    counts, key_count, unknown = count_golden_coverage(list_tracked_files(REPO, '*/golden/*.ppm'), tag_by_backend)
    print(f'골든 열쇠(폴더 · 시나리오 · 이름) {key_count} — * 는 검증 체인 백엔드(Config/Engine/CookContract.json scenario_backends)')
    for platform, suffix in PLATFORM_SUFFIX.items():
        chain = spec.map_scenario_backends_by_platform[platform]
        for backend in spec.map_backend_order_by_platform[platform]:
            count = counts.get((platform, backend), 0)
            print(f'  {platform:8} {"*" if backend in chain else " "} {backend:10} {tag_by_backend[backend] + suffix:10} {count:5d}{"  ← 골든 없음" if count == 0 else ""}')
    for path in unknown:
        print(f'  [쿠킹 표에 없는 백엔드 꼬리] {path}')
    return 1 if unknown else 0
