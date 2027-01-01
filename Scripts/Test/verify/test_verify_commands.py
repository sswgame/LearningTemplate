"""
Scripts/Test/verify/test_verify_commands.py

검증 명령 검사 — 배포 확인, 웹 오디오 링 버퍼, 핫 리로드 디버그 확인, 갈래 병합, NEXT 줄(더하기 · 끝난 줄 · 낡은 줄), 검증 기록.

실행: python -X utf8 Scripts/Test/verify/test_verify_commands.py (CTest `Scripts.VerifyCommands`).
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Callable
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import list_tracked_files, run_git_or_raise  # noqa: E402
from common.include_graph import make_include_index  # noqa: E402
from common.project_constants import DEV_FOLDERS_FILE  # noqa: E402
from common.command_output import format_duration, format_remaining  # noqa: E402
from common.project_paths import SCRIPT_TEST_ROOT, get_project_root  # noqa: E402
from common.run_process import ExitCode, ProcessResult, run_process  # noqa: E402
from common.script_command import COMMANDS, CommandError, ScriptContext  # noqa: E402
from common.verify_config import read_verify_list  # noqa: E402
from environment_setup.commit_message import find_problems  # noqa: E402
from environment_setup.setup import install_pre_commit_hook  # noqa: E402
from verify import shipping_check, verify_record  # noqa: E402
from verify.affected_tests import DependentSelection  # noqa: E402
from verify.hot_reload_debug_check import PATCHES, PROBE, make_patched_probe  # noqa: E402
from verify.merge_branch import evaluate_run, select_suite_list  # noqa: E402
from verify.next_doc import NextDocCommand, extend_line, find_remaining, insert_line, keep_written_lines, remove_lines  # noqa: E402
from verify.shipping_check import AbsentNames, collect_absent_names, find_names_left, find_root_paths, find_unlisted_libraries  # noqa: E402
from verify.shipping_check import SmokeResult, evaluate_result  # noqa: E402
from verify.verify_record import (FAILED_TESTS_FILE, FAILURES_HEAD, FAILURES_SEEN, FAILURES_TABLE, OK_FILE, STAGES_FILE, VerifyFailure, append_failures,
                                  clear_stage, decide_scope_base, decide_skip, find_resume_point, find_unverified_pushes, is_non_input,
                                  list_resume_records, read_failed_tests, read_passed_stages, read_stages, reset_failures, run_failures,
                                  write_failed_tests, write_ok, write_stage)  # noqa: E402


# ------------------------------------------------------------------------------
# 배포 확인의 이름 검사 회귀 검사. 없어야 할 이름을 소스에서 뽑는 함수(`collect_absent_names`)와 실행 파일에서 남은 이름을 찾는 함수(`find_names_left`)를 본다.
# ------------------------------------------------------------------------------
SOURCE = """
SW_DEV_COMMAND( spawnCrate, "dev.spawnCrate", "<count>", "Spawns crates", &spawn );
SW_DEV_COMMAND( clearScene, "dev.clearScene", "", "Clears", &clear, DevCommandTrait::renderStable() );
    SW_AUTOMATION_WATCH( rhiBackend, "RHI.Backend", "tooltip", &read, Render );
