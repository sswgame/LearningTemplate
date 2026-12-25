"""
configure 의 파이썬 단계 묶기(`Scripts/generators/run_generators.py`) 검사 — 단계 명령과 생성기는 가짜로 바꿔 차례와 인자만 본다.

- 차례는 setup → 생성기 → resolve-modules 이고, 출력 자리(ToolchainVars.cmake · ModuleResolution.cmake · ModuleTable.gen.h)는 이 명령이 정한다.
- `--resolve-modules` 뒤의 인자는 `--` 로 시작해도 그대로 모듈 해석에 넘어간다.
- 단계 하나가 지면 뒤 단계를 돌지 않고 실패로 끝난다. `--resolve-modules` 가 없으면 시작하지 않는다.

실행: python -X utf8 Scripts/generators/tests/test_run_generators.py (CTest `Scripts.RunGenerators`).
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.exit_code import ExitCode  # noqa: E402
from generators import run_generators  # noqa: E402
from generators.run_generators import RunGeneratorsCommand  # noqa: E402

MODULE_ARGUMENTS = ["--platform", "Windows", "--configuration", "Dev", "--target-type", "Game", "--prune-unused-kits"]


class _Step:
    """이름으로 찾은 명령 대신 — 받은 인자를 적고 정해 둔 종료 코드를 돌려준다."""

    def __init__(self, name: str, list_call: list[tuple[str, list[str]]], exit_code: int) -> None:
        self.name, self.list_call, self.exit_code = name, list_call, exit_code

    def run(self, list_argument: list[str]) -> int:
        self.list_call.append((self.name, list(list_argument)))
        return self.exit_code


class _Generator:
    def __init__(self, list_call: list[tuple[str, list[str]]]) -> None:
        self.list_call = list_call

    def generate(self, header_dir: Path, table_dir: Path) -> None:
        self.list_call.append(("generators", [header_dir.name, table_dir.name]))


def _run(list_argument: list[str], failing_step: str = "") -> tuple[int, list[tuple[str, list[str]]]]:
    """가짜 단계로 명령을 돌린 (종료 코드, 불린 차례). @p failing_step 은 실패로 끝날 단계 이름이다."""
    list_call: list[tuple[str, list[str]]] = []
    with mock.patch.object(run_generators, "find_command", lambda name: _Step(name, list_call, ExitCode.FAILURE if name == failing_step else ExitCode.PASSED)), \
         mock.patch.object(run_generators, "find_generators", lambda: [_Generator(list_call)]):
        return RunGeneratorsCommand.main(list_argument), list_call


class RunGeneratorsTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()   # 저장소 밖이라 생성물 폴더 검사(`require_build_output_dir`)를 지난다
        self.addCleanup(folder.cleanup)
        self.header_dir, self.table_dir = Path(folder.name) / "h", Path(folder.name) / "t"

    def test_steps_run_in_order_with_the_output_paths_and_passed_arguments(self) -> None:
        exit_code, list_call = _run([str(self.header_dir), str(self.table_dir), "--resolve-modules", *MODULE_ARGUMENTS])
        self.assertEqual(exit_code, ExitCode.PASSED)
        self.assertEqual(list_call, [
            ("setup", ["--cmake-vars", str(self.table_dir / "ToolchainVars.cmake")]),
            ("generators", ["h", "t"]),
            ("resolve-modules", ["--output", str(self.table_dir / "ModuleResolution.cmake"), "--header", str(self.header_dir / "ModuleTable.gen.h"), *MODULE_ARGUMENTS]),
        ])
        self.assertTrue((self.table_dir / run_generators.INPUT_LIST_FILE_NAME).is_file())

    def test_a_failed_step_stops_the_rest(self) -> None:
        exit_code, list_call = _run([str(self.header_dir), str(self.table_dir), "--resolve-modules", *MODULE_ARGUMENTS], failing_step="setup")
        self.assertEqual((exit_code, [name for name, _ in list_call]), (ExitCode.FAILURE, ["setup"]))
        exit_code, list_call = _run([str(self.header_dir), str(self.table_dir), "--resolve-modules", *MODULE_ARGUMENTS], failing_step="resolve-modules")
        self.assertEqual((exit_code, [name for name, _ in list_call]), (ExitCode.FAILURE, ["setup", "generators", "resolve-modules"]))

    def test_module_arguments_are_required(self) -> None:
        with self.assertRaises(SystemExit), mock.patch.object(sys, "stderr"):
            _run([str(self.header_dir), str(self.table_dir)])


if __name__ == "__main__":
    unittest.main()
