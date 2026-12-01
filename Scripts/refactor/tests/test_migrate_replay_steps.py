"""
migrate-replay-steps 회귀 검사. replay.* 개발 명령 줄 묶음이 리플레이 단계로 옮겨지고, 두 번 돌려도 같으며, 옮길 수 없는 줄은 남아 알려진다.

실행: python -X utf8 Scripts/refactor/tests/test_migrate_replay_steps.py
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from refactor.migrate_replay_steps import find_leftovers, migrate_text  # noqa: E402

OLD = """\t<DevCommand line="replay.record 120"/>
\t<ExpectLog id="DevCommand.Reply" contains="replay: recording from tick" atLeast="1"/>
\t<AdvanceSimulation frames="30"/>
\t<DevCommand line="replay.save {out}/a.swreplay"/>
\t<ExpectLog id="DevCommand.Reply" contains="chunk(s) written" atLeast="1"/>
\t<AdvanceSimulation frames="2"/>
\t<DevCommand line="intent.play {out}/a.swreplay"/>
\t<DevCommand line="replay.play {out}/a.swreplay"/>
\t<ExpectLog id="DevCommand.Reply" contains="replay: playing" atLeast="1"/>
\t<AdvanceSimulation frames="5"/>
\t<DevCommand line="replay.seek 0.25s"/>
\t<ExpectLog id="DevCommand.Reply" contains="replay: seeking to tick" atLeast="1"/>
\t<AdvanceSimulation frames="30"/>
\t<DevCommand line="replay.diff {out}/a.swreplay {out}/b.swreplay"/>
\t<ExpectLog id="DevCommand.Reply" contains="replay: no tick differs" atLeast="1"/>
\t<Pass/>
"""

NEW = """\t<ReplayRecord file="a.swreplay" ticks="30" keyIntervalTicks="120"/>
\t<AdvanceSimulation frames="2"/>
\t<DevCommand line="intent.play {out}/a.swreplay"/>
\t<ReplayPlay file="a.swreplay" seekSeconds="0.25"/>
\t<ExpectReplayHashes file="a.swreplay" other="b.swreplay"/>
\t<Pass/>
"""


class MigrateReplayStepsTest(unittest.TestCase):
    def test_moves_dev_command_blocks_to_steps(self) -> None:
        self.assertEqual(migrate_text(OLD), NEW)

    def test_is_idempotent(self) -> None:
        self.assertEqual(migrate_text(NEW), NEW)

    def test_crlf_is_kept(self) -> None:
        self.assertEqual(migrate_text(OLD.replace("\n", "\r\n")), NEW.replace("\n", "\r\n"))

    def test_tick_seek_is_left_and_reported(self) -> None:
        text = '\t<DevCommand line="replay.seek 30"/>\n'
        self.assertEqual(migrate_text(text), text)
        self.assertEqual(find_leftovers(text), ['<DevCommand line="replay.seek 30"/>'])


if __name__ == "__main__":
    unittest.main()