SW_AUTOMATION_PANEL_WATCH( hp, "Player.Health", "tip", HealthPanel, &HealthPanel::getHealth, Simulation );
SW_DEBUG_HUD_SECTION( net, "Net", "Network", 10, 0, &draw );
SW_AUTOMATION_WATCH( joined, "RHI." "Joined", "tip", &read, Render );
#define SW_DEV_COMMAND( varName, pName, pUsage, pHelp, pFunc ) static_assert( false, "" )
SW_DEV_COMMANDS_TABLE( x, "not.a.registration" );
"""


DEV_FOLDERS = {"_comment": "테스트 표", "_devFolderAllowed": {"Source/Game/Samples/": "x"}, "_devModuleRoots": {"Source/Dev/Tools/": "x"},
               "_editorFolderAllowed": {"Source/Game/Samples/": "x"}}


class CollectAbsentNamesTest(unittest.TestCase):
    def collect(self, files: dict[str, str]) -> AbsentNames:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / DEV_FOLDERS_FILE).parent.mkdir(parents=True)
            (root / DEV_FOLDERS_FILE).write_text(json.dumps(DEV_FOLDERS), encoding="utf-8")
            for relative, text in {"Source/Dev/Tools/Keep.cpp": "", "Source/Game/Samples/Hub/Editor/Keep.cpp": "", **files}.items():
                (root / relative).parent.mkdir(parents=True, exist_ok=True)
                (root / relative).write_text(text, encoding="utf-8")
            return collect_absent_names(root)

    def test_dev_names_come_from_registration_macros(self) -> None:
        names = self.collect({"Source/Dev/Tools/DevThings.cpp": SOURCE})
        # 이어 붙인 이름 · 정의 줄 · 다른 매크로는 빠진다.
        self.assertEqual(names.dev_registrations, ["Net", "Player.Health", "RHI.Backend", "dev.clearScene", "dev.spawnCrate"])

    def test_names_runtime_sources_also_use_are_dropped(self) -> None:
        names = self.collect({"Source/Game/Samples/Hub/Dev/DevThings.cpp": SOURCE,
                              "Source/Engine/Actions.cpp": 'SW_GAME_ACTION( Clear, "dev.clearScene", Params, &run );',
                              "Source/Engine/Screen.cpp": 'label = SW_LOCALIZED_MESSAGE( "Player", "Health" ).str();',
                              "Source/Core/Arguments.xxx": 'SW_REGISTER_ARGUMENT( NET, "", "Net" )',
                              "Source/Game/Samples/Hub/Editor/Panel.cpp": 'draw( "RHI.Backend" );'})
        # 번역 키(`Player` · `Health` → `Player.Health`)도 런타임 글이다. 에디터 소스의 같은 글은 런타임이 아니라 이름을 지우지 않는다.
        self.assertEqual(names.dev_registrations, ["RHI.Backend", "dev.spawnCrate"])

    def test_test_variables_come_from_cpp(self) -> None:
        names = self.collect({"Source/Engine/Thing.cpp": "SW_TEST_GLOBAL_VARIABLE( bool, gv_testThing, false, \"tip\" );\n"
                                                         "SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_testRanged, 1, \"tip\", 1, 4 );",
                              "Source/Engine/Thing.h": "SW_TEST_GLOBAL_VARIABLE( bool, gv_headerOnly, false, \"tip\" );"})
        self.assertEqual(names.test_variables, ["gv_testRanged", "gv_testThing"])


class FindNamesLeftTest(unittest.TestCase):
    DATA = b"\x00\x01dev.spawnCrate\x00xx\x00Use dev.clearScene here\x00\x10\x00Net\x00gv_testValue_long\x00"

    def test_whole_string_matches_only_a_c_string_of_its_own(self) -> None:
        self.assertEqual(find_names_left(self.DATA, ["dev.spawnCrate", "dev.clearScene", "Net", "Missing"], True), ["Net", "dev.spawnCrate"])

    def test_partial_match_finds_names_inside_other_text(self) -> None:
        self.assertEqual(find_names_left(self.DATA, ["gv_testValue", "gv_testValue_long", "dev.clearScene"], False), ["dev.clearScene", "gv_testValue_long"])

    def test_partial_match_ignores_a_longer_shipping_name(self) -> None:
        """결함: 배포에 남는 변수가 테스트 변수의 이름으로 시작하면 테스트 변수가 남은 것으로 졌다."""
        self.assertEqual(find_names_left(b"\x00gv_testValueLimit\x00", ["gv_testValue"], False), [])
        self.assertEqual(find_names_left(b"\x00xgv_testValue\x00_gv_testValue\x00", ["gv_testValue"], False), [])
        self.assertEqual(find_names_left(b"gv_testValue\x00", ["gv_testValue"], False), ["gv_testValue"])
        self.assertEqual(find_names_left(b"\x00compare with -gv_testValue=0\x00", ["gv_testValue"], False), ["gv_testValue"])

    def test_no_names_is_nothing_left(self) -> None:
        self.assertEqual(find_names_left(self.DATA, [], True), [])


class FindRootPathsTest(unittest.TestCase):
    ROOT = "D:\\Work\\Repo"

    def test_both_separators_any_case_and_wide_text_are_found(self) -> None:
        for data in (b"\x00D:/Work/Repo/Source/A.cpp\x00", b"d:\\work\\repo\\Source\\A.cpp\x00", b"D:\\\\Work\\\\Repo\\\\Tools\x00", b"D:/Work/Repo\x00",
                     "D:\\Work\\Repo\\Source\\A.cpp".encode("utf-16-le")):
            self.assertEqual(len(find_root_paths(data, self.ROOT)), 1, data)

    def test_relative_and_sibling_paths_pass(self) -> None:
        self.assertEqual(find_root_paths(b"Source\\A.cpp\x00D:/Work/Repo2/a\x00E:/Other/a\x00", self.ROOT), [])


class FindUnlistedLibrariesTest(unittest.TestCase):
    def test_dll_under_bin_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            bin_dir = Path(folder)
            for relative in ("App.exe", "ThirdParty/z.dll", "Modules/Engine/AppMain.DLL", "Packs/engine/engine.pack"):
                (bin_dir / relative).parent.mkdir(parents=True, exist_ok=True)
                (bin_dir / relative).write_bytes(b"")
            self.assertEqual(find_unlisted_libraries(bin_dir), ["Modules/Engine/AppMain.DLL", "ThirdParty/z.dll"])


class EvaluateResultTest(unittest.TestCase):
    LOG = ("[12:00:01] [Error] GameInstance: required data 'items' could not be read\n"
           "[12:00:01] [Error] GameInstance: required data 'items' could not be read\n"
           "[12:00:02] [Warning] slow frame\n"
           "[12:00:03] [Error] Replay: is not read: the end mark is cut\n")

    def evaluate_log(self, text: str, list_expected_error: list[str]) -> SmokeResult:
        with tempfile.TemporaryDirectory() as folder:
            log_path = Path(folder) / "App.log"
            log_path.write_text(text, encoding="utf-8")
            return evaluate_result(SmokeResult("App", log_path, True, "exit code 0", list_expected_error))

    def test_exit_zero_with_unexpected_error_lines_fails(self) -> None:
        result = self.evaluate_log(self.LOG, ["the end mark is cut"])
        self.assertFalse(result.passed)
        self.assertIn("2 unexpected [Error] lines", result.reason)

    def test_expected_errors_and_warnings_keep_the_pass(self) -> None:
        self.assertTrue(self.evaluate_log("[12:00:02] [Warning] slow frame\n[12:00:03] [Error] Replay: is not read: the end mark is cut\n", ["the end mark is cut"]).passed)

    def test_failed_run_stays_failed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            self.assertFalse(evaluate_result(SmokeResult("App", Path(folder) / "missing.log", False, "exit code 3")).passed)


class WindowsServiceTest(unittest.TestCase):
    def test_state_and_exit_code_come_from_the_query(self) -> None:
        running = "SERVICE_NAME: x\n        STATE              : 4  RUNNING \n        WIN32_EXIT_CODE    : 0  (0x0)\n        SERVICE_EXIT_CODE  : 0  (0x0)\n"
        failed = "        STATE              : 1  STOPPED \n        WIN32_EXIT_CODE    : 1066  (0x42a)\n        SERVICE_EXIT_CODE  : 11  (0xb)\n"
        self.assertEqual(shipping_check.parse_service_state(running), ("RUNNING", 0))
        self.assertEqual(shipping_check.parse_service_state(failed), ("STOPPED", 1066))
        translated = "        상태               : 2  START_PENDING \n        WIN32_EXIT_CODE    : 0  (0x0)\n"   # 한국어 Windows
        self.assertEqual(shipping_check.parse_service_state(translated), ("START_PENDING", 0))
        self.assertEqual(shipping_check.parse_service_state("[SC] EnumQueryServicesStatus:OpenService FAILED 1060:"), ("", 0))

    def test_nothing_is_registered_without_permission(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(shipping_check, "is_windows_host", return_value=True), \
                mock.patch.object(shipping_check, "is_elevated", return_value=False), mock.patch.object(shipping_check, "run_process") as run:
            result = shipping_check.run_windows_service(Path(folder))
        run.assert_not_called()
        self.assertEqual(result.label, "SKIP")

    def run_with_commands(self, answer: Callable[[list[str], list[list[str]]], mock.Mock]) -> tuple[SmokeResult, list[list[str]]]:
        """`sc.exe` 를 @p answer 로 대신해 등록 → 시작 → 정지 → 삭제의 차례를 본다(실제 서비스를 만들지 않는다)."""
        commands: list[list[str]] = []

        def run(command: list[object], **_: object) -> mock.Mock:
            commands.append([str(part) for part in command])
            return answer(commands[-1], commands)

        with tempfile.TemporaryDirectory() as folder, mock.patch.object(shipping_check, "is_windows_host", return_value=True), \
                mock.patch.object(shipping_check, "is_elevated", return_value=True), mock.patch.object(shipping_check, "run_process", side_effect=run), \
                mock.patch.object(shipping_check, "set_service_environment"), mock.patch.object(shipping_check, "executable_name", return_value="Server"), \
                mock.patch.object(shipping_check, "write_server_config_with_ops_port", return_value=(Path("server.json"), 1)):
            executable = shipping_check.get_bin_dir(shipping_check.WINDOWS_SHIPPING_SERVER_PRESET, Path(folder)) / "Server"
            executable.parent.mkdir(parents=True)
            executable.touch()
            return shipping_check.run_windows_service(Path(folder)), commands

    def test_the_registration_is_removed_even_when_the_start_fails(self) -> None:
        def answer(command: list[str], _: list[list[str]]) -> mock.Mock:
            state = "STATE : 1  STOPPED" if command[1] == "queryex" else ""
            return mock.Mock(return_code=5 if command[1] == "start" else 0, stdout=state)

        result, commands = self.run_with_commands(answer)
        self.assertFalse(result.passed)
        self.assertEqual(commands[-1][1:], ["delete", commands[0][2]])
        self.assertIn(shipping_check.SERVICE_ACCOUNT, commands[0])

    def test_a_clean_start_and_stop_passes(self) -> None:
        def answer(command: list[str], commands: list[list[str]]) -> mock.Mock:
            stopped = any(earlier[1] == "stop" for earlier in commands)
            return mock.Mock(return_code=0, stdout="STATE : 1  STOPPED\nWIN32_EXIT_CODE : 0" if stopped else "STATE : 4  RUNNING")

        result, commands = self.run_with_commands(answer)
        self.assertTrue(result.passed, result.reason)
        self.assertEqual([command[1] for command in commands if command[1] != "queryex"], ["create", "start", "stop", "delete"])


class BuildFolderCheckTest(unittest.TestCase):
    def test_skip_build_still_checks_every_shipping_build_folder(self) -> None:
        passed = SmokeResult("run", Path("log"), True, "ok")
        with mock.patch.object(shipping_check, "validate_build_folders", return_value=False) as validate, \
                mock.patch.object(shipping_check, "validate_shipping_images", return_value=[]), \
                mock.patch.object(shipping_check, "validate_redirect_tables", return_value=passed), \
                mock.patch.object(shipping_check, "evaluate_result", return_value=passed), \
                mock.patch.object(shipping_check, "report_log_lines"), \
                mock.patch.multiple(shipping_check, run_app=mock.DEFAULT, run_server=mock.DEFAULT, run_dev_arguments_rejected=mock.DEFAULT,
                                    run_replay_record=mock.DEFAULT, run_replay_play=mock.DEFAULT, run_replay_truncated=mock.DEFAULT,
                                    run_replay_newer_version=mock.DEFAULT):
            result = shipping_check.run_shipping_check(Path("."), skip_build=True)
        self.assertNotEqual(result, 0)
        self.assertEqual({call.args[1] for call in validate.call_args_list}, set(shipping_check.SHIPPING_PRESETS))

    def test_shipping_images_read_each_binary_once(self) -> None:
        """이미지 검사 셋(테스트용 변수 이름 · 개발 등록 이름 · 저장소 경로)은 이미지마다 한 번 읽은 바이트를 함께 본다. 이미지가 없으면 셋 다 진다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            list_binary = [root / "App.exe", root / "Server.exe"]
            list_binary[0].write_bytes(b"\x00gv_testOnly\x00plain\x00")
            list_binary[1].write_bytes(b"\x00dev.command\x00" + str(root).encode("utf-8") + b"\\Source\\a.cpp\x00")
            names = AbsentNames(["gv_testOnly"], ["dev.command"])
            original_read = Path.read_bytes
            with mock.patch.object(shipping_check, "collect_absent_names", return_value=names), \
                    mock.patch.object(shipping_check, "list_shipping_binaries", return_value=list_binary), \
                    mock.patch.object(Path, "read_bytes", autospec=True, side_effect=original_read) as read:
                list_result = shipping_check.validate_shipping_images(root)
                self.assertEqual(read.call_count, len(list_binary))
                list_binary[1].unlink()
                list_missing = shipping_check.validate_shipping_images(root)
        self.assertEqual([(result.name, result.passed) for result in list_result], [("NoTestVariables", False), ("NoDevRegistrations", False), ("NoBuildMachinePaths", False)])
        self.assertIn("App.exe:gv_testOnly", list_result[0].reason)
        self.assertIn("Server.exe:dev.command", list_result[1].reason)
        self.assertIn("Server.exe:", list_result[2].reason)
        self.assertEqual([(result.passed, result.reason.endswith("is missing")) for result in list_missing], [(False, True)] * 3)


