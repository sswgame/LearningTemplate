"""Linux 시나리오 체인을 저마다의 Xvfb 에서 돌리고 부모 보고(JSON)로 진 단계를 낸다(`linux-verify chain` · `all` 의 체인 몫)."""

from __future__ import annotations

import contextlib
import io
import pathlib
import sys
import time
from typing import Sequence

from common import app_arguments
from common.automation_report_keys import ReportKey
from common.log_lines import read_last_result_line
from common.parallel import map_in_threads
from common.project_constants import DIR_AUTOMATION
from common.run_process import run_process
from common.stage_report import PASSED_RESULTS
from common.time_limits import read_script_time_limit
from verify.platform.linux_clone import require_current_build
from verify.platform.linux_display import Xvfb, make_scenario_env, make_window_arguments
from verify.platform.linux_run import LOGS, RELEASE, VERIFY_LOGS, LinuxRun, record_failures
from verify.preflight import history_store
from verify.preflight.verify_record import VerifyFailure
from verify.scenario import scenario_reports

PARALLEL_CHAINS = 4  # --gpu software(lavapipe)는 코어를 나눠 쓰므로 많이 띄우면 벽시계 시한을 넘긴다


def _find_chain_parent_report(name: str, chain_command: Sequence[str]) -> pathlib.Path | None:
    """마지막 체인 실행의 부모 보고(`parent.json`) 경로. 못 찾으면 None. 고르는 함수는 rerun · Windows 와 같다(`find_latest_per_backend_folder`)."""
    names = [scenario_reports.read_scenario_name(path) for path in app_arguments.read_chain_stages(chain_command)]
    folder = scenario_reports.find_latest_per_backend_folder(pathlib.Path(f'{RELEASE}/Bin/{DIR_AUTOMATION}'), set(names), pathlib.Path(f'{LOGS}/Scenario.{name}.log'))
    return None if folder is None else folder / history_store.PARENT_REPORT_NAME


def print_chain_failures(parent_path: pathlib.Path | None) -> int:
    """
    부모 보고(JSON) 하나로 진 단계와 까닭(실행기의 판정 값 한 줄)을 내고, 진 단계가 있거나 보고가 없으면 1. 판정은 Windows 와 같은 함수(`read_chain_failures`)다.
    로그 글을 정규식으로 읽으면 문구가 바뀌었을 때 진 단계를 못 세고 통과했다. 그 밖의 경고 · 오류 분류는 로그를 직접 읽는다.
    """
    if parent_path is None or not parent_path.is_file():
        print('  보고 없음:', parent_path or '체인 보고 폴더를 찾지 못했다')
        return 1
    failed, list_report = scenario_reports.read_chain_failures(parent_path)
    for backend, stage in failed:
        print(f'  {backend} {stage}: {scenario_reports.describe_stage_failures(list_report, stage)[:190]}')
    print('  진 단계', len(failed))
    return 1 if failed else 0


def print_failure_report(name: str, chain_command: Sequence[str]) -> int:
    """체인 하나의 진 단계를 낸다. 부모 로그가 있으면 끝 줄(SCENARIO_RESULT=)도 찍는다(판정에는 쓰지 않는다)."""
    parent_log = f'{LOGS}/Scenario.{name}.log'
    if pathlib.Path(parent_log).exists():
        result = read_last_result_line(pathlib.Path(parent_log).read_text(encoding='utf-8', errors='replace'))
        if result:
            print(' ', result)
    return print_chain_failures(_find_chain_parent_report(name, chain_command))


