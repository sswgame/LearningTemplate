"""
Scripts/common/app_run.py

App 을 띄우고 그 결과를 읽는 자리 — 명령줄 인자, 로그 줄, 검증 명령의 끝 줄, 시나리오 단계 보고, 로컬 서버.
"""

from __future__ import annotations

import functools
import http.server
import json
import random
import re
import shlex
import socket
import threading
from dataclasses import dataclass, replace
from pathlib import Path
from typing import Callable, Iterator, Mapping, Sequence

from common.command_output import output
from common.key_tables import AppExitLabel, CookContractConfig, ReportKey, ReportType, StaleReportError, flatten_scenario_report, require_test_report
from common.config_file import read_json
from common.git import search_tracked_files
from common.host_platform import is_windows_host
from common.project_paths import SOURCE_FOLDER, get_project_root
from common.run_process import run_process


# ------------------------------------------------------------------------------
# App 명령줄 인자를 만들고 · 읽고 · 고치는 한 곳 — 스크립트는 인자 철자를 직접 적지 않고 여기를 거친다(`-name` · `--name` 모두).
#
# 정본은 C++ 이다: 인자는 층마다의 표(`ARGUMENT_TABLES` — 핵심 `Source/Core/CommandLine/ArgumentList.xxx`, 읽는 층의 `DevOnlyArgumentList.xxx` · `DevToolsArgumentList.xxx` · `FileServeArgumentList.xxx` · `ServerArgumentList.xxx`)의
# `SW_REGISTER_ARGUMENT` 줄과 RHI 백엔드 줄(`SW_RHI_BACKEND_TABLE`, 철자는 쿠킹 표), 전역 변수(`-gv_…`)는 `SW_*GLOBAL_VARIABLE( 형, 이름, …)`.
# 여기는 그 표를 읽어 이름이 있는지, 값을 받는 인자인지(기본값이 bool 이면 `-key` 만, 아니면 `-key=value`)를 확인하고 틀리면 멈춘다 —
# 인자 이름을 바꾸면 스크립트가 엉뚱한 명령을 조용히 만드는 대신(예: 걸러야 할 `-scenario-backends=` 를 못 걸러 백엔드 넷이 돈다) 시작에서 진다.
# ctest 의 체인 명령(`Scenario.<체인>`)을 읽는 것도 여기 하나다.
# ------------------------------------------------------------------------------
# 경로는 조각으로 잇지 않고 한 글로 적는다(move-source 가 이 글을 고친다).
ARGUMENT_TABLE = Path('Source/Core/CommandLine/ArgumentList.xxx')
#: 인자 표와 그 표의 인자를 받는 범위. `All` 은 모든 구성(배포 포함), `Server` 는 전용 서버 실행 파일, `Dev` 는 개발 구성(배포는 그 이미지를 링크하지 않아 철자를 모른다), `AndroidDev` 는 장치(Android) 개발 구성만(`-fileserve`, 데스크톱 · 배포는 등록하지 않는다).
ARGUMENT_TABLES = (
    (ARGUMENT_TABLE, 'All'),
    (Path('Source/Engine/System/Config/DevOnlyArgumentList.xxx'), 'Dev'),
    (Path('Source/Dev/Tools/DevToolsArgumentList.xxx'), 'Dev'),
    (Path('Source/Dev/Tools/Network/HTTP/FileServeArgumentList.xxx'), 'AndroidDev'),
    (Path('Source/Host/Server/ServerArgumentList.xxx'), 'Server'),
)
# 줄: `SW_REGISTER_ARGUMENT( 이름, 견본 값, "철자"[, 최솟값, 최댓값 | , CommandLineOption::RunMode::… | , CommandLineOption::TextRule::…] )`.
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
    """배포 구성이 받지 않는 인자(개발 구성의 표 — DevTools)를 그 모양대로 적은 글(`-name` · `-name=x`)."""
    return [f'-{spelling}=x' if takes_value else f'-{spelling}' for spelling, takes_value, scope in _read_argument_lines() if scope in SHIPPING_REJECTED_SCOPE_SET]


@functools.cache
def read_global_variable_names() -> frozenset[str]:
    """`Source/` 가 등록하는 전역 변수 이름(`gv_…`)."""
    # 파일 1 만 9 천 개를 하나씩 열면 실행기마다 1 분이었다 — git 색인으로 그 글이 든 줄만 읽는다(아직 추적하지 않은 새 파일도).
    grepped = search_tracked_files(get_project_root(), '--untracked', '-h', 'GLOBAL_VARIABLE', '--', SOURCE_FOLDER)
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


