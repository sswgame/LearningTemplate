"""
Scripts/Test/lint/test_lint_rule.py

린트 기반 검사 — 규칙 찾기 · 범위 고르기(`lint_rule.py`), 규칙 시간 줄 · 스테이지 읽기 한도(`lint.py`), 규칙 표의 형식(예외 · 기준선).

실행: python -X utf8 Scripts/Test/lint/test_lint_rule.py (CTest `Scripts.LintRule`).
"""

from __future__ import annotations

import contextlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, Mapping
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.command_output import Problem  # noqa: E402
from common.config_file import ConfigError, require_table_head  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import run_git  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.repo_index import (FactsStore, LintScope, clear_read_cache, get_dirty_files, get_working_tree_key, open_facts,  # noqa: E402
                               read_checkout_changes, read_text)
from lint import lint, lint_rule  # noqa: E402
from lint.lint import find_read_bound_problems, format_rule_times, list_blob_reads, read_hook_budget_seconds  # noqa: E402
from lint.lint_rule import (Baseline, ExceptionTable, LintRule, SourceFile, TABLE_FOLDER, find_orphan_tables, find_rules, get_table_path, import_rule_classes,
                            inspect_files, read_table)  # noqa: E402


# ------------------------------------------------------------------------------
# 린트 규칙의 기반(`lint_rule.py`) 회귀 검사 — 파일마다 한 번만 읽고, 규칙마다의 범위를 지키며, 규칙 발견이 저장소의 표와 맞는다.
# ------------------------------------------------------------------------------
PROJECT_ROOT = get_project_root()


class WordRule(LintRule):
    id, group, blocks, why_not_type = "word", "모양", "x", "y"

    def selects(self, path: str) -> bool:
        return path.endswith(".h")

    def inspect(self, file: SourceFile) -> int:
        return file.code.count("bad")

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[str]:
        return [f"{path}: {count}" for path, count in found.items()]


class LongRule(WordRule):
    id = "long"


