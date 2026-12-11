#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/migrate_saved_leftovers.py

pid 로 주인을 가리던 옛 꼴의 `Saved` 잔재를 한 번 거둔다(일회용 이전 명령). 지금 코드는 이 자리를 쓰지 않고 거두지도 않는다.
주인은 프로세스 파일 세션(`FileSession`)의 OS 잠금이 가리고, 기록은 세션 폴더에 둔다.

거두는 것(뿌리는 `Saved` 폴더 하나, 그 아래 정해진 자리만 본다):
  <Saved>/.Trash/<pid>-<시각> · <Saved>/.Trash/claimed-<pid>-<시각>-<번호>   버릴 더미(폴더)
  <Saved>/FileJournal/<pid>[_<번호>].journal                              파일 트랜잭션 저널
  <Saved>/Automation/LockedSaveFiles/<pid>                                 저장 잠금 장부
  <Saved>/**/Autosave/<pid>-<시각>/ (안에 `session.lock` 의 pid=<같은 pid>)  자동 저장 세션 폴더

옛 잔재에는 기록이 없어 옛 코드가 지은 이름 꼴과 자리만이 소유 증거다. 그래서 일회용이고, 지금 꼴(세션 id 16 진 · 세션 폴더 안 기록)은 이 꼴에 맞지 않는다.
지우기 전에 셋을 본다: 뿌리 아래 한 층 이상 아래인가(링크를 푼 실제 경로로), 이름의 pid 가 지금 돌지 않는가(`is_process_alive`, 모르면 돈다고 본다),
자동 저장 폴더는 `session.lock` 의 pid 가 이름과 같은가. 사본(`session.lock` 말고 다른 파일)이 든 자동 저장 폴더는 지우지 않고 알린다(지금 에디터는 주인 기록이 없는
폴더를 복구 후보로 보이지 않는다. 열어 볼지는 사람이 정한다).

  py -3 -m Scripts migrate-saved-leftovers --plan          # 지울 것과 남길 것을 찍기만 한다
  py -3 -m Scripts migrate-saved-leftovers                 # 지운다(지우지 못한 것이 있으면 1)
  py -3 -m Scripts migrate-saved-leftovers --saved <폴더>  # 뿌리를 고른다(여럿). 기본은 메인 폴더의 Saved 와 build/*/Bin/Saved
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterator

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.host_platform import is_process_alive

TRASH_PILE = (re.compile(r"(\d+)-\d+"), re.compile(r"claimed-(\d+)-\d+-\d+"))
JOURNAL_FILE = re.compile(r"(\d+)(?:_\d+)?\.journal")
LEDGER_FILE = re.compile(r"(\d+)")
AUTOSAVE_SESSION = re.compile(r"(\d+)-\d+")
AUTOSAVE_LOCK_FILE = "session.lock"


@dataclass(frozen=True)
class Leftover:
    """옛 꼴 잔재 하나. `removable` 이 거짓이면 `reason` 이 남기는 까닭이다."""
    path: Path
    pid: int
    removable: bool
    reason: str


def is_below_root(root: Path, path: Path) -> bool:
    """@p path 가 링크를 푼 실제 경로로도 @p root 아래 두 층 이상(정해진 자리 폴더 안)인가. 링크 자체는 지우지 않는다."""
    if path.is_symlink():
        return False
    try:
        return len(path.resolve().relative_to(root.resolve()).parts) >= 2
    except ValueError:
        return False


def read_lock_pid(lock_path: Path) -> int | None:
    """옛 자동 저장 잠금(`pid=<pid>` · `start=<시각>` 줄)의 pid. 못 읽으면 None."""
    try:
        text = lock_path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError):
        return None
    match = re.search(r"^pid=(\d+)$", text, re.M)
    return int(match.group(1)) if match else None


def list_children(folder: Path) -> list[Path]:
    return sorted(folder.iterdir()) if folder.is_dir() else []


