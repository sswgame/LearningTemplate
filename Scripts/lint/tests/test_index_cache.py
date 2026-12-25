"""
사실 저장소(`index_cache.open_facts`) 회귀 검사 — 고치기 · 지우기 · 더하기 뒤, 다른 트리가 남긴 manifest 에서 열어도 요약과 그 지문이 처음부터 접은 것과 같고,
조각 · manifest 를 망가뜨리거나 조각을 지우면 다시 지어 같은 답을 낸다. 작업 트리 키는 블롭 id 다. 판정 기억(`remember_result`)은 입력이 같을 때만 지난 답을 준다.

실행: python -X utf8 Scripts/lint/tests/test_index_cache.py (CTest `Scripts.IndexCache`). 임시 폴더에 짓는다.
"""

from __future__ import annotations

import collections
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.fixture_files import run_fixture_git  # noqa: E402
from common.git import run_git  # noqa: E402
from lint.index_cache import CACHE_FOLDER, REMEMBERED_FOLDER, compute_blob_id, fold_facts, open_facts, remember_result, expand_facts  # noqa: E402


class IndexCacheTest(unittest.TestCase):
    def test_incremental_equals_fresh(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            list_fresh: list[str] = []

            def run(map_text: dict[str, str], want: list[str], name: str = "probe") -> tuple[dict, collections.Counter[str], int]:
                facts = open_facts(root, name, [], sorted(map_text), lambda _, text: text.split(), map_key={path: f"k{hash(text)}" for path, text in map_text.items()},
                                  read_texts=lambda list_path: {path: map_text.get(path) for path in list_path}, want=want, contribute=lambda _, list_word: list_word)
                return facts.map_fact, facts.summary, facts.digest

            def expect(map_text: dict[str, str], want: list[str], what: str) -> None:
                map_fact, summary, digest = run(map_text, want)
                self.assertEqual(summary, collections.Counter(word for text in map_text.values() for word in text.split()), f"사실 저장소: {what} 뒤 요약이 처음부터 접은 것과 다르다")
                self.assertEqual(map_fact, {path: map_text[path].split() for path in sorted(want) if path in map_text}, f"사실 저장소: {what} 뒤 물은 사실이 다르다")
                list_fresh.append(f"fresh{len(list_fresh)}")   # 이름마다 처음 짓는 색인
                self.assertEqual(digest, run(map_text, [], list_fresh[-1])[2], f"사실 저장소: {what} 뒤 요약 지문이 처음부터 접은 것과 다르다")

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
            for manifest in (root / CACHE_FOLDER / "probe").glob("*/manifest*.marshal"):
                manifest.write_bytes(manifest.read_bytes()[:20])   # 쓰다 멈춘 manifest
            expect(map_text, sorted(map_text), "manifest 를 망가뜨린")

    def test_other_worktree_does_not_overwrite_manifest(self) -> None:
        """다른 워크트리가 제 트리로 커밋 훅을 돌려도 데운 이 트리는 다시 뽑지 않는다(공용 manifest 하나면 모두 다시 뽑아 `lint-shape` 가 졌다)."""
        with tempfile.TemporaryDirectory() as folder:
            main = Path(folder) / "main"
            main.mkdir()
            run_git(["init", "-q"], cwd=main)
            run_fixture_git(main, "commit", "-q", "--allow-empty", "-m", "t")
            worktree = Path(folder) / "wt"
            run_git(["worktree", "add", "-q", str(worktree)], cwd=main)
            tree_main = {f"d{index % 5}/f{index}.txt": f"a w{index}" for index in range(60)}
            tree_other = dict(tree_main, **{"d0/f0.txt": "b", "d1/f1.txt": "c"})

            def count_extracted(root: Path, map_text: dict[str, str]) -> int:
                list_read: list[str] = []

                def read_texts(list_path: list[str]) -> dict[str, str | None]:
                    list_read.extend(list_path)
                    return {path: map_text.get(path) for path in list_path}

                facts = open_facts(root, "probe", [], sorted(map_text), lambda _, text: text.split(), map_key={path: f"k{text}" for path, text in map_text.items()},
                                   read_texts=read_texts, contribute=lambda _, list_word: list_word)
                self.assertEqual(facts.summary, collections.Counter(word for text in map_text.values() for word in text.split()))
                return len(list_read)

            self.assertEqual(count_extracted(main, tree_main), len(tree_main), "처음 짓기")
            self.assertEqual(count_extracted(worktree, tree_other), 2, "새 워크트리는 다른 manifest 에서 시작해 다른 파일만 뽑는다")
            self.assertEqual(count_extracted(main, tree_main), 0, "다른 워크트리가 쓴 뒤에도 데운 트리는 다시 뽑지 않는다")
            self.assertEqual(count_extracted(worktree, tree_other), 0, "제 manifest 로 다시 연다")

    def test_whole_facts_fold_into_one_token_each(self) -> None:
        list_token = [*fold_facts("b.h", ["x"]), *fold_facts("a.h", {"k": "한글"}), *fold_facts("c.h", None)]
        self.assertEqual(list(expand_facts(reversed(list_token)).items()), [("a.h", {"k": "한글"}), ("b.h", ["x"])], "경로 순으로 펴고 사실 없는 파일은 뺀다")

    def test_result_is_remembered_only_for_the_same_input(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            list_call: list[int] = []

            def find_problems() -> list[str]:
                list_call.append(len(list_call))
                return [f"문제 {len(list_call)}"]

            self.assertEqual(remember_result(root, "probe", ("v1", 7), find_problems), ["문제 1"])
            self.assertEqual(remember_result(root, "probe", ("v1", 7), find_problems), ["문제 1"], "같은 입력은 다시 판정하지 않는다")
            self.assertEqual(remember_result(root, "probe", ("v1", 8), find_problems), ["문제 2"], "입력이 바뀌면 다시 판정한다")
            self.assertEqual(remember_result(root, "probe", ("v1", 7), find_problems), ["문제 3"], "지난번 것 하나만 기억한다")
            self.assertEqual(remember_result(root, "other", ("v1", 7), find_problems), ["문제 4"], "이름마다 따로 기억한다")
            old_path, new_path = sorted((root / CACHE_FOLDER / REMEMBERED_FOLDER).iterdir())   # other · probe
            os.utime(old_path, (0, 0))   # 지운 워크트리가 남긴 기억
            remember_result(root, "probe", ("v1", 9), find_problems)
            self.assertEqual(list(new_path.parent.iterdir()), [new_path], "오래 쓰지 않은 기억은 다른 기억을 쓸 때 지운다")

    def test_working_tree_key_is_blob_id(self) -> None:
        """스테이지 전 파일의 키가 인덱스 블롭 id 와 같은 식이어야 커밋 훅과 손 린트가 서로의 조각을 낡았다고 보지 않는다."""
        self.assertEqual(compute_blob_id(b""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391")
        self.assertEqual(compute_blob_id(b"hello\n"), "ce013625030ba8dba906f756967f9e9ca394464a")


if __name__ == "__main__":
    unittest.main()
