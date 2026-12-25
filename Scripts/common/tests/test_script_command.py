"""
명령 표(`common/script_command.py` 의 `COMMANDS`) 회귀 검사 — 저장소의 `Command` 하위 클래스와 표의 줄이 하나씩 맞고, 모르는 이름은 멈춘다.

실행: python -X utf8 Scripts/common/tests/test_script_command.py (CTest `Scripts.ScriptCommand`).
"""

from __future__ import annotations

import ast
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import script_command as command  # noqa: E402

SCRIPTS_DIR = Path(__file__).resolve().parents[2]


def _list_command_classes(text: str) -> list[str]:
    """글 하나가 정의한 `Command` 하위 클래스의 이름 칸(`name`). 이름 리터럴이 없으면 빈 글."""
    return [next((statement.value.value for statement in node.body if isinstance(statement, ast.Assign) and isinstance(statement.value, ast.Constant)
                  and [target.id for target in statement.targets if isinstance(target, ast.Name)] == ["name"]), "")
            for node in ast.parse(text).body
            if isinstance(node, ast.ClassDef) and any((base.id if isinstance(base, ast.Name) else getattr(base, "attr", "")) == "Command" for base in node.bases)]


class CommandTableTest(unittest.TestCase):
    def test_every_command_class_has_one_table_row(self) -> None:
        list_found = sorted((name, ".".join(path.relative_to(SCRIPTS_DIR).with_suffix("").parts))
                            for path in SCRIPTS_DIR.rglob("*.py") if "tests" not in path.relative_to(SCRIPTS_DIR).parts
                            for name in _list_command_classes(path.read_text(encoding="utf-8")))
        self.assertEqual(list_found, sorted((name, entry.module) for name, entry in command.COMMANDS.items()))

    def test_command_classes_are_read_by_base(self) -> None:
        self.assertEqual(_list_command_classes('class A(Command):\n    name = "a"\nclass B(script_command.Command):\n    pass\nclass C(Other):\n    name = "c"\n'), ["a", ""])

    def test_unknown_name_stops(self) -> None:
        with self.assertRaises(command.CommandError):
            command.run_command("no-such-command", [])

    def test_command_error_is_one_line_and_a_violation(self) -> None:
        class FailCommand(command.Command):
            name = "fail"

            def run(self, context: command.ScriptContext, args: object) -> int:
                raise command.CommandError("까닭")

        with mock.patch.dict(command.COMMANDS, {"fail": command.CommandEntry(__name__, "진다")}):
            self.assertEqual(FailCommand.main([]), command.ExitCode.FAILURE)


if __name__ == "__main__":
    unittest.main()
