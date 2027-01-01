"""
묶음 검증(`preflight.py`) — 단계 클래스마다 명령 조립 · 건너뛰기 판정 · 실패 때 끝 줄, 실행기의 차례 · 겹침 · 기록.

실행: python -X utf8 Scripts/Test/verify/test_preflight.py (CTest `Scripts.Preflight`). 빌드 · 테스트를 띄우지 않는다(자식 자리를 가짜로 바꾼다).
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Callable, Iterable, Sequence
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import verify_config  # noqa: E402
from common.command_output import OUTPUT_FULL, OUTPUT_VARIABLE, Problem  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file, write_fixture_json  # noqa: E402
from common.key_tables import ReportType, make_scenario_report, make_test_report, read_script_time_limit  # noqa: E402
from common.run_process import CancellationToken, run_process, wait_until  # noqa: E402
from common.git import get_main_working_tree, list_changed_files, list_tree_changes, read_head_commit, run_git_or_raise  # noqa: E402
from common.host_platform import create_named_semaphore, is_process_alive, is_windows_host, read_available_commit_bytes  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.verify_config import read_verify_list, read_verify_list_table, read_verify_number  # noqa: E402
from verify import pinned_tree, preflight_stages, verify_record  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from verify.pinned_tree import find_head_drift, find_pinned_tree, prepare_pinned_tree  # noqa: E402
from common.include_graph import list_compile_inputs  # noqa: E402
from verify.preflight_run import BackgroundStage, Job, PreflightRun, Stage, list_start_names  # noqa: E402
from verify.stage_context import (  # noqa: E402
    NINJA_DENIED_TEXT, SCRIPTS, PreflightParams, StageContext, StageFailedError, TimeLimit, collect_results, count_out_of_memory, is_failed_ctest_type, list_failed_ctest,
    list_pending_ctest,
)
from verify.preflight_stages import (  # noqa: E402
    COOKED_PACKS, AppStartup, BuildStage, ChangedStage, CheckedContent, ContentCheckJob, FlakyStage, GpuReleaseStage, ImportedAssets, LintJob, LinuxStage, LoadStage, ServerUnitJob, ExtensionTestsJob, WARMED_SHADERS,
    DebugBuildJob, PackCookJob, PeriodicStage, SeparateCompileJob, ShippingBuildJob, TidyStage, TreeStage, WebStage, WgslSampleCookJob, list_stages,
)
from common.tool_download import load_search_paths  # noqa: E402
from verify.changed_tests import FAILED_ROW_HEAD  # noqa: E402
from verify.separate_compile import SEPARATE_BUILD_FILE, write_separate_build  # noqa: E402
from verify.stage_scope import GpuPlan  # noqa: E402
from common.project_constants import CMAKE_PRESETS_FILE, DIR_AUTOMATION, FILE_ASSET_REFERENCE_FIELD_TABLE, KEY_NINJA_PATH  # noqa: E402
from verify.verify_record import VERIFY_FOLDER, read_failures, reset_failures  # noqa: E402

def _wait_process_exit(pid: int, timeout_seconds: float) -> bool:
    return wait_until(lambda: is_process_alive(pid) is False, timeout_seconds)


def _make_limit(seconds: float) -> TimeLimit:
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
        self.output: list[str] = []   # 자식이 로그에 쓰는 줄(`on_line` 에도 차례로 넘긴다)
        self.on_spawn: Callable[[], None] = lambda: None        # 자식이 뜬 직후
        self.after_output: Callable[[], None] = lambda: None    # 줄을 다 쓴 뒤 끝나기 전
        self.stage_records: dict[str, str] = {}                 # read_stage_record 가 돌려줄 통과 기록
        self.list_folder: list[Path] = []                       # 자식마다의 작업 폴더
        self.pinned_error = ""                                   # 비지 않으면 prepare_pinned_tree 가 이 글로 진다
        self.head_drift = ""                                     # find_head_drift 가 돌려줄 까닭
        self.changed_source_count = 0                            # write_separate_build 가 돌려줄 수 — 0 이면 묶음 밖 컴파일을 띄우지 않는다
        self.list_build_time: list[str] = []                     # record_build_time 을 부른 프리셋
        self.use_time_limit(_make_limit(3600))                   # 단계 · 갈래를 실행기 없이 바로 부르는 테스트의 시한

    def spawn(self, command: Sequence[str], log: Path | None, cwd: Path, environment: dict[str, str] | None, on_line: Callable[[str], None] | None = None,
              cancellation: CancellationToken | None = None) -> int:
        line = " ".join(command)
        self.list_call.append(line)
        if "verify-history skip" in line:
            return 0 if command[-2] in self.skipped else 1
        self.list_folder.append(cwd)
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

    def find_scope_base(self, *records: str, gates_push: bool = True) -> str:
        self.list_scope.append(records if gates_push else (*records, "push 뒤"))   # 기록 파일 · git 없이 — 고르기는 test_verify_commands 가 본다
        return "origin/main"

    def read_stage_record(self, record: str) -> str:
        return self.stage_records.get(record, "")

    def write_separate_build(self, preset: str, base: str) -> int | None:
        return None if self.options.dry_run else self.changed_source_count   # git · 컴파일 DB 없이 — 쓰는 파일은 SeparateCompileTest 가 본다

    def record_build_time(self, preset: str) -> None:
        self.list_build_time.append(preset)   # ninja · 빌드 폴더 없이 — 남기기는 test_build_time_summary_never_fails_the_build 와 test_build_time 이 본다

    def find_resume(self, record: str, scope_base: str) -> tuple[str, tuple[str, ...]] | None:
        return self.map_resume.get(record)   # 기록 파일 · git 없이 — 고르기는 test_verify_commands 가 본다

    def prepare_pinned_tree(self, preset: str) -> Path:
        if self.pinned_error:
            raise RuntimeError(self.pinned_error)
        return self.root / "pinned"   # git 없이 — 실제 트리는 PinnedTreeTest 가 본다

    def find_head_drift(self, record: str) -> str:
        return self.head_drift

    def list_resume_commits(self, stage: str) -> frozenset[str]:
        return frozenset(sha for sha, _ in self.map_resume.values())

    def plan_gpu_release(self, preset: str, base: str | None, list_pending: Sequence[str] = ()) -> GpuPlan:
        self.list_plan_base.append(base)
        self.list_plan_pending.append(tuple(list_pending))
        return self.gpu_plan   # git · 빌드 폴더 없이 — 범위 판정은 test_affected_scenarios 가 본다

    def write_line(self, text: str) -> None:
        self.list_line.append(text)

    def write_step(self, text: str) -> None:
        self.list_line.append(text)

    def write_result(self, line: str) -> None:
        self.list_line.append(line)

    def write_progress(self, done: int, total: int, what: str) -> None:
        self.list_line.append(f"[{done}/{total}] {what}")

    def write_problems(self, list_problem: Iterable[Problem]) -> None:
        self.list_line += [str(problem) for problem in list_problem]


class PreflightTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / FILE_ASSET_REFERENCE_FIELD_TABLE).parent.mkdir(parents=True)   # 빌드가 만드는 표 — 빌드 뒤 단계가 있는지 본다
        (self.root / FILE_ASSET_REFERENCE_FIELD_TABLE).write_text('{"listOwner": []}', encoding="utf-8")
        write_fixture_json(self.root / CMAKE_PRESETS_FILE, {"configurePresets": [{"name": "base", "cacheVariables": {"SW_UNIT_TEST_SHARDS": "2"}}, {"name": "Ninja-Release-Server", "inherits": "base"}]})
        self.emscripten = self.root / load_search_paths()["emsdk_tools_subdir"] / WebStage.toolchain_file   # 웹 단계가 짓기 전에 찾는 파일
        write_fixture_file(self.emscripten, "")
        self.emscripten_version = self.root / load_search_paths()["emsdk_tools_subdir"] / WebStage.version_file
        write_fixture_file(self.emscripten_version, f'"{load_search_paths()["emsdk_version"]}"\n')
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


class SeparateCompileTest(unittest.TestCase):
    """묶음 밖 컴파일의 ninja 파일(`separate_compile.py`) — 고르는 소스와 줄."""

    def test_only_changed_sources_inside_batches_are_written(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            run_fixture_git(root, "init", "-q")
            for name in ("Kept", "Edited", "Removed", "Alone", "OtherPreset"):
                write_fixture_file(root / f"Source/Engine/{name}.cpp", "int a;\n")
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "--no-verify", "-m", "a")
            base = run_fixture_git(root, "rev-parse", "HEAD").strip()
            for name in ("Source/Engine/Alone.cpp", "Source/Engine/OtherPreset.cpp", "Source/Engine/Edited.h", "Test/Unit/가.cpp", "Content/a.cpp"):
                write_fixture_file(root / name, "int b;\n")
            (root / "Source/Engine/Removed.cpp").unlink()
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "--no-verify", "-m", "b")
            write_fixture_file(root / "Source/Engine/Edited.cpp", "int c;\n")   # 커밋하지 않은 고침도 바뀐 소스다
            build = root / "build/P"
            unity = write_fixture_file(build / "Source/Unity/unity_0_cxx.cxx",
                                       "".join(f'#include "{(root / name).as_posix()}"\n' for name in ("Source/Engine/Kept.cpp", "Source/Engine/Edited.cpp", "Test/Unit/가.cpp")))
            alone = root / "Source/Engine/Alone.cpp"   # 묶음에서 빼 빌드가 이미 따로 컴파일하는 소스
            write_fixture_json(build / "compile_commands.json", [
                {"directory": str(build), "file": str(path), "command": f'"C:\\LLVM 20\\clang-cl.exe" /nologo -DCOST=$1 /YuD:/b/pch.h /FpD:/b/pch.pch /Foa.obj -c -- {path}'} for path in (unity, alone)])
            self.assertEqual(write_separate_build(root, "P", base), 2)
            text = (build / SEPARATE_BUILD_FILE).read_text(encoding="utf-8")
            list_rule = [line for line in text.splitlines() if line.startswith("build ")]
            source = (root / "Source/Engine/Edited.cpp").as_posix()
            self.assertEqual(list_rule[0], f"build Intermediate/SeparateCompile/Source/Engine/Edited.cpp.ok: separate {source.replace(':', '$:')} | D$:/b/pch.pch", "PCH 가 바뀌면 다시 본다")
            self.assertEqual(len(list_rule), 2)
            self.assertIn("Test/Unit/가.cpp.ok", list_rule[1])
            self.assertIn('  compiler = "C:\\LLVM 20\\clang-cl.exe"\n', text)
            self.assertIn(f"  arguments = /nologo -DCOST=$$1 /YuD:/b/pch.h /FpD:/b/pch.pch /Foa.obj -c -- {Path(source)}\n", text, "묶음 파일 자리에 원본이 선다")
            run_fixture_git(root, "checkout", "-q", "--", "Source/Engine/Edited.cpp")
            self.assertEqual(write_separate_build(root, "P", "HEAD"), 0)
            with self.assertRaises(RuntimeError):   # 읽지 못하는 커밋은 볼 것이 없는 쪽으로 넘어가지 않는다
                write_separate_build(root, "P", "no-such-commit")


class StageTest(PreflightTest):
    """단계 · 갈래 클래스 하나씩."""

    def expect_failure(self, stage: Stage, failing: str, want: str) -> None:
        with self.assertRaises(StageFailedError) as raised:
            stage.run(self.shell(failing))
        self.assertEqual(stage.make_failure(str(raised.exception), SHA), want)

    def test_every_class_is_a_stage_in_file_order(self) -> None:
        list_name = [stage.name for stage in list_stages()]
        self.assertEqual(list_name, ["build", "web", "tidy", "changed", "cpu", "gpu-release", "load", "flaky", "tree", "linux", "periodic"])
        self.assertEqual(list_start_names(list_stages()), ["build", "changed", "cpu", "gpu-release", "load", "linux"])
        for stage in list_stages():
            with self.subTest(stage=stage.name):
                self.assertIn(stage.last_start, list_start_names(list_stages()))
                if isinstance(stage, BackgroundStage):
                    self.assertFalse(stage.is_blocking_push(self.shell()), "떼어 띄우는 단계는 push 를 막지 않는다")
        self.assertEqual([stage.name for stage in list_stages() if stage.needs_linux], ["linux"], "--no-linux 가 빼는 단계")
        self.assertEqual([stage.name for stage in list_stages() if not stage.is_blocking_push(self.shell()) and not isinstance(stage, BackgroundStage)], ["linux"])
        self.assertEqual([stage.name for stage in list_stages() if stage.is_on_request], ["tidy", "load"], "기본 실행에 없고 고를 때만 도는 단계")

    def test_build(self) -> None:
        shell = self.shell()
        shell.build("P")
        self.assertEqual(shell.list_call, ["cmake --preset P", "cmake --build --preset P -- -k 0"])
        self.assertEqual(shell.list_build_time, ["P"])
        for failing, reason in (("cmake --preset P", "P configure"), ("cmake --build", "P build")):
            shell = self.shell(failing)
            with self.assertRaisesRegex(StageFailedError, f"^{reason}$"):
                shell.build("P")
            self.assertEqual(shell.list_build_time, [], "덜 지은 로그는 요약하지 않는다")

    def test_build_time_summary_never_fails_the_build(self) -> None:
        """요약은 판정이 아니다 — ninja 가 없어도 예외 없이 경고 한 줄이다."""
        shell = self.shell()
        with mock.patch("verify.build_time.load_toolchain_config", return_value={KEY_NINJA_PATH: str(self.root / "no-ninja.exe")}):
            StageContext.record_build_time(shell, "P")
        self.assertEqual(len(shell.list_line), 1)
        self.assertIn("빌드 시간 요약을 남기지 못했다", shell.list_line[0])

    def test_changed_sources_are_compiled_outside_unity_batches(self) -> None:
        """바뀐 소스는 지은 프리셋의 묶음 밖에서 하나씩 컴파일된다. 구성은 하나라 묶음을 다시 짓지 않고, 바뀐 소스가 없으면 아무것도 띄우지 않는다."""
        shell = self.shell()
        shell.build_chains(("P",))
        self.assertEqual(shell.list_call, ["cmake --preset P", "cmake --build --preset P -- -k 0"])
        self.assertEqual(shell.list_scope, [("build",)], "볼 소스의 기준은 build 의 통과 기록이다(origin/main 고정이면 push 가 밀린 만큼 본다)")
        shell = self.shell(SEPARATE_BUILD_FILE)
        shell.changed_source_count = 3
        with mock.patch("verify.stage_context.load_toolchain_config", return_value={KEY_NINJA_PATH: "ninja"}):
            with self.assertRaisesRegex(StageFailedError, "^P 묶음 밖 컴파일 · Q 묶음 밖 컴파일$"):
                shell.build_chains(("P", "Q"))
            self.assertEqual(shell.list_call, [line for preset in "PQ" for line in (f"cmake --preset {preset}", f"cmake --build --preset {preset} -- -k 0",
                                                                                f"ninja -C build/{preset} -f {SEPARATE_BUILD_FILE} -k 0")],
                             "묶음 밖 컴파일이 져도 산출물은 있으므로 뒤 프리셋을 짓는다")
            with self.assertRaisesRegex(StageFailedError, "^Ninja-Release 묶음 밖 컴파일$"):
                SeparateCompileJob().run(shell)

    def test_failed_build_reports_compiler_lines_as_problems(self) -> None:
        """오류뿐 아니라 경고도 — 컴파일된 TU 는 다음 실행이 다시 컴파일하지 않아, 진 빌드가 내지 않으면 그 경고는 어디에도 나오지 않는다."""
        shell = self.shell("cmake --build")
        shell.output = ["[3/9] Building a", "a.cpp(1,1): warning: x [-Wx]", "a.cpp(1,1): warning: x [-Wx]", "FAILED: unity_3.obj", "b.cpp(2,1): error: y"]
        with self.assertRaisesRegex(StageFailedError, "^P build$"):
            shell.build("P")
        self.assertEqual([line for line in shell.list_line if not line.startswith("==")], ["[3/9] P build", "a.cpp:1:1: warning: x [-Wx]", "b.cpp:2:1: error: y"], "같은 경고는 한 번")
        self.assertEqual([failure.reason for failure in read_failures(self.root)], ["b.cpp:2:1: error: y"], "까닭은 `FAILED: …obj` 가 아니라 컴파일러의 글이다")

    def test_failure_points_at_the_source_line_in_its_log(self) -> None:
        """테스트 실행기의 줄(코드가 케이스 이름)이 로그에 있으면 그 자리를, 없으면 로그를 가리킨다. 테스트가 일부러 낸 컴파일 오류 글은 진 까닭이 아니다."""
        shell = self.shell()
        write_fixture_file(self.root / "build/P/a.log", "x.hlsl(3,4): error X3000: 일부러 낸 것\nTest/Unit/TestA.cpp:88: error: 기대 3, 실제 4 [A.B]\n")
        write_fixture_file(self.root / "build/P/b.log", "x.hlsl(3,4): error X3000: 일부러 낸 것\n")
        write_fixture_file(self.root / "build/Verify/lint.log", "a.cpp:3: error: 글 [rule]\n  고치기: 고친다\nerror: 경로 없는 문제\n")
        for item, log in (("UnitTests.1", "build/P/a.log"), ("UnitTests.2", "build/P/b.log"), ("lint", "build/Verify/lint.log")):
            shell.record_failure(item, "Failed", "까닭", log=log)
        self.assertEqual(shell.list_line, ["Test/Unit/TestA.cpp:88: error: 기대 3, 실제 4 [A.B]", "build/P/b.log:1: error: UnitTests.2 Failed - 까닭",
                                           "a.cpp:3: error: 글 [rule]", "error: 경로 없는 문제"])

    def test_child_commands_write_everything_to_the_given_log(self) -> None:
        """자식 명령이 제 로그 파일을 따로 만들면 묶음 검증이 읽는 로그가 빈다."""
        shell = self.shell()
        with mock.patch.object(shell, "spawn", return_value=0) as spawn:
            shell.run(["x"], "x.log")
        self.assertEqual(spawn.call_args.args[3][OUTPUT_VARIABLE], OUTPUT_FULL)

    def test_overlapping_builds_share_tokens(self) -> None:
        """겹쳐 도는 빌드는 코어 토큰 하나를 나눠 쓴다 — 모두 같은 세마포어 이름을 받고 `-j` 는 없다(있으면 ninja 가 토큰을 쓰지 않는다)."""
        shell = self.shell()
        set_flags: set[str] = set()
        original = shell.spawn

        def spawn(command: Sequence[str], log: Path | None, cwd: Path, environment: dict[str, str] | None, *rest: object) -> int:
            if "--build" in command:
                set_flags.add((environment or {}).get("MAKEFLAGS", ""))
            return original(command, log, cwd, environment, *rest)

        with mock.patch.object(shell, "spawn", spawn), mock.patch("verify.stage_context.is_windows_host", return_value=True), \
                mock.patch("verify.stage_context.create_named_semaphore") as create, mock.patch("verify.stage_context.os.cpu_count", return_value=16):
            shell.build_chains(("A",), ("B", "C"))
        [flags] = set_flags
        create.assert_called_once_with(flags.removeprefix("--jobserver-auth="), 16)
        self.assertFalse(any("-j" in line for line in shell.list_call))
        with mock.patch("verify.stage_context.is_windows_host", return_value=False), mock.patch("verify.stage_context.create_named_semaphore") as create:
            self.shell().build("P")
        create.assert_not_called()

    @unittest.skipUnless(is_windows_host(), "이름 있는 세마포어는 Windows 만")
    def test_named_semaphore_can_be_opened_by_name(self) -> None:
        """ninja 가 여는 그대로 연다(OpenSemaphoreA, SYNCHRONIZE | SEMAPHORE_MODIFY_STATE) — 토큰은 넘긴 수만큼이다."""
        import ctypes
        name = f"sw-test-{os.getpid()}"
        create_named_semaphore(name, 2)
        kernel32 = ctypes.WinDLL("kernel32")
        kernel32.OpenSemaphoreA.restype = ctypes.c_void_p
        kernel32.WaitForSingleObject.argtypes = (ctypes.c_void_p, ctypes.c_ulong)
        handle = kernel32.OpenSemaphoreA(0x00100002, False, name.encode())
        self.assertTrue(handle)
        self.assertEqual([kernel32.WaitForSingleObject(handle, 0) for _ in range(3)], [0, 0, 0x102])

    def test_build_chains_overlap_and_finish_every_chain(self) -> None:
        """사슬끼리는 겹치고 사슬 안은 차례다. 하나가 져도 다른 사슬은 끝까지 돌고, 진 줄은 부른 갈래의 것으로 센다."""
        shell = self.shell("--build --preset A")
        shell.enter_stage("build", "build")
        shell.on_spawn = threading.Barrier(2, timeout=30).wait   # 두 사슬의 자식이 짝을 지어야 넘어간다 — 겹치지 않으면 여기서 진다
        with self.assertRaisesRegex(StageFailedError, "^A build$"):
            shell.build_chains(("A",), ("B",))
        self.assertEqual(shell.recorded_count, 1, "갈래가 같은 실패를 한 줄 더 적지 않게")
        shell = self.shell("--build --preset A")
        with self.assertRaisesRegex(StageFailedError, "^A build$"):
            shell.build_chains(("A",), ("B", "C"))
        list_build = [line.split()[3] for line in shell.list_call if "--build" in line]
        self.assertEqual(sorted(list_build), ["A", "B", "C"])
        self.assertLess(list_build.index("B"), list_build.index("C"))

    def test_configure_is_retried_only_for_denied_log_rewrite(self) -> None:
        shell = self.shell()
        with mock.patch("verify.stage_context.read_lines", return_value=[NINJA_DENIED_TEXT]):
            shell.fails = lambda line: line == "cmake --preset P" and shell.list_call.count(line) == 1
            shell.build("P")
        self.assertEqual(shell.list_call.count("cmake --preset P"), 2)

    def test_run_tests_records_failed_runs_and_excludes_quarantine(self) -> None:
        shell = self.shell("ctest -j")
        shell.quarantine_exclude = "^(A)$"
        self.assertFalse(shell.run_tests("P", "all", "-LE", "^(load|soak)$"))
        self.assertEqual(shell.list_call, ["ctest -j6 --output-on-failure -E ^(A)$ -LE ^(load|soak)$",
                                           f"py -3 -m Scripts verify-history ingest build/P/Bin/Automation --commit {SHA} --type verify --since build/P/Testing/Logs/verify.ctest.all.log.start"])
        self.assertFalse(self.shell("ingest").run_tests("P", "all"))
        self.assertTrue(self.shell().run_tests("P", "all"))

    def test_imported_assets(self) -> None:
        shell = self.shell()
        ImportedAssets().prepare(shell)
        self.assertIn("ctest -j6 --output-on-failure -L import", shell.list_call)
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release import$"):
            ImportedAssets().prepare(self.shell("-L import"))

    def test_cooked_packs_are_baked_before_changed(self) -> None:
        # changed 는 ctest 의 DEPENDS 를 거치지 않아 옛 Bin/Packs 로 패키징 시나리오가 졌다 — 굽는 일이 changed 의 입력이고, build 의 갈래가 만든다
        self.assertIn(COOKED_PACKS, ChangedStage.inputs)
        self.assertIn(COOKED_PACKS, BuildStage().list_products())
        shell = self.shell()
        self.assertTrue(PackCookJob().run(shell))
        self.assertIn("ctest -j6 --output-on-failure -R ^Pack\\.CookedContent$", shell.list_call)
        self.assertEqual(shell.passed_tests, ["Pack.CookedContent"])
        GpuReleaseStage().run(shell)
        self.assertIn("ctest -j6 --output-on-failure -E ^Pack\\.CookedContent$ -LE ^(load|soak)$", shell.list_call, "같은 실행의 gpu-release 는 이미 통과한 항목을 다시 돌지 않는다")
        failing = self.shell("-R ^Pack")
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release Pack.CookedContent$"):
            COOKED_PACKS.prepare(failing)
        self.assertEqual(failing.passed_tests, [], "진 항목은 빼지 않는다")

    def test_app_startup_stops_the_stage(self) -> None:
        shell = self.shell()
        AppStartup().prepare(shell)
        self.assertEqual(self.commands(shell), ["py -3 -m Scripts preflight startup-check"])
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release App 기동$"):
            AppStartup().prepare(self.shell("startup-check"))

    def test_shader_warm_stops_the_stage(self) -> None:
        shell = self.shell()
        WARMED_SHADERS.prepare(shell)
        self.assertEqual(self.commands(shell), ["build/Ninja-Release/Bin/App.exe --cook-shaders -cook-development-shaders -unattended -log-file=build/Ninja-Release/Testing/Logs/ShaderWarm.log"])
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release shader warm$"):
            WARMED_SHADERS.prepare(self.shell("--cook-shaders"))

    def test_wgsl_sample_cook_empties_its_folder(self) -> None:
        cooked = self.root / WgslSampleCookJob.cooked_folder
        (cooked / "stale").mkdir(parents=True)   # 표본 쿠킹은 빈 스테이징만 받는다
        shell = self.shell()
        self.assertTrue(WgslSampleCookJob().run(shell))
        self.assertFalse(cooked.exists())
        self.assertEqual(self.commands(shell), [f"build/Ninja-Release/Bin/App.exe --cook-shaders -cook-shaders-sample -wgpu -cooked-dir={cooked.as_posix()} -unattended -log-file=build/Ninja-Release/Testing/Logs/WgslSample.log"])
        with self.assertRaisesRegex(StageFailedError, "^Ninja-Release wgsl sample cook - "):
            WgslSampleCookJob().run(self.shell("-cook-shaders-sample"))

    def test_web_build_stops_without_the_emscripten_toolchain(self) -> None:
        shell = self.shell()
        WebStage().run(shell)
        self.assertEqual(shell.list_call, ["cmake --preset Web-Shipping", "cmake --build --preset Web-Shipping -- -k 0"])
        self.expect_failure(WebStage(), "--build", f"WINDOWS_FAILED (Web-Shipping build) - Linux 를 돌리지 않는다 sha={SHA}")
        write_fixture_file(self.emscripten_version, '"0.0.1"\n')
        self.expect_web_setup(f"설치 판 0.0.1, 고정 판 {load_search_paths()['emsdk_version']}")
        self.emscripten_version.unlink()
        self.expect_web_setup("설치 판 없음")
        write_fixture_file(self.emscripten_version, f'"{load_search_paths()["emsdk_version"]}"\n')
        self.emscripten.unlink()
        self.expect_web_setup("설치 판 없음")
        dry = self.shell(dry_run=True)
        WebStage().run(dry)   # --dry-run 은 도구가 없는 기계(작업자 워크트리)에서도 명령을 찍는다
        self.assertIn("[dry] cmake --preset Web-Shipping > build/Web-Shipping/Testing/Logs/verify.configure.log", dry.list_line)

    def expect_web_setup(self, found: str) -> None:
        shell = self.shell()
        with self.assertRaisesRegex(StageFailedError, f"{found}.*setup --platform web"):
            WebStage().run(shell)
        self.assertEqual(shell.list_call, [], "조용히 건너뛰지도, 빌드를 띄우지도 않는다")

    def test_web_build_is_not_skipped_by_from(self) -> None:
        for start in ("changed", "cpu", "gpu-release"):
            with self.subTest(start=start):
                shell = self.shell(start=start, no_linux=True)
                self.assertEqual(self.run_all(shell), 0)
                self.assertIn("cmake --build --preset Web-Shipping -- -k 0", shell.list_call)
        shell = self.shell(skipped=["web"], no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertFalse(any("Web-Shipping" in line for line in shell.list_call), "통과 기록이 이 커밋을 덮으면 돌지 않는다")

    def test_content_check_needs_the_built_table(self) -> None:
        shell = self.shell()
        CheckedContent().prepare(shell)
        self.assertEqual(self.commands(shell), ["py -3 -m Scripts check-content"])
        (self.root / FILE_ASSET_REFERENCE_FIELD_TABLE).unlink()
        shell = self.shell()
        with mock.patch("assets.asset_reference_scan.get_main_working_tree", return_value=self.root), self.assertRaisesRegex(StageFailedError, "가 없거나 옛 꼴이다$"):
            CheckedContent().prepare(shell)
        self.assertEqual(shell.list_call, [])

    def test_jobs(self) -> None:
        for job, want in (
            (LintJob(), ["py -3 -m Scripts lint --all"]),
            (ContentCheckJob(), ["py -3 -m Scripts check-content"]),
            (ServerUnitJob(), [f"build/Ninja-Release-Server/Bin/Server.exe --test -unattended --test-report={ServerUnitJob.make_report_path(self.root, shard).as_posix()} --test-shard={shard}" for shard in ("0/2", "1/2")]),
            (ExtensionTestsJob(), ["py -3 -m Scripts vscode-extension test Tools/launch-args Tools/comment-fold Tools/asset-guid Tools/shader-assist"]),
            (ShippingBuildJob(), [line for preset in ("Ninja-Shipping", "Ninja-Release-Server", "Ninja-Shipping-Server") for line in (f"cmake --preset {preset}", f"cmake --build --preset {preset} -- -k 0")]
             + ["py -3 -m Scripts preflight shipping-check --skip-build"]),
            (DebugBuildJob(), ["cmake --preset Ninja-Debug", "cmake --build --preset Ninja-Debug -- -k 0"]),
        ):
            with self.subTest(job=job.name):
                shell = self.shell()
                self.assertTrue(job.run(shell))
                commands = self.commands(shell)
                if isinstance(job, ShippingBuildJob):   # 두 사슬이 겹쳐 섞인다 — 기동 확인만 맨 뒤다(사슬 안의 차례는 build_chains 테스트)
                    self.assertEqual(commands[-1], want[-1])
                    commands, want = sorted(commands), sorted(want)
                self.assertEqual(sorted(commands) if isinstance(job, ServerUnitJob) else commands, want)   # 서버 몫은 겹쳐 돌아 차례가 없다
                want_scope = [("cpu",)] if isinstance(job, ServerUnitJob) else [("build",)] * sum("cmake --build" in line for line in want)
                self.assertEqual(shell.list_scope, want_scope, "이어 돌 진 이름을 읽는 갈래는 단계의 범위 기준을, 짓는 갈래는 프리셋마다 build 의 범위 기준을 본다")
                failing = self.shell(want[-1])
                if isinstance(job, DebugBuildJob):
                    with self.assertRaisesRegex(StageFailedError, "^Ninja-Debug build$"):
                        job.run(failing)
                else:
                    self.assertFalse(job.run(failing), "마지막 명령이 지면 갈래가 진다")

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

    def test_tidy_detached_body_leaves_result_line_and_record_only(self) -> None:
        """떼어 낸 tidy 는 범위 기준을 tidy 통과 기록에서 고르고, 결과를 제 로그 끝 줄 · 통과 기록에만 남긴다(실패 요약에 쓰지 않는다 — 다음 실행이 비운 표에 섞이지 않게)."""
        self.assertEqual(TidyStage().make_command(SHA), ["py", "-3", "-m", "Scripts", "preflight", "tidy", "--sha", SHA])
        for failing, want in (("", f"TIDY_RESULT=PASSED sha={SHA} 진단 2 exit=0"), ("Scripts tidy", f"TIDY_RESULT=FAILED sha={SHA} 진단 2 exit=1")):
            with self.subTest(failing=failing):
                reset_failures(self.root)
                shell = self.shell(failing) if failing else self.shell()
                shell.output = ["[tidy] 동시 4", "[tidy] TU 3, 진단 2(오류 0), 실패한 TU 0, 걸린 1 초"]
                shell.on_spawn = lambda shell=shell: setattr(shell, "head_drift", "HEAD 가 옮겨 갔다")   # 트리를 맞춘 뒤 옮겨 간 HEAD 는 고정한 트리를 읽는 tidy 에 닿지 않는다
                self.assertEqual(TidyStage().run_detached(shell), 1 if failing else 0)
                self.assertEqual(shell.list_scope, [("tidy", "push 뒤")], "범위 기준은 tidy 의 통과 기록이고, push 된 커밋보다 앞서도 쓴다")
                self.assertEqual(shell.list_call[0], f"py -3 -m Scripts tidy --changed origin/main --out {self.root / TidyStage.diagnostics}")
                self.assertEqual(shell.list_folder[0], self.root / "pinned", "그 sha 에 고정한 트리에서 돈다")
                self.assertEqual(TidyStage().read_last_result(self.root), f"{want} · 다시: py -3 -m Scripts tidy --changed origin/main")
                self.assertEqual(any("verify-history pass tidy" in line for line in shell.list_call), not failing, "진 tidy 는 기록을 옮기지 않는다")
                self.assertTrue(any(f"verify-history stage tidy --commit {SHA} --result {'failed' if failing else 'passed'}" in line for line in shell.list_call))
                self.assertEqual(read_failures(self.root), [])
        self.assertEqual(TidyStage().read_last_result(self.root / "none"), "", "로그가 없으면 빈 글")

    def test_detached_stage_result_is_stale_when_its_inputs_move(self) -> None:
        """
        떼어 낸 단계가 도는 동안 읽는 것이 바뀌면 결과 줄은 STALE 이고 통과 기록 · 단계 시간을 적지 않는다. 두 커밋이 섞인 결과를 그 커밋의 통과 · 실패로 남기지 않는다.
        tidy 는 고정 트리를 맞추는 사이 옮겨 간 HEAD(생성 헤더 사본이 다른 커밋의 것일 수 있어 돌지 않는다), 메인 작업 폴더를 그대로 읽는 주기 검증은 도는 동안의 HEAD 를 본다.
        """
        tidy = self.shell()
        tidy.output = ["[tidy] TU 3, 진단 2(오류 0), 실패한 TU 0, 걸린 1 초"]
        tidy.head_drift = "도는 중에 HEAD 가 cccccccccc 로 옮겨 가 입력 1 개가 바뀌었다(예: Source/b.cpp)"
        periodic = self.shell("verify-history changed")
        periodic.output = [f"{FAILED_ROW_HEAD}p/a.scenario.xml GoldenMismatch - [백엔드 vk] differs"]
        periodic.head_drift = "도는 중에 HEAD 가 bbbbbbbbbb 로 옮겨 가 입력 1 개가 바뀌었다(예: Source/a.cpp)"
        for stage, shell, want in ((TidyStage(), tidy, f"{tidy.head_drift} - 결과를 버린다 · tidy 를 돌지 않았다"),
                                   (PeriodicStage(), periodic, f"{periodic.head_drift} - 결과를 버린다 · 시나리오(build/Verify/periodic.log")):
            with self.subTest(stage=stage.name):
                self.assertEqual(stage.run_detached(shell), 1, "통과로 끝나지 않는다")
                last = stage.read_last_result(self.root)
                self.assertTrue(last.startswith(f"{stage.result_prefix}STALE sha={SHA} {want}"), last)
                self.assertTrue(stage.is_stale(last))
                self.assertFalse(any(f"verify-history pass {stage.record}" in line or f"verify-history stage {stage.record}" in line for line in shell.list_call))
        self.assertFalse(any("Scripts tidy" in line for line in tidy.list_call), "사본이 이 커밋의 것이 아닐 수 있으면 tidy 를 띄우지 않는다")
        # 다음 실행의 시작 줄: 버린 결과의 진 줄(섞인 트리의 골든 불일치)은 찍지 않는다
        from verify.preflight import report_last_background
        reporter = self.shell()
        report_last_background(reporter)
        self.assertEqual([line for line in reporter.list_line if line.startswith("[periodic]")], [f"[periodic] 지난 결과: {PeriodicStage().read_last_result(self.root)}"])
        self.assertFalse(PeriodicStage().is_stale(f"PERIODIC_RESULT=FAILED sha={SHA} 시나리오"))

    def test_tidy_without_the_pinned_tree_fails_with_the_reason(self) -> None:
        """고정한 트리를 만들지 못하면 메인 작업 폴더로 물러나 돌지 않고, 까닭을 결과 줄에 적고 진다."""
        shell = self.shell()
        shell.pinned_error = "git worktree add 실패: 디스크가 찼다"
        self.assertEqual(TidyStage().run_detached(shell), 1)
        self.assertEqual(TidyStage().read_last_result(self.root), f"TIDY_RESULT=FAILED sha={SHA} {SHA[:10]} 에 고정한 트리를 만들지 못했다: {shell.pinned_error}")
        self.assertFalse(any("Scripts tidy" in line for line in shell.list_call), "tidy 를 띄우지 않았다")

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
        go.write_text("go", encoding="utf-8")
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
        self.expect_failure(ChangedStage(), "changed", f"CHANGED_FAILED sha={SHA} - build/Verify/changed.log")

    def test_changed_hands_over_the_gpu_release_scenarios(self) -> None:
        """gpu-release 가 이어 도는 실행에서만 그 범위의 시나리오를 넘긴다. --full 과 범위를 못 정한 실행은 넘기지 않고, 다시 돌릴 명령에는 넣지 않는다."""
        base = "py -3 -m Scripts verify-history changed --preset Ninja-Release --base origin/main"
        file = self.root / "build/Verify/gpu_release_scenarios.txt"
        for options, planned, expected in (({}, ("changed", "gpu-release"), f"{base} --gpu-release-scenarios build/Verify/gpu_release_scenarios.txt"),
                                           ({}, ("changed",), base), ({"full": True}, ("changed", "gpu-release"), f"{base} --full")):
            with self.subTest(options=options, planned=planned):
                shell = self.shell(**options)
                shell.planned_stages, shell.gpu_plan = planned, GpuPlan(("Scenario.a",), (), "범위", list_scenario=("a.scenario.xml", "b.scenario.xml"))
                ChangedStage().run(shell)
                self.assertEqual(shell.list_call, [expected])
                self.assertEqual(shell.stage_scope[2], base)
        self.assertEqual(file.read_text(encoding="utf-8"), "a.scenario.xml\nb.scenario.xml\n")
        shell = self.shell()
        shell.planned_stages = ("changed", "gpu-release")
        with mock.patch.object(shell, "plan_gpu_release", side_effect=RuntimeError("git 이 졌다")):
            ChangedStage().run(shell)
        self.assertEqual(shell.list_call, [base])

    def test_planned_stages_are_the_ones_this_run_reaches(self) -> None:
        for options, skipped, expected in (({}, (), True), ({"until": "changed"}, (), False), ({"until": "gpu-release"}, (), True), ({}, ("gpu-release",), False)):
            with self.subTest(options=options, skipped=skipped):
                shell = self.shell(skipped=skipped, no_linux=True, **options)
                self.run_all(shell)
                self.assertIn("changed", shell.planned_stages)
                self.assertEqual("gpu-release" in shell.planned_stages, expected, shell.planned_stages)

    def test_gpu_release(self) -> None:
        shell = self.shell()
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), ["ctest -j6 --output-on-failure -LE ^(load|soak)$"])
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
        self.assertEqual(self.commands(shell), [r"ctest -j6 --output-on-failure -E ^(Q)$|^Scenario\.a$ -LE ^(load|soak)$"])
        self.assertEqual(shell.stage_notes["gpu-release"][0], "전체 · 뺀 항목 1")
        shell = self.shell()
        shell.gpu_plan = GpuPlan(("UnitTests.0", "Scenario.b"), ("Scenario.a",), "범위")
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), [r"ctest -j6 --output-on-failure -R ^UnitTests\.0$|^Scenario\.b$ -LE ^(load|soak)$"])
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
        # git 읽기는 RuntimeError, ctest 항목 읽기(`ctest_items.read_ctest_items`)는 CommandError 다
        for dry_run, error in ((False, RuntimeError("git 이 졌다")), (False, CommandError("빌드 폴더가 없다")), (True, CommandError("빌드 폴더가 없다"))):
            shell = self.shell(dry_run=dry_run)
            with mock.patch.object(shell, "plan_gpu_release", side_effect=error):
                if dry_run:
                    GpuReleaseStage().run(shell)
                    self.assertIn("[dry] ctest -j6 --output-on-failure -LE ^(load|soak)$ > Testing/Logs/verify.ctest.all.log", shell.list_line, "--dry-run 은 전체로 찍는다")
                else:
                    with self.assertRaisesRegex(StageFailedError, "범위를 정하지 못했다"):
                        GpuReleaseStage().run(shell)

    def test_gpu_release_records_failed_names(self) -> None:
        summary = ["The following tests FAILED:", "\t 12 - Scenario.login (Failed)", "\t 40 - UnitTests.3 (Timeout)", "Errors while running CTest"]
        with mock.patch("verify.stage_context.read_lines", return_value=summary):
            shell = self.shell("ctest -j")
            with self.assertRaises(StageFailedError):
                GpuReleaseStage().run(shell)
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA} Scenario.login UnitTests.3", shell.list_call)
        self.assertEqual(list_failed_ctest(["The following tests FAILED:", "  3 - A (Failed)", "x", "  4 - B (Failed)"]), ["A"], "요약 밖의 줄은 보지 않는다")
        shell = self.shell()
        shell.map_resume = {"cpu.nogpu": ("b" * 40, ("UnitTests.3",))}
        GpuReleaseStage().run(shell)
        self.assertEqual(self.commands(shell), ["ctest -j6 --output-on-failure -LE ^(load|soak)$"], "다른 칸의 진 기록은 gpu-release 범위를 바꾸지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA}", shell.list_call, "통과하면 칸을 지운다")

    def test_gpu_release_records_passed_stages_of_failed_chains(self) -> None:
        """통과가 유효한 체인 단계를 진 이름과 함께 적는다: 진 체인의 보고가 통과를 확인한 단계와, 앞선 통과가 덮어 이번에 뺀 단계다(적지 않으면 잇는 실행이 범위 밖이던 단계까지 돈다).
        뺐어도 돌아서 진 단계는 적지 않는다."""
        a, b, c, d = (f"game/{name}.scenario.xml" for name in "abcd")
        shell = self.shell("ctest -j")
        shell.gpu_plan = GpuPlan(("Scenario.hub",), (), "범위", (a, c))   # a 는 체인의 첫 단계라 뺐어도 돈다
        with mock.patch("verify.stage_context.read_lines", return_value=["The following tests FAILED:", "\t 12 - Scenario.hub (Failed)"]), \
                mock.patch("verify.stage_context.read_failed_chain_stages", return_value={a: False, b: True, d: False}) as read_stages:
            with self.assertRaises(StageFailedError):
                GpuReleaseStage().run(shell)
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA} Scenario.hub --passed-stages {b} {c}", shell.list_call)
        folder = self.root / "build" / "Ninja-Release"
        read_stages.assert_called_once_with(folder / "Bin" / DIR_AUTOMATION, (folder / "Testing/Logs/verify.ctest.all.log.start").stat().st_mtime)

    def test_chain_with_no_stage_left_is_not_failed_in_range_run(self) -> None:
        """범위가 단계를 뺀 실행에서 돌 단계가 남지 않아 건너뜀(종료 13)으로 끝난 체인은 진 것이 아니다. 진 것으로 적으면 다음 실행도 같은 항목을 돌 것 없이 다시 띄운다."""
        self.assertFalse(is_failed_ctest_type(None, False), "통과 줄")
        self.assertFalse(is_failed_ctest_type("Skipped", True), "범위 실행의 건너뜀")
        self.assertTrue(is_failed_ctest_type("Skipped", False), "범위 없는 실행의 건너뜀은 전제를 못 맞춘 것이다")
        self.assertTrue(is_failed_ctest_type("Failed", True))
        self.assertTrue(is_failed_ctest_type("Timeout", True))

    def test_gpu_release_cut_by_time_limit_keeps_unfinished_items(self) -> None:
        """단계 시한이 ctest 를 끊어 끝 요약이 없으면 범위에서 통과한 줄이 없는 항목을 모두 적는다. 칸을 지우면 다음 실행이 통과한 항목까지 범위 전체를 다시 돈다."""
        cut = ["  1/3 Test  #1: UnitTests.0 .......................   Passed    4.74 sec", "  2/3 Test  #2: Scenario.a ......................***Failed   13.02 sec",
               "    Start 3: Scenario.b"]
        self.assertEqual(list_pending_ctest(cut, ["UnitTests.0", "Scenario.a", "Scenario.b", "Scenario.c"]), ["Scenario.a", "Scenario.b", "Scenario.c"], "진 것 · 돌던 것 · 시작하지 못한 것")
        self.assertEqual(list_pending_ctest(cut, None), [], "범위를 모르는 전체 실행은 이름을 대지 못한다")
        self.assertEqual(list_pending_ctest([*cut, "The following tests FAILED:", "\t 2 - Scenario.a (Failed)"], ["UnitTests.0", "Scenario.a", "Scenario.b"]), ["Scenario.a"],
                         "끝 요약이 있으면 그 이름이다")
        shell = self.shell("ctest -j")
        shell.passed_tests.append("Pack.CookedContent")
        shell.gpu_plan = GpuPlan(("Pack.CookedContent", "UnitTests.0", "Scenario.a", "Scenario.b"), (), "범위", ("game/x.scenario.xml",))
        shell.output = cut
        with mock.patch("verify.stage_context.read_lines", return_value=cut):
            with self.assertRaises(StageFailedError):
                GpuReleaseStage().run(shell)
        stages = "--passed-stages game/x.scenario.xml"
        list_order = ["ctest" if line.startswith("ctest") else "ingest" if "verify-history ingest" in line else line.partition(f"{SHA} ")[2]
                      for line in shell.list_call if line.startswith("ctest") or "verify-history ingest" in line or "verify-history failed" in line]
        self.assertEqual(list_order, [f"UnitTests.0 Scenario.a Scenario.b {stages}", "ctest", f"Scenario.a Scenario.b {stages}", "ingest", f"Scenario.a Scenario.b {stages}"],
                         "못 끝낸 항목을 ctest 앞에서 적고 항목이 통과하는 대로 줄인다 - ctest 가 끝나기 전에 묶음 검증이 죽어도 남는다. 이 실행이 앞에서 통과시킨 항목은 처음부터 없다")
        shell = self.shell()
        GpuReleaseStage().run(shell)
        self.assertEqual([line for line in shell.list_call if "verify-history failed" in line], [f"py -3 -m Scripts verify-history failed gpu-release {SHA}"],
                         "범위를 모르는 전체 실행은 도는 동안 적지 않는다")

    def test_server_unit_records_failed_cases_and_resume_runs_only_failed(self) -> None:
        """server unit 은 보고의 진 케이스 이름을 cpu.server 칸에 적고, 앞 실행의 그 칸이 이어 돌 수 있으면 그 케이스만 --test-filter 로 돈다."""
        map_case = {"0/2": [{"name": "SessionTest.Login", "result": "Failed"}, {"name": "SessionTest.Logout", "result": "Passed"}], "1/2": [{"name": "ShardTest.Move", "result": "Failed"}]}

        def fail_with_report(line: str) -> bool:
            shard = line.rpartition("--test-shard=")[2]
            if shard in map_case:
                write_fixture_json(ServerUnitJob.make_report_path(self.root, shard), make_test_report(ReportType.UnitTest, {}, map_case[shard]))
            return "Server.exe" in line

        base = "b" * 40
        shell = self.shell(fail_with_report)
        self.assertFalse(ServerUnitJob().run(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA} SessionTest.Login ShardTest.Move", shell.list_call, "몫마다의 진 케이스를 모은다")
        self.assertEqual(shell.recorded_count, 2, "실패 요약에 갈래 이름이 아니라 진 케이스마다 한 줄을 적는다")
        del map_case["1/2"]
        shell = self.shell(fail_with_report)
        self.assertFalse(ServerUnitJob().run(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA}", shell.list_call, "한 몫이라도 보고 없이 지면(크래시) 칸을 비워 다음 실행이 전체를 돈다")
        self.assertEqual(shell.recorded_count, 2, "이름을 모르는 진 몫도 실패 요약에서 빠지지 않는다")
        shell = self.shell("Server.exe")
        shell.map_resume = {"cpu.server": (base, ("SessionTest.Login", "ShardTest.Move"))}
        self.assertFalse(ServerUnitJob().run(shell))
        self.assertTrue(self.commands(shell)[0].endswith(" --test-filter=SessionTest.Login,ShardTest.Move"), self.commands(shell))
        self.assertEqual(len(self.commands(shell)), 1, "진 케이스만 도는 실행은 나누지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA}", shell.list_call, "보고 없이 지면(크래시) 칸을 지워 다음 실행이 전체를 돈다")
        shell = self.shell()
        self.assertTrue(ServerUnitJob().run(shell))
        self.assertIn(f"py -3 -m Scripts verify-history failed cpu.server {SHA}", shell.list_call, "통과하면 칸을 지운다")

    def test_flaky(self) -> None:
        shell = self.shell()
        FlakyStage().run(shell)
        self.assertEqual(shell.list_call, ["py -3 -m Scripts verify-history flaky"])
        self.expect_failure(FlakyStage(), "flaky", f"WINDOWS_FAILED (흔들림이 문턱을 넘었다 - build/Verify/flaky.log) - Linux 를 돌리지 않는다 sha={SHA}")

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
        """측정 동안 같은 폴더의 토큰을 다른 도구(= 다른 프로세스의 tidy · 셰이더 검사)가 하나도 쥐지 못하고, 끝나면 놓는다."""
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
        """빈 예산 · 표에 없는 시나리오 · 할당 수 · 메모리 같은 결함은 끝 줄 LOAD_OVER_BUDGET= 가 없다 — 다시 돌려도 같아 곧바로 진다."""
        shell, failed = self.run_load([True], ["[load-budget] game.testbed.load.characters x50: 예산이 비었거나"])
        self.assertEqual(failed, "부하 예산 표 · 보고 결함 - build/Verify/loadbudget.log")
        self.assertEqual(self.commands(shell), [self.LOAD, self.BUDGET])

    def test_load_over_budget_items_repeat_and_use_median(self) -> None:
        """시간이 넘은 ctest 항목만 두 번 더 돌리고, 첫 표지로 다시 견줘 세 보고의 중앙값을 본다. 중앙값이 예산 안이면 통과, 아니면 진다."""
        rerun = r"ctest -j6 --output-on-failure -L ^load$ -R ^Scenario\.testbed\.load\.benchmark\.x1$|^Scenario\.testbed\.load\.characters\.x200$ --repeat until-fail:2"
        over_budget = "LOAD_OVER_BUDGET=Scenario.testbed.load.benchmark.x1 Scenario.testbed.load.characters.x200"
        for second_fails, want in ((False, None), (True, "부하 예산 퇴행 - build/Verify/loadbudget.log")):
            with self.subTest(second_fails=second_fails):
                shell, failed = self.run_load([True, second_fails], ["[load-budget] 시나리오 18 개", over_budget])
                self.assertEqual(failed, want)
                self.assertEqual(self.commands(shell), [self.LOAD, self.BUDGET, rerun, self.BUDGET])

    def test_load_dry_run_hides_windows(self) -> None:
        shell = self.shell(dry_run=True)
        LoadStage().run(shell)
        self.assertIn("[dry] SW_SHOW_WINDOWS=0 ctest -j6 --output-on-failure -L ^load$ > Testing/Logs/verify.ctest.load.log", shell.list_line, "부하 항목 전부를 창을 숨기고 잰다")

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

    def test_periodic_detached_body(self) -> None:
        """떼어 낸 주기 검증은 시나리오 전부(`changed --every-scenario`, 범위 기준은 periodic 통과 기록)를 돌고 진 것을 결과 줄에 적는다. 부하는 재지 않는다(성능 최적화 때 load 단계가 잰다)."""
        scenarios = "py -3 -m Scripts verify-history changed --preset Ninja-Release --base origin/main --every-scenario"
        for failing, want in (("", "PASSED sha={sha} 진 것 없음"), ("verify-history changed", f"FAILED sha={{sha}} 시나리오(build/Verify/periodic.log · 다시: {scenarios})")):
            with self.subTest(failing=failing):
                shell = self.shell(failing) if failing else self.shell()
                shell.output = ["[Changed] run a", f"{FAILED_ROW_HEAD}p/a.scenario.xml GoldenMismatch - [백엔드 vk] differs"] if "changed" in failing else []
                self.assertEqual(PeriodicStage().run_detached(shell), 1 if failing else 0)
                self.assertEqual(self.commands(shell), [scenarios])
                self.assertEqual(shell.list_scope, [("periodic", "push 뒤")])
                self.assertEqual(PeriodicStage().read_last_result(self.root), "PERIODIC_RESULT=" + want.format(sha=SHA))
                self.assertEqual(any("verify-history pass periodic" in line for line in shell.list_call), not failing)
                self.assertEqual(read_failures(self.root), [], "묶음 끝의 실패 요약에 섞지 않는다")
        shell = self.shell("verify-history changed")
        shell.output = [f"{FAILED_ROW_HEAD}p/a.scenario.xml GoldenMismatch - [백엔드 vk] differs"]
        PeriodicStage().run_detached(shell)
        self.assertEqual(PeriodicStage().list_failed_lines(self.root), shell.output, "다음 실행이 시작에서 찍을 진 줄")

    def test_stop_request_interrupts_the_detached_stage(self) -> None:
        """물러나라는 표지가 생기면 도는 자식 트리를 끝내고, 그 뒤로는 띄우지 않으며, 결과 줄만 INTERRUPTED 로 남긴다(시한 실패 · 통과 기록 · 단계 시간 없음)."""
        class Sleeper(BackgroundStage):
            name, record, time_limit, stop_time_limit, last_start = "sleeper", "sleeper", "_preflightPeriodicSeconds", "_preflightPeriodicStopSeconds", "build"
            title, result_prefix, log, lock = "잠", "SLEEPER_RESULT=", "sleeper.log", "sleeper.lock"

            def run_body(self, shell: StageContext) -> tuple[int, str]:
                code = shell.run([sys.executable, "-c", "print('떴다', flush=True); import time; time.sleep(120)"], "child.log", utf8=True, on_line=lambda _: request.touch())
                late = shell.run([sys.executable, "-c", "pass"], "late.log")
                return code or late, "꼬리"

        request = self.root / Sleeper().stop_request
        shell = StageContext(self.root, SHA, PreflightParams("build", 1), "")
        list_record: list[tuple[str, ...]] = []
        shell.run_script = lambda arguments: list_record.append(tuple(arguments)) or 0
        started = time.monotonic()
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertNotEqual(Sleeper().run_detached(shell), 0)
        self.assertLess(time.monotonic() - started, 60)
        self.assertEqual(Sleeper().read_last_result(self.root), f"SLEEPER_RESULT=INTERRUPTED sha={SHA} 꼬리")
        self.assertEqual(list_record, [], "통과 기록 · 단계 시간을 적지 않는다")
        self.assertFalse((self.root / "late.log").exists(), "물러난 뒤에는 자식을 띄우지 않는다")
        self.assertEqual(read_failures(self.root), [])

    def test_real_child_streams_lines_and_lines_carry_time_and_stage(self) -> None:
        shell = StageContext(self.root, SHA, PreflightParams("build", 1), "")
        shell.use_time_limit(_make_limit(3600))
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
        self.assertTrue(_wait_process_exit(list_pid[0], 30), "손자가 살아남았다")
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
            self.assertTrue(_wait_process_exit(pid, 30), "손자가 살아남았다")

    def test_results_keep_failed_lines_only(self) -> None:
        (self.root / "a.log").write_text("[2026-11-18 10:00:00] [Info] [Scenario] per-backend failure: game.vfxsort: GoldenMismatch dx11,dx12,vk,gl - differs\n"
                                         "[2026-11-18 10:00:01] [Info] [Scenario] SCENARIO_RESULT=FAILED stages=8 failed=4 notRun=0\n", encoding="utf-8")
        (self.root / "b.log").write_bytes(b"TEST_RESULT=PASSED run=10 failed=0 skipped=1\r\nSCENARIO_RESULT=PASSED stages=2 failed=0 notRun=0\r\n")
        self.assertEqual(collect_results([self.root / "a.log", self.root / "b.log", self.root / "missing.log"]),
                         ["SCENARIO_RESULT=FAILED stages=8 failed=4 notRun=0", "per-backend failure: game.vfxsort: GoldenMismatch dx11,dx12,vk,gl - differs"])


class RunTest(PreflightTest):
    """실행기 — 차례 · 겹침 · 기록 · 멈춤."""

    BUILD = ["lint --all", "check-content", "clean-dev-caches", "--preset Ninja-Release", "check-content", "-L import", "--preset Ninja-Shipping", "--preset Ninja-Release-Server", "--preset Ninja-Shipping-Server", "shipping-check --skip-build",
             "--preset Ninja-Debug", "-cook-development-shaders", "startup-check", "-R ^Pack", "-cook-shaders-sample"]
    COOK, CHANGED = "-R ^Pack", "verify-history changed"
    WEB = "--preset Web-Shipping"   # build 뒤의 web 단계 — --from changed|cpu|gpu-release 로도 선다
    REST = [CHANGED, "Server.exe", "vscode-extension", "-LE ^(load|soak)$", "flaky"]
    LOAD = ["-L ^load$", "load-budget"]   # 기본 실행에 없다 — --from load · --until load 로 고를 때만 gpu-release 뒤에 선다
    AFTER = ["linux-verify all"]
    PERIODIC = "preflight periodic"   # 주기 검증은 Linux 까지 끝난 뒤 띄운다(--from cpu 뒤로는 띄우지 않는다)
    BUILD_STEP_RECORDS = ["build.Ninja-Release", "build.separate", "build.startup", "build.import", "build.shaderwarm", "build.shipping", "build.packs", "build.wgslsample", "build.debug"]
    CPU_STEP_RECORDS = ["cpu.server", "cpu.extensions"]

    def order(self, **options: object) -> list[str]:
        """--dry-run 이 찍는 명령 차례 — 알아볼 낱말로 줄인다."""
        shell = self.shell(skipped=options.pop("skipped", ()), dry_run=True, **options)
        self.assertEqual(self.run_all(shell), 0)
        list_key: list[str] = []
        for line in shell.list_line:
            if line.startswith("[dry] ") and not any(word in line for word in ("-- 갈래", "ingest", "cmake --build", SEPARATE_BUILD_FILE, "통과 기록", "(--until)", "--test-shard=1/2")):
                command = f"{line.removeprefix('[dry] ').split(' > ')[0]} "
                list_key.append(next(key for key in [self.CHANGED, *self.BUILD, self.WEB, "shipping-check", self.PERIODIC, *self.REST, *self.LOAD, *self.AFTER] if f"{key} " in command or (key in command and not key.startswith("--preset"))))
        return list_key

    def test_order_per_arguments(self) -> None:
        self.assertEqual(self.order(), [*self.BUILD, self.WEB, *self.REST, *self.AFTER, self.PERIODIC])
        self.assertEqual(self.order(no_linux=True), [*self.BUILD, self.WEB, *self.REST, self.PERIODIC])
        self.assertLess(self.BUILD.index("-cook-development-shaders"), self.BUILD.index("startup-check"), "주 창은 구운 셰이더만 쓴다 - 굽기 전에 띄우면 셰이더를 바꾼 묶음의 기동 확인이 진다")
        self.assertLess(self.BUILD.index("startup-check"), self.BUILD.index(self.COOK), "기동이 지면 App 을 띄우는 팩 굽기를 시작하지 않는다")
        inputs = ["--preset Ninja-Release", "-L import", "--preset Ninja-Release-Server"]   # 건너뛴 build 가 만드는 것 가운데 뒤 단계의 입력만, build 의 차례대로
        shipping = [*self.REST[:2], "shipping-check", *self.REST[2:]]
        self.assertEqual(self.order(start="changed", no_linux=True), [*inputs, "-cook-development-shaders", self.COOK, self.WEB, *shipping, self.PERIODIC])   # changed 가 쓸 셰이더 · 팩
        self.assertEqual(self.order(start="cpu", no_linux=True), [*inputs, "-cook-development-shaders", self.COOK, self.WEB, *shipping[1:]], "gpu-release 도 셰이더 · 팩을 읽는다")
        self.assertEqual(self.order(start="gpu-release", no_linux=True), ["--preset Ninja-Release", "-L import", "-cook-development-shaders", self.COOK, self.WEB, "-LE ^(load|soak)$", "flaky"])
        self.assertEqual(self.order(start="linux"), ["flaky", *self.AFTER])
        self.assertEqual(self.order(start="linux", record=True), ["flaky", *self.AFTER])
        self.assertEqual(self.order(skipped=["build", "tidy", "cpu"], no_linux=True), ["lint --all", "check-content", "clean-dev-caches", "--preset Ninja-Release", "-L import", "-cook-development-shaders", self.COOK, self.WEB, self.CHANGED, "-LE ^(load|soak)$", "flaky", self.PERIODIC])
        self.assertEqual(self.order(skipped=["linux"]), [*self.BUILD, self.WEB, *self.REST, self.PERIODIC])

    def test_load_runs_only_when_chosen(self) -> None:
        """load 는 성능 최적화 때만 돈다(사용자 결정 2026-12-28) — 기본 `--dry-run` 에 없고 `--from load` · `--until load` 로 고를 때만 gpu-release 뒤에 선다."""
        for options in ({}, {"no_linux": True}, {"full": True}, {"start": "gpu-release"}, {"start": "linux"}, {"until": "gpu-release"}):
            with self.subTest(options=options):
                self.assertFalse(set(self.LOAD) & set(self.order(**options)))
        self.assertEqual(self.order(start="load", no_linux=True), ["--preset Ninja-Release", "-L import", "-cook-development-shaders", *self.LOAD, "flaky"], "--from load 도 Release 를 짓고 임포트 · 셰이더 굽기를 한 뒤 돈다")
        self.assertEqual(self.order(until="load")[-3:], ["-LE ^(load|soak)$", *self.LOAD])
        self.assertEqual(self.order(start="load", until="load"), ["--preset Ninja-Release", "-L import", "-cook-development-shaders", *self.LOAD], "측정만 본다")

    def test_inputs_of_inputs_are_prepared(self) -> None:
        """건너뛴 build 는 뒤 단계가 적은 입력이 다시 기대는 것까지 마련한다 — 단계는 바로 읽는 것만 적어도 된다."""
        with mock.patch.object(LoadStage, "inputs", (WARMED_SHADERS,)):
            self.assertEqual(self.order(start="load", until="load"), ["--preset Ninja-Release", "-L import", "-cook-development-shaders", *self.LOAD])
        self.assertLessEqual({preflight_stages.IMPORTED, WARMED_SHADERS}, set(COOKED_PACKS.inputs))
        self.assertIn(WARMED_SHADERS, preflight_stages.APP_STARTUP.inputs)

    def test_passed_run_records_every_stage(self) -> None:
        shell = self.shell()
        self.assertEqual(self.run_all(shell), 0)
        list_record = [line.split()[-2] for line in shell.list_call if "verify-history pass" in line]
        self.assertEqual([record for record in list_record if "." not in record], ["build", "web", "changed", "cpu", "gpu-release", "linux"], "묶음 검증은 tidy 기록을 적지 않는다")
        self.assertFalse(any(word in line for line in shell.list_call for word in ("-L ^load$", "load-budget", "verify-history skip load")), "고르지 않은 load 는 돌지 않고 통과 기록도 묻지 않는다")
        self.assertEqual(sorted(record for record in list_record if "." in record), sorted([*self.BUILD_STEP_RECORDS, *self.CPU_STEP_RECORDS]), "build · cpu 의 하위 일은 lint 빼고 제 기록을 남긴다")
        self.assertFalse(any("preflight tidy" in line for line in shell.list_call), "tidy 는 시킬 때만 돈다")
        self.assertIn(f"py -3 -m Scripts verify-history ok {SHA}", shell.list_call)
        self.assertEqual([line for line in shell.list_line if "=" + SHA in line], [OK_LINE, f"VERIFIED={SHA} (시작 단계 build)"])

    def test_load_budget_only_change_runs_only_gpu_release(self) -> None:
        """모든 기록이 옛 커밋이고 그 뒤 바뀐 것이 부하 예산 표뿐이면 build · changed · cpu 는 건너뛰고 gpu-release 는 돈다. 소스가 함께 바뀌면 다 돈다.
        건너뛰기 판정은 진짜 `read_skip_decision` 과 저장소의 Verify.json 이다(기록 파일 · git 만 가짜)."""
        root, old, budgets = get_project_root(), "b" * 40, "Scripts/verify/LoadBudgets.json"
        list_record = ["build", "web", "changed", "cpu", "gpu-release", "load", "tidy", *self.BUILD_STEP_RECORDS, *self.CPU_STEP_RECORDS]
        only_budget = ["changed", "Server.exe", "vscode-extension", "shipping-check", "--preset Ninja-Shipping", "--preset Ninja-Release-Server", "--preset Ninja-Debug", "--preset Web-Shipping"]
        for list_changed, skips in (((budgets,), True), ((budgets, "Source/a.cpp"), False)):
            with self.subTest(changed=list_changed), mock.patch.object(verify_record, "get_main_working_tree", return_value=root), \
                    mock.patch.object(verify_record, "read_stages", return_value=dict.fromkeys(list_record, old)), \
                    mock.patch.object(verify_record, "list_changed_between", return_value=list_changed):
                shell = self.shell(no_linux=True)
                original = shell.run_script
                shell.run_script = lambda arguments: (0 if verify_record.read_skip_decision(root, *arguments[2:])[0] else 1) if arguments[1] == "skip" else original(arguments)
                self.assertEqual(self.run_all(shell), 0)
                commands = "\n".join(self.commands(shell))
                for word in only_budget:
                    self.assertEqual(word not in commands, skips, word)
                self.assertIn("-LE ^(load|soak)$", commands)
                for record in ("build.shipping", "cpu.server"):
                    self.assertEqual(verify_record.read_skip_decision(root, record, SHA)[0], skips, record)
        self.assertNotIn(budgets, read_verify_list("_nonInputPaths", root), "push 게이트 · gpu-release 범위에는 입력이다")
        set_record = {stage.record for stage in list_stages()}
        for path, list_stage in read_verify_list_table("_stageNonInputPaths", root).items():
            self.assertLessEqual(set(list_stage), set_record, path)

    def test_skipped_stage_moves_its_record(self) -> None:
        shell = self.shell(skipped=["cpu"], no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertIn(f"py -3 -m Scripts verify-history pass cpu {SHA}", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history stage cpu --commit {SHA} --result skipped --seconds 0", shell.list_call)
        self.assertFalse(any("Server.exe" in line for line in shell.list_call))

    def test_build_steps_covered_by_their_records_are_skipped(self) -> None:
        """build 단계 기록은 없고(lint 로 졌다) 하위 일 기록이 이 커밋을 덮으면(그 뒤 입력 밖만 바뀌었다) 그 하위 일은 건너뛰고 lint 만 다시 돈다.
        덮지 않는 하위 일은 옛 기록을 지우고 돈 뒤 통과를 적는다. 단계 기록 · WINDOWS_OK 는 그대로 남는다."""
        covered = [record for record in self.BUILD_STEP_RECORDS if record != "build.debug"]
        shell = self.shell(skipped=covered, no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        build_calls = [line for line in self.commands(shell) if "cmake" in line or "-L import" in line or "shipping-check" in line]
        self.assertEqual(build_calls, ["cmake --preset Ninja-Debug", "cmake --build --preset Ninja-Debug -- -k 0", "cmake --preset Web-Shipping", "cmake --build --preset Web-Shipping -- -k 0"],
                         "덮지 않는 하위 일과 제 기록이 없는 web 단계만 돈다")
        self.assertIn("py -3 -m Scripts lint --all", shell.list_call, "lint 는 늘 다시")
        for record in covered:
            self.assertIn(f"{record}: 건너뜀(통과 기록이 이 커밋을 덮는다)", shell.list_line)
            self.assertFalse(any(line in (f"py -3 -m Scripts verify-history clear {record}", f"py -3 -m Scripts verify-history pass {record} {SHA}") for line in shell.list_call), record)
        cleared = shell.list_call.index("py -3 -m Scripts verify-history clear build.debug")
        self.assertLess(cleared, shell.list_call.index("cmake --preset Ninja-Debug"), "돌기 전에 옛 기록을 지운다")
        self.assertIn(f"py -3 -m Scripts verify-history pass build.debug {SHA}", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history pass build {SHA}", shell.list_call)
        self.assertIn(OK_LINE, shell.list_line)
        shell = self.shell("--build --preset Ninja-Debug", no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        self.assertFalse(any("verify-history pass build.debug" in line for line in shell.list_call), "진 하위 일은 기록을 남기지 않는다")
        self.assertIn(f"py -3 -m Scripts verify-history pass build.Ninja-Release {SHA}", shell.list_call, "단계가 져도 통과한 하위 일은 기록을 남긴다")

    def test_cpu_steps_covered_by_their_records_are_skipped(self) -> None:
        """cpu 의 하위 일 하나(extension tests)가 져 단계 기록이 없어도, 통과한 하위 일은 제 기록을 남기고 다시 부르면 건너뛴다. 진 하위 일만 다시 돈다."""
        shell = self.shell("vscode-extension", start="cpu", no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        passed = [record for record in self.CPU_STEP_RECORDS if f"py -3 -m Scripts verify-history pass {record} {SHA}" in shell.list_call]
        self.assertEqual(passed, ["cpu.server"], "진 하위 일만 기록을 남기지 않는다")
        self.assertFalse(any(f"verify-history pass cpu {SHA}" in line for line in shell.list_call))
        shell = self.shell(skipped=passed, start="cpu", no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        cpu_calls = [line for line in self.commands(shell) if any(word in line for word in ("Server.exe", "vscode-extension"))]
        self.assertEqual(cpu_calls, ["py -3 -m Scripts vscode-extension test Tools/launch-args Tools/comment-fold Tools/asset-guid Tools/shader-assist"])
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

    def test_rebuilt_server_clears_stale_shipping_record(self) -> None:
        """cpu 의 입력으로 서버 폴더를 이 커밋으로 다시 지으면, 그 폴더를 함께 지은 배포 갈래의 다른 커밋 기록을 지운다. 이 커밋을 덮는 기록은 둔다."""
        clear = "py -3 -m Scripts verify-history clear build.shipping"
        for skipped, cleared in (((), True), (("build.shipping",), False)):
            with self.subTest(skipped=skipped):
                shell = self.shell(skipped=skipped, start="cpu", no_linux=True)
                self.assertEqual(self.run_all(shell), 0)
                self.assertEqual(clear in shell.list_call, cleared)
        shell = self.shell(start="cpu", no_linux=True)
        self.run_all(shell)
        self.assertLess(shell.list_call.index(clear), shell.list_call.index("cmake --preset Ninja-Release-Server"), "짓기 전에 지운다")

    def test_failed_run_records_skipped_stages(self) -> None:
        """--from 으로 건너뛰고 기록이 덮지 못한 앞 단계는 실행기가 모아 둔다(뒤 단계가 그 단계의 산출물을 직접 짓는다). 진 기록은 이름만 적는다."""
        with mock.patch("verify.stage_context.read_lines", return_value=["The following tests FAILED:", "\t 12 - Scenario.login (Failed)"]):
            shell = self.shell("-LE ^(load|soak)$", skipped=["cpu"], start="gpu-release", no_linux=True)
            self.assertEqual(self.run_all(shell), 1)
        self.assertEqual(shell.skipped_records, ["build", "changed"], "기록이 덮은 cpu 는 옮기고 면제로 적지 않는다(뒤에서 도는 tidy 는 범위 안)")
        self.assertIn(f"py -3 -m Scripts verify-history failed gpu-release {SHA} Scenario.login", shell.list_call)

    def test_resumed_gpu_release_pass_is_recorded_for_push(self) -> None:
        """진 단계와 그 뒤 바뀐 것만 돈 gpu-release 가 통과하면 단계 기록과 build/Verify/ok 가 이 커밋으로 적힌다(push 게이트는 앞 실행의 통과와 이번 통과의 합을 받는다).
        다시 지면 어느 것도 적지 않고, 돌지 않은 통과 단계는 기록에 남는다."""
        stage = "game/a.scenario.xml"
        for fails, code in ((lambda line: False, 0), (lambda line: "-R ^Scenario" in line, 1)):
            with self.subTest(code=code):
                shell = self.shell(fails, skipped=["build", "changed", "cpu"], no_linux=True)
                shell.map_resume = {"gpu-release": ("b" * 40, ("Scenario.hub",))}
                shell.gpu_plan = GpuPlan(("Scenario.hub",), (), "범위", (stage,))
                self.assertEqual(self.run_all(shell), code)
                self.assertIn(r"ctest -j6 --output-on-failure -E ^Pack\.CookedContent$ -R ^Scenario\.hub$ -LE ^(load|soak)$", shell.list_call)
                self.assertEqual(shell.list_plan_pending, [("Scenario.hub",)])
                self.assertEqual(f"py -3 -m Scripts verify-history pass gpu-release {SHA}" in shell.list_call, code == 0)
                self.assertEqual(f"py -3 -m Scripts verify-history ok {SHA}" in shell.list_call, code == 0)
                self.assertEqual([line for line in shell.list_call if "verify-history failed gpu-release" in line][-1].partition(SHA)[2],
                                 f" Scenario.hub --passed-stages {stage}" if code else "", "통과하면 칸을 지우고, 지면 진 이름과 통과가 유효한 단계가 남는다")

    def test_until_stops_without_the_push_mark(self) -> None:
        """--until 은 그 단계까지만 돈다 — 돈 단계의 통과 기록은 남기고(다음 전체 실행이 건너뛴다) push 표지(build/Verify/ok)와 뒤 단계 · 떼어 띄우는 단계는 건드리지 않는다."""
        shell = self.shell(until="changed")
        self.assertEqual(self.run_all(shell), 0)
        self.assertIn(f"py -3 -m Scripts verify-history pass changed {SHA}", shell.list_call)
        self.assertFalse(any(f"verify-history ok {SHA}" in line for line in shell.list_call), "push 표지를 쓰지 않는다")
        self.assertFalse(any(f"verify-history pass cpu {SHA}" in line or f"verify-history pass gpu-release {SHA}" in line for line in shell.list_call), "뒤 단계는 돌지 않는다")
        self.assertFalse(any(line.startswith("WINDOWS_OK=") for line in shell.list_line))
        self.assertTrue(any(line.startswith(f"UNTIL_OK={SHA}") for line in shell.list_line), shell.list_line[-3:])

    def test_until_runs_a_stage_not_blocking_push(self) -> None:
        """push 를 막지 않는 단계(WINDOWS_OK 뒤)도 --until 이 고르면 그 단계를 돌고 push 표지 없이 멈춘다(돌지 않고 멈추면 `UNTIL_OK` 가 돌지 않은 단계를 통과로 알린다)."""
        shell = self.shell(until="load")
        with mock.patch.object(LoadStage, "is_blocking_push", return_value=False):
            self.assertEqual(self.run_all(shell), 0)
        self.assertIn("ctest -j6 --output-on-failure -L ^load$", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history pass load {SHA}", shell.list_call)
        self.assertFalse(any(f"verify-history ok {SHA}" in line for line in shell.list_call), "push 표지를 쓰지 않는다")
        self.assertFalse(any("verify-history flaky" in line for line in shell.list_call), "뒤 단계는 돌지 않는다")
        self.assertTrue(any(line.startswith(f"UNTIL_OK={SHA}") for line in shell.list_line), shell.list_line[-3:])

    def test_dry_run_writes_no_record(self) -> None:
        shell = self.shell(dry_run=True)
        self.run_all(shell)
        self.assertTrue(all("verify-history skip" in line for line in shell.list_call), shell.list_call)

    def test_input_without_maker_stage_stops_before_start(self) -> None:
        """입력으로 적기만 하고 앞 단계의 steps · 갈래의 provides 어디에도 없으면 실행기가 시작에서 멈춘다(구운 팩이 입력에만 적혀 한 번도 구워지지 않았다)."""
        orphan = type("OrphanStage", (Stage,), {"name": "orphan", "last_start": "orphan", "time_limit": None, "inputs": (COOKED_PACKS,)})()
        with self.assertRaisesRegex(ValueError, "orphan 단계의 입력 CookedPacks"):
            PreflightRun(self.shell(), [orphan])
        maker = type("MakerStage", (Stage,), {"name": "maker", "last_start": "maker", "time_limit": None, "steps": (*COOKED_PACKS.inputs, COOKED_PACKS)})()
        PreflightRun(self.shell(), [maker, orphan])   # 앞 단계가 만들면 된다
        unmade = type("UnmadeStage", (Stage,), {"name": "unmade", "last_start": "unmade", "time_limit": None, "steps": (COOKED_PACKS,)})()
        with self.assertRaisesRegex(ValueError, "unmade 단계의 입력 PresetBuild"):
            PreflightRun(self.shell(), [unmade])   # 차례 안의 입력도 본다
        with self.assertRaisesRegex(ValueError, "orphan 단계의 입력 CookedPacks"):
            PreflightRun(self.shell(), [orphan, maker])   # 뒤 단계가 만드는 것은 받을 수 없다

    def test_failed_jobs_are_joined_and_named(self) -> None:
        shell = self.shell(lambda line: "lint --all" in line or "--build --preset Ninja-Shipping " in line)
        self.assertEqual(self.run_all(shell), 1)
        self.assertIn(f"WINDOWS_FAILED (Ninja-Shipping build) - Linux 를 돌리지 않는다 sha={SHA}", shell.list_line, "갈래 안의 까닭")
        self.assertIn(f"WINDOWS_FAILED (lint --all · shipping build) - Linux 를 돌리지 않는다 sha={SHA} · 실패 2 건 build/Verify/failures.md", shell.list_line)
        self.assertEqual([(failure.stage, failure.item, failure.category) for failure in read_failures(self.root)],
                         [("build", "lint --all", "Exit"), ("build", "Ninja-Shipping build", "Build")], "갈래가 적은 줄만 — 단계 줄은 겹쳐 적지 않는다")
        self.assertTrue(all(failure.rerun for failure in read_failures(self.root)), "줄마다 다시 돌릴 명령")
        self.assertFalse(any(f"verify-history pass build {SHA}" in line for line in shell.list_call))
        self.assertTrue(any("stage build" in line and "--result failed" in line for line in shell.list_call))

    def test_failure_blocks_only_what_needs_it(self) -> None:
        """하나가 져도 입력이 마련된 나머지는 끝까지 돌아 한 실행에서 실패를 모두 드러낸다. 입력을 만들지 못한 단계는 이름을 찍고 돌지 않으며, 어느 쪽이든 push 표지를 쓰지 않는다."""
        changed, cpu, gpu, debug = "verify-history changed", "Server.exe", "-LE ^(load|soak)$", "--build --preset Ninja-Debug"
        for failing, list_run, blocked in (
                ("lint --all", (debug, changed, cpu, gpu), ""),
                ("shipping-check --skip-build", (debug, changed, cpu, gpu), ""),   # 서버 빌드는 그 앞에 됐다
                (changed, (debug, cpu, gpu), ""),
                ("Server.exe", (debug, changed, gpu), ""),
                ("--build --preset Ninja-Debug", (changed, cpu, gpu), ""),
                ("--build --preset Ninja-Release-Server ", (debug, changed, gpu), "cpu"),
                ("startup-check", (debug,), "web · changed · cpu · gpu-release"),
                ("--build --preset Ninja-Release ", (debug,), "web · changed · cpu · gpu-release")):
            with self.subTest(failing=failing):
                shell = self.shell(failing, no_linux=True)
                self.assertEqual(self.run_all(shell), 1)
                commands = "\n".join(self.commands(shell)) + "\n".join(line for line in shell.list_call if changed in line)
                for word in (changed, cpu, gpu, debug):
                    if word not in failing:
                        self.assertEqual(word in commands, word in list_run, word)
                self.assertEqual([line for line in "\n".join(shell.list_line).splitlines() if line.startswith("돌지 않은 단계")], [f"돌지 않은 단계(입력이 마련되지 못했다): {blocked}"] if blocked else [])
                self.assertFalse(any("verify-history ok" in line for line in shell.list_call))
                self.assertFalse(any(line.startswith("WINDOWS_OK=") for line in shell.list_line))

    def test_every_failed_stage_is_named_at_the_end(self) -> None:
        shell = self.shell(lambda line: "verify-history changed" in line or "-LE ^(load|soak)$" in line, no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        last_lines = shell.list_line[-1].splitlines()
        self.assertEqual([line.split(" ")[0] for line in last_lines], ["CHANGED_FAILED", "WINDOWS_FAILED"], "진 단계마다 한 줄")
        self.assertIn("실패 2 건", last_lines[-1])

    def test_changed_failure_records_its_command(self) -> None:
        shell = self.shell("verify-history changed")
        self.assertEqual(self.run_all(shell), 1)
        self.assertTrue(any(line.startswith(f"CHANGED_FAILED sha={SHA}") for line in shell.list_line))
        self.assertEqual([failure.rerun for failure in read_failures(self.root)], ["py -3 -m Scripts verify-history changed --preset Ninja-Release --base origin/main"], "좁은 명령이 없는 줄은 단계가 돌린 명령")

    def test_tidy_is_never_launched(self) -> None:
        """묶음 검증은 tidy 를 띄우지 않는다(사용자 결정 2026-12-31) — 사용자가 시킬 때 `preflight tidy` 로 돌린다."""
        shell = self.shell(no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertFalse(any("preflight tidy" in line for line in shell.list_call))
        self.assertIn(OK_LINE, shell.list_line)

    def test_periodic_is_launched_last_and_clears_the_stop_request(self) -> None:
        """주기 검증은 Linux 까지 끝난 뒤, 끝 줄 앞에서 띄운다(GPU 를 다투지 않고 끝 줄은 마지막 줄 그대로다). 띄우기 전에 이 실행이 시작에서 만든 물러나라는 표지를 지운다.
        Linux 가 져도 Windows 는 통과했으니 띄우고, push 를 막는 단계가 지거나 --from cpu 뒤로는 띄우지 않는다."""
        launch = f"py -3 -m Scripts preflight periodic --sha {SHA}"
        request = self.root / PeriodicStage().stop_request
        for failing, launched in (("", True), ("linux-verify all", True), ("verify-history changed", False)):
            with self.subTest(failing=failing):
                request.parent.mkdir(parents=True, exist_ok=True)
                request.touch()
                shell = self.shell(failing) if failing else self.shell()
                self.run_all(shell)
                self.assertEqual(launch in shell.list_call, launched)
                self.assertEqual(request.exists(), not launched, "다시 띄우는 실행만 표지를 지운다")
                if launched:
                    self.assertGreater(shell.list_call.index(launch), next(index for index, line in enumerate(shell.list_call) if "linux-verify all" in line))
                    self.assertRegex(shell.list_line[-1], "^(VERIFIED=|LINUX_FAILED)", "끝 줄 뒤에 찍지 않는다")
                    self.assertFalse(any("verify-history pass periodic" in line for line in shell.list_call), "기록은 떼어 낸 프로세스가 적는다")
        shell = self.shell(start="cpu", no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertNotIn(launch, shell.list_call)
        self.assertEqual(shell.skipped_records, ["build", "changed"], "떼어 띄우는 단계는 면제로 적지 않는다")
        self.assertIn(OK_LINE, self.shell_lines(no_linux=True), "WINDOWS_OK 판정은 그대로다")

    def shell_lines(self, **options: object) -> list[str]:
        shell = self.shell(**options)
        self.run_all(shell)
        return shell.list_line

    def test_tidy_needs_the_release_build(self) -> None:
        shell = self.shell("--build --preset Ninja-Release ", no_linux=True)
        shell.fails = lambda line: line == "cmake --build --preset Ninja-Release -- -k 0"
        self.assertEqual(self.run_all(shell), 1)
        self.assertFalse(any("preflight tidy" in line for line in shell.list_call), "컴파일 DB 가 이 커밋의 것이 아니다")

    def test_after_push_failure_keeps_windows_ok(self) -> None:
        shell = self.shell("linux-verify all")
        self.assertEqual(self.run_all(shell), 1)
        self.assertTrue(shell.list_line[-1].startswith(f"LINUX_FAILED sha={SHA}"), shell.list_line[-1])
        self.assertIn(OK_LINE, shell.list_line)
        self.assertFalse(any("verify-history pass linux" in line for line in shell.list_call))

    def test_after_push_stage_does_not_run_when_head_moved(self) -> None:
        """WINDOWS_OK 뒤 linux 는 띄울 때의 작업 폴더를 WSL 에 옮긴다 — 앞 단계가 도는 동안 HEAD 가 옮겨 갔으면 검증한 커밋이 아닌 것을 본다."""
        shell = self.shell()
        shell.head_drift = "도는 중에 HEAD 가 bbbbbbbbbb 로 옮겨 가 입력 1 개가 바뀌었다(예: Source/a.cpp)"
        self.assertEqual(self.run_all(shell), 1)
        self.assertTrue(shell.list_line[-1].startswith(f"LINUX_FAILED sha={SHA}"), shell.list_line[-1])
        self.assertFalse(any("linux-verify" in line for line in shell.list_call), "linux 를 띄우지 않았다")
        self.assertFalse(any("verify-history pass linux" in line for line in shell.list_call))

    def test_golden_record_run_leaves_no_linux_record(self) -> None:
        shell = self.shell(record=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertFalse(any("verify-history pass linux" in line for line in shell.list_call))
        self.assertEqual(shell.list_line[-1], f"VERIFIED={SHA} (시작 단계 build)")

    def test_record_write_failure_stops(self) -> None:
        for failing, reason in ((f"verify-history pass build {SHA}", "build 통과 기록"), ("verify-history pass changed", "changed 통과 기록"), ("verify-history ok", "build/Verify/ok 쓰기")):
            shell = self.shell(failing)
            self.assertEqual(self.run_all(shell), 1)
            self.assertIn(f"WINDOWS_FAILED ({reason}) - Linux 를 돌리지 않는다 sha={SHA} · 실패 1 건 build/Verify/failures.md", shell.list_line)
            self.assertEqual([failure.item for failure in read_failures(self.root)], ["preflight"], "단계 밖에서 멈춘 것도 한 줄")

    def test_chosen_load_blocks_push(self) -> None:
        """고른 load 는 제 통과 기록 · 단계 시간 행을 남긴다. 지면 WINDOWS_OK 를 쓰지 않는다."""
        shell = self.shell(start="load", no_linux=True)
        self.assertEqual(self.run_all(shell), 0)
        self.assertIn("ctest -j6 --output-on-failure -L ^load$", shell.list_call)
        self.assertIn(f"py -3 -m Scripts verify-history pass load {SHA}", shell.list_call)
        self.assertTrue(any("verify-history stage load" in line and "--result passed" in line for line in shell.list_call), "단계 시간 표에 load 행이 생긴다")
        shell = self.shell("-L ^load$", start="load", no_linux=True)
        self.assertEqual(self.run_all(shell), 1)
        self.assertFalse(any(line.startswith("WINDOWS_OK=") for line in shell.list_line))
        self.assertTrue(shell.list_line[-1].startswith("WINDOWS_FAILED (Ninja-Release ctest load)"), shell.list_line[-1])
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
        self.assertIn(r"ctest -j6 --output-on-failure -E ^Pack\.CookedContent$ -LE ^(load|soak)$", shell.list_call, "입력으로 구운 팩 항목은 다시 돌지 않는다")
        shell = self.shell("--build --preset Ninja-Release ", start="gpu-release")
        self.assertEqual(self.run_all(shell), 1)
        self.assertFalse(any("verify-history pass build.Ninja-Release" in line for line in shell.list_call), "진 빌드는 기록을 남기지 않는다")

    def test_ctest_failures_are_recorded_before_exit(self) -> None:
        """진 ctest 항목 줄이 오면 그 항목과 그 사이 진 시나리오 보고를 곧바로 적는다 — 끝난 뒤가 아니라 자식이 도는 동안."""
        automation = self.root / "build/P/Bin/Automation"
        automation.mkdir(parents=True)
        shell = self.shell("ctest -j")
        shell.enter_stage("gpu-release", "단계 1/1 gpu-release")

        def write_reports() -> None:   # 표지(.start) 뒤에 쓰인 보고만 이번 실행의 것이다
            (automation / "s.vk.json").write_text(json.dumps(make_scenario_report({"name": "game.s", "result": "Failed", "startedAtUnixMs": 1, "backend": "Vulkan",
                                                                                   "failureType": "GoldenMismatch", "reason": "1.2% differing",
                                                                                   "reproduce": "App.exe -vk \"-log-file=D:/b/s.vk.log\" -unattended"})), encoding="utf-8")
            write_fixture_json(self.root / "build/P/Testing/Reports/UnitTests.1.json", make_test_report(ReportType.UnitTest, {}, [{"name": "SessionTest.Login", "result": "Failed"}, {"name": "SessionTest.Logout", "result": "Passed"}]))
            (automation / "t.vk.json").write_text(json.dumps(make_scenario_report({"name": "game.t", "result": "Passed", "startedAtUnixMs": 1, "backend": "Vulkan"})), encoding="utf-8")

        seen_before_exit: list[str] = []
        shell.on_spawn = write_reports
        shell.after_output = lambda: seen_before_exit or seen_before_exit.extend(failure.item for failure in read_failures(self.root))   # ctest 의 것만(뒤의 ingest 는 뺀다)
        shell.output = ["  1/2 Test  #1: UnitTests.0 .......................   Passed    4.74 sec",
                        "  2/2 Test  #2: Scenario.game ......................***Failed   13.02 sec"]
        self.assertFalse(shell.run_tests("P", "all"))
        self.assertEqual([(failure.stage, failure.item, failure.backend, failure.category, failure.log) for failure in read_failures(self.root)],
                         [("gpu-release", "game.s", "Vulkan", "GoldenMismatch", "D:/b/s.vk.log"), ("gpu-release", "Scenario.game", "", "Failed", "build/P/Testing/Logs/verify.ctest.all.log")])
        self.assertEqual(seen_before_exit, ["game.s", "Scenario.game"], "자식이 끝나기 전에 적었다")
        self.assertEqual([failure.rerun for failure in read_failures(self.root)], ["App.exe -vk \"-log-file=D:/b/s.vk.log\" -unattended",
                                                                                 'ctest --test-dir build/P -R "^Scenario\\.game$" --output-on-failure'], "항목 하나만 다시 돌리는 명령")
        shell.output = ["  1/1 Test  #1: UnitTests.1 ......................***Failed   13.02 sec"]
        self.assertFalse(shell.run_tests("P", "all"))
        self.assertEqual(read_failures(self.root)[-1].reason, "ctest Failed · SessionTest.Login", "단위 테스트 항목은 보고의 진 케이스 이름을 함께 적는다")
        self.assertIn("| gpu-release | game.s | Vulkan | GoldenMismatch | 1.2% differing | D:/b/s.vk.log | - |", (self.root / "build/Verify/failures.md").read_text(encoding="utf-8"))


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
        shell.use_time_limit(_make_limit(5))
        list_pid: list[int] = []
        started = time.monotonic()
        with contextlib.redirect_stdout(io.StringIO()):
            code = shell.run([sys.executable, "-c", child], "child.log", on_line=lambda line: list_pid.append(int(line)))
        self.assertNotEqual(code, 0)
        self.assertLess(time.monotonic() - started, 120)
        self.assertEqual(len(list_pid), 1)
        self.assertTrue(_wait_process_exit(list_pid[0], 30), "손자가 살아남았다")
        self.assertEqual([(failure.stage, failure.category, failure.log) for failure in read_failures(self.root)], [("cpu", "Timeout", "child.log")])
        self.assertIn("시한 5 초(_testSeconds)를 넘겨 자식 프로세스 트리를 끝냈다", (self.root / "child.log").read_text(encoding="utf-8"))

    def test_stage_and_its_job_share_the_stage_limit(self) -> None:
        shell = RealChildShell(self.root, start="slow")
        started = time.monotonic()
        with mock.patch("verify.stage_context.read_script_time_limit", return_value=1.0) as read_limit:
            self.assertEqual(PreflightRun(shell, [SlowStage()]).run(), 1)
        read_limit.assert_called_with("_slow")
        self.assertLess(time.monotonic() - started, 300, "시한이 없으면 자식 둘을 600 초 기다린다")
        self.assertEqual(sorted((failure.stage, failure.category, failure.log) for failure in read_failures(self.root)),
                         [("slow", "Timeout", "slow.job.log"), ("slow", "Timeout", "slow.log")], "갈래도 띄운 단계의 시한을 쓴다")
        self.assertFalse(any("verify-history pass" in line or "verify-history ok" in line for line in shell.list_call))
        self.assertTrue(any(line.startswith(f"WINDOWS_FAILED (slow · slow job) - Linux 를 돌리지 않는다 sha={SHA}") for line in shell.list_line))

    def test_expired_limit_fails_a_fake_child_too(self) -> None:
        """시한이 이미 지났으면 돌려받은 종료 코드가 0 이어도 진 것이다."""
        shell = self.shell()
        shell.use_time_limit(_make_limit(0))
        shell.after_output = lambda: time.sleep(0.2)
        self.assertNotEqual(shell.run(["x"], "x.log"), 0)


class MemoryJobsTest(unittest.TestCase):
    """동시 수는 코어 상한과 남은 커밋 메모리 가운데 작은 쪽이고, 추정치가 없으면 멈춘다. 메모리가 바닥나 진 줄은 따로 센다."""

    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "Scripts/verify").mkdir(parents=True)
        self.slots = self.make_slots(16)   # 이 기계에서 도는 작업자의 토큰과 섞지 않는다

    def test_three_types_of_chain_fit_together(self) -> None:
        """네 백엔드 체인 · 백엔드 하나 몫 · 차례로 도는 체인이 함께 들어간다. 모자라면 ctest 가 네 자리를 기다리는 체인을 뒤로 밀고 좁은 항목만 돌린다(gpu-release 가 그렇게 23 분을 돌았다)."""
        root = get_project_root()
        every_backend = next(len(row["scenario_backends"]) for row in json.loads((root / "Config/Build/CookContract.json").read_text(encoding="utf-8"))["platform_rhi_backends"] if row["platform"] == "Windows")
        one_backend = json.loads((root / "Config/Verify/ScenarioChains.json").read_text(encoding="utf-8"))["_oneBackendSlots"]
        self.assertGreaterEqual(read_verify_number("_ctestJobs", root), every_backend + one_backend + 1)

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
        (self.root / "Scripts/verify/Verify.json").write_text(json.dumps({"_comment": "테스트 표", **config}), encoding="utf-8")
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
        (self.root / "Scripts/verify/Verify.json").write_text(json.dumps({"_comment": "테스트 표", "_jobMegabytes": {"tidy": 1000}, "_memoryReserveMegabytes": 2000, "_jobWarmupSeconds": 0}), encoding="utf-8")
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
            (self.root / "Scripts/verify/Verify.json").write_text(json.dumps({"_comment": "테스트 표", "_jobMegabytes": {"tidy": 1000}, "_memoryReserveMegabytes": 2000}), encoding="utf-8")
            verify_config.MemoryAdmission("tidy", 3, self.root)

    def test_real_query_and_config(self) -> None:
        self.assertGreater(read_available_commit_bytes(), 0)
        root = get_project_root()
        for category in ("tidy", *(preset.preset for preset in (preflight_stages.RELEASE, preflight_stages.SERVER))):
            self.assertGreaterEqual(verify_config.count_memory_jobs(category, 4, root), 1)
        self.assertEqual(verify_config.MemoryAdmission("tidy", 4, root, cpu_slots=self.slots).run(lambda: "tidy"), "tidy")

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

    def test_every_background_stage_has_its_subcommand(self) -> None:
        """떼어 띄우는 단계의 하위 명령(`preflight <이름> --sha`)은 단계 표에서 생긴다 — `BackgroundStage.make_command` 이 부르는 꼴을 인자 선언이 받는다."""
        import argparse
        from verify.preflight import PreflightCommand
        parser = argparse.ArgumentParser()
        PreflightCommand().add_arguments(parser)
        list_background = [stage for stage in list_stages() if isinstance(stage, BackgroundStage)]
        self.assertEqual([stage.name for stage in list_background], ["tidy", "periodic"])
        for stage in list_background:
            args = parser.parse_args(stage.make_command(SHA)[5:])
            self.assertEqual((args.mode, args.sha), (stage.name, SHA))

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
                code = command.run(ScriptContext(root), command.parser.parse_args(argv))
            return code, stream.getvalue()

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").write_text("gitdir: elsewhere", encoding="utf-8")
            self.assertEqual(run(root, [])[0], 2)
            self.assertIn("워크트리", run(root, [])[1])
            (root / ".git").unlink()
            self.assertEqual(run(root, [], hold_verify_lock=lambda _: False), (2, "error: 다른 묶음 검증이 이 작업 폴더에서 돌고 있다(build/Verify/lock)\n  고치기: 그것이 끝난 뒤 돌린다\n"))
            held = hold_verify_lock(root / VERIFY_FOLDER / "lock")
            try:
                self.assertIs(hold_verify_lock(root / VERIFY_FOLDER / "lock"), False, "한 작업 폴더에 잠금은 하나")
            finally:
                held.close()
            code, output = run(root, [], list_tree_changes=lambda _: [" M a.cpp"])
            self.assertEqual(code, 2)
            self.assertIn(" M a.cpp", output)
            code, output = run(root, [], read_quarantine=lambda *_: ([], ["Net.x: 만료가 지났다"]))
            self.assertEqual(code, 1)
            self.assertIn(f"WINDOWS_FAILED (quarantine table) - Linux 를 돌리지 않는다 sha={SHA}", output)
            self.assertEqual([(failure.stage, failure.reason) for failure in read_failures(root)], [("quarantine", "Net.x: 만료가 지났다")], "격리 표 문제를 실패 요약에 적는다")

    def test_stop_interruptible_stages_waits_for_the_lock(self) -> None:
        """묶음 검증 · merge-branch 는 시작에서 표지를 만들고 주기 검증의 잠금이 풀릴 때까지 기다린다. 표지는 남긴다(다시 띄우는 실행이 지운다). 시한 안에 안 풀리면 그 단계 이름을 돌려준다."""
        from verify import preflight
        from verify.preflight import hold_verify_lock, stop_interruptible_stages
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            request, lock = root / PeriodicStage().stop_request, root / PeriodicStage().lock
            self.assertEqual(stop_interruptible_stages(root), [], "돌고 있지 않아도 표지는 만든다")
            self.assertTrue(request.exists())
            request.unlink()
            held = hold_verify_lock(lock)
            releaser = threading.Thread(target=lambda: wait_until(request.exists, 30) and held.close())
            releaser.start()
            self.assertEqual(stop_interruptible_stages(root), [])
            releaser.join()
            self.assertTrue(request.exists())
            held = hold_verify_lock(lock)
            try:
                with mock.patch.object(preflight, "read_script_time_limit", return_value=0.2):
                    self.assertEqual(stop_interruptible_stages(root), ["periodic"])
            finally:
                held.close()

    @unittest.skipUnless(is_windows_host(), "입구가 부르는 `py` 는 Windows 실행기다")
    def test_shell_entry_runs_from_another_folder(self) -> None:
        """입구를 다른 작업 폴더에서 실제로 띄운다 — 스크립트의 폴더 깊이가 바뀌면 저장소를 못 찾아 진다."""
        bash = Path(run_git_or_raise(["--exec-path"]).strip()).parents[2] / "bin" / "bash.exe"   # Git for Windows 의 것. PATH 의 bash 는 WSL 일 수 있다
        with tempfile.TemporaryDirectory() as folder:
            result = run_process([str(bash), (Path(__file__).resolve().parents[3] / "Scripts" / "verify" / "preflight.sh").as_posix(), "--help"], cwd=Path(folder))
        self.assertEqual(result.return_code, 0, result.stderr)
        self.assertIn("--no-linux", result.stdout, "인자를 그대로 넘긴다")


class PinnedTreeTest(unittest.TestCase):
    """떼어 띄운 단계의 입력을 검증한 커밋에 묶는 장치(`pinned_tree.py`) — 임시 git 저장소에서 실제로 돈다. 검증 중에 메인 작업 폴더의 HEAD 가 옮겨 가는 경우를 본다."""

    PRESET = "Ninja-Release"

    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.main = Path(temp.name).resolve() / "main"
        patcher = mock.patch.object(pinned_tree, "PINNED_TREE_FOLDER", Path(temp.name) / "pinned")   # 이 기계의 임시 폴더에 트리를 남기지 않는다
        patcher.start()
        self.addCleanup(patcher.stop)
        write_fixture_file(self.main / ".gitignore", "/build/\n")
        write_fixture_file(self.main / "Source/a.cpp", "old\n")
        write_fixture_file(self.main / "Source/gone.cpp", "gone\n")
        write_fixture_file(self.main / "Content/big/texture.bin", "에셋\n")
        write_fixture_file(self.main / "Content/engine/shaders/shared.hlsli", "// C++ 도 포함한다\n")
        write_fixture_file(self.main / "docs/note.md", "글\n")
        write_fixture_json(self.main / "Scripts/verify/Verify.json", {"_comment": "테스트 표", "_nonInputPaths": [], "_stageNonInputPaths": {}})
        run_fixture_git(self.main, "init", "-q", "-b", "main")
        self.sha = self.commit("one")
        main = self.main.as_posix()
        write_fixture_json(self.main / f"build/{self.PRESET}/compile_commands.json", [{
            "directory": f"{main}/build/{self.PRESET}", "file": f"{main}/Source/a.cpp",
            "command": (f'clang-cl -I{main}/Source -I"{main}/Content/engine/shaders" /I{main}/build/{self.PRESET}/Intermediate/Generated '
                        f"-external:I{main}/build/vcpkg_installed/include -IC:/elsewhere/include /c {main}/Source/a.cpp")}])
        self.shell = StageContext(self.main, self.sha, PreflightParams("build", 1), "")

    def commit(self, message: str) -> str:
        run_fixture_git(self.main, "add", "-A")
        run_fixture_git(self.main, "commit", "-q", "-m", message)
        return read_head_commit(self.main)

    def move_main_folder(self) -> str:
        """메인 작업 폴더가 다음 묶음으로 옮겨 간다: 소스 하나를 고치고 하나를 지운 커밋."""
        write_fixture_file(self.main / "Source/a.cpp", "new\n")
        (self.main / "Source/gone.cpp").unlink()
        return self.commit("two")

    def test_tree_stays_at_the_commit_while_the_main_folder_moves(self) -> None:
        self.assertEqual(list_compile_inputs(self.main, self.PRESET),
                         ["Content/engine/shaders", "Source", f"build/{self.PRESET}/Intermediate/Generated", "build/vcpkg_installed/include"], "저장소 · 빌드 폴더 아래 포함 폴더만")
        generated = write_fixture_file(self.main / f"build/{self.PRESET}/Intermediate/Generated/Reflection/A.gen.h", "one")
        tree = self.shell.prepare_pinned_tree(self.PRESET)
        self.assertNotEqual(self.move_main_folder(), self.sha)
        self.assertEqual((tree / "Source/a.cpp").read_text(encoding="utf-8"), "old\n", "고친 파일도 그 커밋의 글이다")
        self.assertTrue((tree / "Source/gone.cpp").is_file(), "지운 파일도 있다(메인 작업 폴더를 읽던 tidy 는 여기서 no such file 로 졌다)")
        self.assertEqual(read_head_commit(tree), self.sha)
        self.assertFalse((tree / "Content/big/texture.bin").exists(), "컴파일이 읽지 않는 에셋은 풀지 않는다")
        self.assertTrue((tree / "Content/engine/shaders/shared.hlsli").is_file(), "컴파일 DB 가 포함 폴더로 읽는 Content 폴더는 푼다")
        write_fixture_file(generated, "two, 다음 빌드")
        self.assertEqual((tree / generated.relative_to(self.main)).read_text(encoding="utf-8"), "one", "생성 헤더는 사본이라 다음 빌드가 고쳐도 그대로다")
        self.assertEqual(list_tree_changes(tree), [], "풀지 않은 파일을 지운 것으로 보지 않는다")
        self.assertEqual(list_changed_files(tree, self.sha), [], "tidy 가 범위를 고르는 git diff 도 그 커밋 그대로다")
        self.assertEqual(get_main_working_tree(tree), self.main, "컴파일 DB · 캐시 · 기록은 메인 작업 폴더의 것을 쓴다")

    def test_kept_tree_moves_to_the_next_commit_and_mirrors_the_copies(self) -> None:
        generated = self.main / f"build/{self.PRESET}/Intermediate/Generated"
        write_fixture_file(generated / "A.gen.h", "one")
        removed = write_fixture_file(generated / "Gone.gen.h", "gone")
        tree = self.shell.prepare_pinned_tree(self.PRESET)
        kept = write_fixture_file(tree / "Source/a.cpp", "앞 실행이 고친 글\n")
        head = self.move_main_folder()
        removed.unlink()
        write_fixture_file(generated / "A.gen.h", "one more")
        self.assertEqual(prepare_pinned_tree(self.main, head, ["/*"], [f"build/{self.PRESET}/Intermediate/Generated"]), tree, "트리를 남겨 다시 쓴다")
        self.assertEqual(read_head_commit(tree), head)
        self.assertEqual(kept.read_text(encoding="utf-8"), "new\n")
        self.assertFalse((tree / "Source/gone.cpp").exists())
        self.assertEqual(sorted(path.name for path in (tree / generated.relative_to(self.main)).iterdir()), ["A.gen.h"], "원본에서 없어진 사본은 지운다")
        self.assertEqual((tree / generated.relative_to(self.main) / "A.gen.h").read_text(encoding="utf-8"), "one more")

    def test_leftover_tree_of_a_dead_run_is_replaced(self) -> None:
        tree = find_pinned_tree(self.main)
        write_fixture_file(tree / "junk.txt", "죽은 실행이 남긴 폴더(등록 없음)")
        self.assertEqual(prepare_pinned_tree(self.main, self.sha, ["/*"], []), tree)
        self.assertFalse((tree / "junk.txt").exists())
        self.assertTrue((tree / "Content/big/texture.bin").is_file(), "고르는 줄이 전부면 전부 푼다")
        shutil.rmtree(tree)   # 폴더만 사라지고 등록이 남았다(임시 폴더 정리)
        prepare_pinned_tree(self.main, self.sha, ["/*"], [])
        self.assertTrue((tree / "Source/a.cpp").is_file())
        with self.assertRaises(RuntimeError, msg="없는 커밋으로는 만들지 못한다"):
            prepare_pinned_tree(self.main, "0" * 40, ["/*"], [])

    def test_head_drift_counts_only_stage_inputs(self) -> None:
        """메인 작업 폴더를 그대로 읽는 단계가 끝에서 묻는다. 문서만 바뀐 커밋은 입력이 그대로라 결과가 유효하다."""
        self.assertEqual(find_head_drift(self.main, "periodic", self.sha), "")
        write_fixture_file(self.main / "docs/note.md", "고친 글\n")
        self.commit("문서")
        self.assertEqual(find_head_drift(self.main, "periodic", self.sha), "", "입력이 아닌 경로만 바뀌었다")
        head = self.move_main_folder()
        self.assertEqual(self.shell.find_head_drift("periodic"), f"도는 중에 HEAD 가 {head[:10]} 로 옮겨 가 입력 2 개가 바뀌었다(예: Source/a.cpp)")

    def test_tidy_report_hides_diagnostics_of_files_changed_since(self) -> None:
        """다음 실행의 시작 줄은 지난 tidy 의 진단 가운데 그 커밋 뒤 바뀐 파일의 것을 가린다 — 이미 고친 진단을 다시 알리지 않는다."""
        stage, tree = TidyStage(), find_pinned_tree(self.main)
        diagnostics = self.main / stage.diagnostics
        self.assertEqual(stage.list_failed_lines(self.main), [], "진단 파일이 없다")
        write_fixture_json(diagnostics, [{"path": str(tree / "Source" / name), "line": line, "column": 1, "level": "warning", "check": check, "message": message}
                                         for name, line, check, message in (("a.cpp", 3, "x-check", "고칠 것"), ("gone.cpp", 5, "x-check", "지울 것"), ("kept.h", 7, "y-check", "남은 것"))])
        TidyStage._write_diagnostics(diagnostics, tree, self.sha)
        self.assertEqual(stage.list_failed_lines(self.main), [], "결과 줄이 없으면(끝 줄 없이 죽은 실행) 알리지 않는다")
        write_fixture_file(self.main / stage.log, f"TIDY_RESULT=FAILED sha={self.sha} 진단 3 exit=1\n")
        kept = "Source/kept.h:7 y-check - 남은 것"
        self.assertEqual(stage.list_failed_lines(self.main), [f"진단 3 건 가운데 0 건은 {self.sha[:10]} 뒤 바뀐 파일의 것이라 가린다 - 남은 3 건({stage.diagnostics})",
                                                              "Source/a.cpp:3 x-check - 고칠 것", "Source/gone.cpp:5 x-check - 지울 것", kept])
        self.move_main_folder()
        self.assertEqual(stage.list_failed_lines(self.main), [f"진단 3 건 가운데 2 건은 {self.sha[:10]} 뒤 바뀐 파일의 것이라 가린다 - 남은 1 건({stage.diagnostics})", kept])
        write_fixture_file(self.main / stage.log, f"TIDY_RESULT=FAILED sha={'b' * 40} 진단 9 exit=1\n")
        self.assertEqual(stage.list_failed_lines(self.main), [], "다른 커밋의 결과 줄")


if __name__ == "__main__":
    unittest.main()
