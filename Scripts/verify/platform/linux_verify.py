"""Linux 검증(py -3 -m Scripts linux-verify <명령>) — WSL 클론에서 빌드 · 시나리오 · 골든 · 단위 테스트를 돌린다.

Windows 에서 부르면 자기를 WSL 에서 다시 띄운다. 창 관리자 없는 Xvfb 안에서 돌아 사용자 화면을 건드리지 않고,
Windows 의 하드웨어 GPU 테스트와 함께 돌려도 된다. 체인은 저마다 자기 Xvfb 에서 동시에 돈다. 이 명령은 클론당 하나만 돌린다.
이 파일은 명령 · `all` · `server` · 단계 묶음 도구이고, 나머지는 하는 일별 파일이다: 바닥 `linux_run.py`(클론 자리 · 셸 · 실패 적기) · `linux_setup.py` · `linux_display.py`(Xvfb · 드라이버) ·
`linux_clone.py`(클론 옮기기 · 구성 · 빌드) · `linux_chains.py` · `linux_sanitize.py`(새니타이저 · 퍼저) · `linux_processes.py`(stop).
진 것(빌드 · 단위 케이스 · 체인 단계 · 새니타이저 · 퍼저)은 생기는 대로 메인 작업 폴더의 실패 요약(build/Verify/failures.*, `verify_record`)에 다시 돌릴 명령과 함께 한 줄씩 적는다.

명령:
  setup                  Xvfb · 글꼴을 sudo 없이 ~/lt-deps 에 푼다(한 번)
  setup-dzn              GPU Vulkan(dzn, Mesa 의 Vulkan-on-D3D12)을 sudo 없이 ~/lt-deps/dzn 에 짓는다(한 번). 시나리오의 기본 드라이버다
  --gpu software         (어느 명령 앞에든) 시나리오를 WSL GPU(dzn Vulkan · d3d12 GL, 기본) 대신 소프트웨어(lavapipe · llvmpipe)로 돌린다
  --jobs N               (어느 명령 앞에든) 빌드가 쓸 코어 수(기본은 WSL 의 코어 수). 같은 기계에서 다른 빌드가 돌 때 줄인다
  build                  본 저장소 HEAD 를 클론으로 옮겨 Linux-Release 를 짓고 임포트 결과를 복사한다
  chain [--record] 이름… Scenario.<이름> 체인을 돌리고 진 단계와 까닭을 낸다(--record 는 .linux 골든 기록)
  stages [--record] 묶음… 쉼표로 이은 단계 묶음을 부분 체인으로 돌린다(예: focus_loss,graph_add_node — 게임 단계는 에셋 경로로)
  bisect 단계 [체인]     체인에서만 지는 단계의 앞 단계를 이분 탐색한다(체인 기본값 editor, 먼저 chain 을 돌려 로그가 있어야 한다)
  report [체인]          마지막 체인 보고(부모 보고 JSON)에서 진 단계와 까닭을 다시 낸다
  rerun [체인]           마지막 체인 보고에서 진 단계를 혼자 → 앞을 붙여 → 이분 탐색으로 다시 돈다(scenario_bisect --rerun-failed 와 같은 함수)
  goldens                클론의 .linux 골든을 본 저장소로 복사하고 한 색인 사진을 알린다
  stop                   돌고 있는 실행을 끝낸다(체인 · 게임 · Xvfb). 게임 프로세스는 이름이 GameThread 로 바뀌어 있다
  all [--record] [--only=이름,…]  build → (Release 단위 ‖ 서버 빌드 · 기동 · 단위) → 모든 체인(병렬, Release · Vulkan). 끝 줄 LINUX_OK=<sha> 가 나와야 그 커밋을 push 한다(어디서 지든 LINUX_FAILED).
                         빌드 뒤 지면 LINUX_FAILED_TESTS= 줄에 통과하지 못한 이름(unit · server · 체인)을 찍는다. --only 는 빌드 뒤 그 이름만 돈다
  server                 전용 서버 장비(Linux x64 · ARM64, GPU 없음)의 이 체크아웃에서 setup --install → Linux-Release-Server 구성 · 빌드 → 단위 → 기동 → 리플레이(`replay-session run`).
                         WSL 클론을 쓰지 않는다(python3 Scripts linux-verify server). 끝 줄 SERVER_OK=<sha>
  sanitize [address|thread]  새니타이저 Debug(프리셋 Linux-Debug-ASan · Linux-Debug-TSan)로 App 을 짓고 단위 테스트를 돈다. address 는 끝에 퍼저를 타깃마다 30 초. 끝 줄 SANITIZE_OK=<종류>
  fuzz [이름…] [--minutes N]  퍼저(프리셋 Linux-Fuzz, Test/Integration/Fuzz)를 짓고 타깃마다 N 분(기본 0.5) 돌린다. 이름이 없으면 Test/Integration/Fuzz/Seeds 의 모든 타깃. 끝 줄 FUZZ_OK
"""

