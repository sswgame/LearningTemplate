"""Linux 검증(`linux-verify`)의 바닥 — 클론 · 도구 자리, 명령 한 번의 값(`LinuxRun`), 셸 줄 실행, 실패 요약 적기. 나머지 `linux_*.py` 가 이것만 쓴다."""

from __future__ import annotations

import dataclasses
import os
import pathlib
import re
import subprocess
from typing import Any, Callable, Sequence

from common.key_tables import ReportKey, ReportKind, read_test_report
from common.host_platform import is_windows_host
from common.project_paths import get_project_root
from verify.verify_record import VerifyFailure, append_failures

DISTRO = 'Ubuntu-26.04'
REPO = get_project_root()
# 저장소의 WSL 경로 — WSL 안에서는 이 파일의 자리가 곧 그 경로다(/mnt/<드라이브>/…, 체크아웃 위치를 고정하지 않는다).
# Windows 쪽은 쓰지 않고 다시 띄울 때 `wslpath -a` 로 구해 넘긴다(_run_in_wsl). 예전에는 /mnt/d/… 로 고정해 다른 드라이브 · 위치의 클론에서 다른 트리를 가리켰다.
WSL_REPO = None if is_windows_host() else REPO.as_posix()
HOME = str(pathlib.Path.home())
CLONE = f'{HOME}/LT-linux'
RELEASE = f'{CLONE}/build/Linux-Release'
LOGS = f'{RELEASE}/Testing/Logs'
VERIFY_LOGS = f'{CLONE}/build/VerifyLogs'  # 단위 · 서버 · 새니타이저 · 퍼저 로그 — /tmp 는 WSL 이 쉬면 지워져 진 까닭을 잃는다
XVFB_ROOT = f'{HOME}/lt-deps/xvfb/root'
FONT_DIR = f'{HOME}/.local/share/fonts'
FONT_FILE = 'LiberationSans-Regular.ttf'  # 카탈로그가 찾는 Linux 글꼴(Content/engine/resource/fonts/font_catalog.xml)
DZN = f'{HOME}/lt-deps/dzn'  # GPU Vulkan(dzn) 을 지은 자리(`linux-verify setup-dzn`)
# Windows PATH 가 끼면 Windows 도구를 잡는다. 끝의 폴더는 setup 이 sudo 없이 푼 도구(git-lfs — 클론의 git diff 가 부르는 필터)다.
PATH_LINUX = f'/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:{XVFB_ROOT}/usr/bin'
GIT_SOURCE_ENV = 'LT_LINUX_GIT_SOURCE'  # 클론이 받아 올 git 폴더(WSL 경로) — Windows 에서 띄울 때 _run_in_wsl 이 적는다
TREE_ENV = 'LT_LINUX_TREE'  # 부른 작업 폴더의 판(`linux_clone.WorkingTree`)을 적은 JSON 파일 — 워크트리의 .git 은 WSL 의 git 이 열지 못해 Windows 쪽이 적는다
BUILT_TREE = f'{RELEASE}/built-tree.txt'  # Release 를 끝까지 지은 판(`WorkingTree.label`, build 가 쓴다) — 모듈 빌드 스탬프(ModuleBuild.stamp)는 시각만 담아 커밋을 모른다
# 실패 요약(verify_record)에 적는 단계 이름. 묶음 검증이 부르는 명령은 그 단계 이름(preflight_stages 의 LinuxStage)으로 적어야
# 실행기가 단계 한 줄을 겹쳐 적지 않는다(test_linux_verify 가 이름이 같은지 본다).
PREFLIGHT_STAGE_BY_ACTION = {'all': 'linux'}
UNIT_PROBLEM = re.compile(r'\[  FAILED  \]|ERROR: \w+Sanitizer|runtime error|WARNING: ThreadSanitizer')
# 시나리오 드라이버. 기본은 WSL 의 GPU 다: Vulkan 은 직접 지은 dzn(시스템 Mesa 에 없다 — setup-dzn), GL 은 시스템 Mesa 의 d3d12 gallium.
# dzn 은 Vulkan 1.2 까지다(엔진 요구 1.2). `--gpu software` 는 lavapipe · llvmpipe(느리지만 GPU 없는 곳에서도 돈다).
DEFAULT_GPU = 'dzn'


@dataclasses.dataclass(frozen=True)
class LinuxRun:
    """명령 한 번의 값: 드라이버, 실패 요약에 적는 단계 이름, 이 실행을 그대로 다시 띄우는 명령. `LinuxVerifyCommand.run` 이 한 번 만들어 일마다 넘긴다."""
    gpu: str = DEFAULT_GPU
    failure_stage: str = 'linux-verify'
    rerun: str = 'py -3 -m Scripts linux-verify'
    jobs: int = dataclasses.field(default_factory=lambda: os.cpu_count() or 1)  # 빌드가 쓸 코어 수(--jobs)

    @classmethod
    def for_action(cls, gpu: str, action: str, arguments: Sequence[str], jobs: int | None = None) -> LinuxRun:
        words = _make_linux_words(gpu, action, *arguments)
        return cls(gpu, PREFLIGHT_STAGE_BY_ACTION.get(action, f'linux-verify {action}'), words, *([jobs] if jobs else []))

    def make_command(self, *words: str) -> str:
        """Windows 저장소 루트에서 그대로 돌리는 linux-verify 명령(실패 요약의 다시 돌릴 명령)."""
        return _make_linux_words(self.gpu, *words)

    def failure(self, item: str, kind: str, reason: str, log: str = '', rerun: str = '') -> VerifyFailure:
        return VerifyFailure(self.failure_stage, item, kind, reason, log=log, rerun=rerun or self.rerun)