class LintRuleTest(unittest.TestCase):
    def test_each_file_is_read_once_for_all_rules(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "a.h").write_text("bad // bad\n#define bad\n", encoding="utf-8")
            (root / "b.h").write_text("good\n", encoding="utf-8")
            map_rule = {rule.id: rule for rule in (WordRule(root), LongRule(root))}
            scope = LintScope(("a.h", "b.h", "c.txt"), (), True)
            with mock.patch.object(lint_rule, "find_rules", return_value=map_rule), mock.patch.object(lint_rule, "read_text", wraps=lint_rule.read_text) as read:
                found, _ = inspect_files(root, {map_rule["word"]: scope, map_rule["long"]: LintScope(("b.h",), (), False)})
        self.assertEqual(found, {"word": {"a.h": 1}, "long": {}})   # 주석 · 전처리 줄의 낱말은 세지 않는다
        self.assertEqual(sorted(Path(call.args[0]).name for call in read.call_args_list), ["a.h", "b.h"])

    def test_whole_repo_results_are_cached_by_content(self) -> None:
        """캐시 규칙은 내용이 같은 파일을 다시 읽지 않고 같은 결과를 내며, 바뀐 파일 · 바뀐 판(규칙 · 표)은 다시 본다. 결과가 없는 파일도 다시 보지 않는다."""

        class CachedRule(WordRule):
            id = "cached"
            caches_inspect = True
            result_version = "v1"

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)   # 캐시 뿌리는 메인 작업 폴더(공통 .git 의 부모)다
            (root / "a.h").write_text("bad bad\n", encoding="utf-8")
            (root / "b.h").write_text("good\n", encoding="utf-8")
            rule = CachedRule(root)
            scope = LintScope(("a.h", "b.h"), (), True)

            def run() -> tuple[dict, list[str]]:
                get_working_tree_key.cache_clear()   # 한 번의 린트는 프로세스 하나다 — 실행 사이에 바뀐 글을 보게 한다
                get_dirty_files.cache_clear()
                read_checkout_changes.cache_clear()
                clear_read_cache()
                with mock.patch.object(lint_rule, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint_rule, "read_text", wraps=lint_rule.read_text) as read:
                    found, _ = inspect_files(root, {rule: scope})
                return found, sorted(Path(call.args[0]).name for call in read.call_args_list)

            self.assertEqual(run(), ({"cached": {"a.h": 2}}, ["a.h", "b.h"]))
            self.assertEqual(run(), ({"cached": {"a.h": 2}}, []))   # 결과 없는 b.h 도 다시 읽지 않는다
            (root / "b.h").write_text("bad\n", encoding="utf-8")
            self.assertEqual(run(), ({"cached": {"a.h": 2, "b.h": 1}}, ["b.h"]))
            CachedRule.result_version = "v2"   # 규칙 코드 · 표가 바뀌었다
            self.assertEqual(run(), ({"cached": {"a.h": 2, "b.h": 1}}, ["a.h", "b.h"]))
            with mock.patch.object(lint_rule, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint_rule, "read_text", wraps=lint_rule.read_text) as read:
                self.assertEqual(inspect_files(root, {rule: LintScope(("a.h",), (), False)})[0], {"cached": {"a.h": 2}})
            self.assertEqual(read.call_count, 1)   # 커밋 훅 범위는 캐시를 쓰지 않는다

    def test_remembered_result_depends_on_scope_and_version(self) -> None:
        """기억은 커밋 훅 범위만 쓴다. 저장소 전체 실행과 기억을 끈 범위는 늘 다시 내고, 규칙의 판이 바뀌면 버린다."""

        class RememberRule(WordRule):
            id = "remember"
            result_version = "v1"

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git(["init", "-q"], cwd=root)
            rule = RememberRule(root)
            hook_scope = LintScope(("a.h",), (), False)

            def remember(scope: LintScope, answer: str) -> list[str]:
                return rule.remember(scope, "", (7,), lambda: [answer])

            self.assertEqual(remember(hook_scope, "처음"), ["처음"])
            self.assertEqual(remember(hook_scope, "둘째"), ["처음"])
            self.assertEqual(remember(LintScope(("a.h",), (), True), "전체"), ["전체"])
            self.assertEqual(remember(LintScope(("a.h",), (), False, remembers=False), "끔"), ["끔"])
            RememberRule.result_version = "v2"
            self.assertEqual(remember(hook_scope, "새 판"), ["새 판"])

    def test_discovered_rules_own_every_table(self) -> None:
        map_rule = find_rules(PROJECT_ROOT)
        self.assertGreater(len(map_rule), 0)
        self.assertEqual(find_orphan_tables(PROJECT_ROOT), [])

    def test_rule_modules_are_read_by_type_not_by_text(self) -> None:
        """`class X(lint_rule.LintRule):` 처럼 글 모양이 달라도 규칙이고, 한 모듈의 규칙 둘을 모두 모은다. 규칙이 없는 모듈(도우미)과 가져다 쓴 규칙 클래스는 세지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            package = Path(folder) / "probe_rules"
            package.mkdir()
            (package / "aliased.py").write_text(
                "from lint import lint_rule\n\nclass AliasedRule(lint_rule.LintRule):\n    id, group, blocks, why_not_type = 'aliased', '모양', 'x', 'y'\n"
                "\nclass SecondRule(AliasedRule):\n    id = 'second'\n", encoding="utf-8")
            (package / "helper.py").write_text("from lint.lint_rule import LintRule\n\ndef helper() -> int:\n    return 1\n", encoding="utf-8")
            sys.path.insert(0, folder)
            try:
                self.assertEqual([rule_class.__name__ for rule_class in import_rule_classes(["probe_rules.aliased", "probe_rules.helper"])],
                                 ["AliasedRule", "SecondRule"])
            finally:
                sys.path.remove(folder)
                for name in [name for name in sys.modules if name.startswith("probe_rules")]:
                    del sys.modules[name]

    def test_helper_users_are_counted_by_module(self) -> None:
        """한 모듈의 규칙 둘이 쓰는 도우미는 그 모듈의 것이다(1) — 고치면 저장소 전체를 다시 본다."""
        with mock.patch.object(LintRule, "__subclasses__", return_value=[WordRule, LongRule]), mock.patch.object(lint_rule, "list_imported_module_files", return_value=("helper.py",)):
            self.assertEqual(lint_rule.count_module_users.__wrapped__()["helper.py"], 1)

    def test_shared_module_part_used_by_one_rule_widens_one_rule(self) -> None:
        """여러 규칙이 import 하는 모듈에서 한 규칙만 쓰는 정의를 고치면 그 규칙이 저장소 전체를 보고, 함께 쓰는 정의면 아무도 넓히지 않는다."""
        map_rule = find_rules(PROJECT_ROOT)
        # 이 파일의 표본 규칙(`WordRule`)은 빼고 센다. 이 파일은 `lint.lint` 를 import 해 그것이 거쳐 쓰는 정의가 모두 한 번 더 세어진다.
        with mock.patch.object(LintRule, "__subclasses__", return_value=[type(rule) for rule in map_rule.values()]):
            counter = lint_rule.count_definition_users.__wrapped__()
        for path, name, list_expected in (("Scripts/common/cpp_text.py", "find_function_spans", []), ("Scripts/common/cpp_text.py", "find_gap_list", ["cpp-style"]),
                                          ("Scripts/common/content_layout.py", "find_scenario_uses", ["feature-refs"]), ("Scripts/common/config_file.py", "wrap_long_line", ["check-content"]),
                                          ("Scripts/common/cpp_text.py", "strip_comments_and_strings", [])):
            with self.subTest(path=path, name=name), mock.patch.object(lint_rule, "find_changed_definitions", return_value=frozenset({name})), \
                    mock.patch.object(lint_rule, "count_definition_users", return_value=counter):
                self.assertIn((path, name), counter)
                self.assertEqual([rule.id for rule in map_rule.values() if rule.touches_own_code(LintScope((path,), (), False))], list_expected)

    def test_changed_definitions_ignore_comments(self) -> None:
        old = "from common import cpp_text\nLIMIT = 1\ndef _inner() -> int:\n    return LIMIT\ndef outer() -> int:\n    return _inner() + cpp_text.strip_code(1)\nprint(LIMIT)\n"
        definitions = lint_rule.read_definitions("common.probe", old)
        self.assertEqual(definitions["_inner"].set_reference, {("common.probe", "LIMIT"), ("common.probe", "int")})
        self.assertEqual(definitions["outer"].set_reference, {("common.probe", "_inner"), ("common.probe", "int"), ("common.probe", "cpp_text"), ("common.cpp_text", "strip_code")})
        self.assertIn(("common.probe", "LIMIT"), definitions[""].set_reference)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "Scripts" / "common" / "probe.py"
            path.parent.mkdir(parents=True)
            path.write_text(old.replace("return LIMIT", "return LIMIT + 1").replace("LIMIT = 1", "LIMIT = 1   # 까닭"), encoding="utf-8")
            with mock.patch.object(lint_rule, "read_parent_texts", return_value=[old]):
                self.assertEqual(lint_rule.find_changed_definitions.__wrapped__(Path(folder), "Scripts/common/probe.py"), {"_inner"})
            with mock.patch.object(lint_rule, "read_parent_texts", return_value=[None]):
                self.assertEqual(lint_rule.find_changed_definitions.__wrapped__(Path(folder), "Scripts/common/probe.py"), {"", "cpp_text", "LIMIT", "_inner", "outer"})

    def test_rule_module_in_a_nested_folder_stops(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(lint_rule, "RULES_FOLDER", Path(folder)):
            (Path(folder) / "nested").mkdir()
            (Path(folder) / "nested" / "lost.py").write_text("", encoding="utf-8")
            with self.assertRaisesRegex(SystemExit, "nested/lost.py"):
                find_rules.__wrapped__(PROJECT_ROOT)

    def test_declared_file_selection(self) -> None:
        class DeclaredRule(WordRule):
            id = "declared"
            selects = LintRule.selects   # 선언 칸만 쓰는 기본 고르기
            roots = ("Source/",)
            suffixes = (".h", ".cpp")
            skip_parts = frozenset({"ThirdParty"})
            skip_roots = ("Test/Framework/",)

        rule = DeclaredRule(PROJECT_ROOT)
        self.assertEqual([path for path in ("Source/A/x.h", "Source/A/x.inl", "Content/x.h", "Source/ThirdParty/x.h", "Test/Framework/T.h")
                          if rule.selects(path)], ["Source/A/x.h"])
        self.assertFalse(LintRule.selects(WordRule(PROJECT_ROOT), "Source/a.h"))   # 선언 칸이 비면 고르지 않는다

    def test_every_rule_passes_its_self_check(self) -> None:
        for rule in find_rules(PROJECT_ROOT).values():
            with self.subTest(rule=rule.id):
                rule.self_check()


# ------------------------------------------------------------------------------
# 린트 규칙별 시간 줄(`lint.format_rule_times`) — `--all` 은 느린 다섯과 합, 커밋 훅은 예산을 넘은 규칙만 경고.
# ------------------------------------------------------------------------------
class RuleTimesTest(unittest.TestCase):
    TIMES = [(0.01, "a"), (0.30, "b"), (0.02, "c"), (0.06, "d"), (0.5, "e"), (0.04, "f"), (0.2, "g")]

    def test_whole_repo_lists_the_slowest_five_and_the_sum(self) -> None:
        line = format_rule_times(self.TIMES, True, 0.05)
        self.assertEqual(line, "[lint-time] 느린 규칙: e 0.50s · b 0.30s · g 0.20s · d 0.06s · f 0.04s (합 1.1s)")

    def test_commit_hook_lists_only_rules_over_the_budget(self) -> None:
        self.assertEqual(format_rule_times(self.TIMES, False, 0.05), "[lint-time] 경고: 규칙 하나가 50 ms 를 넘었다 — e 500 ms · b 300 ms · g 200 ms · d 60 ms")
        self.assertIsNone(format_rule_times([(0.01, "a")], False, 0.05))

    def test_budget_is_read_from_config(self) -> None:
        self.assertGreater(read_hook_budget_seconds(get_project_root()), 0.0)


# ------------------------------------------------------------------------------
# 커밋 훅 읽기 한도(`lint.find_read_bound_problems`)가 세는 git 블롭 읽기 — `cat-file --batch` 표준 입력의 `<판>:<경로>` 줄과 `show <판>:<경로>`.
# 판정을 기억하는 규칙(`LintRule.remember`)의 읽기와 판정이 사실 저장(`repo_index.FactsStore`)에 달라고 한 줄도 센다.
# ------------------------------------------------------------------------------
class OutsideReadRule(LintRule):
    """기억하는 판정 안에서 스테이지 밖 파일을 읽는다."""
    id, group, blocks, why_not_type = "outside-read", "모양", "x", "y"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        return self.remember(scope, "", (), lambda: [(self.root / "docs/other.md").read_text(encoding="utf-8")][:0])


class FactsReadRule(LintRule):
    """요약 대신 @p list_want 의 사실을 읽는다."""
    id, group, blocks, why_not_type = "facts-read", "모양", "x", "y"
    list_want: tuple[str, ...] = ()

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        open_facts(self.root, self.id, [], ["Source/a.h", "docs/other.md"], lambda _, text: text, want=self.list_want)
        return []


class FactsFoldRule(LintRule):
    """@p list_file 의 사실을 요약으로만 읽는다."""
    id, group, blocks, why_not_type = "facts-fold", "모양", "x", "y"
    list_file: tuple[str, ...] = ()

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        open_facts(self.root, self.id, [], self.list_file, lambda _, text: text.split(), contribute=lambda _, list_word: list_word)
        return []


class PureRule(LintRule):
    """기억하는 판정이 아무것도 읽지 않는다 — 몇 번 돌았는지 센다."""
    id, group, blocks, why_not_type = "pure", "모양", "x", "y"
    run_count = 0

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        def evaluate_once() -> list[str]:
            self.run_count += 1
            return []
        return self.remember(scope, "", (), evaluate_once)


class CachedReadRule(LintRule):
    """범위의 파일을 먼저 읽고(캐시에 남는다), 기억하는 판정은 늘 Source/a.h 를 캐시를 거쳐 읽는다."""
    id, group, blocks, why_not_type = "cached-read", "모양", "x", "y"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        for path in scope.list_file:
            read_text(self.root / path)
        return self.remember(scope, "", (), lambda: [read_text(self.root / "Source/a.h")][:0])


class ReadBoundRepeatTest(unittest.TestCase):
    def find_problems(self, rule_class: type[LintRule]) -> tuple[LintRule, list[Problem]]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            list_probe = ["Source/a.h", "Source/b.h", "Source/c.h"]
            for name in list_probe:
                write_fixture_file(root / name, "1\n")
            rule = rule_class(root)
            with mock.patch.object(lint, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint, "list_probe_files", return_value=list_probe):
                return rule, find_read_bound_problems(root)

    def test_evaluation_without_reads_runs_once_for_all_probes(self) -> None:
        """저장소 전체 판정을 견본마다 되풀이하지 않는다 — 데우기 한 번과 첫 견본 한 번."""
        rule, list_problem = self.find_problems(PureRule)
        self.assertEqual((rule.run_count, list_problem), (2, []))

    def test_reading_evaluation_is_counted_for_every_probe(self) -> None:
        """첫 견본에서는 캐시에서 받아 열지 않아도, 다른 견본에서는 스테이지 밖 파일을 읽는 것이다."""
        _, list_problem = self.find_problems(CachedReadRule)
        self.assertEqual([problem.message.split("'")[1] for problem in list_problem], ["Source/b.h", "Source/c.h"], list_problem)


class BlobReadsTest(unittest.TestCase):
    def test_batch_input_lines_are_reads(self) -> None:
        self.assertEqual(list_blob_reads(["C:/Git/git.exe", "cat-file", "--batch"], b":Content/a.xml\nHEAD:Content/b.xml\n"),
                         [("", "Content/a.xml"), ("HEAD", "Content/b.xml")])

    def test_batch_check_and_other_commands_read_nothing(self) -> None:
        self.assertEqual(list_blob_reads(["git", "cat-file", "--batch-check"], b"HEAD:Content/a.xml\n"), [])
        self.assertEqual(list_blob_reads(["git", "ls-files", "-z"], None), [])
        self.assertEqual(list_blob_reads(["clang-format", "show"], None), [])

    def test_show_names_its_blob(self) -> None:
        self.assertEqual(list_blob_reads(["git", "show", "--no-patch", "HEAD:Scripts/lint/lint_rule.py"], None), [("HEAD", "Scripts/lint/lint_rule.py")])

    def test_remembered_result_does_not_hide_reads(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            for name in ("Source/a.h", "docs/other.md"):
                write_fixture_file(root / name, "1\n")
            rule = OutsideReadRule(root)
            rule.evaluate(LintScope(("Source/a.h",), (), False), {})   # 앞선 커밋 훅이 남긴 기억
            with mock.patch.object(lint, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint, "list_probe_files", return_value=["Source/a.h"]):
                list_problem = find_read_bound_problems(root)
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("docs/other.md", list_problem[0].message)

    def test_facts_rows_are_bounded(self) -> None:
        """사실 저장은 `open` 을 거치지 않으니 달라고 한 줄을 센다. 스테이지 파일(이나 그 짝) 하나까지다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            for name in ("Source/a.h", "docs/other.md"):
                write_fixture_file(root / name, "1\n")
            rule = FactsReadRule(root)
            for list_want, count in ((("Source/a.h",), 0), (("Source/a.h", "docs/other.md"), 1)):
                rule.list_want = list_want
                with mock.patch.object(lint, "find_rules", return_value={rule.id: rule}), mock.patch.object(lint, "list_probe_files", return_value=["Source/a.h"]):
                    list_problem = find_read_bound_problems(root)
                self.assertEqual(len(list_problem), count, list_problem)
        self.assertIn("2 줄", list_problem[0].message)

    def test_catch_up_reads_are_not_counted(self) -> None:
        """
        새 워크트리의 식은 색인 — 저장에는 메인 폴더의 트리 줄뿐이고, 다른 프로세스가 쓰는 중이라 데우기의 쓰기가 남지 않는다. 탐침마다 그 줄과의 차이를 읽지만
        판정이 달라고 한 줄이 아니라 세지 않는다. 세면 저장의 상태에 따라 한 번 지고 다음 실행에 통과한다.
        """
        with tempfile.TemporaryDirectory() as folder:
            main, tree = Path(folder) / "main", Path(folder) / "tree"
            main.mkdir()
            run_fixture_git(main, "init", "-q")
            list_file = ("Source/a.h", "docs/other.md", "docs/more.md")
            for name in list_file:
                write_fixture_file(main / name, "1\n")
            run_fixture_git(main, "add", "-A")
            run_fixture_git(main, "commit", "-q", "-m", "t")
            run_fixture_git(main, "worktree", "add", "-q", str(tree))
            for name in list_file[1:]:
                write_fixture_file(tree / name, "2\n")
            for root in (main, tree):
                rule = FactsFoldRule(root)
                rule.list_file = list_file
                if root == main:
                    rule.evaluate(LintScope(list_file, (), False), {})   # 메인 폴더가 남긴 트리 줄
            with mock.patch.object(FactsStore, "_run_write", return_value=False), mock.patch.object(lint, "find_rules", return_value={rule.id: rule}), \
                    mock.patch.object(lint, "list_probe_files", return_value=["Source/a.h"]):
                list_problem = find_read_bound_problems(tree)
        self.assertEqual(list_problem, [])