from __future__ import annotations

import argparse
import os
import pathlib
import shutil
import sys
from typing import Sequence

from common.project_constants import DIR_AUTOMATION  # noqa: E402
from common.cmake_build import run_cmake  # noqa: E402
from common.project_constants import LINUX_RELEASE_SERVER_PRESET  # noqa: E402
from common.script_command import Command, ScriptContext  # noqa: E402
from common.git import read_head_commit, run_git_or_raise  # noqa: E402
from common.golden_names import GOLDEN_ROOT, find_editor_stage_id, parse_golden_image  # noqa: E402
from common.host_platform import is_windows_host  # noqa: E402
from common.log_lines import read_last_result_line  # noqa: E402
from common.parallel import map_in_threads  # noqa: E402
from common.run_process import run_process  # noqa: E402
from common.time_limits import read_script_time_limit  # noqa: E402
from common.verify_lines import LINUX_FAILED_TESTS, LINUX_ONLY_OPTION  # noqa: E402
from common.wsl_path import to_wsl_path  # noqa: E402
from common import app_arguments  # noqa: E402
from verify.preflight import history_store  # noqa: E402
from verify.scenario import scenario_reports  # noqa: E402
from verify.platform.linux_chains import print_chain_failures, print_failure_report, run_chain_action, run_chains  # noqa: E402
from verify.platform.linux_clone import build_clone, make_build_command, make_configure_command, read_linux_chains, require_current_build  # noqa: E402
from verify.platform.linux_display import Xvfb, make_scenario_env, make_window_arguments  # noqa: E402
from verify.platform.linux_processes import stop_runs  # noqa: E402
from verify.platform.linux_run import (CLONE, DEFAULT_GPU, DISTRO, GIT_SOURCE_ENV, HEAD_ENV, PATH_LINUX, RELEASE, REPO, VERIFY_LOGS, WSL_REPO, LinuxRun, finish_with_result_line, read_log,  # noqa: E402
                                       record_failure, record_unit_failures, run_in_shell)
from verify.platform.linux_sanitize import fuzz, sanitize  # noqa: E402
from verify.platform.linux_setup import install_dependencies, setup_dzn  # noqa: E402

UNIT_PART, SERVER_PART = 'unit', 'server'  # all 의 CPU 일 두 갈래 이름(LINUX_FAILED_TESTS · --only 에 체인 이름과 함께 쓴다)


def _run_in_wsl(gpu: str, jobs: int | None, action: str, arguments: list[str]) -> int:
    """Windows 쪽: HEAD 를 refs/linux-verify 에 적고 같은 명령을 WSL 에서 띄운다."""
    head = read_head_commit(REPO)
    if action in ('build', 'all', 'sanitize', 'fuzz'):  # sanitize 도 클론을 되돌린다 — 옮기지 않으면 따로 돌린 sanitize 가 옛 커밋을 짓는다
        run_git_or_raise(['update-ref', 'refs/linux-verify', head], cwd=REPO)
    env = dict(os.environ, MSYS_NO_PATHCONV='1', MSYS2_ARG_CONV_EXCL='*')
    env[HEAD_ENV] = head
    wsl_repo = to_wsl_path(REPO, DISTRO, env)
    # 클론은 refs/linux-verify 를 공통 git 폴더에서 받는다 — 워크트리의 .git 은 Windows 경로를 적은 파일이라 WSL 의 git 이 열지 못한다.
    common_dir = pathlib.Path(run_git_or_raise(['rev-parse', '--path-format=absolute', '--git-common-dir'], cwd=REPO).strip())
    env[GIT_SOURCE_ENV] = to_wsl_path(common_dir, DISTRO, env)
    env['WSLENV'] = ':'.join(filter(None, (os.environ.get('WSLENV'), GIT_SOURCE_ENV, HEAD_ENV)))
    result = run_process(['wsl.exe', '-d', DISTRO, '--', 'python3', f'{wsl_repo}/Scripts', 'linux-verify', '--gpu', gpu, *(['--jobs', str(jobs)] if jobs else []), action, *arguments], capture=False, environment=env)
    if not result.launched:
        print(result.stderr)
    return result.return_code


