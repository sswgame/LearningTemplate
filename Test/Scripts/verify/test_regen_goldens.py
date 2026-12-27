"""
`common/content_layout.py` 와 `regen-goldens` 회귀 검사. 골든 이름 나누기, 엔진 id ↔ 저장소 경로, 실패 줄 읽기(이름 안 `.ppm`), 확인 · 지우기 · 기록 차례.

실행: python -X utf8 Test/Scripts/verify/test_regen_goldens.py (CTest `Scripts.RegenGoldens`). 임시 폴더만 쓴다.
"""

from __future__ import annotations

import contextlib
import io
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.project_constants import CONTENT_FOLDERS_FILE  # noqa: E402
from common.content_layout import (  # noqa: E402
    GOLDEN_ROOT, GoldenImageName, GoldenMetaError, make_golden_folder, make_golden_id, make_golden_path, make_meta_path, parse_golden_image,
    parse_mismatched_goldens, parse_recorded_goldens, read_meta_scenario, read_scenario_name_text,
)
from common.project_paths import get_project_root  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from verify.regen_goldens import make_regen_command, record_mismatched_goldens, resolve_golden  # noqa: E402

GOLDEN = "fixture/golden/dev/game/automation/p/game.p.ppmat_shot.view.dx12.ppm"
GOLDEN_PATH = f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.ppmat_shot.view.dx12.ppm"


def _mismatch_line(golden: str) -> str:
    return (f"[Scenario] step 3 failed: differs from its golden: C:/My Shots/view.ppm vs {golden}: 2.1% differing (at most 0.5%), "
            "mean distance 0.01 (at most 0.02), largest deep region 40 px (at most 64) - fail\n")


class GoldenNamesTest(unittest.TestCase):
    def test_parse_golden_image(self) -> None:
        self.assertEqual(parse_golden_image("a/golden/s.n.vk.linux.ppm"), GoldenImageName("a/golden/s.n", "vk", "Linux"))
        self.assertEqual(parse_golden_image("a/golden/s.ppmat_n.dx12.ppm"), GoldenImageName("a/golden/s.ppmat_n", "dx12", "Windows"))
        self.assertIsNone(parse_golden_image("a/golden/s.n.dx12.golden.json"))
        self.assertEqual(make_meta_path("a/golden/s.n.dx12.ppm"), "a/golden/s.n.dx12.golden.json")

    def test_id_and_path(self) -> None:
        # 엔진 id(픽스처 도메인) ↔ 저장소 경로(Test/…/Fixtures/golden). 시나리오 옆 옛 자리는 골든이 아니다.
        root = get_project_root()
        self.assertEqual(make_golden_path(root, GOLDEN), GOLDEN_PATH)
        self.assertEqual(make_golden_id(root, GOLDEN_PATH), GOLDEN)
        self.assertIsNone(make_golden_path(root, "dev/game/automation/p/golden/game.p.view.dx12.ppm"))
        self.assertIsNone(make_golden_id(root, "Content/game/hub/dev/automation/p/golden/game.p.view.dx12.ppm"))
        self.assertEqual(make_golden_folder("Content/game/hub/dev/automation/p/view.scenario.xml"), f"{GOLDEN_ROOT}/dev/game/automation/p")
        with self.assertRaises(ValueError):
            make_golden_folder("Test/x/view.scenario.xml")

    def test_scenario_name(self) -> None:
        self.assertEqual(read_scenario_name_text('<Scenario version="0" name="game.p.view">'), "game.p.view")
        self.assertEqual(read_scenario_name_text("<Scenario name = 'editor.e'>"), "editor.e")
        self.assertIsNone(read_scenario_name_text("<Scenario version='0'>"))

    def test_meta_declares_the_scenario(self) -> None:
        self.assertEqual(read_meta_scenario('{\n    "scenario": "dev/game/automation/x/a.scenario.xml",\n    "backend": "vk"\n}\n', "m"), "dev/game/automation/x/a.scenario.xml")
        for text in ('{"backend": "vk"}', '{"scenario": ""}', "[]", "not json"):
            with self.assertRaises(GoldenMetaError, msg=text):
                read_meta_scenario(text, "m")

    def test_mismatch_inside_ppm_name(self) -> None:
        # 이름 안의 `.ppm`(ppmat_)에서 끊으면 없는 파일을 지우고 진 골든은 남는다. 찍은 파일 경로의 공백도 견딘다.
        text = _mismatch_line(GOLDEN) + _mismatch_line(GOLDEN)
        self.assertEqual(parse_mismatched_goldens(text), {GOLDEN})
        recorded = f"no golden {GOLDEN} yet - recorded it now; review the image, commit it and run again without recording"
        self.assertEqual(parse_recorded_goldens(recorded), {GOLDEN})
        self.assertEqual(parse_recorded_goldens(f"no golden {GOLDEN} yet - run with -scenario-record-missing-golden"), set())


class RegenGoldensTest(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        (self.root / CONTENT_FOLDERS_FILE).parent.mkdir(parents=True)
        shutil.copyfile(get_project_root() / CONTENT_FOLDERS_FILE, self.root / CONTENT_FOLDERS_FILE)   # 픽스처 도메인 이름은 저장소 표가 정한다
        self.image = self.root / GOLDEN_PATH
        self.image.parent.mkdir(parents=True)
        self.image.write_bytes(b"old")
        self.meta = self.root / make_meta_path(GOLDEN_PATH)
        self.meta.write_text("{}", encoding="utf-8")

    def tearDown(self) -> None:
        self.folder.cleanup()

    def test_mismatched_image_only_is_recorded(self) -> None:
        calls: list[tuple[int, bool]] = []
        extra = "fixture/golden/dev/game/automation/p/game.p.view.new.dx12.ppm"
        extra_path = self.root / str(make_golden_path(self.root, extra))

        def run_chain(round_number: int, record: bool) -> tuple[int, str]:
            calls.append((round_number, record))
            if record:
                self.assertFalse(self.image.exists(), "기록 전에 진 그림을 지운다")
                self.assertTrue(self.meta.exists(), ".golden.json 은 남긴다")
                self.image.write_bytes(b"new")
                extra_path.write_bytes(b"x")
                return 1, f"no golden {GOLDEN} yet - recorded it now\nno golden {extra} yet - recorded it now\n"
            return (1, _mismatch_line(GOLDEN)) if round_number == 1 else (0, "")

        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(run_chain, self.root, 3), 0)
        self.assertEqual(calls, [(1, False), (1, True), (2, False)])
        self.assertEqual(self.image.read_bytes(), b"new")
        self.assertFalse(extra_path.exists(), "원래 없던 골든은 뜨지 않는다")

    def test_chain_failure_without_mismatch_is_not_done(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(lambda round_number, record: (1, ""), self.root, 3), 1)
        self.assertEqual(self.image.read_bytes(), b"old")

    def test_gives_up_after_rounds(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(lambda round_number, record: (1, "" if record else _mismatch_line(GOLDEN)), self.root, 2), 1)

    def test_rejects_paths_outside_golden_folder(self) -> None:
        for golden_id in ("game/p/scene.ppm", "dev/game/automation/p/golden/a.dx12.ppm", "fixture/golden/../../x/a.ppm", "fixture/golden/game/p/a.golden.json",
                          "fixture/osfiledrop/notes.ppm"):
            with self.assertRaises(CommandError, msg=golden_id):
                resolve_golden(self.root, golden_id)
        self.assertEqual(resolve_golden(self.root, GOLDEN), self.image.resolve())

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
