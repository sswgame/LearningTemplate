"""
result_cache 의 회귀 검사 — 의존 목록 항목의 적중 · 무효화와 트리 사이 경로 자리표시자.

실행: python -X utf8 Scripts/common/tests/test_result_cache.py. 임시 폴더만 쓴다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.result_cache import MANIFEST_ENTRY_LIMIT, ResultCache  # noqa: E402


def write(path: Path, text: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class DependencyEntryTest(unittest.TestCase):
    def test_hit_needs_every_read_file_unchanged_and_the_same_key(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            source, header = write(root / "Source/A.cpp", "a"), write(root / "Source/A.h", "h")

            def make_cache() -> ResultCache:
                return ResultCache(root / "cache", root, root)   # 실행마다 새 객체 — 해시를 다시 잰다

            key = make_cache().make_key("tool", "cl /c", str(source))
            self.assertFalse(make_cache().is_passed(key))
            make_cache().record_passed(key, [str(source), str(header)])
            self.assertTrue(make_cache().is_passed(key))
            self.assertFalse(make_cache().is_passed(make_cache().make_key("tool", "cl /c /DX", str(source))))   # 명령이 다르다
            write(header, "changed")
            self.assertFalse(make_cache().is_passed(key))
            make_cache().record_passed(key, [str(source), str(header)])
            write(header, "h")
            self.assertTrue(make_cache().is_passed(key))   # 옛 내용의 목록도 남아 있다(트리 몇 개가 번갈아 온다)
            for index in range(MANIFEST_ENTRY_LIMIT):
                write(header, f"v{index}")
                make_cache().record_passed(key, [str(source), str(header)])
            write(header, "h")
            self.assertFalse(make_cache().is_passed(key))   # 목록은 `MANIFEST_ENTRY_LIMIT` 개까지
            header.unlink()
            make_cache().record_passed(key, [str(source), str(header)])   # 사라진 파일이 든 목록은 적지 않는다
            self.assertFalse(make_cache().is_passed(key))

    def test_shared_files_live_in_one_set_and_still_invalidate(self) -> None:
        """PCH 헤더처럼 여러 항목이 같이 읽는 파일은 묶음 파일 하나에 두지만, 그 파일이 바뀌면 묶음을 가리키는 모든 항목이 빗나간다."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            first, second, shared = write(root / "Source/A.cpp", "a"), write(root / "Source/B.cpp", "b"), write(root / "Source/pch.h", "p")
            cache = ResultCache(root / "cache", root, root)
            for source in (first, second):
                cache.record_passed(cache.make_key("tool", str(source)), [str(source)], [str(shared)])
            self.assertEqual(len(list((root / "cache").rglob("*.set.json"))), 1)
            self.assertTrue(all(ResultCache(root / "cache", root, root).is_passed(cache.make_key("tool", str(source))) for source in (first, second)))
            write(shared, "changed")
            fresh = ResultCache(root / "cache", root, root)
            self.assertFalse(any(fresh.is_passed(cache.make_key("tool", str(source))) for source in (first, second)))
            for path in (root / "cache").rglob("*.set.json"):
                path.unlink()
            write(shared, "p")
            self.assertFalse(ResultCache(root / "cache", root, root).is_passed(cache.make_key("tool", str(first))))   # 묶음이 정리로 지워지면 빗나간다

    def test_worktree_with_same_content_hits_the_main_tree_entry(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            main_root, tree_root = Path(temporary).resolve() / "Main", Path(temporary).resolve() / "Main-wt"
            tool = write(main_root / "Tools/cl.exe", "tool")
            for root in (main_root, tree_root):
                write(root / "Source/A.cpp", '#include "A.h"')
                write(root / "Source/A.h", "h")
            main, tree = ResultCache(main_root / "cache", main_root, main_root), ResultCache(main_root / "cache", tree_root, main_root)

            def key(cache: ResultCache, root: Path) -> str:
                return cache.make_key(str(tool), f"cl -I{root / 'Source'}", str(root / "Source/A.cpp"))

            self.assertEqual(key(main, main_root), key(tree, tree_root))
            main.record_passed(key(main, main_root), [str(main_root / "Source/A.cpp"), str(main_root / "Source/A.h"), str(tool)])
            self.assertTrue(tree.is_passed(key(tree, tree_root)))
            write(tree_root / "Source/A.h", "worktree change")
            self.assertFalse(ResultCache(main_root / "cache", tree_root, main_root).is_passed(key(tree, tree_root)))

    def test_run_specific_folder_is_written_as_its_placeholder(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            keys = []
            for name in ("sw-temporary-1", "sw-temporary-2"):
                cache = ResultCache(root / "cache", root / "tree", root / "tree")
                cache.set_root("<SW_TEMPORARY>", root / name)
                keys.append(cache.make_key("cl", f"-I{root / name / 'gen'}"))
            self.assertEqual(keys[0], keys[1])


if __name__ == "__main__":
    unittest.main()
