"""
폴더 아래 파일 목록(`Scripts/common/project_paths.py`) 검사 — configure 생성기가 한 프로세스에서 나눠 쓰는 목록이다.

- 차례는 `sorted(root.rglob("*"))` 의 파일과 같다(이름이 다른 이름의 앞머리인 폴더 · 파일, 대소문자가 섞인 이름).
- `list_files_under` · `list_relative_files_under` 는 같은 파일 · 같은 차례를 `Path` 와 `/` 구분 글로 낸다.
- 이미 훑은 폴더의 하위 폴더는 다시 훑지 않고 잘라 낸다. 잘라 낸 것은 직접 훑은 것과 같다. 없는 폴더는 빈 목록이다.

실행: python -X utf8 Test/Scripts/common/test_project_paths.py (CTest `Scripts.ProjectPaths`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import project_paths  # noqa: E402
from common.project_paths import list_file_entries_under, list_files_under, list_relative_files_under, scan_file_entries_under  # noqa: E402

FILES = ("b.txt", "a/z.txt", "a/m/deep.txt", "a.txt", "a.b/x.txt", "a-b/x.txt", "ab", "A2/q.txt", "B/c.txt", "Zeta.txt", "c/Model/n.h", "c/model.h")


class FileListTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve() / "tree"
        for name in FILES:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_text("", encoding="utf-8")
        (self.root / "empty").mkdir()

    def test_order_is_the_sorted_path_order(self) -> None:
        expected = sorted(path for path in self.root.rglob("*") if path.is_file())
        self.assertEqual([Path(entry.path) for entry in scan_file_entries_under(self.root)], expected)
        self.assertEqual(list(list_files_under(self.root)), expected)
        self.assertEqual(list(list_relative_files_under(self.root)), [path.relative_to(self.root).as_posix() for path in expected])
        self.assertEqual(len(expected), len(FILES))

    def test_sub_folder_is_cut_from_the_scanned_parent(self) -> None:
        list_files_under(self.root)
        with mock.patch.object(project_paths, "scan_file_entries_under", side_effect=AssertionError("이미 훑은 폴더 아래를 다시 훑었다")):
            self.assertEqual(list(list_relative_files_under(self.root / "a")), ["m/deep.txt", "z.txt"])
            self.assertEqual([entry.name for entry in list_file_entries_under(self.root / "c" / "Model")], ["n.h"])
        # `a` 로 시작하는 다른 폴더(`a.b` · `a-b` · `ab`)의 파일은 `a` 아래가 아니다
        self.assertEqual(list(list_files_under(self.root / "a")), [Path(entry.path) for entry in scan_file_entries_under(self.root / "a")])

    def test_missing_and_empty_folders_have_no_files(self) -> None:
        self.assertEqual(list_files_under(self.root / "no_such_folder"), ())
        list_files_under(self.root)
        self.assertEqual(list_relative_files_under(self.root / "empty"), ())   # 잘라 낸 것이 비면 직접 훑는다 — 빈 폴더다


if __name__ == "__main__":
    unittest.main()
