"""
comment-refs 회귀 검사 — 주석의 백틱이 가리키는 이름 · 경로가 저장소에 없는 것을 잡고, 바깥 이름 · 자리표시는 건드리지 않는다.

실행: python -X utf8 Scripts/lint/tests/test_comment_refs.py (CTest `Scripts.CommentRefs`). 저장소를 읽지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from lint.rules.comment_refs.comment_refs import extract_facts, find_missing, fold_tokens  # noqa: E402

CODE = "class Widget { void draw(); int _count; }; enum class Mode { Fast };\nconstexpr int kLimit = 1;\n"
LIST_REPO = ["Source/Engine/Data/Widget.h", "Content/game/hub/dev/automation/testbed/a.scenario.xml", "Scripts/tool.py"]


def _missing_names(comment: str, path: str = "Source/Engine/Data/Widget.h") -> list[str]:
    facts = extract_facts(path, CODE + comment + "\n")
    return sorted(f"{owner}::{name}" if owner else name for _, _, _, owner, name in find_missing(fold_tokens(path, facts), LIST_REPO))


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
        self.assertEqual([row[4] for row in find_missing(fold_tokens("Scripts/tool.py", facts), LIST_REPO)], ["_oldName"])


if __name__ == "__main__":
    unittest.main()