def run_stage_set(names: Sequence[str], env: dict[str, str], log_name: str, record: bool = False, extra: Sequence[str] = (), report: pathlib.Path | None = None) -> int:
    """단계 이름 묶음을 부분 체인으로 돌린다. 건너뜀 · 실패가 있어도 끝까지 간다 - 없으면 뒤 단계가 돌지 않아 통과로 착각한다."""
    # 이름은 에디터 단계, `/` 가 든 것은 에셋 경로 그대로(게임 단계 — 예: dev/game/automation/rendering/gpu_messages.scenario.xml). 에디터는 에디터 단계만 있을 때 켠다.
    stage_paths = [n if '/' in n else find_editor_stage_id(REPO, n) for n in names]
    editor = [app_arguments.flag('EnableEditor')] if all('/' not in n for n in names) else []
    command = app_arguments.make_stage_run_command(['./App', *editor, app_arguments.flag('unattended')], stage_paths, 'vk', report=report, log_file=f'{log_name}.log')
    return _run_stage_command([*command, *([app_arguments.flag('scenario-update-golden')] if record else []), *extra], env, log_name)


def _run_stage_command(command: Sequence[str], env: dict[str, str], log_name: str) -> int:
    """단계 묶음 명령 하나를 Xvfb 창 인자와 함께 돌린다. 판정은 앱 로그 · 보고라 콘솔 출력은 VERIFY_LOGS 에 남기기만 한다."""
    return run_process([*command, *make_window_arguments()], cwd=pathlib.Path(f'{RELEASE}/Bin'), environment=env, log=pathlib.Path(f'{VERIFY_LOGS}/lt.{log_name}.out'),
                       timeout_seconds=read_script_time_limit('_linuxStageSetSeconds')).return_code


def _run_stage_action(run: LinuxRun, arguments: list[str]) -> int:
    record = '--record' in arguments  # 체인 전체가 못 도는 구간(앞 단계가 멈춤)의 골든을 기록할 때
    # 전역 변수(`-gv_이름=값`)와 테스트 거르개(`-test-filter=…`, 에디터 자체 테스트 하나만)는 앱으로 그대로 넘긴다. 시나리오 사본 없이 좁힐 때 쓴다
    passthrough = ('-gv_', '-test-filter=')
    extra = [a for a in arguments if a.startswith(passthrough)]
    arguments = [a for a in arguments if a != '--record' and not a.startswith(passthrough)]
    require_current_build()
    code = 0
    with Xvfb():
        env = make_scenario_env(run, 99)
        for index, stage_set in enumerate(arguments, 1):
            # 묶음마다 비운 보고 폴더의 부모 보고(JSON)로 판정한다(체인 · bisect 와 같은 근거).
            report = scenario_reports.make_run_report_folder(pathlib.Path(RELEASE), index) / 'report.json'
            rc = run_stage_set(stage_set.split(','), env, 'x_stages', record, extra, report)
            print(f'[{stage_set}] rc={rc}')
            code = print_chain_failures(report) or rc or code
    return code


def _bisect(run: LinuxRun, arguments: list[str]) -> int:
    """이분 탐색 · 단독 쌍 · 최소 묶음은 scenario_reports.bisect_stages(Windows 와 같은 함수). 여기는 Xvfb · 드라이버(make_scenario_env) 실행기와 ctest 목록만 댄다."""
    target = arguments[0]
    pack = arguments[1] if len(arguments) > 1 else 'editor'
    require_current_build()
    with Xvfb():
        env = make_scenario_env(run, 99)
        command = app_arguments.find_chain_command(pathlib.Path(RELEASE), pack, env)
        paths = app_arguments.read_chain_stages(command)
        # 단계 이름은 시나리오 파일의 name 속성, 판정은 실행마다 비운 보고 폴더의 JSON(scenario_bisect 과 같은 함수) — 로그 문구를 읽지 않는다.
        target_index, target_name = scenario_reports.resolve_target({index: scenario_reports.read_scenario_name(path) for index, path in enumerate(paths)}, target)
        run_counter = [0]

        def fails(prefix: list[str]) -> bool:
            run_counter[0] += 1
            run_dir = scenario_reports.make_run_report_folder(pathlib.Path(RELEASE), run_counter[0])
            _run_stage_command(app_arguments.make_stage_run_command(command, prefix + [paths[target_index]], 'vk', report=run_dir / 'report.json', log_file='x_bisect.log'), env, 'x_bisect')
            bad = scenario_reports.stage_failed_in_reports(history_store.read_reports([run_dir]), target_name)
            print(len(prefix), prefix[0] if prefix else '-', '짐' if bad else '통과', flush=True)
            return bad

        return scenario_reports.bisect_stages(paths[:target_index], fails)


