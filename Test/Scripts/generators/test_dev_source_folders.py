"""
개발 전용 소스 자리 표 생성 검사 — 저장소 표가 읽히고, `Source/` 밖 · `/` 로 끝나지 않는 · 없는 폴더 · 빈 표는 오류이며, 생성 글이 표의 접두어를 `Source/` 를 떼고 낸다.

실행: python -X utf8 Test/Scripts/generators/test_dev_source_folders.py. 잘못된 표는 임시 폴더에 만든다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.project_paths import get_project_root  # noqa: E402
from common.project_constants import DEV_FOLDERS_FILE  # noqa: E402
from generators.dev_source_folders import load_tables, make_header_text  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402

GOOD = {"_comment": "테스트 표", "_devFolderAllowed": {"Source/Game/Samples/": "x"}, "_devModuleRoots": {"Source/Dev/Tools/": "x"}, "_editorFolderAllowed": {"Source/Game/Samples/": "x"}}


class DevSourceFoldersTest(unittest.TestCase):
    def _load(self, data: dict[str, object]) -> dict[str, list[str]]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Source/Game/Samples").mkdir(parents=True)
            (root / "Source/Dev/Tools").mkdir(parents=True)
            path = root / DEV_FOLDERS_FILE
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps(data), encoding="utf-8")
            return load_tables(root)

    def test_repository_table_loads(self) -> None:
        tables = load_tables(get_project_root())
        self.assertIn("Dev/Tools/", tables["_devModuleRoots"])
        self.assertIn("Game/Samples/", tables["_devFolderAllowed"])
        self.assertNotIn("Game/Framework/Kits/", tables["_devFolderAllowed"])  # 키트의 개발 몫은 Source/Dev/Features 의 개발 기능 DLL 이다

    def test_prefixes_lose_the_source_folder(self) -> None:
        tables = self._load(GOOD)
        self.assertEqual(["Game/Samples/"], tables["_devFolderAllowed"])
        self.assertIn('inline constexpr const char* kArrDevModuleRoot[] = { "Dev/Tools/" };', make_header_text(tables))

    def test_bad_rows_are_errors(self) -> None:
        for section, prefix in (("_devModuleRoots", "Source/Missing/"), ("_devModuleRoots", "Engine/"), ("_devFolderAllowed", "Source/Game/Samples"), ("_editorFolderAllowed", "Source\\Games/")):
            data = json.loads(json.dumps(GOOD))
            data[section] = {prefix: "x"}
            with self.assertRaises(GeneratorError, msg=f"{section} {prefix}"):
                self._load(data)
        with self.assertRaises(GeneratorError):
            self._load({**GOOD, "_devModuleRoots": {}})


if __name__ == "__main__":
    unittest.main()
