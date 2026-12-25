"""
App 명령줄 인자 만들기(`app_arguments.py`) 회귀 검사 — 인자 표에 없는 인자 · 값 없는 인자를 거절하고, 체인 명령에서 빼고 읽는다.

실행: python -X utf8 Scripts/common/tests/test_app_arguments.py (CTest `Scripts.AppArguments`). 저장소의 인자 표를 읽는다.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.app_arguments import (  # noqa: E402
    AppArgumentError, flag, make_stage_run_command, option, parse_argument_lines, read_argument_table, read_chain_stages, read_dash, read_global_variable_names,
    read_shipping_rejected_arguments, read_value, replace_value, variable, without,
)
from common.cook_contract_config import CookContractConfig  # noqa: E402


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
        """체인 명령을 단계 묶음으로 바꾸는 곳은 하나다. 나누기 · 나누기 위치 · 셰이더 요청 기록 · 보고 · 로그를 모두 빼고 새로 준다."""
        chain = ['App', '-EnableEditor', '-scenario=a,b,c', '-scenario-keep-going', '-scenario-backends=all', '-scenario-backend-split=all', '-scenario-backend-split-offset=1',
                 '-shader-request-log=S/c.shaderrequests', '-log-file=L/c.log', '-scenario-report=R/old.json', '-unattended']
        command = make_stage_run_command(chain, ['b'], 'vk', report='R/r.json', log_file='L/b.log')
        assert command == ['App', '-EnableEditor', '-unattended', '-scenario=b', '-scenario-keep-going', '-scenario-backends=vk', '-scenario-report=R/r.json', '-log-file=L/b.log'], command
        every_backend = make_stage_run_command(chain, ['a', 'c'], None)
        assert read_value(every_backend, 'scenario-backends') == 'all' and every_backend.count('-scenario-backends=all') == 1, '백엔드를 주지 않으면 체인의 백엔드 목록 그대로'
        assert read_value(every_backend, 'scenario-backend-split-offset') is None and read_value(every_backend, 'shader-request-log') is None, every_backend
        assert read_value(every_backend, 'log-file') is None and read_value(every_backend, 'scenario') == 'a,c', every_backend


if __name__ == "__main__":
    unittest.main()
