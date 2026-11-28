"""
import 줄 읽기(`lint.module_imports.extract_imports`) — AST 가 찾는 import 를 모두 찾는가(빠뜨리면 도우미를 고쳐도 색인 · 규칙 범위가 낡는다).

실행: python -X utf8 Scripts/lint/tests/test_module_imports.py. git 을 띄우지 않는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from lint.module_imports import SCRIPTS_DIR, extract_imports, extract_imports_ast  # noqa: E402


class ModuleImportsTest(unittest.TestCase):
    def test_forms(self) -> None:
        text = ("import os, json as j\nfrom common.git import (run_git,  # 주석\n    run_git_bytes)\nfrom .rel import x\n"
                "def f():\n    from lint.lint_scope import read_text\n")
        self.assertEqual(set(extract_imports(text)), set(extract_imports_ast(text)))

    def test_every_script_is_covered(self) -> None:
        # 글 안의 import 글(문서 문자열 · 박아 둔 스크립트)을 더 잡는 것은 된다 — Scripts 모듈이 아니면 버려지고, 맞아도 색인을 한 번 더 만들 뿐이다.
        for path in sorted(SCRIPTS_DIR.rglob("*.py")):
            text = path.read_text(encoding="utf-8")
            with self.subTest(path=path.relative_to(SCRIPTS_DIR).as_posix()):
                self.assertLessEqual(set(extract_imports_ast(text)), set(extract_imports(text)))


if __name__ == "__main__":
    unittest.main()
