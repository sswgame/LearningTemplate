"""
Scripts/generators/exit_codes_header.py

Config/Build/ProcessExitCodes.json(프로세스 종료 코드 표의 단일 출처)을 읽어 C++ 헤더(sw/config/ProcessExitCodes.gen.h)와
CMake 표(ProcessExitCodes.cmake — `SW_EXIT_CODE_<name>`)를 생성합니다. 숫자는 JSON 에만 있다.

Usage:
"""

from __future__ import annotations

from pathlib import Path

from generators.generator_output import CodeGenerator, GeneratorError, make_generated_cmake_banner, make_generated_header, write_generated_file
from common.app_exit_codes import read_exit_codes
from common.config_file import ConfigError, require_config
from common.project_paths import get_project_root

TAG = "ProcessExitCodes"
CONFIG_RELATIVE = "Config/Build/ProcessExitCodes.json"


#: 쓸 수 있는 코드 — POSIX 종료 상태(8 비트)에서 셸(126 · 127)과 시그널(128 이상)의 몫을 뺀 것이다.
CODE_RANGE = range(0, 126)


def _validate_code(code: int) -> int:
    if code not in CODE_RANGE:
        raise GeneratorError(CONFIG_RELATIVE, f"code {code} 가 {CODE_RANGE.start}..{CODE_RANGE.stop - 1} 밖이다(그 위는 셸 · 시그널 코드다)")
    return code


def load_rows(path: Path) -> list[tuple[str, int, str]]:
    """(name, code, label) 줄 목록입니다. 겹침 · 범위 밖 · 예약된 코드 · 0 이 Passed 가 아닌 표는 오류로 멈춘다. 줄 읽기는 스크립트가 쓰는 `read_exit_codes` 하나다."""
    try:
        list_row = [(name, _validate_code(code), label) for name, code, label in read_exit_codes(path=path)]
        reserved = {_validate_code(row["code"]): str(row["reason"]) for row in require_config(path)["reserved_codes"]}
    except (ConfigError, OSError, KeyError, TypeError, ValueError) as exception:
        raise GeneratorError(CONFIG_RELATIVE, f"칸이 없거나 꼴이 틀렸다({exception!r})") from exception
    for column, kind in ((0, "name"), (1, "code"), (2, "label")):
        list_value = [row[column] for row in list_row]
        if len(set(list_value)) != len(list_value):
            raise GeneratorError(CONFIG_RELATIVE, f"exit_codes 에 {kind} 가 겹친다")
    if any(not name.isidentifier() for name, _, _ in list_row):
        raise GeneratorError(CONFIG_RELATIVE, "name 은 모두 C++ 식별자여야 한다")
    for name, code, _ in list_row:
        if code in reserved:
            raise GeneratorError(CONFIG_RELATIVE, f"{name} 이 예약 코드 {code}({reserved[code]})를 쓴다")
        if (code == 0) != (name == "Passed"):
            raise GeneratorError(CONFIG_RELATIVE, f"code 0 은 Passed 만 쓴다({name} = {code})")
    if not any(code == 0 for _, code, _ in list_row):
        raise GeneratorError(CONFIG_RELATIVE, "Passed = 0 이 없다")
    return list_row


def make_header_text(list_row: list[tuple[str, int, str]]) -> str:
    list_enumerator = "\n".join(f"        {name} = {code}," for name, code, _ in list_row)
    list_case = "\n".join(f'            case {code}:\n                return "{label}";' for _, code, label in list_row)
    return make_generated_header("exit_codes_header", CONFIG_RELATIVE, f"""
namespace sw
{{
    /** @brief App 이 밖으로 내는 프로세스 종료 코드입니다. 값은 {CONFIG_RELATIVE} 에만 쓴다. */
    enum class ProcessExitCode : int
    {{
{list_enumerator}
    }};

    /** @brief 종료 코드의 이름(요약 줄 · 보고)입니다. 표에 없는 코드면 nullptr 입니다. */
    constexpr const char* findProcessExitCodeLabel( int exitCode )
    {{
        switch ( exitCode )
        {{
{list_case}
            default:
                return nullptr;
        }}
    }}
}} // namespace sw
""")


def make_cmake_text(list_row: list[tuple[str, int, str]]) -> str:
    list_line = [make_generated_cmake_banner("exit_codes_header", CONFIG_RELATIVE)]
    list_line += [f"set(SW_EXIT_CODE_{name} {code})" for name, code, _ in list_row]
    return "\n".join(list_line) + "\n"


def _generate_process_exit_codes(header_path: Path, cmake_path: Path) -> None:
    list_row = load_rows(get_project_root() / CONFIG_RELATIVE)
    write_generated_file(header_path, make_header_text(list_row), tag=TAG)
    write_generated_file(cmake_path, make_cmake_text(list_row), tag=TAG)


class ProcessExitCodesGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_process_exit_codes(header_dir / "ProcessExitCodes.gen.h", table_dir / "ProcessExitCodes.cmake")
