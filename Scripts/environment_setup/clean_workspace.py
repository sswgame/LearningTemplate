"""
Scripts/environment_setup/clean_workspace.py

남은 것 정리(`clean-workspace`) — main 에 합쳐진 git 워크트리 · 로컬 갈래, 워크트리 폴더에 남은 빈 폴더, 이 저장소의 도구 · 테스트가 사용자 임시 폴더에 남긴 것.
언리얼 · 유니티의 프로젝트 Clean 과 달리 지우기 전에 목록을 보이는 것이 기본이다 — 워크트리와 갈래는 다시 만들 수 없다.
"""

from __future__ import annotations

import argparse
import fnmatch
import os
import re
import shutil
import stat
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from common.config_file import require_table
from common.git import list_tree_changes, run_git, run_git_or_raise
from common.project_constants import PINNED_TREE_FOLDER_NAME
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext

HOOK_FOLDER = Path(__file__).resolve().parents[2] / ".claude" / "hooks"   # 남길 갈래 · 작업자 표지는 이 도구가 든 저장소의 훅 것을 읽는다

#: 이 저장소의 도구 · 테스트가 사용자 임시 폴더에 만드는 이름. 여기에 없는 이름은 남의 것일 수 있어 건드리지 않는다.
#: 쓰는 중인 것(`sw-pinned-tree` · `sw-cpu-slots` · `sw-shared-<2 자>.lock` · `claude-hook-policy`)은 넣지 않는다.
TEMP_NAME_PATTERNS = (
    "sw-tidy-*", "sw-shader-syntax-*",                                    # lint/tool_checks.py
    "sw_tint_*",                                                          # 엔진 ShaderBackendRunResult 의 Tint 중간 파일
    "swhooktest-*",                                                       # .claude/hooks/test_tool_policy.py
    "swgitpin-*", "swtooldownload-*", "swserverimage-*", "swwebcheck-*",  # Scripts/Test · packaging/server_image.py · verify/shipping_check.py
    "render-doc-inspect-*",                                               # verify/golden_review.py
    "sw-guards", "sw-syntax-pch-*", "sw-reflect-*", "sw-headers-*",       # 지운 명령 cpp-syntax-check 가 남긴 것(913235675d4)
)
#: 잠금을 256 개로 묶기 전(`common/file_store.lock_shared_file`) 대상마다 만든 잠금 파일. 지금 것은 두 글자라 걸리지 않는다.
LEGACY_LOCK_NAME = re.compile(r"sw-shared-[0-9a-f]{16}\.lock")
DEFAULT_MIN_AGE_HOURS = 24.0   # 이보다 새 임시 항목은 도는 도구의 것일 수 있다
SECONDS_PER_HOUR = 3600.0
BYTES_PER_MEGABYTE = 1 << 20

WORKTREE, BRANCH, FOLDER, TEMP = "워크트리", "갈래", "폴더", "임시"


@dataclass(frozen=True)
class Item:
    """지울 후보 하나. `keep_reason` 이 비면 지운다."""

    item_type: str
    label: str
    keep_reason: str = ""
    size: int = 0
    paths: tuple[Path, ...] = ()
    branch: str = ""


@dataclass
class TreeScan:
    size: int = 0
    newest: float = 0.0
    has_link: bool = False       # 심볼릭 링크 · 정션. 따라가지 않는다
    has_content: bool = False    # `.scratch` 밖에 파일 · 링크가 있다


def _scan_tree(path: Path) -> TreeScan:
    """@p path(파일 · 폴더)의 크기와 가장 새 쓰기 시각. 읽지 못한 폴더는 내용이 있는 것으로 본다."""
    info = path.lstat()
    result = TreeScan(newest=info.st_mtime)
    if not stat.S_ISDIR(info.st_mode):
        result.size, result.has_content = info.st_size, True
        return result
    stack = [(str(path), False)]   # (폴더, `.scratch` 아래인가)
    while stack:
        current, is_scratch = stack.pop()
        try:
            with os.scandir(current) as entries:
                for entry in entries:
                    info = entry.stat(follow_symlinks=False)
                    result.newest = max(result.newest, info.st_mtime)
                    if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                        result.has_link = True
                        result.has_content |= not is_scratch
                    elif stat.S_ISDIR(info.st_mode):
                        stack.append((entry.path, is_scratch or (current == str(path) and entry.name == ".scratch")))
                    else:
                        result.size += info.st_size
                        result.has_content |= not is_scratch
        except FileNotFoundError:
            continue
        except PermissionError:
            result.has_content = True
    return result