# ------------------------------------------------------------------------------
# 웹 워클릿(Source/Engine/Audio/Web/WebAudioBackend.js)의 링 소비가 RingBuffer(SPSC) 위치 규칙과 같은지 node 로 돌려 본다.
#
# 규칙: 읽기 · 쓰기 위치는 늘기만 하는 uint32, 칸은 `위치 & (용량 - 1)`. C++ 생산자 쪽은 RingBufferTest.ExternalConsumerReadsByPositionMask 가 같은 규칙을 잰다.
# node 는 웹 빌드(emsdk)에만 필요해 없으면 건너뛴 것으로 보고한다.
# ------------------------------------------------------------------------------
WEB_AUDIO_BACKEND_PATH = Path(__file__).resolve().parents[3] / "Source" / "Engine" / "Audio" / "Web" / "WebAudioBackend.js"

HARNESS = r"""
const fs = require('fs');
let library = null;
new Function('addToLibrary', fs.readFileSync(process.argv[1], 'utf8'))((value) => { library = value; });
let Processor = null;
const messages = [];
new Function('AudioWorkletProcessor', 'registerProcessor', library.$swWebAudio.processorSource)(
    class { constructor() { this.port = { postMessage: (text) => messages.push(text) }; } },
    (name, type) => { Processor = type; });

const capacity = 8, channelCount = 2;
const memory = new SharedArrayBuffer(4096);
const words = new Int32Array(memory), samples = new Float32Array(memory);
const readAddress = 0, writeAddress = 4, underrunAddress = 8, sampleAddress = 64;
const processor = new Processor({ processorOptions: { memory, readIndexAddress: readAddress, writeIndexAddress: writeAddress,
    sampleAddress, underrunAddress, capacity, channelCount } });

// 위치가 uint32 끝을 넘어 감기는 구간에서 시작한다.
let write = 0xFFFFFFFC;
Atomics.store(words, readAddress >> 2, write | 0);
let next = 1;
function push(count) {
    for (let i = 0; i < count; ++i) {
        samples[(sampleAddress >> 2) + ((write >>> 0) & (capacity - 1))] = next++;
        write = (write + 1) >>> 0;
    }
    Atomics.store(words, writeAddress >> 2, write | 0);
}
function pull(frames) {
    const output = [new Float32Array(frames), new Float32Array(frames)];
    processor.process([], [output]);
    return output.map((channel) => Array.from(channel));
}
function expect(label, actual, wanted) {
    if (JSON.stringify(actual) !== JSON.stringify(wanted))
        throw new Error(label + ': ' + JSON.stringify(actual) + ' != ' + JSON.stringify(wanted));
}
push(6);
expect('첫 묶음', pull(3), [[1, 3, 5], [2, 4, 6]]);
expect('읽기 위치', Atomics.load(words, readAddress >> 2) >>> 0, write);
push(8);
expect('감긴 묶음', pull(4), [[7, 9, 11, 13], [8, 10, 12, 14]]);
expect('언더런 전', words[underrunAddress >> 2], 0);
push(2);
expect('모자란 묶음', pull(4), [[15, 0, 0, 0], [16, 0, 0, 0]]);
expect('언더런 수', words[underrunAddress >> 2], 1);
expect('시작 알림', messages, ['started']);
"""


class WebAudioRingTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("node"), "node 가 PATH 에 없다")
    def test_processor_reads_ring_by_position_rule(self) -> None:
        result = run_process([shutil.which("node"), "-e", HARNESS, str(WEB_AUDIO_BACKEND_PATH)])
        self.assertEqual(0, result.return_code, result.stderr)


# ------------------------------------------------------------------------------
# `hot-reload-debug-check` 의 소스 바꾸기 검사. 지금 확인 컴포넌트 소스에 변형마다 표지가 한 번씩 있고, 표지가 없으면 짓기 전에 멈추는지 본다(lldb · 빌드는 돌리지 않는다).
# ------------------------------------------------------------------------------
class PatchProbeTest(unittest.TestCase):
    def test_every_variant_patches_current_probe(self) -> None:
        text = PROBE.read_text(encoding="utf-8")
        for variant, list_patch in PATCHES.items():
            with self.subTest(variant=variant):
                patched = make_patched_probe(text, variant)
                for _, replacement in list_patch:
                    self.assertIn(replacement, patched)

    def test_layout_adds_field_and_constructor_value(self) -> None:
        patched = make_patched_probe(PROBE.read_text(encoding="utf-8"), "layout")
        self.assertIn("int32 _addedValue;", patched)
        self.assertIn(": _addedValue{ 7 }", patched)
        self.assertIn("return _addedValue;", patched)

    def test_missing_marker_stops(self) -> None:
        with self.assertRaises(CommandError):
            make_patched_probe("kTestVersion = 100;\n", "layout")

    def test_repeated_marker_stops(self) -> None:
        with self.assertRaises(CommandError):
            make_patched_probe("kTestVersion = 100;\nkTestVersion = 100;\n", "code")


# ------------------------------------------------------------------------------
# merge_branch · affected_tests 의 회귀 검사: 바뀐 소스에서 그것을 포함하는 테스트 묶음까지의 닿음, 두 단계 링크, 가까운 차례와 상한, 에디터 케이스.
# ------------------------------------------------------------------------------
class EvaluateRunTest(unittest.TestCase):
    def test_timed_out_run_fails_with_its_limit_even_without_a_result_line(self) -> None:
        problem = evaluate_run(ProcessResult(return_code=-1, timed_out=True), ("PASSED",), 900)
        self.assertIsNotNone(problem)
        self.assertIn("timed out after 900 s", problem)

    def test_result_line_decides_a_finished_run(self) -> None:
        self.assertIsNone(evaluate_run(ProcessResult(return_code=0, stdout="x\nTEST_RESULT=PASSED run=3\n"), ("PASSED", "NO_TESTS"), 900))
        self.assertEqual("TEST_RESULT=FAILED run=3", evaluate_run(ProcessResult(return_code=1, stdout="TEST_RESULT=FAILED run=3\n"), ("PASSED",), 900))
        self.assertEqual("TEST_RESULT=?", evaluate_run(ProcessResult(return_code=0, stdout=""), ("PASSED",), 900))


class ChangedPathsTest(unittest.TestCase):
    def test_paths_with_spaces_and_hangul_reach_the_selection(self) -> None:
        """병합이 바꾼 파일은 -z 로 읽는다 — 빈칸으로 가르면 `Source/<빈칸 든 이름>.h` 가 둘로, core.quotePath 는 한글 경로를 8진 인용으로 깼다."""
        from common.script_command import ScriptContext
        from verify import merge_branch
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            write_fixture_file(root / "a.txt", "a")
            for arguments in (["init", "-q"], ["add", "."], ["commit", "-q", "-m", "x"]):
                run_fixture_git(root, *arguments)
            first = run_fixture_git(root, "rev-parse", "HEAD").strip()
            for name in ("A B.h", "한글.h"):
                write_fixture_file(root / "Source" / name)
            for arguments in (["add", "."], ["commit", "-q", "-m", "x"]):
                run_fixture_git(root, *arguments)
            seen: list[list[str]] = []

            def stop(list_changed: list[str], *_: object) -> None:
                seen.append(list_changed)
                raise StopIteration
            with mock.patch.object(merge_branch, "select_suite_list", side_effect=stop), mock.patch.object(merge_branch, "make_include_index", return_value=None), \
                    self.assertRaises(StopIteration):
                command = merge_branch.MergeBranchCommand()
                command.run(ScriptContext(root), argparse.Namespace(refs=[f"@since:{first}"], jobs=1))
        self.assertEqual(sorted(seen[0]), ["Source/A B.h", "Source/한글.h"])


class MergeBranchLockTest(unittest.TestCase):
    def test_merge_waits_for_the_verify_lock(self) -> None:
        """묶음 검증이 도는 작업 폴더에서는 합치지 않는다 — 검증 중인 HEAD 와 빌드 폴더가 바뀐다."""
        from common.script_command import ScriptContext
        from verify import merge_branch
        from verify.preflight import hold_verify_lock
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            held = hold_verify_lock(root / "build/Verify/lock")
            try:
                with mock.patch.object(merge_branch, "run_git") as git, contextlib.redirect_stdout(io.StringIO()):
                    code = merge_branch.MergeBranchCommand().run(ScriptContext(root), argparse.Namespace(refs=["w-a"], jobs=1))
            finally:
                held.close()
        self.assertEqual(code, ExitCode.USAGE_ERROR)
        git.assert_not_called()