def _run_chain(run: LinuxRun, name: str, record: bool, display: int) -> tuple[str, int, str]:
    """체인 하나를 자기 Xvfb 에서 돌리고 (이름, 코드, 보고 글)을 돌려줍니다."""
    with Xvfb(display):
        env = make_scenario_env(run, display)
        try:
            chain_command = app_arguments.find_chain_command(pathlib.Path(RELEASE), name, env)
        except app_arguments.AppArgumentError:
            return name, 1, '체인 없음'
        # 백엔드마다 프로세스를 나누는 대신 Vulkan 하나만 돈다(GL 교체 단계는 체인 안에서 돈다). 체인 로그 자리는 그대로 둔다(보고 폴더를 고르는 기준).
        command = [*app_arguments.make_stage_run_command(chain_command, app_arguments.read_chain_stages(chain_command), 'vk',
                                                         log_file=app_arguments.read_value(chain_command, 'log-file')), *make_window_arguments()]
        if record:
            command.append(app_arguments.flag('scenario-update-golden'))
        started = time.time()
        # 출력은 파일로 남긴다 — 행 감시 · 종료 감시는 stderr 에만 까닭을 적는다. 버리면 "exit 12, 보고 없음" 만 남았다(Linux editor.self_tests).
        console_path = f'{VERIFY_LOGS}/lt.chain.{name}.out'
        result = run_process(command, cwd=pathlib.Path(f'{RELEASE}/Bin'), environment=env, log=pathlib.Path(console_path), timeout_seconds=read_script_time_limit('_linuxChainSeconds'))
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            reported = print_failure_report(name, chain_command)
        tail = ''
        lines = []
        if result.return_code != 0:
            with open(console_path, encoding='utf-8', errors='replace') as console:
                lines = [line for line in console.read().splitlines() if line.strip()]
            tail = f'  콘솔 끝 ({console_path}):\n' + ''.join(f'    {line[:240]}\n' for line in lines[-8:])
        state = ' 시간 초과' if result.timed_out else ''
        if result.return_code or reported:
            record_failures(collect_chain_failures(run, name, chain_command, f'rc={result.return_code}{state}{f" · {lines[-1]}" if lines else ""}', console_path))
        return name, result.return_code or reported, f'{name} rc={result.return_code}{state} {int(time.time() - started)}초\n{output.getvalue()}{tail}'


def collect_chain_failures(run: LinuxRun, name: str, chain_command: Sequence[str], exit_text: str, console_path: str) -> list[VerifyFailure]:
    """
    진 체인 하나의 실패 줄 — 마지막 부모 보고(`_find_chain_parent_report`)에서 진 단계마다 한 줄이다. 보고 없이 끝난 단계는
    부모 보고가 지은 `Crash` 보고로 한 줄이다. 보고 폴더를 못 찾으면 체인을 종료 코드 · 콘솔 끝 줄로 한 줄. 다시 돌릴 명령은 진 단계를 혼자 → 앞을 붙여 → 이분 탐색으로
    다시 도는 `rerun <체인>` 이다.
    """
    rerun = run.make_command('rerun', name)
    parent_path = _find_chain_parent_report(name, chain_command)
    list_failure = []
    if parent_path is not None:
        list_failure = [VerifyFailure.from_report(run.failure_stage, stage.report, rerun)
                        for backend_run in history_store.read_parent_report(parent_path) if not backend_run.is_skipped()
                        for stage in backend_run.stages if stage.report is not None and stage.report.get(ReportKey.result) not in PASSED_RESULTS]
    return list_failure or [run.failure(f'Scenario.{name}', 'Exit', exit_text, console_path, rerun)]


def run_chain_action(run: LinuxRun, arguments: list[str]) -> int:
    record = '--record' in arguments
    names = [a for a in arguments if a != '--record']
    if not names:
        sys.exit('체인 이름을 적는다 (예: chain editor hub.shooter3d)')
    return 1 if run_chains(run, names, record) else 0


def run_chains(run: LinuxRun, names: Sequence[str], record: bool) -> list[str]:
    """체인들을 병렬로 돌리고 진 체인 이름을 돌려준다."""
    require_current_build()
    failed = []
    # 표시 번호를 한 줄에 하나씩 받아 Xvfb 가 겹치지 않는다. 표시 번호 = 99 + 작업 순번
    for name, rc, text in map_in_threads(lambda item: _run_chain(run, item[1], record, 99 + item[0]), enumerate(names), PARALLEL_CHAINS):
        print(text, flush=True)
        if rc:
            failed.append(name)
    return failed