class WorkspaceScanner:
    """저장소 하나의 지울 후보를 모은다. @p list_current(지금 쓰는 폴더)와 @p state_dir(훅의 작업자 표지)은 남길 곳을 가른다."""

    def __init__(self, main_root: Path, list_current: list[Path], temp_root: Path, state_dir: str, cutoff: float) -> None:
        sys.path.append(str(HOOK_FOLDER))
        from session_state import has_own_commit, list_worker_paths

        self.main_root = main_root.resolve()
        self.list_current = [path.resolve() for path in list_current]
        self.temp_root = temp_root
        self.cutoff = cutoff   # 이보다 나중에 쓴 임시 항목은 남긴다
        self.keep_branch = re.compile(require_table(HOOK_FOLDER / "HookRules.json")["_turnEnd"]["keepBranch"])
        self.list_busy = list_worker_paths(state_dir)
        self._has_own_commit = has_own_commit
        blocks = run_git_or_raise(["worktree", "list", "--porcelain"], cwd=self.main_root).strip().split("\n\n")
        self.list_worktree = [dict(line.partition(" ")[::2] for line in block.splitlines()) for block in blocks]   # 첫 항목이 메인 작업 폴더

    def collect(self) -> list[Item]:
        return [*self._collect_worktrees(), *self._collect_branches(), *self._collect_folders(), *self._collect_temp()]

    def _find_use_reason(self, path: Path) -> str:
        if any(current.is_relative_to(path) for current in self.list_current):
            return "지금 쓰는 세션의 폴더"
        if any(busy.startswith(path.as_posix().lower()) for busy in self.list_busy):
            return "도는 작업자의 표지에 있는 경로"
        return ""

    def _find_branch_keep_reason(self, branch: str) -> str:
        if branch == "main" or self.keep_branch.search(branch):
            return "남기는 갈래"
        reference = f"refs/heads/{branch}"
        if run_git(["merge-base", "--is-ancestor", reference, "main"], cwd=self.main_root).return_code != 0:
            return f"main 에 합쳐지지 않은 커밋 {run_git_or_raise(['rev-list', '--count', f'main..{reference}'], cwd=self.main_root).strip()} 개"
        return ""

    def _find_worktree_keep_reason(self, path: Path, fields: dict[str, str], branch: str) -> str:
        if PINNED_TREE_FOLDER_NAME in path.parts:
            return "검증이 고정해 둔 트리(sw-pinned-tree)"
        if "locked" in fields:
            return f"잠겨 있다 {fields['locked']}".rstrip()
        if reason := self._find_use_reason(path):
            return reason
        if not branch:
            return "갈래 없는(detached) 워크트리 — 누가 쓰는지 알 수 없다"
        if reason := self._find_branch_keep_reason(branch):
            return reason
        if not self._has_own_commit(self.main_root / ".git", branch):
            return "이 갈래에서 만든 커밋이 없다(방금 만들었을 수 있다)"
        if path.is_dir():
            if not (path / ".git").is_file():
                return "`.git` 이 없어 작업 트리 상태를 알 수 없다"
            changes = [line for line in list_tree_changes(path) if not line.startswith("?? .scratch/")]
            if changes:
                return f"작업 트리에 변경 {len(changes)} 개(예: {changes[0].strip()})"
        return ""

    def _collect_worktrees(self) -> list[Item]:
        items = []
        for fields in self.list_worktree[1:]:
            path = Path(fields["worktree"]).resolve()
            branch = fields.get("branch", "").removeprefix("refs/heads/")
            label = f"{path.as_posix()} ({branch or 'detached'})"
            reason = self._find_worktree_keep_reason(path, fields, branch)
            scan = _scan_tree(path) if not reason and path.is_dir() else TreeScan()
            if scan.has_link:
                reason = "링크(정션)가 들어 있다 — git 이 따라가 지울 수 있어 손으로 본다"
            items.append(Item(WORKTREE, label, reason, scan.size, (path,), branch))
        return items

    def _collect_branches(self) -> list[Item]:
        """워크트리에 없는 로컬 갈래. 워크트리에 있는 것은 워크트리와 함께 지운다."""
        checked_out = {fields.get("branch", "").removeprefix("refs/heads/") for fields in self.list_worktree}
        list_branch = run_git_or_raise(["for-each-ref", "--format=%(refname:lstrip=2)", "refs/heads"], cwd=self.main_root).split()
        return [Item(BRANCH, branch, self._find_branch_keep_reason(branch), branch=branch) for branch in list_branch if branch not in checked_out]

    def _collect_folders(self) -> list[Item]:
        """워크트리를 두는 폴더(메인 작업 폴더 옆의 워크트리를 담은 폴더, `.claude/worktrees`)에 등록 없이 남은 폴더. 비었거나 `.scratch` 만 있으면 지운다."""
        registered = [Path(fields["worktree"]).resolve() for fields in self.list_worktree]
        containers = {path.parent for path in registered[1:] if path.parent.parent == self.main_root.parent}
        containers.add(self.main_root / ".claude" / "worktrees")
        items = []
        for container in sorted(containers):
            for path in sorted(container.iterdir()) if container.is_dir() else []:
                if path.is_symlink() or not path.is_dir() or any(found.is_relative_to(path) for found in registered):
                    continue
                reason, scan = self._find_use_reason(path), _scan_tree(path)
                if not reason and (scan.has_content or scan.has_link):
                    reason = "워크트리 등록이 없는데 파일이 있다 — 손으로 본다"
                if not reason and scan.newest > self.cutoff:
                    reason = "쓴 지 얼마 안 됐다"
                items.append(Item(FOLDER, path.as_posix(), reason, scan.size, (path,)))
        return items

    def _collect_temp(self) -> list[Item]:
        tools = self.main_root / "Tools"   # packaging/vscode_extension.py 의 통합 테스트 폴더는 확장 이름으로 시작한다
        patterns = [*TEMP_NAME_PATTERNS, *(f"{folder.name}-it-*" for folder in (tools.iterdir() if tools.is_dir() else []) if folder.is_dir())]
        items, list_lock, lock_size = [], [], 0
        with os.scandir(self.temp_root) as entries:
            for entry in entries:
                if LEGACY_LOCK_NAME.fullmatch(entry.name):
                    info = entry.stat(follow_symlinks=False)
                    if info.st_mtime <= self.cutoff:
                        list_lock.append(Path(entry.path))
                        lock_size += info.st_size
                elif any(fnmatch.fnmatchcase(entry.name, pattern) for pattern in patterns):
                    path = Path(entry.path)
                    scan = _scan_tree(path)
                    reason = self._find_use_reason(path.resolve())
                    if not reason and scan.newest > self.cutoff:
                        reason = "쓴 지 얼마 안 됐다(도는 도구일 수 있다)"
                    items.append(Item(TEMP, path.as_posix(), reason, scan.size, (path,)))
        if list_lock:
            items.append(Item(TEMP, f"{self.temp_root.as_posix()}/sw-shared-<16 자>.lock {len(list_lock):,} 개", size=lock_size, paths=tuple(list_lock)))
        return sorted(items, key=lambda item: item.label)


