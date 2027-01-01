#!/usr/bin/env python3
"""
changed 단계의 이어 돌기(`changed_tests.run_changed` + `item_inputs`) — 통과한 항목을 입력이 같으면 다시 띄우지 않고, 입력이 바뀌었거나 못 가리면 다시 띄운다.

실행: python -X utf8 Scripts/Test/verify/test_item_inputs.py (CTest `Scripts.ItemInputs`).
"""

from __future__ import annotations

import json
import sys
import threading
import unittest
from pathlib import Path
from typing import Sequence
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))

from common import git  # noqa: E402
from common.app_run import read_value  # noqa: E402
from common.content_layout import LAYOUT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.run_process import ExitCode, ProcessResult  # noqa: E402
from verify import changed_tests, item_inputs  # noqa: E402
from changed_stage_fixture import PRESET, SCENARIOS, UNIT_SOURCE, ChangedStageCase  # noqa: E402


class ItemInputsTest(ChangedStageCase):
    def test_interrupted_run_continues(self) -> None:
        self.interrupt_run()
        self.assertEqual(self.run_stage(), SCENARIOS[2:], "끝난 단위 · 시나리오 둘은 다시 돌지 않는다")
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)
        passed = json.loads((self.root / "build" / PRESET / changed_tests.PASSED_TESTS_FILE).read_text(encoding="utf-8"))
        self.assertEqual((passed["scenarios"], passed["tests"]), (SCENARIOS, ["Scenario.game"]), "gpu-release 가 뺄 몫에는 끊긴 실행의 통과도 든다")

    def test_interrupted_run_continues_after_code_fix(self) -> None:
        """코드를 고쳐 바이너리가 바뀌면 해시는 모두 어긋난다. 진 실행을 이을 때와 같이 못 끝낸 몫만 돈다(사용자 결정 2026-11-30)."""
        self.interrupt_run()
        write_fixture_file(self.root / "Source/Engine/Foo.cpp", "int a;\n")
        write_fixture_file(self.bin / "Modules/Engine/Engine.dll", "engine 2")
        self.commit("코드를 고친다")
        self.assertEqual(self.run_stage(), SCENARIOS[2:])

    def test_fix_after_failure_keeps_passed_scenarios(self) -> None:
        """진 실행이 모든 파일을 못 끝낸 몫으로 남겨 통과 항목을 다시 골라도, 빌드만 고친 실행은 진 것만 돈다."""
        self.failing = {SCENARIOS[1]}
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS])
        self.failing = set()
        record = self.root / "build/Verify/failed_tests.json"
        document = json.loads(record.read_text(encoding="utf-8"))
        document["changed"]["tests"] = [LAYOUT.make_content_path(scenario) for scenario in SCENARIOS]
        record.write_text(json.dumps(document), encoding="utf-8")
        write_fixture_file(self.root / "Source/Engine/Foo.cpp", "int a;\n")
        write_fixture_file(self.bin / "Modules/Engine/Engine.dll", "engine 2")
        self.commit("코드를 고친다")
        self.assertEqual(self.run_stage(), [SCENARIOS[1]], self.output)

    def test_stops_after_failures(self) -> None:
        """진 실행이 문턱(이 테스트의 흉내 값 1)에 닿으면 남은 것을 띄우지 않고, 다음 실행이 이어 돈다."""
        self.failing = {SCENARIOS[1]}
        with mock.patch.object(self, "failure_stop", 1):
            self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:2]], self.output)
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.failing = set()
        self.write_scenario(SCENARIOS[1], "고침")
        self.commit("시나리오를 고친다")
        self.assertEqual(self.run_stage(), SCENARIOS[1:], self.output)

    def overlap(self, slot_count: int) -> None:
        """묶음(시나리오 하나씩) @p slot_count 개가 함께 떠야 넘어간다."""
        self.slot_count, self.item_command, self.barrier = slot_count, ["App", "-scenario-backends=all"], threading.Barrier(slot_count)

    def test_concurrent_runs_keep_the_records(self) -> None:
        """겹쳐 돌아도 통과 · 못 끝낸 몫의 기록이 빠지지 않는다."""
        self.overlap(len(SCENARIOS))
        self.failing = {SCENARIOS[1]}
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS], self.output)
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.assertEqual(self.read_record(), [LAYOUT.make_content_path(SCENARIOS[1]), self.golden(SCENARIOS[1])], "진 시나리오를 고른 파일만 남는다")
        passed = json.loads((self.root / "build" / PRESET / changed_tests.PASSED_TESTS_FILE).read_text(encoding="utf-8"))
        self.assertEqual(passed["scenarios"], [SCENARIOS[0], *SCENARIOS[2:]])
        self.failing, self.barrier = set(), None
        self.move_base()
        self.assertEqual(self.run_stage(), [SCENARIOS[1]], self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

    def test_concurrent_runs_stop_after_failures(self) -> None:
        """이미 도는 실행은 끝까지 돌고, 문턱에 닿은 뒤의 것은 띄우지 않는다."""
        self.overlap(2)
        self.failing, self.failure_stop = set(SCENARIOS[:2]), 1
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:2]], self.output)
        self.assertIn("남은 2 개는 띄우지 않았다", self.output)
        self.assertEqual(self.read_record(), sorted([*(LAYOUT.make_content_path(scenario) for scenario in SCENARIOS), self.golden(SCENARIOS[1])]))

    def test_document_commit_runs_nothing(self) -> None:
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS])
        write_fixture_file(self.root / "docs/NEXT.md", "할 일\n")
        self.commit("문서")
        self.move_base()
        self.assertEqual(self.run_stage(), [], self.output)
        self.assertEqual(self.exit_code, ExitCode.PASSED)
        self.assertIn("시나리오 4 · 단위와 ctest 항목 1", self.output)

    def test_fixed_scenario_runs_alone(self) -> None:
        self.failing = {SCENARIOS[1]}
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS])
        self.assertEqual(self.exit_code, ExitCode.FAILURE)
        self.failing = set()
        self.write_scenario(SCENARIOS[1], "고침")
        self.commit("시나리오를 고친다")
        self.assertEqual(self.run_stage(), [SCENARIOS[1]])
        self.assertEqual(self.exit_code, ExitCode.PASSED, self.output)

        self.write_scenario(SCENARIOS[3], "고침")
        self.commit("다른 시나리오를 고친다")
        self.move_base()
        self.assertEqual(self.run_stage(), ["UnitTests", SCENARIOS[3]], "기준 뒤 전부를 골라도 그 시나리오와, 모든 시나리오가 입력인 단위 실행만 돈다")

    def test_changed_inputs_run_again(self) -> None:
        """거짓 통과 금지 — 바이너리 · 에셋 · 설정은 모든 시나리오의 입력이고, 골든은 제 시나리오의 입력이다. 진 항목은 통과 기록에 남지 않는다."""
        everything = ["UnitTests", *SCENARIOS]
        self.assertEqual(self.run_stage(), everything)
        for path in (self.bin / "Modules/Engine/Engine.dll", self.root / LAYOUT.make_content_path("game/maps/a.scene.xml"), self.root / "Config/Engine/New.json"):
            with self.subTest(path=path.name):
                write_fixture_file(path, "{ }")
                self.move_base()
                self.assertEqual(self.run_stage(), everything)
        write_fixture_file(self.root / self.golden(SCENARIOS[1]), json.dumps({"scenario": SCENARIOS[1], "tolerance": 2}))
        self.commit("골든")
        self.move_base()
        self.assertEqual(self.run_stage(), ["UnitTests", SCENARIOS[1]])
        self.failing = {SCENARIOS[0]}
        self.assertEqual(self.run_stage(full=True), everything, "--full 은 기록을 보지 않는다")
        self.move_base()
        self.assertEqual(self.run_stage(), [SCENARIOS[0]], "같은 입력으로 진 항목은 다시 돈다")

    def test_snapshot_lists_the_index_only_when_it_changed(self) -> None:
        """결함: 실행마다 뜨는 입력이 `ls-files` 와 `status` 를 늘 둘 다 띄워 git 이 많은 이 테스트가 부하 때 120 초를 넘겼다. 인덱스가 그대로면 `status` 하나다."""
        reader = item_inputs.InputReader(self.root, self.bin)
        list_call: list[str] = []

        def take() -> dict[str, str]:
            list_call.clear()
            with (mock.patch.object(item_inputs, "run_git_or_raise", lambda argument, **option: list_call.append(argument[0]) or git.run_git_or_raise(argument, **option)),
                  mock.patch.object(item_inputs, "run_git_bytes_or_raise",
                                    lambda argument, **option: list_call.append(argument[0]) or git.run_git_bytes_or_raise(argument, **option))):
                snapshot = reader.take()
            return {path: blob for map_file in (snapshot.map_shared, *snapshot.map_owned.values()) for path, blob in map_file.items()}

        take()
        take()
        self.assertEqual(list_call, ["status"])

        scene = LAYOUT.make_content_path("game/maps/a.scene.xml")
        deleted, staged_deleted, untracked = LAYOUT.make_content_path(SCENARIOS[0]), LAYOUT.make_content_path(SCENARIOS[2]), "Config/Engine/New.json"
        write_fixture_file(self.root / scene, "<Scene>고침</Scene>\n")
        write_fixture_file(self.root / UNIT_SOURCE, "// 스테이지한 고침\n")
        run_fixture_git(self.root, "add", UNIT_SOURCE)
        write_fixture_file(self.root / untracked, "{}\n")
        (self.root / deleted).unlink()
        run_fixture_git(self.root, "rm", "-q", staged_deleted)
        map_blob = take()
        self.assertEqual(list_call, ["status", "ls-files", "hash-object"])
        for path in (scene, UNIT_SOURCE, untracked):
            self.assertEqual(map_blob[path], run_fixture_git(self.root, "hash-object", path).strip(), path)
        self.assertNotIn(deleted, map_blob)
        self.assertNotIn(staged_deleted, map_blob)

        self.commit("고친 것을 커밋한다")
        map_blob = take()
        self.assertEqual(list_call, ["status", "ls-files"])
        self.assertEqual(map_blob[scene], run_fixture_git(self.root, "hash-object", scene).strip(), "커밋 뒤에는 새 인덱스의 블롭이다")

    def test_input_changed_during_the_run_is_not_recorded(self) -> None:
        original = self.fake_process

        def edit_while_running(command: Sequence[str], **options: object) -> ProcessResult:
            if SCENARIOS[2] == read_value(command, "scenario"):
                write_fixture_file(self.bin / "App.exe", "app 2")
            return original(command, **options)

        with mock.patch.object(self, "fake_process", edit_while_running):
            self.run_stage()
        self.move_base()
        self.assertEqual(self.run_stage(), ["UnitTests", *SCENARIOS[:3]], "바뀐 뒤에 띄운 넷째만 지금 입력으로 통과했다")


if __name__ == "__main__":
    unittest.main()
