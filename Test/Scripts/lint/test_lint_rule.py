"""
린트 규칙의 기반(`lint_rule.py`) 회귀 검사 — 파일마다 한 번만 읽고, 규칙마다의 범위를 지키며, 규칙 발견이 저장소의 표와 맞는다.

실행: python -X utf8 Test/Scripts/lint/test_lint_rule.py (CTest `Scripts.LintRule`). 규칙 둘을 임시 폴더에서 돌린다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, Mapping
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.git import run_git  # noqa: E402
from lint import lint_rule  # noqa: E402
from common.repo_index import LintScope, clear_read_cache, get_dirty_files, get_working_tree_key, read_checkout_changes  # noqa: E402
from lint.lint_rule import LintRule, SourceFile, find_orphan_tables, find_rules, import_rule_classes, inspect_files  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402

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
        for path, name, list_expected in (("Scripts/common/cpp_text.py", "find_function_spans", ["code-patterns"]), ("Scripts/common/cpp_text.py", "find_gap_list", ["cpp-style"]),
                                          ("Scripts/common/content_layout.py", "SCENARIO_WATCH_USE", ["feature-refs"]), ("Scripts/common/config_file.py", "wrap_long_line", ["assets"]),
                                          ("Scripts/common/cpp_text.py", "strip_comments_and_strings", [])):
            with self.subTest(path=path, name=name), mock.patch.object(lint_rule, "find_changed_definitions", return_value=frozenset({name})):
                self.assertIn((path, name), lint_rule.count_definition_users())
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


if __name__ == "__main__":
    unittest.main()
