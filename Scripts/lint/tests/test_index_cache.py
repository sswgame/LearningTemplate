"""
사실 저장소(`index_cache.open_facts`) 회귀 검사 — 고치기 · 지우기 · 더하기 뒤, 다른 트리가 남긴 manifest 에서 열어도 요약이 처음부터 접은 것과 같고,
조각 · manifest 를 망가뜨리거나 조각을 지우면 다시 지어 같은 답을 낸다. 작업 트리 키는 블롭 id 다.

실행: python -X utf8 Scripts/lint/tests/test_index_cache.py (CTest `Scripts.IndexCache`). 임시 폴더에 짓는다.
"""

from __future__ import annotations

import collections
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.git import run_git  # noqa: E402
from lint.index_cache import CACHE_FOLDER, compute_blob_id, open_facts  # noqa: E402


class IndexCacheTest(unittest.TestCase):
    def test_incremental_equals_fresh(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def run(map_text: dict[str, str], want: list[str]) -> tuple[dict, collections.Counter[str]]:
                facts = open_facts(root, "probe", [], sorted(map_text), lambda _, text: text.split(), map_key={path: f"k{hash(text)}" for path, text in map_text.items()},
                                  read_texts=lambda list_path: {path: map_text.get(path) for path in list_path}, want=want, contribute=lambda _, list_word: list_word)
                return facts.map_fact, facts.summary

            def expect(map_text: dict[str, str], want: list[str], what: str) -> None:
                map_fact, summary = run(map_text, want)
                self.assertEqual(summary, collections.Counter(word for text in map_text.values() for word in text.split()), f"사실 저장소: {what} 뒤 요약이 처음부터 접은 것과 다르다")
                self.assertEqual(map_fact, {path: map_text[path].split() for path in sorted(want) if path in map_text}, f"사실 저장소: {what} 뒤 물은 사실이 다르다")

            run_git(["init", "-q"], cwd=root)   # 캐시 뿌리는 메인 작업 폴더(공통 .git 의 부모)다
            map_text = {f"d{index % 7}/f{index}.txt": f"a b w{index % 3}" for index in range(40)}
            expect(map_text, [], "처음 짓기")
            map_tree = dict(map_text)
            map_text["d1/f1.txt"] = "a c"
            del map_text["d2/f2.txt"]
            map_text["d9/new.txt"] = "z z"
            expect(map_text, ["d1/f1.txt", "d9/new.txt"], "고치기 · 지우기 · 더하기")
            expect(map_tree, sorted(map_tree), "다른 트리(워크트리)가 남긴 manifest 에서")
            expect(map_text, sorted(map_text), "다시 이 트리로")
            list_shard = sorted((root / CACHE_FOLDER / "probe").glob("*/shard-*.json"))
            list_shard[0].write_text("{}", encoding="utf-8")
            expect(map_text, sorted(map_text), "조각을 망가뜨린")
            for shard in (root / CACHE_FOLDER / "probe").glob("*/shard-*.json"):
                shard.unlink()   # 겹친 커밋 훅이 조각을 지웠다
            expect(map_text, sorted(map_text), "조각이 없어진")
            for manifest in (root / CACHE_FOLDER / "probe").glob("*/manifest.json"):
                manifest.write_text('{"shards": ', encoding="utf-8")   # 쓰다 멈춘 manifest
            expect(map_text, sorted(map_text), "manifest 를 망가뜨린")

    def test_working_tree_key_is_blob_id(self) -> None:
        """스테이지 전 파일의 키가 인덱스 블롭 id 와 같은 식이어야 커밋 훅과 손 린트가 서로의 조각을 낡았다고 보지 않는다."""
        self.assertEqual(compute_blob_id(b""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391")
        self.assertEqual(compute_blob_id(b"hello\n"), "ce013625030ba8dba906f756967f9e9ca394464a")


if __name__ == "__main__":
    unittest.main()