def _retry_failed(run: LinuxRun, arguments: list[str]) -> int:
    """마지막 체인 실행에서 진 단계를 다시 돈다 — scenario_reports.retry_failed_stages(Windows 와 같은 함수)에 Xvfb · 드라이버 실행기를 댄다."""
    pack = arguments[0] if arguments else 'editor'
    require_current_build()
    command = app_arguments.find_chain_command(pathlib.Path(RELEASE), pack)
    paths = app_arguments.read_chain_stages(command)
    names = [scenario_reports.read_scenario_name(path) for path in paths]
    log_dir = pathlib.Path(f'{RELEASE}/Testing/Logs')
    folder = scenario_reports.find_latest_per_backend_folder(pathlib.Path(f'{RELEASE}/Bin/{DIR_AUTOMATION}'), set(names), log_dir / f'Scenario.{pack}.log')
    if folder is None:
        print(f'{pack} 의 체인 보고가 없다 - chain {pack} 을 먼저 돌린다')
        return 1
    failed, list_report = scenario_reports.read_chain_failures(folder / history_store.PARENT_REPORT_NAME)
    code_change = scenario_reports.describe_code_change(list_report, pathlib.Path(CLONE))
    print(f'{pack}: {folder} 에서 진 단계 {len(failed)} 개{f" — 코드가 바뀌었다: {code_change}" if code_change else ""}', flush=True)
    with Xvfb():
        env = make_scenario_env(run, 99)
        run_counter = [0]

        def run_stage(stage_paths: list[str], target_name: str, backend: str) -> bool:
            run_counter[0] += 1
            run_dir = scenario_reports.make_run_report_folder(pathlib.Path(RELEASE), run_counter[0])
            _run_stage_command(app_arguments.make_stage_run_command(command, stage_paths, backend, report=run_dir / 'report.json', log_file='x_retry.log'), env, 'x_retry')
            bad = scenario_reports.stage_failed_in_reports(history_store.read_reports([run_dir]), target_name)
            print(backend, len(stage_paths), target_name, '짐' if bad else '통과', flush=True)
            return bad

        return scenario_reports.retry_failed_stages(paths, failed, run_stage, code_change)


def _read_ppm_colors(path: str) -> tuple[int, int, int]:
    """P6 사진의 크기와 표본 색 수입니다."""
    data = pathlib.Path(path).read_bytes()
    tokens, offset = [], 0
    while len(tokens) < 4:
        end = offset
        while data[end] not in b' \n\t\r':
            end += 1
        tokens.append(data[offset:end])
        offset = end + 1
    pixels = data[offset:]
    return int(tokens[1]), int(tokens[2]), len({pixels[i:i + 3] for i in range(0, len(pixels), 21)})


def _goldens() -> int:
    count = 0
    flat = []
    for root, _, files in os.walk(f'{CLONE}/{GOLDEN_ROOT}'):
        for name in files:
            golden = parse_golden_image(name)
            if golden is not None and golden.platform == 'Linux':
                source = str(pathlib.Path(root, name))
                target = source.replace(f'{CLONE}/{GOLDEN_ROOT}', f'{WSL_REPO}/{GOLDEN_ROOT}')
                pathlib.Path(target).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, target)
                count += 1
                width, height, colors = _read_ppm_colors(source)
                if colors <= 3:
                    flat.append(f'{name} {width}x{height} {colors}색')
    print('복사', count)
    print('한 색에 가까운 사진(빈 화면을 기록했을 수 있다 - Windows 골든과 견준다):')
    for line in flat:
        print(' ', line)
    return 0


