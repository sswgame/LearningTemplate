"""
여러 프로세스 네트워크 실행의 ctest 항목 표 `NetworkTestItems.cmake` — `Test/Integration/Net/CMakeLists.txt` 가 읽는다.

항목의 원본은 `network_sessions` 모듈의 `CTEST_ITEMS` 다. 줄 하나는 `이름|시한|프로세스 수|시나리오,…|인자,…`.
"""

from __future__ import annotations

from pathlib import Path

from generators.generator_output import CodeGenerator, GeneratorError, make_generated_cmake_banner, write_generated_file


class NetworkTestTableGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        from network_sessions.network_test_items import read_items   # 세션 모듈을 모두 import 한다 — 이 파일의 다른 것을 쓰는 쪽(린트)이 그 값을 내지 않게
        list_item = read_items()
        if not list_item:
            raise GeneratorError("Scripts/network_sessions", "CTEST_ITEMS 항목이 하나도 없다 — Net 테스트가 0 개로 조용히 통과한다")
        lines = [make_generated_cmake_banner("network_test_table", "Scripts/network_sessions 의 CTEST_ITEMS").rstrip("\n"), "set(SW_NETWORK_TEST_ITEMS"]
        lines += [f'\t"{"|".join((item.test_name, str(item.timeout_seconds), str(item.processes), ",".join(item.scenarios), ",".join(item.arguments)))}"' for item in list_item]
        lines.append(")")
        write_generated_file(table_dir / "NetworkTestItems.cmake", "\n".join(lines) + "\n", tag="NetworkTestItems")
