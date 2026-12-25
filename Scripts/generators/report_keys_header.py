"""
Scripts/generators/report_keys_header.py

Config/Dev/AutomationReportKeys.json(자동화 시나리오 보고 JSON 키의 정본)을 C++ 상수 헤더(sw/config/AutomationReportKeys.gen.h)로 옮긴다.
보고를 쓰는 C++(AutomationReportParams · 행 감시 보고)과 읽는 C++(AutomationPerBackend)이 이 상수를 쓰고, 파이썬(`common/automation_report_keys.py`)도
같은 파일을 읽는다. 키 이름을 두 언어에 따로 적지 않는다.
"""

from __future__ import annotations

from pathlib import Path

from common.automation_report_keys import REPORT_KEYS_PATH, read_report_keys
from generators.generator_output import CodeGenerator, make_generated_header, to_constant_name, write_generated_file

TAG = "AutomationReportKeys"


def make_header_text(list_key: list[str]) -> str:
    body = "\n".join(f'    inline constexpr const char* {to_constant_name(key)} = "{key}";' for key in list_key)
    return make_generated_header("report_keys_header", REPORT_KEYS_PATH.as_posix(), f"""
namespace sw::AutomationReportKey
{{
{body}
}} // namespace sw::AutomationReportKey
""")


def _generate_automation_report_keys(header_path: Path) -> None:
    write_generated_file(header_path, make_header_text(read_report_keys()), tag=TAG)


class AutomationReportKeysGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        _generate_automation_report_keys(header_dir / "AutomationReportKeys.gen.h")