def _remove_tree(path: Path) -> None:
    """읽기 전용 파일(git 객체)도 지운다. `rmtree` 는 링크 · 정션의 대상을 따라가지 않는다."""
    def retry_writable(function: Callable[[str], object], failed_path: str, _error: object) -> None:
        os.chmod(failed_path, os.stat(failed_path).st_mode | stat.S_IWRITE)
        function(failed_path)

    shutil.rmtree(path, **{"onexc" if sys.version_info >= (3, 12) else "onerror": retry_writable})


def remove_item(main_root: Path, item: Item) -> list[str]:
    """@p item 을 지운다. 지우지 못한 까닭(열린 파일 · git 의 거절)을 돌려준다 — 연 프로세스를 죽이지 않는다."""
    if item.item_type == WORKTREE:
        scratch = item.paths[0] / ".scratch"
        try:
            if scratch.is_dir():
                _remove_tree(scratch)
        except OSError as error:
            return [str(error)]
        removed = run_git(["worktree", "remove", str(item.paths[0])], cwd=main_root)   # --force 없이 — 그사이 생긴 변경은 git 이 거절한다
        if not removed.succeeded:
            return [removed.stderr.strip()]
    if item.branch:
        deleted = run_git(["branch", "-d", item.branch], cwd=main_root)   # -d 는 합쳐진 갈래만 지운다
        return [] if deleted.succeeded else [deleted.stderr.strip()]
    errors = []
    for path in item.paths:
        try:
            if path.is_dir():
                _remove_tree(path)
            else:
                path.unlink(missing_ok=True)
        except OSError as error:
            errors.append(str(error))
    return errors


