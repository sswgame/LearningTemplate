"""
App 을 띄우고 결과를 읽는 자리(`common/app_run.py`)의 회귀 검사.

실행: python -X utf8 Test/Scripts/common/test_app_run.py (CTest `Scripts.AppRun`). 저장소의 인자 표를 읽고 App · 소켓은 띄우지 않는다.
"""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from email.message import Message
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.app_run import (MAX_REQUEST_BODY_BYTES, AppArgumentError, expand_response_files, flag, make_stage_run_command, option, parse_argument_lines,  # noqa: E402
                            read_argument_table, read_chain_stages, read_dash, read_global_variable_names, read_json_object, read_request_body,
                            read_shipping_rejected_arguments, read_stage_report, read_value, replace_value, variable, without)
from common.key_tables import CookContractConfig  # noqa: E402


# App 명령줄 인자 만들기(`app_run.py`) 회귀 검사 — 인자 표에 없는 인자 · 값 없는 인자를 거절하고, 체인 명령에서 빼고 읽는다.
class AppArgumentsTest(unittest.TestCase):
    def test_arguments(self) -> None:
        assert read_argument_table()['scenario'] is True and read_argument_table()['unattended'] is False
        rejected = read_shipping_rejected_arguments()
        assert '-test' in rejected and '-EnableEditor' in rejected and '-unattended' not in rejected and '-log-file=x' not in rejected
        assert flag('scenario-keep-going') == '-scenario-keep-going'
        assert option('scenario', 'a,b') == '-scenario=a,b'
        assert 'gv_scenarioWallScale' in read_global_variable_names()
        for bad in (lambda: flag('scenario'), lambda: option('unattended', 1), lambda: flag('no-such-argument'), lambda: variable('gv_noSuchVariable', 1)):
            try:
                bad()
            except AppArgumentError:
                continue
            raise AssertionError('잘못된 인자가 통과했다')
        command = ['App', '-scenario=a,b', '-unattended', '-scenario-backends=all', '-log-file=x']
        assert without(command, 'unattended', 'scenario-backends') == ['App', '-scenario=a,b', '-log-file=x']
        assert read_chain_stages(command) == ['a', 'b']
        unit = ['App', '--test', '--test-source=A/', '-log-file=x']
        assert read_dash(unit, 'test') == '--' and read_dash(['Bot', '-test'], 'test') == '-' and read_dash(['App', '--test-source=A/'], 'test') == '-'
        assert read_value(unit, 'test-source') == 'A/' and read_value(unit, 'test-report') is None
        assert replace_value(unit, 'test-source', 'B/', '--') == ['App', '--test', '-log-file=x', '--test-source=B/'], '두 대시 인자도 빼고 끝에 둔다'

    def test_response_file_has_one_argument_per_line(self) -> None:
        """ctest 의 체인 항목은 시나리오 목록을 `@파일` 로 준다. 펼치지 않으면 체인의 시나리오가 하나도 없는 것으로 읽힌다."""
        with tempfile.TemporaryDirectory() as folder:
            args = Path(folder) / 'Scenario.hub.args'
            args.write_text('-scenario=a,b\r\n\n', encoding='utf-8')
            command = expand_response_files(['App', '-EnableEditor', f'@{args}', '-unattended'])
        assert command == ['App', '-EnableEditor', '-scenario=a,b', '-unattended'], command
        assert read_chain_stages(command) == ['a', 'b']

    def test_rhi_backend_arguments_are_read(self) -> None:
        """RHI 백엔드 인자는 `SW_RHI_BACKEND_TABLE` 이 펼친다. 쓰는 구성 · 기본값은 그 #define 에서, 철자는 쿠킹 표에서 온다."""
        text = ('SW_REGISTER_ARGUMENT( Unattended, false, "unattended" )\n'
                '#define SW_REGISTER_RHI_BACKEND_ARGUMENT( Backend, ShaderFolder, Argument, CommandLineName, ... ) SW_REGISTER_ARGUMENT( Argument, false, CommandLineName )\n'
                'SW_RHI_BACKEND_TABLE( SW_REGISTER_RHI_BACKEND_ARGUMENT )\n')
        assert parse_argument_lines(text, ['dx12', 'vk']) == (('unattended', False, 'All'), ('dx12', False, 'All'), ('vk', False, 'All'))
        with self.assertRaises(AppArgumentError):
            parse_argument_lines(text.replace('#define SW_REGISTER_RHI_BACKEND_ARGUMENT', '#define SW_OTHER'), ['dx12'])
        for backend in CookContractConfig.load().list_backend:
            assert read_argument_table()[backend.command_line_name] is False, backend.command_line_name
        assert flag(CookContractConfig.load().default_backend.command_line_name).startswith('-')

    def test_layer_tables_are_read_with_their_scope(self) -> None:
        """층 표의 줄은 견본 값 · 범위 · 암시 칸이 뒤에 붙어도 철자와 값 모양을 읽고, 받는 범위는 표가 정한다(개발 표만 배포가 거절한다)."""
        text = ('SW_REGISTER_ARGUMENT( PortraitSize, 256, "portrait-size", 16, 4096 )\n'
                'SW_REGISTER_ARGUMENT( Scenario, "", "scenario", CommandLineRunKind::Unattended )\n'
                'SW_REGISTER_ARGUMENT( CookDLC, "", "cook-dlc", CommandLineTextRule::NonEmpty )\n'
                'SW_REGISTER_ARGUMENT( CookedDir, CommandLineDiskPath{}, "cooked-dir" )\n'
                'SW_REGISTER_ARGUMENT( TestRepeat, 1, "test-repeat", 1, std::numeric_limits<int32>::max() )\n'
                'SW_REGISTER_ARGUMENT( CookAll, false, "cook-all" )\n')
        assert parse_argument_lines(text, [], 'Dev') == (('portrait-size', True, 'Dev'), ('scenario', True, 'Dev'), ('cook-dlc', True, 'Dev'), ('cooked-dir', True, 'Dev'), ('test-repeat', True, 'Dev'), ('cook-all', False, 'Dev'))
        rejected = read_shipping_rejected_arguments()
        assert '-scenario=x' in rejected and '-rhi-validation' in rejected and '-cook-all' in rejected
        assert '-fileserve=x' in rejected, '장치 개발 표(AndroidDev)의 인자도 배포 App 이 거절해야 한다'
        assert '-server-config=x' not in rejected and '-check-config' not in rejected, '서버 표는 서버 실행 파일이 받는다'
        assert read_argument_table()['server-config'] is True and read_argument_table()['check-config'] is False

    def test_stage_run_command_is_the_one_drop_list(self) -> None:
        """체인 명령을 단계 묶음으로 바꾸는 곳은 하나다. 나누기 · 나누기 위치 · 보고 · 로그를 모두 빼고 새로 준다."""
        chain = ['App', '-EnableEditor', '-scenario=a,b,c', '-scenario-keep-going', '-scenario-backends=all', '-scenario-backend-split=all', '-scenario-backend-split-offset=1',
                 '-log-file=L/c.log', '-scenario-report=R/old.json', '-unattended']
        command = make_stage_run_command(chain, ['b'], 'vk', report='R/r.json', log_file='L/b.log')
        assert command == ['App', '-EnableEditor', '-unattended', '-scenario=b', '-scenario-keep-going', '-scenario-backends=vk', '-scenario-report=R/r.json', '-log-file=L/b.log'], command
        split = make_stage_run_command(chain, ['a'], None, keep_split=True)
        assert read_value(split, 'scenario-backend-split') == 'all' and read_value(split, 'scenario-backend-split-offset') == '1' and read_value(split, 'scenario-backends') == 'all', split
        with self.assertRaises(AppArgumentError):
            make_stage_run_command(chain, ['a'], 'vk', keep_split=True)
        every_backend = make_stage_run_command(chain, ['a', 'c'], None)
        assert read_value(every_backend, 'scenario-backends') == 'all' and every_backend.count('-scenario-backends=all') == 1, '백엔드를 주지 않으면 체인의 백엔드 목록 그대로'
        assert read_value(every_backend, 'scenario-backend-split-offset') is None, every_backend
        assert read_value(every_backend, 'log-file') is None and read_value(every_backend, 'scenario') == 'a,c', every_backend