def make_shader_warm_arguments() -> list[str]:
    """개발 실행이 쓰는 셰이더 변형을 네 백엔드로 굽는 App 인자. 실행은 셰이더를 컴파일하지 않으므로(캐시 미스는 `ShaderNotBaked` 오류) 개발 App 을 띄우는 검증은 이것을 먼저 돌린다."""
    return [flag('cook-shaders', '--'), flag('cook-development-shaders'), flag('unattended')]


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


def expand_response_files(command: Sequence[str]) -> list[str]:
    """`@파일` 인자를 그 파일의 줄(줄 하나가 인자 하나)로 펼친다 — ctest 의 체인 항목은 시나리오 목록을 파일로 준다(Windows 명령줄 한도). C++ 은 `CommandLine::parse` 가 같은 규칙으로 읽는다."""
    list_argument: list[str] = []
    for token in command:
        if token.startswith('@'):
            lines = Path(token[1:]).read_text(encoding='utf-8').splitlines()
            list_argument.extend(line.strip() for line in lines if line.strip())
        else:
            list_argument.append(token)
    return list_argument


#: Windows 명령줄 한도(`CreateProcess` 는 32,767 자)보다 넉넉히 작은 값. 허브 체인은 시나리오 목록만 40,000 자라 그대로는 띄우지 못한다.
LONG_COMMAND_LENGTH = 24_000


def pack_response_file(command: Sequence[str], folder: object) -> list[str]:
    """`expand_response_files` 의 짝 — Windows 명령줄 한도에 닿을 명령이면 `-scenario=` 를 @p folder 의 `scenarios.args` 에 적고 `@파일` 로 바꾼다. 짧으면 그대로다."""
    scenario = next((token for token in command if _read_name(token) == 'scenario'), None)
    if scenario is None or not is_windows_host() or sum(len(token) + 3 for token in command) < LONG_COMMAND_LENGTH:
        return list(command)
    path = Path(str(folder)) / 'scenarios.args'
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(scenario + '\n', encoding='utf-8', newline='\n')
    return [f'@{path.as_posix()}' if token == scenario else token for token in command]


def find_chain_command(build_dir: Path, chain: str, env: Mapping[str, str] | None = None) -> list[str]:
    """`Scenario.<chain>` 의 ctest 명령(인자 목록). 없으면 멈춘다."""
    listing = run_process(['ctest', '-V', '-N', '-R', f'^Scenario\\.{re.escape(chain)}$'], cwd=build_dir, environment=env).stdout
    for line in listing.splitlines():
        if 'Test command:' in line:
            command = expand_response_files(shlex.split(re.sub(r'.*Test command: ', '', line).replace('\\', '/')))
            if read_value(command, 'scenario') is not None:
                return command
    raise AppArgumentError(f'Scenario.{chain} 이 {build_dir} 의 ctest 에 없다')


#: 단계 묶음을 다시 돌 때 체인 명령에서 빼는 인자 — 나누기 · 백엔드 · 보고 · 로그는 묶음마다 새로 준다.
STAGE_RUN_DROPPED = ('scenario-backend-split', 'scenario-backend-split-offset', 'scenario-keep-going', 'scenario-backends',
                     'log-file', 'scenario', 'scenario-report')
#: `independent` 를 ctest 항목 둘이 한 몫씩 도는 나누기 값(C++ `AutomationBackendSplit::EveryBackendPart` · `OneBackendPart`, Test/Integration/Scenario/CMakeLists.txt).
#: 단계 묶음은 한 프로세스라 두 몫을 다 돈다 — 한 몫의 값을 그대로 두면 다른 몫의 시나리오가 돌지 않는다.
SPLIT_PART_VALUES = ('every-backend', 'one-backend')


