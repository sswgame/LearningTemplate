"""
콘텐츠 뿌리 표 생성 검사 — 저장소 표가 종류 순서로 읽히고, 종류가 빠지거나 겹친 표 · authored 에 도메인이 있거나 다른 뿌리에 없는 표는 오류이며, 생성 글이 줄마다 X( 종류, 폴더, 도메인 ) 을 낸다. 도메인 역할 표는 역할 순서로 읽히고 _parent 를 따라 이름을 잇는다. 역할이 빠지거나 겹치거나 이름 모양이 틀리거나 이름이 겹치면 오류다.

실행: python -X utf8 Scripts/generators/tests/test_content_roots.py. 잘못된 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.content_roots import KINDS, ROLES, ContentRoot, load_content_roots, load_domain_roles  # noqa: E402
from common.fixture_files import write_fixture_json  # noqa: E402
from common.project_constants import CONTENT_FOLDERS_FILE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.content_roots import make_header_text  # noqa: E402

GOOD = [{"_folder": "Content_Raw", "_kind": "source", "_domain": "raw"}, {"_folder": "Content", "_kind": "authored", "_domain": ""},
        {"_folder": "Content_Dev", "_kind": "development", "_domain": "dev"}]
GOOD_ROLES = [{"_role": "Scratch", "_domain": "work"}, {"_role": "ImportScratch", "_parent": "Scratch", "_domain": "import"},
              {"_role": "Automation", "_domain": "kept"}, {"_role": "Autosave", "_domain": "recover"}, {"_role": "ScenarioFixture", "_domain": "testdata"}]


class ContentRootsTest(unittest.TestCase):
    def _write(self, folder: str, rows: object, role_rows: object) -> Path:
        write_fixture_json(Path(folder) / CONTENT_FOLDERS_FILE, {"_comment": "테스트 표", "_roots": rows, "_domainRoles": role_rows})
        return Path(folder)

    def _load(self, rows: object) -> tuple[ContentRoot, ...]:
        with tempfile.TemporaryDirectory() as folder:
            return load_content_roots(self._write(folder, rows, GOOD_ROLES))

    def _load_roles(self, role_rows: object) -> dict[str, str]:
        with tempfile.TemporaryDirectory() as folder:
            return load_domain_roles(self._write(folder, GOOD, role_rows))

    def test_repository_table_loads(self) -> None:
        roots = load_content_roots(get_project_root())
        self.assertEqual(list(KINDS), [content_root.kind for content_root in roots])
        self.assertEqual("", roots[0].domain)
        self.assertEqual(list(ROLES), list(load_domain_roles(get_project_root())))

    def test_rows_come_in_kind_order(self) -> None:
        roots = self._load(GOOD)
        self.assertEqual(["Content", "Content_Raw", "Content_Dev"], [content_root.folder for content_root in roots])
        text = make_header_text(roots, self._load_roles(GOOD_ROLES))
        self.assertIn('    X( Source, "Content_Raw", "raw" )', text)
        self.assertIn('    X( ImportScratch, "work/import" )', text)

    def test_roles_come_in_role_order_and_follow_parent(self) -> None:
        names = self._load_roles(list(reversed(GOOD_ROLES)))
        self.assertEqual(list(ROLES), list(names))
        self.assertEqual({"Scratch": "work", "ImportSource": "raw", "ImportScratch": "work/import", "Automation": "kept", "Autosave": "recover",
                          "ScenarioFixture": "testdata"}, names)

    def test_bad_role_rows_are_errors(self) -> None:
        for role_rows in (GOOD_ROLES[1:], GOOD_ROLES + [GOOD_ROLES[0]], GOOD_ROLES + [{"_role": "ImportSource", "_domain": "src"}],
                          [{**GOOD_ROLES[0], "_domain": "Work"}, *GOOD_ROLES[1:]], [{**GOOD_ROLES[0], "_domain": "a/b"}, *GOOD_ROLES[1:]],
                          [GOOD_ROLES[0], {**GOOD_ROLES[1], "_parent": "Nothing"}, *GOOD_ROLES[2:]], [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "kept"}, *GOOD_ROLES[4:]],
                          [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "raw"}, *GOOD_ROLES[4:]], [{**GOOD_ROLES[0], "_extra": "x"}, *GOOD_ROLES[1:]], {"Scratch": "work"}):
            with self.assertRaises(ConfigError, msg=str(role_rows)):
                self._load_roles(role_rows)

    def test_bad_rows_are_errors(self) -> None:
        for rows in (GOOD[:2], GOOD + [GOOD[0]], [GOOD[0], {**GOOD[1], "_domain": "content"}, GOOD[2]], [{**GOOD[0], "_domain": ""}, *GOOD[1:]],
                     [{**GOOD[0], "_folder": "Content/Raw"}, *GOOD[1:]], [{**GOOD[0], "_domain": "Raw"}, *GOOD[1:]], [*GOOD[:2], {**GOOD[2], "_domain": "raw"}],
                     GOOD + [{"_folder": "Derived", "_kind": "derived", "_domain": "imported"}], {"Content": ""}):
            with self.assertRaises(ConfigError, msg=str(rows)):
                self._load(rows)


if __name__ == "__main__":
    unittest.main()
