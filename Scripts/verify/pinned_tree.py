"""
Scripts/verify/pinned_tree.py

떼어 띄운 단계의 입력을 검증한 커밋에 묶는다. 그 단계는 묶음 검증이 끝난 뒤에도 돌아, 그사이 메인 작업 폴더가 다음 묶음으로 옮겨 가면 두 커밋이 섞인 결과를 낸다
(2026-12-28 tidy 가 도는 17 분 사이 main 이 빨리감기돼 43 TU 가 "no such file" 로 지고 진단의 줄 · 열이 어긋났다).
상용 CI 의 분석 잡이 고정 리비전을 제 작업 공간에 받는 것과 같다(언리얼 Horde 의 작업 공간 동기화, GitHub Actions 의 actions/checkout).

- `hold_pinned_tree`: 그 커밋의 파일을 푼 떼어 낸 워크트리. 메인 작업 폴더가 바뀌어도 그대로다.
- `list_include_folders` · `compute_folder_digest`: 고정하지 못하는 입력(빌드 폴더의 생성 헤더)이 도는 동안 그대로였는지 견줄 값.
- `find_head_drift`: 메인 작업 폴더를 그대로 읽는 단계가 끝에서 묻는다 — HEAD 가 옮겨 가 그 단계의 입력이 바뀌었나.
"""

from __future__ import annotations

import contextlib
import hashlib
import shutil
import tempfile
from pathlib import Path
from typing import Iterable, Iterator, Sequence

from common.file_store import file_sha256
from common.git import read_head_commit, run_git, run_git_or_raise
from common.include_graph import read_database, unquote_argument
from verify.verify_record import list_stage_input_changes

PINNED_TREE_FOLDER = Path(tempfile.gettempdir()) / "sw-pinned-tree"   # 그 아래 메인 작업 폴더마다 하나(경로 해시). 메인 작업 폴더 안에 두면 build · Tools 경로 규칙(`rewrite_command` · `ResultCache`)과 코드 색인에 섞인다


def find_pinned_tree(main_root: Path) -> Path:
    """@p main_root 의 고정한 트리 자리. 떼어 띄운 단계는 잠금 하나로 한 번에 하나만 돌아 자리도 하나다."""
    return PINNED_TREE_FOLDER.resolve() / hashlib.sha256(str(main_root.resolve()).lower().encode("utf-8")).hexdigest()[:12]


def _remove_pinned_tree(main_root: Path, tree: Path) -> None:
    """트리와 그 워크트리 등록을 지운다. 등록되지 않은 폴더(죽은 실행의 찌꺼기)면 git 이 거절하므로 폴더는 따로 지운다."""
    run_git(["worktree", "remove", "--force", str(tree)], cwd=main_root)
    shutil.rmtree(tree, ignore_errors=True)


@contextlib.contextmanager
def hold_pinned_tree(main_root: Path, sha: str, list_pattern: Sequence[str]) -> Iterator[Path]:
    """
    @p sha 의 추적 파일을 푼 떼어 낸 워크트리를 만들어 주고, 나갈 때 지운다. 메인 작업 폴더의 HEAD · 파일이 그사이 바뀌어도 이 트리는 그 커밋 그대로다.
    @p list_pattern 은 풀 경로를 고르는 sparse-checkout 줄이다(https://git-scm.com/docs/git-sparse-checkout 의 non-cone 꼴 — 뒤 줄이 이긴다).
    풀지 않은 파일은 git 이 바뀐 것으로 보지 않아 `git diff` 로 범위를 고르는 도구가 그대로 돈다. 앞 실행이 죽어 남긴 트리는 먼저 지운다. 만들지 못하면 RuntimeError.
    shortcut: 실행마다 새로 푼다(2026-12-28 빌드가 코어를 다 쓰는 중에 12698 파일 · 176 MB 를 136 초, 지우기 12 초), 이 시간이 tidy 몫에서 커지면 트리를 남겨 `checkout --detach` 로 바뀐 파일만 옮긴다.
    """
    tree = find_pinned_tree(main_root)
    _remove_pinned_tree(main_root, tree)
    tree.parent.mkdir(parents=True, exist_ok=True)
    # --force: 폴더만 사라지고 등록이 남은 트리(임시 폴더 정리)를 덮는다. --no-checkout: 고르는 줄을 적기 전에 전부 풀지 않는다.
    run_git_or_raise(["worktree", "add", "--quiet", "--force", "--detach", "--no-checkout", str(tree), sha], cwd=main_root)
    try:
        run_git_or_raise(["sparse-checkout", "set", "--no-cone", *list_pattern], cwd=tree)
        run_git_or_raise(["checkout", "--quiet", "--detach", sha], cwd=tree)
        yield tree
    finally:
        _remove_pinned_tree(main_root, tree)


