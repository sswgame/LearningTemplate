"""
migrate-saved-leftovers 회귀 검사. 옛 꼴 잔재 가운데 pid 가 끝난 것만 지울 것이다. 지금 꼴(세션 id · 세션 폴더 안 기록), 도는 pid,
사본이 든 자동 저장 폴더, 잠금의 pid 가 이름과 다른 폴더는 남긴다.

실행: python -X utf8 Scripts/verify/tests/test_migrate_saved_leftovers.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.host_platform import is_process_alive  # noqa: E402
from verify.migrate_saved_leftovers import find_leftovers, remove_leftover  # noqa: E402

DEAD_PID = 111
LIVE_PID = 222


def write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class MigrateSavedLeftoversTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.addCleanup(self._folder.cleanup)
        self._saved = Path(self._folder.name).resolve() / "Saved"
        self._saved.mkdir()

    def find(self) -> dict[Path, bool]:
        return {leftover.path: leftover.removable for leftover in find_leftovers(self._saved, lambda pid: pid == LIVE_PID)}

    def test_only_old_layout_of_ended_pid_is_removable(self) -> None:
        saved = self._saved
        dead_pile = write(saved / ".Trash" / f"{DEAD_PID}-5" / "0" / "a.txt").parents[1]
        claimed_pile = write(saved / ".Trash" / f"claimed-{DEAD_PID}-5-0" / "a.txt").parent
        live_pile = write(saved / ".Trash" / f"{LIVE_PID}-5" / "a.txt").parent
        write(saved / ".Trash" / "0123456789abcdef" / "a.txt")                  # 지금 꼴 더미(세션 id)
        journal = write(saved / "FileJournal" / f"{DEAD_PID}_3.journal")
        write(saved / "Sessions" / "0123456789abcdef" / "FileJournal" / "1.journal")   # 지금 꼴 저널은 세션 폴더 안이다
        ledger = write(saved / "Automation" / "LockedSaveFiles" / str(DEAD_PID))
        empty_session = write(saved / "Editor" / "Autosave" / f"{DEAD_PID}-7" / "session.lock", f"pid={DEAD_PID}\nstart=7\n").parent
        copy_session = write(saved / "Automation" / "Runs" / "r" / "editor" / "Autosave" / f"{DEAD_PID}-8" / "session.lock", f"pid={DEAD_PID}\n").parent
        write(copy_session / "maps_test.scene.xml" / "1.scene.xml", "<Scene/>")
        other_session = write(saved / "Editor" / "Autosave" / f"{DEAD_PID}-9" / "session.lock", f"pid={LIVE_PID}\n").parent
        write(saved / "Editor" / "Autosave" / "0123456789abcdef" / "session.owner", "session=0123456789abcdef\n")

        self.assertEqual(self.find(), {
            dead_pile: True, claimed_pile: True, live_pile: False, journal: True, ledger: True,
            empty_session: True, copy_session: False, other_session: False,
        })

    def test_removing_leaves_kept_leftovers(self) -> None:
        pile = write(self._saved / ".Trash" / f"{DEAD_PID}-5" / "a.txt").parent
        live_ledger = write(self._saved / "Automation" / "LockedSaveFiles" / str(LIVE_PID))
        for leftover in find_leftovers(self._saved, lambda pid: pid == LIVE_PID):
            if leftover.removable:
                self.assertEqual(remove_leftover(leftover), "")
        self.assertFalse(pile.exists())
        self.assertTrue(live_ledger.exists())

    def test_this_process_is_alive(self) -> None:
        self.assertTrue(is_process_alive(os.getpid()))
        self.assertTrue(is_process_alive(0))   # 모르는 pid 는 도는 것으로 본다


if __name__ == "__main__":
    unittest.main()
