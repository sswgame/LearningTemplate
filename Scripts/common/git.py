"""
Scripts/common/git.py

git 실행 파일 탐색, git 이 알려 주는 파일 목록, 블롭 읽기(`read_blobs`) — setup(vcpkg 고정) · lint(staged 파일 · 인덱스 블롭) · 에셋 검사가 함께 쓴다.
"""

from __future__ import annotations

import functools
import os
import shutil
import subprocess
from pathlib import Path
from typing import Sequence

from common import HOOK_GIT_ENVIRONMENT
from common.run_process import ProcessResult, run_process, wait_until
from common.host_platform import is_windows_host

MOVE_LOCK_TIMEOUT_SECONDS = 10.0   # IDE 의 git 이 잠깐 잡은 index.lock 이 풀리기를 기다리는 시한


def _resolve_git_executable() -> str | None:
    """
    시스템 PATH 및 Windows 기본 설치 폴더(Program Files, LocalAppData 등)에서 git 실행 파일(git.exe)을 찾습니다.
    (CMake Tools나 IDE 터미널 등 PATH 환경변수가 축소된 환경에서도 Git for Windows를 안정적으로 찾아냅니다.)
    """
    if found_path := shutil.which("git"):
        return found_path

    if is_windows_host():
        # 설치 폴더는 환경 변수가 정본이다 — 경로 리터럴로 대신하면 다른 드라이브에 깐 PC 에서 엉뚱한 곳을 본다.
        # ProgramFiles 는 Windows 가 늘 정의하므로 없으면 환경이 깨진 것이다. 나머지 둘은 없는 PC 가 있다(32비트 · 사용자 설치 안 함).
        if "ProgramFiles" not in os.environ:
            raise RuntimeError("[Git] 환경 변수 ProgramFiles 가 없어 Git 설치 폴더를 찾을 수 없습니다")
        list_install_root = [Path(os.environ["ProgramFiles"])]
        if program_files_x86 := os.environ.get("ProgramFiles(x86)"):
            list_install_root.append(Path(program_files_x86))
        if local_app_data := os.environ.get("LocalAppData"):
            list_install_root.append(Path(local_app_data) / "Programs")
        list_candidate = [root / "Git" / folder / "git.exe" for root in list_install_root for folder in ("cmd", "bin")]
        return next((str(cand.resolve()) for cand in list_candidate if cand.is_file()), None)
    return None


def ensure_git_on_path() -> str | None:
    """
    git 실행 파일을 찾아 프로세스 환경변수(PATH)에 등록하고 실행 파일 경로를 반환합니다.
    (git을 찾지 못한 경우 None을 반환합니다.)
    """
    git_path = _resolve_git_executable()
    if git_path is None:
        return None

    git_dir = str(Path(git_path).parent)
    path_parts = os.environ["PATH"].split(os.pathsep)
    path_lower = {part.lower() for part in path_parts if part}
    if git_dir.lower() not in path_lower:
        os.environ["PATH"] = git_dir + os.pathsep + os.environ["PATH"]
    return git_path


def make_hook_environment() -> dict[str, str]:
    """커밋 훅이 넘긴 저장소 환경 변수(`common.HOOK_GIT_ENVIRONMENT` — 프로세스 시작에 떼어 둔 것)를 되돌린 환경."""
    return {**os.environ, **HOOK_GIT_ENVIRONMENT}


def run_git(args: Sequence[str], *, cwd: Path | None = None) -> ProcessResult:
    """
    Git 명령어를 실행하고 결과를 반환합니다(출력은 UTF-8 — 한글 경로 · 커밋 메시지가 시스템 코드 페이지로 깨지지 않게).

    저장소는 `cwd`(없으면 이 프로세스의 폴더)가 고른다 — 물려받은 `GIT_DIR` · `GIT_INDEX_FILE` · `GIT_WORK_TREE` 등은 `common/__init__.py` 가 프로세스
    시작에 떼어 두었다. Scripts 는 git 을 이 입구(또는 `run_git_in_hook_repository` · `run_git_bytes`)로만 부른다 — 린트 `code-patterns` 의 platformChains 가 subprocess 로 직접 부르는 것을 막는다.
    """
    git_exe = _resolve_git_executable() or "git"
    return run_process([git_exe, *args], cwd=cwd)