def make_stage_run_command(base_command: Sequence[str], stage_paths: Sequence[str], backend: str | None, *, report: object | None = None, log_file: object | None = None,
                           keep_split: bool = False) -> list[str]:
    """체인 명령(또는 `App` 과 고정 인자)을 단계 묶음 하나로. 백엔드 나누기를 빼고 @p backend 하나에서 돈다(None 이면 체인 명령의 백엔드 목록 그대로).
    @p keep_split 이면 체인이 선언한 나누기도 그대로 둔다(@p backend 가 None 일 때만). 항목이 한 몫만 도는 값(`SPLIT_PART_VALUES`)은 `independent` 로 바꾼다.
    앞 단계가 져도 뒤 단계가 돈다(`-scenario-keep-going`). 빼면 앞 단계의 실패가 대상 단계의 보고 없음(크래시처럼)으로 보인다.
    체인 명령에서 뺄 인자 목록은 여기 한 곳이다. scenario_bisect · linux_verify · changed_tests · golden_review 가 함께 쓴다."""
    if keep_split and backend is not None:
        raise AppArgumentError('백엔드 하나에서 도는 명령은 나누기를 둘 수 없다')
    kept = () if backend is not None else ('scenario-backends', 'scenario-backend-split', 'scenario-backend-split-offset') if keep_split else ('scenario-backends',)
    dropped = tuple(name for name in STAGE_RUN_DROPPED if name not in kept)
    command = [*without(base_command, *dropped), option('scenario', ','.join(stage_paths)), flag('scenario-keep-going')]
    if read_value(command, 'scenario-backend-split') in SPLIT_PART_VALUES:
        command = [option('scenario-backend-split', 'independent') if _read_name(token) == 'scenario-backend-split' else token for token in command]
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


def is_split_chain(command: Sequence[str]) -> bool:
    """시나리오를 백엔드에 나누는 체인 명령인가(백엔드마다 도는 목록이 다르다)."""
    return read_value(command, 'scenario-backend-split') is not None


# ------------------------------------------------------------------------------
# App · Server 로그 줄의 읽기 하나 — 줄 모양 `[시각] [태그] [수준] … - [id:영역.사건] 본문`(C++ 의 정본 `Core/Log/Backend/AsyncLogBackend` · `ParsedLogLine`).
#
# 판정은 로그 id 로만 한다. 본문 글은 사람이 읽는 것이라 문구 · 수 표기가 바뀐다(좌표가 `-1.4305115e-06` 으로 찍히자 판정 정규식이 졌다).
# 값 판정은 시나리오의 `<Expect>` · `<Record>` (보고 JSON)이고, 로그로 값을 나를 수밖에 없는 자리는 본문이 JSON 인 줄(`payloads`)이다.
# ------------------------------------------------------------------------------
_LEVEL = re.compile(r"\[(Error|Warning|Info|Trace)\] (.*)$")  # 수준 앞(시각 · 태그)은 보지 않는다 — 로거가 서기 전의 stderr 단언 줄도 `[Error] [id:…] …` 다
_ID = re.compile(r"\[id:([^\]]+)\] (.*)$")

# 전용 서버를 클라이언트 · 다른 테스트와 같은 기계에서 돌리는 세션이 허용하는 id. 운영에는 남겨야 하는 경고지만 테스트 판정은 OS 스케줄링과 무관해야 한다
# (에디터 넷 시나리오들의 `<AllowLog id="Server.ServerBehindDroppedTicks">` 와 같은 까닭 — 병렬 ctest 에서 floor · mmo 가 이 경고로만 졌다).
SERVER_ON_SHARED_HOST_LOG_IDS = frozenset({"Server.ServerBehindDroppedTicks"})

# 실행기가 판정 값 하나에서 찍는 끝 줄(C++ 정본 `Framework/TestResultLine.h`). 단위 실행은 `TEST_RESULT=<결과> run=… failed=… skipped=…`(`TestRunner`),
# 시나리오 부모는 `SCENARIO_RESULT=<결과> stages=… failed=… notRun=…`(`AutomationPerBackend::makeResultLine`), 에디터 자체 테스트는
# `EDITOR_TEST_RESULT=<결과> run=… failed=… skipped=…`(에디터 로그) 이다. 로그 머리가 붙은 줄에서도 찾는다. 앞말 앞에 대문자 · `_` 가 오면 다른 앞말의 꼬리라 건너뛴다.
_RESULT_LINE = re.compile(r"(?<![A-Z_])(TEST_RESULT|SCENARIO_RESULT|EDITOR_TEST_RESULT)=(\w+)(?: \w+=\d+)*")
_PASSED_RESULTS = frozenset({("TEST_RESULT", "PASSED"), ("SCENARIO_RESULT", "PASSED"), ("SCENARIO_RESULT", "SKIPPED"), ("EDITOR_TEST_RESULT", "PASSED")})


