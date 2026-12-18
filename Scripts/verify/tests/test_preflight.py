"""
묶음 검증(`preflight.py`) — 단계 클래스마다 명령 조립 · 건너뛰기 판정 · 실패 때 끝 줄, 실행기의 차례 · 겹침 · 기록.

실행: python -X utf8 Scripts/verify/tests/test_preflight.py (CTest `Scripts.Preflight`). 빌드 · 테스트를 띄우지 않는다(자식 자리를 가짜로 바꾼다).
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import threading
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Callable, Sequence
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import verify_config  # noqa: E402
from common.automation_report_keys import ReportKind, make_scenario_report, make_test_report  # noqa: E402
from common.condition_wait import wait_until  # noqa: E402
from common.host_platform import is_process_alive, read_available_commit_bytes  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import CancellationToken, run_process  # noqa: E402
from common.time_limits import read_script_time_limit  # noqa: E402
from verify import preflight_stages  # noqa: E402
from verify.preflight_run import (  # noqa: E402
    NINJA_DENIED_TEXT, SCRIPTS, BackgroundStage, Job, PreflightParams, PreflightRun, StageContext, Stage, StageFailedError, TimeLimit, collect_results, count_out_of_memory, list_failed_ctest, list_start_names,
)
from verify.preflight_stages import (  # noqa: E402
    AppStartup, ChangedStage, CppSyntaxJob, CpuStage, FlakyStage, GpuReleaseStage, ImportedAssets, LintJob, LinuxStage, LoadStage, SanitizeStage, SanitizerCpuJob, ServerUnitJob, ExtensionTestsJob, ShaderWarmJob,
    DebugBuildJob, ShippingBuildJob, StlStage, TidyStage, TreeStage, list_stages,
)
from verify.changed_tests import ChangedFile, ChangedRun  # noqa: E402
from verify.gpu_scope import GpuPlan  # noqa: E402
from verify.sanitizer_scope import Resume, SanitizerPlan  # noqa: E402
from verify.verify_record import read_failures, reset_failures  # noqa: E402

def wait_process_exit(pid: int, timeout_seconds: float) -> bool:
    return wait_until(lambda: is_process_alive(pid) is False, timeout_seconds)


def make_limit(seconds: float) -> TimeLimit:
    return TimeLimit("_testSeconds", seconds, time.monotonic() + seconds)


SHA = "a" * 40
OK_LINE = f"WINDOWS_OK={SHA} (시작 단계 build, gpu-release 전체 · 뺀 항목 0)"   # FakeShell 의 gpu-release 는 전체 · 뺀 것 없음이다
Fails = Callable[[str], bool]


class FakeShell(StageContext):
    """자식을 띄우지 않고 부른 줄을 모은다 — `fails` 가 참인 줄은 진다. 기록 판정(`verify-history skip`)은 `skipped` 의 이름만 건너뛴다."""

    def __init__(self, root: Path, fails: Fails = lambda line: False, skipped: Sequence[str] = (), **options: object) -> None:
        super().__init__(root, SHA, PreflightParams(**{"start": "build", "ctest_jobs": 6, **options}), "")
        self.fails = fails
        self.skipped = skipped
        self.list_call: list[str] = []
        self.list_line: list[str] = []
        self.list_scope: list[tuple[str, ...]] = []   # find_scope_base 에 넘긴 기록 이름
        self.list_plan_base: list[str | None] = []    # plan_gpu_release 에 넘긴 기준(None 이면 전체)
        self.gpu_plan = GpuPlan(None, (), "가짜")
        self.map_resume: dict[str, tuple[str, tuple[str, ...]]] = {}   # find_resume 이 돌려줄 앞 실행의 기록 칸 → (진 커밋, 진 이름)
        self.list_plan_pending: list[tuple[str, ...]] = []       # plan_gpu_release 에 넘긴 진 이름
        self.sanitizer_plan = SanitizerPlan(None, (), "가짜")     # plan_sanitizer 가 돌려줄 ASan 범위(기본은 전부)
        self.list_sanitizer_call: list[tuple[str | None, Resume | None, Resume | None]] = []   # plan_sanitizer 에 넘긴 (기준, 진 ctest 이름 칸, 진 파일 칸)
        self.output: list[str] = []   # 자식이 로그에 쓰는 줄(`on_line` 에도 차례로 넘긴다)
        self.on_spawn: Callable[[], None] = lambda: None        # 자식이 뜬 직후
        self.after_output: Callable[[], None] = lambda: None    # 줄을 다 쓴 뒤 끝나기 전
        self.stage_records: dict[str, str] = {}                 # read_stage_record 가 돌려줄 통과 기록
        self.use_time_limit(make_limit(3600))                   # 단계 · 갈래를 실행기 없이 바로 부르는 테스트의 시한

    def spawn(self, command: Sequence[str], log: Path | None, cwd: Path, environment: dict[str, str] | None, on_line: Callable[[str], None] | None = None,
              cancellation: CancellationToken | None = None) -> int:
        line = " ".join(command)
        self.list_call.append(line)
        if "verify-history skip" in line:
            return 0 if command[-2] in self.skipped else 1
        self.on_spawn()
        if log is not None:
            log.parent.mkdir(parents=True, exist_ok=True)
            log.write_text("".join(f"{text}\n" for text in self.output), encoding="utf-8")
        for text in self.output if on_line is not None else ():
            on_line(text)
        self.after_output()
        return 1 if self.fails(line) else 0

    def run_script(self, arguments: Sequence[str]) -> int:
        return self.spawn([*SCRIPTS, *arguments], None, self.root, None)

    def spawn_detached(self, command: Sequence[str]) -> None:
        self.list_call.append(" ".join(command))   # 떼어 띄운 자식은 기다리지 않으니 결과도 없다

    def count_ctest_jobs(self, preset: str) -> int:
        return self.options.ctest_jobs   # 이 기계의 남은 메모리와 무관하게 — 동시 수 계산은 MemoryJobsTest 가 본다

    def find_scope_base(self, *records: str) -> str:
        self.list_scope.append(records)   # 기록 파일 · git 없이 — 고르기는 test_verify_record 가 본다
        return "origin/main"

    def read_stage_record(self, record: str) -> str:
        return self.stage_records.get(record, "")

    def find_resume(self, record: str, scope_base: str) -> tuple[str, tuple[str, ...]] | None:
        return self.map_resume.get(record)   # 기록 파일 · git 없이 — 고르기는 test_verify_record 가 본다

    def list_resume_commits(self, stage: str) -> frozenset[str]:
        return frozenset(sha for sha, _ in self.map_resume.values())

    def plan_gpu_release(self, preset: str, base: str | None, list_pending: Sequence[str] = ()) -> GpuPlan:
        self.list_plan_base.append(base)
        self.list_plan_pending.append(tuple(list_pending))
        return self.gpu_plan   # git · 빌드 폴더 없이 — 범위 판정은 test_gpu_scope 가 본다

    def plan_sanitizer(self, preset: str, base: str | None, resume_names: Resume | None, resume_files: Resume | None) -> SanitizerPlan:
        self.list_sanitizer_call.append((base, resume_names, resume_files))
        return self.sanitizer_plan   # git · 빌드 폴더 없이 — 범위 판정은 test_sanitizer_scope 가 본다

    def write_line(self, text: str) -> None:
        self.list_line.append(text)


class PreflightTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.slots = verify_config.CpuSlots(2, self.root / "slots")   # load 단계가 쥐는 토큰 — 이 기계에서 도는 작업자의 토큰과 섞지 않는다
        self.addCleanup(self.slots.close)   # 임시 폴더 정리보다 먼저 돈다(열린 잠금 파일은 Windows 에서 지워지지 않는다)
        patcher = mock.patch.object(preflight_stages, "get_machine_slots", return_value=self.slots)
        patcher.start()
        self.addCleanup(patcher.stop)

    def shell(self, fails: Fails | str = lambda line: False, skipped: Sequence[str] = (), **options: object) -> FakeShell:
        return FakeShell(self.root, (lambda line: fails in line) if isinstance(fails, str) else fails, skipped, **options)

    def run_all(self, shell: FakeShell) -> int:
        with mock.patch.object(preflight_stages, "read_head_commit", return_value=SHA), mock.patch.object(preflight_stages, "list_tree_changes", return_value=[]):
            return PreflightRun(shell, list_stages()).run()

    def commands(self, shell: FakeShell) -> list[str]:
        """단계가 부른 명령 — 실행기의 기록 · 이력 줄을 뺀다."""
        return [line for line in shell.list_call if not any(word in line for word in ("verify-history skip", "verify-history pass", "verify-history clear", "verify-history ok", "verify-history stage", "verify-history ingest", "verify-history failed"))]


class StageTest(PreflightTest):
    """단계 · 갈래 클래스 하나씩."""

    def expect_failure(self, stage: Stage, failing: str, want: str) -> None:
        with self.assertRaises(StageFailedError) as raised:
            stage.run(self.shell(failing))
        self.assertEqual(stage.make_failure(str(raised.exception), SHA), want)

    def test_every_class_is_a_stage_in_file_order(self) -> None:
        list_name = [stage.name for stage in list_stages()]
        self.assertEqual(list_name, ["build", "tidy", "stl", "changed", "cpu", "gpu-release", "load", "flaky", "tree", "linux", "sanitize"])
        self.assertEqual(list_start_names(list_stages()), ["build", "changed", "cpu", "gpu-release", "load", "linux"])
        for stage in list_stages():
            with self.subTest(stage=stage.name):
                self.assertIn(stage.last_start, list_start_names(list_stages()))
                if isinstance(stage, BackgroundStage):
                    self.assertFalse(stage.blocks_push, "떼어 띄우는 단계는 push 를 막지 않는다")

    def test_build(self) -> None:
        shell = self.shell()
        shell.build("P")
        self.assertEqual(shell.list_call, ["cmake --preset P", "cmake --build --preset P -- -k 0"])
        for failing, reason in (("cmake --preset P", "P configure"), ("cmake --build", "P build")):
            with self.assertRaisesRegex(StageFailedError, f"^{reason}$"):
                self.shell(failing).build("P")

    def test_overlapping_builds_share_jobs(self) -> None:
        """겹쳐 도는 빌드는 `-j` 로 논리 코어를 나눠 받고, 끝난(또는 진) 빌드는 세지 않아 뒤의 혼자 도는 빌드는 ninja 기본값이다."""
        shell = self.shell(lambda line: "--preset C" in line and "--build" in line)
        barrier = threading.Barrier(3, timeout=30)   # 셋이 모두 `build` 에 들어온 뒤 -j 를 읽고, 모두 읽은 뒤 끝난다
        shell.on_spawn = barrier.wait

        def build(preset: str) -> None:
            shell.use_time_limit(make_limit(60))
            shell.build(preset)

        with mock.patch("verify.preflight_run.os.cpu_count", return_value=16), ThreadPoolExecutor(3) as pool:
            list_future = [pool.submit(build, preset) for preset in "ABC"]
            with self.assertRaisesRegex(StageFailedError, "^C build$"):
                for future in list_future:
                    future.result()
        self.assertEqual(sorted(line for line in shell.list_call if "--build" in line), [f"cmake --build --preset {preset} -- -k 0 -j 6" for preset in "ABC"])
        shell.on_spawn = lambda: None
        shell.build("P")
        self.assertEqual(shell.list_call[-1], "cmake --build --preset P -- -k 0")

    def test_configure_is_retried_only_for_denied_log_rewrite(self) -> None:
        shell = self.shell()
        with mock.patch("verify.preflight_run.read_lines", return_value=[NINJA_DENIED_TEXT]):
            shell.fails = lambda line: line == "cmake --preset P" and shell.list_call.count(line) == 1
            shell.build("P")
        self.assertEqual(shell.list_call.count("cmake --preset P"), 2)

    def test_run_tests_records_failed_runs_and_excludes_quarantine(self) -> None:
        shell = self.shell("ctest -j")
        shell.quarantine_exclude = "^(A)$"
        self.assertFalse(shell.run_tests("P", "all", "-LE", "^load$"))
        self.assertEqual(shell.list_call, ["ctest -j6 --output-on-failure -E ^(A)$ -LE ^load$",
                                           f"py -3 -m Scripts verify-history ingest build/P/Bin/Saved/Automation --commit {SHA} --kind verify --since build/P/Testing/Logs/verify.ctest.all.log.start"])
        self.assertFalse(self.shell("ingest").run_tests("P", "all"))
        self.assertTrue(self.shell().run_tests("P", "all"))

    def test_imported_assets(self) -> None:
        shell = self.shell()
        ImportedAssets().prepare(shell)
        self.assertIn("ctest -j6 --output-on-failure -L import", shell.list_call)
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release import$"):
            ImportedAssets().prepare(self.shell("-L import"))

    def test_app_startup_stops_the_stage(self) -> None:
        shell = self.shell()
        AppStartup().prepare(shell)
        self.assertEqual(self.commands(shell), ["py -3 -m Scripts preflight startup-check"])
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release App 기동$"):
            AppStartup().prepare(self.shell("startup-check"))

    def test_jobs(self) -> None:
        (self.root / ShaderWarmJob.folder).mkdir(parents=True)
        (self.root / ShaderWarmJob.folder / "a.shaderrequests").touch()
        for job, want in (
            (LintJob(), ["py -3 -m Scripts lint --all"]),
            (ServerUnitJob(), [f"build/Ninja-Release-Server/Bin/Server.exe --test -unattended --test-report={(self.root / ServerUnitJob.report).as_posix()}"]),
            (ExtensionTestsJob(), ["py -3 -m Scripts vscode-extension test Tools/launch-args Tools/comment-fold"]),
            (SanitizerCpuJob(), ["ctest -j6 --output-on-failure -L nogpu"]),
            (ShaderWarmJob(), ["build/Ninja-Release/Bin/App.exe --cook-shaders -shader-request-dir=build/Ninja-Release/Testing/ShaderRequests -unattended "
                                "-log-file=build/Ninja-Release/Testing/Logs/ShaderWarm.log"]),
            (ShippingBuildJob(), [line for preset in ("Ninja-Shipping", "Ninja-Release-Server", "Ninja-Shipping-Server") for line in (f"cmake --preset {preset}", f"cmake --build --preset {preset} -- -k 0")]
             + ["py -3 -m Scripts preflight shipping-check --skip-build"]),
            (DebugBuildJob(), ["cmake --preset Ninja-Debug", "cmake --build --preset Ninja-Debug -- -k 0"]),
            (CppSyntaxJob(), ["py -3 -m Scripts cpp-syntax-check --changed origin/main"]),
        ):
            with self.subTest(job=job.name):
                shell = self.shell()
                self.assertTrue(job.run(shell))
                self.assertEqual(self.commands(shell), want)
                want_scope = [("cpu",)] if isinstance(job, (ServerUnitJob, SanitizerCpuJob)) else [("cpu.syntax",)] if isinstance(job, CppSyntaxJob) else []
                self.assertEqual(shell.list_scope, want_scope, "이어 돌 진 이름을 읽는 갈래는 단계의 범위 기준을, 바뀐 파일만 보는 갈래는 제 기록의 범위 기준을 본다")
                self.assertFalse(job.run(self.shell(want[-1])), "마지막 명령이 지면 갈래가 진다")

    def test_shader_warm_without_requests_has_nothing_to_do(self) -> None:
        shell = self.shell()
        self.assertTrue(ShaderWarmJob().run(shell))
        self.assertEqual(shell.list_call, [])

    def test_server_job_checks_shipping_only_when_build_record_is_skipped(self) -> None:
        """build 를 --from 이 건너뛰고 기록도 덮지 못했을 때(면제)만 배포를 짓고 띄운다. 기록이 덮었으면 --from 이어도 다시 하지 않는다."""
        for start in ("build", "cpu"):
            with self.subTest(start=start):
                shell = self.shell(start=start)
                self.assertTrue(ServerUnitJob().run(shell))
                self.assertFalse(any("shipping-check" in line for line in shell.list_call))
        shell = self.shell(start="cpu")
        shell.skipped_records.append("build")
        self.assertTrue(ServerUnitJob().run(shell))
        self.assertEqual(shell.list_call[-1], "py -3 -m Scripts preflight shipping-check")
        shell = self.shell("shipping-check", start="cpu")
        shell.skipped_records.append("build")
        self.assertFalse(ServerUnitJob().run(shell))

    def test_sanitizer_job_counts_unit_shard_reports_only(self) -> None:
        folder = self.root / "build/Ninja-Release-ASan/Testing/Reports"
        folder.mkdir(parents=True)
        app = self.root / "build/Ninja-Release-ASan/Bin/App.exe"
        app.parent.mkdir(parents=True)
        app.write_bytes(b"")
        for name, count in (("UnitTests.0", 3), ("UnitTests.1", 4), ("UnitTests.Hub", 100), ("UnitTests", 1000)):
            (folder / f"{name}.json").write_text(json.dumps(make_test_report(ReportKind.UnitTest, {"runCount": count, "failedCount": 0}, [])), encoding="utf-8")
        built = app.stat().st_mtime
        os.utime(folder / "UnitTests.json", (built - 60, built - 60))   # 몫을 나누기 전 옛 빌드가 남긴 보고 — 빼야 한다
        shell = self.shell()
        SanitizerCpuJob().run(shell)
        self.assertEqual(shell.list_line[-1], "App --test: 7 case run(s), 0 failed, 0 skipped (2 report(s))")

    def test_tidy_detached_body_leaves_result_line_and_record_only(self) -> None:
        """떼어 낸 tidy 는 범위 기준을 tidy 통과 기록에서 고르고, 결과를 제 로그 끝 줄 · 통과 기록에만 남긴다(실패 요약에 쓰지 않는다 — 다음 실행이 비운 표에 섞이지 않게)."""
        self.assertEqual(TidyStage().make_command(SHA), ["py", "-3", "-m", "Scripts", "preflight", "tidy", "--sha", SHA])
        for failing, want in (("", f"TIDY_RESULT=PASSED sha={SHA} 진단 2 exit=0"), ("Scripts tidy", f"TIDY_RESULT=FAILED sha={SHA} 진단 2 exit=1")):
            with self.subTest(failing=failing):
                reset_failures(self.root)
                shell = self.shell(failing) if failing else self.shell()
                shell.output = ["[tidy] 동시 4", "[tidy] TU 3, 진단 2(오류 0), 실패한 TU 0, 걸린 1 초"]
                self.assertEqual(TidyStage().run_detached(shell), 1 if failing else 0)
                self.assertEqual(shell.list_scope, [("tidy",)], "범위 기준은 tidy 의 통과 기록")
                self.assertEqual(TidyStage().read_last_result(self.root), f"{want} · 다시: py -3 -m Scripts tidy --changed origin/main")
                self.assertEqual(any("verify-history pass tidy" in line for line in shell.list_call), not failing, "진 tidy 는 기록을 옮기지 않는다")
                self.assertTrue(any(f"verify-history stage tidy --commit {SHA} --result {'failed' if failing else 'passed'}" in line for line in shell.list_call))
                self.assertEqual(read_failures(self.root), [])
        self.assertEqual(TidyStage().read_last_result(self.root / "none"), "", "로그가 없으면 빈 글")

    def test_stl_detached_body_builds_and_leaves_result_line(self) -> None:
        self.assertEqual(StlStage().make_command(SHA), ["py", "-3", "-m", "Scripts", "preflight", "stl", "--sha", SHA])
        for failing, result, code in (("", "PASSED", 0), ("--build --preset Ninja-Release-STL", "FAILED", 1)):
            with self.subTest(failing=failing):
                reset_failures(self.root)
                shell = self.shell(failing) if failing else self.shell()
                self.assertEqual(StlStage().run_detached(shell), code)
                self.assertEqual(StlStage().read_last_result(self.root), f"STL_RESULT={result} sha={SHA} exit={code} · 다시: cmake --build --preset Ninja-Release-STL")
                self.assertEqual(read_failures(self.root), [], "떼어 낸 STL 빌드의 실패는 본 실행의 실패 요약에 섞지 않는다(push 를 막지 않는 단계다)")

    def test_real_detached_child_runs_without_being_waited(self) -> None:
        marker = self.root / "detached.done"
        go = self.root / "detached.go"
        shell = StageContext(Path(__file__).parent, SHA, PreflightParams("build", 1), "")   # 자식의 작업 폴더 — 임시 폴더면 자식이 끝나기 전 정리가 지운다
        # 자식은 테스트가 신호 파일을 둘 때까지 끝나지 않는다 — 띄운 쪽이 자식을 기다렸다면 여기서 돌아오지 못한다.
        # 다 쓰고 닫은 뒤 이름을 바꾼다. 표지에 바로 쓰면 자식이 닫기 전에 존재가 참이 되어 임시 폴더 정리가 열린 파일에서 진다(WinError 32).
        child = (f"import os, pathlib, time\ngo = pathlib.Path({str(go)!r})\nwhile not go.exists(): time.sleep(0.01)\n"
                 f"written = pathlib.Path({str(marker.with_suffix('.tmp'))!r})\nwritten.write_text('x')\nos.replace(written, {str(marker)!r})")
        shell.launch_detached([sys.executable, "-c", child])
        self.assertFalse(marker.exists(), "띄우고 곧바로 돌아온다")
        go.write_text("go")
        self.assertTrue(wait_until(marker.exists, 30), "떼어 낸 자식이 끝까지 돌았다")
        dry = self.shell(dry_run=True)
        StageContext.launch_detached(dry, ["a", "b"])
        self.assertEqual(dry.list_line, ["[dry] a b (떼어 띄운다 - 기다리지 않고 push 를 막지 않는다)"])
        failing = self.shell()
        failing.spawn_detached = mock.Mock(side_effect=OSError("없다"))
        failing.launch_detached(["a"])
        self.assertIn("a 를 띄우지 못했다(없다) - 이번 커밋은 다음 실행이 돈다", failing.list_line, "띄우지 못해도 검증은 잇는다")

    def test_stage_rerun_is_the_command_it_ran(self) -> None:
        """범위 기준을 통과 기록에서 고르는 단계는 실패 줄의 다시 돌릴 명령도 그 기준이다(origin/main 고정이면 push 가 밀린 만큼 범위가 는다)."""
        stage, want = ChangedStage(), "py -3 -m Scripts verify-history changed --preset Ninja-Release --base abc123"
        reset_failures(self.root)
        shell = self.shell("verify-history changed")
        shell.enter_stage(stage.name, stage.name, stage.make_rerun())
        with mock.patch.object(shell, "find_scope_base", return_value="abc123"), self.assertRaises(StageFailedError):
            stage.run(shell)
        self.assertEqual(shell.stage_scope[2], want)
        self.assertTrue(all(failure.rerun == want for failure in read_failures(self.root)))

    def test_changed(self) -> None:
        shell = self.shell()
        ChangedStage().run(shell)
        self.assertEqual(shell.list_call, ["py -3 -m Scripts verify-history changed --preset Ninja-Release --base origin/main"])
        self.assertEqual(shell.list_scope, [("changed", "gpu-release")], "gpu-release 통과 커밋도 changed 가 고르는 항목을 모두 돌았다")
        self.expect_failure(ChangedStage(), "changed", f"CHANGED_FAILED sha={SHA} - build/verify.changed.log (cpu · gpu-release 를 시작하지 않는다)")

    def test_gpu_release(self) -> None:
        shell = self.shell()
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), ["ctest -j6 --output-on-failure -LE ^load$"])
        self.assertEqual(shell.list_scope, [("gpu-release",)], "범위 기준은 마지막 gpu-release 통과 커밋이다")
        self.assertEqual(shell.list_plan_base, ["origin/main"], "기본은 바뀐 것만 — 그 기준을 넘긴다")
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA}", shell.list_call, "통과하면 진 기록을 지운다")
        self.assertEqual(shell.stage_notes["gpu-release"], ("전체 · 뺀 항목 0", "gpu-release"))
        self.expect_failure(GpuReleaseStage(), "-LE", f"WINDOWS_FAILED (Ninja-Release ctest) - Linux 를 돌리지 않는다 sha={SHA}")
        shell = self.shell(full=True)
        GpuReleaseStage().run(shell)
        self.assertEqual((shell.list_scope, shell.list_plan_base), ([], [None]), "--full 은 기준을 고르지 않고 전체를 묻는다")

    def test_gpu_release_resume_from_failure(self) -> None:
        """앞 실행이 진 항목이 있으면 범위 기준을 그 진 커밋으로 옮기고 진 이름을 함께 넘긴다. --full 은 잇지 않는다."""
        shell = self.shell()
        shell.map_resume = {"gpu-release": ("b" * 40, ("Scenario.a",))}
        GpuReleaseStage().run(shell)
        self.assertEqual((shell.list_plan_base, shell.list_plan_pending), (["b" * 40], [("Scenario.a",)]))
        shell = self.shell(full=True)
        shell.map_resume = {"gpu-release": ("b" * 40, ("Scenario.a",))}
        GpuReleaseStage().run(shell)
        self.assertEqual((shell.list_plan_base, shell.list_plan_pending), ([None], [()]))

    def test_gpu_release_scope_and_changed_passed(self) -> None:
        """전체면 changed 가 통과시킨 항목을 격리 표와 한 `-E` 로, 범위면 고른 항목만 `-R` 로 돈다. 단계 시간은 범위 실행을 제 이름으로 쌓는다."""
        shell = self.shell()
        shell.quarantine_exclude = "^(Q)$"
        shell.gpu_plan = GpuPlan(None, ("Scenario.a",), "전체")
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), [r"ctest -j6 --output-on-failure -E ^(Q)$|^Scenario\.a$ -LE ^load$"])
        self.assertEqual(shell.stage_notes["gpu-release"][0], "전체 · 뺀 항목 1")
        shell = self.shell()
        shell.gpu_plan = GpuPlan(("UnitTests.0", "Scenario.b"), ("Scenario.a",), "범위")
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), [r"ctest -j6 --output-on-failure -R ^UnitTests\.0$|^Scenario\.b$ -LE ^load$"])
        self.assertEqual(shell.stage_notes["gpu-release"], ("범위(2 항목) · 뺀 항목 1", "gpu-release.scope"))
        shell = self.shell()
        shell.gpu_plan = GpuPlan(None, (), "전체", ("game/b.scenario.xml",))
        list_environment: list[dict[str, str] | None] = []
        original_spawn = shell.spawn
        shell.spawn = lambda command, log, cwd, environment, *rest: (list_environment.append(environment), original_spawn(command, log, cwd, environment, *rest))[1]
        GpuReleaseStage().run(shell)
        skip_file = self.root / "build" / "Ninja-Release" / "Testing" / "verify.skip_scenarios.txt"
        self.assertEqual(skip_file.read_text(encoding="utf-8"), "game/b.scenario.xml\n", "체인에서 뺄 단계를 줄마다 적는다")
        self.assertEqual(list_environment[0]["SW_SCENARIO_SKIP_FILE"], str(skip_file), "ctest 가 App 에 물려줄 환경 변수로 건다")
        self.assertEqual(shell.stage_notes["gpu-release"][0], "전체 · 뺀 항목 0 · 뺀 단계 1")
        shell = self.shell()
        GpuReleaseStage().run(shell)
        self.assertFalse(skip_file.exists(), "뺄 단계가 없으면 앞 실행의 표를 지운다")
        shell = self.shell()
        shell.gpu_plan = GpuPlan((), ("Scenario.a",), "범위")
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), [], "changed 가 범위 항목을 모두 통과시켰으면 ctest 를 띄우지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA}", shell.list_call)
        for dry_run in (False, True):
            shell = self.shell(dry_run=dry_run)
            with mock.patch.object(shell, "plan_gpu_release", side_effect=RuntimeError("빌드 폴더가 없다")):
                if dry_run:
                    GpuReleaseStage().run(shell)
                    self.assertIn("[dry] ctest -j6 --output-on-failure -LE ^load$ > Testing/Logs/verify.ctest.all.log", shell.list_line, "--dry-run 은 전체로 찍는다")
                else:
                    with self.assertRaisesRegex(StageFailedError, "범위를 정하지 못했다"):
                        GpuReleaseStage().run(shell)

    def test_gpu_release_records_failed_names(self) -> None:
        summary = ["The following tests FAILED:", "\t 12 - Scenario.login (Failed)", "\t 40 - UnitTests.3 (Timeout)", "Errors while running CTest"]
        with mock.patch("verify.preflight_run.read_lines", return_value=summary):
            shell = self.shell("ctest -j")
            with self.assertRaises(StageFailedError):
                GpuReleaseStage().run(shell)
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA} Scenario.login UnitTests.3", shell.list_call)
        self.assertEqual(list_failed_ctest(["The following tests FAILED:", "  3 - A (Failed)", "x", "  4 - B (Failed)"]), ["A"], "요약 밖의 줄은 보지 않는다")
        shell = self.shell()
        shell.map_resume = {"cpu.nogpu": ("b" * 40, ("UnitTests.3",))}
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), ["ctest -j6 --output-on-failure -LE ^load$"], "다른 칸의 진 기록은 gpu-release 범위를 바꾸지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA}", shell.list_call, "통과하면 칸을 지운다")

    def test_sanitizer_job_records_failed_names_and_resume_runs_only_failed(self) -> None:
        """ASan nogpu 도 gpu-release 와 같은 꼴로 진 ctest 이름을 cpu.nogpu 칸에 적고, 앞 실행의 두 칸(ctest 이름 · 파일)을 범위에 넘긴다. 범위가 고른 이름만 -R 로 돈다."""
        summary = ["The following tests FAILED:", "\t 7 - UnitTests.3 (Failed)"]
        base = "b" * 40
        with mock.patch("verify.preflight_run.read_lines", return_value=summary):
            shell = self.shell("ctest -j")
            self.assertFalse(SanitizerCpuJob().run(shell))
            self.assertIn(f"py -3 -m Scripts verify-history failed cpu.nogpu {SHA} UnitTests.3", shell.list_call)
            shell = self.shell("ctest -j")
            shell.map_resume = {"cpu.nogpu": (base, ("UnitTests.3",)), "cpu.nogpu.files": (base, ("Test/Unit/Engine/A/TestA.cpp",))}
            shell.sanitizer_plan = SanitizerPlan(("UnitTests.3",), (), "가짜")
            self.assertFalse(SanitizerCpuJob().run(shell))
        self.assertEqual(shell.list_sanitizer_call, [("origin/main", shell.map_resume["cpu.nogpu"], shell.map_resume["cpu.nogpu.files"])], "두 칸을 모두 범위에 넘긴다")
        self.assertEqual(self.commands(shell), [r"ctest -j6 --output-on-failure -R ^UnitTests\.3$"])
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.nogpu {SHA} UnitTests.3", shell.list_call, "다시 져도 진 기록은 이 커밋에 적는다")
        shell = self.shell()
        self.assertTrue(SanitizerCpuJob().run(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.nogpu {SHA}", shell.list_call, "통과하면 칸을 지운다")
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.nogpu.files {SHA}", shell.list_call, "좁힌 실행이 없으면 파일 칸도 지운다")
        self.assertEqual(SanitizerCpuJob().failed_record, f"{CpuStage.record}.{SanitizerCpuJob.record}")
        self.assertTrue(SanitizerCpuJob().files_record.startswith(f"{CpuStage.record}."), "cpu 칸이어야 list_resume_commits 가 통과한 하위 일을 건너뛴다")

    def test_sanitizer_job_full_ignores_scope_and_resume(self) -> None:
        """--full 은 범위 기준 · 앞 실행 기록을 보지 않고 ctest -L nogpu 전부를 돈다. --dry-run 은 기준만 고르고 기록은 잇지 않는다."""
        shell = self.shell(full=True)
        shell.map_resume = {"cpu.nogpu": ("b" * 40, ("UnitTests.3",))}
        self.assertTrue(SanitizerCpuJob().run(shell))
        self.assertEqual((shell.list_scope, shell.list_sanitizer_call), ([], [(None, None, None)]))
        self.assertEqual(self.commands(shell), ["ctest -j6 --output-on-failure -L nogpu"])
        shell = self.shell(dry_run=True)
        shell.map_resume = {"cpu.nogpu": ("b" * 40, ("UnitTests.3",))}
        SanitizerCpuJob().run(shell)
        self.assertEqual(shell.list_sanitizer_call, [("origin/main", None, None)])

    def test_sanitizer_job_with_nothing_in_scope_runs_nothing(self) -> None:
        """바뀐 단위 테스트가 없으면 아무것도 띄우지 않고 두 칸을 지운다."""
        shell = self.shell()
        shell.sanitizer_plan = SanitizerPlan((), (), "바뀐 것 없음")
        self.assertTrue(SanitizerCpuJob().run(shell))
        self.assertEqual(self.commands(shell), [])
        self.assertIn("[범위] 바뀐 것 없음", shell.list_line)
        for record in ("cpu.nogpu", "cpu.nogpu.files"):
            self.assertIn(f"py -3 -m Scripts verify-history failed {record} {SHA}", shell.list_call)

    def test_sanitizer_job_runs_scoped_units_and_records_their_files(self) -> None:
        """좁힌 단위 실행은 ASan App 을 바로 띄우고(ctest 를 거치지 않는다), 진 케이스를 실패 요약에 적고, 그 실행을 고른 바뀐 파일을 cpu.nogpu.files 칸에 적는다."""
        output = self.root / "build/Ninja-Release-ASan/Testing/SanitizerUnits"
        changed = ChangedFile("M", "Test/Unit/Engine/A/TestA.cpp")
        cases = [{"name": "ATest.Leak", "result": "Failed", "failureKind": "Crash", "failures": ["heap-use-after-free"], "file": "Test/Unit/Engine/A/TestA.cpp"},
                 {"name": "ATest.Fine", "result": "Passed"}]
        for failed in (True, False):
            with self.subTest(failed=failed):
                reset_failures(self.root)
                run = ChangedRun("UnitTests", [changed], ["App.exe", "--test", "--test-source=Source/Engine/A/TestA.cpp", f"--test-report={output / 'UnitTests.json'}"], "",
                                 output / "UnitTests.json", 600)
                shell = self.shell("App.exe" if failed else lambda line: False)
                shell.sanitizer_plan = SanitizerPlan((), (run,), "범위")
                report = json.dumps(make_test_report(ReportKind.UnitTest, {"runCount": 2, "failedCount": int(failed)}, cases if failed else cases[1:]))
                # 기록 명령도 spawn 을 지난다 — 잡이 보고 폴더를 비우고 만든 뒤(App 을 띄울 때)부터 보고를 쓴다
                shell.on_spawn = lambda: run.output.write_text(report, encoding="utf-8") if run.output.parent.is_dir() else None
                self.assertEqual(SanitizerCpuJob().run(shell), not failed)
                self.assertEqual(self.commands(shell), [" ".join(run.command)], "ctest 없이 App 하나")
                files_line = f"py -3 -m Scripts verify-history failed cpu.nogpu.files {SHA}" + (f" {changed.path}" if failed else "")
                self.assertIn(files_line, shell.list_call)
                self.assertIn(f"py -3 -m Scripts verify-history failed cpu.nogpu {SHA}", shell.list_call, "ctest 를 돌지 않았으면 ctest 이름 칸을 지운다")
                if failed:
                    self.assertEqual([(failure.item, failure.kind) for failure in read_failures(self.root)], [("UnitTests: ATest.Leak", "Crash")])
                else:
                    self.assertIn("ASan UnitTests: 통과 — 2 케이스", shell.list_line)

    def test_server_unit_records_failed_cases_and_resume_runs_only_failed(self) -> None:
        """server unit 은 보고의 진 케이스 이름을 cpu.server 칸에 적고, 앞 실행의 그 칸이 이어 돌 수 있으면 그 케이스만 --test-filter 로 돈다."""
        report = self.root / ServerUnitJob.report
        cases = [{"name": "SessionTest.Login", "result": "Failed"}, {"name": "SessionTest.Logout", "result": "Passed"}, {"name": "ShardTest.Move", "result": "Failed"}]
        base = "b" * 40
        shell = self.shell("Server.exe")
        shell.on_spawn = lambda: (report.parent.mkdir(parents=True, exist_ok=True),
                                  report.write_text(json.dumps(make_test_report(ReportKind.UnitTest, {}, cases)), encoding="utf-8"))
        self.assertFalse(ServerUnitJob().run(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA} SessionTest.Login ShardTest.Move", shell.list_call)
        shell = self.shell("Server.exe")
        shell.map_resume = {"cpu.server": (base, ("SessionTest.Login", "ShardTest.Move"))}
        self.assertFalse(ServerUnitJob().run(shell))
        self.assertTrue(self.commands(shell)[0].endswith(" --test-filter=SessionTest.Login,ShardTest.Move"), self.commands(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA}", shell.list_call, "보고 없이 지면(크래시) 칸을 지워 다음 실행이 전체를 돈다")
        shell = self.shell()
        self.assertTrue(ServerUnitJob().run(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA}", shell.list_call, "통과하면 칸을 지운다")

    def test_flaky(self) -> None:
        shell = self.shell()
        FlakyStage().run(shell)
        self.assertEqual(shell.list_call, ["py -3 -m Scripts verify-history flaky"])
        self.expect_failure(FlakyStage(), "flaky", f"WINDOWS_FAILED (흔들림이 문턱을 넘었다 - build/verify.flaky.log) - Linux 를 돌리지 않는다 sha={SHA}")

    def test_tree(self) -> None:
        for head, changes, reason in ((SHA, [], None), ("b" * 40, [], "HEAD 가 검증 중에 바뀌었다"), (SHA, [" M a"], "추적 파일이 바뀌었다")):
            with self.subTest(reason=reason), mock.patch.object(preflight_stages, "read_head_commit", return_value=head), \
                    mock.patch.object(preflight_stages, "list_tree_changes", return_value=changes):
                if reason is None:
                    TreeStage().run(self.shell())
                else:
                    with self.assertRaisesRegex(StageFailedError, reason):
                        TreeStage().run(self.shell())
                TreeStage().run(self.shell(dry_run=True))

    LOAD = "ctest -j6 --output-on-failure -L ^load$"
    BUDGET = "py -3 -m Scripts load-budget check --since build/Ninja-Release/Testing/Logs/verify.ctest.load.log.start"

    def run_load(self, list_check_fails: Sequence[bool], budget_log: Sequence[str] = ()) -> tuple[FakeShell, str | None]:
        """load 단계 하나 — `load-budget check` 가 부를 때마다 @p list_check_fails 차례로 지고, 예산 로그는 @p budget_log 다. (가짜 셸, 진 까닭)."""
        results = iter(list_check_fails)
        shell = self.shell(lambda line: "load-budget check" in line and next(results))
        with mock.patch.object(preflight_stages, "read_lines", return_value=list(budget_log)):
            try:
                LoadStage().run(shell)
            except StageFailedError as failed:
                return shell, str(failed)
        return shell, None

    def test_load(self) -> None:
        shell, failed = self.run_load([False])
        self.assertIsNone(failed)
        self.assertEqual(self.commands(shell), [self.LOAD, self.BUDGET], "예산 안이면 다시 돌지 않는다")
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release ctest load$"):
            LoadStage().run(self.shell("-L ^load$"))

    def test_load_holds_every_machine_slot(self) -> None:
        """측정 동안 같은 폴더의 토큰을 다른 도구(= 다른 프로세스의 syntax · tidy)가 하나도 쥐지 못하고, 끝나면 놓는다."""
        other = verify_config.CpuSlots(2, self.root / "slots")
        self.addCleanup(other.close)
        list_taken: list[bool] = []

        def probe(line: str) -> bool:
            if "-L ^load$" in line:
                list_taken.append(other._try_take() is not None)
            return False

        LoadStage().run(self.shell(probe))
        self.assertEqual(list_taken, [False])
        self.assertIsNotNone(other._try_take(), "끝나면 토큰을 놓는다")

    def test_load_table_error_fails_without_rerun(self) -> None:
        """빈 예산 · 표에 없는 시나리오 같은 결함은 끝 줄 LOAD_OVER_BUDGET= 가 없다 — 다시 돌려도 같아 곧바로 진다."""
        shell, failed = self.run_load([True], ["[load-budget] game.testbed.load.characters: 예산 표에 없다"])
        self.assertEqual(failed, "부하 예산 표 · 보고 결함 - build/verify.loadbudget.log")
        self.assertEqual(self.commands(shell), [self.LOAD, self.BUDGET])

    def test_load_over_budget_scenarios_repeat_and_use_median(self) -> None:
        """예산을 넘은 시나리오만 두 번 더 돌리고, 첫 표지로 다시 견줘 세 보고의 중앙값을 본다. 중앙값이 예산 안이면 통과, 아니면 진다."""
        rerun = r"ctest -j6 --output-on-failure -L ^load$ -R \.load\.(benchmark|characters)$ --repeat until-fail:2"
        for second_fails, want in ((False, None), (True, "부하 예산 퇴행 - build/verify.loadbudget.log")):
            with self.subTest(second_fails=second_fails):
                shell, failed = self.run_load([True, second_fails], ["[load-budget] 시나리오 18 개", "LOAD_OVER_BUDGET=benchmark characters"])
                self.assertEqual(failed, want)
                self.assertEqual(self.commands(shell), [self.LOAD, self.BUDGET, rerun, self.BUDGET])

    def test_linux(self) -> None:
        for record, want in ((False, "py -3 -m Scripts linux-verify all"), (True, "py -3 -m Scripts linux-verify all --record")):
            shell = self.shell(record=record)
            LinuxStage().run(shell)
            self.assertEqual(self.commands(shell), [want])
            self.assertIn(f"py -3 -m Scripts verify-history failed linux {SHA}", shell.list_call, "통과하면 칸을 지운다")
        self.expect_failure(LinuxStage(), "all", f"LINUX_FAILED sha={SHA}")

    def test_linux_records_failed_names_and_resume_runs_only_failed(self) -> None:
        """linux-verify all 끝의 LINUX_FAILED_TESTS= 줄을 linux 칸에 적고, 앞 실행의 그 칸이 이어 돌 수 있으면 --only= 로 그 이름만 돈다."""
        base = "b" * 40
        shell = self.shell("linux-verify all")
        shell.output = ["LINUX_FAILED_TESTS=unit editor", "LINUX_FAILED"]
        with self.assertRaises(StageFailedError):
            LinuxStage().run(shell)
        self.assertIn(f"py -3 -m Scripts verify-history failed linux {SHA} unit editor", shell.list_call)
        shell = self.shell("linux-verify all")
        shell.map_resume = {"linux": (base, ("unit", "editor"))}
        shell.output = ["LINUX_FAILED_TESTS=editor"]
        with self.assertRaises(StageFailedError):
            LinuxStage().run(shell)
        self.assertEqual(self.commands(shell), ["py -3 -m Scripts linux-verify all --only=unit,editor"])
        self.assertIn(f"py -3 -m Scripts verify-history failed linux {SHA} editor", shell.list_call)
        shell = self.shell("linux-verify all")
        shell.output = ["LINUX_FAILED"]
        with self.assertRaises(StageFailedError):
            LinuxStage().run(shell)
        self.assertIn(f"py -3 -m Scripts verify-history failed linux {SHA}", shell.list_call, "이름 줄 없이 지면(빌드) 칸을 지워 다음 실행이 전체를 돌게 한다")

    def test_sanitize(self) -> None:
        shell = self.shell()
        SanitizeStage().run(shell)
        self.assertEqual(shell.list_call, ["py -3 -m Scripts linux-verify sanitize address"])
        self.expect_failure(SanitizeStage(), "sanitize", f"SANITIZE_FAILED (address) sha={SHA} - build/verify.sanitize.log")
        self.assertIsNone(SanitizeStage().make_skip_note(shell.options))
        self.assertIsNotNone(SanitizeStage().make_skip_note(self.shell(record=True).options))

    def test_real_child_streams_lines_and_lines_carry_time_and_stage(self) -> None:
        shell = StageContext(self.root, SHA, PreflightParams("build", 1), "")
        shell.use_time_limit(make_limit(3600))
        seen: list[str] = []
        code = shell.run([sys.executable, "-c", "print('a'); print('한글 —')"], "out.log", utf8=True, on_line=seen.append)
        self.assertEqual((code, seen), (0, ["a", "한글 —"]))
        self.assertEqual((self.root / "out.log").read_text(encoding="utf-8").splitlines(), ["a", "한글 —"])
        shell.enter_stage("cpu", "단계 2/5 cpu")
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            shell.write_line("x")
        self.assertRegex(stream.getvalue(), r"^\[\d\d:\d\d:\d\d\] \[단계 2/5 cpu\] x\n$")

    def test_cancellation_kills_real_child_tree(self) -> None:
        """끊으면 자식과 손자(clang-tidy 자리)까지 끝난다 — 자식이 찍은 손자 pid 가 사라지기를 기다린다."""
        grandchild = "import time; time.sleep(60)"
        child = f"import subprocess, sys, time; print(subprocess.Popen([sys.executable, '-c', {grandchild!r}]).pid, flush=True); time.sleep(60)"
        cancellation = CancellationToken()
        list_pid: list[int] = []

        def on_line(line: str) -> None:
            list_pid.append(int(line))
            cancellation.cancel()

        started = time.monotonic()
        result = run_process([sys.executable, "-c", child], log=self.root / "child.log", on_line=on_line, cancellation=cancellation)
        self.assertTrue(result.cancelled)
        self.assertLess(time.monotonic() - started, 30)
        self.assertEqual(len(list_pid), 1)
        self.assertTrue(wait_process_exit(list_pid[0], 30), "손자가 살아남았다")
        late = run_process([sys.executable, "-c", "import time; time.sleep(60)"], log=self.root / "late.log", cancellation=cancellation)
        self.assertTrue(late.cancelled, "끊은 뒤 띄운 자식은 뜨자마자 끊는다")

    def test_timeout_kills_real_child_tree(self) -> None:
        """시한을 넘기면 출력을 잡든(파이프) 파일로 보내든 손자까지 끝나고 시한 안팎에 돌아온다 — 손자가 파이프를 물려받아도 기다리지 않는다."""
        grandchild = "import time; time.sleep(600)"
        child = f"import subprocess, sys, time; print(subprocess.Popen([sys.executable, '-c', {grandchild!r}]).pid, flush=True); time.sleep(600)"
        for log in (None, self.root / "timeout.log"):
            started = time.monotonic()
            result = run_process([sys.executable, "-c", child], timeout_seconds=5, log=log)
            self.assertTrue(result.timed_out)
            self.assertLess(time.monotonic() - started, 60, "시한이 지켜지지 않았다(손자가 쥔 파이프를 끝까지 읽었다)")
            text = result.stdout if log is None else log.read_text(encoding="utf-8")
            pid = int(text.split()[0])
            self.assertTrue(wait_process_exit(pid, 30), "손자가 살아남았다")

    def test_results_keep_failed_lines_only(self) -> None:
        (self.root / "a.log").write_text("[2026-11-18 10:00:00] [Info] [Scenario] per-backend failure: game.vfxsort: GoldenMismatch dx11,dx12,vk,gl - differs\n"
                                         "[2026-11-18 10:00:01] [Info] [Scenario] SCENARIO_RESULT=FAILED stages=8 failed=4 notRun=0\n", encoding="utf-8")
        (self.root / "b.log").write_bytes(b"TEST_RESULT=PASSED run=10 failed=0 skipped=1\r\nSCENARIO_RESULT=PASSED stages=2 failed=0 notRun=0\r\n")
        self.assertEqual(collect_results([self.root / "a.log", self.root / "b.log", self.root / "missing.log"]),
                         ["SCENARIO_RESULT=FAILED stages=8 failed=4 notRun=0", "per-backend failure: game.vfxsort: GoldenMismatch dx11,dx12,vk,gl - differs"])


class RunTest(PreflightTest):
    """실행기 — 차례 · 겹침 · 기록 · 멈춤."""

    BUILD = ["lint --all", "clean-dev-caches", "--preset Ninja-Release", "startup-check", "-L import", "--preset Ninja-Shipping", "--preset Ninja-Release-Server", "--preset Ninja-Shipping-Server", "shipping-check --skip-build",
             "--preset Ninja-Release-ASan", "tidy", "stl", "--preset Ninja-Debug"]
    REST = ["verify-history changed", "-L nogpu", "Server.exe", "vscode-extension", "--cook-shaders", "cpp-syntax-check", "-LE ^load$", "-L ^load$", "load-budget", "flaky"]
    AFTER = ["linux-verify all", "sanitize address"]
    BUILD_STEP_RECORDS = ["build.Ninja-Release", "build.startup", "build.import", "build.shipping", "build.Ninja-Release-ASan", "build.debug"]
    CPU_STEP_RECORDS = ["cpu.nogpu", "cpu.server", "cpu.extensions", "cpu.shaderwarm", "cpu.syntax"]

    def order(self, **options: object) -> list[str]:
        """--dry-run 이 찍는 명령 차례 — 알아볼 낱말로 줄인다."""
        shell = self.shell(skipped=options.pop("skipped", ()), dry_run=True, **options)
        self.assertEqual(self.run_all(shell), 0)
        list_key: list[str] = []
        for line in shell.list_line:
            if line.startswith("[dry] ") and not any(word in line for word in ("-- 갈래", "ingest", "cmake --build", "통과 기록")):
                command = f"{line.removeprefix('[dry] ').split(' > ')[0]} "
                list_key.append(next(key for key in [self.REST[0], *self.BUILD, "shipping-check", *self.REST, *self.AFTER] if f"{key} " in command or (key in command and not key.startswith("--preset"))))
        return list_key

    def test_order_per_arguments(self) -> None:
        self.assertEqual(self.order(), [*self.BUILD, *self.REST, *self.AFTER])
        self.assertEqual(self.order(no_linux=True), [*self.BUILD, *self.REST])
        inputs = ["--preset Ninja-Release", "--preset Ninja-Release-ASan", "tidy", "stl", "--preset Ninja-Release-Server", "-L import"]
        shipping = [*self.REST[:3], "shipping-check", *self.REST[3:]]
        self.assertEqual(self.order(start="changed", no_linux=True), [*inputs, *shipping])
        self.assertEqual(self.order(start="cpu", no_linux=True), [*inputs, *shipping[1:]])
        load = ["-L ^load$", "load-budget", "flaky"]
        self.assertEqual(self.order(start="gpu-release", no_linux=True), ["--preset Ninja-Release", "--preset Ninja-Release-ASan", "tidy", "stl", "-LE ^load$", *load])
        self.assertEqual(self.order(start="load", no_linux=True), ["--preset Ninja-Release", *load], "--from load 도 Release 를 증분 빌드한 뒤 돈다")
        self.assertEqual(self.order(start="linux"), ["flaky", *self.AFTER])
        self.assertEqual(self.order(start="linux", record=True), ["flaky", *self.AFTER[:1]])
        self.assertEqual(self.order(skipped=["build", "tidy", "stl", "cpu"], no_linux=True), ["lint --all", "clean-dev-caches", "--preset Ninja-Release", "-L import", self.REST[0], "-LE ^load$", *load])
        self.assertEqual(self.order(skipped=["linux"]), [*self.BUILD, *self.REST])

    def test_passed_run_records_every_stage(self) -> None:
        shell = self.shell()
        self.assertEqual(self.run_all(shell), 0)
        list_record = [line.split()[-2] for line in shell.list_call if "verify-history pass" in line]
        self.assertEqual([record for record in list_record if "." not in record], ["build", "changed", "cpu", "gpu-release", "load", "linux"], "tidy 기록은 떼어 낸 프로세스가 적는다")
        self.assertEqual(sorted(record for record in list_record if "." in record), sorted([*self.BUILD_STEP_RECORDS, *self.CPU_STEP_RECORDS]), "build · cpu 의 하위 일은 lint 빼고 제 기록을 남긴다")
        self.assertIn(f"py -3 -m Scripts preflight tidy --sha {SHA}", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history ok {SHA}", shell.list_call)
        self.assertEqual([line for line in shell.list_line if "=" + SHA in line], [OK_LINE, f"VERIFIED={SHA} (시작 단계 build)"])

    def test_skipped_stage_moves_its_record(self) -> None:
        shell = self.shell(skipped=["cpu"], no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertIn(f"py -3 -m Scripts verify-history pass cpu {SHA}", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history stage cpu --commit {SHA} --result skipped --seconds 0", shell.list_call)
        self.assertFalse(any("nogpu" in line for line in shell.list_call))

    def test_build_steps_covered_by_their_records_are_skipped(self) -> None:
        """build 단계 기록은 없고(lint 로 졌다) 하위 일 기록이 이 커밋을 덮으면(그 뒤 입력 밖만 바뀌었다) 그 하위 일은 건너뛰고 lint 만 다시 돈다.
        덮지 않는 하위 일은 옛 기록을 지우고 돈 뒤 통과를 적는다. 단계 기록 · WINDOWS_OK 는 그대로 남는다."""
        covered = [record for record in self.BUILD_STEP_RECORDS if record != "build.Ninja-Release-ASan"]
        shell = self.shell(skipped=covered, no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        build_calls = [line for line in self.commands(shell) if "cmake" in line or "-L import" in line or "shipping-check" in line]
        self.assertEqual(build_calls, ["cmake --preset Ninja-Release-ASan", "cmake --build --preset Ninja-Release-ASan -- -k 0"], "덮지 않는 하위 일만 돈다")
        self.assertIn("py -3 -m Scripts lint --all", shell.list_call, "lint 는 늘 다시")
        for record in covered:
            self.assertIn(f"{record}: 건너뜀(통과 기록이 이 커밋을 덮는다)", shell.list_line)
            self.assertFalse(any(line in (f"py -3 -m Scripts verify-history clear {record}", f"py -3 -m Scripts verify-history pass {record} {SHA}") for line in shell.list_call), record)
        cleared = shell.list_call.index("py -3 -m Scripts verify-history clear build.Ninja-Release-ASan")
        self.assertLess(cleared, shell.list_call.index("cmake --preset Ninja-Release-ASan"), "돌기 전에 옛 기록을 지운다")
        self.assertIn(f"py -3 -m Scripts verify-history pass build.Ninja-Release-ASan {SHA}", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history pass build {SHA}", shell.list_call)
        self.assertIn(f"py -3 -m Scripts preflight tidy --sha {SHA}", shell.list_call, "건너뛴 ASan 빌드도 마련된 입력이라 tidy 를 띄운다")
        self.assertIn(OK_LINE, shell.list_line)
        shell = self.shell("--build --preset Ninja-Release-ASan", no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        self.assertFalse(any("verify-history pass build.Ninja-Release-ASan" in line for line in shell.list_call), "진 하위 일은 기록을 남기지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history pass build.Ninja-Release {SHA}", shell.list_call, "단계가 져도 통과한 하위 일은 기록을 남긴다")

    def test_cpu_steps_covered_by_their_records_are_skipped(self) -> None:
        """cpu 의 하위 일 하나(extension tests)가 져 단계 기록이 없어도, 통과한 하위 일은 제 기록을 남기고 다시 부르면 건너뛴다. 진 하위 일만 다시 돈다."""
        shell = self.shell("vscode-extension", start="cpu", no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        passed = [record for record in self.CPU_STEP_RECORDS if f"py -3 -m Scripts verify-history pass {record} {SHA}" in shell.list_call]
        self.assertEqual(passed, ["cpu.nogpu", "cpu.server", "cpu.shaderwarm", "cpu.syntax"], "진 하위 일만 기록을 남기지 않는다")
        self.assertFalse(any(f"verify-history pass cpu {SHA}" in line for line in shell.list_call))
        shell = self.shell(skipped=passed, start="cpu", no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        cpu_calls = [line for line in self.commands(shell) if any(word in line for word in ("-L nogpu", "Server.exe", "vscode-extension", "--cook-shaders"))]
        self.assertEqual(cpu_calls, ["py -3 -m Scripts vscode-extension test Tools/launch-args Tools/comment-fold"])
        for record in passed:
            self.assertIn(f"{record}: 건너뜀(통과 기록이 이 커밋을 덮는다)", shell.list_line)
        self.assertIn(f"py -3 -m Scripts verify-history pass cpu {SHA}", shell.list_call)

    def test_from_moves_covering_records_of_skipped_stages(self) -> None:
        """--from 이 건너뛴 앞 단계도 기록이 이 sha 를 덮으면 옮긴다(앞 실행의 진 기록을 잇는 실행이 진 커밋의 앞 단계 기록을 본다). 덮지 않으면 옮기지 않고 돌지도 않는다."""
        shell = self.shell(skipped=["build"], start="cpu", no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertIn(f"py -3 -m Scripts verify-history pass build {SHA}", shell.list_call)
        self.assertFalse(any("verify-history pass changed" in line for line in shell.list_call))
        self.assertIn("changed: --from 으로 건너뛴다 - 기록이 이 커밋을 덮지 않아 옮기지 않는다(진 기록에 면제로 적는다)", shell.list_line)
        self.assertFalse(any("verify-history changed" in line for line in shell.list_call), "덮지 않아도 범위 밖 단계는 돌지 않는다")
        self.assertFalse(any("shipping-check" in line for line in shell.list_call), "build 기록이 덮었으면 cpu 가 배포를 다시 짓지 않는다")

    def test_resume_cpu_runs_only_failed_sanitizer_tests(self) -> None:
        """앞 실행이 cpu.nogpu 칸에 진 이름을 남겼으면 cpu 는 진 ASan 이름만 -R 로 돌고, 그 커밋에서 통과한 cpu 하위 일은 건너뛴다. 뒤 gpu-release 는 평소 범위다."""
        base = "b" * 40
        shell = self.shell(start="cpu", no_linux=True)
        shell.map_resume = {"cpu.nogpu": (base, ("UnitTests.3",))}
        shell.sanitizer_plan = SanitizerPlan(("UnitTests.3",), (), "가짜")   # 진 이름 뒤 바뀐 단위 테스트가 없을 때의 범위
        shell.stage_records = {"cpu.server": base, "cpu.extensions": base, "cpu.shaderwarm": SHA}
        self.assertEqual(self.run_all(shell), 0)
        cpu_calls = [line for line in self.commands(shell) if any(word in line for word in ("nogpu", "UnitTests", "Server.exe", "vscode-extension", "--cook-shaders"))]
        self.assertEqual(cpu_calls, [r"ctest -j6 --output-on-failure -R ^UnitTests\.3$"])
        for record in ("cpu.server", "cpu.extensions"):
            self.assertIn(f"{record}: 건너뜀(앞 실행이 진 커밋 {base[:10]} 에서 통과했다 - 진 것만 돈다)", shell.list_line)
        self.assertIn("ctest -j6 --output-on-failure -LE ^load$", shell.list_call, "gpu-release 는 다른 칸의 진 이름으로 좁히지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.nogpu {SHA}", shell.list_call, "통과하면 칸을 지운다")
        self.assertIn(f"py -3 -m Scripts verify-history pass cpu {SHA}", shell.list_call)

    def test_failed_run_records_skipped_stages(self) -> None:
        """--from 으로 건너뛰고 기록이 덮지 못한 앞 단계는 실행기가 모아 둔다(뒤 단계가 그 단계의 산출물을 직접 짓는다). 진 기록은 이름만 적는다."""
        with mock.patch("verify.preflight_run.read_lines", return_value=["The following tests FAILED:", "\t 12 - Scenario.login (Failed)"]):
            shell = self.shell("-LE ^load$", skipped=["cpu"], start="gpu-release", no_linux=True)
            self.assertEqual(self.run_all(shell), 1)
        self.assertEqual(shell.skipped_records, ["build", "changed"], "기록이 덮은 cpu 는 옮기고 면제로 적지 않는다(뒤에서 도는 tidy 는 범위 안)")
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA} Scenario.login", shell.list_call)

    def test_dry_run_writes_no_record(self) -> None:
        shell = self.shell(dry_run=True)
        self.run_all(shell)
        self.assertTrue(all("verify-history skip" in line for line in shell.list_call), shell.list_call)

    def test_failed_jobs_are_joined_and_named(self) -> None:
        shell = self.shell(lambda line: "lint --all" in line or "--build --preset Ninja-Shipping " in line)
        self.assertEqual(self.run_all(shell), 1)
        self.assertIn(f"WINDOWS_FAILED (Ninja-Shipping build) - Linux 를 돌리지 않는다 sha={SHA}", shell.list_line, "갈래 안의 까닭")
        self.assertIn(f"WINDOWS_FAILED (lint --all shipping build) - Linux 를 돌리지 않는다 sha={SHA} · 실패 2 건 build/verify.failures.md", shell.list_line)
        self.assertEqual([(failure.stage, failure.item, failure.kind) for failure in read_failures(self.root)],
                         [("build", "lint --all", "Exit"), ("build", "Ninja-Shipping build", "Build")], "갈래가 적은 줄만 — 단계 줄은 겹쳐 적지 않는다")
        self.assertTrue(all(failure.rerun for failure in read_failures(self.root)), "줄마다 다시 돌릴 명령")
        self.assertFalse(any(f"verify-history pass build {SHA}" in line or "verify-history changed" in line for line in shell.list_call))
        self.assertTrue(any("stage build" in line and "--result failed" in line for line in shell.list_call))

    def test_changed_failure_stops_before_cpu(self) -> None:
        shell = self.shell("verify-history changed")
        self.assertEqual(self.run_all(shell), 1)
        self.assertTrue(any(line.startswith(f"CHANGED_FAILED sha={SHA}") for line in shell.list_line))
        self.assertFalse(any("nogpu" in line for line in shell.list_call))
        self.assertEqual([failure.rerun for failure in read_failures(self.root)], ["py -3 -m Scripts verify-history changed --preset Ninja-Release --base origin/main"], "좁은 명령이 없는 줄은 단계가 돌린 명령")

    def test_tidy_is_launched_and_never_joined(self) -> None:
        """tidy 는 ASan 빌드 뒤 떼어 띄우고 기다리지 않는다 — 끝 줄 · WINDOWS_OK 는 tidy 와 무관하고, 앞 단계가 져 멈춰도 끊지 않는다."""
        for failing, code in (("", 0), ("verify-history changed", 1)):
            with self.subTest(failing=failing):
                shell = self.shell(failing, no_linux=True) if failing else self.shell(no_linux=True)
                self.assertEqual(self.run_all(shell), code)
                launched = shell.list_call.index(f"py -3 -m Scripts preflight tidy --sha {SHA}")
                self.assertLess(next(i for i, line in enumerate(shell.list_call) if "--build --preset Ninja-Release-ASan" in line), launched, "ASan 컴파일 DB 뒤에 띄운다")
                self.assertFalse(any("verify-history pass tidy" in line or "합류" in line for line in [*shell.list_call, *shell.list_line]))
                if not failing:
                    self.assertIn(OK_LINE, shell.list_line)
                    self.assertEqual(shell.list_line[-1], "Linux 를 돌리지 않았다(--no-linux)")

    def test_after_push_failures_run_the_rest_and_keep_windows_ok(self) -> None:
        for failing, want in (("linux-verify all", "LINUX_FAILED"), ("sanitize address", "SANITIZE_FAILED (address)")):
            with self.subTest(failing=failing):
                shell = self.shell(failing)
                self.assertEqual(self.run_all(shell), 1)
                self.assertTrue(shell.list_line[-1].startswith(f"{want} sha={SHA}"), shell.list_line[-1])
                self.assertIn(OK_LINE, shell.list_line)
                self.assertTrue(any("sanitize address" in line for line in shell.list_call))
                self.assertFalse(any("verify-history pass linux" in line for line in shell.list_call))

    def test_golden_record_run_leaves_no_linux_record(self) -> None:
        shell = self.shell(record=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertFalse(any("verify-history pass linux" in line or "sanitize" in line for line in shell.list_call))
        self.assertEqual(shell.list_line[-1], f"VERIFIED={SHA} (시작 단계 build, sanitize 건너뜀)")

    def test_record_write_failure_stops(self) -> None:
        for failing, reason in ((f"verify-history pass build {SHA}", "build 통과 기록"), ("verify-history pass changed", "changed 통과 기록"), ("verify-history ok", "build/verify.ok 쓰기")):
            shell = self.shell(failing)
            self.assertEqual(self.run_all(shell), 1)
            self.assertIn(f"WINDOWS_FAILED ({reason}) - Linux 를 돌리지 않는다 sha={SHA} · 실패 1 건 build/verify.failures.md", shell.list_line)
            self.assertEqual([failure.item for failure in read_failures(self.root)], ["preflight"], "단계 밖에서 멈춘 것도 한 줄")

    def test_load_runs_without_linux_and_blocks_push(self) -> None:
        """load 는 --no-linux 묶음에서도 돌고 제 통과 기록 · 단계 시간 행을 남긴다. 지면 WINDOWS_OK 를 쓰지 않고 뒤 단계(flaky)를 시작하지 않는다."""
        shell = self.shell(no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertIn("ctest -j6 --output-on-failure -L ^load$", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history pass load {SHA}", shell.list_call)
        self.assertTrue(any("verify-history stage load" in line and "--result passed" in line for line in shell.list_call), "단계 시간 표에 load 행이 생긴다")
        shell = self.shell("-L ^load$", no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        self.assertNotIn(OK_LINE, shell.list_line)
        self.assertTrue(shell.list_line[-1].startswith("WINDOWS_FAILED (Ninja-Release ctest load)"), shell.list_line[-1])
        self.assertFalse(any("verify-history flaky" in line for line in shell.list_call), "진 load 뒤 단계는 시작하지 않는다")
        shell = self.shell(skipped=["load"], start="load", no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertFalse(any("-L ^load$" in line for line in shell.list_call), "기록이 이 커밋을 덮으면(문서만 바뀜) 건너뛴다")

    def test_from_rebuilt_input_moves_its_build_record(self) -> None:
        """--from gpu-release 는 Release 를 입력으로 다시 짓고, 지은 뒤 그 빌드 기록을 이 커밋으로 옮긴다(다음 실행의 하위 일 건너뛰기가 방금 지은 것을 다시 짓지 않게)."""
        shell = self.shell(start="gpu-release")
        self.assertEqual(self.run_all(shell), 0)
        cleared = shell.list_call.index("py -3 -m Scripts verify-history clear build.Ninja-Release")
        built = shell.list_call.index("cmake --build --preset Ninja-Release -- -k 0")
        passed = shell.list_call.index(f"py -3 -m Scripts verify-history pass build.Ninja-Release {SHA}")
        self.assertTrue(cleared < built < passed, "짓기 전에 지우고 지은 뒤 적는다")
        self.assertIn("ctest -j6 --output-on-failure -L ^load$", shell.list_call)
        shell = self.shell("--build --preset Ninja-Release ", start="gpu-release")
        self.assertEqual(self.run_all(shell), 1)
        self.assertFalse(any("verify-history pass build.Ninja-Release" in line for line in shell.list_call), "진 빌드는 기록을 남기지 않는다")

    def test_ctest_failures_are_recorded_before_exit(self) -> None:
        """진 ctest 항목 줄이 오면 그 항목과 그 사이 진 시나리오 보고를 곧바로 적는다 — 끝난 뒤가 아니라 자식이 도는 동안."""
        automation = self.root / "build/P/Bin/Saved/Automation"
        automation.mkdir(parents=True)
        shell = self.shell("ctest -j")
        shell.enter_stage("gpu-release", "단계 1/1 gpu-release")

        def write_reports() -> None:   # 표지(.start) 뒤에 쓰인 보고만 이번 실행의 것이다
            (automation / "s.vk.json").write_text(json.dumps(make_scenario_report({"name": "game.s", "result": "Failed", "startedAtUnixMs": 1, "backend": "Vulkan",
                                                                                   "failureKind": "GoldenMismatch", "reason": "1.2% differing",
                                                                                   "reproduce": "App.exe -vk \"-log-file=D:/b/s.vk.log\" -unattended"})), encoding="utf-8")
            (automation / "t.vk.json").write_text(json.dumps(make_scenario_report({"name": "game.t", "result": "Passed", "startedAtUnixMs": 1, "backend": "Vulkan"})), encoding="utf-8")

        seen_before_exit: list[str] = []
        shell.on_spawn = write_reports
        shell.after_output = lambda: seen_before_exit or seen_before_exit.extend(failure.item for failure in read_failures(self.root))   # ctest 의 것만(뒤의 ingest 는 뺀다)
        shell.output = ["  1/2 Test  #1: UnitTests.0 .......................   Passed    4.74 sec",
                        "  2/2 Test  #2: Scenario.game ......................***Failed   13.02 sec"]
        self.assertFalse(shell.run_tests("P", "all"))
        self.assertEqual([(failure.stage, failure.item, failure.backend, failure.kind, failure.log) for failure in read_failures(self.root)],
                         [("gpu-release", "game.s", "Vulkan", "GoldenMismatch", "D:/b/s.vk.log"), ("gpu-release", "Scenario.game", "", "Failed", "build/P/Testing/Logs/verify.ctest.all.log")])
        self.assertEqual(seen_before_exit, ["game.s", "Scenario.game"], "자식이 끝나기 전에 적었다")
        self.assertEqual([failure.rerun for failure in read_failures(self.root)], ["App.exe -vk \"-log-file=D:/b/s.vk.log\" -unattended",
                                                                                 'ctest --test-dir build/P -R "^Scenario\\.game$" --output-on-failure'], "항목 하나만 다시 돌리는 명령")
        self.assertIn("| gpu-release | game.s | Vulkan | GoldenMismatch | 1.2% differing | D:/b/s.vk.log | - |", (self.root / "build/verify.failures.md").read_text(encoding="utf-8"))


class RealChildShell(FakeShell):
    """자식은 진짜로 띄우고 기록 명령만 가짜다 — 통과 기록은 어느 것도 이 커밋을 덮지 않는다."""

    spawn = StageContext.spawn

    def run_script(self, arguments: Sequence[str]) -> int:
        self.list_call.append(" ".join([*SCRIPTS, *arguments]))
        return 1 if arguments[1] == "skip" else 0


SLEEP_COMMAND = [sys.executable, "-c", "import time; time.sleep(600)"]


class SlowJob(Job):
    name = "slow job"

    def run(self, shell: StageContext) -> bool:
        return shell.run(SLEEP_COMMAND, "slow.job.log") == 0


class SlowStage(Stage):
    """끝나지 않는 자식을 단계와 갈래가 하나씩 띄운다."""

    name = "slow"
    time_limit = "_slow"
    last_start = "slow"
    record = "slow"
    steps = (SlowJob(),)

    def run(self, shell: StageContext) -> None:
        if shell.run(SLEEP_COMMAND, "slow.log") != 0:
            raise StageFailedError("slow")


class TimeLimitTest(PreflightTest):
    """단계마다 시한이 있고, 넘기면 그 단계가 띄운 자식 트리만 끝내고 진다."""

    def test_every_stage_names_a_time_limit(self) -> None:
        for stage in list_stages():
            with self.subTest(stage=stage.name):
                if stage.name == "tree":
                    self.assertIsNone(stage.time_limit, "자식을 띄우지 않는 단계")
                else:
                    self.assertGreater(read_script_time_limit(stage.time_limit), 0)

    def test_thread_without_limit_cannot_spawn(self) -> None:
        shell = StageContext(self.root, SHA, PreflightParams("build", 1), "")
        with self.assertRaisesRegex(StageFailedError, "시한 없는 단계"):
            shell.run([sys.executable, "-c", "open('ran', 'w')"], "out.log")
        self.assertFalse((self.root / "ran").exists(), "자식을 띄우지 않았다")
        with self.assertRaises(AttributeError, msg="시한 칸을 적지 않은 단계는 시작에서 멈춘다"):
            PreflightRun(self.shell(), [type("NoLimitStage", (Stage,), {"name": "x", "last_start": "x"})()])

    def test_limit_kills_own_child_tree_and_records_timeout(self) -> None:
        """자식이 찍은 손자 pid 가 사라지기를 기다린다 — 이 호출이 띄운 트리만 pid 로 끝낸다."""
        grandchild = "import time; time.sleep(600)"
        child = f"import subprocess, sys, time; print(subprocess.Popen([sys.executable, '-c', {grandchild!r}]).pid, flush=True); time.sleep(600)"
        shell = StageContext(self.root, SHA, PreflightParams("build", 1), "")
        shell.enter_stage("cpu", "단계 1/1 cpu")
        shell.use_time_limit(make_limit(5))
        list_pid: list[int] = []
        started = time.monotonic()
        with contextlib.redirect_stdout(io.StringIO()):
            code = shell.run([sys.executable, "-c", child], "child.log", on_line=lambda line: list_pid.append(int(line)))
        self.assertNotEqual(code, 0)
        self.assertLess(time.monotonic() - started, 120)
        self.assertEqual(len(list_pid), 1)
        self.assertTrue(wait_process_exit(list_pid[0], 30), "손자가 살아남았다")
        self.assertEqual([(failure.stage, failure.kind, failure.log) for failure in read_failures(self.root)], [("cpu", "Timeout", "child.log")])
        self.assertIn("시한 5 초(_testSeconds)를 넘겨 자식 프로세스 트리를 끝냈다", (self.root / "child.log").read_text(encoding="utf-8"))

    def test_stage_and_its_job_share_the_stage_limit(self) -> None:
        shell = RealChildShell(self.root, start="slow")
        started = time.monotonic()
        with mock.patch("verify.preflight_run.read_script_time_limit", return_value=1.0) as read_limit:
            self.assertEqual(PreflightRun(shell, [SlowStage()]).run(), 1)
        read_limit.assert_called_with("_slow")
        self.assertLess(time.monotonic() - started, 300, "시한이 없으면 자식 둘을 600 초 기다린다")
        self.assertEqual(sorted((failure.stage, failure.kind, failure.log) for failure in read_failures(self.root)),
                         [("slow", "Timeout", "slow.job.log"), ("slow", "Timeout", "slow.log")], "갈래도 띄운 단계의 시한을 쓴다")
        self.assertFalse(any("verify-history pass" in line or "verify-history ok" in line for line in shell.list_call))
        self.assertTrue(any(line.startswith(f"WINDOWS_FAILED (slow) - Linux 를 돌리지 않는다 sha={SHA}") for line in shell.list_line))

    def test_expired_limit_fails_a_fake_child_too(self) -> None:
        """시한이 이미 지났으면 돌려받은 종료 코드가 0 이어도 진 것이다."""
        shell = self.shell()
        shell.use_time_limit(make_limit(0))
        shell.after_output = lambda: time.sleep(0.2)
        self.assertNotEqual(shell.run(["x"], "x.log"), 0)

    def test_own_limit_shorter_than_stage_limit_fails_the_run(self) -> None:
        """ctest 를 거치지 않는 실행(ASan 의 좁힌 단위)은 제 시한을 건다 — 기동에서 멈춘 App 이 단계 시한까지 갈래를 막지 않게."""
        reset_failures(self.root)
        shell = self.shell()
        shell.enter_stage("cpu", "단계 1/1 cpu")
        shell.after_output = lambda: time.sleep(0.3)
        self.assertNotEqual(shell.run(["App.exe", "--test"], "x.log", timeout_seconds=0.05), 0)
        self.assertEqual([(failure.kind, failure.reason) for failure in read_failures(self.root)], [("Timeout", "실행 시한 0.05 초를 넘겨 자식 프로세스 트리를 끝냈다")])
        self.assertEqual(self.shell().run(["App.exe"], "y.log", timeout_seconds=7200), 0, "단계 시한보다 긴 실행 시한은 단계 시한이 이긴다(여기서는 넘지 않는다)")


class MemoryJobsTest(unittest.TestCase):
    """동시 수는 코어 상한과 남은 커밋 메모리 가운데 작은 쪽이고, 추정치가 없으면 멈춘다. 메모리가 바닥나 진 줄은 따로 센다."""

    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "Config/Dev").mkdir(parents=True)
        self.slots = self.make_slots(16)   # 이 기계에서 도는 작업자의 토큰과 섞지 않는다

    def make_slots(self, count: int) -> verify_config.CpuSlots:
        slots = verify_config.CpuSlots(count, self.root / "slots")
        self.addCleanup(slots.close)   # 정리(임시 폴더 지우기)보다 먼저 돈다 — 열린 잠금 파일은 Windows 에서 지워지지 않는다
        return slots

    def test_slots_bound_jobs_across_instances(self) -> None:
        """같은 폴더의 토큰을 쓰는 두 인스턴스(= 두 프로세스의 도구)가 함께 띄운 일의 합이 토큰 수를 넘지 않는다."""
        first, second = self.make_slots(2), self.make_slots(2)
        with first.hold(), second.hold():
            self.assertIsNone(first._try_take(), "두 토큰을 두 인스턴스가 하나씩 쥐었다")
            self.assertIsNone(second._try_take())
        with first.hold():
            self.assertIsNotNone(second._try_take(), "놓은 토큰은 다른 인스턴스가 쥔다")

    def count(self, config: dict, available_megabytes: int, cpu_limit: int = 16) -> int:
        (self.root / "Config/Dev/Verify.json").write_text(json.dumps({"_comment": "시험 표", **config}), encoding="utf-8")
        with mock.patch.object(verify_config, "read_available_commit_bytes", return_value=available_megabytes * verify_config.MEGABYTE):
            return verify_config.count_memory_jobs("tidy", cpu_limit, self.root)

    def test_count(self) -> None:
        config = {"_jobMegabytes": {"tidy": 1000}, "_memoryReserveMegabytes": 2000}
        self.assertEqual(self.count(config, 7500), 5, "(7500 - 2000) / 1000")
        self.assertEqual(self.count(config, 100000), 16, "코어 상한")
        self.assertEqual(self.count(config, 1000), 1, "모자라도 하나는 돈다")
        for broken in ({"_memoryReserveMegabytes": 2000}, {"_jobMegabytes": {}, "_memoryReserveMegabytes": 2000}, {"_jobMegabytes": {"tidy": 1000}}):
            with self.subTest(config=broken), self.assertRaises(SystemExit):
                self.count(broken, 7500)

    def test_admission_decides_per_job_with_warming_jobs_counted(self) -> None:
        decide = verify_config.MemoryAdmission.decide
        self.assertTrue(decide([], 0.0, 0.0, 1000, 2000, 20, 16), "도는 것이 없으면 모자라도 하나는 띄운다")
        self.assertTrue(decide([0.0] * 4, 0.0, 7500, 1000, 2000, 20, 16), "7500 - 2000 - 막 띄운 넷 4000 >= 1000")
        self.assertFalse(decide([0.0] * 5, 0.0, 7500, 1000, 2000, 20, 16), "막 띄운 다섯은 아직 메모리를 다 잡지 않았다")
        self.assertTrue(decide([0.0] * 5, 30.0, 7500, 1000, 2000, 20, 16), "데워진 일의 몫은 남은 메모리에 이미 들어 있다")
        self.assertFalse(decide([0.0] * 5, 30.0, 2500, 1000, 2000, 20, 16), "겹친 일이 메모리를 잡으면 기다린다")
        self.assertFalse(decide([0.0] * 3, 30.0, 100000, 1000, 2000, 20, 3), "코어 상한")

    def test_admission_runs_every_job_within_cpu_limit(self) -> None:
        (self.root / "Config/Dev/Verify.json").write_text(json.dumps({"_comment": "시험 표", "_jobMegabytes": {"tidy": 1000}, "_memoryReserveMegabytes": 2000, "_jobWarmupSeconds": 0}), encoding="utf-8")
        admission = verify_config.MemoryAdmission("tidy", 3, self.root, cpu_slots=self.slots)
        running: list[int] = []
        lock = threading.Lock()

        def job(value: int) -> int:
            with lock:
                running.append(value)
                self.assertLessEqual(len(running), 3)
            time.sleep(0.01)
            with lock:
                running.remove(value)
            return value * 2

        with mock.patch.object(verify_config, "read_available_commit_bytes", return_value=100000 * verify_config.MEGABYTE), ThreadPoolExecutor(8) as pool:
            self.assertEqual(list(pool.map(lambda value: admission.run(job, value), range(20))), [value * 2 for value in range(20)])
        self.assertTrue(1 <= admission.peak <= 3, admission.peak)
        with self.assertRaises(SystemExit):
            (self.root / "Config/Dev/Verify.json").write_text(json.dumps({"_comment": "시험 표", "_jobMegabytes": {"tidy": 1000}, "_memoryReserveMegabytes": 2000}), encoding="utf-8")
            verify_config.MemoryAdmission("tidy", 3, self.root)

    def test_real_query_and_config(self) -> None:
        self.assertGreater(read_available_commit_bytes(), 0)
        root = get_project_root()
        for kind in ("tidy", "syntax", *(preset.preset for preset in (preflight_stages.RELEASE, preflight_stages.SANITIZER, preflight_stages.SERVER))):
            self.assertGreaterEqual(verify_config.count_memory_jobs(kind, 4, root), 1)
        for kind in ("tidy", "syntax"):
            self.assertEqual(verify_config.MemoryAdmission(kind, 4, root, cpu_slots=self.slots).run(lambda: kind), kind)

    def test_out_of_memory_lines(self) -> None:
        log = self.root / "a.log"
        log.write_text("==1==ERROR: AddressSanitizer: out of memory: allocator is trying to allocate 0xa0047 bytes\nLLVM ERROR: out of memory\nAllocation failed\nok\n", encoding="utf-8")
        self.assertEqual(count_out_of_memory([log, self.root / "missing.log"]), 3)


class CommandTest(unittest.TestCase):
    def test_arguments(self) -> None:
        from verify.preflight import PreflightCommand
        for argv in (["--from", "nowhere"], ["--bogus"], ["--no-lin"]):
            with self.subTest(argv=argv), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
                PreflightCommand.main(argv)
            self.assertEqual(raised.exception.code, 2)

    def test_run_rejects_before_starting_stages(self) -> None:
        """PreflightCommand.run 의 거절 분기 — 워크트리 · 잠금 · 더러운 트리 · 격리 표 문제. 어느 것도 단계를 띄우지 않는다."""
        import argparse
        from common.script_command import ScriptContext
        from verify import preflight
        from verify.preflight import PreflightCommand, hold_verify_lock

        def run(root: Path, argv: Sequence[str], **patches: object) -> tuple[int, str]:
            command = PreflightCommand()
            command.parser = argparse.ArgumentParser()
            command.add_arguments(command.parser)
            defaults = {"read_verify_number": lambda key, _: 6, "count_memory_jobs": lambda *_: 1, "read_head_commit": lambda _: SHA, "list_tree_changes": lambda _: [],
                        "install_pre_commit_hook": lambda _: True, "hold_verify_lock": lambda _: mock.MagicMock(), "read_quarantine": lambda *_: ([], [])}
            stream = io.StringIO()
            with contextlib.ExitStack() as stack:
                for name, value in {**defaults, **patches}.items():
                    stack.enter_context(mock.patch.object(preflight, name, side_effect=value))
                stack.enter_context(mock.patch.object(preflight, "PreflightRun", side_effect=AssertionError("단계를 띄웠다")))
                stack.enter_context(mock.patch.object(StageContext, "run_record_command", return_value=True))
                stack.enter_context(contextlib.redirect_stdout(stream))
                stack.enter_context(mock.patch.object(sys.stdout, "reconfigure", create=True))   # 이제 sys.stdout 은 stream 이다
                code = command.run(ScriptContext(root), command.parser.parse_args(argv))
            return code, stream.getvalue()

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").write_text("gitdir: elsewhere", encoding="utf-8")
            self.assertEqual(run(root, [])[0], 2)
            self.assertIn("워크트리", run(root, [])[1])
            (root / ".git").unlink()
            self.assertEqual(run(root, [], hold_verify_lock=lambda _: False), (2, "다른 묶음 검증이 이 작업 폴더에서 돌고 있다(build/verify.lock) — 그것이 끝난 뒤 돌린다\n"))
            held = hold_verify_lock(root / "build" / "verify.lock")
            try:
                self.assertIs(hold_verify_lock(root / "build" / "verify.lock"), False, "한 작업 폴더에 잠금은 하나")
            finally:
                held.close()
            code, output = run(root, [], list_tree_changes=lambda _: [" M a.cpp"])
            self.assertEqual(code, 2)
            self.assertIn(" M a.cpp", output)
            code, output = run(root, [], read_quarantine=lambda *_: ([], ["Net.x: 만료가 지났다"]))
            self.assertEqual(code, 1)
            self.assertIn(f"WINDOWS_FAILED (quarantine table) - Linux 를 돌리지 않는다 sha={SHA}", output)
            self.assertEqual([(failure.stage, failure.reason) for failure in read_failures(root)], [("quarantine", "Net.x: 만료가 지났다")], "격리 표 문제를 실패 요약에 적는다")

    def test_shell_entry_passes_arguments_through(self) -> None:
        text = (Path(__file__).resolve().parents[1] / "preflight.sh").read_text(encoding="utf-8")
        self.assertIn('exec py -3 -m Scripts preflight "$@"', text)


if __name__ == "__main__":
    unittest.main()
