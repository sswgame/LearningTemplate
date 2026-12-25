"""
배포 확인의 이름 검사 회귀 검사. 없어야 할 이름을 소스에서 뽑는 함수(`collect_absent_names`)와 실행 파일에서 남은 이름을 찾는 함수(`find_names_left`)를 본다.

실행: python -X utf8 Scripts/verify/platform/tests/test_shipping_check.py (CTest `Scripts.ShippingCheck`). 임시 폴더만 쓴다.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Callable
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))   # Scripts

from common.project_constants import DEV_FOLDERS_FILE  # noqa: E402
from verify.platform import shipping_check, shipping_image_scan  # noqa: E402
from verify.platform.shipping_image_scan import AbsentNames, collect_absent_names, find_names_left, find_root_paths, find_unlisted_libraries  # noqa: E402
from verify.platform.shipping_result import SmokeResult, evaluate_result  # noqa: E402

SOURCE = """
SW_DEV_COMMAND( spawnCrate, "dev.spawnCrate", "<count>", "Spawns crates", &spawn );
SW_DEV_SCENE_COMMAND( clearScene, "dev.clearScene", "", "Clears", &clear );
    SW_AUTOMATION_WATCH( rhiBackend, "RHI.Backend", "tooltip", &read, Render );
SW_AUTOMATION_COMPONENT_WATCH( hp, "Player.Health", "tip", HealthComponent, &read, Scene );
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
            with mock.patch.object(shipping_image_scan, "collect_absent_names", return_value=names), \
                    mock.patch.object(shipping_image_scan, "list_shipping_binaries", return_value=list_binary), \
                    mock.patch.object(Path, "read_bytes", autospec=True, side_effect=original_read) as read:
                list_result = shipping_image_scan.validate_shipping_images(root)
                self.assertEqual(read.call_count, len(list_binary))
                list_binary[1].unlink()
                list_missing = shipping_image_scan.validate_shipping_images(root)
        self.assertEqual([(result.name, result.passed) for result in list_result], [("NoTestVariables", False), ("NoDevRegistrations", False), ("NoBuildMachinePaths", False)])
        self.assertIn("App.exe:gv_testOnly", list_result[0].reason)
        self.assertIn("Server.exe:dev.command", list_result[1].reason)
        self.assertIn("Server.exe:", list_result[2].reason)
        self.assertEqual([(result.passed, result.reason.endswith("is missing")) for result in list_missing], [(False, True)] * 3)


if __name__ == "__main__":
    unittest.main()
