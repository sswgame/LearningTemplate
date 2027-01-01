"""
Scripts/verify/pinned_tree.py

떼어 띄운 단계의 입력을 검증한 커밋에 묶는다. 그 단계는 묶음 검증이 끝난 뒤에도 돌아, 그사이 메인 작업 폴더가 다음 묶음으로 옮겨 가면 두 커밋이 섞인 결과를 낸다
(2026-12-28 tidy 가 도는 17 분 사이 main 이 빨리감기돼 43 TU 가 "no such file" 로 지고 진단의 줄 · 열이 어긋났다).
상용 CI 의 분석 잡이 고정 리비전을 제 작업 공간에 받는 것과 같다(언리얼 Horde 의 작업 공간 동기화, GitHub Actions 의 actions/checkout).

- `prepare_pinned_tree`: 그 커밋의 파일을 푼 떼어 낸 워크트리(빌드 폴더의 생성 헤더는 사본). 메인 작업 폴더가 바뀌어도 그대로다.
- `find_head_drift`: 메인 작업 폴더를 그대로 읽는 단계가 끝에서 묻는다 — HEAD 가 옮겨 가 그 단계의 입력이 바뀌었나.
"""

from __future__ import annotations

import contextlib
import hashlib
import shutil
import tempfile
from pathlib import Path
from typing import Sequence

from common.git import read_head_commit, run_git, run_git_or_raise
from common.project_constants import PINNED_TREE_FOLDER_NAME
from verify.verify_record import list_stage_input_changes

PINNED_TREE_FOLDER = Path(tempfile.gettempdir()) / PINNED_TREE_FOLDER_NAME   # 그 아래 메인 작업 폴더마다 하나(경로 해시). 메인 작업 폴더 안에 두면 build · Tools 경로 규칙(`rewrite_command` · `ResultCache`)과 코드 색인에 섞인다


def find_pinned_tree(main_root: Path) -> Path:
    """@p main_root 의 고정한 트리 자리. 떼어 띄운 단계는 잠금 하나로 한 번에 하나만 돌아 자리도 하나다."""
    return PINNED_TREE_FOLDER.resolve() / hashlib.sha256(str(main_root.resolve()).lower().encode("utf-8")).hexdigest()[:12]


def _remove_pinned_tree(main_root: Path, tree: Path) -> None:
    """트리와 그 워크트리 등록을 지운다. 등록되지 않은 폴더(죽은 실행의 찌꺼기)면 git 이 거절하므로 폴더는 따로 지운다."""
    run_git(["worktree", "remove", "--force", str(tree)], cwd=main_root)
    shutil.rmtree(tree, ignore_errors=True)


def prepare_pinned_tree(main_root: Path, sha: str, list_pattern: Sequence[str], list_copy: Sequence[str]) -> Path:
    """
    @p sha 의 추적 파일을 푼 떼어 낸 워크트리를 그 커밋에 맞춰 돌려준다. 메인 작업 폴더의 HEAD · 파일이 그사이 바뀌어도 이 트리는 그 커밋 그대로다.
    트리는 남겨 두고 다음 실행은 바뀐 파일만 옮긴다(2026-12-28 새로 풀면 12698 파일 · 176 MB 에 136 초, 지우기 12 초). 깨졌거나 죽은 실행이 남긴 폴더는 새로 만든다.
    @p list_pattern 은 풀 경로를 고르는 sparse-checkout 줄이다(https://git-scm.com/docs/git-sparse-checkout 의 non-cone 꼴 — 뒤 줄이 이긴다).
    풀지 않은 파일은 git 이 바뀐 것으로 보지 않아 `git diff` 로 범위를 고르는 도구가 그대로 돈다.
    @p list_copy(저장소 기준 폴더 · 파일)는 git 이 모르는 빌드 입력(생성 헤더)이라 메인 작업 폴더의 지금 것을 같은 자리에 사본으로 둔다. 만들지 못하면 RuntimeError.
    """
    tree = find_pinned_tree(main_root)
    if (tree / ".git").is_file():
        with contextlib.suppress(RuntimeError, OSError):
            _fill_pinned_tree(main_root, tree, sha, list_pattern, list_copy)
            return tree
    _remove_pinned_tree(main_root, tree)
    tree.parent.mkdir(parents=True, exist_ok=True)
    # --force: 폴더만 사라지고 등록이 남은 트리(임시 폴더 정리)를 덮는다. --no-checkout: 고르는 줄을 적기 전에 전부 풀지 않는다.
    run_git_or_raise(["worktree", "add", "--quiet", "--force", "--detach", "--no-checkout", str(tree), sha], cwd=main_root)
    _fill_pinned_tree(main_root, tree, sha, list_pattern, list_copy)
    return tree


def _fill_pinned_tree(main_root: Path, tree: Path, sha: str, list_pattern: Sequence[str], list_copy: Sequence[str]) -> None:
    run_git_or_raise(["sparse-checkout", "set", "--no-cone", *list_pattern], cwd=tree)
    run_git_or_raise(["reset", "--quiet", "--hard", sha], cwd=tree)   # 떼어 낸 HEAD 를 옮기고 바뀐 · 지워진 파일만 다시 푼다
    for relative in list_copy:
        _mirror(main_root / relative, tree / relative)


def _mirror(source: Path, target: Path) -> None:
    """@p target 을 @p source(폴더 · 파일)와 같게 한다. 크기 · 고친 시각이 같은 파일은 옮기지 않고, 원본에 없는 파일은 지운다."""
    if source.is_file():
        list_pair = [(source, target)]
    else:
        list_pair = [(path, target / path.relative_to(source)) for path in source.rglob("*") if path.is_file()]
        set_target = {found for _, found in list_pair}
        for extra in [path for path in target.rglob("*") if path.is_file() and path not in set_target]:
            extra.unlink()
    for found, copy in list_pair:
        stat = found.stat()
        if copy.is_file() and (copy.stat().st_size, copy.stat().st_mtime_ns) == (stat.st_size, stat.st_mtime_ns):
            continue
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(found, copy)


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
