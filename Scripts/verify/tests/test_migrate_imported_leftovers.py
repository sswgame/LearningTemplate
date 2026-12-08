"""
migrate-imported-leftovers 회귀 검사. 옛 자리 임포트 산출물 · 스탬프 꼴만 지울 것으로 보고, 사람이 적는 데이터 · 원본 · 손으로 쓰는 곁 파일은 남긴다.

실행: python -X utf8 Scripts/verify/tests/test_migrate_imported_leftovers.py. 파일을 만들지 않는다(경로 판정만 본다).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.migrate_imported_leftovers import is_old_output  # noqa: E402


class MigrateImportedLeftoversTest(unittest.TestCase):
    def test_old_outputs_and_digest_files_are_removed(self) -> None:
        for path in ("Content/game/playground/models/nilecity/house.mesh", "Content/common/textures/rock.dds", "Content/common/heightfields/valley.heightfield",
                     "Content/common/visemes/line.visemes.xml", "Content/common/voice/import.stamp", "Content_Raw/common/models/import.stamp",
                     "Content_Raw/common/textures/import.astc.stamp"):
            self.assertTrue(is_old_output(path), path)

    def test_authored_data_sources_and_side_files_are_kept(self) -> None:
        for path in ("Content/common/data/items.xml", "Content/common/voice/line.wav", "Content_Raw/common/models/house.glb",
                     "Content/game/playground/models/hero/hero.bonelod.xml", "Content/game/playground/models/hero/hero.mirrortable.xml", "Derived/Imported/common/rock.dds"):
            self.assertFalse(is_old_output(path), path)


if __name__ == "__main__":
    unittest.main()
