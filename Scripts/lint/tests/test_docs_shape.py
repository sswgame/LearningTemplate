"""
docs-shape 의 문서 가리킴 검사 — 마크다운 링크 · 절 앵커, 백틱 경로, NEXT 절 가리킴, 건너뛸 꼴.

실행: python -X utf8 Scripts/lint/tests/test_docs_shape.py. 저장소를 읽지 않는다(커밋 훅 사례는 저장소 목록 · 문서 읽기가 가짜다).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from lint.lint_scope import LintScope  # noqa: E402
from lint.rules.docs_shape import docs_shape  # noqa: E402
from lint.rules.docs_shape.docs_shape import DocsShapeRule, exists_in, find_index_problems, find_reference_problems, scan_document  # noqa: E402

ROOTS = ("Source/", "Scripts/", "Config/", "docs/", ".claude/")
SKIPS = ("[*?<>{}$]", "\\.\\.\\.|…")
REPO = sorted(["docs/NEXT.md", "docs/agents/Testing.md", "Scripts/lint/lint.py", "Source/Engine/Core/A.h"])
MAP_HEADING = {"docs/NEXT.md": ["할 일", "2. 결함 수정", "사용자에게 받을 것"], "docs/agents/Testing.md": ["Rules"]}


def _problems(text: str, path: str = "docs/agents/Testing.md") -> list[str]:
    return find_reference_problems(path, scan_document(path, text, ROOTS)[0], REPO, lambda target: MAP_HEADING.get(target, []), SKIPS)


class DocLinkTest(unittest.TestCase):
    def test_live_references_pass(self) -> None:
        text = ("[NEXT](../NEXT.md#2-결함-수정) [위](#rules) [폴더](../agents/) `Scripts/lint/lint.py:12` `py -3 Scripts/lint/lint.py --all`\n"
                "`Source/Engine/` [NEXT](../NEXT.md) \"결함 수정\" NEXT 의 사용자에게 받을 것 절 [웹](https://example.com/x.md)\n")
        self.assertEqual(_problems(text), [])

    def test_missing_file_anchor_and_next_section_are_reported(self) -> None:
        list_problem = _problems("[a](../Gone.md) `Scripts/gone.py`\n[b](../NEXT.md#없는-절) [NEXT](../NEXT.md) \"지킬 결정\" NEXT 의 리소스 절\n")
        self.assertEqual(len(list_problem), 5, list_problem)
        self.assertTrue(list_problem[0].startswith("docs/agents/Testing.md:1: `docs/Gone.md`"))
        self.assertIn("`Scripts/gone.py`", list_problem[1])
        self.assertIn("docs/NEXT.md#없는-절", list_problem[2])
        self.assertIn("\"지킬 결정\"", list_problem[3])
        self.assertIn("\"리소스\"", list_problem[4])

    def test_globs_placeholders_and_code_blocks_are_skipped(self) -> None:
        text = "`Source/*/Tests/` `Scripts/<이름>.py` `Config/.../x.json` `docs/{a,b}.md`\n```\n`Scripts/gone.py` [x](gone.md)\n```\n"
        self.assertEqual(_problems(text), [])

    def test_folder_and_prefix_lookup(self) -> None:
        self.assertTrue(exists_in(REPO, "docs/agents"))
        self.assertTrue(exists_in(REPO, "docs/agents/"))
        self.assertFalse(exists_in(REPO, "docs/agent"))   # 앞머리만 같은 이름은 폴더가 아니다
        self.assertFalse(exists_in(REPO, "Source/Engine/Core/A"))

    def test_rule_document_section_references(self) -> None:
        """규칙 문서의 절 가리킴(`Testing "절"` · `[Testing](Testing.md) 의 "절"`)은 그 절이 있어야 한다. 규칙 문서가 아닌 낱말 뒤 따옴표는 보지 않는다."""
        self.assertEqual(_problems("[Testing](Testing.md) \"Rules\" Testing.md 의 \"Rul\" `Platform\": [ \"x\"`\n"), [])
        list_problem = _problems("[Testing](Testing.md) \"없는 절\"\n")
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("\"없는 절\"", list_problem[0])

    def test_index_lists_every_rule_document(self) -> None:
        index = scan_document("AGENTS.md", "| a | [Testing](docs/agents/Testing.md) |\n", ROOTS)[0]
        self.assertEqual(find_index_problems("AGENTS.md", index, REPO, "docs/agents/"), [])
        list_problem = find_index_problems("AGENTS.md", index, sorted(REPO + ["docs/agents/New.md"]), "docs/agents/")
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("docs/agents/New.md", list_problem[0])

    def test_heading_list_skips_code_blocks(self) -> None:
        self.assertEqual(scan_document("a.md", "# 하나\n```\n# 주석\n```\n## 둘 ##\n", ROOTS)[1], ["하나", "둘"])

    def test_commit_hook_checks_unchanged_documents_for_the_change(self) -> None:
        """커밋이 파일을 지우거나 문서 절 이름을 바꾸면, 스테이지 밖 문서의 그 가리킴도 커밋 훅이 본다(다른 가리킴 · 다른 문서는 보지 않는다)."""
        map_text = {"docs/agents/Testing.md": "`Scripts/gone.py` `Scripts/old.py` [NEXT](../NEXT.md) \"결함 수정\"\n", "docs/Other.md": "`Scripts/lint/lint.py`\n"}
        rule = DocsShapeRule(Path("."))
        rule.__dict__["table"] = {"_links": {"roots": list(ROOTS), "skip": list(SKIPS), "index": {"document": "AGENTS.md", "folder": "docs/agents/"}}, "_shapes": {}}
        repo = sorted(["docs/NEXT.md", "docs/agents/Testing.md", "docs/Other.md", "Scripts/lint/lint.py"])
        with mock.patch.object(docs_shape, "list_repo_files", return_value=repo), \
                mock.patch.object(docs_shape, "read_text", side_effect=lambda path: map_text.get(Path(path).as_posix().removeprefix("./"))):
            list_problem = rule.evaluate(LintScope((), ("Scripts/gone.py",), False), {})
            self.assertEqual(len(list_problem), 1, list_problem)
            self.assertIn("`Scripts/gone.py`", list_problem[0])
            renamed = {"docs/NEXT.md": {"references": [], "heading": ["할 일"], "shapes": []}}
            list_problem = rule.evaluate(LintScope(("docs/NEXT.md",), (), False), renamed)
            self.assertEqual(len(list_problem), 1, list_problem)
            self.assertIn("\"결함 수정\"", list_problem[0])


if __name__ == "__main__":
    unittest.main()