class SelectSuiteListTest(unittest.TestCase):
    def setUp(self) -> None:
        self._temp = tempfile.TemporaryDirectory()
        self.root = Path(self._temp.name)
        # Base.h ← Mid.h ← TestMid.cpp(MidSuite), Base.h ← Base.cpp, Other.h ← TestOther.cpp(OtherSuite), Mid.h ← 에디터 테스트
        self.write("Source/Core/Base.h")
        self.write("Source/Core/Base.cpp", '#include "Core/Base.h"\n')
        self.write("Source/Core/Mid.h", '#include "Core/Base.h"\n')
        self.write("Source/Core/Other.h")
        self.write("Test/Unit/Core/TestMid.cpp", '#include "Core/Mid.h"\nSW_TEST_CASE( MidSuite, Works )\n')
        self.write("Test/Unit/Core/TestOther.cpp", '#include "Core/Other.h"\nSW_TEST_CASE_F( OtherSuite, Fixture, Works )\n')
        self.write("Test/Unit/Editor/TestMidPanel.cpp", '#include "Core/Mid.h"\nSW_TEST_CASE( MidPanelSuite, Works )\n')

    def tearDown(self) -> None:
        self._temp.cleanup()

    def write(self, relative: str, text: str = "") -> None:
        write_fixture_file(self.root / relative, text)

    def select(self, list_changed: list[str], limit: int = 60) -> tuple[DependentSelection, bool]:
        return select_suite_list(list_changed, self.root, make_include_index(self.root), limit)

    def test_cpp_reaches_tests_through_its_pair_header_and_nested_include(self) -> None:
        selection, editor = self.select(["Source/Core/Base.cpp"])
        self.assertEqual(([], ["MidSuite"]), (selection.changed, selection.dependent))
        self.assertTrue(editor)   # 에디터 테스트도 Mid.h 를 포함한다 — 묶음이 아니라 에디터 실행으로 센다

    def test_changed_test_is_not_counted_again_and_unrelated_header_reaches_only_its_test(self) -> None:
        selection, editor = self.select(["Source/Core/Other.h", "Test/Unit/Core/TestOther.cpp"])
        self.assertEqual((["OtherSuite"], []), (selection.changed, selection.dependent))
        self.assertFalse(editor)

    def test_limit_keeps_the_nearest_and_orders_equal_distance_by_name(self) -> None:
        self.write("Test/Unit/Core/TestBase.cpp", '#include "Core/Base.h"\nSW_TEST_CASE( ZetaSuite, Works )\n')
        self.write("Test/Unit/Core/TestBase2.cpp", '#include "Core/Base.h"\nSW_TEST_CASE( AlphaSuite, Works )\n')
        selection, _ = self.select(["Source/Core/Base.h"], limit=2)
        self.assertEqual(["AlphaSuite", "ZetaSuite", "MidSuite"], selection.dependent)   # 거리 1 · 1 · 2
        self.assertEqual((1, ["AlphaSuite", "ZetaSuite"]), (selection.count_dropped(), selection.list_run()))

    def test_header_reaches_tests_of_the_cpp_including_it_through_the_pair_header(self) -> None:
        # 바뀐 헤더 → 구현 .cpp → 그 짝 헤더를 포함하는 테스트(두 단계 링크): Base.h ← Widget.cpp, 짝 Widget.h ← TestWidget.cpp
        self.write("Source/Core/Widget.h")
        self.write("Source/Core/Widget.cpp", '#include "Core/Widget.h"\n#include "Core/Base.h"\n')
        self.write("Test/Unit/Core/TestWidget.cpp", '#include "Core/Widget.h"\nSW_TEST_CASE( WidgetSuite, Works )\n')
        selection, _ = self.select(["Source/Core/Base.h"])
        self.assertEqual(["MidSuite", "WidgetSuite"], selection.dependent)   # 거리 2 · 3

    def test_cpp_without_pair_header_reaches_through_the_headers_it_includes(self) -> None:
        self.write("Source/Core/Lonely.cpp", '#include "pch.h"\n#include "Core/Base.h"\n')
        selection, editor = self.select(["Source/Core/Lonely.cpp"])
        self.assertEqual(([], ["MidSuite"]), (selection.changed, selection.dependent))
        self.assertTrue(editor)
        # 짝 헤더로 닿은 것(거리 3)이 근사로 닿은 것(거리 2)보다 앞선다
        self.write("Source/Core/Lonely.h")
        self.write("Source/Core/Far.h", '#include "Core/Lonely.h"\n')
        self.write("Source/Core/Farther.h", '#include "Core/Far.h"\n')
        self.write("Test/Unit/Core/TestLonely.cpp", '#include "Core/Farther.h"\nSW_TEST_CASE( LonelySuite, Works )\n')
        selection, _ = self.select(["Source/Core/Lonely.cpp"])
        self.assertEqual(["LonelySuite", "MidSuite"], selection.dependent)
        selection, editor = self.select(["docs/NEXT.md"])
        self.assertEqual(([], [], False), (selection.changed, selection.dependent, editor))


def _run_next_doc(root: Path, *list_argument: str) -> tuple[int, str]:
    """`next-doc` 을 명령줄 그대로 @p root 저장소에서 돈다 — (종료 코드, 찍은 글)."""
    command = NextDocCommand()
    parser = argparse.ArgumentParser()
    command.add_arguments(parser)
    output = io.StringIO()
    with contextlib.redirect_stdout(output):
        code = command.run(ScriptContext(root), parser.parse_args(list_argument))
    return code, output.getvalue()


# ------------------------------------------------------------------------------
# next-doc check-done 회귀 검사 — 꼬리말이 가리킨 줄이 그대로면 남은 것이고, 지웠거나 고쳐 쓴 줄은 지나간다. 맞는 줄이 하나가 아니면 알리기만 한다.
# ------------------------------------------------------------------------------
BASE = """# 할 일
렌더러 규격 설명 글은 목록이 아니다
- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리.
- `[코드]` 물리: 캐릭터 쌍 전부 훑기.
- `[코드]` 물리: 공간 색인.
"""
MESSAGE = "요약\n\n작업자: t\n\n원인:\n- a\n조치:\n- b\n결과:\n- c\n같은 결함:\n- 해당 없음\n\nNEXT: {} 끝\nCo-Authored-By: x <x@y>\n"


