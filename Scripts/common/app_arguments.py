"""App 명령줄 인자를 만들고 · 읽고 · 고치는 한 곳 — 스크립트는 인자 철자를 직접 적지 않고 여기를 거친다(`-name` · `--name` 모두).

정본은 C++ 이다: 인자는 층마다의 표(`ARGUMENT_TABLES` — 핵심 `Source/Core/CommandLine/ArgumentList.xxx`, 읽는 층의 `EngineDevArgumentList.xxx` · `DevToolsArgumentList.xxx` · `FileServeArgumentList.xxx` · `ServerArgumentList.xxx`)의
`SW_REGISTER_ARGUMENT` 줄과 RHI 백엔드 줄(`SW_RHI_BACKEND_TABLE`, 철자는 쿠킹 표), 전역 변수(`-gv_…`)는 `SW_*GLOBAL_VARIABLE( 형, 이름, …)`.
여기는 그 표를 읽어 이름이 있는지, 값을 받는 인자인지(기본값이 bool 이면 `-key` 만, 아니면 `-key=value`)를 확인하고 틀리면 멈춘다 —
인자 이름을 바꾸면 스크립트가 엉뚱한 명령을 조용히 만드는 대신(예: 걸러야 할 `-scenario-backends=` 를 못 걸러 백엔드 넷이 돈다) 시작에서 진다.
ctest 의 체인 명령(`Scenario.<체인>`)을 읽는 것도 여기 하나다.
"""
from __future__ import annotations

import functools
import re
import shlex
from pathlib import Path
from typing import Mapping, Sequence

from common.cook_contract_config import CookContractConfig
from common.git import search_tracked_files
from common.project_paths import get_project_root
from common.run_process import run_process

# 경로는 조각으로 잇지 않고 한 글로 적는다(move-source 가 이 글을 고친다).
ARGUMENT_TABLE = Path('Source/Core/CommandLine/ArgumentList.xxx')
#: 인자 표와 그 표의 인자를 받는 범위. `All` 은 모든 구성(배포 포함), `Server` 는 전용 서버 실행 파일, `Dev` 는 개발 구성(배포는 그 이미지를 링크하지 않아 철자를 모른다), `AndroidDev` 는 장치(Android) 개발 구성만(`-fileserve`, 데스크톱 · 배포는 등록하지 않는다).
ARGUMENT_TABLES = (
    (ARGUMENT_TABLE, 'All'),
    (Path('Source/Engine/System/Subsystem/EngineDevArgumentList.xxx'), 'Dev'),
    (Path('Source/Dev/Tools/DevToolsArgumentList.xxx'), 'Dev'),
    (Path('Source/Dev/Engine/Net/Network/FileServeArgumentList.xxx'), 'AndroidDev'),
    (Path('Source/Host/Server/ServerArgumentList.xxx'), 'Server'),
)
# 줄: `SW_REGISTER_ARGUMENT( 이름, 견본 값, "철자"[, 최솟값, 최댓값 | , CommandLineRunKind::… | , CommandLineTextRule::…] )`.
ARGUMENT_LINE = re.compile(r'^SW_REGISTER_ARGUMENT\(\s*\w+\s*,\s*([^,]+?)\s*,\s*(.+?)\s*\)\s*$', re.MULTILINE)
# RHI 백엔드 인자(`-dx12` · `-vk` …)는 줄로 적지 않고 쿠킹 표의 X 매크로 `SW_RHI_BACKEND_TABLE` 이 펼친다. 기본값은 그 줄을 바꾸는 #define 에서 읽고, 철자는 쿠킹 표에서 읽는다.
RHI_BACKEND_ARGUMENT_LINE = re.compile(r'^#define SW_REGISTER_RHI_BACKEND_ARGUMENT\([^)]*\)\s*SW_REGISTER_ARGUMENT\(\s*\w+\s*,\s*([^,]+?)\s*,\s*CommandLineName\s*\)\s*$', re.MULTILINE)
RHI_BACKEND_TABLE_LINE = re.compile(r'^SW_RHI_BACKEND_TABLE\(\s*SW_REGISTER_RHI_BACKEND_ARGUMENT\s*\)\s*$', re.MULTILINE)
#: 배포 구성이 철자를 등록하지 않는 범위 — 배포 App 에 주면 기동이 멈춘다.
SHIPPING_REJECTED_SCOPE_SET = frozenset({'Dev', 'AndroidDev'})
GLOBAL_VARIABLE = re.compile(r'SW_[A-Z_]*GLOBAL_VARIABLE[A-Z_]*\(\s*[\w:<> ]+?\s*,\s*(gv_\w+)\s*,')