def run_git_or_raise(args: Sequence[str], *, cwd: Path | None = None) -> str:
    """`run_git` 의 표준 출력 — 지면 멈춘다(`subprocess.check_output` 을 대신한다)."""
    result = run_git(args, cwd=cwd)
    if result.return_code != 0:
        raise RuntimeError(f"git {' '.join(args)} 실패: {result.stderr.strip() or result.stdout.strip()}")
    return result.stdout


def require_commit_sha(value: object, label: str) -> str:
    """설정의 고정 커밋을 소문자 40 자리 16진수로 돌려준다. 비었거나(태그 · 가지 이름 포함) 꼴이 틀리면 RuntimeError(폴백 없음)."""
    commit = str(value or "").strip().lower()
    if len(commit) != 40 or any(c not in "0123456789abcdef" for c in commit):
        raise RuntimeError(f"[{label}] pinned git commit must be a 40-hex SHA-1 (not a tag or branch): {value!r}")
    return commit


def checkout_pin_commit(repository: Path, commit: str, *, shallow: bool) -> None:
    """
    @p repository(`origin` 이 있는 git 트리)를 @p commit 으로 detach 한다. 그 커밋이 없으면 origin 에서 그 커밋만 받는다(@p shallow 면 깊이 1).
    끝에 `rev-parse HEAD` 가 @p commit 이 아니면 RuntimeError. 태그는 옮겨질 수 있어 커밋으로만 고정한다.
    바뀐 파일이 모두 줄 끝만 다르면 되돌린 뒤 옮긴다 — 전역 `core.autocrlf` 로 받은 트리는 상류가 뒤에 `-text` 를 붙이면 손대지 않아도 그렇게 된다. 내용이 바뀐 파일은 git 이 거절한다.
    """
    folder = str(repository)
    if run_git(["-C", folder, "rev-parse", "HEAD"]).stdout.strip() != commit:
        if run_git_or_raise(["-C", folder, "diff", "--name-only"]).strip() and not run_git_or_raise(["-C", folder, "diff", "--ignore-space-at-eol", "--numstat"]).strip():
            run_git_or_raise(["-C", folder, "checkout", "-q", "--", "."])
        if run_git(["-C", folder, "checkout", "-q", "--detach", commit]).return_code != 0:
            run_git_or_raise(["-C", folder, "fetch", "-q", *(["--depth", "1"] if shallow else []), "origin", commit])
            run_git_or_raise(["-C", folder, "checkout", "-q", "--detach", commit])
    head = run_git(["-C", folder, "rev-parse", "HEAD"]).stdout.strip()
    if head != commit:
        raise RuntimeError(f"[Git] {repository} HEAD is {head or '(none)'}, expected pinned commit {commit}")