def _make_linux_words(gpu: str, *words: str) -> str:
    return ' '.join(['py -3 -m Scripts linux-verify', *(['--gpu', gpu] if gpu != DEFAULT_GPU else []), *words])


def _make_wsl_command(command: str) -> str:
    """WSL 클론에서 돌 셸 명령을 Windows 에서 띄우는 꼴."""
    return f"wsl -d {DISTRO} -- bash -c '{command}'"


def record_failures(list_failure: list[VerifyFailure]) -> None:
    """
    실패를 묶음 검증의 실패 요약(build/Verify/failures.*)에 곧바로 덧붙인다. 파일은 메인 작업 폴더의 것이다 — Windows 에서 띄웠으면 공통 git 폴더(.git)의 부모,
    WSL 에서 바로 불렀으면 이 체크아웃. 묶음 검증 밖의 단독 실행도 같은 파일에 덧붙는다(changed 단독 실행과 같다).
    """
    source = pathlib.Path(os.environ.get(GIT_SOURCE_ENV) or REPO / '.git')
    append_failures(source.parent if source.name == '.git' else REPO, list_failure)


def record_failure(run: LinuxRun, item: str, kind: str, reason: str, log: str = '', rerun: str = '') -> None:
    record_failures([run.failure(item, kind, reason, log, rerun)])


def read_log(path: str) -> str:
    return pathlib.Path(path).read_text(encoding='utf-8', errors='replace') if pathlib.Path(path).exists() else ''


def record_unit_failures(run: LinuxRun, title: str, log: str, rerun_case: str) -> None:
    """
    진 단위 실행 하나를 적는다. 보고(`--test-report`, 로그 옆의 .json)의 진 케이스마다 한 줄이고 그 케이스 하나만 도는 명령을 붙인다. 보고가 없으면
    (새니타이저 halt_on_error · 크래시로 끝까지 못 감) 로그의 첫 문제 줄로 한 줄이다.
    """
    # 보고 파일이 없는 것만 로그 줄로 넘어간다(앱이 끝까지 못 갔다). 읽지 못하거나 JSON · 형식이 틀린 보고(옛 앱이 쓴 보고 포함)는 그 예외로 멈춘다 —
    # 빈 보고로 바꾸면 진 케이스 목록을 잃고 로그 첫 줄 하나만 남는다.
    try:
        report = read_test_report(pathlib.Path(log).with_suffix('.json'), ReportKind.UnitTest)
    except FileNotFoundError:
        report = {}
    list_failure = [run.failure(str(case.get(ReportKey.name, '?')), case.get(ReportKey.failureKind) or 'Assertion', (case.get(ReportKey.failures) or [title])[0], log,
                                _make_wsl_command(f'{rerun_case} --test-filter={case.get(ReportKey.name, "")}'))
                    for case in report.get(ReportKey.items, []) if case.get(ReportKey.result) == 'Failed']
    if not list_failure:
        first = next((line for line in read_log(log).splitlines() if UNIT_PROBLEM.search(line)), f'보고 · 문제 줄 없이 졌다 - {log}')
        list_failure = [run.failure(title, 'Exit', first, log)]
    record_failures(list_failure)


def run_in_shell(command: str, **kwargs: Any) -> subprocess.CompletedProcess:
    """셸 줄(파이프 · `&&` · 리디렉션)을 bash 로 돌린다. run_process 는 셸 줄 · `check=True` 예외를 받지 않아 여기는 subprocess 를 그대로 쓴다.
    Linux 검증의 셸 줄 입구다(`env` 를 주지 않으면 리눅스 PATH 만 바꾼 환경)."""
    kwargs.setdefault('env', dict(os.environ, PATH=PATH_LINUX))
    return subprocess.run(make_shell_line(command), shell=True, executable='/bin/bash', **kwargs)


def make_shell_line(command: str) -> str:
    """`set -o pipefail` 을 앞에 붙인 셸 줄 — 없으면 `ctest … | tail -n 1` 의 종료 코드가 tail 것이라 진 ctest 가 통과로 읽혔다."""
    return f'set -o pipefail; {command}'


def finish_with_result_line(run: LinuxRun, failure: str, action: Callable[[LinuxRun, list[str]], tuple[int, str]], arguments: list[str]) -> int:
    """끝 줄이 있는 명령을 돌린다 — action 은 (종료 코드, 끝 줄)을 돌려주므로 끝 줄 없이 지는 길이 없다. 예외(클론 동기화 실패 · sys.exit)로 끝나면 failure 를 찍는다."""
    try:
        code, line = action(run, arguments)
    except BaseException as error:
        print(failure, flush=True)
        record_failure(run, failure, type(error).__name__, str(error) or type(error).__name__)
        raise
    print(line, flush=True)
    return code
