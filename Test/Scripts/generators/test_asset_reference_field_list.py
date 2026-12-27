"""
AssetReferenceFieldList 회귀 검사 — 여러 빌드 폴더가 같은 표를 동시에 갱신해도 서로 다른 주인의 줄을 잃지 않는다(잠금 + 원자 교체).

실행: python -X utf8 Test/Scripts/generators/test_asset_reference_field_list.py (CTest `Scripts.AssetReferenceFieldList`). 표는 임시 폴더의 사본이다.
"""

from __future__ import annotations

import concurrent.futures
import json
import multiprocessing
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.key_tables import GeneratedFileKey  # noqa: E402
from generators.asset_reference_field_list import GENERATOR_PATH, drop_removed_games, merge_owners, read_built_owners, update_table  # noqa: E402

OWNER_COUNT = 12


def _update_one_owner(arguments: tuple[str, int]) -> bool:
    """자식 프로세스 하나 — 주인 하나의 줄을 갈아 끼운다(빌드 폴더 하나의 생성 단계)."""
    table_path, owner_index = arguments
    return update_table(Path(table_path), {f"game:owner{owner_index}": ({f"Type{owner_index}._field"}, set())}, {f"owner{index}" for index in range(OWNER_COUNT)})


class AssetReferenceFieldListTest(unittest.TestCase):
    def test_parallel_updates_keep_every_owner(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "AssetReferenceFields.generated.json"
            table_path.write_text(json.dumps({"listOwner": [{"owner": "", "listField": ["Engine._path"]}]}) + "\n", encoding="utf-8")
            context = multiprocessing.get_context("spawn")
            with concurrent.futures.ProcessPoolExecutor(max_workers=OWNER_COUNT, mp_context=context) as pool:
                list(pool.map(_update_one_owner, [(str(table_path), index) for index in range(OWNER_COUNT)]))
            list_owner = json.loads(table_path.read_text(encoding="utf-8"))["listOwner"]
            set_owner = {entry["owner"] for entry in list_owner}
            self.assertEqual(set_owner, {""} | {f"game:owner{index}" for index in range(OWNER_COUNT)})
            self.assertEqual([path.name for path in Path(folder).iterdir()], [table_path.name])  # 임시 파일이 남지 않는다

    def test_unchanged_table_is_not_rewritten(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "AssetReferenceFields.generated.json"
            table_path.write_text(json.dumps({"listOwner": []}) + "\n", encoding="utf-8")
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))
            self.assertFalse(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))

    def test_first_write_and_add_only(self) -> None:
        """빌드 폴더의 표는 첫 빌드에 없다. 서버 구성(add_only)은 클라이언트가 쓴 칸을 지우지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "build" / "table.json"
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x", "A._render"}, {"A._render"})}, {"a"}))
            self.assertFalse(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}, add_only=True))
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))
            self.assertEqual(json.loads(table_path.read_text(encoding="utf-8"))["listOwner"], [{"owner": "game:a", "listField": ["A._x"]}])

    def test_table_carries_the_generated_marker(self) -> None:
        """표는 머리 칸 `_generated` 로 생성물임을 적는다 — 편집기 · 훅이 파일 이름 대신 이 칸을 본다."""
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "table.json"
            table_path.write_text(json.dumps({"listOwner": []}) + "\n", encoding="utf-8")
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))
            self.assertEqual(json.loads(table_path.read_text(encoding="utf-8"))[GeneratedFileKey._generated], GENERATOR_PATH)

    def test_rows_of_removed_games_are_dropped(self) -> None:
        list_owner = [{"owner": ""}, {"owner": "Game_Kit"}, {"owner": "game:Kept"}, {"owner": "game:Removed"}]
        self.assertEqual([entry["owner"] for entry in drop_removed_games(list_owner, {"Kept"})], ["", "Game_Kit", "game:Kept"])

    def test_field_names_are_sorted_and_old_columns_go(self) -> None:
        """경로 칸 이름을 주인마다 한 목록으로 적고, 이 구성이 짓지 않은 주인의 옛 꼴별 칸도 떨군다."""
        with tempfile.TemporaryDirectory() as folder:
            list_path = Path(folder) / "AssetReferenceFields.list"
            list_path.write_text("_mesh\tMesh\tread\n_base\t-\tread\n_mesh\tMesh\tread\n", encoding="utf-8")
            inputs_path = Path(folder) / "inputs.txt"
            inputs_path.write_text(f"game:a\t{list_path}\n", encoding="utf-8")
            list_owner = merge_owners([{"owner": "game:b", "listField": ["_x"], "listTextField": ["_y"]}, {"owner": "game:c", "listField": []}], read_built_owners(inputs_path))
            self.assertEqual(list_owner, [{"owner": "game:a", "listField": ["_base", "_mesh"]}, {"owner": "game:b", "listField": ["_x"]}])

    def test_write_targets_come_from_the_use_column(self) -> None:
        """쓰는 자리(`write`)는 경로 칸 목록에도 남고 따로 한 목록이 된다. 이 구성이 짓지 않은 주인의 쓰는 자리 목록은 그대로다."""
        with tempfile.TemporaryDirectory() as folder:
            list_path = Path(folder) / "AssetReferenceFields.list"
            list_path.write_text("_outputFolder\t-\twrite\noutputFolder\t-\twrite\n_mesh\tMesh\tread\n", encoding="utf-8")
            inputs_path = Path(folder) / "inputs.txt"
            inputs_path.write_text(f"game:a\t{list_path}\n", encoding="utf-8")
            list_owner = merge_owners([{"owner": "game:b", "listField": ["_x", "_y"], "listWriteTargetField": ["_y"]}], read_built_owners(inputs_path))
            self.assertEqual(list_owner, [
                {"owner": "game:a", "listField": ["_mesh", "_outputFolder", "outputFolder"], "listWriteTargetField": ["_outputFolder", "outputFolder"]},
                {"owner": "game:b", "listField": ["_x", "_y"], "listWriteTargetField": ["_y"]},
            ])

    def test_lines_of_other_parser_versions_are_refused(self) -> None:
        """두 열 줄(옛 파서)과 모르는 쓰임은 짐작해 읽지 않는다."""
        for text in ("_mesh\tMesh\n", "_mesh\tMesh\tref\n", "_mesh\tMesh\tread\textra\n"):
            with self.subTest(text=text), tempfile.TemporaryDirectory() as folder:
                list_path = Path(folder) / "AssetReferenceFields.list"
                list_path.write_text(text, encoding="utf-8")
                inputs_path = Path(folder) / "inputs.txt"
                inputs_path.write_text(f"game:a\t{list_path}\n", encoding="utf-8")
                with self.assertRaises(ValueError):
                    read_built_owners(inputs_path)


if __name__ == "__main__":
    unittest.main()