@functools.cache
def get_main_working_tree(project_root: Path) -> Path:
    """
    메인 작업 폴더(공통 `.git` 의 부모) — 워크트리에서도 빌드 · 검증 기록(`build/`)은 이 폴더 하나에 있다.
    프로세스 안에서 답이 바뀌지 않아 한 번만 묻는다(묶음 검증 한 번이 열아홉 번 물었다, git 한 번에 50 ms 남짓).
    커밋 훅마다 묻는 값이라 저장소 꼴이 흔한 둘이면 git 을 띄우지 않고 읽는다(gitrepository-layout(5), https://git-scm.com/docs/gitrepository-layout):
    `.git` 이 폴더면 그 부모가 메인 작업 폴더이고, 워크트리의 `.git` 파일은 `gitdir: <그 워크트리의 git 폴더>` 한 줄이며 그 폴더의 `commondir` 이
    공통 `.git` 을(상대 경로면 그 폴더 기준으로) 가리킨다. 그 밖의 꼴(서브모듈 · 환경 변수로 준 저장소)은 git 에 묻는다.
    """
    git_path = project_root / ".git"
    if git_path.is_dir():
        return project_root
    if git_path.is_file():
        head, _, git_folder = git_path.read_text(encoding="utf-8").strip().partition("gitdir: ")
        common_path = project_root / git_folder / "commondir"   # 절대 경로면 뒤의 것이 이긴다
        if head == "" and git_folder and common_path.is_file():
            return (common_path.parent / common_path.read_text(encoding="utf-8").strip()).resolve().parent
    return Path(run_git_or_raise(["rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=project_root).strip()).parent


# Scripts 가 자주 묻는 git 질문. 인자를 자리마다 다시 적으면 `-z` 하나가 빠져 한글 경로가 따옴표에 싸여 나온다.
def read_head_commit(cwd: Path, revision: str = "HEAD") -> str:
    """@p revision(기본 HEAD)의 커밋 sha."""
    return run_git_or_raise(["rev-parse", revision], cwd=cwd).strip()


def find_merge_base(cwd: Path, revision: str, head: str = "HEAD") -> str:
    """@p revision 과 @p head 가 갈라진 커밋. 갈래가 바꾼 몫만 볼 때 쓴다(기준 이름을 그대로 견주면 갈라진 뒤 기준에 쌓인 남의 변화가 섞인다)."""
    return run_git_or_raise(["merge-base", revision, head], cwd=cwd).strip()


def list_tracked_files(cwd: Path, *pathspec: str) -> list[str]:
    """색인에 있는 파일(저장소 기준 `/` 경로). @p pathspec 이 없으면 모두."""
    return [path for path in run_git_or_raise(["ls-files", "-z", "--", *pathspec], cwd=cwd).split("\0") if path]


def list_changed_files(cwd: Path, *revisions: str, pathspec: Sequence[str] = (), diff_filter: str = "") -> list[str]:
    """
    @p revisions 사이(하나면 그 커밋과 작업 트리)에서 바뀐 파일. 옮긴 파일은 옛 경로(지움)와 새 경로(더함) 둘로 나온다(`--no-renames`).
    @p diff_filter 는 `--diff-filter` 값이고 빈 글이면 거르지 않는다.
    """
    option = [f"--diff-filter={diff_filter}"] if diff_filter else []
    return [path for path in run_git_or_raise(["diff", "--name-only", "-z", "--no-renames", *option, *revisions, "--", *pathspec], cwd=cwd).split("\0")
            if path]


def list_tree_changes(cwd: Path, *pathspec: str) -> list[str]:
    """추적 파일의 고친 것 · 무시되지 않은 새 파일(`git status` 의 줄, `git diff` 는 새 파일을 못 본다) — 있으면 그 트리는 HEAD 커밋이 아니다. @p pathspec 이 없으면 모두."""
    return run_git_or_raise(["status", "--porcelain", "--untracked-files=normal", "--", *pathspec], cwd=cwd).splitlines()


def search_tracked_files(cwd: Path, *arguments: str) -> str:
    """`git grep <arguments>` 의 출력. 맞는 줄이 없으면(종료 코드 1) 빈 글이고, 그 밖의 실패는 멈춘다."""
    result = run_git(["grep", *arguments], cwd=cwd)
    if result.return_code == 1 and not result.stderr.strip():
        return ""
    if result.return_code != 0:
        raise RuntimeError(f"git grep {' '.join(arguments)} 실패: {result.stderr.strip() or result.stdout.strip()}")
    return result.stdout


def list_worktrees(cwd: Path) -> list[dict[str, str]]:
    """
    저장소의 워크트리(`git worktree list --porcelain`). 첫 항목이 메인 작업 폴더다.
    칸은 `worktree`(경로) · `HEAD` · `branch`(`refs/heads/…`) · `detached` · `locked`(까닭) 가운데 있는 것이고, 값 없는 칸은 빈 글이다.
    """
    blocks = run_git_or_raise(["worktree", "list", "--porcelain"], cwd=cwd).strip().split("\n\n")
    return [dict(line.partition(" ")[::2] for line in block.splitlines()) for block in blocks]


def move_tracked_file(cwd: Path, old_path: str, new_path: str) -> None:
    """`git mv`. 새 폴더를 만들고, IDE 의 git 이 잠깐 잡은 `index.lock` 은 풀릴 때까지 기다린다(반쯤 옮긴 채 멈추지 않게). 그 밖의 실패는 멈춘다."""
    (cwd / new_path).parent.mkdir(parents=True, exist_ok=True)
    result = ProcessResult(return_code=-1, launched=False)

    def try_move() -> bool:   # 잠금 때문에 졌으면 거짓(다시 한다)
        nonlocal result
        result = run_git(["mv", old_path, new_path], cwd=cwd)
        return result.succeeded or "index.lock" not in result.stderr

    wait_until(try_move, MOVE_LOCK_TIMEOUT_SECONDS, poll_seconds=0.5)
    if not result.succeeded:
        raise RuntimeError(f"git mv {old_path} {new_path} 실패: {result.stderr.strip()}")


def run_git_in_hook_repository(args: Sequence[str], *, cwd: Path) -> ProcessResult:
    """
    물려받은 git 환경 변수를 그대로 둔 git — 커밋 훅 린트가 지금 커밋하는 인덱스를 볼 때만 쓴다. `git commit -a` · `git commit <경로>` 는 임시 인덱스를
    `GIT_INDEX_FILE` 로 넘기므로, 빼면 스테이지 목록 · 블롭이 커밋 내용과 어긋난다. 훅 밖에서는 `run_git` 과 같다.
    """
    git_exe = _resolve_git_executable() or "git"
    return run_process([git_exe, *args], cwd=cwd, environment=make_hook_environment())


def run_git_bytes(args: Sequence[str], *, cwd: Path, input_bytes: bytes, hook_repository: bool) -> tuple[int, bytes, str]:
    """표준 입력을 넘기고 바이트 출력을 받는 git(`cat-file --batch`) — (종료 코드, 출력, 오류 글). 환경은 `hook_repository` 가 고른다(위 두 입구와 같은 뜻)."""
    completed = subprocess.run([_resolve_git_executable() or "git", *args], input=input_bytes, cwd=cwd, capture_output=True, check=False,
                               env=make_hook_environment() if hook_repository else None)
    return completed.returncode, completed.stdout, completed.stderr.decode("utf-8", "replace")


def run_git_bytes_or_raise(args: Sequence[str], *, cwd: Path, input_bytes: bytes = b"", hook_repository: bool) -> bytes:
    """`run_git_bytes` 의 출력. 지면 멈춘다."""
    return_code, output, error = run_git_bytes(args, cwd=cwd, input_bytes=input_bytes, hook_repository=hook_repository)
    if return_code != 0:
        raise RuntimeError(f"git {' '.join(args[:2])} 실패: {error.strip()}")
    return output


def read_blobs(cwd: Path, list_spec: Sequence[str]) -> dict[str, bytes | None]:
    """
    커밋하는 인덱스 저장소(`hook_repository`)에서 `<판>:<경로>`(판이 빈 글이면 인덱스 `:경로`) 들의 내용을 `git cat-file --batch` 한 프로세스로 읽는다. 없는 것은 None.
    없을 때 멈출지 · 건너뛸지와 글 디코딩은 부르는 쪽이 정한다. 커밋 훅 읽기 한도(`lint.list_blob_reads`)가 이 인자 · 표준 입력 꼴을 세므로 꼴을 바꾸지 않는다.
    """
    if not list_spec:
        return {}
    output = run_git_bytes_or_raise(["cat-file", "--batch"], cwd=cwd, input_bytes="".join(f"{spec}\n" for spec in list_spec).encode("utf-8"), hook_repository=True)
    map_blob: dict[str, bytes | None] = {}
    cursor = 0
    for spec in list_spec:
        header_end = output.index(b"\n", cursor)
        header = output[cursor:header_end].split()
        cursor = header_end + 1
        if len(header) != 3:
            map_blob[spec] = None   # `<spec> missing` — 뒤에 내용이 없다
            continue
        size = int(header[2])
        map_blob[spec] = output[cursor:cursor + size] if header[1] == b"blob" else None   # 트리 · 커밋도 내용이 뒤따르므로 건너뛴다
        cursor += size + 1
    return map_blob


def list_hook_repository_paths(args: Sequence[str], *, cwd: Path) -> list[str]:
    """커밋하는 인덱스(`run_git_in_hook_repository`)에서 `-z` 로 찍은 경로 목록. 지면 멈춘다(빈 목록이면 커밋 훅이 검사 없이 통과한다)."""
    result = run_git_in_hook_repository([*args, "-z"], cwd=cwd)
    if result.return_code != 0:
        raise RuntimeError(f"git {' '.join(args)} 실패: {result.stderr.strip()}")
    return [path for path in result.stdout.split("\0") if path]