def find_result_lines(text: str) -> list[str]:
    """@p text 의 끝 줄들(차례대로)."""
    return [match.group() for match in _RESULT_LINE.finditer(text)]


def read_last_result_line(text: str, category: str = "") -> str | None:
    """마지막 끝 줄(@p type 가 `TEST_RESULT` · `SCENARIO_RESULT` · `EDITOR_TEST_RESULT` 면 그 종류만). 없으면 None이고, 끝 줄 없이 끝난 실행(크래시)은 통과가 아니다."""
    found = [line for line in find_result_lines(text) if not category or line.startswith(f"{category}=")]
    return found[-1] if found else None


def read_result_value(line: str) -> str:
    """끝 줄의 결과 값(`PASSED` · `FAILED` · `TIMEOUT` …)."""
    return line.partition("=")[2].partition(" ")[0]


def is_passed_result(line: str) -> bool:
    """통과로 치는 끝 줄인가(단위 · 에디터 자체 테스트는 `PASSED`, 시나리오는 `PASSED` · `SKIPPED`)."""
    return (line.partition("=")[0], read_result_value(line)) in _PASSED_RESULTS


@dataclass(frozen=True)
class LogLine:
    level: str
    id: str       # 없으면 빈 글
    message: str

    @property
    def is_problem(self) -> bool:
        return self.level in ("Error", "Warning")


