#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/refactor/migrate_replay_steps.py

시나리오가 개발 명령 줄(`<DevCommand line="replay.…"/>`)로 하던 리플레이 기록 · 재생 · 비교를 리플레이 단계로 옮긴다.

  replay.record N · (ExpectLog) · AdvanceSimulation F · replay.save X · (ExpectLog)  →  <ReplayRecord file="X" ticks="F" keyIntervalTicks="N"/>
  replay.play X · (ExpectLog) · (AdvanceSimulation) · (replay.seek Ss · (ExpectLog) · (AdvanceSimulation))  →  <ReplayPlay file="X" seekSeconds="S"/>
  replay.diff A B · (ExpectLog)  →  <ExpectReplayHashes file="A" other="B"/>

개발 명령 줄은 답 글을 로그로 보고 시간을 프레임 수로 기다렸다. 단계는 세션 상태를 조건으로 기다린다. 경로 앞의 `{out}/` 는 지운다(단계가 산출물 폴더 기준으로 읽는다).
옮긴 줄은 다시 맞지 않으므로 여러 번 돌려도 같다. 틱 수로 적은 탐색(`replay.seek 30`)처럼 옮길 수 없는 줄은 그대로 두고 알린다.

  py -3 -m Scripts migrate-replay-steps [--check]     # --check 는 옮길 줄이 남았으면 1
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

from common.command import Command, ScriptContext
from common.exit_code import ExitCode

SCENARIO_ROOTS = ("Content", "IntegrationTests", "Test")
_SEP = r"[ \t]*\r?\n[ \t]*"
_EXPECT_REPLY = rf"(?:{_SEP}<ExpectLog id=\"DevCommand\.Reply\"[^>]*/>)?"
_ADVANCE = rf"(?:{_SEP}<AdvanceSimulation frames=\"\d+\"/>)?"
_PATH = r"(?:\{out\}/)?([^\s\"]+)"

RECORD = re.compile(
    rf"<DevCommand line=\"replay\.record (\d+)\"/>{_EXPECT_REPLY}{_SEP}<AdvanceSimulation frames=\"(\d+)\"/>{_SEP}<DevCommand line=\"replay\.save {_PATH}\"/>{_EXPECT_REPLY}"
)
PLAY = re.compile(
    rf"<DevCommand line=\"replay\.play {_PATH}\"/>{_EXPECT_REPLY}{_ADVANCE}(?:{_SEP}<DevCommand line=\"replay\.seek ([0-9.]+)s\"/>{_EXPECT_REPLY}{_ADVANCE})?"
)
DIFF = re.compile(rf"<DevCommand line=\"replay\.diff {_PATH} {_PATH}\"/>{_EXPECT_REPLY}")
LEFTOVER = re.compile(r"<DevCommand line=\"replay\.(?:record|save|play|seek|diff)\b[^\"]*\"/>")


def migrate_text(text: str) -> str:
    """옮긴 글. 옮길 줄이 없으면 그대로다."""
    text = RECORD.sub(lambda m: f'<ReplayRecord file="{m[3]}" ticks="{m[2]}" keyIntervalTicks="{m[1]}"/>', text)
    text = PLAY.sub(lambda m: f'<ReplayPlay file="{m[1]}"' + (f' seekSeconds="{m[2]}"' if m[2] else "") + "/>", text)
    return DIFF.sub(lambda m: f'<ExpectReplayHashes file="{m[1]}" other="{m[2]}"/>', text)


def find_leftovers(text: str) -> list[str]:
    """옮기지 못하고 남은 개발 명령 줄."""
    return LEFTOVER.findall(text)


class MigrateReplayStepsCommand(Command):
    name = "migrate-replay-steps"
    help = "시나리오의 replay.* 개발 명령 줄을 <ReplayRecord> · <ReplayPlay> · <ExpectReplayHashes> 로 옮긴다(멱등). --check 는 남았으면 1"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--check", action="store_true", help="고치지 않고 옮길 줄이 남았는지만 본다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root: Path = context.root
        changed = 0
        leftover = 0
        for top in SCENARIO_ROOTS:
            for path in sorted((root / top).rglob("*.scenario.xml")):
                text = path.read_bytes().decode("utf-8")   # 줄 끝을 그대로 둔다(read_text 는 CRLF 를 바꾼다)
                migrated = migrate_text(text)
                for line in find_leftovers(migrated):
                    leftover += 1
                    print(f"[migrate-replay-steps] 옮기지 못함 {path.relative_to(root).as_posix()}: {line}")
                if migrated == text:
                    continue
                changed += 1
                print(f"[migrate-replay-steps] {'옮길 것' if args.check else '옮김'} {path.relative_to(root).as_posix()}")
                if not args.check:
                    path.write_text(migrated, encoding="utf-8", newline="")
        print(f"[migrate-replay-steps] 파일 {changed} 개{' 남음' if args.check else ' 옮김'}, 옮기지 못한 줄 {leftover} 개")
        return ExitCode.FAILURE if leftover or (args.check and changed) else ExitCode.PASSED
