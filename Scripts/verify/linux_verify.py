"""
Scripts/verify/linux_verify.py

Linux 검증(py -3 -m Scripts linux-verify <명령>) — WSL 클론에서 빌드 · 시나리오 · 골든 · 단위 테스트를 돌린다.

Windows 에서 부르면 자기를 WSL 에서 다시 띄운다. 창 관리자 없는 Xvfb 안에서 돌아 사용자 화면을 건드리지 않고,
Windows 의 하드웨어 GPU 테스트와 함께 돌려도 된다. 체인은 저마다 자기 Xvfb 에서 동시에 돈다. 이 명령은 클론당 하나만 돌린다.
구획 차례: 바닥(클론 · 도구 자리, 명령 한 번의 값 `LinuxRun`, 셸 줄 실행, 실패 요약 적기) → 클론 맞추기 · 구성 · 빌드 → Xvfb · 드라이버 환경 · 창 인자 → stop →
setup · setup-dzn → 새니타이저 · 퍼저 → 체인 실행과 부모 보고(JSON)로 진 단계 내기 → 명령 · `all` · `server` · 단계 묶음.
진 것(빌드 · 단위 케이스 · 체인 단계 · 새니타이저 · 퍼저)은 생기는 대로 메인 작업 폴더의 실패 요약(build/Verify/failures.*, `verify_record`)에 다시 돌릴 명령과 함께 한 줄씩 적는다.

명령:
  setup                  Xvfb · 글꼴을 sudo 없이 ~/lt-deps 에 푼다(한 번)
  setup-dzn              GPU Vulkan(dzn, Mesa 의 Vulkan-on-D3D12)을 sudo 없이 ~/lt-deps/dzn 에 짓는다(한 번). 시나리오의 기본 드라이버다
  --gpu software         (어느 명령 앞에든) 시나리오를 WSL GPU(dzn Vulkan · d3d12 GL, 기본) 대신 소프트웨어(lavapipe · llvmpipe)로 돌린다
  --jobs N               (어느 명령 앞에든) 빌드가 쓸 코어 수(기본은 WSL 의 코어 수). 같은 기계에서 다른 빌드가 돌 때 줄인다
  build                  클론을 부른 작업 폴더와 같게 맞춰(커밋하지 않은 변경 포함) Linux-Release 를 짓고 임포트 결과를 대조한다
  chain [--record] 이름… Scenario.<이름> 체인을 돌리고 진 단계와 까닭을 낸다(--record 는 .linux 골든 기록)
  stages [--record] 묶음… 쉼표로 이은 단계 묶음을 부분 체인으로 돌린다(예: focus_loss,graph_add_node — 게임 단계는 에셋 경로로)
  bisect 단계 [체인]     체인에서만 지는 단계의 앞 단계를 이분 탐색한다(체인 기본값 editor, 먼저 chain 을 돌려 로그가 있어야 한다)
  report [체인]          마지막 체인 보고(부모 보고 JSON)에서 진 단계와 까닭을 다시 낸다
  rerun [체인]           마지막 체인 보고에서 진 단계를 혼자 → 앞을 붙여 → 이분 탐색으로 다시 돈다(scenario_bisect --rerun-failed 와 같은 함수)
  goldens                클론의 .linux 골든을 본 저장소로 복사하고 한 색인 사진을 알린다
  stop                   돌고 있는 실행을 끝낸다(체인 · 게임 · Xvfb). 게임 프로세스는 이름이 GameThread 로 바뀌어 있다
  all [--record] [--only=이름,…]  build → (Release 단위 ‖ 서버 빌드 · 기동 · 단위) → 모든 체인(병렬, Release · Vulkan). 끝 줄 LINUX_OK=<sha> 가 나와야 그 커밋을 push 한다(어디서 지든 LINUX_FAILED).
                         커밋하지 않은 변경이 있으면 통과해도 LINUX_UNCOMMITTED_OK=<sha>+modified.<해시> 다(그 커밋의 통과가 아니다).
                         빌드 뒤 지면 LINUX_FAILED_TESTS= 줄에 통과하지 못한 이름(unit · server · 체인)을 찍는다. --only 는 빌드 뒤 그 이름만 돈다
  server                 전용 서버 장비(Linux x64 · ARM64, GPU 없음)의 이 체크아웃에서 setup --install → Linux-Release-Server 구성 · 빌드 → 단위 → 기동 → 리플레이(`replay-session run`).
                         WSL 클론을 쓰지 않는다(python3 Scripts linux-verify server). 끝 줄 SERVER_OK=<sha>
  sanitize [address|thread]  새니타이저 Debug(프리셋 Linux-Debug-ASan · Linux-Debug-TSan)로 App 을 짓고 단위 테스트를 돈다. address 는 끝에 퍼저를 타깃마다 30 초. 끝 줄 SANITIZE_OK=<종류>
  fuzz [이름…] [--minutes N]  퍼저(프리셋 Linux-Fuzz, Test/Integration/Fuzz)를 짓고 타깃마다 N 분(기본 0.5) 돌린다. 이름이 없으면 Test/Integration/Fuzz/Seeds 의 모든 타깃. 끝 줄 FUZZ_OK
"""

from __future__ import annotations

import argparse
import contextlib
import dataclasses
import filecmp
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from typing import Any, Callable, Sequence

from common.key_tables import ReportKey, ReportType, read_test_report, read_script_time_limit
from common.host_platform import is_windows_host
from common.project_paths import get_project_root
from verify.verify_record import VerifyFailure, append_failures
from common.content_layout import GOLDEN_ROOT, parse_golden_image, find_editor_stage_id
from common.file_store import file_sha256
from common.git import list_changed_files, list_tracked_files, read_head_commit, run_git, run_git_or_raise
from common.run_process import run_process, spawn_process, wait_until, map_in_threads
from common import app_run
from common.tool_download import DOWNLOAD_STALL_TIMEOUT_SECONDS
from common.app_run import PASSED_RESULTS, read_last_result_line, LINUX_FAILED_TESTS, LINUX_ONLY_OPTION, LINUX_STAGE
from common.project_constants import DIR_AUTOMATION, LINUX_RELEASE_SERVER_PRESET
from verify import verify_record, scenario_bisect
from common.script_command import Command, ScriptContext, run_cmake, to_wsl_path


# ------------------------------------------------------------------------------
# 실행 하나의 자리 · 셸 입구 · 실패 기록
# ------------------------------------------------------------------------------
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
DZN = f'{HOME}/lt-deps/dzn'  # GPU Vulkan(dzn) 을 짓는 자리(`linux-verify setup-dzn`)
DZN_MESA_VERSION = '26.3.3'
DZN_INSTALL = f'{DZN}/install-{DZN_MESA_VERSION}'  # 판을 올리면 옛 판의 설치본을 찾지 못해 멈춘다 — 옛 드라이버로 조용히 돌지 않는다
DZN_MANIFEST = f'{DZN_INSTALL}/share/vulkan/icd.d/dzn_icd.x86_64.json'
# Windows PATH 가 끼면 Windows 도구를 잡는다. 끝의 폴더는 setup 이 sudo 없이 푼 도구(git-lfs — 클론의 git diff 가 부르는 필터)다.
PATH_LINUX = f'/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:{XVFB_ROOT}/usr/bin'
GIT_SOURCE_ENV = 'LT_LINUX_GIT_SOURCE'  # 클론이 받아 올 git 폴더(WSL 경로) — Windows 에서 띄울 때 _run_in_wsl 이 적는다
TREE_ENV = 'LT_LINUX_TREE'  # 부른 작업 폴더의 판(`linux_verify.WorkingTree`)을 적은 JSON 파일 — 워크트리의 .git 은 WSL 의 git 이 열지 못해 Windows 쪽이 적는다
BUILT_TREE = f'{RELEASE}/built-tree.txt'  # Release 를 끝까지 지은 판(`WorkingTree.label`, build 가 쓴다) — 모듈 빌드 스탬프(ModuleBuild.stamp)는 시각만 담아 커밋을 모른다
# 실패 요약(verify_record)에 적는 단계 이름. 묶음 검증이 부르는 명령은 그 단계 이름(preflight_stages 의 LinuxStage 와 같은 상수)으로 적어야
# 실행기가 단계 한 줄을 겹쳐 적지 않는다.
PREFLIGHT_STAGE_BY_ACTION = {'all': LINUX_STAGE}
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

    def failure(self, item: str, category: str, reason: str, log: str = '', rerun: str = '') -> VerifyFailure:
        return VerifyFailure(self.failure_stage, item, category, reason, log=log, rerun=rerun or self.rerun)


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