def run_job(run: LinuxRun, steps: Sequence[tuple[str, str, str, str]]) -> int:
    """
    (제목, 셸 명령, 로그, 단위 케이스 재실행 앞부분 — 단위 실행이 아니면 빈 글) 묶음을 차례로 돌리고 첫 실패 코드를 돌려준다(뒤 단계는 앞 단계를 기다린다 — 서버 기동은 서버 빌드 뒤다).
    출력은 단계마다 한 덩어리로 찍는다. 끝 줄은 셸 grep 이 아니라 `common.log_lines` 가 고른다. 진 단계는 실패 요약에 적는다(단위는 케이스마다).
    """
    for title, command, log, unit_rerun in steps:
        result = run_in_shell(command, capture_output=True, text=True)
        print(f'{title} {result.returncode}', flush=True)
        if result.stdout.strip():
            print(result.stdout.rstrip(), flush=True)
        if unit_rerun:
            print(read_last_result_line(read_log(log)) or f'끝 줄 없음 - {log}', flush=True)
        if result.returncode != 0:
            if unit_rerun:
                record_unit_failures(run, title, log, unit_rerun)
            else:
                record_failure(run, title, 'Exit', next((line for line in result.stdout.splitlines() if line.strip()), f'exit={result.returncode}'), log)
            return result.returncode
    return 0


def split_only_option(arguments: list[str], chains: Sequence[str]) -> tuple[list[str], tuple[str, ...]]:
    """(--only= 를 뺀 인자, 돌 이름). 없으면 모든 이름(unit · server · @p chains — `read_linux_chains`)이다. 모르는 이름은 멈춘다 — 빠뜨린 채 통과로 보지 않게."""
    every = (UNIT_PART, SERVER_PART, *chains)
    values = [a[len(LINUX_ONLY_OPTION):] for a in arguments if a.startswith(LINUX_ONLY_OPTION)]
    rest = [a for a in arguments if not a.startswith(LINUX_ONLY_OPTION)]
    if not values:
        return rest, every
    names = [name for value in values for name in value.split(',') if name]
    unknown = [name for name in names if name not in every]
    if unknown or not names:
        sys.exit(f'{LINUX_ONLY_OPTION} 에 모르는 이름 {unknown} - 고를 수 있는 이름: {", ".join(every)}')
    return rest, tuple(name for name in every if name in names)


def _format_failed_line(failed_parts: Sequence[str], failed_chains: Sequence[str], selected: Sequence[str]) -> str:
    """통과하지 못한 이름 줄. CPU 일이 지면 체인은 돌지 않았으니 고른 체인을 모두 넣는다(다음 --only 가 돌지 않은 체인을 빠뜨리지 않게)."""
    chains = [name for name in selected if name not in (UNIT_PART, SERVER_PART)] if failed_parts else failed_chains
    return LINUX_FAILED_TESTS + ' '.join([*failed_parts, *chains])