# ------------------------------------------------------------------------------
# 린트 표 형식(`lint.lint_rule`) 회귀 검사 — 경로 짓기, 머리 칸 · 키 모양, 사유 예외 표(까닭 빈 줄 · 낡은 줄 · 쓴 키 기록), 래칫 기준선(늘면 실패 · 줄면 낮춤 · 받기 · 한 줄 쓰기).
# 규칙 모듈마다 손으로 짜던 표 검사를 여기 하나로 모았다 — 규칙 모듈의 자체 검사는 판정만 본다.
# ------------------------------------------------------------------------------
HEAD = {"_comment": "테스트 표"}


class TablePathTest(unittest.TestCase):
    def test_rule_id_becomes_pascal_case(self) -> None:
        self.assertEqual("Scripts/lint/tables/CodePatterns.json", get_table_path("code-patterns"))
        self.assertEqual("Scripts/lint/tables/DevMacrosBaseline.json", get_table_path("dev-macros", "Baseline"))
        self.assertEqual("Scripts/lint/tables/NamingWordsBannedNames.json", get_table_path("naming-words", "BannedNames"))


class HeadTest(unittest.TestCase):
    def test_comment_is_required(self) -> None:
        with self.assertRaises(ConfigError):
            require_table_head("x.json", {"_items": {}})
        with self.assertRaises(ConfigError):
            require_table_head("x.json", {"_comment": " ", "_items": {}})

    def test_keys_are_underscore_camel_case(self) -> None:
        require_table_head("x.json", {"_comment": "c", "_devCommands": {}, "_logIDs": {}})
        for bad in ("items", "_Items", "_dev_commands", "_description2x-"):
            with self.assertRaises(ConfigError, msg=bad):
                require_table_head("x.json", {"_comment": "c", bad: {}})

    def test_every_lint_table_in_repo_has_the_head(self) -> None:
        root = get_project_root()
        list_table = sorted((root / TABLE_FOLDER).glob("*.json"))
        self.assertTrue(list_table)
        for path in list_table:
            read_table(root, path.relative_to(root).as_posix())