def _record_failure(run: LinuxRun, item: str, category: str, reason: str, log: str = '', rerun: str = '') -> None:
    record_failures([run.failure(item, category, reason, log, rerun)])


def _read_log(path: str) -> str:
    return pathlib.Path(path).read_text(encoding='utf-8', errors='replace') if pathlib.Path(path).exists() else ''


def record_unit_failures(run: LinuxRun, title: str, log: str, rerun_case: str) -> None:
    """
    진 단위 실행 하나를 적는다. 보고(`--test-report`, 로그 옆의 .json)의 진 케이스마다 한 줄이고 그 케이스 하나만 도는 명령을 붙인다. 보고가 없으면
    (새니타이저 halt_on_error · 크래시로 끝까지 못 감) 로그의 첫 문제 줄로 한 줄이다.
    """
    # 보고 파일이 없는 것만 로그 줄로 넘어간다(앱이 끝까지 못 갔다). 읽지 못하거나 JSON · 형식이 틀린 보고(옛 앱이 쓴 보고 포함)는 그 예외로 멈춘다 —
    # 빈 보고로 바꾸면 진 케이스 목록을 잃고 로그 첫 줄 하나만 남는다.
    try:
        report = read_test_report(pathlib.Path(log).with_suffix('.json'), ReportType.UnitTest)
    except FileNotFoundError:
        report = {}
    list_failure = [run.failure(str(case.get(ReportKey.name, '?')), case.get(ReportKey.failureType) or 'Assertion', (case.get(ReportKey.failures) or [title])[0], log,
                                _make_wsl_command(f'{rerun_case} --test-filter={case.get(ReportKey.name, "")}'))
                    for case in report.get(ReportKey.items, []) if case.get(ReportKey.result) == 'Failed']
    if not list_failure:
        first = next((line for line in _read_log(log).splitlines() if UNIT_PROBLEM.search(line)), f'보고 · 문제 줄 없이 졌다 - {log}')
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


def _finish_with_result_line(run: LinuxRun, failure: str, action: Callable[[LinuxRun, list[str]], tuple[int, str]], arguments: list[str]) -> int:
    """끝 줄이 있는 명령을 돌린다 — action 은 (종료 코드, 끝 줄)을 돌려주므로 끝 줄 없이 지는 길이 없다. 예외(클론 동기화 실패 · sys.exit)로 끝나면 failure 를 찍는다."""
    try:
        code, line = action(run, arguments)
    except BaseException as error:
        print(failure, flush=True)
        _record_failure(run, failure, type(error).__name__, str(error) or type(error).__name__)
        raise
    print(line, flush=True)
    return code


# ------------------------------------------------------------------------------
# WSL 클론 맞추기 · 구성 · 빌드
# ------------------------------------------------------------------------------
# all 이 도는 체인은 이 라벨의 ctest 항목이다(Test/Integration/Scenario/CMakeLists.txt 의 `sw_add_scenario_chain_internal( … LINUX … )`). 이름 목록을 손으로 두면
# 체인을 나누거나 이름을 바꿀 때 새 체인이 조용히 빠진다(게임 체인에서 떼어 낸 체인이 그랬다).
LINUX_CHAIN_LABEL = 'linux-chain'
CHAIN_TEST_PREFIX = 'Scenario.'  # 체인 이름은 ctest 이름의 이 뒤다(`app_run.find_chain_command` 와 같은 규칙)
IMPORT_LABEL = 'import'          # 임포트 대조 항목(Test/Integration/CMakeLists.txt)
MODIFIED_MARK = '+modified.'     # 커밋하지 않은 변경이 든 판의 표시(`WorkingTree.label`)


@dataclasses.dataclass(frozen=True)
class WorkingTree:
    """작업 폴더의 지금 판 — HEAD 커밋과, git 이 보는 파일(추적 파일 · 무시되지 않은 새 파일) 가운데 그 커밋과 다른 것. 부른 작업 폴더와 클론을 같은 함수로 읽어 견준다."""
    commit: str
    written: Sequence[str]     # 고친 파일 · 새 파일
    deleted: Sequence[str]
    executable: Sequence[str]  # 색인이 실행 비트를 준 파일 — Windows 파일 시스템은 그 비트를 모른다
    digest: str                # 다른 파일의 경로와 바이트

    @classmethod
    def read(cls, root: pathlib.Path) -> WorkingTree:
        written = _list_written_files(root)
        deleted = sorted(set(list_changed_files(root, 'HEAD', diff_filter='D')) - set(written))
        lines = [*(f'{path} {file_sha256(root / path)}\n' for path in written), *(f'{path} -\n' for path in deleted)]
        staged = run_git_or_raise(['ls-files', '-s', '-z'], cwd=root).split('\0')
        return cls(read_head_commit(root), written, deleted, [line.partition('\t')[2] for line in staged if line.startswith('100755 ')],
                   hashlib.sha256(''.join(lines).encode('utf-8')).hexdigest()[:12])

    @property
    def changed(self) -> set[str]:
        return {*self.written, *self.deleted}

    @property
    def label(self) -> str:
        """판 하나를 가리키는 글. 커밋 그대로면 그 sha, 커밋하지 않은 변경이 있으면 `<sha>+modified.<해시>` 다."""
        return f'{self.commit}{MODIFIED_MARK}{self.digest}' if self.changed else self.commit


def _list_written_files(root: pathlib.Path, *pathspec: str) -> list[str]:
    """HEAD 와 다른 파일과 무시되지 않은 새 파일(지운 것은 뺀다). 끝이 `/` 인 것은 안에 든 다른 git 저장소라 옮기지 않는다."""
    new_files = run_git_or_raise(['ls-files', '-z', '--others', '--exclude-standard', '--', *pathspec], cwd=root).split('\0')
    return sorted({*list_changed_files(root, 'HEAD', pathspec=pathspec, diff_filter='d'), *(path for path in new_files if path and not path.endswith('/'))})


def read_source_tree() -> WorkingTree:
    """부른 작업 폴더의 판. Windows 에서 띄웠으면 그쪽이 적은 파일(`linux_verify._run_in_wsl`), WSL 안에서 바로 불렀으면 이 체크아웃이다."""
    path = os.environ.get(TREE_ENV)
    return WorkingTree(**json.loads(pathlib.Path(path).read_text(encoding='utf-8'))) if path else WorkingTree.read(REPO)


def read_built_tree() -> str:
    """Release 를 끝까지 지은 판(`WorkingTree.label`). 없으면 빈 글."""
    return _read_log(BUILT_TREE).strip()


def sync_clone() -> WorkingTree:
    """
    클론을 부른 작업 폴더의 판으로 맞추고 그 판을 돌려준다. 맞추지 못하면 옛 소스로 짓지 않고 멈춘다.

    git 은 커밋을 받아 HEAD · 색인만 옮기고, 파일은 커밋한 것이든 아니든 rsync 하나로 옮긴다. 옮길 목록은 두 폴더의 git 이 안다(작업 폴더의 변경 + 클론이 그 커밋과 다른 것) —
    rsync 가 /mnt/d 의 2 만여 파일을 스스로 훑으면 바뀐 것이 없어도 크기 · 시각 비교에 2 분 51 초, 내용 비교에 3 분 59 초가 걸렸다. 끝에 클론의 판을 다시 읽어 견주므로, 커밋으로 적힌 판은 클론의 바이트가 그 커밋과 같다고 git 이 확인한 것이다.
    무시 목록에 든 것(빌드 · Tools · 임포트 결과)은 두 목록에 나오지 않아 남는다.
    """
    source = read_source_tree()
    clone = pathlib.Path(CLONE)
    if read_built_tree() != source.label:
        pathlib.Path(BUILT_TREE).unlink(missing_ok=True)   # 다른 판으로 옮기면 지어 둔 Release 는 클론의 바이너리가 아니다
    _back_up_recorded_goldens(clone)
    # WSL 안에서 바로 부르면 이 체크아웃이 곧 원본이다(워크트리는 Windows 에서 불러야 공통 git 폴더를 안다 — _run_in_wsl).
    # 클론은 얕은 저장소라 깊이와 협상 기준(HEAD)을 주지 않으면 커밋 하나를 받는 데 212 MB 가 다시 왔다(212 초). https://git-scm.com/docs/git-fetch
    if run_git(['cat-file', '-e', source.commit], cwd=clone).return_code != 0:   # 이미 받은 커밋이면 묻지 않는다(소스만 고치며 다시 지을 때)
        run_git_or_raise(['fetch', '-q', '--depth=1', '--negotiation-tip=HEAD', os.environ.get(GIT_SOURCE_ENV) or WSL_REPO, source.commit], cwd=clone)
    run_git_or_raise(['reset', '-q', '--mixed', source.commit], cwd=clone)
    synced = WorkingTree.read(clone)
    for _ in range(2):   # 둘째는 새 .gitignore 가 비로소 드러낸 클론의 파일이 있을 때만 돈다
        if synced.label == source.label:
            break
        _copy_files(source, source.changed | synced.changed)
        synced = WorkingTree.read(clone)
    if synced.label != source.label:
        raise RuntimeError(f'클론이 작업 폴더와 다르다(작업 폴더 {source.label}, 클론 {synced.label}) - 옮기는 동안 파일을 고쳤거나, 작업 폴더의 git 이 커밋과 다른 바이트를 깨끗하다고 본다. '
                           f'한쪽에만 있는 변경: {sorted(source.changed ^ synced.changed)[:10]}')
    print('클론:', source.label)
    if source.changed:
        print(f'커밋하지 않은 변경 {len(source.changed)} 개를 함께 옮겼다 - 이 결과는 커밋 {source.commit[:10]} 의 통과가 아니고 push 판정에 쓰지 않는다')
    return source


