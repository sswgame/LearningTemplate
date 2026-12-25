"""WSL 클론(~/LT-linux)을 본 저장소 HEAD 로 옮기고 프리셋을 구성 · 빌드한다(`linux-verify build`, sanitize · fuzz 의 빌드)."""

from __future__ import annotations

import json
import os
import pathlib
import re
import sys
from typing import Sequence

from common.git import read_head_commit, run_git_or_raise
from verify.platform.linux_run import BUILT_COMMIT, CLONE, GIT_SOURCE_ENV, HEAD_ENV, RELEASE, WSL_REPO, LinuxRun, read_log, record_failure, run_in_shell

# all 이 도는 체인은 이 라벨의 ctest 항목이다(Test/Integration/Scenario/CMakeLists.txt 의 `sw_add_scenario_chain_internal( … LINUX … )`). 이름 목록을 손으로 두면
# 체인을 나누거나 이름을 바꿀 때 새 체인이 조용히 빠진다(게임 체인에서 떼어 낸 hub.shooter3dreplay 가 그랬다).
LINUX_CHAIN_LABEL = 'linux-chain'
CHAIN_TEST_PREFIX = 'Scenario.'  # 체인 이름은 ctest 이름의 이 뒤다(`app_arguments.find_chain_command` 와 같은 규칙)
IMPORT_LABEL = 'import'          # 임포트 대조 항목(Test/Integration/CMakeLists.txt)


def sync_clone() -> None:
    """클론을 refs/linux-verify 로 옮긴다. 옮기지 못하면 옛 빌드를 돌리지 않고 멈춘다."""
    # WSL 안에서 바로 부르면 이 체크아웃이 곧 원본이다(워크트리는 Windows 에서 불러야 공통 git 폴더를 안다 — _run_in_wsl).
    source = os.environ.get(GIT_SOURCE_ENV) or WSL_REPO
    # reset 은 추적 안 된 파일을 남긴다 — 커밋하지 않은 옛 기록 골든(.linux.ppm)이 남아 판정 기준이 됐다(geometry_stage 가 옛 마젠타 판과 견줘 졌다).
    # 무시 목록 밖의 추적 안 된 파일을 지워 클론을 커밋 그대로 둔다(임포트 결과 · 빌드는 무시 목록이라 남는다). 기록한 골든은 build 전에 goldens 로 옮긴다.
    clone = pathlib.Path(CLONE)
    run_git_or_raise(['fetch', '-q', source, 'refs/linux-verify'], cwd=clone)
    run_git_or_raise(['reset', '-q', '--hard', 'FETCH_HEAD'], cwd=clone)
    run_git_or_raise(['clean', '-fdq'], cwd=clone)
    print('클론:', run_git_or_raise(['log', '-1', '--format=%h'], cwd=clone).strip())


def require_current_build() -> None:
    """
    chain · stages · bisect 앞: Release 바이너리가 지금 커밋으로 지어졌는지 본다. 아니면 돌리지 않고 멈춘다 — 옛 바이너리가 돌면 고친 테스트가 다시 진다
    (preflight.sh --from 과 같은 틈). 어긋나는 경우: 커밋한 뒤 build 없이 chain, sanitize 가 클론만 새 커밋으로 옮김, 지다 만 build_clone(ninja -k 0 이 일부만 다시 지음).
    스스로 다시 짓지는 않는다 — build 는 클론을 clean 해 옮기지 않은 기록 골든을 지운다.
    """
    built = pathlib.Path(BUILT_COMMIT).read_text(encoding='utf-8').strip() if pathlib.Path(BUILT_COMMIT).exists() else '없음'
    clone_head = read_head_commit(pathlib.Path(CLONE))
    head = os.environ.get(HEAD_ENV) or read_head_commit(pathlib.Path(WSL_REPO))
    if built != clone_head or built != head:
        sys.exit(f'Release 바이너리가 지금 커밋이 아니다 (지은 커밋 {built[:10]} · 클론 {clone_head[:10]} · HEAD {head[:10]}) - build 를 먼저 돌린다(기록한 골든은 그 전에 goldens 로 옮긴다)')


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
    sync_clone()
    rerun = run.make_command('build')
    if _ensure_vcpkg_manifest(_read_debug_cache('VCPKG_INSTALLED_DIR'), run.jobs) is False:
        record_failure(run, 'Linux vcpkg', 'Build', 'vcpkg 설치 실패', f'{CLONE}/build/Linux-Debug.vcpkg.log', rerun)
        return 1
    # 유니티 빌드는 끈다 - TU 하나씩 지어 빠진 include 를 잡는다(유니티 Release 는 Windows 가 짓는다).
    configure = make_configure_command('Linux-Release', RELEASE, '-DSW_ENABLE_UNITY_BUILD=OFF')
    if run_in_shell(f'cd {CLONE} && {configure} > {RELEASE}.configure.log 2>&1').returncode != 0:
        print(f'구성 실패 - {RELEASE}.configure.log')
        record_failure(run, 'Linux-Release configure', 'Build', '구성이 졌다', f'{RELEASE}.configure.log', rerun)
        return 1
    pathlib.Path(BUILT_COMMIT).unlink(missing_ok=True)  # 지다 만 빌드는 어느 커밋의 바이너리도 아니다
    built = run_in_shell(f'{make_build_command(RELEASE, run.jobs)} > {RELEASE}.build.log 2>&1').returncode
    log = pathlib.Path(f'{RELEASE}.build.log').read_text(encoding='utf-8', errors='replace').splitlines()
    for line in [l for l in log if 'error:' in l or 'FAILED:' in l][:40]:
        print(line[:240])
    print('경고', sum('warning:' in l for l in log), '빌드', built)
    if built != 0:
        record_failure(run, 'Linux-Release build', 'Build', next((l for l in log if 'error:' in l or 'FAILED:' in l), f'ninja exit={built}'), f'{RELEASE}.build.log', rerun)
        return built
    pathlib.Path(BUILT_COMMIT).write_text(read_head_commit(pathlib.Path(CLONE)) + '\n', encoding='utf-8')
    # 임포트 산출물과 장부(`import.stamp`)는 Content 에 커밋돼 클론(Git LFS)에 있다 - 장부가 바이트 해시라 다시 임포트하지 않고 대조만 한다(Linux 임포트는 느리다).
    return run_in_shell(f"cd {RELEASE} && ctest -L '^{IMPORT_LABEL}$' 2>&1 | tail -n 1").returncode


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
        record_failure(run, f'{preset} configure', 'Build', '구성이 졌다', f'{build_dir}.configure.log')
        return 1
    if run_in_shell(f'{make_build_command(build_dir, run.jobs, targets)} > {build_dir}.build.log 2>&1').returncode != 0:
        print(f'빌드 실패 - {build_dir}.build.log')
        first = next((line for line in read_log(f'{build_dir}.build.log').splitlines() if 'error:' in line or 'FAILED:' in line), '빌드가 졌다')
        record_failure(run, f'{preset} build', 'Build', first, f'{build_dir}.build.log')
        return 1
    return 0
