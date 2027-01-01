"""
저장소 파일 훑기(`common/repo_index.py`)의 회귀 검사.

실행: python -X utf8 Scripts/Test/common/test_repo_index.py (CTest `Scripts.RepoIndex`). 임시 저장소에서 git 을 띄운다.
"""

from __future__ import annotations

import collections
import concurrent.futures
import contextlib
import hashlib
import io
import json
import marshal
import os
import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import HOOK_GIT_ENVIRONMENT, git, repo_index  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import run_git  # noqa: E402
from common.repo_index import (CACHE_FOLDER, FACTS_FILE, REMEMBERED_FOLDER, SCRIPTS_DIR, Facts, ResultStore, clear_read_cache, compute_blob_id,  # noqa: E402
                               expand_facts, extract_imports, extract_imports_ast, fold_facts, get_repo_digest, get_repo_file_set, list_folder_files, list_repo_files,
                               list_repo_folders, list_staged_with_unstaged_changes, make_staged_scope, open_facts, read_checkout_changes,
                               remember_result)
from lint.lint_rule import LintRule  # noqa: E402
from lint.rules.naming_rules import NamingWordsRule  # noqa: E402


# 사실 저장소(`repo_index.open_facts`) 회귀 검사 — 고치기 · 지우기 · 더하기 뒤, 다른 트리가 남긴 트리 줄에서 열어도 요약과 그 지문이 처음부터 접은 것과 같고,
# 사실 파일 · 트리 줄 · 요약 줄을 망가뜨리거나 지우면 다시 지어 같은 답을 낸다. 요약은 물을 때만 읽는다. 여러 워크트리가 동시에 쓰거나 쓰기가 잠겨 있어도 답이 맞고 다음 실행이 이어 쓴다.
# 작업 트리 키는 블롭 id 다. 판정 기억(`remember_result`)은 입력이 같을 때만 지난 답을 준다.
def _open_words(root: Path, map_text: dict[str, str], list_read: list[str], want: list[str] | None = None) -> Facts:
    """@p map_text 를 트리로 삼아 낱말을 센다. 소스에서 뽑은 경로를 @p list_read 에 더한다."""
    def read_texts(list_path: list[str]) -> dict[str, str | None]:
        list_read.extend(list_path)
        return {path: map_text.get(path) for path in list_path}

    return open_facts(root, "probe", [], sorted(map_text), lambda _, text: text.split(), map_key={path: f"k{text}" for path, text in map_text.items()},
                      read_texts=read_texts, want=want or (), contribute=lambda _, list_word: list_word)


def _count_words(map_text: dict[str, str]) -> collections.Counter[str]:
    return collections.Counter(word for text in map_text.values() for word in text.split())


