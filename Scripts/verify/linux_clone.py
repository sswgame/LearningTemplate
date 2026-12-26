"""WSL 클론(~/LT-linux)을 부른 작업 폴더와 같게 맞추고 프리셋을 구성 · 빌드한다(`linux-verify build`, sanitize · fuzz 의 빌드)."""

from __future__ import annotations

import dataclasses
import filecmp
import hashlib
import json
import os
import pathlib
import re
import shutil
import sys
import time
from typing import Sequence

from common.content_layout import GOLDEN_ROOT, parse_golden_image
from common.file_store import file_sha256
from common.git import list_changed_files, list_tracked_files, read_head_commit, run_git, run_git_or_raise
from common.run_process import run_process
from verify.linux_run import BUILT_TREE, CLONE, GIT_SOURCE_ENV, RELEASE, REPO, TREE_ENV, WSL_REPO, LinuxRun, read_log, record_failure, run_in_shell

# all 이 도는 체인은 이 라벨의 ctest 항목이다(Test/Integration/Scenario/CMakeLists.txt 의 `sw_add_scenario_chain_internal( … LINUX … )`). 이름 목록을 손으로 두면
# 체인을 나누거나 이름을 바꿀 때 새 체인이 조용히 빠진다(게임 체인에서 떼어 낸 hub.shooter3dreplay 가 그랬다).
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
    return read_log(BUILT_TREE).strip()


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
        record_failure(run, 'Linux vcpkg', 'Build', 'vcpkg 설치 실패', f'{CLONE}/build/Linux-Debug.vcpkg.log', rerun)
        return 1
    # 유니티 빌드는 끈다 - TU 하나씩 지어 빠진 include 를 잡는다(유니티 Release 는 Windows 가 짓는다).
    configure = make_configure_command('Linux-Release', RELEASE, '-DSW_ENABLE_UNITY_BUILD=OFF')
    if run_in_shell(f'cd {CLONE} && {configure} > {RELEASE}.configure.log 2>&1').returncode != 0:
        print(f'구성 실패 - {RELEASE}.configure.log')
        record_failure(run, 'Linux-Release configure', 'Build', '구성이 졌다', f'{RELEASE}.configure.log', rerun)
        return 1
    pathlib.Path(BUILT_TREE).unlink(missing_ok=True)  # 지다 만 빌드는 어느 판의 바이너리도 아니다
    built = run_in_shell(f'{make_build_command(RELEASE, run.jobs)} > {RELEASE}.build.log 2>&1').returncode
    log = pathlib.Path(f'{RELEASE}.build.log').read_text(encoding='utf-8', errors='replace').splitlines()
    for line in [l for l in log if 'error:' in l or 'FAILED:' in l][:40]:
        print(line[:240])
    print('경고', sum('warning:' in l for l in log), '빌드', built)
    if built != 0:
        record_failure(run, 'Linux-Release build', 'Build', next((l for l in log if 'error:' in l or 'FAILED:' in l), f'ninja exit={built}'), f'{RELEASE}.build.log', rerun)
        return built
    pathlib.Path(BUILT_TREE).write_text(tree.label + '\n', encoding='utf-8')
    # 임포트 산출물과 장부(`import.stamp`)는 Content 에 커밋돼 클론에 있다 - 장부가 바이트 해시라 다시 임포트하지 않고 대조만 한다(Linux 임포트는 느리다).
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
