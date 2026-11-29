"""
Linux 검증 입구(`linux_verify.py`)의 판정 회귀 검사 — 퍼저 로그 · 체인 단계 줄 · 끝 줄(SCENARIO_RESULT=).

실행: python -X utf8 Scripts/verify/tests/test_linux_verify.py (CTest `Scripts.LinuxVerify`). 빌드 · WSL 없이 돈다.
"""

from __future__ import annotations

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify import linux_verify  # noqa: E402
from common.log_lines import is_passed_result, read_last_result_line  # noqa: E402
from common.run_process import ProcessResult  # noqa: E402
from common.time_limits import read_time_limit_sections  # noqa: E402
from verify.linux_verify import ACTIONS, evaluate_fuzz_log, parse_chain_stage  # noqa: E402


class LinuxVerifyTest(unittest.TestCase):
    def test_log_checks(self) -> None:
        assert evaluate_fuzz_log('INFO: Loaded 3 modules\n==1==ERROR: AddressSanitizer: heap-buffer-overflow') == 'ERROR: AddressSanitizer'
        assert evaluate_fuzz_log('INFO: Loaded 1 modules   (10 inline 8-bit counters)').startswith('coverage reaches only')
        assert evaluate_fuzz_log('INFO: Loaded 4 modules   (99 inline 8-bit counters)\nDone 2000 runs') is None
        # 체인 단계 끝 줄 — 앞머리는 그대로, 진 단계는 판정 값 한 줄(`<종류> - <까닭>`)이 붙는다. `: <Pass/>` 로 끝나는 실패 줄은 없다.
        failed = '[Error] [Scenario] chain stage 12/94 Failed (game.playground.vfxsort): UnhandledLog - [Warning] (id=Shadow.AtlasFull) atlas full (+2) - 3 later stage(s) skipped'
        assert parse_chain_stage(failed) == (12, 94, 'Failed', 'game.playground.vfxsort', 'UnhandledLog - [Warning] (id=Shadow.AtlasFull) atlas full (+2)'), parse_chain_stage(failed)
        assert parse_chain_stage('[Info] [Scenario] chain stage 1/2 Passed (editor.focus)') == (1, 2, 'Passed', 'editor.focus', '')
        assert parse_chain_stage('chain stage 3/3 Skipped (a.b): no window manager') == (3, 3, 'Skipped', 'a.b', 'no window manager')
        assert parse_chain_stage('[Scenario] chain Failed (3 stage(s), 1 failed, 0 skipped, 1 not run)') is None
        # 끝 줄 — 마지막 것을 읽고, 없으면 None(크래시는 통과가 아니다).
        assert read_last_result_line('x\n[Info] [Scenario] SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2\n') == 'SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2'
        assert read_last_result_line('TEST_RESULT=FAILED run=1 failed=1 skipped=0\nTEST_RESULT=PASSED run=3 failed=0 skipped=0') == 'TEST_RESULT=PASSED run=3 failed=0 skipped=0'
        assert read_last_result_line('[==========] 3 case run(s)') is None
        assert read_last_result_line('TEST_RESULT=PASSED run=1 failed=0 skipped=0\nSCENARIO_RESULT=SKIPPED stages=1 failed=0 notRun=0', 'TEST_RESULT').startswith('TEST_RESULT=')
        assert is_passed_result('SCENARIO_RESULT=SKIPPED stages=1 failed=0 notRun=0') and not is_passed_result('TEST_RESULT=SKIPPED run=0 failed=0 skipped=0')
        assert not is_passed_result('SCENARIO_RESULT=LOAD_ERROR stages=1 failed=1 notRun=0')


    def run_action(self, action: str, arguments: list[str], **fakes: object) -> tuple[int | str, str]:
        """(종료 코드 — 예외면 그 이름, 마지막 줄). 자식 · 클론은 가짜다."""
        defaults = {"build_clone": 0, "run_job": 0, "run_chain_action": 0, "configure_and_build": 0, "run_in_shell": subprocess.CompletedProcess("", 0), "sync_clone": None, "make_configure_command": "",
                    "read_head_commit": "abc", "record_failures": None}
        output = io.StringIO()
        with contextlib.ExitStack() as stack, contextlib.redirect_stdout(output):
            for name, value in {**defaults, **fakes}.items():
                kind = {"side_effect": value} if isinstance(value, (list, BaseException)) else {"return_value": value}
                stack.enter_context(mock.patch.object(linux_verify, name, **kind))
            try:
                code: int | str = ACTIONS[action](arguments)
            except (RuntimeError, SystemExit) as error:
                code = type(error).__name__
        return code, output.getvalue().splitlines()[-1]

    def test_every_failure_ends_with_the_final_line(self) -> None:
        failed = subprocess.CompletedProcess("", 5)
        for action, arguments, fakes, want in (
            ("all", [], {}, (0, "LINUX_OK=abc")),
            ("all", [], {"build_clone": 7}, (7, "LINUX_FAILED")),
            ("all", [], {"run_job": [0, 4]}, (4, "LINUX_FAILED")),
            ("all", [], {"run_chain_action": 3}, (3, "LINUX_FAILED")),
            ("all", [], {"build_clone": RuntimeError("git")}, ("RuntimeError", "LINUX_FAILED")),
            ("all", [], {"run_chain_action": SystemExit("no build")}, ("SystemExit", "LINUX_FAILED")),
            ("sanitize", ["thread"], {}, (0, "SANITIZE_OK=thread")),
            ("sanitize", [], {"run_fuzz": (0, "FUZZ_OK")}, (0, "SANITIZE_OK=address")),
            ("sanitize", [], {"run_fuzz": (1, "FUZZ_FAILED=A")}, (1, "SANITIZE_FAILED=fuzz")),
            ("sanitize", [], {"configure_and_build": 1}, (1, "SANITIZE_FAILED=address")),
            ("sanitize", ["thread"], {"run_in_shell": failed}, (5, f"SANITIZE_FAILED=thread - {linux_verify.VERIFY_LOGS}/lt.sanitize.log")),
            ("sanitize", ["memory"], {}, (2, "sanitize 는 address 또는 thread 다: memory")),
            ("sanitize", [], {"sync_clone": RuntimeError("git")}, ("RuntimeError", "SANITIZE_FAILED")),
            ("fuzz", ["A"], {"configure_and_build": 1}, (1, "FUZZ_FAILED")),
            ("fuzz", ["A"], {"sync_clone": RuntimeError("git")}, ("RuntimeError", "FUZZ_FAILED")),
        ):
            with self.subTest(action=action, fakes=fakes):
                self.assertEqual(self.run_action(action, arguments, **fakes), want)

    def test_failures_go_to_the_summary_with_a_rerun_command(self) -> None:
        from verify.preflight_stages import LinuxStage, SanitizeStage
        from verify.verify_record import read_failures
        self.assertEqual(linux_verify.PREFLIGHT_STAGE_BY_ACTION, {"all": LinuxStage.name, "sanitize": SanitizeStage.name}, "묶음 검증 단계 이름과 같아야 단계 줄이 겹치지 않는다")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").mkdir()
            # 단위: 보고의 진 케이스마다 한 줄 + 그 케이스만 도는 명령, 보고가 없으면 로그의 첫 문제 줄로 한 줄
            (root / "u.json").write_text(json.dumps({"cases": [{"name": "A.ok", "passed": True}, {"name": "A.bad", "passed": False, "failureKind": "Timeout", "failures": ["t.cpp(3): slow"]}]}),
                                         encoding="utf-8")
            (root / "s.log").write_text("[ RUN ] X\n==1==ERROR: AddressSanitizer: heap-use-after-free\n", encoding="utf-8")
            with mock.patch.dict("os.environ", {linux_verify.GIT_SOURCE_ENV: str(root / ".git")}):
                linux_verify.record_unit_failures("Release 단위", str(root / "u.log"), "cd R && ./Bin/App --test")
                linux_verify.record_unit_failures("sanitize address", str(root / "s.log"), "cd A && ./Bin/App --test")
            # 체인: 진 단계는 부모 보고가 정한 단계 보고에서, 보고 없이 끝난 단계는 부모 보고가 지은 Crash 로 한 줄, 다시 돌릴 명령은 rerun <체인>
            reports = root / "per-backend-1"
            reports.mkdir()
            (reports / "parent.json").write_text(json.dumps({"scenario": "a.xml,b.xml", "backends": [
                {"backend": "vk", "result": "crashed", "exitCode": -11, "log": "", "report": str(reports / "vk.json"), "startedAtUnixMs": 1,
                 "stages": [{"path": "a.xml", "name": "a"}, {"path": "b.xml", "name": "b"}]}]}), encoding="utf-8")
            (reports / "vk.1.json").write_text(json.dumps({"name": "a", "result": "Failed", "backend": "vk", "startedAtUnixMs": 2,
                                                           "failure": {"kind": "GoldenMismatch", "reason": "differs"}}), encoding="utf-8")
            with mock.patch.object(linux_verify.app_arguments, "read_chain_stages", return_value=["a.xml", "b.xml"]), \
                    mock.patch.object(linux_verify.scenario_reports, "read_scenario_name", side_effect=lambda path: path[0]), \
                    mock.patch.object(linux_verify.scenario_reports, "find_latest_per_backend_folder", return_value=reports):
                chain = linux_verify.collect_chain_failures("editor", [], "rc=1", "c.out")
            with mock.patch.object(linux_verify.scenario_reports, "find_latest_per_backend_folder", return_value=None), \
                    mock.patch.object(linux_verify.app_arguments, "read_chain_stages", return_value=[]):
                crashed = linux_verify.collect_chain_failures("editor", [], "rc=139 · Segmentation fault", "c.out")
            got = [(failure.item, failure.kind, failure.reason, failure.rerun) for failure in read_failures(root)]
        self.assertEqual(got, [("A.bad", "Timeout", "t.cpp(3): slow", f"wsl -d {linux_verify.DISTRO} -- bash -c 'cd R && ./Bin/App --test --test-filter=A.bad'"),
                               ("sanitize address", "Exit", "==1==ERROR: AddressSanitizer: heap-use-after-free", linux_verify.RUN_COMMAND)])
        self.assertEqual([(failure.item, failure.kind, failure.rerun) for failure in chain],
                         [("a", "GoldenMismatch", "py -3 -m Scripts linux-verify rerun editor"), ("b", "Crash", "py -3 -m Scripts linux-verify rerun editor")])
        self.assertEqual([(failure.item, failure.reason, failure.log) for failure in crashed], [("Scenario.editor", "rc=139 · Segmentation fault", "c.out")])

    def test_time_limits_come_from_the_table(self) -> None:
        """시나리오 실행 시한은 Config/Dev/TimeLimits.json 의 `_scripts` 값이고, 명령줄은 단계 묶음 함수(`make_stage_run_command`) 하나가 짠다."""
        sections = read_time_limit_sections()["_scripts"]
        with mock.patch.object(linux_verify, "run_process", return_value=ProcessResult(return_code=0)) as run:
            self.assertEqual(linux_verify.run_stage_set(["focus"], {}, "x_stages"), 0)
        command = run.call_args.args[0]
        self.assertEqual(run.call_args.kwargs["timeout_seconds"], sections["_linuxStageSetSeconds"])
        self.assertIn("-scenario=engine/automation/editor/focus.scenario.xml", command)
        self.assertEqual(command.count("-scenario-keep-going"), 1)
        self.assertIn("-scenario-backends=vk", command)
        source = Path(linux_verify.__file__).read_text(encoding="utf-8")
        self.assertNotRegex(source, r"timeout[ ',]+\d", "시한 숫자를 코드에 적지 않는다 — TimeLimits.json 의 `_scripts` 칸을 쓴다")


if __name__ == "__main__":
    unittest.main()
