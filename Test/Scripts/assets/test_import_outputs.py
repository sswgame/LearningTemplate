"""
import-outputs 회귀 검사. 원본 없는 산출물 · 파일 없는 표 줄 · 표에 없는 산출물을 가르고, 정체성을 든 손 파일과 .meta 없는 원본의 산출물은 건드리지 않는다.

실행: python -X utf8 Test/Scripts/assets/test_import_outputs.py. 파일을 만들지 않는다(규칙은 저장소의 `Config/Dev/AssetIdentity.json`).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.project_paths import get_project_root  # noqa: E402
from assets.asset_guid import load_rules, make_meta_text, parse_meta  # noqa: E402
from assets.import_outputs import find_mismatches, make_meta_without_rows  # noqa: E402

SOURCE = "raw/game/x/models/rock.glb"
SOURCE_GUID = "0123456789abcdef0123456789abcdef"
META = make_meta_text(SOURCE, SOURCE_GUID, (("scale", "2"),), outputs=(("/rock.mesh", "11111111111111111111111111111111"), ("/gone.mesh", "22222222222222222222222222222222")))


class ImportOutputsTest(unittest.TestCase):
    def test_three_kinds_are_separated(self) -> None:
        map_text: dict[str, str | None] = {
            SOURCE: "", SOURCE + ".meta": META,
            "game/x/models/rock/rock.mesh": "",                        # 표에 있다
            "game/x/models/rock/old.mesh": "",                         # 표에 없다
            "game/x/models/lost/lost.mesh": "",                        # 원본 후보가 없다
            "game/x/models/hand.prefab.xml": "", "game/x/models/hand.prefab.xml.meta": make_meta_text("hand.prefab.xml", "3" * 32),   # .meta 를 든 손 에셋
            "game/x/models/rock/rock.mirrortable.xml": "<Mirror/>",    # 원본에서 나오지 않는 종류(.meta 가 빠진 것은 asset-ids 몫)
            "raw/game/x/models/bare.glb": "", "game/x/models/bare/bare.mesh": "",   # .meta 없는 원본(asset-ids 몫)
        }
        found = find_mismatches(map_text, load_rules(get_project_root()))
        self.assertEqual(found.list_orphan, ["game/x/models/lost/lost.mesh"])
        self.assertEqual(found.list_unlisted, ["game/x/models/rock/old.mesh"])
        self.assertEqual(found.map_missing_row, {SOURCE: ["/gone.mesh"]})

    def test_dropping_rows_keeps_the_rest_of_the_meta(self) -> None:
        meta = parse_meta(make_meta_without_rows(SOURCE, META, ["/gone.mesh"]))
        self.assertIsNotNone(meta)
        self.assertEqual(meta[0], SOURCE_GUID)
        self.assertEqual(meta[2], (("scale", "2"),))
        self.assertEqual(meta[3], (("/rock.mesh", "11111111111111111111111111111111"),))


if __name__ == "__main__":
    unittest.main()