class ExceptionTableTest(unittest.TestCase):
    def make(self, **sections: dict) -> ExceptionTable:
        return ExceptionTable("x.json", {**HEAD, **sections}, tuple(sections))

    def test_missing_section_stops(self) -> None:
        with self.assertRaises(ValueError):
            ExceptionTable("x.json", HEAD, ("_owners",))

    def test_used_keys_are_not_stale(self) -> None:
        table = self.make(_owners={"Source/A": "까닭", "Source/B": "까닭"})
        self.assertTrue(table.allows("_owners", "Source/A"))
        self.assertFalse(table.allows("_owners", "Source/C"))
        problems = table.list_problems(whole_repo=True)
        self.assertEqual(1, len(problems))
        self.assertIn("낡은 예외 _owners 'Source/B'", problems[0].message)

    def test_stale_lines_need_the_whole_repo(self) -> None:
        table = self.make(_owners={"Source/A": "까닭"})
        self.assertEqual([], table.list_problems(whole_repo=False))

    def test_stale_check_covers_every_section(self) -> None:
        table = self.make(_owners={"Source/A": "까닭"}, _paths={"Source/": "까닭"})
        self.assertEqual(2, len(table.list_problems(whole_repo=True)))

    def test_empty_reason_is_a_problem_even_for_a_partial_run(self) -> None:
        table = self.make(_owners={"Source/A": " ", "Source/B": "까닭"}, _paths={"Source/C": ""})
        problems = table.list_problems(whole_repo=False)
        self.assertEqual(2, len(problems))
        self.assertTrue(all("까닭이 비었다" in line.message for line in problems))

    def test_prefix_keys_record_use(self) -> None:
        table = self.make(_paths={"Source/Editor/": "까닭", "Source/Programs/": "까닭"})
        self.assertTrue(table.allows_prefix("_paths", "Source/Editor/A.cpp"))
        self.assertFalse(table.allows_prefix("_paths", "Source/Engine/A.cpp"))
        self.assertEqual(["Source/Programs/"], [line.message.split("'")[1] for line in table.list_problems(whole_repo=True)])