class AppArgumentError(RuntimeError):
    """표에 없는 인자 · 값 모양이 틀린 인자."""


@functools.cache
def _read_argument_lines() -> tuple[tuple[str, bool, str], ...]:
    """표마다 철자마다 (철자, 값을 받는가, 받는 범위). 한 줄의 철자 여럿(백엔드 별칭)은 모두 같은 모양이다."""
    root = get_project_root()
    rhi_command_line_names = [backend.command_line_name for backend in CookContractConfig.load(root).list_backend]
    lines: list[tuple[str, bool, str]] = []
    for table, scope in ARGUMENT_TABLES:
        lines += parse_argument_lines((root / table).read_text(encoding='utf-8'), rhi_command_line_names, scope, table)
    return tuple(lines)


def parse_argument_lines(text: str, rhi_command_line_names: Sequence[str], scope: str = 'All', table: Path = ARGUMENT_TABLE) -> tuple[tuple[str, bool, str], ...]:
    """표 글 @p text 의 철자마다 (철자, 값을 받는가, @p scope). `SW_RHI_BACKEND_TABLE` 줄은 @p rhi_command_line_names(쿠킹 표 순서)로 펼친다."""
    def takes_value(default_value: str) -> bool:
        return default_value not in ('false', 'true')

    lines: list[tuple[str, bool, str]] = []
    for default_value, spellings in ARGUMENT_LINE.findall(text):
        lines += [(spelling, takes_value(default_value), scope) for spelling in re.findall(r'"([^"]+)"', spellings)]
    if not lines:
        raise AppArgumentError(f'{table}: SW_REGISTER_ARGUMENT 줄을 하나도 읽지 못했다 — 표 모양이 바뀌었으면 ARGUMENT_LINE 을 고친다')
    if RHI_BACKEND_TABLE_LINE.search(text) is not None:
        backend = RHI_BACKEND_ARGUMENT_LINE.search(text)
        if backend is None:
            raise AppArgumentError(f'{table}: SW_RHI_BACKEND_TABLE 줄은 있는데 SW_REGISTER_RHI_BACKEND_ARGUMENT #define 을 읽지 못했다 — 모양이 바뀌었으면 RHI_BACKEND_ARGUMENT_LINE 을 고친다')
        default_value = backend.group(1)
        lines += [(name, takes_value(default_value), scope) for name in rhi_command_line_names]
    return tuple(lines)


@functools.cache
def read_argument_table() -> dict[str, bool]:
    """명령줄 철자 → 값을 받는가."""
    return {spelling: takes_value for spelling, takes_value, _ in _read_argument_lines()}


def read_shipping_rejected_arguments() -> list[str]:
    """배포 구성이 받지 않는 인자(개발 구성의 표 — EngineDev · DevTools)를 그 모양대로 적은 글(`-name` · `-name=x`)."""
    return [f'-{spelling}=x' if takes_value else f'-{spelling}' for spelling, takes_value, scope in _read_argument_lines() if scope in SHIPPING_REJECTED_SCOPE_SET]


@functools.cache
def read_global_variable_names() -> frozenset[str]:
    """`Source/` 가 등록하는 전역 변수 이름(`gv_…`)."""
    # 파일 1 만 9 천 개를 하나씩 열면 실행기마다 1 분이었다 — git 색인으로 그 글이 든 줄만 읽는다(아직 추적하지 않은 새 파일도).
    grepped = search_tracked_files(get_project_root(), '--untracked', '-h', 'GLOBAL_VARIABLE', '--', 'Source')
    return frozenset(GLOBAL_VARIABLE.findall(grepped))


def _require_known_argument(name: str, takes_value: bool) -> None:
    table = read_argument_table()
    if name not in table:
        raise AppArgumentError(f'-{name}: 인자 표({", ".join(str(table) for table, _ in ARGUMENT_TABLES)})에 없는 인자다')
    if table[name] != takes_value:
        raise AppArgumentError(f'-{name}: ' + ('값을 받는 인자다(-key=value)' if table[name] else 'bool 인자라 값을 적지 않는다(-key)'))


def flag(name: str, dash: str = '-') -> str:
    """bool 인자 `-name`. @p dash 는 그 명령이 쓰는 앞머리다(`read_dash`)."""
    _require_known_argument(name, False)
    return f'{dash}{name}'


def option(name: str, value: object, dash: str = '-') -> str:
    """값을 받는 인자 `-name=value`. @p dash 는 그 명령이 쓰는 앞머리다(`read_dash`)."""
    _require_known_argument(name, True)
    return f'{dash}{name}={value}'