def _verify_all(run: LinuxRun, arguments: list[str]) -> tuple[int, str]:
    """묶음 끝 Linux 검증 한 번. Debug 클라이언트는 짓지 않는다 - Release 단위가 키트까지 덮고 단언은 Windows Debug 가 본다. 서버 구성은 렌더러를 빼 여기서만 드러나는 층 위반이 있어 남긴다."""
    code = build_clone(run)
    if code != 0:
        return code, 'LINUX_FAILED'
    arguments, selected = split_only_option(arguments, read_linux_chains())   # 체인 목록은 방금 지은 빌드의 ctest 라벨이다
    head = read_head_commit(pathlib.Path(CLONE))
    server_dir = f'{CLONE}/build/Linux-Server'
    # 시간을 판정하지 않는 CPU 일 두 갈래를 겹친다(Release 단위 ‖ 서버 구성 → 빌드 → 기동 → 단위) — 묶음 검증(preflight.sh 의 cpu 단계)과 같은 원칙이다.
    # 체인(시간 · 그림 판정)은 이것들이 끝난 뒤 혼자 돈다.
    # 단위 실행은 보고(--test-report, 로그 옆 .json)를 남긴다 — 진 케이스를 실패 요약에 한 줄씩 적는다. 앞 실행의 보고를 읽지 않게 먼저 지운다.
    unit, server_unit = f'{VERIFY_LOGS}/lt.unit', f'{VERIFY_LOGS}/srv.unit'
    jobs = [[('Release 단위', f'rm -f {unit}.json; cd {RELEASE} && ./Bin/App --test -unattended --test-report={unit}.json > {unit}.log 2>&1; rc=$?; '
                             f'grep -E "case run|FAILED" {unit}.log | tail -n 6 | cut -c1-160; exit $rc',
              f'{unit}.log', f'cd {RELEASE} && ./Bin/App --test -unattended')],
             [('서버 구성', f'cd {CLONE} && {make_configure_command("Linux-Debug", server_dir, "-DSW_TARGET_TYPE=Server")} > {VERIFY_LOGS}/srv.configure.log 2>&1',
               f'{VERIFY_LOGS}/srv.configure.log', ''),
              # 서버 빌드는 Release 단위 실행과 겹쳐 코어를 절반만 쓴다.
              ('서버 빌드', f'{make_build_command(server_dir, max(1, run.jobs // 2))} > {VERIFY_LOGS}/srv.build.log 2>&1; rc=$?; grep -E "error:|FAILED:|undefined reference" {VERIFY_LOGS}/srv.build.log | head -n 20 | cut -c1-220; exit $rc',
               f'{VERIFY_LOGS}/srv.build.log', ''),
              ('서버 기동', f'cd {server_dir} && timeout {read_script_time_limit("_linuxServerStartSeconds"):g} ./Bin/Server -gv_serverExitAfterTicks=60 > {VERIFY_LOGS}/srv.run.log 2>&1',
               f'{VERIFY_LOGS}/srv.run.log', ''),
              ('서버 단위', f'rm -f {server_unit}.json; cd {server_dir} && timeout {read_script_time_limit("_linuxServerUnitSeconds"):g} ./Bin/Server --test --test-report={server_unit}.json '
                         f'> {server_unit}.log 2>&1; rc=$?; grep -E "case run|FAILED|NO TESTS" {server_unit}.log | cut -c1-140; exit $rc',
               f'{server_unit}.log', f'cd {server_dir} && ./Bin/Server --test')]]
    named_jobs = [(name, steps) for name, steps in zip((UNIT_PART, SERVER_PART), jobs) if name in selected]
    failed_parts = []
    if named_jobs:
        list_code = list(map_in_threads(lambda item: run_job(run, item[1]), named_jobs, len(named_jobs)))
        failed_parts = [name for (name, _), rc in zip(named_jobs, list_code) if rc != 0]
    if failed_parts:
        print(_format_failed_line(failed_parts, [], selected), flush=True)
        return 1, 'LINUX_FAILED'
    # 빠른 실패: 단위 · 서버가 지면 긴 체인을 돌리지 않는다.
    chains = [name for name in selected if name not in (UNIT_PART, SERVER_PART)]
    failed_chains = run_chains(run, chains, '--record' in arguments) if chains else []
    if failed_chains:
        print(_format_failed_line([], failed_chains, selected), flush=True)
        return 1, 'LINUX_FAILED'
    return 0, f'LINUX_OK={head}'


def _verify_server(run: LinuxRun, arguments: list[str]) -> tuple[int, str]:
    """
    `server` — 전용 서버 장비(ARM64 포함, GPU · 화면 없음)에서 이 체크아웃 그대로 setup → 서버 구성 → 빌드 → 단위 → 기동 → 리플레이. 클론 · WSL · Xvfb 를 쓰지 않고 첫 실패에서 멈춘다.
    메모리가 적은 장비는 환경 변수 CMAKE_BUILD_PARALLEL_LEVEL 로 동시 컴파일 수를 줄인다.
    """
    build_dir = REPO / 'build' / LINUX_RELEASE_SERVER_PRESET
    server = build_dir / 'Bin' / 'Server'
    steps = (
        ('setup', lambda: run_process([sys.executable, REPO / 'Scripts', 'setup', '--install'], cwd=REPO, capture=False)),
        ('서버 구성', lambda: run_cmake(['--preset', LINUX_RELEASE_SERVER_PRESET], cwd=REPO, capture=False)),
        ('서버 빌드', lambda: run_cmake(['--build', '--preset', LINUX_RELEASE_SERVER_PRESET], cwd=REPO, capture=False)),
        ('서버 단위', lambda: run_process([server, '--test', f'--test-report={build_dir / "server.unit.json"}'], cwd=build_dir, capture=False,
                                      timeout_seconds=read_script_time_limit('_linuxServerUnitSeconds'))),
        ('서버 기동', lambda: run_process([server, '-gv_serverExitAfterTicks=60'], cwd=build_dir, capture=False,
                                      timeout_seconds=read_script_time_limit('_linuxServerStartSeconds'))),
        ('서버 리플레이', lambda: run_process([sys.executable, REPO / 'Scripts', 'replay-session', 'run', '--preset', LINUX_RELEASE_SERVER_PRESET], cwd=REPO, capture=False)),
    )
    for title, step in steps:
        print(f'== {title}', flush=True)
        result = step()
        if not result.succeeded:
            record_failure(run, title, 'Exit', f'exit={result.return_code}{" 시간 초과" if result.timed_out else ""} {result.stderr.strip()[:200]}')
            return result.return_code or 1, 'SERVER_FAILED'
    return 0, f'SERVER_OK={read_head_commit(REPO)}'


