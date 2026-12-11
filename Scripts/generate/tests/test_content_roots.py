"""
콘텐츠 뿌리 표 생성 검사 — 저장소 표가 종류 순서로 읽히고, 종류가 빠지거나 겹친 표 · authored 에 도메인이 있거나 다른 뿌리에 없는 표는 오류이며, 생성 글이 줄마다 X( 종류, 폴더, 도메인 ) 을 낸다.

실행: python -X utf8 Scripts/generate/tests/test_content_roots.py. 잘못된 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.content_roots import CONFIG_RELATIVE, KINDS, ContentRoot, load_content_roots  # noqa: E402
from common.paths import get_project_root  # noqa: E402
from generate.content_roots import make_header_text  # noqa: E402

GOOD = [{"_folder": "Content_Raw", "_kind": "source", "_domain": "raw"}, {"_folder": "Content", "_kind": "authored", "_domain": ""},
        {"_folder": "Derived/Imported", "_kind": "derived", "_domain": "imported"}]


class ContentRootsTest(unittest.TestCase):
    def _load(self, rows: object) -> tuple[ContentRoot, ...]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / CONFIG_RELATIVE
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps({"_comment": "테스트 표", "_roots": rows}), encoding="utf-8")
            return load_content_roots(Path(folder))

    def test_repository_table_loads(self) -> None:
        roots = load_content_roots(get_project_root())
        self.assertEqual(list(KINDS), [content_root.kind for content_root in roots])
        self.assertEqual("", roots[0].domain)

    def test_rows_come_in_kind_order(self) -> None:
        roots = self._load(GOOD)
        self.assertEqual(["Content", "Content_Raw", "Derived/Imported"], [content_root.folder for content_root in roots])
        self.assertIn('    X( Derived, "Derived/Imported", "imported" )', make_header_text(roots))

    def test_bad_rows_are_errors(self) -> None:
        for rows in (GOOD[:2], GOOD + [GOOD[0]], [{**GOOD[1], "_domain": "content"}, GOOD[0], GOOD[2]], [GOOD[0], GOOD[1], {**GOOD[2], "_domain": ""}],
                     [GOOD[0], GOOD[1], {**GOOD[2], "_folder": "Derived\\Imported"}], [GOOD[0], GOOD[1], {**GOOD[2], "_domain": "Imported"}], {"Content": ""}):
            with self.assertRaises(ConfigError, msg=str(rows)):
                self._load(rows)


if __name__ == "__main__":
    unittest.main()
