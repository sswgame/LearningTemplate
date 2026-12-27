"""
에디터 이름 목록 생성기 검사 — 저장소의 아이콘 표 · 바탕 테마 벌에서 목록이 나오고, 이름이 비었거나 겹치거나 리터럴에 못 넣는 표와 바탕 벌이 하나가 아닌 테마 폴더는 오류이며,
생성 헤더가 이름마다 한 줄을 낸다.

실행: python -X utf8 Scripts/generators/tests/test_editor_checked_names_header.py. 잘못된 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.fixture_files import write_fixture_file, write_fixture_json  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.editor_checked_names_header import ICON_HEADER_NAME, THEME_HEADER_NAME, make_header_text, make_headers, read_icon_names, read_theme_keys  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402

DARK = {"_name": "dark", "_color": {"Base.Text": "#FFFFFF", "Base.Accent": "#4591FF"}, "_metric": {"Radius.Window": 4}}
LIGHT = {"_name": "light", "_base": "dark.tokens.json", "_color": {"Base.Text": "#000000"}}


class EditorCheckedNamesTest(unittest.TestCase):
    def _read_icons(self, rows: str) -> list[str]:
        with tempfile.TemporaryDirectory() as folder:
            return read_icon_names(write_fixture_file(Path(folder) / "icons.glyphs.xml", f"<EditorIconGlyphTable><_listIcon>{rows}</_listIcon></EditorIconGlyphTable>"))

    def _read_themes(self, map_theme: dict[str, object]) -> tuple[str, list[str], list[str]]:
        with tempfile.TemporaryDirectory() as folder:
            for name, theme in map_theme.items():
                write_fixture_json(Path(folder) / f"{name}.tokens.json", theme)
            path, list_color, list_metric = read_theme_keys(Path(folder))
            return path.name, list_color, list_metric

    def test_repository_data_loads(self) -> None:
        map_header = make_headers(get_project_root())
        self.assertEqual([ICON_HEADER_NAME, THEME_HEADER_NAME], list(map_header))
        for line in ("struct EditorIconNameList", '            "Missing",', "// SSOT: Content/editor/resource/fonts/sw_editor_icons.glyphs.xml"):
            self.assertIn(line, map_header[ICON_HEADER_NAME])
        for line in ("struct EditorThemeColorKeyList", "struct EditorThemeMetricKeyList", '            "Base.Accent",', '            "Typography.FontSize",'):
            self.assertIn(line, map_header[THEME_HEADER_NAME])

    def test_icon_names_come_in_row_order(self) -> None:
        self.assertEqual(["Save", "Missing"], self._read_icons('<EditorIconGlyph _name="Save" _codepoint="U+E003" /><EditorIconGlyph _name="Missing" _codepoint="U+E060" />'))

    def test_bad_icon_tables_are_errors(self) -> None:
        for rows in ("", '<EditorIconGlyph _codepoint="U+E003" />', '<EditorIconGlyph _name="Sa&quot;ve" />', '<EditorIconGlyph _name="Save" /><EditorIconGlyph _name="Save" />', "<EditorIconGlyph"):
            with self.subTest(rows), self.assertRaises(GeneratorError):
                self._read_icons(rows)

    def test_theme_keys_come_from_the_one_base_theme(self) -> None:
        self.assertEqual(("dark.tokens.json", ["Base.Text", "Base.Accent"], ["Radius.Window"]), self._read_themes({"dark": DARK, "light": LIGHT}))

    def test_bad_theme_folders_are_errors(self) -> None:
        for map_theme in ({}, {"light": LIGHT}, {"dark": DARK, "other": {**DARK, "_name": "other"}}, {"dark": {**DARK, "_color": {}}}, {"dark": {"_name": "dark", "_color": DARK["_color"]}}):
            with self.subTest(list(map_theme)), self.assertRaises((GeneratorError, ConfigError)):   # 칸이 빠진 벌은 설정 읽기가 멈춘다
                self._read_themes(map_theme)

    def test_header_has_one_row_per_name(self) -> None:
        text = make_header_text(Path("Content/a.xml"), {"FirstList": ["A", "B.C"], "SecondList": ["D"]})
        for line in ("namespace sw::editor", "    struct FirstList", '            "A",\n            "B.C",', "    struct SecondList", '            "D",', "// SSOT: Content/a.xml"):
            self.assertIn(line, text)


if __name__ == "__main__":
    unittest.main()
