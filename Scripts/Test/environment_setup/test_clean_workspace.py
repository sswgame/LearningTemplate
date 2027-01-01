"""
Scripts/Test/environment_setup/test_clean_workspace.py

남은 것 정리(`clean_workspace.py`) 검사 — 임시 저장소 · 임시 폴더에서만 지운다. "지우지 않는 것" 마다 테스트 하나.

실행: python -X utf8 Scripts/Test/environment_setup/test_clean_workspace.py (CTest `Scripts.CleanWorkspace`).
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.host_platform import is_windows_host  # noqa: E402
from common.run_process import run_process  # noqa: E402
from common.script_command import ScriptContext  # noqa: E402
from environment_setup import clean_workspace  # noqa: E402
from environment_setup.clean_workspace import CleanWorkspaceCommand, Item, WorkspaceScanner, remove_item  # noqa: E402

OLD = time.time() - 30 * 86400


def _git(folder: Path, *arguments: str) -> str:
    command = ["git", "-C", str(folder), "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false", *arguments]
    result = run_process(command)
    if not result.succeeded:
        raise RuntimeError(f"{command}: {result.stderr}")
    return result.stdout.strip()


def _write(path: Path, text: str = "x") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


def _link_folder(link: Path, target: Path) -> None:
    """Windows 는 권한 없이 만들 수 있는 정션, 그 밖은 심볼릭 링크."""
    if is_windows_host():
        if not run_process(["cmd", "/c", "mklink", "/J", str(link), str(target)]).succeeded:
            raise RuntimeError(f"정션을 만들지 못했다: {link}")
    else:
        link.symlink_to(target, target_is_directory=True)


def _age(path: Path) -> Path:
    """@p path 와 그 아래의 쓰기 시각을 30 일 앞으로."""
    for found in [*path.rglob("*"), path]:
        os.utime(found, (OLD, OLD))
    return path


class CleanWorkspaceTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        base = Path(folder.name).resolve()
        self.root, self.worktrees, self.temp, self.state = base / "main", base / "wt", base / "temp", base / "state"
        for path in (self.root, self.temp, self.state):
            path.mkdir()
        _git(self.root, "init", "-q", "-b", "main")
        _write(self.root / "tracked.txt")
        _git(self.root, "add", "tracked.txt")
        _git(self.root, "commit", "-q", "-m", "first")

    def add_worktree(self, branch: str, *, commit: bool = True, merge: bool = True, path: Path | None = None) -> Path:
        path = path or self.worktrees / branch
        _git(self.root, "worktree", "add", "-q", "-b", branch, str(path), "main")
        if commit:
            _git(path, "commit", "-q", "--allow-empty", "-m", branch)
        if merge:
            _git(self.root, "merge", "-q", "--no-ff", "-m", f"merge {branch}", branch)
        return path

    def make_scanner(self, list_current: list[Path] | None = None, cutoff: float | None = None) -> WorkspaceScanner:
        return WorkspaceScanner(self.root, list_current or [self.root], self.temp, str(self.state), cutoff or time.time() - 3600)

    def find(self, word: str, list_current: list[Path] | None = None) -> Item:
        found = [item for item in self.make_scanner(list_current).collect() if word in item.label]
        self.assertEqual(len(found), 1, found)
        return found[0]

    def branches(self) -> set[str]:
        return set(_git(self.root, "for-each-ref", "--format=%(refname:lstrip=2)", "refs/heads").split())

    def assert_kept(self, item: Item, reason: str) -> None:
        self.assertIn(reason, item.keep_reason)

    # -- 지운다 ---------------------------------------------------------------
    def test_merged_worktree_and_its_branch_are_removed(self) -> None:
        path = self.add_worktree("w-done")
        item = self.find("w-done")
        self.assertEqual(item.keep_reason, "")
        self.assertGreater(item.size, 0)
        self.assertEqual(remove_item(self.root, item), [])
        self.assertFalse(path.exists())
        self.assertNotIn("w-done", self.branches())

    def test_scratch_alone_does_not_keep_a_worktree(self) -> None:
        path = self.add_worktree("w-scratch")
        _write(path / ".scratch" / "message.txt")   # 이 저장소는 .gitignore 에 넣었지만, 넣지 않은 저장소도 같다
        item = self.find("w-scratch")
        self.assertEqual(item.keep_reason, "")
        self.assertEqual(remove_item(self.root, item), [])
        self.assertFalse(path.exists())

    def test_registration_of_a_vanished_worktree_is_removed(self) -> None:
        path = self.add_worktree("w-gone")
        path.rename(self.temp.parent / "moved-away")   # 폴더만 사라지고 등록이 남는다
        item = self.find("w-gone")
        self.assertEqual(remove_item(self.root, item), [])
        self.assertNotIn("w-gone", self.branches())
        self.assertNotIn("w-gone", _git(self.root, "worktree", "list"))

    def test_merged_branch_without_a_worktree_is_removed(self) -> None:
        _git(self.root, "branch", "w-bare")
        item = self.find("w-bare")
        self.assertEqual(item.keep_reason, "")
        self.assertEqual(remove_item(self.root, item), [])
        self.assertNotIn("w-bare", self.branches())

    # -- 지우지 않는 것 ---------------------------------------------------------
    def test_unmerged_commits_are_kept(self) -> None:
        self.add_worktree("w-open", merge=False)
        self.assert_kept(self.find("w-open"), "합쳐지지 않은 커밋 1 개")
        _git(self.root, "worktree", "remove", str(self.worktrees / "w-open"))
        self.assert_kept(self.find("w-open"), "합쳐지지 않은 커밋 1 개")   # 워크트리 없는 갈래도

    def test_dirty_worktrees_are_kept(self) -> None:
        _write(self.add_worktree("w-edited") / "tracked.txt", "changed")
        _write(self.add_worktree("w-untracked") / "new" / "file.txt")
        self.assert_kept(self.find("w-edited"), "작업 트리에 변경")
        self.assert_kept(self.find("w-untracked"), "작업 트리에 변경")

    def test_locked_worktree_is_kept(self) -> None:
        _git(self.root, "worktree", "lock", "--reason", "usb", str(self.add_worktree("w-locked")))
        self.assert_kept(self.find("w-locked"), "잠겨 있다 usb")

    def test_pinned_tree_is_kept(self) -> None:
        path = self.temp.parent / "sw-pinned-tree" / "0123456789ab"
        _git(self.root, "worktree", "add", "-q", "--detach", str(path), "main")
        self.assert_kept(self.find("sw-pinned-tree"), "검증이 고정해 둔 트리")

    def test_protected_branches_are_kept(self) -> None:
        self.add_worktree("w-mainwork")
        self.add_worktree("w-integ")
        self.assert_kept(self.find("w-mainwork"), "남기는 갈래")
        self.assert_kept(self.find("w-integ"), "남기는 갈래")

    def test_current_session_folder_is_kept(self) -> None:
        path = self.add_worktree("w-here")
        self.assert_kept(self.find("w-here", list_current=[path / "sub"]), "지금 쓰는 세션의 폴더")

    def test_running_worker_folder_is_kept(self) -> None:
        path = self.add_worktree("w-busy")
        _write(self.state / "worker-s-a1", json.dumps({"type": "implementer", "paths": [path.as_posix() + "/"]}))
        self.assert_kept(self.find("w-busy"), "작업자의 표지")

    def test_fresh_and_detached_worktrees_are_kept(self) -> None:
        self.add_worktree("w-fresh", commit=False, merge=False)
        _git(self.root, "worktree", "add", "-q", "--detach", str(self.worktrees / "loose"), "main")
        self.assert_kept(self.find("w-fresh"), "만든 커밋이 없다")
        self.assert_kept(self.find("loose"), "detached")

    def test_worktree_with_a_link_is_kept(self) -> None:
        path = self.add_worktree("w-link")
        _write(self.root / ".git" / "info" / "exclude", "build\n")   # 무시된 링크는 status 에 보이지 않는다
        _link_folder(path / "build", _write(self.temp.parent / "target" / "keep.txt").parent)
        self.assert_kept(self.find("w-link"), "링크")

    def test_temp_items_of_other_programs_and_live_ones_are_kept(self) -> None:
        for name in ("tmpabc123", "sw-cpu-slots", "sw-pinned-tree", "claude-hook-policy", "sw-shared-0a.lock", "someone-else"):
            _age(_write(self.temp / name / "file").parent)
        _write(self.temp / "sw-tidy-new" / "file")
        items = [item for item in self.make_scanner().collect() if item.item_type == clean_workspace.TEMP]
        self.assertEqual([(Path(item.label).name, bool(item.keep_reason)) for item in items], [("sw-tidy-new", True)])

    # -- 임시 폴더 · 빈 폴더 ----------------------------------------------------
    def test_temp_items_of_this_repository_are_removed(self) -> None:
        _write(self.root / "Tools" / "asset-assist" / "package.json")
        os.chmod(_write(self.temp / "sw-guards" / "objects" / "ab"), 0o444)   # git 객체처럼 읽기 전용
        outside = _write(self.temp.parent / "outside" / "keep.txt")
        _link_folder(self.temp / "sw-guards" / "link", outside.parent)
        _write(self.temp / "asset-assist-it-x" / "file")
        for index in range(3):
            _write(self.temp / f"sw-shared-{index:016x}.lock", "")
        items = [item for item in self.make_scanner(cutoff=time.time() + 60).collect() if item.item_type == clean_workspace.TEMP]
        self.assertEqual([item.keep_reason for item in items], ["", "", ""], items)
        for item in items:
            self.assertEqual(remove_item(self.root, item), [], item)
        self.assertEqual(list(self.temp.iterdir()), [])
        self.assertTrue(outside.is_file())   # 링크의 대상은 남는다

    def test_only_empty_or_scratch_only_folders_are_removed(self) -> None:
        self.add_worktree("w-live", merge=False)
        (self.worktrees / "empty").mkdir()
        _write(self.worktrees / "scratch-only" / ".scratch" / "a.txt")
        _write(self.worktrees / "notes" / "report.md")
        for name in ("empty", "scratch-only", "notes"):
            _age(self.worktrees / name)
        items = {Path(item.label).name: item for item in self.make_scanner().collect() if item.item_type == clean_workspace.FOLDER}
        self.assertEqual({name: not item.keep_reason for name, item in items.items()}, {"empty": True, "scratch-only": True, "notes": False})
        for name in ("empty", "scratch-only"):
            self.assertEqual(remove_item(self.root, items[name]), [])
        self.assertEqual(sorted(path.name for path in self.worktrees.iterdir()), ["notes", "w-live"])

    def test_command_removes_only_with_the_option(self) -> None:
        path = self.add_worktree("w-done")
        lock = _age(_write(self.temp / f"sw-shared-{1:016x}.lock", ""))
        for remove in (False, True):
            output = io.StringIO()
            with mock.patch.object(clean_workspace.tempfile, "gettempdir", return_value=str(self.temp)), \
                    mock.patch("common.script_command.get_main_working_tree", return_value=self.root), contextlib.redirect_stdout(output):
                self.assertEqual(CleanWorkspaceCommand().run(ScriptContext(self.root), argparse.Namespace(remove=remove, min_age_hours=1.0)), 0)
            self.assertIn("w-done", output.getvalue())
            self.assertEqual((path.exists(), lock.exists()), (not remove, not remove))


if __name__ == "__main__":
    unittest.main()