def iter_candidates(saved: Path) -> Iterator[tuple[Path, int, str]]:
    """(경로, 이름의 pid, 남길 까닭 — 비면 소유 증거가 맞다). 꼴에 맞지 않는 것은 내지 않는다."""
    for child in list_children(saved / ".Trash"):
        match = next((found for pattern in TRASH_PILE if (found := pattern.fullmatch(child.name))), None)
        if match and child.is_dir():
            yield child, int(match.group(1)), ""
    for child in list_children(saved / "FileJournal"):
        match = JOURNAL_FILE.fullmatch(child.name)
        if match and child.is_file():
            yield child, int(match.group(1)), ""
    for child in list_children(saved / "Automation" / "LockedSaveFiles"):
        match = LEDGER_FILE.fullmatch(child.name)
        if match and child.is_file():
            yield child, int(match.group(1)), ""
    for folder, list_folder, _ in os.walk(saved):
        if Path(folder).name != "Autosave":
            continue
        list_folder.clear()   # 자동 저장 폴더 안은 세션 폴더뿐이다
        for child in list_children(Path(folder)):
            match = AUTOSAVE_SESSION.fullmatch(child.name)
            if not match or not child.is_dir() or not (child / AUTOSAVE_LOCK_FILE).is_file():
                continue
            pid = int(match.group(1))
            if read_lock_pid(child / AUTOSAVE_LOCK_FILE) != pid:
                yield child, pid, f"{AUTOSAVE_LOCK_FILE} 의 pid 가 이름과 다르다 — 주인을 밝힐 수 없다"
            elif any(path.is_file() and path.name != AUTOSAVE_LOCK_FILE for path in child.rglob("*")):
                yield child, pid, "자동 저장 사본이 들어 있다 — 열어 보고 손으로 지운다"
            else:
                yield child, pid, ""


def find_leftovers(saved: Path, is_alive: Callable[[int], bool] = is_process_alive) -> list[Leftover]:
    """@p saved 아래 옛 꼴 잔재. 지울 수 있는 것은 소유 증거가 맞고, 뿌리 아래이고, pid 가 돌지 않는 것이다."""
    list_leftover: list[Leftover] = []
    for path, pid, kept_reason in iter_candidates(saved):
        if kept_reason:
            list_leftover.append(Leftover(path, pid, False, kept_reason))
        elif not is_below_root(saved, path):
            list_leftover.append(Leftover(path, pid, False, "링크이거나 뿌리 밖을 가리킨다"))
        elif is_alive(pid):
            list_leftover.append(Leftover(path, pid, False, f"pid {pid} 가 돌고 있다(다시 쓰인 pid 일 수 있다 — 끝난 뒤 다시 돌린다)"))
        else:
            list_leftover.append(Leftover(path, pid, True, f"pid {pid} 가 끝났다"))
    return list_leftover


def remove_leftover(leftover: Leftover) -> str:
    """지운다. 못 지우면 까닭, 지웠으면 빈 글."""
    try:
        if leftover.path.is_dir():
            shutil.rmtree(leftover.path)
        else:
            leftover.path.unlink(missing_ok=True)
    except OSError as error:
        return str(error)
    return ""


def list_default_roots(main_root: Path) -> list[Path]:
    """메인 폴더의 `Saved`(에디터 · 도구) 와 빌드마다 `Bin/Saved`(App · 서버 · 자동화)."""
    return [root for root in [main_root / "Saved", *sorted((main_root / "build").glob("*/Bin/Saved"))] if root.is_dir()]


class MigrateSavedLeftoversCommand(Command):
    name = "migrate-saved-leftovers"
    help = "pid 로 주인을 가리던 옛 Saved 잔재(.Trash 더미 · FileJournal · LockedSaveFiles · Autosave session.lock)를 pid 가 끝난 것만 한 번 거둔다 — --plan 은 찍기만"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--plan", action="store_true", help="지울 것 · 남길 것을 찍기만 한다")
        parser.add_argument("--saved", type=Path, action="append", default=[], help="뿌리 `Saved` 폴더(여럿). 기본은 메인 폴더의 Saved 와 build/*/Bin/Saved")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        failed = 0
        for saved in [path.resolve() for path in args.saved] or list_default_roots(context.main_root):
            for leftover in find_leftovers(saved):
                if not leftover.removable:
                    print(f"[{self.name}] 남긴다: {leftover.path} — {leftover.reason}")
                    continue
                if args.plan:
                    print(f"[{self.name}] 지울 것: {leftover.path} — {leftover.reason}")
                    continue
                error = remove_leftover(leftover)
                failed += 1 if error else 0
                print(f"[{self.name}] {'못 지웠다' if error else '지웠다'}: {leftover.path} — {error or leftover.reason}")
        return ExitCode.FAILURE if failed else ExitCode.PASSED