def _format_size(size: int) -> str:
    return f"{size / BYTES_PER_MEGABYTE:,.1f} MB"


class CleanWorkspaceCommand(Command):
    """
    남은 워크트리 · 갈래 · 빈 폴더 · 임시 폴더를 찾아 크기와 함께 알리고, `--remove` 를 준 때만 지운다. 프로세스는 죽이지 않는다(열려 있어 지우지 못한 것은 알리고 남긴다).

    지우지 않는 것: main 에 합쳐지지 않은 커밋이 있는 갈래, 변경이 있는 작업 트리(`.scratch` 만 있는 것은 뺀다), 잠긴 워크트리, `sw-pinned-tree`,
    `HookRules.json` `_turnEnd.keepBranch` 의 갈래, 갈래 없는 워크트리와 제 커밋이 없는 워크트리(방금 만들었을 수 있다), 지금 도는 폴더와 도는 작업자의 경로,
    이 저장소가 만들지 않은 임시 파일.

      py -3 -m Scripts clean-workspace                  # 목록만
      py -3 -m Scripts clean-workspace --remove         # 지운다
      py -3 -m Scripts clean-workspace --min-age-hours 1
    """

    name = "clean-workspace"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--remove", action="store_true", help="목록의 지울 것을 지운다(없으면 알리기만 한다)")
        parser.add_argument("--min-age-hours", type=float, default=DEFAULT_MIN_AGE_HOURS, help=f"임시 항목 · 빈 폴더는 이보다 오래된 것만(기본 {DEFAULT_MIN_AGE_HOURS:.0f})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        sys.path.append(str(HOOK_FOLDER))
        from hook_policy import find_state_dir

        scanner = WorkspaceScanner(context.main_root, [context.root, Path.cwd()], Path(tempfile.gettempdir()), find_state_dir(),
                          time.time() - args.min_age_hours * SECONDS_PER_HOUR)
        items = scanner.collect()
        removable = [item for item in items if not item.keep_reason]
        kept = [item for item in items if item.keep_reason]
        print(f"[clean-workspace] 남김 {len(kept)} 건")
        for item in kept:
            print(f"  {item.item_type}  {item.label} — {item.keep_reason}")
        print(f"[clean-workspace] 지울 것 {len(removable)} 건 · {_format_size(sum(item.size for item in removable))}")
        failed = 0
        for item in removable:
            print(f"  {item.item_type}  {item.label}  {'' if item.item_type == BRANCH else _format_size(item.size)}".rstrip(), flush=True)
            errors = remove_item(scanner.main_root, item) if args.remove else []
            if errors:
                failed += 1
                print(f"    지우지 못했다({len(errors)}): {errors[0]}")
        if not args.remove:
            print("[clean-workspace] 아무것도 지우지 않았다 — 지우려면 --remove")
            return ExitCode.PASSED
        print(f"[clean-workspace] 지웠다 {len(removable) - failed} 건 · 지우지 못함 {failed} 건")
        return ExitCode.FAILURE if failed else ExitCode.PASSED