def _run_index_worker(root: Path, seed: int) -> list[str]:
    """다른 프로세스에서 제 트리를 여러 번 고치며 색인한다. 처음부터 센 것과 다른 회차를 돌려준다."""
    map_text = {f"d{index % 9}/f{index}.txt": f"a w{index} s{seed}" for index in range(300)}
    list_wrong: list[str] = []
    for turn in range(12):
        map_text.update({f"d{index % 9}/f{index}.txt": f"b{turn} w{index} s{seed}" for index in range(turn, 300, 12)})
        if _open_words(root, map_text, []).summary != _count_words(map_text):
            list_wrong.append(f"워크트리 {seed} 회차 {turn}")
    return list_wrong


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
            expect(map_tree, sorted(map_tree), "다른 트리(워크트리)가 남긴 트리 줄에서")
            expect(map_text, sorted(map_text), "다시 이 트리로")
            facts_path, = (root / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")
            facts_path.write_bytes(b"not a database" * 1000)
            expect(map_text, sorted(map_text), "사실 파일을 망가뜨린")
            with contextlib.closing(sqlite3.connect(facts_path)) as connection:   # 깨진 파일을 지우고 새로 지었다
                self.assertEqual(connection.execute("SELECT count(*) FROM fact").fetchone(), (len(map_text),))
            facts_path.unlink()
            map_text["d1/f1.txt"] = "a d"
            expect(map_text, sorted(map_text), "사실 파일이 없어진")

            def damage(statement: str, *list_value: object) -> None:
                with contextlib.closing(sqlite3.connect(facts_path, isolation_level=None)) as connection:
                    self.assertEqual(connection.execute(statement, list_value).rowcount, 1, statement)

            with contextlib.closing(sqlite3.connect(facts_path)) as connection:
                keys, = connection.execute("SELECT keys FROM tree").fetchone()
                paths, = connection.execute("SELECT paths FROM paths").fetchone()
            damage("UPDATE tree SET keys = ?", keys[:20])   # 쓰다 멈춘 트리 줄
            expect(map_text, sorted(map_text), "트리 줄을 망가뜨린")
            damage("UPDATE paths SET paths = ?", paths.replace(b"d1/f1.txt", b"d1/f9.txt"))   # 꼴은 그대로고 글만 상한 경로 줄
            expect(map_text, sorted(map_text), "경로 줄의 글이 상한")
            damage("DELETE FROM paths")
            expect(map_text, sorted(map_text), "경로 줄이 없어진")
            damage("UPDATE summary SET token = 'zz' WHERE token = 'a'")
            map_text["d3/f3.txt"] = "q"   # `a` 가 하나 준다 — 그 줄의 토큰이 열쇠와 다르다
            expect(map_text, sorted(map_text), "요약 줄의 글이 상한")
            damage("UPDATE summary SET count = 0 WHERE token = 'a'")
            map_text["d4/f4.txt"] = "q"   # `a` 가 하나 준다 — 수가 음수가 된다
            expect(map_text, sorted(map_text), "요약 줄의 수가 상한")
            damage("UPDATE tree SET stamp = stamp + 1")   # 읽은 뒤 같은 작업 폴더의 다른 프로세스가 고친 줄
            facts = open_facts(root, "probe", [], sorted(map_text), lambda _, text: text.split(), map_key={path: f"k{hash(text)}" for path, text in map_text.items()},
                               read_texts=lambda list_path: {path: map_text.get(path) for path in list_path}, contribute=lambda _, list_word: list_word)
            damage("UPDATE summary SET count = count + 5 WHERE token = 'q'")
            damage("UPDATE tree SET stamp = stamp + 1")
            self.assertEqual(facts.summary, collections.Counter(word for text in map_text.values() for word in text.split()), "연 뒤 줄이 바뀌면 요약을 저장에서 읽지 않고 다시 접는다")
            damage("UPDATE summary SET count = count - 5 WHERE token = 'q'")   # 줄은 체크섬이 없다 — 되돌려 두고 덩어리만 상하게 한다
            with contextlib.closing(sqlite3.connect(facts_path)) as connection:
                snapshot, = connection.execute("SELECT summary FROM snapshot").fetchone()
            damage("UPDATE snapshot SET summary = ?", snapshot.replace(b"q", b"r"))   # 글만 상한 덩어리 — 줄에서 읽는다
            expect(map_text, sorted(map_text), "요약 덩어리의 글이 상한")
            with contextlib.closing(sqlite3.connect(facts_path)) as connection:
                rewritten, = connection.execute("SELECT summary FROM snapshot").fetchone()
                size = hashlib.sha1().digest_size   # 덩어리 앞의 체크섬
                self.assertEqual(marshal.loads(rewritten[size:]), marshal.loads(snapshot[size:]), "읽은 쪽이 덩어리를 다시 쓴다")
                self.assertEqual(connection.execute("SELECT count(*) FROM summary WHERE dirty OR count = 0").fetchone(), (0,))

    def test_summary_is_read_only_when_asked(self) -> None:
        """토큰이 그대로인 커밋은 요약을 읽지 않는다(지문으로 판정을 기억하는 규칙). 요약은 처음 물을 때 저장에서 읽는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            _open_words(root, {"a.txt": "x y", "b.txt": "x"}, [])
            with mock.patch.object(repo_index.FactsStore, "read_summary", side_effect=AssertionError("요약을 읽었다")):
                same = _open_words(root, {"a.txt": "y x", "b.txt": "x"}, [])      # 글은 바뀌고 토큰은 그대로
                more = _open_words(root, {"a.txt": "y x", "b.txt": "x z"}, [])    # 토큰 하나가 는다 — 그 줄만 읽고 쓴다
            self.assertEqual(more.summary, collections.Counter({"x": 2, "y": 1, "z": 1}), "요약은 처음 물을 때 저장에서 읽는다")
            self.assertEqual(same.summary, collections.Counter({"x": 2, "y": 1}), "연 뒤 저장이 바뀌어도 연 때의 트리로 답한다")

    def test_damaged_row_is_rebuilt(self) -> None:
        """파일은 열리고 본문 한 줄만 상하면 sqlite 는 오류 없이 돌려준다. 파일을 지우고 다시 뽑아 답이 맞고 다음 실행은 뽑지 않는다."""
        for damage in ("'[\"a'", "CAST(x'ff' AS TEXT)", "NULL"):
            with self.subTest(damage=damage), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                run_git(["init", "-q"], cwd=root)
                map_text = {f"f{index}.txt": f"a w{index}" for index in range(5)}
                want = sorted(map_text)
                _open_words(root, map_text, [])
                facts_path, = (root / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")
                with contextlib.closing(sqlite3.connect(facts_path, isolation_level=None)) as connection:
                    connection.execute(f"UPDATE fact SET fact = {damage} WHERE path = ?", (want[0],))
                for extracted in (want, []):   # 첫 줄이 상해 읽은 줄 없이 모두 다시 뽑는다
                    repo_index.get_facts_store.cache_clear()   # 다음 실행은 새 프로세스다
                    list_read: list[str] = []
                    facts = _open_words(root, map_text, list_read, want)
                    self.assertEqual(facts.map_fact, {path: map_text[path].split() for path in want})
                    self.assertEqual(list_read, extracted)

    def test_stale_summary_is_rebuilt_by_the_whole_run(self) -> None:
        """정전 뒤 남은 옛 페이지 — sqlite 는 멀쩡하고 요약 · 지문만 틀리다. 커밋 훅의 길은 모르고, `validate_stored_summaries` 블록이 견주어 다시 짓는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            map_text = {"a.txt": "x y", "b.txt": "x"}
            right = _count_words(map_text)
            digest = _open_words(root, map_text, []).digest
            facts_path, = (root / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")

            def open_checked(*list_statement: str) -> tuple[Facts, str]:
                with contextlib.closing(sqlite3.connect(facts_path, isolation_level=None)) as connection:
                    for statement in list_statement:
                        connection.execute(statement)
                repo_index.get_facts_store.cache_clear()
                with repo_index.validate_stored_summaries(True), contextlib.redirect_stdout(io.StringIO()) as output:
                    facts = _open_words(root, map_text, [])
                return facts, output.getvalue()

            self.assertEqual(open_checked()[1], "", "멀쩡한 색인은 조용하다")
            for damage in (("UPDATE summary SET count = count + 1 WHERE token = 'x'", "DELETE FROM snapshot"), ("UPDATE tree SET digest = '1'",)):
                with self.subTest(damage=damage):
                    facts, printed = open_checked(*damage)
                    self.assertIn("[lint-index] probe", printed)
                    self.assertEqual((facts.summary, facts.digest), (right, digest))
                    repo_index.get_facts_store.cache_clear()
                    stored = _open_words(root, map_text, [])
                    self.assertEqual((stored.summary, stored.digest), (right, digest), "다시 쓴 것을 다음 실행이 읽는다")

    def test_damaged_result_store_is_dropped(self) -> None:
        """pickle 은 체크섬이 없어 글만 상한 파일도 풀린다 — 버리고 처음부터 짓는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            store = ResultStore(root, "v1")
            store.record("a", "k", ["word"])
            store.save()
            self.assertEqual(ResultStore(root, "v1").find("a", "k"), (["word"],))
            store.path.write_bytes(store.path.read_bytes().replace(b"word", b"ward"))
            self.assertIsNone(ResultStore(root, "v1").find("a", "k"))

    def test_row_removed_while_reading_keeps_the_store(self) -> None:
        """
        트리 줄 번호를 읽은 뒤 그 줄을 읽기 전에 다른 프로세스(새 작업 폴더의 첫 쓰기)가 지워도 한 판으로 읽는다. 따로 읽으면 없는 줄을 상한 저장으로 보고
        워크트리들이 함께 쓰는 파일을 지워 모두의 색인이 식었다.
        """
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            map_text = {"a.txt": "x y", "b.txt": "x"}
            _open_words(root, map_text, [])
            facts_path, = (root / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")
            original_connect = sqlite3.connect

            def remove_rows(statement: str) -> None:
                if statement.startswith("SELECT name, stamp, digest, keys FROM tree"):
                    with contextlib.closing(original_connect(facts_path, isolation_level=None)) as other:
                        other.execute("DELETE FROM tree")

            def connect_with_trace(*args: object, **kwargs: object) -> sqlite3.Connection:
                connection = original_connect(*args, **kwargs)
                connection.set_trace_callback(remove_rows)
                return connection

            list_read: list[str] = []
            with mock.patch.object(repo_index.sqlite3, "connect", connect_with_trace), \
                    mock.patch.object(repo_index.FactsStore, "_remove", side_effect=AssertionError("저장을 지웠다")):
                _open_words(root, map_text, list_read)
            self.assertEqual(list_read, [])

    def test_read_only_run_keeps_the_version_alive(self) -> None:
        """바뀐 것이 없어 읽기만 한 판도 쓴 때를 새로 한다. 남기지 않으면 하루 뒤 다른 워크트리의 새 판이 쓰는 판 폴더를 지워 색인이 식는다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            _open_words(root, {"a.txt": "x"}, [])
            facts_path, = (root / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")
            os.utime(facts_path, (0, 0))
            _open_words(root, {"a.txt": "x"}, [])
            self.assertGreater(facts_path.stat().st_mtime, 0)

    def test_only_a_new_version_waits_for_the_lock(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            with mock.patch.object(repo_index.sqlite3, "connect", wraps=sqlite3.connect) as connect:
                _open_words(root, {"a.txt": "x"}, [])
                _open_words(root, {"a.txt": "y"}, [])
            list_write = [call.kwargs for call in connect.call_args_list]
            self.assertNotIn("timeout", list_write[0], "저장소 전체를 뽑은 새 판은 기본 시한만큼 기다린다")
            self.assertEqual(list_write[-1].get("timeout"), 0, "증분 쓰기는 기다리지 않는다")

    def test_version_follows_the_python_version(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            list_table = [Path(folder) / f"table{index}.json" for index in range(3)]   # 내용이 같고 경로만 달라 앞서 낸 판을 기억에서 꺼내지 않는다
            for table in list_table:
                table.write_bytes(b"{}")
            before = repo_index.compute_version([list_table[0]])
            self.assertEqual(repo_index.compute_version([list_table[1]]), before)
            with mock.patch.object(sys, "version", "0.0"):
                self.assertNotEqual(repo_index.compute_version([list_table[2]]), before)

    def test_other_worktree_does_not_overwrite_tree(self) -> None:
        """다른 워크트리가 제 트리로 커밋 훅을 돌려도 데운 이 트리는 다시 뽑지 않는다(트리 줄을 함께 쓰면 모두 다시 뽑아 `lint-shape` 가 졌다)."""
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
                self.assertEqual(_open_words(root, map_text, list_read).summary, _count_words(map_text))
                return len(list_read)

            self.assertEqual(count_extracted(main, tree_main), len(tree_main), "처음 짓기")
            self.assertEqual(count_extracted(worktree, tree_other), 2, "새 워크트리는 다른 트리 줄에서 시작해 다른 파일만 뽑는다")
            self.assertEqual(count_extracted(main, tree_main), 0, "다른 워크트리가 쓴 뒤에도 데운 트리는 다시 뽑지 않는다")
            self.assertEqual(count_extracted(worktree, tree_other), 0, "제 트리 줄로 다시 연다")
            self.assertEqual(count_extracted(main, tree_other), 0, "다른 워크트리가 이미 뽑은 내용은 뽑지 않고 읽는다")

    def test_same_tree_still_claims_its_own_row(self) -> None:
        """트리가 다른 워크트리의 줄과 같아도 제 줄을 쓴다 — 그 뒤 다른 워크트리가 쓴 줄을 시작점으로 삼아 차이를 다시 읽지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            main = Path(folder) / "main"
            main.mkdir()
            run_git(["init", "-q"], cwd=main)
            run_fixture_git(main, "commit", "-q", "--allow-empty", "-m", "t")
            same, other = (Path(folder) / name for name in ("same", "other"))
            for worktree in (same, other):
                run_git(["worktree", "add", "-q", str(worktree)], cwd=main)
            map_text = {f"f{index}.txt": f"a w{index}" for index in range(5)}
            _open_words(main, map_text, [])
            _open_words(same, map_text, [])
            _open_words(other, dict(map_text, **{"f0.txt": "b"}), [])
            list_row: list[tuple[str, str]] = []
            original_read = repo_index.FactsStore.read

            def recording_read(store: repo_index.FactsStore, rows: list[tuple[str, str]]) -> dict[str, object]:
                list_row.extend(rows)
                return original_read(store, rows)

            with mock.patch.object(repo_index.FactsStore, "read", recording_read):
                self.assertEqual(_open_words(same, map_text, []).summary, _count_words(map_text))
            self.assertEqual(list_row, [], "제 줄이 있어 읽을 차이가 없다")

    def test_removed_worktree_rows_are_dropped(self) -> None:
        """지운 워크트리가 남긴 트리 줄(요약 한 벌이 딸린다)은 새 워크트리가 제 줄을 만들 때 지운다. 있는 워크트리의 줄은 남는다."""
        with tempfile.TemporaryDirectory() as folder:
            main = Path(folder) / "main"
            main.mkdir()
            run_git(["init", "-q"], cwd=main)
            run_fixture_git(main, "commit", "-q", "--allow-empty", "-m", "t")
            gone, kept, new = (Path(folder) / name for name in ("gone", "kept", "new"))
            for worktree in (gone, kept, new):
                run_git(["worktree", "add", "-q", str(worktree)], cwd=main)
            map_text = {f"f{index}.txt": f"a w{index}" for index in range(5)}
            for root in (main, gone, kept):
                _open_words(root, dict(map_text, **{"own.txt": root.name}), [])
            run_git(["worktree", "remove", "--force", str(gone)], cwd=main)
            facts_path, = (main / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")

            def list_trees() -> set[str]:
                with contextlib.closing(sqlite3.connect(facts_path)) as connection:
                    set_tree = {Path(name).name for (name,) in connection.execute("SELECT name FROM tree")}
                    for table in ("summary", "snapshot"):
                        self.assertEqual(connection.execute(f"SELECT count(DISTINCT tree) FROM {table}").fetchone(), (len(set_tree),), f"{table} 은 트리 줄마다 한 벌이다")
                return set_tree

            _open_words(kept, dict(map_text, **{"f0.txt": "b"}), [])
            self.assertEqual(list_trees(), {"main", "gone", "kept"}, "이미 줄이 있는 작업 폴더의 쓰기는 남의 폴더를 묻지 않는다")
            self.assertEqual(_open_words(new, map_text, []).summary, _count_words(map_text))
            self.assertEqual(list_trees(), {"main", "kept", "new"})

    def test_main_working_tree_is_read_without_git(self) -> None:
        """메인 작업 폴더 · 워크트리의 `.git` 꼴에서 읽은 답이 git 이 주는 답과 같다."""
        with tempfile.TemporaryDirectory() as folder:
            main = Path(folder).resolve() / "main"
            main.mkdir()
            run_git(["init", "-q"], cwd=main)
            run_fixture_git(main, "commit", "-q", "--allow-empty", "-m", "t")
            worktree = main.parent / "wt"
            run_git(["worktree", "add", "-q", str(worktree)], cwd=main)
            for root in (main, worktree):
                asked = Path(run_git(["rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=root).stdout.strip()).parent
                with mock.patch.object(git, "run_git_or_raise", side_effect=AssertionError("git 을 띄웠다")):
                    self.assertEqual(git.get_main_working_tree.__wrapped__(root), asked.resolve())

    def test_locked_store_skips_the_write(self) -> None:
        """다른 프로세스가 쓰는 중이면 기다리지 않고 쓰기를 건너뛴다. 답은 맞고, 트리 줄이 사실보다 앞서가지 않아 다음 실행이 같은 차이를 다시 쓴다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            map_text = {f"f{index}.txt": f"a w{index}" for index in range(10)}
            _open_words(root, map_text, [])
            facts_path, = (root / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")

            def read_trees() -> list[tuple]:
                with contextlib.closing(sqlite3.connect(facts_path)) as reader:
                    return reader.execute("SELECT name, stamp, digest FROM tree").fetchall()

            before = read_trees()
            map_text["f1.txt"] = "b"
            with contextlib.closing(sqlite3.connect(facts_path, isolation_level=None)) as writer:
                writer.execute("BEGIN IMMEDIATE")
                for what, extracted in (("잠긴", ["f1.txt"]), ("잠긴 채 같은 프로세스가 다시 연", [])):
                    list_read: list[str] = []
                    self.assertEqual(_open_words(root, map_text, list_read).summary, _count_words(map_text), what)
                    self.assertEqual(list_read, extracted, what)
                    self.assertEqual(read_trees(), before, what)
                writer.execute("ROLLBACK")
            repo_index.get_facts_store.cache_clear()   # 다음 실행은 새 프로세스다
            for extracted in (["f1.txt"], []):
                list_read = []
                self.assertEqual(_open_words(root, map_text, list_read).summary, _count_words(map_text))
                self.assertEqual(list_read, extracted)

    def test_concurrent_writes_from_every_worktree(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            main = Path(folder) / "main"
            main.mkdir()
            run_git(["init", "-q"], cwd=main)
            run_fixture_git(main, "commit", "-q", "--allow-empty", "-m", "t")
            list_root = [main, *(Path(folder) / f"wt{index}" for index in range(3))]
            for worktree in list_root[1:]:
                run_git(["worktree", "add", "-q", str(worktree)], cwd=main)
            with concurrent.futures.ProcessPoolExecutor(max_workers=len(list_root)) as pool:
                list_wrong = [wrong for result in pool.map(_run_index_worker, list_root, range(len(list_root))) for wrong in result]
            self.assertEqual(list_wrong, [])
            facts_path, = (main / CACHE_FOLDER / "probe").glob(f"*/{FACTS_FILE}")
            with contextlib.closing(sqlite3.connect(facts_path)) as connection:
                self.assertEqual(connection.execute("PRAGMA integrity_check").fetchone(), ("ok",))
                self.assertEqual(connection.execute("PRAGMA journal_mode").fetchone(), ("wal",))

    def test_digest_follows_presence_not_count(self) -> None:
        """이미 있는 낱말을 한 번 더 쓰거나 하나 뺀 커밋은 판정을 다시 내지 않는다. 처음 생기거나 마지막이 없어지면 낸다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            first, more, gone = ({"a.txt": "x y", "b.txt": text} for text in ("x", "x x y", "y z"))
            digest = _open_words(root, first, []).digest
            self.assertEqual(_open_words(root, more, []).digest, digest)
            self.assertNotEqual(_open_words(root, gone, []).digest, digest)
            self.assertEqual(_open_words(root, first, []).digest, digest)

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
        """스테이지 전 파일의 키가 인덱스 블롭 id 와 같은 식이어야 커밋 훅과 손 린트가 서로의 사실을 낡았다고 보지 않는다."""
        self.assertEqual(compute_blob_id(b""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391")
        self.assertEqual(compute_blob_id(b"hello\n"), "ce013625030ba8dba906f756967f9e9ca394464a")


# 커밋 훅 범위(`repo_index`) — 일부만 스테이지한 파일을 찾는다(`list_staged_with_unstaged_changes`). 병합 중이면 손으로 푼 충돌만 본다.
# 표가 바뀌면 바뀐 줄이 닿는 파일만 더한다(`LintRule.find_table_reach`).
class StagedWithUnstagedChangesTest(unittest.TestCase):
    def test_finds_staged_file_with_more_working_tree_changes(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def git(*list_argument: str) -> None:
                run_fixture_git(root, *list_argument)

            git("init", "-q", "-b", "main")
            for name in ("a.txt", "b.txt", "c.txt"):
                (root / name).write_text("1\n", encoding="utf-8")
            git("add", ".")
            git("commit", "-qm", "base")
            (root / "a.txt").write_text("2\n", encoding="utf-8")
            (root / "b.txt").write_text("2\n", encoding="utf-8")
            git("add", "a.txt", "b.txt")
            (root / "b.txt").write_text("3\n", encoding="utf-8")   # 스테이지 뒤 또 고친 파일
            (root / "c.txt").write_text("2\n", encoding="utf-8")   # 스테이지하지 않은 파일은 커밋에 들지 않아 상관없다
            scope = make_staged_scope(root)
            self.assertEqual(scope.list_file, ("a.txt", "b.txt"))
            self.assertEqual(list_staged_with_unstaged_changes(root, scope), ["b.txt"])
            git("add", "b.txt")
            self.assertEqual(list_staged_with_unstaged_changes(root, make_staged_scope(root)), [])

    def test_staged_blobs_come_from_files_without_git(self) -> None:
        """커밋 훅이 보는 파일의 인덱스 블롭은 git 을 띄우지 않고 파일에서 읽는다. 스테이지 뒤 또 고친 파일 · 훅이 보지 않는 파일은 블롭을 읽는다."""
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            run_fixture_git(root, "init", "-q", "-b", "main")
            for name in ("a.txt", "b.txt", "c.txt"):
                write_fixture_file(root / name, "1\n")
            run_fixture_git(root, "add", ".")
            run_fixture_git(root, "commit", "-qm", "base")
            for name in ("a.txt", "b.txt"):
                write_fixture_file(root / name, "2\n")
            run_fixture_git(root, "add", "a.txt", "b.txt")
            write_fixture_file(root / "b.txt", "3\n")
            clear_read_cache()
            make_staged_scope(root)
            with mock.patch.object(repo_index, "read_blobs", wraps=repo_index.read_blobs) as read_blobs:
                self.assertEqual(repo_index.read_index_blobs(root, ["a.txt"]), {"a.txt": b"2\n"})
                read_blobs.assert_not_called()
                self.assertEqual(repo_index.read_index_blobs(root, ["a.txt", "b.txt", "c.txt"]), {"a.txt": b"2\n", "b.txt": b"2\n", "c.txt": b"1\n"})
                read_blobs.assert_called_once_with(root, [":b.txt", ":c.txt"])

    def test_repo_folders_and_digest_follow_the_file_list(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            run_fixture_git(root, "init", "-q", "-b", "main")
            for name in ("top.txt", "a/b/c/deep.txt", "a/b/near.txt", "a/side.txt"):
                write_fixture_file(root / name, "1\n")
            make_staged_scope(root)   # 목록 캐시를 지금 트리로
            self.assertEqual(list_repo_folders(root), {"a", "a/b", "a/b/c"})
            digest = get_repo_digest(root)
            write_fixture_file(root / "d/new.txt", "1\n")
            make_staged_scope(root)
            self.assertEqual(list_repo_folders(root), {"a", "a/b", "a/b/c", "d"})
            self.assertNotEqual(get_repo_digest(root), digest, "파일이 늘면 목록 지문이 바뀐다")

    def test_folder_files_are_the_prefix_range(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            run_fixture_git(root, "init", "-q", "-b", "main")
            for name in ("Source.txt", "Source/a.h", "Source/b/c.h", "Source/z.h", "Source-old/x.h", "Source0/x.h", "Test/a.cpp"):
                write_fixture_file(root / name, "1\n")
            make_staged_scope(root)
            for prefix in ("Source/", "Source/b/", "Test/", "None/"):
                self.assertEqual(list_folder_files(root, prefix), tuple(path for path in list_repo_files(root) if path.startswith(prefix)), prefix)

    def test_staged_change_codes(self) -> None:
        """`status` 한 번에서 읽은 변경 종류가 `git diff --cached --name-status` 와 같다(더하기 · 고치기 · 지우기 · 옮기기, 스테이지 밖 변경은 빠진다)."""
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            run_fixture_git(root, "init", "-q", "-b", "main")
            for name in ("edit.txt", "gone.txt", "old.txt", "loose.txt"):
                write_fixture_file(root / name, f"{name}\n")
            run_fixture_git(root, "add", ".")
            run_fixture_git(root, "commit", "-qm", "base")
            (root / "gone.txt").unlink()
            (root / "old.txt").rename(root / "moved.txt")
            write_fixture_file(root / "edit.txt", "2\n")
            write_fixture_file(root / "한글.txt", "1\n")
            run_fixture_git(root, "add", "-A")
            write_fixture_file(root / "loose.txt", "2\n")
            write_fixture_file(root / "new.txt", "1\n")
            make_staged_scope(root)
            self.assertEqual(read_checkout_changes(root).map_staged, {"edit.txt": "M", "gone.txt": "D", "moved.txt": "A", "old.txt": "D", "한글.txt": "A"})


class MergeScopeTest(unittest.TestCase):
    def test_only_hand_resolved_files_remain(self) -> None:
        """임시 저장소에서 양쪽이 고친 파일 · 한쪽만 고친 파일 · 한쪽이 지운 파일 · 새 파일을 섞어 병합하고, 손으로 푼 충돌만 남는지 본다."""
        def git(root: Path, *list_argument: str) -> None:
            run_fixture_git(root, *list_argument, check=list_argument[0] != "merge")   # 충돌 난 병합은 0 이 아니다

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            git(root, "init", "-q", "-b", "main")
            for name in ("a", "b", "c"):
                (root / f"{name}.txt").write_text(f"{name}\n", encoding="utf-8")
            git(root, "add", ".")
            git(root, "commit", "-qm", "base")
            git(root, "checkout", "-qb", "side")
            (root / "b.txt").write_text("b side\n", encoding="utf-8")
            (root / "c.txt").write_text("c side\n", encoding="utf-8")
            (root / "n.txt").write_text("n\n", encoding="utf-8")
            git(root, "add", ".")
            git(root, "commit", "-qm", "side")
            git(root, "checkout", "-q", "main")
            (root / "c.txt").write_text("c main\n", encoding="utf-8")
            git(root, "rm", "-q", "a.txt")
            git(root, "commit", "-qam", "main")
            git(root, "merge", "-q", "side")
            (root / "c.txt").write_text("c merged\n", encoding="utf-8")
            git(root, "add", "c.txt")
            with mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):   # 커밋 훅 안에서 돌아도 임시 저장소를 본다
                scope = make_staged_scope(root)
        self.assertEqual((scope.list_file, scope.list_removed), (("c.txt",), ()))


class ProbeRule(LintRule):
    id = "probe-rule"
    group = "래칫"
    blocks = why_not_type = "테스트"
    tables = ("Baseline",)


class ProbeExceptionRule(LintRule):
    id = "probe-exception"
    group = "모양"
    blocks = why_not_type = "테스트"
    tables = ("",)


class TableReachTest(unittest.TestCase):
    def test_changed_table_rows_reach_only_their_files(self) -> None:
        """기준선 줄 · 이름 이력의 옛 이름이 바뀌면 그 줄이 닿는 파일만, 가를 수 없으면 None(저장소 전체)."""
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)

            def git(*list_argument: str) -> None:
                run_fixture_git(root, *list_argument)

            def write(relative: str, value: object) -> None:
                write_fixture_file(root / relative, value if isinstance(value, str) else json.dumps(value))
                for cached in (list_repo_files, get_repo_file_set, read_checkout_changes):
                    cached.cache_clear()
                clear_read_cache()

            baseline = "Scripts/lint/tables/ProbeRuleBaseline.json"
            banned = "Scripts/lint/tables/NamingWordsBannedNames.json"
            git("init", "-q", "-b", "main")
            write(baseline, {"_comment": "t", "_files": {"a.h": {"k": 1}, "b.h": {"k": 1}, "gone.h": {"k": 1}}})
            write(banned, {"_comment": "t", "_bannedNames": {"OldA": "NewA", "OldB": "NewB"}})
            write("a.h", "int x;\n")
            write("b.h", "int OldC;\n")
            write("Old/OldD.h", "int y;\n")
            git("add", ".")
            git("commit", "-qm", "base")
            rule = ProbeRule(root)
            write(baseline, {"_comment": "t", "_files": {"a.h": {"k": 0}, "b.h": {"k": 1}}})
            self.assertEqual(rule.find_table_reach(baseline), ["a.h"], "낮춘 줄의 파일만, 지운 없는 파일의 줄은 닿지 않는다")
            write(baseline, {"_comment": "t", "_files": {"a.h": {"k": 1}, "b.h": {"k": 1}, "new.h": {"k": 1}}})
            self.assertIsNone(rule.find_table_reach(baseline), "없는 파일의 줄이 생기면 저장소 전체")

            names = NamingWordsRule(root)
            write("c.h", "int OldC;\n")   # 새 파일(스테이지 밖 작업 트리)도 찾는다
            write(banned, {"_comment": "t", "_bannedNames": {"OldA": "NewA", "OldC": "NewC", "OldD": "NewD", "OldB": "NewB"}})
            self.assertEqual(names.find_table_reach(banned), ["Old/OldD.h", banned, "b.h", "c.h"], "더한 옛 이름이 글 · 경로에 든 파일(표 자신은 규칙이 고르지 않는다)")
            write(banned, {"_comment": "t", "_bannedNames": {"OldB": "NewB", "OldA": "NewA"}})
            self.assertIsNone(names.find_table_reach(banned), "남은 이름의 차례가 바뀌면 저장소 전체")

            exceptions = ProbeExceptionRule(root)
            table = exceptions.get_table()
            write(table, {"_comment": "t", "_names": {"OldName": "까닭"}, "_paths": {"a.h": "까닭", "gone/x.h": "까닭"}})
            git("add", ".")
            git("commit", "-qm", "exceptions")
            write(table, {"_comment": "t", "_names": {"OldName": "까닭"}, "_paths": {"a.h": "까닭"}})
            self.assertEqual(exceptions.find_table_reach(table), [], "지운 파일의 경로 줄은 닿을 파일이 없다")
            write(table, {"_comment": "t", "_names": {}, "_paths": {"a.h": "까닭", "gone/x.h": "까닭"}})
            self.assertIsNone(exceptions.find_table_reach(table), "지운 이름 줄은 그 이름을 쓰던 파일을 모르니 저장소 전체")


# import 줄 읽기(`common.repo_index.extract_imports`) — AST 가 찾는 import 를 모두 찾는가(빠뜨리면 도우미를 고쳐도 색인 · 규칙 범위가 낡는다).
class ModuleImportsTest(unittest.TestCase):
    def test_forms(self) -> None:
        text = ("import os, json as j\nfrom common.git import (run_git,  # 주석\n    run_git_bytes)\nfrom .rel import x\n"
                "def f():\n    from common.repo_index import read_text\n")
        self.assertEqual(set(extract_imports(text)), set(extract_imports_ast(text)))

    def test_every_script_is_covered(self) -> None:
        # 글 안의 import 글(문서 문자열 · 박아 둔 스크립트)을 더 잡는 것은 된다 — Scripts 모듈이 아니면 버려지고, 맞아도 색인을 한 번 더 만들 뿐이다.
        for path in sorted(SCRIPTS_DIR.rglob("*.py")):
            text = path.read_text(encoding="utf-8")
            with self.subTest(path=path.relative_to(SCRIPTS_DIR).as_posix()):
                self.assertLessEqual(set(extract_imports_ast(text)), set(extract_imports(text)))


    def test_stored_modules_follow_the_files(self) -> None:
        """모듈의 sha1 · import 를 저장에서 꺼내도 파일이 바뀌면 다시 읽는다. import 닫힘과 `digest_file` 이 이것으로 규칙의 판을 낸다."""
        with tempfile.TemporaryDirectory() as folder:
            scripts = Path(folder) / "Scripts"

            def read() -> tuple[tuple[str, ...], bytes]:
                for cached in (repo_index.read_modules, repo_index.list_module_files, repo_index.list_imported_module_files, repo_index.digest_file):
                    cached.cache_clear()
                return repo_index.list_imported_module_files("a"), repo_index.digest_file(scripts / "a.py")

            for name, text in (("a.py", "import b\n"), ("b.py", ""), ("c/__init__.py", ""), ("c/d.py", "")):
                write_fixture_file(scripts / name, text)
            with mock.patch.object(repo_index, "SCRIPTS_DIR", scripts):
                expected = (("Scripts/a.py", "Scripts/b.py"), hashlib.sha1(b"import b\n").digest())
                self.assertEqual(read(), expected)
                self.assertEqual(read(), expected)
                write_fixture_file(scripts / "a.py", "from c import d\n")
                self.assertEqual(read(), (("Scripts/a.py", "Scripts/c/__init__.py", "Scripts/c/d.py"), hashlib.sha1(b"from c import d\n").digest()))
            for cached in (repo_index.read_modules, repo_index.list_module_files, repo_index.list_imported_module_files, repo_index.digest_file):
                cached.cache_clear()


if __name__ == "__main__":
    unittest.main()