class NextDoneTest(unittest.TestCase):
    def test_unchanged_line_is_remaining(self) -> None:
        remaining, warning = find_remaining([MESSAGE.format("렌더러 규격")], BASE, BASE)
        self.assertEqual(remaining, ["- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리."])
        self.assertEqual(warning, [])

    def test_removed_or_rewritten_line_passes(self) -> None:
        removed = BASE.replace("- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리.\n", "")
        rewritten = BASE.replace("일시 버퍼, 뷰 히스토리", "뷰 히스토리")
        for head in (removed, rewritten):
            self.assertEqual(find_remaining([MESSAGE.format("렌더러 규격")], BASE, head), ([], []))

    def test_words_matching_no_line_or_many_are_only_reported(self) -> None:
        remaining, warning = find_remaining([MESSAGE.format("물리"), MESSAGE.format("없는 줄"), "NEXT 줄 이야기 — 꼬리말이 아니다 끝"], BASE, BASE)
        self.assertEqual(remaining, [])
        self.assertEqual(len(warning), 2)

    def test_line_added_after_the_base_is_also_found(self) -> None:
        head = BASE + "- **[코드] 보안:** 압축 풀기 검사.\n"
        remaining, warning = find_remaining([MESSAGE.format("보안")], BASE, head)
        self.assertEqual(remaining, ["- **[코드] 보안:** 압축 풀기 검사."])
        self.assertEqual(warning, [])

    def test_line_written_after_the_commit_passes(self) -> None:
        line = "- 서버 배포 쿠킹을 고친다."
        commits = [("old", MESSAGE.format("서버"))]
        self.assertEqual(keep_written_lines([line], commits, lambda sha: BASE), [])
        self.assertEqual(keep_written_lines([line], commits, lambda sha: BASE + line + "\n"), [line])

    def test_remove_lines_drops_only_the_remaining_line(self) -> None:
        remaining, _ = find_remaining([MESSAGE.format("렌더러 규격")], BASE, BASE)
        self.assertEqual(remove_lines(BASE, remaining), BASE.replace("- `[코드]` **렌더러 규격:** 일시 버퍼, 뷰 히스토리.\n", ""))

    def test_words_end_at_a_word_boundary(self) -> None:
        """앞말은 낱말 경계에서 끝나야 맞는다 — `물리` 꼬리말이 `물리학` 줄을 끝난 줄로 잡지 않는다."""
        base = "- `[코드]` 물리학 강의: 교재 고르기.\n"
        self.assertEqual(find_remaining([MESSAGE.format("물리")], base, base), ([], ["'NEXT: 물리 끝' 이 기준 문서의 줄 0 개에 맞는다 — 손으로 본다"]))
        self.assertEqual(find_remaining([MESSAGE.format("물리학 강의")], base, base)[0], ["- `[코드]` 물리학 강의: 교재 고르기."])

    def test_unreadable_next_stops(self) -> None:
        """기준 · HEAD 의 NEXT 를 읽지 못하면 멈춘다(빈 글로 보면 남은 줄 없이 통과했다). 이 테스트만 임시 저장소에 git 을 띄운다."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            write_fixture_file(root / "a.txt", "a")
            for arguments in (["init", "-q"], ["add", "."], ["commit", "-q", "-m", "a"]):
                run_fixture_git(root, *arguments)
            with self.assertRaises(CommandError):
                _run_next_doc(root, "check-done", "--base", "HEAD")

    def test_the_trailer_is_accepted_by_the_commit_message_hook(self) -> None:
        self.assertEqual(find_problems(MESSAGE.format("렌더러 규격")), [])


# ------------------------------------------------------------------------------
# next-doc find-stale — 꼬리말 · 병합된 대기 갈래 · 사라진 이름 · 커밋이 적은 이름을 줄 번호로 내고 늘 통과한다. 다른 줄을 끝낸 꼬리말과 줄이 인용한 커밋은 내지 않는다.
# ------------------------------------------------------------------------------
class StaleNextTest(unittest.TestCase):
    def test_lines_with_a_signal_are_listed_with_the_evidence_commit(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def commit(message: str, **files: str) -> str:
                for name, text in files.items():
                    write_fixture_file(root / name.replace("__", "/"), text)
                run_fixture_git(root, "add", "-A")
                run_fixture_git(root, "commit", "-q", "-m", message)
                return run_fixture_git(root, "rev-parse", "HEAD").strip()

            run_fixture_git(root, "init", "-q", "-b", "main")
            commit("첫 커밋", rows="parseRows packRows")
            run_fixture_git(root, "checkout", "-q", "-b", "w-fix")
            cited = commit("parseRows · packRows 를 고친다", rows="parseRows packRows fixed")   # NEXT 줄이 인용하고, 줄을 적은 뒤에 병합된다
            run_fixture_git(root, "checkout", "-q", "main")
            write_fixture_file(root / "docs/NEXT.md", "# 할 일\n"
                               "- 손잡이: 회전을 넣는다.\n"
                               "- `OldGizmo` 를 옮긴다.\n"
                               "- 갈래 `w-side` 는 병합 대기다.\n"
                               "- `loadTables` · `makeIndex` 를 줄인다.\n"
                               f"- `parseRows` · `packRows` 를 확인한다(`{cited[:11]}`).\n"
                               "- 게임: 첫 일.\n"
                               "- 게임: 둘째 일.\n")
            commit("base", gizmo="struct OldGizmo {}; loadTables makeIndex")
            run_fixture_git(root, "checkout", "-q", "-b", "w-side")
            commit("곁 작업", side="side")
            run_fixture_git(root, "checkout", "-q", "main")
            run_fixture_git(root, "merge", "-q", "--no-ff", "-m", "Merge branch 'w-side'", "w-side")
            run_fixture_git(root, "merge", "-q", "--no-ff", "-m", "Merge branch 'w-fix'", "w-fix")
            commit("정리\n\nNEXT: 손잡이 끝\nNEXT: 게임 끝", gizmo="loadTables makeIndex")
            commit("loadTables와 makeIndex 를 합친다", gizmo="loadTables makeIndex tables")

            code, output = _run_next_doc(root, "find-stale")
        self.assertEqual(ExitCode.PASSED, code)
        list_found = re.findall(r"^docs/NEXT\.md:(\d+)  (.+?)  <- [0-9a-f]{11} (.+)$", output, re.M)
        self.assertEqual([("2", "꼬리말 `NEXT: … 끝`", "정리"), ("3", "사라짐: OldGizmo", "정리"), ("4", "병합됨: w-side", "Merge branch 'w-side'"),
                          ("5", "커밋이 적음: loadTables · makeIndex", "loadTables와 makeIndex 를 합친다")], list_found)


# ------------------------------------------------------------------------------
# next-doc add — 절 끝에 넣거나 있는 줄에 덧붙여 NEXT 하나만 커밋하고 대기열에 한 줄을 더한다. 린트 · 커밋이 지면 파일이 그대로다.
# ------------------------------------------------------------------------------
NEXT_SECTIONS = "# 할 일\n\n## 000. 차례\n\n- 먼저.\n\n## 00. 진행 중인 물결\n\n- 성능: 줄인다.\n\n## 3. 게임\n\n## 7. Linux\n- 확인.\n"
DOCS_SHAPE = {"_comment": "테스트 표", "_shapes": {"docs/NEXT.md": {"금지꼴": "옮긴다"}},
              "_links": {"index": {"document": "AGENTS.md", "folder": "docs/agents/"}, "roots": ["Source/"], "skip": []}}
ADD = ("--worker", "메인 세션", "--summary", "줄을 더한다", "--reason", "할 일이 빠져 있었다.")


class NextAddTest(unittest.TestCase):
    def test_lines_go_to_the_named_place_with_the_same_newline(self) -> None:
        text = NEXT_SECTIONS.replace("\n", "\r\n")
        edited, heading = insert_line(text, "00", "새 일.")   # `000.` 이 아니라 `00.` 절
        self.assertEqual((heading, edited), ("00. 진행 중인 물결", text.replace("줄인다.\r\n", "줄인다.\r\n- 새 일.\r\n")))
        self.assertEqual(insert_line(NEXT_SECTIONS, "게임", "- 새 일.")[0], NEXT_SECTIONS.replace("## 3. 게임\n", "## 3. 게임\n\n- 새 일.\n"))
        self.assertEqual(insert_line("## 1. 끝\n- a", "1", "b")[0], "## 1. 끝\n- a\n- b\n")
        self.assertEqual(extend_line(text, "성능", "덧붙임."), text.replace("줄인다.\r\n", "줄인다. 덧붙임.\r\n"))
        for section in ("진행 중인 물결 밖", "."):   # 없는 절 · 여럿에 맞는 글
            with self.assertRaises(CommandError):
                insert_line(NEXT_SECTIONS, section, "x")
        with self.assertRaises(CommandError):
            extend_line(NEXT_SECTIONS, "없는 줄", "x")

    def make_repository(self, folder: str) -> tuple[Path, Path]:
        root = Path(folder) / "repository"
        (root / "docs").mkdir(parents=True)
        (root / "docs/NEXT.md").write_bytes(NEXT_SECTIONS.replace("\n", "\r\n").encode("utf-8"))
        write_fixture_file(root / "Scripts/lint/tables/DocsShape.json", json.dumps(DOCS_SHAPE))
        write_fixture_file(root / ".gitignore", "build/\n")   # 린트 색인 자리 — 이 저장소처럼 무시한다
        write_fixture_file(root / "staged.txt", "a")
        write_fixture_file(root / "dirty.txt", "a")
        run_fixture_git(root, "init", "-q", "-b", "w-docs")
        # 명령은 사람의 git 설정으로 커밋한다 — 임시 저장소의 신원 · 줄 끝 · 훅 자리 · 서명을 저장소 설정으로 고정한다.
        for key, value in (("user.name", "t"), ("user.email", "t@localhost"), ("core.autocrlf", "false"), ("core.hooksPath", ".git/hooks"), ("commit.gpgsign", "false")):
            run_fixture_git(root, "config", key, value)
        run_fixture_git(root, "add", "-A")
        run_fixture_git(root, "commit", "-q", "-m", "base")
        queue = write_fixture_file(Path(folder) / "merge-queue.md", "- w-old 1234567")
        return root, queue

    def test_add_is_refused_while_a_verification_holds_the_folder(self) -> None:
        from verify.preflight import hold_verify_lock

        with tempfile.TemporaryDirectory() as folder:
            root, _ = self.make_repository(folder)
            head = run_fixture_git(root, "rev-parse", "HEAD")
            with hold_verify_lock(root / "build/Verify/lock"), self.assertRaisesRegex(CommandError, "묶음 검증이 이 작업 폴더에서 돌고 있다"):
                _run_next_doc(root, "add", "--section", "00", "새 일.", *ADD)
            self.assertEqual((run_fixture_git(root, "rev-parse", "HEAD"), run_fixture_git(root, "status", "--porcelain")), (head, ""))

    def test_add_commits_only_the_next_document_and_queues_it(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root, queue = self.make_repository(folder)
            write_fixture_file(root / "staged.txt", "b")
            run_fixture_git(root, "add", "staged.txt")
            write_fixture_file(root / "dirty.txt", "b")
            code, _ = _run_next_doc(root, "add", "--section", "00", "새 일.", *ADD, "--trailer", "Co-Authored-By: x <x@y>", "--queue", str(queue))
            self.assertEqual(ExitCode.PASSED, code)
            self.assertEqual(run_fixture_git(root, "show", "--name-only", "--format=", "HEAD").split(), ["docs/NEXT.md"])
            self.assertEqual(run_fixture_git(root, "status", "--porcelain").splitlines(), [" M dirty.txt", "M  staged.txt"])
            message = run_fixture_git(root, "log", "-1", "--format=%B")
            self.assertEqual(find_problems(message), [])
            self.assertEqual(message.splitlines()[0], "docs(next): 줄을 더한다")
            self.assertIn("Co-Authored-By: x <x@y>", message)
            self.assertIn("- 성능: 줄인다.\r\n- 새 일.\r\n".encode("utf-8"), (root / "docs/NEXT.md").read_bytes())
            sha = run_fixture_git(root, "rev-parse", "--short=11", "HEAD").strip()
            self.assertEqual(queue.read_text(encoding="utf-8"), f"- w-old 1234567\n- w-docs {sha} (줄을 더한다)\n")
            code, _ = _run_next_doc(root, "add", "--to", "성능", "덧붙임.", *ADD)
            self.assertEqual(ExitCode.PASSED, code)
            self.assertIn("- 성능: 줄인다. 덧붙임.\r\n".encode("utf-8"), (root / "docs/NEXT.md").read_bytes())

    def test_add_refuses_a_paragraph_as_a_reason(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root, queue = self.make_repository(folder)
            with self.assertRaisesRegex(CommandError, "100 자"):
                _run_next_doc(root, "add", "--section", "00", "새 일.", *ADD, "--reason", "가" * 120, "--queue", str(queue))
            self.assertEqual(run_fixture_git(root, "status", "--porcelain"), "")

    def assert_refused(self, root: Path, queue: Path, text: str, reason: str) -> None:
        def read_state() -> tuple[bytes, str, bytes]:
            return (root / "docs/NEXT.md").read_bytes(), run_fixture_git(root, "rev-parse", "HEAD"), queue.read_bytes()

        before = read_state()
        with self.assertRaisesRegex(CommandError, reason):
            _run_next_doc(root, "add", "--section", "00", text, *ADD, "--queue", str(queue))
        self.assertEqual(read_state(), before)
        self.assertEqual(run_fixture_git(root, "status", "--porcelain"), "")

    def test_a_failed_lint_leaves_the_file_as_it_was(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root, queue = self.make_repository(folder)
            self.assert_refused(root, queue, "금지꼴 줄.", "docs-shape")

    def test_a_failed_commit_leaves_the_file_as_it_was(self) -> None:
        # 린트 사실은 프로세스 안에 남는다(명령은 프로세스 하나) — 린트 실패 테스트와 저장소를 나눈다.
        with tempfile.TemporaryDirectory() as folder:
            root, queue = self.make_repository(folder)
            hook = write_fixture_file(root / ".git/hooks/commit-msg", "#!/bin/sh\necho refused >&2\nexit 1\n")
            hook.chmod(0o755)
            self.assert_refused(root, queue, "새 일.", "refused")
            # 커밋하지 않은 NEXT 변경은 커밋에 섞이므로 손대지 않고 멈춘다
            write_fixture_file(root / "docs/NEXT.md", "# 할 일\n## 00. 물결\n- 손으로.\n")
            with self.assertRaisesRegex(CommandError, "커밋하지 않은"):
                _run_next_doc(root, "add", "--section", "00", "새 일.", *ADD)
            self.assertEqual((root / "docs/NEXT.md").read_bytes(), "# 할 일\n## 00. 물결\n- 손으로.\n".encode("utf-8"))


# ------------------------------------------------------------------------------
# 묶음 검증 기록(`verify_record.py`) — 단계 건너뛰기 판정 · 진 테스트 이어 돌기 판정 · pre-push 게이트 · 실패 요약 · 진행 줄, 그리고 설치하는 pre-push 훅이 검사 뒤 Git LFS 로 넘기는지.
# ------------------------------------------------------------------------------
class VerifyRecordTest(unittest.TestCase):
    def test_scope_base_is_newest_passed_commit_between_pushed_and_head(self) -> None:
        # 이력 old → o(origin/main) → a → b → h(HEAD). 갈래 x 는 o 에서 갈라져 h 의 조상이 아니다. 값은 그 커밋의 조상(자신 포함) 모음이다.
        map_ancestor = {"old": {"old"}, "o": {"old", "o"}, "a": {"old", "o", "a"}, "b": {"old", "o", "a", "b"}, "h": {"old", "o", "a", "b", "h"}, "x": {"old", "o", "x"}}

        def decide(map_stage: dict[str, str], *records: str) -> tuple[str, str]:
            return decide_scope_base(map_stage, records, "o", "h", lambda ancestor, descendant: ancestor in map_ancestor[descendant])

        self.assertEqual(decide({}, "tidy")[0], "o", "기록이 없으면 push 한 커밋")
        self.assertEqual(decide({"tidy": "a"}, "tidy")[0], "a")
        self.assertEqual(decide({"tidy": "old"}, "tidy")[0], "o", "push 한 커밋보다 앞선 기록은 범위를 넓힌다")
        self.assertEqual(decide({"tidy": "x"}, "tidy")[0], "o", "HEAD 의 조상이 아닌 기록(다른 갈래 · 되감은 커밋)은 쓰지 않는다")
        self.assertEqual(decide({"changed": "a", "gpu-release": "b"}, "changed", "gpu-release")[0], "b", "여러 기록 가운데 가장 새것")
        self.assertEqual(decide({"changed": "b", "gpu-release": "a"}, "changed", "gpu-release")[0], "b")
        self.assertEqual(decide({"tidy": "b", "build": "h"}, "tidy")[0], "b", "다른 단계의 기록은 보지 않는다")
        self.assertIn("tidy 가 b", decide({"tidy": "b"}, "tidy")[1])

        def decide_after_push(recorded: str) -> str:
            return decide_scope_base({"tidy": recorded}, ["tidy"], "h", "h", lambda ancestor, descendant: ancestor in map_ancestor[descendant], gates_push=False)[0]

        self.assertEqual(decide_after_push("a"), "a", "push 뒤에 도는 단계는 push 가 origin/main 을 HEAD 로 옮겨도 제 통과 기록 뒤를 본다(빈 범위로 통과하지 않는다)")
        self.assertEqual(decide_after_push("x"), "h", "HEAD 의 조상이 아닌 기록은 여기서도 쓰지 않는다")

    def test_skip_and_push_checks(self) -> None:
        prefixes = ["docs/", ".claude/skills/", ".gitignore"]
        assert is_non_input("docs/NEXT.md", prefixes) and is_non_input(".gitignore", prefixes)
        assert is_non_input("Content/common/resource/credits.md", prefixes), "문서는 목록 밖 폴더에서도 입력이 아니다"
        assert not is_non_input("docs.txt", prefixes) and not is_non_input("Source/.gitignore", prefixes), "파일 줄은 그 경로 하나만"
        assert decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, ["docs/x.md", ".claude/skills/p/SKILL.md"], prefixes)[0]
        assert not decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, ["docs/x.md", "Source/a.cpp"], prefixes)[0], "입력이 하나라도 바뀌면 돈다"
        assert not decide_skip("cpu", "b" * 40, {}, [], prefixes)[0], "기록이 없으면 돈다"
        assert not decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, None, prefixes)[0], "견주지 못하면 돈다"
        assert decide_skip("cpu", "a" * 40, {"cpu": "a" * 40}, None, prefixes)[0], "같은 커밋은 건너뛴다"
        glob = ["Scripts/lint/**/*.json"]
        assert is_non_input("Scripts/lint/tables/LayersBaseline.json", glob)
        assert not is_non_input("Scripts/lint/rules/layers.py", glob) and not is_non_input("Scripts/verify/Verify.json", glob), "글롭은 적은 모양만 덮는다"
        # build 의 하위 일(preflight_run `_is_step_covered`) — 저장소 목록으로. 린트 기준선만 바뀐 커밋은 통과한 빌드를 다시 돌지 않는다(2026-11-30 3f83874e94)
        list_real = read_verify_list("_nonInputPaths", get_project_root())
        record = {"build.Ninja-Release": "a" * 40}
        assert decide_skip("build.Ninja-Release", "b" * 40, record, ["Scripts/lint/tables/DevMacrosBaseline.json"], list_real)[0]
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Scripts/lint/tables/DevMacrosBaseline.json", "Source/a.cpp"], list_real)[0]
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Build/Layers/EngineLayers.toml"], list_real)[0], "구성이 읽는 표는 입력이다"
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Build/ContentFolders.json"], list_real)[0], "구성이 생성 헤더를 짓는 표다"
        assert decide_skip("build.Ninja-Release", "b" * 40, record, ["Content/common/resource/credits.md", "Test/Integration/README.md"], list_real)[0], "문서는 어느 폴더든 입력이 아니다"
        protected = ["refs/heads/main"]
        good, bad = "a" * 40, "b" * 40
        assert find_unverified_pushes([f"refs/heads/w {good} refs/heads/main {bad}"], good, protected) == []
        assert len(find_unverified_pushes([f"refs/heads/w {bad} refs/heads/main {good}"], good, protected)) == 1
        assert len(find_unverified_pushes([f"(delete) {'0' * 40} refs/heads/main {good}"], good, protected)) == 1, "보호 ref 지우기는 막는다"
        assert find_unverified_pushes([f"refs/heads/w {bad} refs/heads/w {good}"], good, protected) == [], "보호하지 않는 ref 는 보지 않는다"
        assert len(find_unverified_pushes([f"refs/heads/w {bad} refs/heads/main {good}"], "", protected)) == 1, "기록이 없으면 막는다"
        line = f"refs/heads/w {bad} refs/heads/main {good}"
        assert find_unverified_pushes([line], good, protected, lambda sha: sha == bad) == [], "검증한 커밋의 후손 중 입력이 아닌 파일만 바뀐 것은 덮는다"
        assert len(find_unverified_pushes([line], good, protected, lambda sha: False)) == 1, "덮지 못하면 막는다"

    def test_verify_script_change_runs_only_stages_using_it(self) -> None:
        """검증 스크립트만 바뀐 커밋은 그 스크립트를 실행하는 단계만 다시 돈다. 단계가 쓰는 최상위 정의가 그대로면 파일이 바뀌어도 그 단계의 입력이 아니다
        (`verify_record._read_stage_scripts`). 판정은 진짜 `read_skip_decision` 과 이 저장소의 단계 표 · 스크립트다(기록 파일 · git 만 가짜)."""
        root, old, sha = get_project_root(), "b" * 40, "a" * 40
        list_record = ["build", "build.shipping", "changed", "cpu", "cpu.server", "gpu-release", "load", "linux", "periodic"]
        stages, context, budget = (f"{verify_record.VERIFY_SCRIPT_FOLDER}{name}" for name in ("preflight_stages.py", "stage_context.py", "load_budget.py"))
        test = f"{verify_record.VERIFY_TEST_FOLDER}test_preflight.py"

        def list_rerun(path: str, mark: str | None) -> list[str]:
            """통과한 커밋 뒤 @p path 하나만 바뀌었을 때 다시 도는 기록. 옛 글은 지금 글의 @p mark 줄 아래에 줄 하나가 더 있던 것이다(None 이면 옛 판에 없던 파일)."""
            text = (root / path).read_text(encoding="utf-8")
            before = None if mark is None else text.replace(mark, f"{mark}    old_line = 1\n" if mark.endswith(":\n") else f"{mark}# 옛 주석\n")
            self.assertNotEqual(before, text, mark)
            map_blob = {f"{sha}:{path}": text.encode("utf-8"), f"{old}:{path}": None if before is None else before.encode("utf-8")}
            with mock.patch.object(verify_record, "get_main_working_tree", return_value=root), mock.patch.object(verify_record, "read_stages", return_value=dict.fromkeys(list_record, old)), \
                    mock.patch.object(verify_record, "list_changed_between", return_value=(path,)), \
                    mock.patch.object(verify_record, "read_blobs", side_effect=lambda cwd, list_spec: {spec: map_blob[spec] for spec in list_spec}):
                rerun = [record for record in list_record if not verify_record.read_skip_decision(root, record, sha)[0]]
                self.assertEqual([record for record in list_record if verify_record.list_stage_input_changes(root, record, old, sha)], rerun, "다시 도는 단계는 바뀐 입력이 있는 단계다")
                return rerun

        self.assertEqual(list_rerun(stages, "class LoadStage(Stage):\n"), ["load"], "load 단계만 고치면 build · cpu · gpu-release · 주기 검증은 건너뛴다(주기 검증은 부하를 재지 않는다)")
        rerun = list_rerun(stages, "class ShippingBuildJob(Job):\n")
        self.assertLessEqual({"build", "build.shipping"}, set(rerun), "build 의 갈래를 고치면 build 와 그 하위 일이 다시 돈다")
        self.assertFalse({"changed", "gpu-release", "load", "linux"} & set(rerun), rerun)
        self.assertEqual(list_rerun(stages, "from __future__ import annotations\n"), [], "주석만 바뀐 파일은 어느 단계의 입력도 아니다")
        self.assertEqual(list_rerun(context, "class StageContext:\n"), list_record, "모든 단계가 쓰는 정의를 고치면 다 돈다")
        self.assertEqual(list_rerun(budget, None), ["load"], "`load-budget` 은 load 만 띄운다")
        self.assertEqual(list_rerun(test, None), ["gpu-release"], "스크립트 자체 테스트는 Release ctest 만 돈다(`Stage.script_inputs`)")
        self.assertEqual(list_rerun("Scripts/Test/packaging/test_build_package.py", None), ["changed", "gpu-release", "linux"], "다른 폴더의 자체 테스트도 빌드를 다시 돌리지 않는다")
        self.assertIn("linux", list_rerun("Scripts/verify/linux_verify.py", None))
        self.assertIn("build", list_rerun("Scripts/verify/shipping_check.py", None), "`preflight shipping-check` 가 부른다")
        rerun = list_rerun("Scripts/verify/check_content.py", None)
        self.assertIn("build", rerun, "린트와 단계의 갈래가 부른다")
        self.assertFalse({"changed", "gpu-release", "load", "linux", "periodic"} & set(rerun), rerun)
        self.assertEqual(list_rerun("Scripts/verify/__init__.py", None), list_record, "패키지 표지는 가리지 않는다")

    def test_only_known_callers_run_verify_commands(self) -> None:
        """`_read_stage_scripts` 는 `COMMAND_CALLERS` 의 코드만 따라간다. Scripts/verify 의 명령을 다른 스크립트나 CMake(빌드 · ctest 항목)가 부르게 되면 그 단계의 입력을 놓치므로 여기서 진다
        (그때는 부르는 쪽을 뿌리에 더한다)."""
        root = get_project_root()
        names = "|".join(re.escape(name) for name, entry in COMMANDS.items() if entry.module.startswith("verify."))
        literal, cmake_call = re.compile(rf"""["'](?:{names})["']"""), re.compile(rf"""(?:Scripts"?[\s;]+|sw_run_scripts_command\(\s*)(?:{names})\b""")
        list_script = [path for path in list_tracked_files(root, "Scripts/*.py") if not path.startswith((*verify_record.COMMAND_CALLERS, SCRIPT_TEST_ROOT))]
        set_name_table = {"Scripts/common/script_command.py", "Scripts/lint/lint_rule.py"}   # 이름만 적고 띄우지 않는다(명령 표 · 제 명령으로 도는 규칙의 표)
        list_found = [path for path in list_script if path not in set_name_table and literal.search((root / path).read_text(encoding="utf-8"))]
        for path in list_tracked_files(root, "*.cmake", "*CMakeLists.txt"):
            list_code = [line.split("#")[0] for line in (root / path).read_bytes().decode("utf-8", "replace").splitlines()]
            list_found += [path] if any(cmake_call.search(line) for line in list_code) else []
        self.assertEqual(list_found, [])

    def test_failure_row_keeps_every_cell_on_one_line_and_broken_seen_count_stops(self) -> None:
        row = VerifyFailure("changed", "a\nb", "Crash", "r", "dx12", "x\n.log", "", "10:00:00", "App.exe\n-x").format_row()
        self.assertEqual(row, "| 10:00:00 | changed | a b | dx12 | Crash | r | x .log | - | App.exe -x |", "항목 · 로그 · 명령의 줄바꿈이 표 줄을 가르지 않는다(자르지는 않는다)")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            reset_failures(root)
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root):
                self.capture(run_failures, root, True)
                self.assertEqual((root / FAILURES_SEEN).read_text(encoding="utf-8"), "0", "본 줄 수는 원자 교체로 쓴다")
                (root / FAILURES_SEEN).write_text("", encoding="utf-8")
                with self.assertRaises(CommandError, msg="깨진 줄 수는 0 으로 읽지 않고 까닭과 함께 멈춘다"):
                    self.capture(run_failures, root, True)

    def test_failure_summary_shows_new_lines_only(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            reset_failures(root)
            append_failures(root, [VerifyFailure("changed", "a|b", "Crash", "보고 없이 끝났다\n둘째 줄", "dx12", "x.log", "c.dmp", "10:00:00", "App.exe -s=a | b")])
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root):
                self.assertEqual(self.capture(run_failures, root, True), ["| 시각 | 단계 | 항목 | 백엔드 | 종류 | 까닭 | 로그 | 덤프 | 다시 돌릴 명령 |", FAILURES_HEAD[1],
                                                                          "| 10:00:00 | changed | a\\|b | dx12 | Crash | 보고 없이 끝났다 | x.log | c.dmp | App.exe -s=a \\| b |",
                                                                          f"실패 1 건 (새것 1) — {root / FAILURES_TABLE}"])
                append_failures(root, [VerifyFailure("gpu-release", "Scenario.x", "Failed", "ctest Failed", time="10:01:00")])
                self.assertEqual(self.capture(run_failures, root, True)[2:], ["| 10:01:00 | gpu-release | Scenario.x | - | Failed | ctest Failed | - | - | - |",
                                                                              f"실패 2 건 (새것 1) — {root / FAILURES_TABLE}"], "본 줄은 다시 찍지 않는다")
                self.assertEqual(self.capture(run_failures, root, True), [f"실패 2 건 (새것 0) — {root / FAILURES_TABLE}"])
                self.assertEqual(len(self.capture(run_failures, root, False)), 5, "--new 없이는 모두")
                reset_failures(root)
                self.assertEqual(self.capture(run_failures, root, True), [f"실패 0 건 (새것 0) — {root / FAILURES_TABLE}"], "비우면 본 줄 수도 처음부터")
            self.assertEqual((root / FAILURES_TABLE).read_text(encoding="utf-8").splitlines(), list(FAILURES_HEAD))
        failure = VerifyFailure.from_report("gpu-release", {"name": "game.s", "result": "Failed", "backend": "Vulkan", "reason": "r",
                                                            "reproduce": "App.exe \"-log-file=D:/nowhere/s.log\" -vk"})
        self.assertEqual((failure.item, failure.category, failure.reason, failure.log, failure.dump), ("game.s", "Failed", "r", "D:/nowhere/s.log", ""))
        self.assertEqual(failure.rerun, "App.exe \"-log-file=D:/nowhere/s.log\" -vk", "다시 돌릴 명령은 보고의 재현 명령")
        self.assertEqual(VerifyFailure.from_report("linux", {"name": "s", "result": "Failed"}, "py -3 -m Scripts linux-verify rerun editor").rerun, "py -3 -m Scripts linux-verify rerun editor")
        [quarantine] = VerifyFailure.from_quarantine_problems("quarantine", ["Net.x: 만료 2026-11-01 이 지났다"])
        self.assertEqual((quarantine.item, quarantine.rerun), ("Scripts/verify/Quarantine.json", "bash Scripts/verify/preflight.sh --dry-run"))
        self.assertEqual([format_duration(seconds) for seconds in (5, 65, 3725)], ["5초", "1분 05초", "1시간 02분"])
        self.assertEqual((format_remaining(0, 4, 10), format_remaining(1, 4, 10), format_remaining(4, 4, 10)), ("", "30초", ""))

    @staticmethod
    def capture(function: Callable[..., object], *arguments: object) -> list[str]:
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            function(*arguments)
        return stream.getvalue().splitlines()

    def test_resume_needs_failed_commit_between_floor_and_head(self) -> None:
        """이어 돌 기록: 진 이름이 있고 진 커밋이 범위 기준의 자손이면서 HEAD 의 조상인 칸만이다. 소스가 바뀌었는지는 보지 않는다."""
        # 이력 old → o(범위 기준) → a(진 커밋) → h(HEAD). 갈래 x 는 o 에서 갈라져 h 의 조상이 아니다.
        map_ancestor = {"old": {"old"}, "o": {"old", "o"}, "a": {"old", "o", "a"}, "h": {"old", "o", "a", "h"}, "x": {"old", "o", "x"}}

        def fake_git(arguments: list[str], cwd: Path | None = None) -> mock.Mock:
            _, _, ancestor, descendant = arguments
            return mock.Mock(return_code=0 if ancestor in map_ancestor[descendant] else 1)

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root), mock.patch("verify.verify_record.run_git", side_effect=fake_git):
                write_failed_tests(root, "cpu.nogpu", "a", ["UnitTests.3", "UnitTests.3"])
                write_failed_tests(root, "cpu.server", "x", ["SessionTest.Login"])
                write_failed_tests(root, "gpu-release", "old", ["Scenario.login"])
                write_failed_tests(root, "linux", "a", ["unit"])
                self.assertEqual(list_resume_records(root, "h", "cpu", "o"), {"cpu.nogpu": ("a", ("UnitTests.3",))}, "다른 갈래(x)의 진 커밋 · 같은 단계가 아닌 칸은 잇지 않는다")
                self.assertEqual(list_resume_records(root, "h", "gpu-release", "o"), {}, "범위 기준보다 앞선 진 커밋은 옛 실행의 것이다")
                self.assertEqual(list_resume_records(root, "h", "gpu-release", "old"), {"gpu-release": ("old", ("Scenario.login",))})
                self.assertEqual(find_resume_point(root, "h", "linux", "o"), ("a", ("unit",)))
                self.assertIsNone(find_resume_point(root, "h", "cpu", "o"), "칸 이름이 정확히 같을 때만 한 칸을 돌려준다")
                write_failed_tests(root, "linux", "a", [])
                self.assertIsNone(find_resume_point(root, "h", "linux", "o"), "통과하면 칸을 지운다")

    def test_record_files_round_trip(self) -> None:
        """기록 파일 쓰기 · 읽기를 임시 폴더로. 깨진 기록은 빈 것으로 덮지 않는다."""
        base, head, old = "a" * 40, "c" * 40, "b" * 40
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root):
                for stage in ("build", "changed"):
                    write_stage(root, stage, old)
                write_stage(root, "cpu", base)
                self.assertEqual(read_stages(root), {"build": old, "changed": old, "cpu": base})
                write_stage(root, "build.Ninja-Release", base)
                clear_stage(root, "build.Ninja-Release")
                clear_stage(root, "build.Ninja-Release")   # 없는 기록을 지워도 된다
                self.assertEqual(read_stages(root), {"build": old, "changed": old, "cpu": base}, "다시 도는 하위 일은 옛 기록을 지운다")
                write_failed_tests(root, "gpu-release", base, ["UnitTests.3", "Scenario.login", "UnitTests.3"])
                self.assertEqual(read_failed_tests(root)["gpu-release"], {"sha": base, "tests": ["Scenario.login", "UnitTests.3"]})
                self.assertEqual(read_passed_stages(root, "gpu-release", base), (), "통과한 단계를 적지 않은 기록은 체인을 통째로 돌게 한다")
                write_failed_tests(root, "gpu-release", base, ["Scenario.hub"], ["game/b.scenario.xml", "game/a.scenario.xml", "game/b.scenario.xml"])
                self.assertEqual(read_failed_tests(root)["gpu-release"], {"sha": base, "tests": ["Scenario.hub"], "passed_stages": ["game/a.scenario.xml", "game/b.scenario.xml"]})
                self.assertEqual(read_passed_stages(root, "gpu-release", base), ("game/a.scenario.xml", "game/b.scenario.xml"))
                self.assertEqual(read_passed_stages(root, "gpu-release", head), (), "통과한 단계는 그 진 커밋에 묶인다 - 다른 커밋의 기록으로 단계를 빼지 않는다")
                self.assertEqual(read_passed_stages(root, "linux", base), (), "다른 칸의 기록을 읽지 않는다")
                write_failed_tests(root, "gpu-release", head, ["Scenario.hub"])
                self.assertEqual(read_passed_stages(root, "gpu-release", head), (), "다시 진 실행이 통과한 단계를 적지 않으면 앞 기록의 단계가 남지 않는다")
                write_failed_tests(root, "gpu-release", base, [], ["game/a.scenario.xml"])
                self.assertEqual(read_failed_tests(root), {}, "통과하면 칸을 지운다")
                write_ok(root, head)
                self.assertEqual((root / OK_FILE).read_text(encoding="utf-8"), head + "\n")
                self.assertEqual(sorted(path.name for path in (root / STAGES_FILE).parent.iterdir()), sorted([STAGES_FILE.name, FAILED_TESTS_FILE.name, OK_FILE.name]), "임시 파일이 남지 않는다")
                (root / STAGES_FILE).write_text('{"build": "', encoding="utf-8")   # 반쯤 쓴 기록
                with self.assertRaisesRegex(CommandError, "stages.json 가 깨졌다"):
                    read_stages(root)
                with self.assertRaises(CommandError):
                    write_stage(root, "cpu", head)
                self.assertEqual((root / STAGES_FILE).read_text(encoding="utf-8"), '{"build": "', "깨진 기록을 빈 것으로 덮지 않는다")

    def test_pre_push_hook_checks_then_hands_refs_to_lfs(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git_or_raise(["init", "--quiet"], cwd=root)   # 훅 폴더를 `git rev-parse` 로 묻는다 — 빈 `.git` 폴더로는 저장소가 아니다
            self.assertTrue(install_pre_commit_hook(root))
            script = (root / ".git" / "hooks" / "pre-push").read_text(encoding="utf-8")
        self.assertIn('/../Scripts"\n', script)   # 입구 하나(`<python> <저장소>/Scripts <명령>`)
        self.assertIn('"$scripts" verify-history pre-push || exit 1', script)
        self.assertLess(script.index("pre-push || exit 1"), script.index("git lfs pre-push"), "검사가 LFS 업로드보다 먼저")
        bash = shutil.which("bash")
        if bash is not None:
            self.assertEqual(run_process([bash, "-n"], input_text=script).return_code, 0, "sh 문법")


if __name__ == "__main__":
    unittest.main()
