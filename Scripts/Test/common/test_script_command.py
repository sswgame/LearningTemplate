"""
명령 표와 cmake 입구(`common/script_command.py`)의 회귀 검사.

실행: python -X utf8 Scripts/Test/common/test_script_command.py (CTest `Scripts.ScriptCommand`). cmake 를 띄우지 않는다.
"""

from __future__ import annotations

import ast
import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import script_command as command  # noqa: E402
from common.project_constants import ALL_PRESETS, CMAKE_PRESETS_FILE, RELEASE_PRESET, WINDOWS_RELEASE_SERVER_PRESET, WINDOWS_SHIPPING_CLIENT_PRESET, WINDOWS_SHIPPING_SERVER_PRESET  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ProcessResult  # noqa: E402
from common.script_command import CommandError, find_preset_argument, read_preset_names, read_preset_variables, require_preset, require_preset_build, run_cmake  # noqa: E402


# 명령 표(`common/script_command.py` 의 `COMMANDS`) 회귀 검사 — 저장소의 `Command` 하위 클래스와 표의 줄이 하나씩 맞고, 모르는 이름은 멈춘다.
SCRIPTS_DIR = Path(__file__).resolve().parents[3] / "Scripts"


def _list_command_classes(text: str) -> list[str]:
    """글 하나가 정의한 `Command` 하위 클래스의 이름 칸(`name`). 이름 리터럴이 없으면 빈 글."""
    return [next((statement.value.value for statement in node.body if isinstance(statement, ast.Assign) and isinstance(statement.value, ast.Constant)
                  and [target.id for target in statement.targets if isinstance(target, ast.Name)] == ["name"]), "")
            for node in ast.parse(text).body
            if isinstance(node, ast.ClassDef) and any((base.id if isinstance(base, ast.Name) else getattr(base, "attr", "")) == "Command" for base in node.bases)]


class CommandTableTest(unittest.TestCase):
    def test_every_command_class_has_one_table_row(self) -> None:
        list_found = sorted((name, ".".join(path.relative_to(SCRIPTS_DIR).with_suffix("").parts))
                            for path in SCRIPTS_DIR.rglob("*.py") if "Test" not in path.relative_to(SCRIPTS_DIR).parts
                            for name in _list_command_classes(path.read_text(encoding="utf-8")))
        self.assertEqual(list_found, sorted((name, entry.module) for name, entry in command.COMMANDS.items()))

    def test_every_command_package_is_a_regular_package(self) -> None:
        # `__init__.py` 가 없는 폴더는 이름 공간 패키지라, 다른 `sys.path` 자리의 같은 이름 정규 패키지(Ubuntu 의 `python3-packaging`)가 이긴다 — Linux 에서만 import 가 졌다.
        list_package = sorted({entry.module.split(".", 1)[0] for entry in command.COMMANDS.values()})
        self.assertEqual([package for package in list_package if not (SCRIPTS_DIR / package / "__init__.py").is_file()], [])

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


# cmake 입구(`script_command.run_cmake`) — 연결된 워크트리(`.git` 이 파일)에서는 구성 · 빌드를 시작하지 않고 멈춘다. 돌리기 전 증분 빌드(`require_preset_build`)는 지면 오류 줄과 함께 멈춘다.
class PresetNameTest(unittest.TestCase):
    def test_every_script_preset_has_configure_and_build_presets(self) -> None:
        root = get_project_root()
        for section in ("configurePresets", "buildPresets"):
            missing = sorted(set(ALL_PRESETS) - read_preset_names(root, section))
            self.assertEqual([], missing, f"CMakePresets.json {section}")

    def test_server_and_client_share_the_unit_test_shard_count(self) -> None:
        """App 의 ctest 항목(`UnitTests.<i>`)과 묶음 검증의 서버 단위가 같은 몫 수를 상속 사슬에서 읽는다."""
        root = get_project_root()
        list_count = [int(read_preset_variables(root, name)["SW_UNIT_TEST_SHARDS"]) for name in (RELEASE_PRESET, WINDOWS_RELEASE_SERVER_PRESET)]
        self.assertGreater(list_count[0], 1)
        self.assertEqual(list_count[0], list_count[1])

    def test_windows_presets_with_a_linux_pair_are_limited_to_windows_host(self) -> None:
        """Linux 에서 Linux 짝이 있는 Windows 프리셋(배포 Client · 서버)을 고르면 구성이 멈춘다(clang-cl · 유니티 빌드를 물려받는다). Linux 쌍은 `base-linux` 가 한정한다."""
        presets = json.loads((get_project_root() / CMAKE_PRESETS_FILE).read_text(encoding="utf-8"))["configurePresets"]
        conditions = {preset["name"]: preset.get("condition", {}).get("rhs") for preset in presets}
        for name in (WINDOWS_SHIPPING_CLIENT_PRESET, WINDOWS_RELEASE_SERVER_PRESET, WINDOWS_SHIPPING_SERVER_PRESET):
            self.assertEqual("Windows", conditions[name], name)

    def test_preset_argument_picks_the_section(self) -> None:
        self.assertEqual(("Web-Shipping", "buildPresets"), find_preset_argument(["--build", "--preset", "Web-Shipping"]))
        self.assertEqual(("Web-Shipping", "configurePresets"), find_preset_argument(["--preset=Web-Shipping", "-DX=1"]))
        self.assertIsNone(find_preset_argument(["--build", "build/x", "--target", "CookAssets"]))

    def test_a_missing_preset_stops_with_its_name(self) -> None:
        with self.assertRaises(CommandError) as raised:
            require_preset("No-Such-Preset", "buildPresets", get_project_root())
        self.assertIn("'No-Such-Preset'", str(raised.exception))


class RunCmakeTest(unittest.TestCase):
    def test_linked_worktree_stops_before_cmake(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").write_text("gitdir: D:/repo/.git/worktrees/w\n", encoding="utf-8")
            with self.assertRaises(CommandError) as raised:
                run_cmake(["--build", "--preset", "Ninja-Release"], cwd=root)
            self.assertIn("워크트리", str(raised.exception))

    def test_a_failed_build_stops_with_the_error_lines(self) -> None:
        failed = ProcessResult(return_code=1, stdout="[1/2] a.cpp\na.cpp(1): error: x\nninja: build stopped\n")
        with unittest.mock.patch("common.script_command.run_cmake", return_value=failed) as build, self.assertRaises(CommandError) as raised:
            require_preset_build("Ninja-Release", cwd=Path("."))
        build.assert_called_once_with(["--build", "--preset", "Ninja-Release"], cwd=Path("."))
        self.assertIn("a.cpp(1): error: x", str(raised.exception))
        self.assertNotIn("build stopped", str(raised.exception))
        with unittest.mock.patch("common.script_command.run_cmake", return_value=ProcessResult(return_code=0)):
            require_preset_build("Ninja-Release", cwd=Path("."))


if __name__ == "__main__":
    unittest.main()
