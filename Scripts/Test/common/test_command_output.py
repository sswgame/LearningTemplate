"""
명령의 출력(`common/command_output.py`)과 VS Code 작업의 문제 찾기(`.vscode/tasks.json`) 검사.

실행: python -X utf8 Scripts/Test/common/test_command_output.py (CTest `Scripts.CommandOutput`). VS Code 를 띄우지 않고 정규식만 견본 출력에 맞춰 본다.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import re
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from typing import Iterator
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import command_output, script_command  # noqa: E402
from common.command_output import COLON_PATTERN, MAX_SHOWN_LENGTH, MAX_SHOWN_PROBLEMS, OUTPUT_VARIABLE, PAREN_PATTERN, CommandOutput, Problem, Severity, describe_build_failure, format_table_row, read_log_problems  # noqa: E402
from common.config_file import require_config  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ExitCode  # noqa: E402

# 도구마다의 실제 줄 → (파일, 줄, 칸, 심각도, 코드). None 은 문제 줄이 아니다.
SAMPLE_LINES = {
    # clang-cl · FXC
    "D:/repo/Source/Core/File/FileUtil.cpp(942,9): error: use of undeclared identifier 'x'": ("D:/repo/Source/Core/File/FileUtil.cpp", "942", "9", "error", None),
    r"..\..\Source\Core\File\FileUtil.cpp(942,9): warning: unused variable 'x' [-Wunused-variable]": (r"..\..\Source\Core\File\FileUtil.cpp", "942", "9", "warning", "-Wunused-variable"),
    "D:/repo/Source/pch.h(3,10): fatal error: 'missing.h' file not found": ("D:/repo/Source/pch.h", "3", "10", "error", None),
    "Content/engine/shaders/a.hlsl(12,5-9): error X3000: syntax error: unexpected token 'x'": ("Content/engine/shaders/a.hlsl", "12", "5", "error", None),
    # lint
    "Source/Core/Task/TaskSubsystem.cpp:419: error: 주석이 없는 이름 `TaskPool` 을 가리킨다 [comment-refs]": ("Source/Core/Task/TaskSubsystem.cpp", "419", None, "error", "comment-refs"),
    "Scripts/lint/tables/CodePatterns.json:1: error: 낡은 예외 _file 'a' — 더는 걸리지 않는다, 줄을 지운다 [code-patterns]": ("Scripts/lint/tables/CodePatterns.json", "1", None, "error", "code-patterns"),
    # 리플렉션 파서 · clang(Linux)
    "D:/repo/Source/Engine/Foo.h:31: error: PROPERTY 의 키 'Inspectr' 를 모른다": ("D:/repo/Source/Engine/Foo.h", "31", None, "error", None),
    "/home/u/repo/Source/Engine/Foo.cpp:31:7: note: candidate function not viable": ("/home/u/repo/Source/Engine/Foo.cpp", "31", "7", "note", None),
    # 문제 줄이 아니다
    "[14:52:10] [단계 1/6 build] D:/repo/a.cpp(942,9): error: x": None,
    "  고치기: py -3 -m Scripts format": None,
    "lint 실패 21초 · 문제 2 · 경고 13 · 로그 build/Logs/lint.log": None,
    "lld-link: error: undefined symbol: foo": None,
    "1 error generated.": None,
}


def _read_tasks() -> dict:
    """`.vscode/tasks.json` — 줄 전체가 주석인 줄을 빼면 JSON 이다."""
    text = (get_project_root() / ".vscode/tasks.json").read_text(encoding="utf-8")
    return json.loads("\n".join(line for line in text.splitlines() if not line.lstrip().startswith("//")))


class TaskProblemPatternTest(unittest.TestCase):
    def test_every_task_uses_the_patterns_declared_in_the_file(self) -> None:
        tasks = _read_tasks()
        list_name = [f"${entry['name']}" for entry in tasks["declares"]]
        self.assertEqual(["$sw", "$sw-paren"], list_name)
        for task in tasks["tasks"]:
            self.assertEqual(list_name, task["problemMatcher"], task["label"])

    def test_the_patterns_are_the_ones_the_scripts_read(self) -> None:
        self.assertEqual([COLON_PATTERN, PAREN_PATTERN], [entry["pattern"]["regexp"] for entry in _read_tasks()["declares"]])

    def test_sample_lines_give_the_file_and_the_line(self) -> None:
        list_pattern = [entry["pattern"] for entry in _read_tasks()["declares"]]
        for line, expected in SAMPLE_LINES.items():
            with self.subTest(line=line):
                list_found = [tuple(match[pattern[key]] for key in ("file", "line", "column", "severity", "code"))
                              for pattern in list_pattern if (match := re.search(pattern["regexp"], line))]
                self.assertEqual([] if expected is None else [expected], list_found, "꼴 하나만 맞는다")


class ProblemTest(unittest.TestCase):
    def test_format_and_parse_are_a_round_trip(self) -> None:
        for problem in (Problem("글", "a/b.cpp", 3, 5, Severity.WARNING, "rule"), Problem("글", "a/b.cpp"), Problem("파일이 없다", code="lint")):
            self.assertEqual(problem, Problem.parse(problem.format()))

    def test_sample_lines_are_read(self) -> None:
        for line, expected in SAMPLE_LINES.items():
            with self.subTest(line=line):
                found = Problem.parse(line)
                if expected is not None:
                    self.assertEqual((expected[0].replace("\\", "/"), int(expected[1]), int(expected[2] or 0), expected[3], expected[4] or ""),
                                     (found.path, found.line, found.column, found.severity, found.code))
                elif found is not None:
                    self.assertEqual("", found.path)   # 링커 오류는 파일 없는 문제다

    def test_a_long_message_keeps_the_path_on_the_first_line_only(self) -> None:
        self.assertEqual("a.py:1: error: 까닭 [x]\n  둘째 줄", Problem("까닭\n둘째 줄", "a.py", code="x").format())


class Screen(io.StringIO):
    def __init__(self, is_terminal: bool = False) -> None:
        super().__init__()
        self._is_terminal = is_terminal

    def isatty(self) -> bool:
        return self._is_terminal


class CommandOutputFixture(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.output = CommandOutput()
        environment = {name: value for name, value in os.environ.items() if name != OUTPUT_VARIABLE}   # 묶음 검증이 띄운 테스트는 이 변수를 물려받는다
        for patch in (mock.patch.object(command_output, "get_project_root", return_value=self.root), mock.patch.dict(os.environ, environment, clear=True),
                      mock.patch.object(script_command, "output", self.output)):
            patch.start()
            self.addCleanup(patch.stop)

    @contextlib.contextmanager
    def run_command(self, *, succeeded: bool = True, verbose: bool = False, is_terminal: bool = False) -> Iterator[Screen]:
        screen = Screen(is_terminal)
        self.output.enable()
        with contextlib.redirect_stdout(screen):
            self.assertTrue(self.output.start("sample", verbose))
            yield screen
            self.output.finish(succeeded)

    def read_log(self) -> str:
        return (self.root / "build/Logs/sample.log").read_text(encoding="utf-8")


class CommandOutputTest(CommandOutputFixture):
    def test_a_pipe_gets_errors_steps_the_summary_and_the_result_line(self) -> None:
        with self.run_command(succeeded=False) as screen:
            self.output.progress(1, 3, "첫째")
            self.output.detail("자세한 글")
            self.output.result("SAMPLE_FAILED sha=1")
            self.output.step("[1/2] build 통과 1초")
            self.output.problem(Problem("경고 글", "a.cpp", 3, severity=Severity.WARNING))
            self.output.problem(Problem("오류 글", str(self.root / "Source" / "b.cpp"), 7, code="rule", fix="고치는 명령"))
            self.output.problem(Problem("오류 둘", "c.cpp", 1, code="rule", fix="고치는 명령"))
            self.output.add_summary("규칙 4개")
        prefix = f"{self.root.as_posix()}/"   # 지금 폴더가 저장소 뿌리가 아니면 절대 경로다
        self.assertEqual(["[1/2] build 통과 1초", f"{prefix}Source/b.cpp:7: error: 오류 글 [rule]", "  고치기: 고치는 명령", f"{prefix}c.cpp:1: error: 오류 둘 [rule]",
                          f"sample 실패 0초 · 규칙 4개 · 문제 2 · 경고 1 · 로그 {prefix}build/Logs/sample.log", "SAMPLE_FAILED sha=1"], screen.getvalue().splitlines())
        log = self.read_log()
        for text in ("[1/3] 첫째", "자세한 글", "a.cpp:3: warning: 경고 글", "\nSource/b.cpp:7: error: 오류 글 [rule]", "[1/2] build", "SAMPLE_FAILED sha=1"):
            self.assertIn(text, log)

    def test_a_terminal_overwrites_the_progress_line(self) -> None:
        with self.run_command(is_terminal=True) as screen:
            self.output.progress(1, 3, "가나")
            self.output.progress(2, 3, "다")
            self.output.problem(Problem("오류"))
        blank = "\r" + " " * len("[1/3] 가나나나") + "\r"   # 한글은 두 칸을 지운다
        self.assertTrue(screen.getvalue().startswith(f"[1/3] 가나{blank}[2/3] 다\r"), repr(screen.getvalue()))
        self.assertIn("\rerror: 오류\n", screen.getvalue())

    def test_a_successful_command_without_details_is_silent(self) -> None:
        with self.run_command() as screen:
            pass
        self.assertEqual("", screen.getvalue())
        self.assertFalse((self.root / "build").exists())

    def test_the_screen_stops_at_the_limit_and_the_log_does_not(self) -> None:
        with self.run_command(succeeded=False) as screen:
            for index in range(MAX_SHOWN_PROBLEMS + 5):
                self.output.problem(Problem("긴 글" * MAX_SHOWN_LENGTH, "a.cpp", index + 1))
        list_line = screen.getvalue().splitlines()
        self.assertEqual(MAX_SHOWN_PROBLEMS + 2, len(list_line))
        self.assertEqual("외 5 건", list_line[-2])
        self.assertTrue(list_line[0].endswith("… (로그 참고)"))
        self.assertLess(max(map(len, list_line)), 2000)
        self.assertEqual(MAX_SHOWN_PROBLEMS + 5, self.read_log().count(": error: "))

    def test_verbose_and_the_parent_variable_show_everything_without_a_log(self) -> None:
        with self.run_command(verbose=True) as screen:
            self.output.detail("자세한 글")
            self.output.problem(Problem("경고 글", "a.cpp", 3, severity=Severity.WARNING))
        self.assertEqual(["자세한 글", "a.cpp:3: warning: 경고 글", "sample 통과 0초 · 경고 1"], screen.getvalue().splitlines())
        self.assertEqual("full", os.environ[OUTPUT_VARIABLE], "자식 명령도 펼친다")
        self.assertFalse((self.root / "build").exists())

    def test_a_process_started_without_the_entry_prints_to_the_current_output(self) -> None:
        with contextlib.redirect_stdout(Screen()) as screen:
            self.assertFalse(self.output.start("sample", False))
            self.output.detail("글")
            self.output.result("OK=1")
        self.assertEqual("글\nOK=1\n", screen.getvalue())

    def test_overlapping_run_writes_its_own_log(self) -> None:
        other = CommandOutput()
        other.enable()
        with self.run_command() as screen:
            self.output.detail("첫째")
            other.start("sample", False)
            other.detail("둘째")
            other.finish(True)
        self.assertIn("첫째", self.read_log())
        self.assertIn(f"build/Logs/sample.{os.getpid()}.log", screen.getvalue())

    def test_threads_do_not_break_lines(self) -> None:
        with self.run_command(is_terminal=True) as screen:
            def write(name: str) -> None:
                for index in range(200):
                    self.output.progress(index, 200, name * 10)
                    self.output.step(name * 30)
            list_thread = [threading.Thread(target=write, args=(name,)) for name in "ab"]
            for thread in list_thread:
                thread.start()
            for thread in list_thread:
                thread.join()
        list_step = [line.rpartition("\r")[2] for line in screen.getvalue().splitlines() if line.endswith(("a" * 30, "b" * 30))]
        self.assertEqual({"a" * 30, "b" * 30}, set(list_step))
        self.assertEqual(400, len(list_step))

    def test_run_child_lifts_problem_lines_and_points_at_the_log_otherwise(self) -> None:
        with self.run_command(succeeded=False) as screen:
            lifted = self.output.run_child([sys.executable, "-X", "utf8", "-c", "print('잡담'); print(r'x.cpp(3,4): error: 글 [-Wx]'); raise SystemExit(2)"])
            self.output.run_child([sys.executable, "-X", "utf8", "-c", "print('머리'); print('FAILED: obj'); print('끝'); raise SystemExit(3)"])
        self.assertEqual(2, lifted.return_code)
        prefix = f"{self.root.as_posix()}/"
        list_line = screen.getvalue().splitlines()
        self.assertEqual(f"{prefix}x.cpp:3:4: error: 글 [-Wx]", list_line[0])
        self.assertEqual(f"{prefix}build/Logs/sample.log:4: error: {Path(sys.executable).name} 종료 코드 3: FAILED: obj", list_line[1])
        self.assertEqual("FAILED: obj", self.read_log().splitlines()[3])
        self.assertIn("잡담", self.read_log())

    def test_run_child_shows_build_progress_and_app_errors(self) -> None:
        app_line = "[2027-01-01 00:00:00.000] [Engine] [Error] - [id:Cook.Bad] a.hlsl 을 굽지 못했다"
        with self.run_command(is_terminal=True, succeeded=False) as screen:
            self.output.run_child([sys.executable, "-X", "utf8", "-c", f"print('[1/2] Building a'); print({app_line!r}); print({app_line!r}); raise SystemExit(1)"])
        self.assertIn("[1/2] Building a", screen.getvalue(), "빌드의 단계 줄은 진행률이다")
        list_error = [line for line in screen.getvalue().splitlines() if ": error: " in line]
        self.assertEqual(1, len(list_error), "같은 오류는 한 번만")
        self.assertTrue(list_error[0].endswith("build/Logs/sample.log:2: error: [id:Cook.Bad] a.hlsl 을 굽지 못했다"), list_error)

    def test_problems_are_read_back_from_a_log(self) -> None:
        log = self.root / "a.log"
        log.write_text("a.h(3,4): warning: 글 [-Wx]\n잡담\na.h(3,4): warning: 글 [-Wx]\nb.json:2: error: 글 [규칙]\n  고치기: 명령\n", encoding="utf-8")
        self.assertEqual([Problem("글", "a.h", 3, 4, Severity.WARNING, "-Wx"), Problem("글", "b.json", 2, code="규칙", fix="명령")], read_log_problems(log))
        self.assertEqual([], read_log_problems(self.root / "없다.log"))

    def test_build_failure_line_and_table_row(self) -> None:
        log = self.root / "build.log"
        log.write_text("FAILED: a.obj\na.h(3,4): warning: 글\na.cpp(1,1): error: 글\n", encoding="utf-8")
        self.assertEqual("a.cpp:1:1: error: 글", describe_build_failure(log))
        log.write_text("FAILED: a.obj\n", encoding="utf-8")
        self.assertEqual("FAILED: a.obj", describe_build_failure(log))
        self.assertEqual("빌드가 졌다", describe_build_failure(self.root / "없다.log"))
        self.assertEqual("| a b | c\\|d |", format_table_row(("a\nb", "c|d")))


class CommandMainTest(CommandOutputFixture):
    """명령의 입구(`Command.main`)가 출력 창구를 여닫는 꼴."""

    def run_main(self, job: object) -> tuple[int | None, list[str]]:
        class SampleCommand(script_command.Command):
            name = "sample"

            def run(self, context: script_command.ScriptContext, args: object) -> int:
                return job(self)

        self.output.enable()
        with mock.patch.dict(script_command.COMMANDS, {"sample": script_command.CommandEntry(__name__, "견본")}), contextlib.redirect_stdout(Screen()) as screen:
            try:
                code = SampleCommand.main([])
            except SystemExit as stopped:
                code = stopped.code
        return code, screen.getvalue().splitlines()

    def test_failures_are_problem_lines(self) -> None:
        def fail(command: script_command.Command) -> int:
            raise script_command.CommandError("까닭", "Config/a.json", 4)

        prefix = f"{self.root.as_posix()}/"
        code, list_line = self.run_main(fail)
        self.assertEqual((ExitCode.FAILURE, f"{prefix}Config/a.json:4: error: 까닭 [sample]"), (code, list_line[0]))
        self.assertTrue(list_line[1].startswith("sample 실패 "), list_line)
        code, list_line = self.run_main(lambda command: require_config(self.root / "없다.json"))
        self.assertEqual(ExitCode.FAILURE, code)
        self.assertRegex(list_line[0], "없다.json:1: error: ")

    def test_a_usage_error_inside_run_is_shown(self) -> None:
        code, list_line = self.run_main(lambda command: command.parser.error("인자가 모자란다"))
        self.assertEqual((ExitCode.USAGE_ERROR, "error: 인자가 모자란다", "  고치기: py -3 -m Scripts sample --help"), (code, *list_line[:2]))

    def test_inner_command_shares_the_outer_output(self) -> None:
        def run_outer(command: script_command.Command) -> int:
            self.output.step("[1/1] 바깥")
            type(command).run = lambda inner, context, args: (self.output.step("안쪽 단계"), self.output.add_summary("안쪽 요약"), ExitCode.PASSED)[-1]
            inner_code = type(command).main([])
            self.output.step("[1/1] 뒤")
            return inner_code

        code, list_line = self.run_main(run_outer)
        self.assertEqual((ExitCode.PASSED, ["[1/1] 바깥", "[1/1] 뒤"]), (code, list_line[:2]))
        self.assertEqual(3, len(list_line))
        self.assertIn("안쪽 단계", self.read_log())


if __name__ == "__main__":
    unittest.main()
