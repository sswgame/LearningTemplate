"""
Linux 검증 입구(`linux_verify.py`)의 판정 회귀 검사 — 퍼저 로그 · 체인 부모 보고 · 끝 줄(SCENARIO_RESULT=).

실행: python -X utf8 Scripts/Test/verify/test_linux_verify.py (CTest `Scripts.LinuxVerify`). 빌드 · WSL 없이 돈다.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from verify import linux_verify  # noqa: E402
from common.key_tables import AppExitLabel, ReportType, make_scenario_report, make_test_report, read_time_limit_sections  # noqa: E402
from common.app_run import is_passed_result, read_last_result_line  # noqa: E402
from common.content_layout import GOLDEN_ROOT  # noqa: E402
from common.git import list_tree_changes, run_git_or_raise  # noqa: E402
from common.run_process import ProcessResult, run_process  # noqa: E402
from verify.linux_verify import LinuxRun  # noqa: E402
from verify.linux_verify import evaluate_fuzz_log  # noqa: E402
from verify.linux_verify import ACTIONS  # noqa: E402

CHAINS = ("editor", "hub", "hub.shooter3d")   # 가짜 빌드의 라벨 linux-chain 항목(read_linux_chains)
# 명령 파일과 그것이 나눠 쓰는 파일. 가짜는 이름이 있는 파일마다 건다 — 부르는 쪽이 제 파일의 이름으로 찾는다.
LINUX_MODULES = (linux_verify, linux_verify, linux_verify, linux_verify, linux_verify, linux_verify, linux_verify, linux_verify)


def _patch_each_module(stack: contextlib.ExitStack, name: str, **category: object) -> None:
    for module in LINUX_MODULES:
        if hasattr(module, name):
            stack.enter_context(mock.patch.object(module, name, **category))


def _write_parent_report(folder: Path, stage_results: dict[str, str | None]) -> Path:
    """vk 백엔드 하나의 부모 보고와 단계 보고(결과가 None 이면 보고 없음 — 크래시)를 적고 부모 보고 경로를 돌려준다."""
    folder.mkdir(parents=True, exist_ok=True)
    stages = [{"path": f"{name}.xml", "name": name} for name in stage_results]
    (folder / "parent.json").write_text(json.dumps(make_test_report(ReportType.ScenarioParent, {"scenario": ",".join(stage["path"] for stage in stages)}, [
        # 자식 결과는 부모(`AutomationPerBackend`)가 쓰는 종료 코드 표의 label 이다 — 표 밖의 글은 죽은 프로세스로 읽혀 모든 단계가 통과해도 진다(`read_stage_runs`).
        {"name": "vk", "result": AppExitLabel.Passed, "exitCode": 0, "log": "", "report": str(folder / "vk.json"), "startedAtUnixMs": 1, "stages": stages}])), encoding="utf-8")
    for index, (name, result) in enumerate(stage_results.items(), 1):
        if result is not None:
            (folder / f"vk.{index}.json").write_text(json.dumps(make_scenario_report({"name": name, "result": result, "backend": "vk", "startedAtUnixMs": 2,
                                                                                      "failureType": "GoldenMismatch", "reason": "differs"})), encoding="utf-8")
    return folder / "parent.json"


def _copy_listed_files(command: list[str], *, input_text: str) -> ProcessResult:
    """rsync 가 없는 곳(Windows)의 대역 — 목록의 파일을 그대로 옮긴다. Linux 에서는 실제 rsync 가 돈다."""
    source, target = Path(command[-2]), Path(command[-1])
    for path in filter(None, input_text.split("\0")):
        (target / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / path, target / path)
    return ProcessResult(return_code=0)


class SyncCloneTest(unittest.TestCase):
    """클론 맞추기 — 임시 저장소 둘로 실제 git 을 돌린다."""

    def setUp(self) -> None:
        folder = self.enterContext(tempfile.TemporaryDirectory())
        self.source, self.clone = Path(folder, "source"), Path(folder, "clone")
        self.source.mkdir()
        self.git("init", "-q")
        self.write(".gitignore", "build/\n")
        self.write(".gitattributes", "* text=auto eol=lf\n")   # 이 저장소와 같다 — 기계의 core.autocrlf 에 기대지 않는다
        for path in ("a.txt", "folder/b.txt", "c.txt"):
            self.write(path, "1\n")
        self.commit()
        run_git_or_raise(["clone", "-q", str(self.source), str(self.clone)], cwd=Path(folder))
        self.write("build/Linux-Release/keep.o", "o", self.clone)
        self.built = self.clone / "build/Linux-Release/built-tree.txt"
        for name, value in (("CLONE", self.clone.as_posix()), ("WSL_REPO", self.source.as_posix()), ("REPO", self.source), ("BUILT_TREE", str(self.built))):
            self.enterContext(mock.patch.object(linux_verify, name, value))
        self.enterContext(mock.patch.dict(os.environ))
        for name in (linux_verify.TREE_ENV, linux_verify.GIT_SOURCE_ENV):
            os.environ.pop(name, None)
        if shutil.which("rsync") is None:
            self.enterContext(mock.patch.object(linux_verify, "run_process", _copy_listed_files))

    def git(self, *arguments: str) -> str:
        return run_git_or_raise(["-c", "user.name=t", "-c", "user.email=t@t", *arguments], cwd=self.source).strip()

    def write(self, path: str, text: str, root: Path | None = None) -> None:
        target = (root or self.source) / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8", newline="\n")

    def commit(self) -> str:
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "c")
        return self.git("rev-parse", "HEAD")

    def sync(self) -> tuple[linux_verify.WorkingTree, str]:
        with contextlib.redirect_stdout(io.StringIO()) as output:
            return linux_verify.sync_clone(), output.getvalue()

    def test_clean_tree_is_the_commit(self) -> None:
        self.write("a.txt", "2\n")
        (self.source / "folder/b.txt").unlink()
        self.write("new/d.txt", "1\n")
        head = self.commit()
        self.write("stray.txt", "클론에서 만든 파일", self.clone)
        self.write("c.txt", "클론에서 고친 파일", self.clone)
        tree, output = self.sync()
        self.assertEqual(tree.label, head)
        self.assertNotIn("커밋하지 않은", output)
        self.assertEqual(run_git_or_raise(["rev-parse", "HEAD"], cwd=self.clone).strip(), head)
        self.assertEqual(list_tree_changes(self.clone), [], "클론은 그 커밋 그대로다")
        self.assertFalse((self.clone / "folder").exists(), "지운 파일의 빈 폴더도 남기지 않는다")
        self.assertTrue((self.clone / "build/Linux-Release/keep.o").is_file(), "무시 대상은 남는다")

    def test_modified_tree_is_copied_but_is_not_the_commit(self) -> None:
        old = 1_000_000_000
        self.write("a.txt", "고침\n")
        os.utime(self.source / "a.txt", (old, old))
        (self.source / "c.txt").unlink()
        self.write("new/한글 이름.txt", "새 파일\n")
        self.write("build/ignored.txt", "x")
        tree, output = self.sync()
        self.assertTrue(tree.label.startswith(self.git("rev-parse", "HEAD") + linux_verify.MODIFIED_MARK))
        self.assertIn("커밋하지 않은 변경 3 개", output)
        self.assertEqual((self.clone / "a.txt").read_text(encoding="utf-8"), "고침\n")
        self.assertGreater((self.clone / "a.txt").stat().st_mtime, old, "옛 시각을 물려받으면 ninja 가 다시 짓지 않는다")
        self.assertTrue((self.clone / "new/한글 이름.txt").is_file())
        self.assertFalse((self.clone / "c.txt").exists())
        self.assertFalse((self.clone / "build/ignored.txt").exists())
        # 고침을 되돌리면 클론도 커밋으로 돌아온다
        self.git("checkout", "-q", "--", ".")
        shutil.rmtree(self.source / "new")
        self.assertEqual(self.sync()[0].label, self.git("rev-parse", "HEAD"))
        self.assertEqual(list_tree_changes(self.clone), [])

    def test_file_revealed_by_new_ignore_rules_is_removed(self) -> None:
        self.write(".gitignore", "build/\n*.log\n")
        self.commit()
        self.sync()
        self.write("old.log", "x", self.clone)
        self.write(".gitignore", "build/\n")
        head = self.commit()
        self.assertEqual(self.sync()[0].label, head)
        self.assertFalse((self.clone / "old.log").exists())

    def test_edit_during_the_copy_stops(self) -> None:
        self.write("a.txt", "2\n")
        snapshot = linux_verify.WorkingTree.read(self.source)
        self.write("a.txt", "3\n")
        with mock.patch.object(linux_verify, "read_source_tree", return_value=snapshot), self.assertRaises(RuntimeError):
            self.sync()

    def test_recorded_golden_is_kept_aside(self) -> None:
        kept, moved, windows = (f"{GOLDEN_ROOT}/x/s.{name}.ppm" for name in ("kept.vk.linux", "moved.vk.linux", "other.vk"))
        for path in (kept, moved, windows):
            self.write(path, "기록", self.clone)
        self.write(moved, "기록")   # goldens 가 이미 옮긴 것
        _, output = self.sync()
        self.assertEqual([path.name for path in (self.clone / "build/ReplacedGoldens").rglob("*.ppm")], [Path(kept).name])
        self.assertIn("기록 골든 1 개", output)
        self.assertFalse((self.clone / kept).exists(), "옛 기록은 판정 기준으로 남지 않는다")
        self.assertTrue((self.clone / moved).is_file())

    def test_binary_must_match_the_working_tree(self) -> None:
        """지은 판이 작업 폴더의 지금 판과 다르면(커밋 · 고침 · 다른 판으로 옮긴 클론) chain 은 돌지 않는다."""
        self.built.write_text(self.sync()[0].label + "\n", encoding="utf-8")
        linux_verify.require_current_build()
        self.write("a.txt", "2\n")
        with self.assertRaises(SystemExit):
            linux_verify.require_current_build()
        self.sync()   # sanitize 는 클론만 옮긴다
        self.git("checkout", "-q", "--", "a.txt")
        with self.assertRaises(SystemExit):
            linux_verify.require_current_build()


class LinuxVerifyTest(unittest.TestCase):
    def test_missing_dzn_version_stops(self) -> None:
        """드라이버 판을 올린 뒤 setup-dzn 을 돌리지 않았으면 옛 드라이버로 돌지 않고 멈춘다. 소프트웨어 드라이버는 보지 않는다."""
        with mock.patch.object(linux_verify, "DZN_MANIFEST", "/none/dzn_icd.json"):
            with self.assertRaisesRegex(SystemExit, "setup-dzn"):
                linux_verify.make_scenario_env(LinuxRun(), 99)
            self.assertIn("lvp_icd", linux_verify.make_scenario_env(LinuxRun(gpu="software"), 99)["VK_ICD_FILENAMES"])

    def test_build_bakes_shaders(self) -> None:
        """실행은 셰이더를 컴파일하지 않는다 — build 가 굽지 않으면 모든 체인이 첫 패스의 PSO 에서 멈춘다. 굽기가 지면 build 가 진다."""
        with tempfile.TemporaryDirectory() as folder:
            build = Path(folder) / "build"
            for name, text in (("Linux-Debug/CMakeCache.txt", "VCPKG_INSTALLED_DIR:PATH=installed\n"), ("Linux-Release/built-tree.txt", ""), ("Linux-Release.build.log", "")):
                (build / name).parent.mkdir(parents=True, exist_ok=True)
                (build / name).write_text(text, encoding="utf-8")
            for warm_code in (0, 3):
                shell = mock.Mock(side_effect=lambda command, **_: subprocess.CompletedProcess(command, warm_code if "--cook-shaders" in command else 0, stdout=""))
                fakes = {"CLONE": folder, "RELEASE": f"{build}/Linux-Release", "BUILT_TREE": f"{build}/Linux-Release/built-tree.txt", "VERIFY_LOGS": folder, "sync_clone": mock.Mock(return_value=mock.Mock(label="abc")),
                         "make_configure_command": mock.Mock(return_value="configure"), "run_in_shell": shell, "record_failures": mock.Mock()}
                with self.subTest(warm_code=warm_code), mock.patch.multiple(linux_verify, **fakes), contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(linux_verify.build_clone(LinuxRun()), warm_code)
                    self.assertIn("-cook-development-shaders", shell.call_args.args[0])

    def test_log_checks(self) -> None:
        assert evaluate_fuzz_log('INFO: Loaded 3 modules\n==1==ERROR: AddressSanitizer: heap-buffer-overflow') == 'ERROR: AddressSanitizer'
        assert evaluate_fuzz_log('INFO: Loaded 1 modules   (10 inline 8-bit counters)').startswith('coverage reaches only')
        assert evaluate_fuzz_log('INFO: Loaded 4 modules   (99 inline 8-bit counters)\nDone 2000 runs') is None
        # 끝 줄 — 마지막 것을 읽고, 없으면 None(크래시는 통과가 아니다).
        assert read_last_result_line('x\n[Info] [Scenario] SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2\n') == 'SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2'
        assert read_last_result_line('TEST_RESULT=FAILED run=1 failed=1 skipped=0\nTEST_RESULT=PASSED run=3 failed=0 skipped=0') == 'TEST_RESULT=PASSED run=3 failed=0 skipped=0'
        assert read_last_result_line('[==========] 3 case run(s)') is None
        assert read_last_result_line('TEST_RESULT=PASSED run=1 failed=0 skipped=0\nSCENARIO_RESULT=SKIPPED stages=1 failed=0 notRun=0', 'TEST_RESULT').startswith('TEST_RESULT=')
        assert is_passed_result('SCENARIO_RESULT=SKIPPED stages=1 failed=0 notRun=0') and not is_passed_result('TEST_RESULT=SKIPPED run=0 failed=0 skipped=0')
        assert not is_passed_result('SCENARIO_RESULT=LOAD_ERROR stages=1 failed=1 notRun=0')
        # 에디터 자체 테스트의 끝 줄은 제 종류로 읽힌다 — 안의 `TEST_RESULT=` 를 단위 실행의 끝 줄로 읽지 않는다.
        editor_line = '[Info] [Editor] EDITOR_TEST_RESULT=FAILED run=3 failed=1 skipped=0'
        assert read_last_result_line(editor_line) == 'EDITOR_TEST_RESULT=FAILED run=3 failed=1 skipped=0'
        assert read_last_result_line(editor_line, 'TEST_RESULT') is None
        assert not is_passed_result('EDITOR_TEST_RESULT=FAILED run=3 failed=1 skipped=0') and is_passed_result('EDITOR_TEST_RESULT=PASSED run=3 failed=0 skipped=0')


    def run_action(self, action: str, arguments: list[str], **fakes: object) -> tuple[int | str, str]:
        """(종료 코드 — 예외면 그 이름, 마지막 줄). 자식 · 클론은 가짜다."""
        defaults = {"build_clone": 0, "run_job": 0, "run_chain_action": 0, "run_chains": [[]], "configure_and_build": 0, "run_in_shell": subprocess.CompletedProcess("", 0), "sync_clone": None, "make_configure_command": "",
                    "read_head_commit": "abc", "read_built_tree": "abc", "record_failures": None, "read_linux_chains": CHAINS}
        output = io.StringIO()
        with contextlib.ExitStack() as stack, contextlib.redirect_stdout(output), mock.patch.object(linux_verify.output, "run_child", return_value=ProcessResult(return_code=0)):
            for name, value in {**defaults, **fakes}.items():
                category = {"side_effect": value} if isinstance(value, (list, BaseException)) else {"return_value": value}
                _patch_each_module(stack, name, **category)
            try:
                code: int | str = ACTIONS[action](LinuxRun.for_action("dzn", action, arguments), arguments)
            except (RuntimeError, SystemExit) as error:
                code = type(error).__name__
        return code, output.getvalue().splitlines()[-1]

    def test_every_failure_ends_with_the_final_line(self) -> None:
        failed = subprocess.CompletedProcess("", 5)
        for action, arguments, fakes, want in (
            ("all", [], {}, (0, "LINUX_OK=abc")),
            ("all", [], {"read_built_tree": "abc+modified.1"}, (0, "LINUX_UNCOMMITTED_OK=abc+modified.1")),
            ("all", [], {"build_clone": 7}, (7, "LINUX_FAILED")),
            ("all", [], {"run_job": [0, 4]}, (1, "LINUX_FAILED")),
            ("all", [], {"run_chains": [["editor"]]}, (1, "LINUX_FAILED")),
            ("all", [], {"build_clone": RuntimeError("git")}, ("RuntimeError", "LINUX_FAILED")),
            ("all", [], {"run_chains": SystemExit("no build")}, ("SystemExit", "LINUX_FAILED")),
            ("sanitize", ["thread"], {}, (0, "SANITIZE_OK=thread")),
            ("sanitize", [], {"run_fuzz": (0, "FUZZ_OK")}, (0, "SANITIZE_OK=address")),
            ("sanitize", [], {"run_fuzz": (1, "FUZZ_FAILED=A")}, (1, "SANITIZE_FAILED=fuzz")),
            ("sanitize", [], {"configure_and_build": 1}, (1, "SANITIZE_FAILED=address")),
            ("sanitize", ["thread"], {"run_in_shell": failed}, (5, f"SANITIZE_FAILED=thread - {linux_verify.VERIFY_LOGS}/lt.sanitize.log")),
            ("sanitize", ["memory"], {}, (2, "sanitize 는 address 또는 thread 다: memory")),
            ("sanitize", [], {"sync_clone": RuntimeError("git")}, ("RuntimeError", "SANITIZE_FAILED")),
            ("fuzz", ["A"], {"configure_and_build": 1}, (1, "FUZZ_FAILED")),
            ("fuzz", ["A"], {"sync_clone": RuntimeError("git")}, ("RuntimeError", "FUZZ_FAILED")),
            ("server", [], {"run_cmake": ProcessResult(return_code=0)}, (0, "SERVER_OK=abc")),
            ("server", [], {"run_cmake": ProcessResult(return_code=3)}, (3, "SERVER_FAILED")),
        ):
            with self.subTest(action=action, fakes=fakes):
                self.assertEqual(self.run_action(action, arguments, **fakes), want)

    def test_server_runs_the_replay_session_last(self) -> None:
        with mock.patch.object(linux_verify.output, "run_child", return_value=ProcessResult(return_code=0)) as run:
            self.lines("server", [], run_cmake=ProcessResult(return_code=0))
        self.assertEqual(run.call_args.args[0][2:], ["replay-session", "run", "--preset", linux_verify.LINUX_RELEASE_SERVER_PRESET])

    def test_all_records_failed_names_and_only_option(self) -> None:
        """all 은 빌드 뒤 지면 통과하지 못한 이름(unit · server · 체인)을 LINUX_FAILED_TESTS= 줄에 찍고, --only= 는 그 이름만 돈다(앞 실행의 진 기록을 잇는 preflight 의 linux 칸)."""
        every = ["unit", "server", *CHAINS]
        self.assertEqual(linux_verify.split_only_option(["--record"], CHAINS), (["--record"], tuple(every)))
        self.assertEqual(linux_verify.split_only_option(["--only=editor,unit", "--record"], CHAINS), (["--record"], ("unit", "editor")), "차례는 all 의 차례")
        for broken in (["--only=nowhere"], ["--only="]):
            with self.subTest(arguments=broken), self.assertRaises(SystemExit):
                linux_verify.split_only_option(broken, CHAINS)
        line = self.lines("all", [], run_job=[0, 4])
        self.assertIn(f"LINUX_FAILED_TESTS=server {' '.join(CHAINS)}", line, "CPU 일이 지면 돌지 않은 체인도 통과하지 못한 것이다")
        self.assertIn("LINUX_FAILED_TESTS=editor", self.lines("all", [], run_chains=[["editor"]]))
        self.assertFalse(any(text.startswith("LINUX_FAILED_TESTS=") for text in self.lines("all", [], build_clone=7)), "빌드가 지면 이름을 찍지 않는다(칸을 지워 전체를 돈다)")
        with mock.patch.object(linux_verify, "run_job", return_value=0) as run_job, mock.patch.object(linux_verify, "run_chains", return_value=[]) as run_chains:
            self.assertEqual(self.lines("all", ["--only=server,editor"], run_job=run_job, run_chains=run_chains)[-1], "LINUX_OK=abc")
        self.assertEqual(run_job.call_count, 1, "고른 CPU 일만")
        self.assertEqual(run_chains.call_args.args[1], ["editor"], "고른 체인만")

    def test_linux_chains_come_from_the_ctest_label(self) -> None:
        """all 이 도는 체인은 라벨 linux-chain 항목이다 — 손 목록이 아니라 빌드의 ctest 가 정한다."""
        def shell(tests: list[dict], returncode: int = 0) -> subprocess.CompletedProcess:
            return subprocess.CompletedProcess("", returncode, json.dumps({"tests": tests}), "")
        listed = [{"name": "Scenario.editor", "command": ["App"]}, {"name": "Scenario.hub.shooter3d", "command": ["App"]}, {"name": "Scenario.off"}]
        with mock.patch.object(linux_verify, "run_in_shell", return_value=shell(listed)) as run_in_shell:
            self.assertEqual(linux_verify.read_linux_chains(), ("editor", "hub.shooter3d"), "명령이 없는(꺼 둔) 항목은 뺀다")
        self.assertIn("-L '^linux-chain$' -FA .", run_in_shell.call_args.args[0], "고정 단계(Import.assets)를 목록에 끼우지 않는다 — 끼면 체인이 아닌 이름이라 멈춘다")
        for broken in (shell([]), shell([{"name": "Other.x", "command": ["App"]}]), shell(listed, returncode=8)):
            with self.subTest(broken=broken), mock.patch.object(linux_verify, "run_in_shell", return_value=broken), self.assertRaises(SystemExit):
                linux_verify.read_linux_chains()

    def lines(self, action: str, arguments: list[str], **fakes: object) -> list[str]:
        """run_action 과 같되 모든 출력 줄."""
        defaults = {"build_clone": 0, "run_job": 0, "run_chains": [[]], "sync_clone": None, "make_configure_command": "", "read_head_commit": "abc", "read_built_tree": "abc", "record_failures": None,
                    "read_linux_chains": CHAINS}
        output = io.StringIO()
        with contextlib.ExitStack() as stack, contextlib.redirect_stdout(output):
            for name, value in {**defaults, **fakes}.items():
                if isinstance(value, mock.Mock):
                    continue
                category = {"side_effect": value} if isinstance(value, (list, BaseException)) else {"return_value": value}
                _patch_each_module(stack, name, **category)
            ACTIONS[action](LinuxRun.for_action("dzn", action, arguments), arguments)
        return output.getvalue().splitlines()

    def test_failures_go_to_the_summary_with_a_rerun_command(self) -> None:
        from verify.verify_record import read_failures
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").mkdir()
            # 단위: 보고의 진 케이스마다 한 줄 + 그 케이스만 도는 명령, 보고가 없으면 로그의 첫 문제 줄로 한 줄
            (root / "u.json").write_text(json.dumps(make_test_report(ReportType.UnitTest, {}, [{"name": "A.ok", "result": "Passed"},
                                                                                             {"name": "A.bad", "result": "Failed", "failureType": "Timeout", "failures": ["t.cpp(3): slow"]}])),
                                         encoding="utf-8")
            (root / "s.log").write_text("[ RUN ] X\n==1==ERROR: AddressSanitizer: heap-use-after-free\n", encoding="utf-8")
            run = LinuxRun()
            with mock.patch.dict("os.environ", {linux_verify.GIT_SOURCE_ENV: str(root / ".git")}):
                linux_verify.record_unit_failures(run, "Release 단위", str(root / "u.log"), "cd R && ./Bin/App --test")
                linux_verify.record_unit_failures(run, "sanitize address", str(root / "s.log"), "cd A && ./Bin/App --test")
            # 체인: 진 단계는 부모 보고가 정한 단계 보고에서, 보고 없이 끝난 단계는 부모 보고가 지은 Crash 로 한 줄, 다시 돌릴 명령은 rerun <체인>
            reports = root / "per-backend-1"
            reports.mkdir()
            (reports / "parent.json").write_text(json.dumps(make_test_report(ReportType.ScenarioParent, {"scenario": "a.xml,b.xml"}, [
                {"name": "vk", "result": "crashed", "exitCode": -11, "log": "", "report": str(reports / "vk.json"), "startedAtUnixMs": 1,
                 "stages": [{"path": "a.xml", "name": "a"}, {"path": "b.xml", "name": "b"}]}])), encoding="utf-8")
            (reports / "vk.1.json").write_text(json.dumps(make_scenario_report({"name": "a", "result": "Failed", "backend": "vk", "startedAtUnixMs": 2,
                                                                                "failureType": "GoldenMismatch", "reason": "differs"})), encoding="utf-8")
            with mock.patch.object(linux_verify.app_run, "read_chain_stages", return_value=["a.xml", "b.xml"]), \
                    mock.patch.object(linux_verify.scenario_bisect, "read_scenario_name", side_effect=lambda path: path[0]), \
                    mock.patch.object(linux_verify.scenario_bisect, "find_latest_per_backend_folder", return_value=reports):
                chain = linux_verify.collect_chain_failures(run, "editor", [], "rc=1", "c.out")
            with mock.patch.object(linux_verify.scenario_bisect, "find_latest_per_backend_folder", return_value=None), \
                    mock.patch.object(linux_verify.app_run, "read_chain_stages", return_value=[]):
                crashed = linux_verify.collect_chain_failures(run, "editor", [], "rc=139 · Segmentation fault", "c.out")
            got = [(failure.item, failure.category, failure.reason, failure.rerun) for failure in read_failures(root)]
        self.assertEqual(got, [("A.bad", "Timeout", "t.cpp(3): slow", f"wsl -d {linux_verify.DISTRO} -- bash -c 'cd R && ./Bin/App --test --test-filter=A.bad'"),
                               ("sanitize address", "Exit", "==1==ERROR: AddressSanitizer: heap-use-after-free", LinuxRun().rerun)])
        self.assertEqual([(failure.item, failure.category, failure.rerun) for failure in chain],
                         [("a", "GoldenMismatch", "py -3 -m Scripts linux-verify rerun editor"), ("b", "Crash", "py -3 -m Scripts linux-verify rerun editor")])
        self.assertEqual([(failure.item, failure.reason, failure.log) for failure in crashed], [("Scenario.editor", "rc=139 · Segmentation fault", "c.out")])

    def test_time_limits_come_from_the_table(self) -> None:
        """시나리오 실행 시한은 Config/Dev/TimeLimits.json 의 `_scripts` 값이고, 명령줄은 단계 묶음 함수(`make_stage_run_command`) 하나가 짠다."""
        sections = read_time_limit_sections()["_scripts"]
        with mock.patch.object(linux_verify, "run_process", return_value=ProcessResult(return_code=0)) as run:
            self.assertEqual(linux_verify.run_stage_set(["focus_loss"], {}, "x_stages"), 0)
        command = run.call_args.args[0]
        self.assertEqual(run.call_args.kwargs["timeout_seconds"], sections["_linuxStageSetSeconds"])
        self.assertIn("-scenario=dev/editor/automation/engine/editor/focus_loss.scenario.xml", command)
        self.assertEqual(command.count("-scenario-keep-going"), 1)
        self.assertIn("-scenario-backends=vk", command)
        source = "".join(Path(module.__file__).read_text(encoding="utf-8") for module in LINUX_MODULES)
        self.assertNotRegex(source, r"timeout[ ',]+\d", "시한 숫자를 코드에 적지 않는다 — TimeLimits.json 의 `_scripts` 칸을 쓴다")

    def test_chain_result_reads_the_parent_report(self) -> None:
        """체인 · 단계 묶음의 판정은 부모 보고(JSON) 하나다. 로그 문구와 무관하게 진 단계 · 보고 없는 단계(크래시)는 지고, 보고가 없으면 진다."""
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()) as output:
            root = Path(folder)
            self.assertEqual(linux_verify.report_chain_failures(_write_parent_report(root / "pass", {"a": "Passed", "b": "Skipped"})), 0)
            self.assertEqual(linux_verify.report_chain_failures(_write_parent_report(root / "fail", {"a": "Passed", "b": "Failed"})), 1)
            self.assertEqual(linux_verify.report_chain_failures(_write_parent_report(root / "crash", {"a": "Passed", "b": None})), 1)
            self.assertEqual(linux_verify.report_chain_failures(root / "none" / "parent.json"), 1)
            self.assertEqual(linux_verify.report_chain_failures(None), 1)
        self.assertIn("vk b: GoldenMismatch - differs", output.getvalue())

    def test_shell_line_fails_with_its_pipe(self) -> None:
        """셸 줄은 pipefail 로 돈다 — `ctest … | tail -n 1` 이 진 ctest 를 tail 의 0 으로 덮지 않는다(임포트 대조가 진 빌드가 LINUX_OK 였다)."""
        with mock.patch.object(linux_verify.subprocess, "run", return_value=subprocess.CompletedProcess("", 0)) as run:
            linux_verify.run_in_shell("ctest -L x 2>&1 | tail -n 1")
        self.assertTrue(run.call_args.args[0].startswith("set -o pipefail; "), run.call_args.args[0])
        if Path("/bin/bash").is_file():   # Linux CTest 에서는 실제 bash 로도 본다
            self.assertNotEqual(run_process(["/bin/bash", "-c", linux_verify.make_shell_line("false | tail -n 1")]).return_code, 0)

    def test_stop_finds_the_runner_by_command(self) -> None:
        """조율자는 `python3 <저장소>/Scripts linux-verify …` 로 돈다 — 파일 이름(linux_verify.py)만 찾으면 stop 이 그것을 끝내지 못했다."""
        self.assertTrue(linux_verify.is_run_command("python3 /home/u/lt/Scripts linux-verify --gpu dzn all "))
        self.assertTrue(linux_verify.is_run_command("python3 /home/u/lt/Scripts/verify/linux_verify.py chain editor "))
        self.assertTrue(linux_verify.is_run_command("./App -scenario=a "))
        self.assertFalse(linux_verify.is_run_command("python3 /home/u/lt/Scripts lint "))
        self.assertFalse(linux_verify.is_run_command("bash -c echo linux-verify-notes "))

    def test_run_values_are_passed_not_global(self) -> None:
        """실행 값(드라이버 · 단계 이름 · 다시 돌릴 명령)은 `LinuxRun` 하나로 넘긴다. 모듈 전역을 고쳐 쓰지 않는다."""
        run = LinuxRun.for_action("software", "all", ["--record"])
        self.assertEqual((run.failure_stage, run.rerun), ("linux", "py -3 -m Scripts linux-verify --gpu software all --record"))
        self.assertEqual(run.make_command("rerun", "editor"), "py -3 -m Scripts linux-verify --gpu software rerun editor")
        self.assertEqual(LinuxRun.for_action("dzn", "chain", ["editor"]).failure_stage, "linux-verify chain")
        for module in LINUX_MODULES:
            self.assertNotRegex(Path(module.__file__).read_text(encoding="utf-8"), r"\n\s+global ", module.__name__)

    def test_jobs_limit_reaches_every_build(self) -> None:
        """`--jobs` 는 Release · 새니타이저 빌드 줄에 그대로, 단위 실행과 겹치는 서버 빌드에 절반으로 닿는다. 주지 않으면 그 기계의 코어 수다."""
        self.assertEqual(linux_verify.make_build_command("/b", 6, ["App"]), "ninja -C /b -k 0 -j 6 App")
        self.assertGreaterEqual(LinuxRun.for_action("dzn", "build", []).jobs, 1)
        run = LinuxRun.for_action("dzn", "all", ["--only=server"], 6)
        shell, job = mock.Mock(return_value=subprocess.CompletedProcess("", 0)), mock.Mock(return_value=0)
        fakes = {"make_configure_command": mock.Mock(return_value="configure"), "build_clone": mock.Mock(return_value=0), "read_linux_chains": mock.Mock(return_value=CHAINS),
                 "read_built_tree": mock.Mock(return_value="abc"), "run_in_shell": shell, "run_job": job}
        with contextlib.ExitStack() as stack:
            for name, fake in fakes.items():
                _patch_each_module(stack, name, new=fake)
            stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            self.assertEqual(linux_verify.configure_and_build(run, "Linux-Debug-ASan", ["App"]), 0)
            self.assertEqual(ACTIONS["all"](run, ["--only=server"]), 0)
        self.assertIn(" -k 0 -j 6 App ", shell.call_args.args[0])
        server_build = next(command for title, command, _, _ in job.call_args.args[1] if title == "서버 빌드")
        self.assertIn(" -k 0 -j 3 ", server_build)


if __name__ == "__main__":
    unittest.main()