def read_log(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def parse_log(text: str) -> Iterator[LogLine]:
    """로그 줄을 차례로 — 여러 줄 본문의 이어진 줄과 ` -> 파일:줄` 은 로그 줄이 아니라 건너뛴다."""
    for raw in text.splitlines():
        level = _LEVEL.search(raw)
        if level is None:
            continue
        tagged = _ID.search(level.group(2))
        if tagged is not None:
            yield LogLine(level.group(1), tagged.group(1), tagged.group(2))
        else:
            yield LogLine(level.group(1), "", level.group(2).partition("- ")[2] or level.group(2))


def count_id(text: str, log_id: str) -> int:
    """id 가 @p log_id 인 줄 수."""
    return sum(line.id == log_id for line in parse_log(text))


def payloads(text: str, log_id: str) -> list[dict]:
    """id 가 @p log_id 인 줄의 JSON 본문들. JSON 이 아니면 ValueError — 값을 글로 나르는 줄로 바뀌었다는 뜻이다."""
    return [json.loads(line.message) for line in parse_log(text) if line.id == log_id]


def problem_lines(name: str, text: str, allowed_ids: frozenset[str] = frozenset()) -> list[str]:
    """@p text 의 Error · Warning 줄(id 가 @p allowed_ids 인 줄은 뺀다)을 `<name> log: [수준] [id] <본문>` 으로."""
    return [f"{name} log: [{line.level}] {line.id or '(no id)'}: {line.message}" for line in parse_log(text) if line.is_problem and line.id not in allowed_ids]


# ------------------------------------------------------------------------------
# 검증 명령이 찍고 묶음 검증(`preflight_stages`)이 읽는 끝 줄과, 거꾸로 묶음 검증이 넘기는 선택지 — 두 명령의 약속이라 어느 쪽에도 두지 않는다.
# 실행기가 찍는 `TEST_RESULT=` 꼴의 끝 줄은 C++ 가 주인이고 `app_run.py` 가 읽는다.
# ------------------------------------------------------------------------------
LINUX_STAGE = "linux"                        # 묶음 검증의 linux 단계 이름 — `linux-verify all` 이 실패 요약에 같은 이름으로 적어야 실행기가 단계 한 줄을 겹쳐 적지 않는다
LINUX_FAILED_TESTS = "LINUX_FAILED_TESTS="   # `linux-verify all` 이 빌드 뒤 지면 찍는 줄 — 통과하지 못한 일 · 체인 이름(공백으로 잇는다). linux 단계가 읽는다
LINUX_ONLY_OPTION = "--only="                # `linux-verify all` 이 빌드 뒤 이 일 · 체인만 돈다(쉼표로 잇는다). linux 단계의 이어 돌기가 넘긴다
OVER_BUDGET_LINE = "LOAD_OVER_BUDGET="       # `load-budget check` 가 퇴행이면 찍는 끝 줄 — 다시 돌릴 ctest 항목(공백으로 잇는다). load 단계가 읽는다


# ------------------------------------------------------------------------------
# 시나리오 단계 보고(`-scenario-report`) 읽기와 판정. 띄운 쪽이 기대한 단계 목록을 보고와 견주고, 보고 없이 끝난 단계는 `Crash` 보고를 지어 넣는다.
# 체인 부모 보고(`verify/verify_record.read_parent_report`)와 묶음 실행기(`sessions/process_session`)가 함께 쓴다.
# 키 이름은 `ReportKey`(Config/Dev/AutomationReportKeys.json)로 쓴다. 지은 보고도 자식이 쓰는 보고와 같은 표를 따른다.
# ------------------------------------------------------------------------------
# 건너뜀(환경이 없어 돌지 않았다)은 실패가 아니다 — 흔들림 · 실패 수에서 통과 쪽에 둔다(단위 테스트 보고의 `skipped` 와 같은 뜻).
PASSED_RESULTS = frozenset({"Passed", "Skipped"})
# 부모 보고(`AutomationPerBackend`)에서 제 보고 없이 끝나도 크래시로 세지 않는 백엔드 결과(종료 코드 표의 label). 건너뜀은 보고 없이 끝날 수 있다.
SKIP_EXIT_LABELS = frozenset({AppExitLabel.Skipped, AppExitLabel.RHIUnusableHere})
UNFINISHED_RESULT = "unfinished"      # 부모 보고가 아직 거두지 않은 자식에 적는 결과(`AutomationPerBackend` — 부모가 시한에 끊기면 이대로 남는다)
CRASH_RESULT = "Crash"               # 보고 없이 끝난 단계의 결과(`read_stage_runs` 가 짓는다)
DUMP_PATH = re.compile(r"\S+\.dmp\b")


@dataclass(frozen=True)
class StageRun:
    path: str            # 시나리오 에셋 경로
    name: str            # 시나리오 이름(보고의 `name`)
    report_path: Path    # 자식이 쓸 단계 보고(`AutomationScenarioChain::makeStageReportPath`)
    report: dict | None  # 읽은 보고 · 보고 없이 끝난 단계의 지은 `Crash` 보고 · 돌지 않은 단계(None)


def read_json_object(path: Path) -> dict | None:
    """JSON 객체 파일 하나. 없거나 · 반쯤 쓰였거나 · UTF-8 이 아니거나(크래시한 자식이 남긴 조각) · 객체가 아니면 None."""
    try:
        document = read_json(path)
    except (OSError, ValueError):   # UnicodeDecodeError · JSONDecodeError 둘 다 ValueError 다
        return None
    return document if isinstance(document, dict) else None


def to_stage_report(document: dict, source: object) -> dict | None:
    """
    읽은 JSON 하나가 단계 보고(테스트 보고 공통 형식, 종류 Scenario)면 편 사전(`flatten_scenario_report`), 다른 파일(측정 파일 · 부모 보고)이면 None.
    머리 없이 `name` · `result` · `startedAtUnixMs` 를 위에 둔 옛 단계 보고는 StaleReportError 다(다시 돌려야 읽는다).
    """
    if document.get(ReportKey.type) == ReportType.Scenario:
        return flatten_scenario_report(require_test_report(document, ReportType.Scenario, source))
    if ReportKey.type not in document and {ReportKey.name, ReportKey.result, ReportKey.startedAtUnixMs} <= document.keys():
        raise StaleReportError(f"{source}: 옛 앱이 쓴 단계 보고다(테스트 보고 공통 형식이 아니다). 다시 빌드해 돌린다")
    return None


def read_stage_report(path: Path) -> dict | None:
    """단계 보고 하나를 편 사전으로. 없거나 단계 보고가 아니면(측정 파일 · 부모 보고) None, 옛 단계 보고면 StaleReportError."""
    document = read_json_object(path)
    return None if document is None else to_stage_report(document, path)


def make_stage_report_path(report_path: Path, stage_index: int, stage_count: int) -> Path:
    """`AutomationScenarioChain::makeStageReportPath` 와 같은 규칙. 단계가 여럿이면 확장자 앞에 1 부터 센 번호를 넣는다."""
    return report_path if stage_count <= 1 else report_path.with_name(f"{report_path.stem}.{stage_index + 1}{report_path.suffix}")


def find_dump_path(log_path: str) -> str:
    """자식 로그의 크래시 보고 파일 목록(`CrashHandler::writeReport`)에 적힌 덤프 경로. 없으면 빈 글."""
    try:
        list_dump = DUMP_PATH.findall(Path(log_path).read_text(encoding="utf-8", errors="replace")) if log_path else []
    except OSError:
        return ""
    return list_dump[-1] if list_dump else ""


def _make_crash_report(name: str, backend: str, entry: dict, cause: str = "보고 없이 끝났다") -> dict:
    """@p cause 로 진 단계의 보고. 자식의 종료 결과 · 덤프 · 로그를 까닭에 적는다."""
    log = str(entry.get(ReportKey.log, ""))
    exit_code = entry.get(ReportKey.exitCode)
    reason = f"{cause}({entry.get(ReportKey.result, '')}, 종료 코드 {exit_code}), 덤프 {find_dump_path(log) or '없음'} · 로그 {log}"
    # 편 단계 보고(`flatten_scenario_report`)와 같은 칸이다 — 읽는 쪽이 지은 보고와 자식 보고를 가르지 않는다.
    return {ReportKey.name: name, ReportKey.backend: backend, ReportKey.result: CRASH_RESULT, ReportKey.exitCode: exit_code if isinstance(exit_code, int) else -1,
            ReportKey.milliseconds: 0, ReportKey.startedAtUnixMs: int(entry[ReportKey.startedAtUnixMs]), ReportKey.reason: reason,
            ReportKey.failureType: CRASH_RESULT, ReportKey.step: "", ReportKey.failures: [], ReportKey.log: log}


def read_stage_runs(entry: dict) -> list[StageRun]:
    """
    띄운 쪽이 기대한 단계 목록(`entry["stages"]`, 경로 · 이름) 대 자식이 쓴 보고. 부모 보고의 항목(백엔드 자식) 하나, 또는 부모 없이 띄운 프로세스 하나(`process_session`)가 같은 꼴로 부른다.
    칸: name(백엔드, 모르면 빈 글) · result(ProcessExitCodes.json label) · exitCode · log · report(`-scenario-report` 경로) · startedAtUnixMs · stages.
    """
    backend, result = str(entry.get(ReportKey.name, "")), str(entry.get(ReportKey.result, ""))
    list_stage_entry = entry[ReportKey.stages]
    list_stage: list[StageRun] = []
    is_ended = result in SKIP_EXIT_LABELS
    for index, stage in enumerate(list_stage_entry):
        report_path = make_stage_report_path(Path(str(entry.get(ReportKey.report, ""))), index, len(list_stage_entry))
        report = read_stage_report(report_path)
        if report is None and not is_ended:
            is_ended = True
            is_halted = result == AppExitLabel.Failed and any(previous.report is not None and previous.report.get(ReportKey.result) not in PASSED_RESULTS for previous in list_stage)
            report = None if is_halted else _make_crash_report(str(stage[ReportKey.name]), backend, entry)
        list_stage.append(StageRun(str(stage[ReportKey.path]), str(stage[ReportKey.name]), report_path, report))
    # 단계 보고는 모두 통과인데 자식이 졌으면 종료 중에 진 것이다(오류 줄 15 · 행 12 · 크래시). 끝 단계에 적지 않으면 단계만 보는 표가 통과로 센다.
    is_process_failed = result not in SKIP_EXIT_LABELS and result not in ("", AppExitLabel.Passed)
    if is_process_failed and list_stage and all(run.report is not None and run.report.get(ReportKey.result) in PASSED_RESULTS for run in list_stage):
        last = list_stage[-1]
        list_stage[-1] = replace(last, report=_make_crash_report(last.name, backend, entry, "모든 단계가 통과한 뒤 종료 중에 졌다"))
    return list_stage


# ------------------------------------------------------------------------------
# 로컬 서버를 띄우는 스크립트(`pack-file-server` · `telemetry-session` · `web-package-check` · `shipping-check` · 세션 실행기)가 함께 쓰는 자리 — 빈 포트 받기, 요청 처리기의 접근 로그 · 본문 읽기와 서버 만들기 · 띄우기.
# ------------------------------------------------------------------------------
#: `free_port` 가 고르는 번호의 범위. Windows(49152~65535)와 리눅스(32768~60999)의 임시 포트 밖이라, 포트 0 으로 묶거나 나가는 연결을 만든 다른 프로세스가 OS 에게서 이 번호를 받지 않는다.
_LAUNCH_PORTS = range(20000, 32768)
#: 이 프로세스가 내준 번호의 표지. 프로세스가 끝나면 OS 가 닫는다.
_list_port_marker: list[socket.socket] = []


def free_port(category: int) -> int:
    """
    띄울 서버가 묶을 루프백 포트(@p type 는 `socket.SOCK_STREAM` · `SOCK_DGRAM`). 이 프로세스가 끝날 때까지 다른 `free_port` 호출(다른 프로세스 포함)은 같은 번호를 받지 않는다.
    서버 설정의 0 은 "끔" 이라 서버에게 0 을 주어 OS 가 고르게 할 수 없다. 번호만 알아내고 놓으면 서버가 묶기 전에 나란히 도는 세션이 같은 번호를 받는다 —
    그래서 같은 번호의 다른 프로토콜 소켓(TCP 를 청하면 UDP)을 표지로 쥔다. 서버가 묶을 프로토콜은 비어 있어 표지가 서버를 막지 않는다.
    """
    marker_type = socket.SOCK_DGRAM if category == socket.SOCK_STREAM else socket.SOCK_STREAM
    for port in random.sample(_LAUNCH_PORTS, len(_LAUNCH_PORTS)):
        marker = socket.socket(socket.AF_INET, marker_type)
        try:
            marker.bind(("127.0.0.1", port))
            with socket.socket(socket.AF_INET, category) as probe:
                probe.bind(("127.0.0.1", port))
        except OSError:
            marker.close()   # 남이 쥔 번호이거나 OS 가 떼어 둔 번호
            continue
        _list_port_marker.append(marker)
        return port
    raise OSError(f"루프백 포트 {_LAUNCH_PORTS.start}~{_LAUNCH_PORTS.stop - 1} 에 빈 번호가 없다")


class QuietRequestHandler(http.server.BaseHTTPRequestHandler):
    """접근 로그를 내지 않는 요청 처리기 — `log_tag` 를 주면 그 이름표로 stderr 에 한 줄씩 낸다. 요청마다의 로그가 판정 줄을 가리지 않게 한다."""

    log_tag = ""

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002 — http.server 의 서명
        if self.log_tag:
            output.data(f"[{self.log_tag}] {self.address_string()} {format % args}")


MAX_REQUEST_BODY_BYTES = 64 * 1024 * 1024
"""본문 상한. 가장 큰 본문은 웹 확인의 캔버스 PNG(수 MB)다. 넘으면 읽지 않는다 — 큰 길이 하나로 서버 메모리를 다 쓰게 하지 않는다."""
CONTENT_LENGTH = re.compile(r"[0-9]{1,20}")


def read_request_body(handler: http.server.BaseHTTPRequestHandler, max_bytes: int = MAX_REQUEST_BODY_BYTES) -> bytes | None:
    """
    `Content-Length` 만큼 본문을 읽는다(머리가 없으면 빈 바이트). 길이가 10 진 숫자가 아니면 400, @p max_bytes 를 넘으면 413 을 보내고
    연결을 닫은 뒤 None 이다 — 부르는 쪽은 None 이면 응답을 더 보내지 않고 돌아간다. `int()` 는 `-1`(끝까지 읽기 — 연결이 닫힐 때까지 멈춘다) ·
    `1_0` · 앞뒤 공백을 받아 그대로 넘기지 않는다.
    """
    text = handler.headers.get("Content-Length", "0").strip()
    if CONTENT_LENGTH.fullmatch(text) is None:
        handler.close_connection = True
        handler.send_error(400)   # 상태 줄은 latin-1 이라 한국어 까닭을 싣지 않는다
        return None
    length = int(text)
    if length > max_bytes:
        handler.close_connection = True
        handler.send_error(413)
        return None
    return handler.rfile.read(length)


def make_server(handler: Callable[..., http.server.BaseHTTPRequestHandler], bind: str, port: int) -> http.server.ThreadingHTTPServer:
    """요청마다 스레드를 쓰는 서버(띄우지 않는다). 프로세스가 끝날 때 요청 스레드를 기다리지 않는다. @p port 가 0 이면 빈 포트를 고른다."""
    server = http.server.ThreadingHTTPServer((bind, port), handler)
    server.daemon_threads = True
    return server


def serve_in_background(server: http.server.ThreadingHTTPServer) -> None:
    """서버를 데몬 스레드에서 돌린다. 끝낼 때는 `server.shutdown()` 다음 `server.server_close()`."""
    threading.Thread(target=server.serve_forever, daemon=True).start()