def list_include_folders(main_root: Path, preset: str) -> list[str]:
    """
    @p preset 컴파일 DB 의 포함 폴더 가운데 메인 작업 폴더 아래 것(저장소 기준 `/` 경로, 정렬). TU 가 저장소 · 빌드 폴더의 어디를 읽는지는 이 DB 가 정본이라
    고정한 트리에 풀 폴더와 지켜볼 빌드 폴더를 따로 적지 않는다.
    """
    from lint.tool_checks import INCLUDE_DIR_PATTERN   # clang-tidy 명령을 읽는 꼴의 정본. 묶음 검증의 시작이 tidy 모듈(에셋 표 · 도구 설치)을 import 하지 않게 여기서 들인다

    prefix = main_root.resolve().as_posix().lower() + "/"
    set_folder: set[str] = set()
    for entry in read_database(main_root, preset):
        for found in INCLUDE_DIR_PATTERN.findall(entry["command"]):
            folder = Path(entry["directory"], unquote_argument(found)).as_posix()
            if folder.lower().startswith(prefix):
                set_folder.add(folder[len(prefix):].rstrip("/"))
    return sorted(set_folder)


def compute_folder_digest(list_folder: Iterable[Path]) -> str:
    """폴더들 아래 모든 파일의 경로와 내용을 접은 해시. 돌기 전과 뒤가 다르면 그사이 누가 그 폴더를 고쳤다. 시각이 아니라 내용을 본다(같은 내용을 다시 쓰는 빌드는 고친 것이 아니다)."""
    digest = hashlib.sha256()
    for path in sorted({path for folder in list_folder for path in folder.rglob("*")}):
        try:
            if path.is_file():
                digest.update(f"{path.as_posix()}\0{file_sha256(path)}\n".encode("utf-8"))
        except OSError:   # 빌드가 쓰는 중이거나 방금 지웠다 — 그대로가 아니다
            digest.update(f"{path.as_posix()}\0?\n".encode("utf-8"))
    return digest.hexdigest()


def find_head_drift(main_root: Path, record: str, sha: str) -> str:
    """
    메인 작업 폴더의 HEAD 가 @p sha 에서 옮겨 가 단계 @p record 의 입력이 바뀌었으면 그 까닭, 아니면 빈 글.
    입력이 아닌 경로(문서 · 스킬)만 바뀐 커밋은 치지 않는다(단계 건너뛰기와 같은 판정 — `verify_record.list_stage_input_changes`). 견주지 못하면 바뀐 것으로 본다.
    """
    head = read_head_commit(main_root)
    if head == sha:
        return ""
    try:
        list_input = list_stage_input_changes(main_root, record, sha, head)
    except RuntimeError:
        return f"도는 중에 HEAD 가 {head[:10]} 로 옮겨 갔고 두 커밋을 견주지 못했다"
    return f"도는 중에 HEAD 가 {head[:10]} 로 옮겨 가 입력 {len(list_input)} 개가 바뀌었다(예: {list_input[0]})" if list_input else ""
