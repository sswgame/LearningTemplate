"""
rewrite-localization 회귀 검사. 해시가 C++ `SourceTextEntry::computeSourceHash` 와 같고, 커밋된 표를 그대로 다시 쓰며, 흐트러뜨린 표를 수집 꼴로 되돌린다.

실행: python -X utf8 Test/Scripts/assets/test_rewrite_localization.py. Content 는 읽기만 하고, 쓰는 것은 임시 폴더의 사본이다.
"""

from __future__ import annotations

import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.project_paths import get_project_root  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from assets.asset_guid import make_source_disk_path  # noqa: E402
from assets.rewrite_localization import compute_source_hash, find_changed_files, make_project_files, read_sources, read_translations  # noqa: E402

CONTENT = get_project_root() / "Content"
HUB = get_project_root() / make_source_disk_path("game/localization/hub")
HUB_FILES = ("hub.locproject.xml", "hub.strings.xml", "ko.translation.xml", "tm/ko.tm.xml", "po/ko.po")


class RewriteLocalizationTest(unittest.TestCase):
    def test_hash_matches_committed_rows(self) -> None:
        """커밋된 번역 줄의 sourceHash 는 C++ 수집이 썼다. 모든 줄이 파이썬 해시와 같아야 한다."""
        self.assertEqual(compute_source_hash("Ability Catalog"), 0xC1624BAE5AA53BAE)
        compared = 0
        for table_path in CONTENT.rglob("*.translation.xml"):
            map_source = {key: row for strings_path in table_path.parent.glob("*.strings.xml") for key, row in read_sources(strings_path)[1].items()}
            for key, row in read_translations(table_path)[1].items():
                if key in map_source and row.source_hash:
                    self.assertEqual(row.source_hash, compute_source_hash(map_source[key].source), f"{table_path}: {key}")
                    compared += 1
        self.assertGreater(compared, 1000)

    def test_committed_tables_are_unchanged(self) -> None:
        """
        커밋된 XML 표는 이미 수집 꼴이다. 다시 쓴 글이 바이트까지 같아야 한다(어긋나면 C++ 직렬화기와 이 명령이 갈라졌거나 표를 손으로 고쳤다).
        PO 는 뺀다. `--gather-text` 는 PO 를 쓰지 않아(`--export-po` 만 쓴다) 수집 뒤 출처가 바뀌면 PO 만 뒤처지는 것이 정상 흐름이다.
        """
        changed = find_changed_files(sorted(CONTENT.rglob("*.locproject.xml")))
        self.assertEqual(sorted(path.relative_to(CONTENT).as_posix() for path in changed if path.suffix != ".po"), [])

    def test_lone_quote_before_argument_is_rejected(self) -> None:
        """`'{path}'` 는 인자 대신 글자 "{path}" 를 보인다. 원문 · 번역 표 모두 읽을 때 멈추고, 겹따옴표 `''{path}''` 는 받는다."""
        with tempfile.TemporaryDirectory() as folder_text:
            strings_path, translation_path = Path(folder_text) / "a.strings.xml", Path(folder_text) / "ko.translation.xml"
            strings_path.write_text("<SourceStringTable culture=\"en\"><entries><entry key=\"A.B\" source=\"Open ''{path}''\" /></entries></SourceStringTable>",
                                    encoding="utf-8", newline="")
            self.assertEqual(read_sources(strings_path)[1]["A.B"].source, "Open ''{path}''")
            strings_path.write_text("<SourceStringTable culture=\"en\"><entries><entry key=\"A.B\" source=\"Open '{path}'\" /></entries></SourceStringTable>",
                                    encoding="utf-8", newline="")
            translation_path.write_text("<TranslationTable culture=\"ko\"><entries><entry key=\"A.B\" text=\"'{path}' 열기\" /></entries></TranslationTable>",
                                        encoding="utf-8", newline="")
            with self.assertRaises(CommandError):
                read_sources(strings_path)
            with self.assertRaises(CommandError):
                read_translations(translation_path)

    def test_edited_copy_returns_to_committed_bytes(self) -> None:
        """키 순서를 뒤집고, sourceHash 하나와 그 메모리 줄을 지우고, 원문 없는 번역을 더한 사본이 손대지 않은 원본을 다시 쓴 네 파일과 같아진다."""
        map_expected = {path.relative_to(HUB): text for path, text in make_project_files(HUB / "hub.locproject.xml").items()}
        with tempfile.TemporaryDirectory() as folder_text:
            folder = Path(folder_text)
            for name in HUB_FILES:
                (folder / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(HUB / name, folder / name)
            strings_path, translation_path, memory_path = folder / "hub.strings.xml", folder / "ko.translation.xml", folder / "tm/ko.tm.xml"

            strings = strings_path.read_text(encoding="utf-8")
            list_entry = re.findall(r"\t\t<entry .*?(?:/>|</entry>)\n", strings, re.S)
            self.assertGreater(len(list_entry), 2)
            strings_path.write_text(strings.replace("".join(list_entry), "".join(reversed(list_entry))), encoding="utf-8", newline="")

            translation = translation_path.read_text(encoding="utf-8")
            match = re.search(r'<entry key="([^"]+)" text="([^"]+)" sourceHash="[0-9a-f]{16}" />', translation)
            self.assertIsNotNone(match)
            source = read_sources(strings_path)[1][match.group(1)].source
            unhashed = translation.replace(match.group(0), f'<entry key="{match.group(1)}" text="{match.group(2)}" />')
            orphan = unhashed.replace("\t<entries>\n", '\t<entries>\n\t\t<entry key="Gone.Key" text="사라진 키" />\n', 1)
            translation_path.write_text(orphan, encoding="utf-8", newline="")

            memory = memory_path.read_text(encoding="utf-8")
            memory_line = re.search(rf'\t\t<entry source="{re.escape(source)}"[^>]*/>\n', memory, re.S)
            self.assertIsNotNone(memory_line)
            memory_path.write_text(memory.replace(memory_line.group(0), ""), encoding="utf-8", newline="")

            map_actual = {path.relative_to(folder): text for path, text in make_project_files(folder / "hub.locproject.xml").items()}
            self.assertEqual(sorted(map_actual), sorted(map_expected))
            for path, text in map_actual.items():
                self.assertEqual(text, map_expected[path], path.name)


if __name__ == "__main__":
    unittest.main()
