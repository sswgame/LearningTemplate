"""
scenario_determinism 회귀 검사 — 돌릴 차례, 바이트 비교, 진 실행 · 사진 없는 시나리오를 통과로 치지 않는 것.

실행: python -X utf8 Scripts/verify/scenario/tests/test_scenario_determinism.py (CTest `Scripts.ScenarioDeterminism`). 앱을 띄우지 않고 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from typing import Sequence

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from verify.scenario.scenario_determinism import SequenceResult, find_determinism_problems, make_sequence_command, make_stage_runs  # noqa: E402
from verify.scenario.scenario_reports import describe_stage_skip  # noqa: E402


class FakeApp:
    """단계마다 산출물 폴더 하나를 만드는 가짜 앱 — `contents` 가 그 단계에서 찍는 사진의 내용을 정한다. `skip_reason` 이 있으면 대상 단계가 모두 건너뛴다(`<SkipUnless>`)."""

    def __init__(self, root: Path, contents: list[bytes | None], skip_reason: str = "") -> None:
        self._root = root
        self._contents = list(contents)
        self._count = 0
        self._skip_reason = skip_reason
        self.launches = 0

    def run(self, list_stage: Sequence[str]) -> SequenceResult:
        self.launches += 1
        for stage in list_stage:
            if stage != "target":
                continue
            self._count += 1
            folder = self._root / "name" / str(self._count)
            folder.mkdir(parents=True)
            content = self._contents.pop(0)
            if content is not None:
                (folder / "view.ppm").write_bytes(content)
        return SequenceResult(skip_reason=self._skip_reason)


class ScenarioDeterminismTest(unittest.TestCase):
    def list_problems(self, contents: list[bytes | None], skip_reason: str = "") -> list[str]:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            return find_determinism_problems(["before", "target"], 1, "name", root, FakeApp(root, contents, skip_reason).run).problems

    def test_stage_runs_place_the_chain_neighbor_before_the_last(self) -> None:
        self.assertEqual(make_stage_runs(["a", "b", "c"], 1), (["b", "b", "a", "b"], ["혼자", "두 번 이어", "앞 단계 하나"]))
        self.assertEqual(make_stage_runs(["a", "b"], 0)[0], ["a", "a", "b", "a"])
        self.assertEqual(make_stage_runs(["a"], 0), (["a", "a"], ["혼자", "두 번 이어"]))

    def test_one_launch_per_scenario(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            app = FakeApp(Path(temporary), [b"x", b"x", b"x"])
            self.assertEqual(find_determinism_problems(["before", "target"], 1, "name", Path(temporary), app.run).problems, [])
            self.assertEqual(app.launches, 1, "혼자 · 두 번 이어 · 앞 단계 하나를 한 기동으로 돈다")

    def test_same_bytes_pass(self) -> None:
        self.assertEqual(self.list_problems([b"x", b"x", b"x"]), [])

    def test_one_different_photo_is_named(self) -> None:
        list_problem = self.list_problems([b"x", b"x", b"y"])
        self.assertEqual(len(list_problem), 1)
        self.assertIn("view.ppm", list_problem[0])
        self.assertIn("앞 단계 하나", list_problem[0])

    def test_scenario_without_images_is_not_a_pass(self) -> None:
        self.assertEqual(len(self.list_problems([None, None, None])), 1)

    def test_skipped_scenario_passes_with_its_reason(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            verdict = find_determinism_problems(["before", "target"], 1, "name", root, FakeApp(root, [None, None, None], "no HDR10").run)
        self.assertEqual(verdict.problems, [], "이 기기가 받지 않아 건너뛴 시나리오는 견줄 사진이 없어도 지지 않는다")
        self.assertIn("no HDR10", verdict.note)

    def test_stage_skip_is_read_only_when_every_report_skipped(self) -> None:
        skipped = {"name": "s", "result": "Skipped", "reason": "no HDR10"}
        self.assertEqual(describe_stage_skip([skipped, dict(skipped)], "s"), "no HDR10")
        self.assertEqual(describe_stage_skip([skipped, {"name": "s", "result": "Passed"}], "s"), "", "한 번이라도 돌았으면 사진을 견준다")
        self.assertEqual(describe_stage_skip([], "s"), "")

    def test_command_runs_one_backend(self) -> None:
        chain = ["App.exe", "-scenario=first.scenario.xml,second.scenario.xml", "-scenario-backends=all", "-scenario-backend-split=independent", "-scenario-keep-going"]
        command = make_sequence_command(chain, ["second.scenario.xml", "second.scenario.xml"], "dx12", Path("r.json"), Path("p.log"))
        self.assertIn("-scenario=second.scenario.xml,second.scenario.xml", command)
        self.assertIn("-scenario-backends=dx12", command)
        self.assertFalse(any("split" in part for part in command))
        self.assertEqual(command.count("-scenario-keep-going"), 1, "앞 단계가 져도 대상 단계가 돈다")

    def test_failed_run_is_not_compared(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            verdict = find_determinism_problems(["target"], 0, "name", Path(temporary), lambda list_stage: SequenceResult(problem="GoldenMismatch"))
            self.assertIn("GoldenMismatch", verdict.problems[0])


if __name__ == "__main__":
    unittest.main()
