"""
comment-refs 회귀 검사 — 주석의 백틱이 가리키는 이름 · 경로가 저장소에 없는 것을 잡고, 바깥 이름 · 자리표시는 건드리지 않는다.

실행: python -X utf8 Scripts/lint/tests/test_comment_refs.py (CTest `Scripts.CommentRefs`). 커밋 훅 범위의 테스트만 임시 저장소에서 git 을 띄운다.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import HOOK_GIT_ENVIRONMENT  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.project_constants import CONTENT_FOLDERS_FILE  # noqa: E402
from lint.index_cache import digest_file, get_dirty_files, get_working_tree_key  # noqa: E402
from lint.lint_scope import clear_read_cache, make_staged_scope  # noqa: E402
from lint.rules.comment_refs.comment_refs import CommentRefsRule, extract_facts, find_claim_lines, find_missing, fold_tokens  # noqa: E402

CODE = "class Widget { void draw(); int _count; }; enum class Mode { Fast };\nconstexpr int kLimit = 1;\n"
LIST_REPO = ["Source/Engine/Data/Widget.h", "Content/game/hub/dev/automation/testbed/a.scenario.xml", "Scripts/tool.py"]


def _missing_names(comment: str, path: str = "Source/Engine/Data/Widget.h") -> list[str]:
    facts = extract_facts(path, CODE + comment + "\n")
    return sorted(f"{owner}::{name}" if owner else name for _, _, owner, name in find_missing(set(fold_tokens(path, facts)), LIST_REPO))


class CommentRefsTest(unittest.TestCase):
    def test_gone_repository_names(self) -> None:
        comment = "// `_oldName` · `kGone` · `gv_gone` · `SW_GONE` · `Widget::paint` · `Mode::Slow` · `Engine/Gone/Widget.h`"
        self.assertEqual(_missing_names(comment), ["Engine/Gone/Widget.h", "Mode::Slow", "SW_GONE", "Widget::paint", "_oldName", "gv_gone", "kGone"])

    def test_existing_names_and_paths(self) -> None:
        comment = ("// `_count` · `kLimit` · `Widget::draw` · `Mode::Fast` · `Engine/Data` · `Engine/Data/Widget` · "
                   "`Source/Engine/Data/Widget.h:3` · `dev/game/automation/testbed/a.scenario.xml` · `Content/game/hub/dev/automation`")
        self.assertEqual(_missing_names(comment), [])

    def test_outside_names_and_placeholders(self) -> None:
        comment = ("// `vkCreateDevice` · `UWorld::Tick` · `std::move` · `PascalOnly` · `SW_GONE_*` · `_layer<N>Rule` · `gv_<이름>` · "
                   "`Source/<폴더>/<이름>.h` · `Widget::with<칸>`")
        self.assertEqual(_missing_names(comment), [])

    def test_keep_marker_and_code_strings(self) -> None:
        self.assertEqual(_missing_names("// 옛 `_oldName` keep-old-name"), [])
        self.assertEqual(_missing_names('const char* p = "_dataKey";\n// `_dataKey`'), [])

    def test_python_doc_is_a_comment(self) -> None:
        facts = extract_facts("Scripts/tool.py", 'def f():\n    """`_oldName` 을 읽는다."""\n')
        self.assertEqual([row[3] for row in find_missing(set(fold_tokens("Scripts/tool.py", facts)), LIST_REPO)], ["_oldName"])

    def test_every_line_of_a_missing_name_is_reported(self) -> None:
        """줄은 요약이 아니라 사실에서 찾는다. 같은 이름을 여러 줄이 가리키면 줄마다 낸다."""
        path = "Source/Engine/Data/Widget.h"
        facts = extract_facts(path, "// `_oldName` `_oldName`\n\n// `kGone`\n// `_oldName`\n")
        list_missing = find_missing(set(fold_tokens(path, facts)), LIST_REPO)
        self.assertEqual([(line, name) for _, line, _, _, name in find_claim_lines(list_missing, {path: facts})], [(1, "_oldName"), (3, "kGone"), (4, "_oldName")])

    def test_paths_match_only_at_segment_borders(self) -> None:
        """마디 중간에서 끊은 경로 · 줄기 뒤에 더 붙인 경로 · 확장자만 다른 파일은 없는 것이다. 폴더 · 줄기 · 꼬리는 있는 것이다."""
        comment = "// `Engine/Dat` · `ngine/Data` · `Engine/Data/Widget.cpp` · `Engine/Data/Widget.h/more` · `Source/Engine/Data/Widge`"
        self.assertEqual(_missing_names(comment), ["Engine/Dat", "Engine/Data/Widget.cpp", "Engine/Data/Widget.h/more", "Source/Engine/Data/Widge"])   # `ngine/Data` 는 뿌리 이름이 아니라 판정하지 않는다
        self.assertEqual(_missing_names("// `Source/Engine` · `Source/Engine/Data/Widget` · `Engine/Data/Widget.h` · `Scripts/tool`"), [])


class CommitHookTest(unittest.TestCase):
    """커밋 훅은 판정을 기억한다(`LintRule.remember`). 기억의 열쇠에 없는 입력이 바뀌어도 낡은 답을 내지 않는다."""

    def count_problems(self, root: Path, map_text: dict[str, str]) -> int:
        """@p map_text 를 써서 스테이지하고 커밋 훅 범위로 판정한 수. 한 번의 린트는 프로세스 하나라 작업 트리 캐시를 비운다."""
        for name, text in map_text.items():
            write_fixture_file(root / name, text)
        run_fixture_git(root, "add", ".")
        for cached in (get_working_tree_key, get_dirty_files):
            cached.cache_clear()
        clear_read_cache()
        return len(CommentRefsRule(root).evaluate(make_staged_scope(root), {}))

    def test_ignore_list_is_read_again_every_time(self) -> None:
        """낱말 · 가리킴 · 파일 목록이 그대로인 커밋이 `.gitignore` 만 바꿔도 판정이 따라간다."""
        header = "// `Config/Local.json`\n"
        ignored, shown = "build/\nConfig/Local.json\n", "build/\n"   # 사실 캐시(`build/`)는 저장소 파일이 아니다
        for first, second in ((ignored, shown), (shown, ignored)):
            with self.subTest(first=first), tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
                root = Path(folder)
                run_fixture_git(root, "init", "-q", "-b", "main")
                self.assertEqual(self.count_problems(root, {".gitignore": first, "Source/a.h": header}), int("Local" not in first))
                run_fixture_git(root, "commit", "-qm", "base")
                self.assertEqual(self.count_problems(root, {".gitignore": second, "Source/a.h": header + "\n"}), int("Local" not in second))

    def test_moved_line_is_reported_at_its_new_place(self) -> None:
        """줄만 밀린 커밋은 판정을 다시 내지 않지만(요약 지문이 그대로) 줄 번호는 지금 것이다."""
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            run_fixture_git(root, "init", "-q", "-b", "main")
            for text, line in (("// `kGone`\n", 1), ("\n\n// `kGone`\n", 3)):
                for name, content in {".gitignore": "build/\n", "Source/a.h": text}.items():
                    write_fixture_file(root / name, content)
                run_fixture_git(root, "add", ".")
                for cached in (get_working_tree_key, get_dirty_files):
                    cached.cache_clear()
                clear_read_cache()
                list_problem = CommentRefsRule(root).evaluate(make_staged_scope(root), {})
                self.assertEqual([problem.split(": ")[0] for problem in list_problem], [f"Source/a.h:{line}"])

    def test_content_layout_is_part_of_the_result_version(self) -> None:
        """에셋 id 를 내는 배치 표가 바뀌면 기억한 판정을 버린다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            list_version = []
            for text in ("{}", "{ }"):
                write_fixture_file(root / CONTENT_FOLDERS_FILE, text)
                digest_file.cache_clear()
                list_version.append(CommentRefsRule(root).result_version)
        self.assertNotEqual(*list_version)


if __name__ == "__main__":
    unittest.main()
