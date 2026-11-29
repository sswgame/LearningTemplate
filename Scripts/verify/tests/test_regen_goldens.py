"""
`common/golden_names.py` 와 `regen-goldens` 회귀 검사. 골든 이름 나누기, 실패 줄 읽기(이름 안 `.ppm`), 확인 · 지우기 · 기록 차례.

실행: python -X utf8 Scripts/verify/tests/test_regen_goldens.py (CTest `Scripts.RegenGoldens`). 임시 폴더만 쓴다.
"""

from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.golden_names import (  # noqa: E402
    GoldenImageName, has_scenario_prefix, make_meta_path, parse_golden_image, parse_mismatched_goldens, parse_recorded_goldens, read_scenario_name_text,
)
from verify.regen_goldens import make_regen_command, record_mismatched_goldens, resolve_golden  # noqa: E402

GOLDEN = "game/p/automation/golden/game.p.ppmat_shot.view.dx12.ppm"


def mismatch_line(golden: str) -> str:
    return (f"[Scenario] step 3 failed: differs from its golden: C:/Saved/My Shots/view.ppm vs {golden}: 2.1% differing (at most 0.5%), "
            "mean distance 0.01 (at most 0.02), largest deep region 40 px (at most 64) - fail\n")


class GoldenNamesTest(unittest.TestCase):
    def test_parse_golden_image(self) -> None:
        self.assertEqual(parse_golden_image("a/golden/s.n.vk.linux.ppm"), GoldenImageName("a/golden/s.n", "vk", "Linux"))
        self.assertEqual(parse_golden_image("a/golden/s.ppmat_n.dx12.ppm"), GoldenImageName("a/golden/s.ppmat_n", "dx12", "Windows"))
        self.assertIsNone(parse_golden_image("a/golden/s.n.dx12.golden.json"))
        self.assertEqual(make_meta_path("a/golden/s.n.dx12.ppm"), "a/golden/s.n.dx12.golden.json")

    def test_scenario_name(self) -> None:
        self.assertEqual(read_scenario_name_text('<Scenario version="0" name="game.p.view">'), "game.p.view")
        self.assertEqual(read_scenario_name_text("<Scenario name = 'editor.e'>"), "editor.e")
        self.assertIsNone(read_scenario_name_text("<Scenario version='0'>"))
        self.assertTrue(has_scenario_prefix("game.x.a.shot.dx12.ppm", "game.x.a"))
        self.assertFalse(has_scenario_prefix("game.x.ab.shot.dx12.ppm", "game.x.a"))

    def test_mismatch_inside_ppm_name(self) -> None:
        # 이름 안의 `.ppm`(ppmat_)에서 끊으면 없는 파일을 지우고 진 골든은 남는다. 찍은 파일 경로의 공백도 견딘다.
        text = mismatch_line(GOLDEN) + mismatch_line(GOLDEN)
        self.assertEqual(parse_mismatched_goldens(text), {GOLDEN})
        recorded = f"no golden {GOLDEN} yet - recorded it now; review the image, commit it and run again without recording"
        self.assertEqual(parse_recorded_goldens(recorded), {GOLDEN})
        self.assertEqual(parse_recorded_goldens(f"no golden {GOLDEN} yet - run with -scenario-record-missing-golden"), set())


class RegenGoldensTest(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.content = Path(self.folder.name) / "Content"
        self.image = self.content / GOLDEN
        self.image.parent.mkdir(parents=True)
        self.image.write_bytes(b"old")
        self.meta = self.content / make_meta_path(GOLDEN)
        self.meta.write_text("{}", encoding="utf-8")

    def tearDown(self) -> None:
        self.folder.cleanup()

    def test_mismatched_image_only_is_recorded(self) -> None:
        calls: list[tuple[int, bool]] = []
        extra = "game/p/automation/golden/game.p.view.new.dx12.ppm"

        def run_chain(round_number: int, record: bool) -> tuple[int, str]:
            calls.append((round_number, record))
            if record:
                self.assertFalse(self.image.exists(), "기록 전에 진 그림을 지운다")
                self.assertTrue(self.meta.exists(), ".golden.json 은 남긴다")
                self.image.write_bytes(b"new")
                (self.content / extra).write_bytes(b"x")
                return 1, f"no golden {GOLDEN} yet - recorded it now\nno golden {extra} yet - recorded it now\n"
            return (1, mismatch_line(GOLDEN)) if round_number == 1 else (0, "")

        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(run_chain, self.content, 3), 0)
        self.assertEqual(calls, [(1, False), (1, True), (2, False)])
        self.assertEqual(self.image.read_bytes(), b"new")
        self.assertFalse((self.content / extra).exists(), "원래 없던 골든은 뜨지 않는다")

    def test_chain_failure_without_mismatch_is_not_done(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(lambda round_number, record: (1, ""), self.content, 3), 1)
        self.assertEqual(self.image.read_bytes(), b"old")

    def test_gives_up_after_rounds(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(lambda round_number, record: (1, "" if record else mismatch_line(GOLDEN)), self.content, 2), 1)

    def test_rejects_paths_outside_golden_folder(self) -> None:
        for golden_id in ("game/p/scene.ppm", "../x/golden/a.ppm", "game/p/golden/a.golden.json"):
            with self.assertRaises(SystemExit, msg=golden_id):
                resolve_golden(self.content, golden_id)

    def test_command(self) -> None:
        chain = ["App", "-unattended", "-scenario=a.scenario.xml,b.scenario.xml", "-scenario-backends=dx12,vk", "-log-file=x.log"]
        command = make_regen_command(chain, None, Path("out"), record=True)
        self.assertIn("-scenario-backends=dx12,vk", command)
        self.assertNotIn("-log-file=x.log", command)
        self.assertEqual(command[-1], "-scenario-record-missing-golden")
        command = make_regen_command(chain, "vk", Path("out"), record=False)
        self.assertIn("-scenario-backends=vk", command)
        self.assertNotIn("-scenario-record-missing-golden", command)


if __name__ == "__main__":
    unittest.main()