# stage_report 의 회귀 검사: 단계 보고 자리의 파일이 UTF-8 이 아니거나(크래시한 자식이 남긴 조각) 깨진 JSON 이면 보고 없음(None)으로 읽고 트레이스백으로 죽지 않는다.
class StageReportTest(unittest.TestCase):
    def test_unreadable_report_reads_as_missing(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "report.json"
            for data in (b"\xff\xfe{\x00", b'{"name": ', b"[1, 2]"):
                with self.subTest(data=data):
                    path.write_bytes(data)
                    self.assertIsNone(read_json_object(path))
                    self.assertIsNone(read_stage_report(path))
            self.assertIsNone(read_json_object(Path(folder) / "none.json"))
            path.write_text('{"kind": "Other"}', encoding="utf-8")
            self.assertEqual(read_json_object(path), {"kind": "Other"})


# http_server 의 회귀 검사: 본문 읽기가 `Content-Length` 를 10 진 숫자 · 상한 안으로만 받는다. 음수(`-1` 은 연결이 닫힐 때까지 읽기) · 숫자 아닌 값 · 상한 넘는 값은
# 읽지 않고 400 · 413 을 보낸다.
class FakeHandler:
    """`read_request_body` 가 쓰는 칸만 가진 처리기."""

    def __init__(self, length: str | None, body: bytes = b"") -> None:
        self.headers = Message()
        if length is not None:
            self.headers["Content-Length"] = length
        self.rfile = io.BytesIO(body)
        self.close_connection = False
        self.list_error: list[int] = []

    def send_error(self, code: int) -> None:
        self.list_error.append(code)


class HttpServerTest(unittest.TestCase):
    def test_body_length_is_checked_before_reading(self) -> None:
        self.assertEqual(read_request_body(FakeHandler("3", b"abcdef")), b"abc")
        self.assertEqual(read_request_body(FakeHandler(None, b"abc")), b"")
        for length, code in (("-1", 400), ("1_0", 400), ("x", 400), ("", 400), (str(MAX_REQUEST_BODY_BYTES + 1), 413)):
            with self.subTest(length=length):
                handler = FakeHandler(length, b"abc")
                self.assertIsNone(read_request_body(handler))
                self.assertEqual(handler.list_error, [code])
                self.assertTrue(handler.close_connection)
                self.assertEqual(handler.rfile.tell(), 0)

    def test_caller_sets_the_body_limit(self) -> None:
        self.assertEqual(read_request_body(FakeHandler("3", b"abc"), max_bytes=3), b"abc")
        handler = FakeHandler("4", b"abcd")
        self.assertIsNone(read_request_body(handler, max_bytes=3))
        self.assertEqual(handler.list_error, [413])


if __name__ == "__main__":
    unittest.main()
