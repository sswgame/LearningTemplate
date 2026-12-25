"""
`golden-review` 회귀 검사. 영역 읽기, 자르기 화소 좌표(엔진 `AutomationImage::reduce` 와 같은 식), 상자 평균, 시나리오에서 영역 찾기, PPM · PNG 쓰기.

실행: python -X utf8 Scripts/verify/golden/tests/test_golden_review.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from common.script_command import CommandError  # noqa: E402
from common.golden_names import GOLDEN_ROOT, make_meta_path, parse_mismatched_goldens, parse_mismatched_shots  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from verify.golden.golden_review import Region, find_expect_image, make_row, read_golden_source, read_ppm, reduce_box, to_golden_path, write_png  # noqa: E402

# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다
import numpy as np  # noqa: E402

GOLDEN = "fixture/golden/dev/game/automation/p/game.p.view.sky.dx12.ppm"
GOLDEN_PATH = f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.view.sky.dx12.ppm"
SCENARIO = """<Scenario name="game.p.view">
  <Steps>
    <ExpectImage golden="ground" file="ground.ppm"/>
    <expectimage Golden="sky" File="shots/sky.ppm" Region="0.25, 0, 0.75 ,0.5"/>
  </Steps>
</Scenario>"""


class GoldenReviewTest(unittest.TestCase):
    def test_region_parse(self) -> None:
        self.assertEqual(Region.parse("0.25, 0, 0.75 ,0.5"), Region(0.25, 0.0, 0.75, 0.5))
        for text in ("0,0,1", "0,0,1,1.5", "0.5,0,0.5,1", "a,0,1,1", "0,0.6,1,0.4"):
            with self.assertRaises(CommandError, msg=text):
                Region.parse(text)

    def test_region_pixels(self) -> None:
        self.assertEqual(Region().to_pixels(1920, 1080), (0, 0, 1920, 1080))
        self.assertEqual(Region(0.25, 0.0, 0.75, 0.5).to_pixels(8, 6), (2, 0, 6, 3))
        self.assertEqual(Region(0.1, 0.1, 0.33, 0.9).to_pixels(10, 10), (1, 1, 3, 9), "시작은 내림, 끝은 반올림")
        with self.assertRaises(CommandError):
            Region(0.0, 0.0, 0.01, 1.0).to_pixels(10, 10)

    def test_reduce_box_crops_first(self) -> None:
        image = np.zeros((4, 8, 3), dtype=np.uint8)
        image[:, 4:] = 200          # 오른쪽 절반만 밝다
        image[0, 4] = (0, 100, 255)
        whole = reduce_box(image, (0, 0, 8, 4), 2, 1)
        self.assertEqual(whole.shape, (1, 2, 3))
        self.assertEqual(whole[0, 0].tolist(), [0, 0, 0])
        self.assertEqual(whole[0, 1].tolist(), [188, 194, 203], "16 화소 평균, 반올림")
        cropped = reduce_box(image, Region(0.5, 0.0, 1.0, 0.5).to_pixels(8, 4), 2, 1)
        self.assertEqual(cropped[0].tolist(), [[150, 175, 214], [200, 200, 200]], "영역 안에서만 평균한다")

    def test_reduce_box_larger_size(self) -> None:
        image = np.arange(2 * 2 * 3, dtype=np.uint8).reshape(2, 2, 3)
        self.assertTrue(np.array_equal(reduce_box(image, (0, 0, 2, 2), 2, 2), image))
        self.assertEqual(reduce_box(image, (0, 0, 2, 2), 4, 3).shape, (3, 4, 3))

    def test_mismatch_line_gives_shot_and_golden(self) -> None:
        line = f"step 3: differs from its golden: shots/sky.ppm vs {GOLDEN}: 2.1% differing (at most 0.5%)"
        self.assertEqual(parse_mismatched_shots(line), {GOLDEN: "shots/sky.ppm"})
        self.assertEqual(parse_mismatched_goldens(line), {GOLDEN})

    def test_expect_image_ignores_case(self) -> None:
        self.assertEqual(find_expect_image(SCENARIO, "sky"), {"golden": "sky", "file": "shots/sky.ppm", "region": "0.25, 0, 0.75 ,0.5"})
        self.assertIsNone(find_expect_image(SCENARIO, "missing"))

    def test_golden_source_from_meta(self) -> None:
        # 시나리오는 골든 메타의 `scenario` 칸이 정한다(파일 이름 앞머리로 짐작하지 않는다)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "Content/game/hub/dev/automation/p").mkdir(parents=True)
            (root / "Content/game/hub/dev/automation/p/view.scenario.xml").write_text(SCENARIO, encoding="utf-8")
            (root / GOLDEN_PATH).parent.mkdir(parents=True)
            for golden_name in ("sky", "none"):
                (root / make_meta_path(GOLDEN_PATH.replace(".sky.", f".{golden_name}."))).write_text('{\n    "scenario": "dev/game/automation/p/view.scenario.xml"\n}\n', encoding="utf-8")
            source = read_golden_source(root, GOLDEN_PATH)
            self.assertEqual((source.scenario_name, source.expect["region"]), ("game.p.view", "0.25, 0, 0.75 ,0.5"))
            no_meta = f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.view.ground.dx12.ppm"
            for golden_path in (f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.view.none.dx12.ppm", "Content/game/hub/dev/automation/p/golden/game.p.view.sky.dx12.ppm", no_meta):
                with self.assertRaises(CommandError, msg=golden_path):
                    read_golden_source(root, golden_path)

    def test_golden_argument(self) -> None:
        root = get_project_root()
        self.assertEqual(to_golden_path(root, GOLDEN), GOLDEN_PATH)
        self.assertEqual(to_golden_path(root, GOLDEN_PATH), GOLDEN_PATH)
        self.assertEqual(to_golden_path(root, str(root / GOLDEN_PATH)), GOLDEN_PATH)
        with self.assertRaises(CommandError):
            to_golden_path(root, "dev/game/automation/p/golden/game.p.view.sky.dx12.ppm")
        with tempfile.TemporaryDirectory() as outside, self.assertRaises(CommandError):   # 저장소 밖 절대 경로는 ValueError 트레이스백이 아니라 명령 실패다
            to_golden_path(root, str(Path(outside) / "a.ppm"))

    def test_ppm_and_png_files(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            ppm = Path(temp) / "a.ppm"
            ppm.write_bytes(b"P6\n2 1\n255\n" + bytes([1, 2, 3, 4, 5, 6]))
            image = read_ppm(ppm)
            self.assertEqual(image.tolist(), [[[1, 2, 3], [4, 5, 6]]])
            ppm.write_bytes(b"P6\n2 1\n255\n" + bytes([1, 2]))
            with self.assertRaises(CommandError):
                read_ppm(ppm)
            png = Path(temp) / "a.png"
            row = make_row(image, image)
            write_png(png, row)
            data = png.read_bytes()
            self.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"))
            idat = data[data.index(b"IDAT") + 4:data.index(b"IEND") - 8]
            self.assertEqual(len(zlib.decompress(idat)), row.shape[0] * (1 + row.shape[1] * 3))


if __name__ == "__main__":
    unittest.main()