class BaselineTest(unittest.TestCase):
    def make(self, files: dict) -> Baseline:
        return Baseline("x.json", {**HEAD, "_files": files})

    def compare(self, baseline: Baseline, actual: dict, list_path: list[str], map_old: dict | None = None) -> list[str]:
        return baseline.compare(actual, list_path, map_old or {}, ("float", "integer"), lambda category: f"{category} 를 옮긴다", "x")

    def test_ratchet(self) -> None:
        baseline = self.make({"Source/A.cpp": {"float": 2}, "Source/Old.cpp": {"integer": 1}})
        self.assertEqual([], self.compare(baseline, {"Source/A.cpp": {"float": 2}}, ["Source/A.cpp"]))
        self.assertIn("늘었다: float 를 옮긴다", self.compare(baseline, {"Source/A.cpp": {"float": 3}}, ["Source/A.cpp"])[0].message)
        self.assertIn("줄었다: `py -3 -m Scripts lint x --ratchet`", self.compare(baseline, {"Source/A.cpp": {"float": 1}}, ["Source/A.cpp"])[0].message)
        self.assertEqual(1, len(self.compare(baseline, {"Source/New.cpp": {"integer": 1}}, ["Source/New.cpp"])), "새 파일은 0 에서 시작한다")
        self.assertEqual([], self.compare(baseline, {"Source/Moved.cpp": {"integer": 1}}, ["Source/Moved.cpp"], {"Source/Moved.cpp": "Source/Old.cpp"}), "옮긴 파일은 옛 기준선을 잇는다")
        self.assertEqual([Problem("없는 파일의 기준선 — `--ratchet` 으로 지운다", "Source/Old.cpp")], baseline.list_missing({"Source/A.cpp"}))

    def test_lower_keeps_smaller_counts_and_drops_missing_files(self) -> None:
        baseline = self.make({"Source/A.cpp": {"float": 2, "integer": 1}, "Source/Gone.cpp": {"integer": 1}})
        baseline.lower({"Source/A.cpp": {"float": 3}}, {"Source/A.cpp"})
        self.assertEqual({"Source/A.cpp": {"float": 2}}, baseline.files)

    def test_write_keeps_the_comment_and_one_line_per_file(self) -> None:
        baseline = self.make({"Source/B.cpp": {"float": 1}, "Source/A.cpp": {"integer": 2}, "Source/Zero.cpp": {}})
        baseline.accept("Source/C.cpp", {"float": 4})
        text = baseline.dump()
        self.assertEqual({"_comment": "테스트 표", "_files": {"Source/A.cpp": {"integer": 2}, "Source/B.cpp": {"float": 1}, "Source/C.cpp": {"float": 4}}}, json.loads(text))
        self.assertEqual(['    "Source/A.cpp": {"integer": 2},', '    "Source/B.cpp": {"float": 1},', '    "Source/C.cpp": {"float": 4}'], text.splitlines()[3:6])
        with tempfile.TemporaryDirectory() as folder:
            baseline.path = "b.json"
            baseline.write(Path(folder))
            self.assertEqual(json.loads(text)["_files"], Baseline("b.json", read_table(Path(folder), "b.json")).files)

    def test_accept_resolves_relative_paths_from_the_project_root(self) -> None:
        """`--accept Source/<파일>.cpp` 는 지금 폴더가 저장소 뿌리가 아니어도 저장소 뿌리 기준이다."""
        with tempfile.TemporaryDirectory() as folder, tempfile.TemporaryDirectory() as elsewhere:
            root = Path(folder)
            (root / "Source").mkdir()
            (root / "Source" / "A.cpp").write_text("x\n", encoding="utf-8")
            baseline = self.make({})
            baseline.path = "b.json"
            with contextlib.chdir(elsewhere):
                baseline.update(root, {"Source/A.cpp": {"float": 3}}, ["Source/A.cpp"])
            self.assertEqual({"Source/A.cpp": {"float": 3}}, baseline.files)


if __name__ == "__main__":
    unittest.main()