def variable(name: str, value: object) -> str:
    """전역 변수 `-gv_<이름>=<값>`."""
    if name not in read_global_variable_names():
        raise AppArgumentError(f'-{name}: Source/ 에 등록된 전역 변수가 아니다(SW_*GLOBAL_VARIABLE)')
    return f'-{name}={value}'


def variables(values: Mapping[str, object]) -> list[str]:
    return [variable(name, value) for name, value in values.items()]


def _read_name(token: str) -> str | None:
    """`-name` · `--name` · `-name=value` · `--name=value` 의 name. 인자가 아니면 None."""
    if not token.startswith('-'):
        return None
    return token.removeprefix('--' if token.startswith('--') else '-').split('=', 1)[0]


def _require_known_name(name: str) -> None:
    if name not in read_argument_table() and name not in read_global_variable_names():
        raise AppArgumentError(f'-{name}: 인자 표 · 전역 변수 어디에도 없다')


def without(command: Sequence[str], *names: str) -> list[str]:
    """@p command 에서 @p names 인자를 뺀다(값 있는 것 · 없는 것 모두)."""
    for name in names:
        _require_known_name(name)
    return [token for token in command if _read_name(token) not in names]


def read_value(command: Sequence[str], name: str) -> str | None:
    _require_known_name(name)
    for token in command:
        if _read_name(token) == name and '=' in token:
            return token.split('=', 1)[1]
    return None


def replace_value(command: Sequence[str], name: str, value: object, dash: str = '-') -> list[str]:
    """@p name 인자를 모두 빼고 `<dash>name=value` 를 끝에 둔다."""
    return [*without(command, name), option(name, value, dash)]


def read_dash(command: Sequence[str], name: str) -> str:
    """@p name 인자를 적은 앞머리. `App --test` 는 `--`, 봇의 엔진 인자(`-test`)는 `-` 다."""
    _require_known_name(name)
    return '--' if any(token.startswith(f'--{name}') and _read_name(token) == name for token in command) else '-'


def find_chain_command(build_dir: Path, chain: str, env: Mapping[str, str] | None = None) -> list[str]:
    """`Scenario.<chain>` 의 ctest 명령(인자 목록). 없으면 멈춘다."""
    listing = run_process(['ctest', '-V', '-N', '-R', f'^Scenario\\.{re.escape(chain)}$'], cwd=build_dir, environment=env).stdout
    for line in listing.splitlines():
        if 'Test command:' in line:
            command = shlex.split(re.sub(r'.*Test command: ', '', line).replace('\\', '/'))
            if read_value(command, 'scenario') is not None:
                return command
    raise AppArgumentError(f'Scenario.{chain} 이 {build_dir} 의 ctest 에 없다')


#: 단계 묶음을 다시 돌 때 체인 명령에서 빼는 인자 — 나누기 · 백엔드 · 보고 · 로그는 묶음마다 새로 주고, 셰이더 요청 기록은 체인 전체의 것이라 단계 몇 개로 덮지 않는다.
STAGE_RUN_DROPPED = ('scenario-backend-split', 'scenario-backend-split-offset', 'scenario-keep-going', 'scenario-backends',
                     'log-file', 'scenario', 'scenario-report', 'shader-request-log')


def make_stage_run_command(base_command: Sequence[str], stage_paths: Sequence[str], backend: str | None, *, report: object | None = None, log_file: object | None = None) -> list[str]:
    """체인 명령(또는 `App` 과 고정 인자)을 단계 묶음 하나로. 백엔드 나누기를 빼고 @p backend 하나에서 돈다(None 이면 체인 명령의 백엔드 목록 그대로).
    앞 단계가 져도 뒤 단계가 돈다(`-scenario-keep-going`). 빼면 앞 단계의 실패가 대상 단계의 보고 없음(크래시처럼)으로 보인다.
    체인 명령에서 뺄 인자 목록은 여기 한 곳이다. scenario_bisect · scenario_determinism · linux_verify · changed_tests · watch_scenarios 가 함께 쓴다."""
    dropped = STAGE_RUN_DROPPED if backend is not None else tuple(name for name in STAGE_RUN_DROPPED if name != 'scenario-backends')
    command = [*without(base_command, *dropped), option('scenario', ','.join(stage_paths)), flag('scenario-keep-going')]
    if backend is not None:
        command.append(option('scenario-backends', backend))
    if report is not None:
        command.append(option('scenario-report', report))
    if log_file is not None:
        command.append(option('log-file', log_file))
    return command


def read_chain_stages(command: Sequence[str]) -> list[str]:
    """체인 명령의 `-scenario=` 경로 목록(체인 순서)."""
    value = read_value(command, 'scenario')
    if value is None:
        raise AppArgumentError('명령에 -scenario= 가 없다')
    return value.split(',')
