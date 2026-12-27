"""
import-assets 회귀 검사. App 로그에서 덮게 될 파일을 읽고, 답할 사람이 없으면 다시 돌지도 지우지도 않고 실패하며, 허락받은 파일만 지운 뒤 한 번 더 도는지 본다.

실행: python -X utf8 Test/Scripts/assets/test_import_assets.py. App 을 띄우지 않는다(임포트는 가짜 함수다).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.run_process import ExitCode  # noqa: E402
from assets.import_assets import import_with_question, read_overwrite_targets  # noqa: E402

LOG = """[2026-12-11 17:41:21.700] [Editor] [Error] - [id:AssetImportEntry.ImportProblem] raw/game/x/models/rock.glb: 제 산출물이 아닌 파일 1 개를 덮게 되어 임포트하지 않았습니다
[2026-12-11 17:41:21.701] [Editor] [Warning] - [id:AssetImportEntry.OverwriteTarget] D:/p/Content/game/x/models/rock/hand.out
 -> D:/p/Source/Editor/Common/Asset/EditorHeadlessEntry.cpp:120
[2026-12-11 17:41:21.702] [Editor] [Warning] - [id:AssetImportEntry.OverwriteTarget] D:/p/Content/game/x/models/rock/hand two.out
[2026-12-11 17:41:21.703] [Editor] [Warning] - [id:AssetImportEntry.OverwriteTarget] D:/p/Content/game/x/models/rock/hand.out
[2026-12-11 17:41:21.767] [Editor] [Info] - [id:AssetImportEntry.SourcesImportedProblems] Model import: 2 sources, 0 imported, 1 problems.
"""


class ImportAssetsTest(unittest.TestCase):
    def test_reads_targets_once_in_order(self) -> None:
        self.assertEqual(read_overwrite_targets(LOG), ["D:/p/Content/game/x/models/rock/hand.out", "D:/p/Content/game/x/models/rock/hand two.out"])
        self.assertEqual(read_overwrite_targets(""), [])

    def test_without_a_terminal_it_fails_without_rerun_or_deletion(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "hand.out"
            target.write_text("hand", encoding="utf-8")
            list_call: list[int] = []

            def run_import() -> tuple[int, list[str]]:
                list_call.append(1)
                return ExitCode.FAILURE, [str(target)]

            def answer(_question: str) -> bool:
                raise AssertionError("터미널이 아니면 묻지 않는다")

            self.assertEqual(import_with_question(run_import, False, [Path(folder)], answer), ExitCode.FAILURE)
            self.assertEqual(len(list_call), 1)
            self.assertTrue(target.is_file())

    def test_yes_clears_only_the_listed_files_and_runs_again(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "hand.out"
            meta = Path(folder) / "hand.out.meta"
            other = Path(folder) / "other.out"
            for path in (target, meta, other):
                path.write_text("hand", encoding="utf-8")
            list_result = [(ExitCode.FAILURE, [str(target)]), (ExitCode.PASSED, [])]
            self.assertEqual(import_with_question(lambda: list_result.pop(0), True, [Path(folder)], lambda _question: True), ExitCode.PASSED)
            self.assertFalse(target.exists())
            self.assertFalse(meta.exists())
            self.assertTrue(other.is_file())
            self.assertEqual(list_result, [])

    def test_no_keeps_files_and_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "hand.out"
            target.write_text("hand", encoding="utf-8")
            self.assertEqual(import_with_question(lambda: (ExitCode.FAILURE, [str(target)]), True, [Path(folder)], lambda _question: False), ExitCode.FAILURE)
            self.assertTrue(target.is_file())

    def test_targets_outside_the_content_root_are_never_removed(self) -> None:
        """로그가 적은 대상이 콘텐츠 뿌리 밖(`..` 로 벗어난 경로 · 뿌리 자신 · 폴더)이면 묻지도 지우지도 않고 진다. 하나라도 밖이면 안쪽 대상도 지우지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / "Content"
            (root / "sub").mkdir(parents=True)
            inside = root / "hand.out"
            outside = Path(folder) / "outside.out"
            for path in (inside, outside):
                path.write_text("hand", encoding="utf-8")
            escaped = str(root / ".." / "outside.out")

            def answer(_question: str) -> bool:
                raise AssertionError("밖의 대상이 있으면 묻지 않는다")

            for list_target in ([str(inside), escaped], [str(outside)], [str(root)], [str(root / "sub")]):
                with self.subTest(list_target=list_target):
                    self.assertEqual(import_with_question(lambda: (ExitCode.FAILURE, list_target), True, [root], answer), ExitCode.FAILURE)
                    self.assertTrue(inside.is_file() and outside.is_file())


if __name__ == "__main__":
    unittest.main()
