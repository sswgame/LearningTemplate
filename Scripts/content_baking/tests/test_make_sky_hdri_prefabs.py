"""
make-sky-hdri-prefabs 회귀 검사. 다시 지은 프리팹이 커밋된 프리팹과 바이트까지 같다(에셋 칸은 `guid:` 참조, 머리 GUID · `_localID` 는 그대로).
처음 짓는 하늘은 .radiancemap 곁 .meta 를 새로 쓰고, 표에 줄이 없는 텍스처는 임포터가 줄 GUID 를 쓴다.

실행: python -X utf8 Scripts/content_baking/tests/test_make_sky_hdri_prefabs.py. numpy 와 .hdr 원본을 읽지 않는다(계수는 커밋된 프리팹에서 읽는다).
"""

from __future__ import annotations

import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from assets.asset_guid import FOUND, make_meta_text, make_output_guid, parse_meta, read_header, write_header  # noqa: E402
from content_baking import make_sky_hdri_prefabs as sky  # noqa: E402


class SkyPrefabTest(unittest.TestCase):
    def test_rebuilt_prefabs_match_the_committed_bytes(self) -> None:
        list_prefab = sorted(sky._OUTPUT.glob("*.prefab.xml"))
        self.assertTrue(list_prefab)
        for prefab in list_prefab:
            with self.subTest(prefab=prefab.name):
                name = prefab.name[:-len(".prefab.xml")]
                committed = prefab.read_bytes().decode("utf-8")
                state, guid = read_header(committed)
                self.assertEqual(state, FOUND)
                list_coefficient = [float(value) for value in re.findall(r"<item>([-0-9.]+)</item>", committed)]
                self.assertEqual(len(list_coefficient), 27)
                text = sky.make_prefab_text(name, list_coefficient, sky.read_texture_guid(sky._SOURCE / f"{name}.hdr.meta"),
                                            sky.ensure_radiance_map_guid(sky._OUTPUT / f"{name}.radiancemap"), sky.read_local_id(prefab))
                self.assertEqual(write_header(text, guid), committed)

    def test_first_build_writes_the_radiance_map_meta_and_derives_the_texture_guid(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source_guid = "0123456789abcdef0123456789abcdef"
            source_meta = root / "new.hdr.meta"
            source_meta.write_text(make_meta_text("new.hdr", source_guid), encoding="utf-8")
            self.assertEqual(sky.read_texture_guid(source_meta), make_output_guid(source_guid, ".dds"))
            radiance_map = root / "new.radiancemap"
            guid = sky.ensure_radiance_map_guid(radiance_map)
            meta = parse_meta((root / "new.radiancemap.meta").read_text(encoding="utf-8"))
            self.assertEqual((meta[0], meta[1]), (guid, "new.radiancemap"))
            self.assertEqual(sky.ensure_radiance_map_guid(radiance_map), guid, "있던 .meta 의 GUID 를 지킨다")
            self.assertIsNone(sky.read_local_id(root / "new.prefab.xml"))
            self.assertNotIn("_localID", sky.make_prefab_text("new", [0.0] * 27, "a" * 32, guid, None))
            with self.assertRaises(sky.CommandError):
                sky.read_texture_guid(root / "missing.hdr.meta")


if __name__ == "__main__":
    unittest.main()