def _back_up_recorded_goldens(clone: pathlib.Path) -> None:
    """클론에만 있는 기록 골든(커밋과도 작업 폴더와도 다른 .linux.ppm)을 build/ReplacedGoldens 로 떠 둔다. 바로 뒤의 동기화가 덮거나 지운다 — 남겨 두면 옛 기록이 판정 기준이 된다."""
    recorded = [path for path in _list_written_files(clone, GOLDEN_ROOT) if (golden := parse_golden_image(path)) is not None and golden.platform == 'Linux'
                and not (pathlib.Path(WSL_REPO, path).is_file() and filecmp.cmp(clone / path, pathlib.Path(WSL_REPO, path), shallow=False))]
    if not recorded:
        return
    folder = clone / 'build' / 'ReplacedGoldens' / time.strftime('%Y%m%d-%H%M%S')
    for path in recorded:
        (folder / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(clone / path, folder / path)
    print(f'goldens 로 옮기지 않은 기록 골든 {len(recorded)} 개를 {folder} 에 떠 두었다')


def _copy_files(source: WorkingTree, paths: set[str]) -> None:
    """@p paths 를 작업 폴더와 같게 한다. 작업 폴더에 있는 것은 rsync 로 옮기고 없는 것은 클론에서 지운다(클론의 색인은 이미 그 커밋이다)."""
    clone = pathlib.Path(CLONE)
    present = paths & ((set(list_tracked_files(clone)) - set(source.deleted)) | set(source.written))
    for path in paths - present:
        if (clone / path).is_file():
            (clone / path).unlink()
            for parent in (clone / path).relative_to(clone).parents[:-1]:
                if any((clone / parent).iterdir()):
                    break
                (clone / parent).rmdir()
    # 시각은 옮기지 않는다(--times 없음). 옮긴 파일은 지금 시각을 받아야 한다 — 오래전에 받은 워크트리의 시각을 그대로 두면 ninja 가 이미 지은 .o 보다 옛것으로 보고 다시 짓지 않는다.
    # 내용이 같은 파일은 --checksum 이 건드리지 않아 다시 짓지 않는다. https://download.samba.org/pub/rsync/rsync.1
    copied = run_process(['rsync', '--checksum', '--perms', '--chmod=F644,D755', '--force', '--from0', '--files-from=-', f'{WSL_REPO}/', f'{CLONE}/'],
                         input_text=''.join(f'{path}\0' for path in sorted(present)))
    if not copied.succeeded:
        raise RuntimeError(f'rsync 실패({copied.return_code}): {copied.stderr.strip()[:400]}')
    for path in present & set(source.executable):
        (clone / path).chmod(0o755)


def require_current_build() -> None:
    """
    chain · stages · bisect 앞: Release 바이너리가 부른 작업 폴더의 지금 판으로 지어졌는지 본다. 아니면 돌리지 않고 멈춘다 — 옛 바이너리가 돌면 고친 테스트가 다시 진다
    (preflight.sh --from 과 같은 틈). 어긋나는 경우: 고치거나 커밋한 뒤 build 없이 chain, sanitize 가 클론만 새 판으로 옮김, 지다 만 build_clone(ninja -k 0 이 일부만 다시 지음) —
    뒤의 둘은 기록이 지워져 `없음` 이다.
    """
    built, source = read_built_tree(), read_source_tree().label
    if built != source:
        sys.exit(f'Release 바이너리가 작업 폴더의 지금 판이 아니다 (지은 판 {built or "없음"} · 작업 폴더 {source}) - build 를 먼저 돌린다(기록한 골든은 그 전에 goldens 로 옮긴다)')


def _ensure_vcpkg_manifest(installed_dir: str, jobs: int) -> bool:
    """
    공유 설치본(Linux-Debug 의 vcpkg_installed)이 지금 매니페스트로 깔렸는지 본다. 매니페스트(vcpkg.json)가 바뀌었으면 Linux-Debug 를
    -DSW_VCPKG_FORCE_INSTALL=ON 으로 한 번 다시 구성해 새 포트를 깐다(클론은 혼자 쓰므로 공유 설치본 보호 장치를 넘는다 — linux-verify 스킬 "클론 환경").
    표시는 설치본 안의 매니페스트 해시 파일이다. 깔지 못하면 False(구성 로그 경로를 남긴다).
    """
    stamp = f'{installed_dir}/.sw-manifest.sha256'
    current = run_in_shell(f'sha256sum {CLONE}/vcpkg.json | cut -d" " -f1', capture_output=True, text=True).stdout.strip()
    previous = run_in_shell(f'cat {stamp} 2>/dev/null', capture_output=True, text=True).stdout.strip()
    if current == previous:
        return True
    debug_dir = f'{CLONE}/build/Linux-Debug'
    print(f'vcpkg 매니페스트가 바뀌었다 - {debug_dir} 를 강제 설치로 다시 구성한다(오래 걸릴 수 있다)')
    # 포트 빌드의 동시 작업 수도 같은 상한을 받는다. https://learn.microsoft.com/vcpkg/users/config-environment#vcpkg_max_concurrency
    if run_in_shell(f'VCPKG_MAX_CONCURRENCY={jobs} cmake -S {CLONE} -B {debug_dir} -DSW_VCPKG_FORCE_INSTALL=ON > {debug_dir}.vcpkg.log 2>&1').returncode != 0:
        print(f'vcpkg 설치 실패 - {debug_dir}.vcpkg.log')
        return False
    run_in_shell(f'echo {current} > {stamp}')
    return True


def _read_debug_cache(key: str) -> str:
    """Linux-Debug 캐시의 값 — 다른 구성이 컴파일러 · 툴체인 · 설치본의 절대 경로를 여기서 가져온다(상대 경로면 컴파일러 확인에서 진다)."""
    cache = pathlib.Path(f'{CLONE}/build/Linux-Debug/CMakeCache.txt').read_text(encoding='utf-8', errors='replace')
    return re.search(rf'^{key}:[^=]*=(.*)$', cache, re.M).group(1)


def make_configure_command(preset: str, build_dir: str, definitions: str = '', installed_dir: str | None = None) -> str:
    """
    프리셋을 Linux-Debug 캐시의 컴파일러 · 툴체인 절대 경로로 build_dir 에 구성하는 명령. 구성은 모두 프리셋으로 한다 — 프리셋 없이 다시 구성하면
    프리셋이 되돌리는 값(유도 옵션의 auto, cmake/Modules/Config/AutoOption.cmake)이 옛 캐시에 묶인다.
    """
    return (f'cmake --preset {preset} -S {CLONE} -B {build_dir} {definitions} '
            f'-DCMAKE_C_COMPILER="{_read_debug_cache("CMAKE_C_COMPILER")}" -DCMAKE_CXX_COMPILER="{_read_debug_cache("CMAKE_CXX_COMPILER")}" '
            f'-DCMAKE_TOOLCHAIN_FILE="{_read_debug_cache("CMAKE_TOOLCHAIN_FILE")}" -DVCPKG_INSTALLED_DIR="{installed_dir or _read_debug_cache("VCPKG_INSTALLED_DIR")}"')


def make_build_command(build_dir: str, jobs: int, targets: Sequence[str] = ()) -> str:
    """빌드 폴더를 jobs 개씩 끝까지 짓는 ninja 줄. `-k 0` 이라 한 번에 모든 오류가 나온다(Release · 서버 · 새니타이저 · 퍼저가 함께 쓴다)."""
    return ' '.join(['ninja', '-C', build_dir, '-k', '0', '-j', str(jobs), *targets])


def build_clone(run: LinuxRun) -> int:
    tree = sync_clone()
    rerun = run.make_command('build')
    if _ensure_vcpkg_manifest(_read_debug_cache('VCPKG_INSTALLED_DIR'), run.jobs) is False:
        _record_failure(run, 'Linux vcpkg', 'Build', 'vcpkg 설치 실패', f'{CLONE}/build/Linux-Debug.vcpkg.log', rerun)
        return 1
    # 유니티 빌드는 끈다 - TU 하나씩 지어 빠진 include 를 잡는다(유니티 Release 는 Windows 가 짓는다).
    configure = make_configure_command('Linux-Release', RELEASE, '-DSW_ENABLE_UNITY_BUILD=OFF')
    if run_in_shell(f'cd {CLONE} && {configure} > {RELEASE}.configure.log 2>&1').returncode != 0:
        print(f'구성 실패 - {RELEASE}.configure.log')
        _record_failure(run, 'Linux-Release configure', 'Build', '구성이 졌다', f'{RELEASE}.configure.log', rerun)
        return 1
    pathlib.Path(BUILT_TREE).unlink(missing_ok=True)  # 지다 만 빌드는 어느 판의 바이너리도 아니다
    built = run_in_shell(f'{make_build_command(RELEASE, run.jobs)} > {RELEASE}.build.log 2>&1').returncode
    log = pathlib.Path(f'{RELEASE}.build.log').read_text(encoding='utf-8', errors='replace').splitlines()
    for line in [l for l in log if 'error:' in l or 'FAILED:' in l][:40]:
        print(line[:240])
    print('경고', sum('warning:' in l for l in log), '빌드', built)
    if built != 0:
        _record_failure(run, 'Linux-Release build', 'Build', next((l for l in log if 'error:' in l or 'FAILED:' in l), f'ninja exit={built}'), f'{RELEASE}.build.log', rerun)
        return built
    pathlib.Path(BUILT_TREE).write_text(tree.label + '\n', encoding='utf-8')
    # 임포트 산출물과 장부(`import.stamp`)는 Content 에 커밋돼 클론에 있다 - 장부가 바이트 해시라 다시 임포트하지 않고 대조만 한다(Linux 임포트는 느리다).
    imported = run_in_shell(f"cd {RELEASE} && ctest -L '^{IMPORT_LABEL}$' 2>&1 | tail -n 1").returncode
    return imported or _warm_shaders(run)


def _warm_shaders(run: LinuxRun) -> int:
    """개발 실행이 쓰는 셰이더 변형을 굽는다. 실행은 셰이더를 컴파일하지 않아 굽지 않은 체인은 첫 패스의 PSO 에서 멈춘다(묶음 검증의 `WarmedShaders` 자리). 입력이 같은 것은 셰이더 DDC 에서 끝난다."""
    log = f'{VERIFY_LOGS}/lt.shaderwarm.log'
    command = ' '.join(['./Bin/App', *app_run.make_shader_warm_arguments()])
    code = run_in_shell(f'mkdir -p {VERIFY_LOGS} && cd {RELEASE} && {command} > {log} 2>&1').returncode
    print('셰이더 굽기', code)
    if code != 0:
        _record_failure(run, 'Linux-Release shader warm', 'Exit', next((line for line in _read_log(log).splitlines() if '[Error]' in line), f'exit={code}'), log, run.make_command('build'))
    return code


def read_linux_chains() -> tuple[str, ...]:
    """Release 빌드의 ctest 에서 라벨 linux-chain 인 체인 이름(`Scenario.<체인>` 의 <체인>, ctest 차례). 읽지 못하거나 하나도 없거나 이름 꼴이 다르면 멈춘다."""
    # `-FA .` — 라벨로 고른 항목이 요구하는 고정 단계(FIXTURES_SETUP — `Import.assets`)를 ctest 가 목록에 끼워 넣지 않게 한다. 체인만 남아야 한다.
    # https://cmake.org/cmake/help/latest/manual/ctest.1.html#cmdoption-ctest-FA
    shown = run_in_shell(f"cd {RELEASE} && ctest --show-only=json-v1 -L '^{LINUX_CHAIN_LABEL}$' -FA .", capture_output=True, text=True)
    if shown.returncode != 0:
        sys.exit(f'{RELEASE} 의 ctest 항목을 읽지 못했다: {(shown.stderr or shown.stdout).strip()[:200]}')
    names = [test['name'] for test in json.loads(shown.stdout).get('tests', []) if test.get('command')]
    wrong = [name for name in names if not name.startswith(CHAIN_TEST_PREFIX)]
    if not names or wrong:
        sys.exit(f'라벨 {LINUX_CHAIN_LABEL} 의 체인 항목이 {"없다" if not names else f"{CHAIN_TEST_PREFIX} 로 시작하지 않는다: {wrong}"} - Test/Integration/Scenario/CMakeLists.txt 의 LINUX 를 본다')
    return tuple(name[len(CHAIN_TEST_PREFIX):] for name in names)


def configure_and_build(run: LinuxRun, preset: str, targets: Sequence[str], tsan: bool = False) -> int:
    """Debug 계열 프리셋을 Linux-Debug 캐시의 컴파일러 · 툴체인 절대 경로로 구성하고 targets 를 짓는다(sanitize · fuzz 가 함께 쓴다). 실패면 1."""
    build_dir = f'{CLONE}/build/{preset}'
    # TSan 은 계측한 포트 트리플릿을 따로 깐다.
    if tsan:
        configure = make_configure_command(preset, build_dir, '-DVCPKG_TARGET_TRIPLET=x64-linux-tsan', f'{build_dir}/vcpkg_installed')
    else:
        configure = make_configure_command(preset, build_dir)
    if run_in_shell(f'cd {CLONE} && {configure} > {build_dir}.configure.log 2>&1').returncode != 0:
        print(f'구성 실패 - {build_dir}.configure.log')
        _record_failure(run, f'{preset} configure', 'Build', '구성이 졌다', f'{build_dir}.configure.log')
        return 1
    if run_in_shell(f'{make_build_command(build_dir, run.jobs, targets)} > {build_dir}.build.log 2>&1').returncode != 0:
        print(f'빌드 실패 - {build_dir}.build.log')
        first = next((line for line in _read_log(f'{build_dir}.build.log').splitlines() if 'error:' in line or 'FAILED:' in line), '빌드가 졌다')
        _record_failure(run, f'{preset} build', 'Build', first, f'{build_dir}.build.log')
        return 1
    return 0


# ------------------------------------------------------------------------------
# Xvfb 와 드라이버 환경
# ------------------------------------------------------------------------------
SCREEN = '2560x1440x24'  # 체인의 큰 창이 화면 안에 들어오고, 실제 포인터가 창 밖 가운데에 머문다
WALL_SCALE = '4'  # 소프트웨어 렌더링이라 벽시계 시한을 늘린다(gv_scenarioWallScale)


def make_scenario_env(run: LinuxRun, display: int) -> dict[str, str]:
    # 검증 층(VK_LAYER_KHRONOS_validation)은 드라이버와 상관없이 같은 sudo 없는 사본을 쓴다 — 한쪽에만 주면 다른 쪽 체인이 "검증 층 없음" 경고로 진다.
    layer_libs = f'{HOME}/lt-deps/vl/usr/lib/x86_64-linux-gnu'
    env = dict(os.environ, PATH=PATH_LINUX, DISPLAY=f':{display}', VK_ADD_LAYER_PATH=f'{HOME}/lt-deps/vl/usr/share/vulkan/explicit_layer.d')
    if run.gpu == 'dzn':
        if not pathlib.Path(DZN_MANIFEST).is_file():
            sys.exit(f'dzn {DZN_MESA_VERSION} 이 없다({DZN_MANIFEST}) - setup-dzn 을 먼저 돌린다')
        # dzn 은 libxcb-keysyms 등 시스템에 없는 xcb 라이브러리를 ~/lt-deps/dzn/root 에서 찾는다 — 빠지면 ICD 가 조용히 안 올라와 로더 확장 5 개만 보인다.
        env.update(GALLIUM_DRIVER='d3d12', VK_ICD_FILENAMES=DZN_MANIFEST,
                   LD_LIBRARY_PATH=f'/usr/lib/wsl/lib:{DZN}/root/usr/lib/x86_64-linux-gnu:{layer_libs}')
    else:
        env.update(LIBGL_ALWAYS_SOFTWARE='1', GALLIUM_DRIVER='llvmpipe', VK_ICD_FILENAMES='/usr/share/vulkan/icd.d/lvp_icd.json',
                   LD_LIBRARY_PATH=layer_libs)
    env.pop('WAYLAND_DISPLAY', None)
    return env


def _is_x_display_listening(display: int) -> bool:
    """X 소켓이 연결을 받으면 참 — X 서버가 클라이언트를 받을 준비가 됐다(xdpyinfo 가 하는 연결과 같은 첫걸음).

    추상 소켓을 먼저 본다. WSLg 는 `/tmp/.X11-unix` 를 읽기 전용으로 올려 파일 소켓이 생기지 않고, Xlib · xcb 도 추상 소켓부터 붙는다.
    """
    for address in (f'\0/tmp/.X11-unix/X{display}', f'/tmp/.X11-unix/X{display}'):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as probe:
            try:
                probe.connect(address)
                return True
            except OSError:
                continue
    return False


class Xvfb:
    """체인 동안 화면을 띄운다. 실행 파일에 박힌 xkbcomp 경로를 /tmp/xkb 로 고친 사본을 쓴다(setup)."""

    def __init__(self, display: int = 99) -> None:
        self.display = display

    def __enter__(self) -> Xvfb:
        if not pathlib.Path(f'{XVFB_ROOT}/usr/bin/Xvfb.p').exists():
            sys.exit('Xvfb 가 없다 - setup 을 먼저 돌린다')
        if not pathlib.Path(f'{FONT_DIR}/{FONT_FILE}').exists():
            sys.exit('글꼴이 없다 - setup 을 먼저 돌린다')
        try:
            os.symlink(f'{XVFB_ROOT}/usr/bin', '/tmp/xkb')
        except FileExistsError:
            pass  # 앞 실행이나 함께 뜨는 체인이 이미 만들었다
        env = dict(os.environ, PATH=f'{XVFB_ROOT}/usr/bin:{PATH_LINUX}', LD_LIBRARY_PATH=f'{XVFB_ROOT}/usr/lib/x86_64-linux-gnu')
        with open(f'/tmp/xvfb{self.display}.log', 'w', encoding='utf-8') as log:
            self.process = spawn_process([f'{XVFB_ROOT}/usr/bin/Xvfb.p', f':{self.display}', '-screen', '0', SCREEN, '-xkbdir', f'{XVFB_ROOT}/usr/share/X11/xkb', '-nolisten', 'tcp'],
                                         environment=env, stdout=log, stderr=log)
        # 준비는 X 소켓이 연결을 받는 때다. 앞 실행이 남긴 소켓 파일은 연결을 거부하므로 파일이 있는지로 보지 않는다.
        ready = wait_until(lambda: _is_x_display_listening(self.display), read_script_time_limit('_linuxXvfbStartSeconds'), stop=lambda: self.process.poll() is not None)
        if not ready or self.process.poll() is not None:
            self.__exit__()
            sys.exit(f'Xvfb 가 뜨지 못했다 - /tmp/xvfb{self.display}.log')
        return self

    def __exit__(self, *_: object) -> None:
        self.process.kill()
        self.process.wait()


def _make_window_arguments() -> list[str]:
    """Xvfb 화면 왼쪽 위에 창을 두고, 소프트웨어 렌더링만큼 벽시계 시한을 늘린다."""
    return [app_run.option('WinX', 0), app_run.option('WinY', 0), app_run.variable('gv_scenarioWallScale', WALL_SCALE)]


# ------------------------------------------------------------------------------
# 돌고 있는 검증 프로세스 끝내기
# ------------------------------------------------------------------------------
def is_run_command(command: str) -> bool:
    """명령줄(`/proc/<pid>/cmdline` 의 \\0 을 빈칸으로 바꾼 것)이 이 도구가 띄운 실행인가. 조율자는 `python3 <저장소>/Scripts linux-verify …` 라 파일 이름(linux_verify.py)이 없다."""
    return ('linux_verify.py' in command or ' linux-verify ' in f' {command} ' or 'Xvfb.p' in command or f'{RELEASE}/Bin/' in command
            or re.match(r'\./(App|Server) ', command) is not None)


def _list_own_parents() -> set[int]:
    """이 프로세스와 그 조상의 pid — stop 을 띄운 셸 · 조율자 줄을 품은 부모를 끝내지 않게 뺀다."""
    own = set()
    pid = os.getpid()
    while pid > 1 and pid not in own:
        own.add(pid)
        try:
            pid = int(pathlib.Path(f'/proc/{pid}/stat').read_text(encoding='utf-8', errors='replace').rsplit(')', 1)[1].split()[1])
        except (OSError, ValueError, IndexError):
            break
    return own


def _find_run_processes() -> list[int]:
    """이 도구가 띄운 프로세스의 pid 입니다. 명령줄을 직접 읽는다 - `pkill -f` 는 그 문구를 품은 자기 셸까지 끝낸다."""
    own = _list_own_parents()
    found = []
    for name in os.listdir('/proc'):
        if not name.isdigit() or int(name) in own:
            continue
        try:
            command = pathlib.Path(f'/proc/{name}/cmdline').read_bytes().replace(b'\0', b' ').decode(errors='replace')
        except OSError:
            continue
        if is_run_command(command):
            found.append(int(name))
    return found


def _stop_runs() -> int:
    """돌고 있는 실행을 끝낸다. SIGTERM 을 받은 실행은 Xvfb 를 닫지 못하므로 함께 끝낸다."""
    for sig in (signal.SIGTERM, signal.SIGKILL):
        for pid in _find_run_processes():
            try:
                os.kill(pid, sig)
            except OSError:
                pass  # 그 사이 끝났다
        # 신호를 받은 프로세스가 /proc 에서 사라지면 다음으로 간다. 시한을 넘기면 남은 것에 다음 신호를 보낸다.
        if wait_until(lambda: not _find_run_processes(), read_script_time_limit('_linuxStopSeconds')):
            break
    left = _find_run_processes()
    print('남은 프로세스:', left if left else '없음')
    return 1 if left else 0


# ------------------------------------------------------------------------------
# 의존 설치 · dzn
# ------------------------------------------------------------------------------
XVFB_DEBS = ('git-lfs xvfb xserver-common x11-xkb-utils xkb-data libxfont2 libfontenc1 libunwind8 libxkbfile1 libxtst6 libgl1 libgl1-mesa-dri '
             'libtirpc3t64 libxshmfence1 libpixman-1-0 libxcvt0 libglvnd0 libgbm1 libepoxy0 libxau6 libxdmcp6').split()
DZN_DEBS = ('directx-headers-dev libdrm-dev libdrm2 libpciaccess-dev libpciaccess0 libx11-dev libx11-xcb-dev libx11-xcb1 libxau-dev libxcb-dri2-0-dev '
            'libxcb-dri2-0 libxcb-dri3-0 libxcb-dri3-dev libxcb-glx0-dev libxcb-glx0 libxcb-keysyms1-dev libxcb-keysyms1 libxcb-present-dev '
            'libxcb-present0 libxcb-randr0-dev libxcb-randr0 libxcb-render0-dev libxcb-render0 libxcb-shape0-dev libxcb-shape0 libxcb-shm0-dev '
            'libxcb-shm0 libxcb-sync-dev libxcb-sync1 libxcb-xfixes0-dev libxcb-xfixes0 libxcb1-dev libxdmcp-dev libxext-dev libxext6 libxfixes-dev '
            'libxfixes3 libxrandr-dev libxrandr2 libxrender-dev libxrender1 libxshmfence-dev libxshmfence1 libxxf86vm-dev libxxf86vm1 meson '
            'python3-mako python3-markupsafe python3-packaging python3-yaml vulkan-tools x11proto-dev').split()
DZN_MESON_OPTIONS = ('-Dvulkan-drivers=microsoft-experimental -Dgallium-drivers= -Dplatforms=x11 -Dopengl=false -Dgles1=disabled -Dgles2=disabled '
                     '-Degl=disabled -Dglx=disabled -Dgbm=disabled -Dllvm=disabled -Dvideo-codecs= -Dxmlconfig=disabled -Dzstd=disabled '
                     '-Dbuild-tests=false -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled -Dlibdir=lib -Dbuildtype=release')
# apt 문서는 Acquire::http::Timeout 의 기본값을 적지 않아 여기서 정한다. https://manpages.debian.org/trixie/apt/apt-transport-http.1.en.html
APT_DOWNLOAD = f'apt-get -o Acquire::http::Timeout={DOWNLOAD_STALL_TIMEOUT_SECONDS} -o Acquire::https::Timeout={DOWNLOAD_STALL_TIMEOUT_SECONDS} download'


def _install_dependencies() -> int:
    os.makedirs(f'{HOME}/lt-deps/xvfb', exist_ok=True)
    for package in XVFB_DEBS:
        if run_in_shell(f'cd ~/lt-deps/xvfb && {APT_DOWNLOAD} {package}', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
            print('내려받지 못함:', package)
    run_in_shell('cd ~/lt-deps/xvfb && mkdir -p root && for d in *.deb; do dpkg -x "$d" root; done', check=True)
    binary = pathlib.Path(f'{XVFB_ROOT}/usr/bin/Xvfb').read_bytes()
    patched = pathlib.Path(f'{XVFB_ROOT}/usr/bin/Xvfb.p')
    if b'/usr/bin\x00' not in binary:   # 없는 자리를 바꾸면 조용히 원본과 같은 파일이 되고 xkbcomp 를 /usr/bin 에서 찾다 Xvfb 가 뜨지 못한다
        sys.exit('Xvfb 바이너리에 xkbcomp 폴더 문자열 /usr/bin 이 없다 - 이 판의 Xvfb 는 XVFB_DEBS 판을 맞춘 뒤 다시 깐다')
    patched.write_bytes(binary.replace(b'/usr/bin\x00', b'/tmp/xkb\x00'))
    patched.chmod(0o755)
    os.makedirs(FONT_DIR, exist_ok=True)
    os.makedirs(f'{HOME}/lt-deps/fontdeb', exist_ok=True)
    run_in_shell(f'cd ~/lt-deps/fontdeb && {APT_DOWNLOAD} fonts-liberation fonts-noto-cjk && mkdir -p root && for d in *.deb; do dpkg -x "$d" root; done', check=True, stdout=subprocess.DEVNULL)
    run_in_shell(f'find ~/lt-deps/fontdeb/root \\( -name "LiberationSans-*.ttf" -o -name "NotoSansCJK-Regular.ttc" \\) -exec cp -f {{}} {FONT_DIR}/ \\; && fc-cache -f', check=True)
    print(sorted(os.listdir(FONT_DIR)))
    return 0


def _setup_dzn() -> int:
    """dzn(Mesa microsoft-experimental Vulkan)을 sudo 없이 짓는다: 빌드 의존 deb 를 풀고 Mesa 소스를 받아 meson 으로 DZN_INSTALL 에 설치한다."""
    os.makedirs(f'{DZN}/deb', exist_ok=True)
    for package in DZN_DEBS:
        if run_in_shell(f'cd {DZN}/deb && {APT_DOWNLOAD} {package}', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
            print('내려받지 못함:', package)
    run_in_shell(f'cd {DZN}/deb && mkdir -p {DZN}/root && for d in *.deb; do dpkg -x "$d" {DZN}/root; done', check=True)
    source = f'{DZN}/src/mesa-{DZN_MESA_VERSION}'
    if not pathlib.Path(source).is_dir():
        run_in_shell(f'mkdir -p {DZN}/src && cd {DZN}/src && curl -sSfLO --connect-timeout {DOWNLOAD_STALL_TIMEOUT_SECONDS} --speed-limit 1 --speed-time {DOWNLOAD_STALL_TIMEOUT_SECONDS} https://archive.mesa3d.org/mesa-{DZN_MESA_VERSION}.tar.xz && tar xf mesa-{DZN_MESA_VERSION}.tar.xz', check=True)
    root = f'{DZN}/root/usr'
    env = dict(os.environ, PATH=f'{root}/bin:{PATH_LINUX}', PYTHONPATH=f'{root}/lib/python3/dist-packages',
               PKG_CONFIG_PATH=f'{root}/lib/x86_64-linux-gnu/pkgconfig:{root}/share/pkgconfig', CPATH=f'{root}/include',
               PKG_CONFIG_SYSROOT_DIR=f'{DZN}/root',  # .pc 의 prefix 는 /usr 다 — 하위 헤더 폴더(libdrm · wsl/stubs)의 -I 를 푼 자리로 돌린다. https://man.archlinux.org/man/pkgconf.1.en
               LIBRARY_PATH=f'{root}/lib/x86_64-linux-gnu', LD_LIBRARY_PATH=f'{root}/lib/x86_64-linux-gnu')
    run_in_shell(f'meson setup --wipe {DZN}/build {source} {DZN_MESON_OPTIONS} -Dprefix={DZN_INSTALL} || meson setup {DZN}/build {source} {DZN_MESON_OPTIONS} -Dprefix={DZN_INSTALL}',
                 env=env, check=True)
    run_in_shell(f'ninja -C {DZN}/build install', env=env, check=True)
    print('dzn:', DZN_MANIFEST)
    return 0


# ------------------------------------------------------------------------------
# 새니타이저 · 퍼저
# ------------------------------------------------------------------------------
def sanitize(run: LinuxRun, arguments: list[str]) -> tuple[int, str]:
    """새니타이저 Debug 로 단위 테스트를 돈다(감사 P-8). ASan 은 묶음마다 한 번, TSan 은 주기로 — 수명 · 경쟁 결함의 자동 그물이다."""
    category = arguments[0] if arguments else 'address'
    if category not in ('address', 'thread'):
        return 2, f'sanitize 는 address 또는 thread 다: {category}'
    sync_clone()
    preset = 'Linux-Debug-ASan' if category == 'address' else 'Linux-Debug-TSan'
    build_dir = f'{CLONE}/build/{preset}'
    if configure_and_build(run, preset, ['App'], tsan=category == 'thread') != 0:
        return 1, f'SANITIZE_FAILED={category}'
    # 누수는 처음에는 끈다 — 기준선을 만든 뒤 켠다(감사 P-8 "detect_leaks=0 으로 시작"). 첫 오류에서 멈춰 보고를 읽게 한다.
    options = ('ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1' if category == 'address'
               else f'TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:suppressions={CLONE}/Scripts/verify/TsanSuppressions.txt')
    log = f'{VERIFY_LOGS}/lt.sanitize'
    rc = run_in_shell(f'rm -f {log}.json; cd {build_dir} && {options} ./Bin/App --test -unattended --test-report={log}.json > {log}.log 2>&1; rc=$?; '
               f'grep -E "case run|FAILED|ERROR: (Address|Thread)Sanitizer|runtime error|WARNING: ThreadSanitizer" {log}.log | head -n 20 | cut -c1-200; exit $rc').returncode
    if rc != 0:
        record_unit_failures(run, f'sanitize {category}', f'{log}.log', f'cd {build_dir} && {options} ./Bin/App --test -unattended')
        return rc, f'SANITIZE_FAILED={category} - {log}.log'
    # 퍼저는 ASan 묶음 끝에 타깃마다 30 초 — 클론은 위에서 이미 옮겼다.
    if category == 'address' and _finish_with_result_line(run, 'FUZZ_FAILED', lambda fuzz_run, names: run_fuzz(fuzz_run, names, FUZZ_SMOKE_SECONDS, sync=False), []) != 0:
        return 1, 'SANITIZE_FAILED=fuzz'
    return 0, f'SANITIZE_OK={category}'


FUZZ_SMOKE_SECONDS = 30  # sanitize 끝의 타깃별 시간 — 셋이면 1.5 분(sanitize 단계 합 5 분 안)
FUZZ_FAILURE = re.compile(r'ERROR: (AddressSanitizer|LeakSanitizer|libFuzzer)|runtime error:|deadly signal')
FUZZ_MODULES = re.compile(r'Loaded (\d+) modules')


def evaluate_fuzz_log(text: str) -> str | None:
    """퍼저 로그 하나의 판정입니다. 크래시 · 새니타이저 보고면 그 줄, 커버리지가 실행 파일에만 닿으면(Loaded 모듈 < 2 — 심볼 숨김 결함) 그 까닭, 아니면 None."""
    failure = FUZZ_FAILURE.search(text)
    if failure:
        return failure.group(0)
    loaded = FUZZ_MODULES.search(text)
    if not loaded or int(loaded.group(1)) < 2:
        return 'coverage reaches only the executable (Loaded modules < 2) - is --exclude-libs hiding the libFuzzer callbacks?'
    return None


def run_fuzz(run: LinuxRun, names: list[str], seconds: int, sync: bool = True) -> tuple[int, str]:
    """Linux-Fuzz 를 짓고 타깃마다 seconds 초 돌린다. 자라는 말뭉치는 빌드 폴더의 Bin/Fuzz/<이름>(커밋하지 않는다), 씨앗은 Test/Integration/Fuzz/Seeds/<이름>."""
    if sync:
        sync_clone()
    seeds_root = pathlib.Path(f'{CLONE}/Test/Integration/Fuzz/Seeds')
    names = names or sorted(path.name for path in seeds_root.iterdir() if path.is_dir())
    if configure_and_build(run, 'Linux-Fuzz', [f'Fuzz_{name}' for name in names]) != 0:
        return 1, 'FUZZ_FAILED'
    build_dir = f'{CLONE}/build/Linux-Fuzz'
    failed = []
    for name in names:
        corpus = f'{build_dir}/Bin/Fuzz/{name}'
        log = f'{VERIFY_LOGS}/lt.fuzz.{name}.log'
        os.makedirs(corpus, exist_ok=True)
        # 자라는 말뭉치를 앞에 둔다 — libFuzzer 는 첫 폴더에 새 입력을 쓴다(씨앗 폴더를 더럽히지 않는다).
        # 엔진은 공유 ASan 런타임(libclang_rt.asan.so)으로 짓는다 — 퍼저 실행 파일은 그 런타임을 먼저 싣지 않아 "ASan runtime does not come first" 로 바로 멈췄다. 런타임을 앞에 싣는다.
        preload = f'$(ls {CLONE}/Tools/LLVM/lib/clang/*/lib/x86_64-unknown-linux-gnu/libclang_rt.asan.so | head -n 1)'
        run_in_shell(f'cd {build_dir}/Bin && LD_PRELOAD={preload} ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 ./Fuzz_{name} -max_total_time={seconds} {corpus} {seeds_root / name} > {log} 2>&1')
        reason = evaluate_fuzz_log(pathlib.Path(log).read_text(encoding='utf-8', errors='replace'))
        print(f'fuzz {name}: {"ok" if reason is None else reason} - {log}')
        if reason is not None:
            failed.append(name)
            _record_failure(run, f'Fuzz_{name}', 'Fuzz', reason, log, run.make_command('fuzz', name))
    if failed:
        return 1, 'FUZZ_FAILED=' + ','.join(failed)
    return 0, 'FUZZ_OK'


def fuzz(run: LinuxRun, arguments: list[str]) -> tuple[int, str]:
    """fuzz [이름…] [--minutes N] — 밤새 도는 러너가 없을 때 손으로 오래 돌리는 입구다(러너는 사용자 결정)."""
    minutes = 0.5
    if '--minutes' in arguments:
        index = arguments.index('--minutes')
        minutes = float(arguments[index + 1])
        arguments = arguments[:index] + arguments[index + 2:]
    return run_fuzz(run, arguments, max(1, int(minutes * 60)))


# ------------------------------------------------------------------------------
# 시나리오 체인 실행과 실패 보고
# ------------------------------------------------------------------------------
PARALLEL_CHAINS = 4  # --gpu software(lavapipe)는 코어를 나눠 쓰므로 많이 띄우면 벽시계 시한을 넘긴다


def _find_chain_parent_report(name: str, chain_command: Sequence[str]) -> pathlib.Path | None:
    """마지막 체인 실행의 부모 보고(`parent.json`) 경로. 못 찾으면 None. 고르는 함수는 rerun · Windows 와 같다(`find_latest_per_backend_folder`)."""
    names = [scenario_bisect.read_scenario_name(path) for path in app_run.read_chain_stages(chain_command)]
    folder = scenario_bisect.find_latest_per_backend_folder(pathlib.Path(f'{RELEASE}/Bin/{DIR_AUTOMATION}'), set(names), pathlib.Path(f'{LOGS}/Scenario.{name}.log'))
    return None if folder is None else folder / verify_record.PARENT_REPORT_NAME


def print_chain_failures(parent_path: pathlib.Path | None) -> int:
    """
    부모 보고(JSON) 하나로 진 단계와 까닭(실행기의 판정 값 한 줄)을 내고, 진 단계가 있거나 보고가 없으면 1. 판정은 Windows 와 같은 함수(`read_chain_failures`)다.
    로그 글을 정규식으로 읽으면 문구가 바뀌었을 때 진 단계를 못 세고 통과했다. 그 밖의 경고 · 오류 분류는 로그를 직접 읽는다.
    """
    if parent_path is None or not parent_path.is_file():
        print('  보고 없음:', parent_path or '체인 보고 폴더를 찾지 못했다')
        return 1
    failed, list_report = scenario_bisect.read_chain_failures(parent_path)
    for backend, stage in failed:
        print(f'  {backend} {stage}: {scenario_bisect.describe_stage_failures(list_report, stage)[:190]}')
    print('  진 단계', len(failed))
    return 1 if failed else 0


def _print_failure_report(name: str, chain_command: Sequence[str]) -> int:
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
            chain_command = app_run.find_chain_command(pathlib.Path(RELEASE), name, env)
        except app_run.AppArgumentError:
            return name, 1, '체인 없음'
        # 백엔드마다 프로세스를 나누는 대신 Vulkan 하나만 돈다(GL 교체 단계는 체인 안에서 돈다). 체인 로그 자리는 그대로 둔다(보고 폴더를 고르는 기준).
        command = [*app_run.make_stage_run_command(chain_command, app_run.read_chain_stages(chain_command), 'vk',
                                                         log_file=app_run.read_value(chain_command, 'log-file')), *_make_window_arguments()]
        if record:
            command.append(app_run.flag('scenario-update-golden'))
        started = time.time()
        # 출력은 파일로 남긴다 — 행 감시 · 종료 감시는 stderr 에만 까닭을 적는다. 버리면 "exit 12, 보고 없음" 만 남았다(Linux editor.self_tests).
        console_path = f'{VERIFY_LOGS}/lt.chain.{name}.out'
        result = run_process(command, cwd=pathlib.Path(f'{RELEASE}/Bin'), environment=env, log=pathlib.Path(console_path), timeout_seconds=read_script_time_limit('_linuxChainSeconds'))
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            reported = _print_failure_report(name, chain_command)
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
                        for backend_run in verify_record.read_parent_report(parent_path) if not backend_run.is_skipped()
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


# ------------------------------------------------------------------------------
# linux-verify 명령
# ------------------------------------------------------------------------------
UNIT_PART, SERVER_PART = 'unit', 'server'  # all 의 CPU 일 두 갈래 이름(LINUX_FAILED_TESTS · --only 에 체인 이름과 함께 쓴다)


def _run_in_wsl(gpu: str, jobs: int | None, action: str, arguments: list[str]) -> int:
    """Windows 쪽: 이 작업 폴더의 판을 파일로 적고 같은 명령을 WSL 에서 띄운다."""
    env = dict(os.environ, MSYS_NO_PATHCONV='1', MSYS2_ARG_CONV_EXCL='*')
    wsl_repo = to_wsl_path(REPO, DISTRO, env)
    # 클론은 커밋을 공통 git 폴더에서 받는다 — 워크트리의 .git 은 Windows 경로를 적은 파일이라 WSL 의 git 이 열지 못한다.
    common_dir = pathlib.Path(run_git_or_raise(['rev-parse', '--path-format=absolute', '--git-common-dir'], cwd=REPO).strip())
    env[GIT_SOURCE_ENV] = to_wsl_path(common_dir, DISTRO, env)
    # `/p` 는 Windows 경로를 WSL 경로로 바꿔 넘긴다. https://learn.microsoft.com/windows/wsl/filesystems#share-environment-variables-between-windows-and-wsl-with-wslenv
    env['WSLENV'] = ':'.join(filter(None, (os.environ.get('WSLENV'), GIT_SOURCE_ENV, f'{TREE_ENV}/p')))
    with tempfile.TemporaryDirectory() as folder:
        env[TREE_ENV] = str(pathlib.Path(folder, 'tree.json'))
        pathlib.Path(env[TREE_ENV]).write_text(json.dumps(dataclasses.asdict(WorkingTree.read(REPO))), encoding='utf-8')
        result = run_process(['wsl.exe', '-d', DISTRO, '--', 'python3', f'{wsl_repo}/Scripts', 'linux-verify', '--gpu', gpu, *(['--jobs', str(jobs)] if jobs else []), action, *arguments], capture=False, environment=env)
    if not result.launched:
        print(result.stderr)
    return result.return_code


def run_stage_set(names: Sequence[str], env: dict[str, str], log_name: str, record: bool = False, extra: Sequence[str] = (), report: pathlib.Path | None = None) -> int:
    """단계 이름 묶음을 부분 체인으로 돌린다. 건너뜀 · 실패가 있어도 끝까지 간다 - 없으면 뒤 단계가 돌지 않아 통과로 착각한다."""
    # 이름은 에디터 단계, `/` 가 든 것은 에셋 경로 그대로(게임 단계 — 예: dev/game/automation/rendering/gpu_messages.scenario.xml). 에디터는 에디터 단계만 있을 때 켠다.
    stage_paths = [n if '/' in n else find_editor_stage_id(REPO, n) for n in names]
    editor = [app_run.flag('EnableEditor')] if all('/' not in n for n in names) else []
    command = app_run.make_stage_run_command(['./App', *editor, app_run.flag('unattended')], stage_paths, 'vk', report=report, log_file=f'{log_name}.log')
    return _run_stage_command([*command, *([app_run.flag('scenario-update-golden')] if record else []), *extra], env, log_name)


def _run_stage_command(command: Sequence[str], env: dict[str, str], log_name: str) -> int:
    """단계 묶음 명령 하나를 Xvfb 창 인자와 함께 돌린다. 판정은 앱 로그 · 보고라 콘솔 출력은 VERIFY_LOGS 에 남기기만 한다."""
    return run_process([*command, *_make_window_arguments()], cwd=pathlib.Path(f'{RELEASE}/Bin'), environment=env, log=pathlib.Path(f'{VERIFY_LOGS}/lt.{log_name}.out'),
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
            report = scenario_bisect.make_run_report_folder(pathlib.Path(RELEASE), index) / 'report.json'
            rc = run_stage_set(stage_set.split(','), env, 'x_stages', record, extra, report)
            print(f'[{stage_set}] rc={rc}')
            code = print_chain_failures(report) or rc or code
    return code


def _bisect(run: LinuxRun, arguments: list[str]) -> int:
    """이분 탐색 · 단독 쌍 · 최소 묶음은 scenario_bisect.bisect_stages(Windows 와 같은 함수). 여기는 Xvfb · 드라이버(make_scenario_env) 실행기와 ctest 목록만 댄다."""
    target = arguments[0]
    pack = arguments[1] if len(arguments) > 1 else 'editor'
    require_current_build()
    with Xvfb():
        env = make_scenario_env(run, 99)
        command = app_run.find_chain_command(pathlib.Path(RELEASE), pack, env)
        paths = app_run.read_chain_stages(command)
        # 단계 이름은 시나리오 파일의 name 속성, 판정은 실행마다 비운 보고 폴더의 JSON(scenario_bisect 과 같은 함수) — 로그 문구를 읽지 않는다.
        target_index, target_name = scenario_bisect.resolve_target({index: scenario_bisect.read_scenario_name(path) for index, path in enumerate(paths)}, target)
        run_counter = [0]

        def fails(prefix: list[str]) -> bool:
            run_counter[0] += 1
            run_dir = scenario_bisect.make_run_report_folder(pathlib.Path(RELEASE), run_counter[0])
            _run_stage_command(app_run.make_stage_run_command(command, prefix + [paths[target_index]], 'vk', report=run_dir / 'report.json', log_file='x_bisect.log'), env, 'x_bisect')
            bad = scenario_bisect.stage_failed_in_reports(verify_record.read_reports([run_dir]), target_name)
            print(len(prefix), prefix[0] if prefix else '-', '짐' if bad else '통과', flush=True)
            return bad

        return scenario_bisect.bisect_stages(paths[:target_index], fails)


def _retry_failed(run: LinuxRun, arguments: list[str]) -> int:
    """마지막 체인 실행에서 진 단계를 다시 돈다 — scenario_bisect.retry_failed_stages(Windows 와 같은 함수)에 Xvfb · 드라이버 실행기를 댄다."""
    pack = arguments[0] if arguments else 'editor'
    require_current_build()
    command = app_run.find_chain_command(pathlib.Path(RELEASE), pack)
    paths = app_run.read_chain_stages(command)
    names = [scenario_bisect.read_scenario_name(path) for path in paths]
    log_dir = pathlib.Path(f'{RELEASE}/Testing/Logs')
    folder = scenario_bisect.find_latest_per_backend_folder(pathlib.Path(f'{RELEASE}/Bin/{DIR_AUTOMATION}'), set(names), log_dir / f'Scenario.{pack}.log')
    if folder is None:
        print(f'{pack} 의 체인 보고가 없다 - chain {pack} 을 먼저 돌린다')
        return 1
    failed, list_report = scenario_bisect.read_chain_failures(folder / verify_record.PARENT_REPORT_NAME)
    code_change = scenario_bisect.describe_code_change(list_report, pathlib.Path(CLONE))
    print(f'{pack}: {folder} 에서 진 단계 {len(failed)} 개{f" — 코드가 바뀌었다: {code_change}" if code_change else ""}', flush=True)
    with Xvfb():
        env = make_scenario_env(run, 99)
        run_counter = [0]

        def run_stage(stage_paths: list[str], target_name: str, backend: str) -> bool:
            run_counter[0] += 1
            run_dir = scenario_bisect.make_run_report_folder(pathlib.Path(RELEASE), run_counter[0])
            _run_stage_command(app_run.make_stage_run_command(command, stage_paths, backend, report=run_dir / 'report.json', log_file='x_retry.log'), env, 'x_retry')
            bad = scenario_bisect.stage_failed_in_reports(verify_record.read_reports([run_dir]), target_name)
            print(backend, len(stage_paths), target_name, '짐' if bad else '통과', flush=True)
            return bad

        return scenario_bisect.retry_failed_stages(paths, failed, run_stage, code_change)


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
    출력은 단계마다 한 덩어리로 찍는다. 끝 줄은 셸 grep 이 아니라 `common.app_run` 가 고른다. 진 단계는 실패 요약에 적는다(단위는 케이스마다).
    """
    for title, command, log, unit_rerun in steps:
        result = run_in_shell(command, capture_output=True, text=True)
        print(f'{title} {result.returncode}', flush=True)
        if result.stdout.strip():
            print(result.stdout.rstrip(), flush=True)
        if unit_rerun:
            print(read_last_result_line(_read_log(log)) or f'끝 줄 없음 - {log}', flush=True)
        if result.returncode != 0:
            if unit_rerun:
                record_unit_failures(run, title, log, unit_rerun)
            else:
                _record_failure(run, title, 'Exit', next((line for line in result.stdout.splitlines() if line.strip()), f'exit={result.returncode}'), log)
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
    built = read_built_tree()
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
    return 0, f'LINUX_UNCOMMITTED_OK={built}' if MODIFIED_MARK in built else f'LINUX_OK={built}'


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
            _record_failure(run, title, 'Exit', f'exit={result.return_code}{" 시간 초과" if result.timed_out else ""} {result.stderr.strip()[:200]}')
            return result.return_code or 1, 'SERVER_FAILED'
    return 0, f'SERVER_OK={read_head_commit(REPO)}'


def _report_chain(name: str) -> int:
    return _print_failure_report(name, app_run.find_chain_command(pathlib.Path(RELEASE), name))


#: 명령 → 그 일(이 실행의 값 `LinuxRun` 과 나머지 인자를 받는다)
ACTIONS = {
    'setup': lambda run, arguments: _install_dependencies(),
    'setup-dzn': lambda run, arguments: _setup_dzn(),
    'build': lambda run, arguments: build_clone(run),
    'chain': run_chain_action,
    'stages': _run_stage_action,
    'bisect': _bisect,
    'report': lambda run, arguments: _report_chain(arguments[0] if arguments else 'editor'),
    'rerun': _retry_failed,
    'goldens': lambda run, arguments: _goldens(),
    'stop': lambda run, arguments: _stop_runs(),
    'all': lambda run, arguments: _finish_with_result_line(run, 'LINUX_FAILED', _verify_all, arguments),
    'server': lambda run, arguments: _finish_with_result_line(run, 'SERVER_FAILED', _verify_server, arguments),
    'sanitize': lambda run, arguments: _finish_with_result_line(run, 'SANITIZE_FAILED', sanitize, arguments),
    'fuzz': lambda run, arguments: _finish_with_result_line(run, 'FUZZ_FAILED', fuzz, arguments),
}


class LinuxVerifyCommand(Command):
    name = "linux-verify"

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
        os.environ['PATH'] = PATH_LINUX  # git(common.git)도 run_in_shell() 과 같은 도구를 본다 — 물려받은 PATH 에는 git-lfs 가 없어 클론의 git 이 졌다
        return ACTIONS[args.action](LinuxRun.for_action(args.gpu, args.action, args.arguments, args.jobs), args.arguments)