def _report_chain(name: str) -> int:
    return print_failure_report(name, app_arguments.find_chain_command(pathlib.Path(RELEASE), name))


#: 명령 → 그 일(이 실행의 값 `LinuxRun` 과 나머지 인자를 받는다)
ACTIONS = {
    'setup': lambda run, arguments: install_dependencies(),
    'setup-dzn': lambda run, arguments: setup_dzn(),
    'build': lambda run, arguments: build_clone(run),
    'chain': run_chain_action,
    'stages': _run_stage_action,
    'bisect': _bisect,
    'report': lambda run, arguments: _report_chain(arguments[0] if arguments else 'editor'),
    'rerun': _retry_failed,
    'goldens': lambda run, arguments: _goldens(),
    'stop': lambda run, arguments: stop_runs(),
    'all': lambda run, arguments: finish_with_result_line(run, 'LINUX_FAILED', _verify_all, arguments),
    'server': lambda run, arguments: finish_with_result_line(run, 'SERVER_FAILED', _verify_server, arguments),
    'sanitize': lambda run, arguments: finish_with_result_line(run, 'SANITIZE_FAILED', sanitize, arguments),
    'fuzz': lambda run, arguments: finish_with_result_line(run, 'FUZZ_FAILED', fuzz, arguments),
}


class LinuxVerifyCommand(Command):
    name = "linux-verify"
    help = "Linux 빌드 · 체인 · 새니타이저 · 골든 입구(WSL 클론: setup · all · build · chain · stages · rerun · sanitize · goldens …, 서버 장비: server)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument('--gpu', choices=('dzn', 'software'), default=DEFAULT_GPU, help='시나리오 드라이버 — WSL GPU(dzn · d3d12) 또는 소프트웨어(lavapipe · llvmpipe)')
        parser.add_argument('--jobs', type=int, help='빌드가 쓸 코어 수(기본은 WSL 의 코어 수) — 같은 기계에서 다른 빌드가 돌 때 줄인다. 단위 실행과 겹치는 서버 빌드는 그 절반')
        parser.add_argument('action', choices=tuple(ACTIONS))
        parser.add_argument('arguments', nargs=argparse.REMAINDER, help='그 명령의 인자')

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.action in ('stages', 'bisect') and not args.arguments:
            self.parser.error(f'{args.action} 는 단계 이름을 받는다')
        if args.action == 'server':   # 이 체크아웃에서 돈다 — WSL 로 넘기지 않고, 클론 폴더 · 리눅스 PATH 고정(사용자가 둔 cmake 를 잃는다)도 쓰지 않는다
            if is_windows_host():
                self.parser.error('server 는 리눅스 서버 장비에서 돌린다(python3 Scripts linux-verify server). Windows 의 서버 검증은 preflight 다')
            return ACTIONS[args.action](LinuxRun.for_action(args.gpu, args.action, args.arguments, args.jobs), args.arguments)
        if is_windows_host():
            return _run_in_wsl(args.gpu, args.jobs, args.action, args.arguments)
        os.makedirs(VERIFY_LOGS, exist_ok=True)
        os.environ['PATH'] = PATH_LINUX  # git(common.git)도 run_in_shell() 과 같은 도구를 본다 — 물려받은 PATH 에는 git-lfs 가 없어 클론 reset 이 졌다
        return ACTIONS[args.action](LinuxRun.for_action(args.gpu, args.action, args.arguments, args.jobs), args.arguments)

