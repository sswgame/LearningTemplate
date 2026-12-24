"""
Scripts/generators/run_generators.py

configure 생성기(`CodeGenerator` 하위 클래스, `Scripts/generators/*.py`)를 한 프로세스로 모두 돈다. 생성기 하나마다 파이썬 시작 값을 따로 내면 configure 시간의
3 할 가까이가 파이썬이었다(Ninja-Debug 실측: 생성기 일곱 1007 ms / configure 3486 ms). 무엇을 쓰는지는 각 생성기 파일이 정한다.
도는 동안 읽은 파일을 `RunGenerators.deps` 로 적어 CMake 가 configure 의존으로 삼는다.

ToolchainVars.cmake(toolchain_variables)는 여기 없다 — Environment 가 ToolchainConfig.json 을 쓴 뒤에 돌아야 한다.

  python -m Scripts run-generators <헤더 폴더> <CMake 표 폴더>
"""

from __future__ import annotations

import argparse
from pathlib import Path

from common.script_command import Command, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from generators.generator_output import find_generators, record_read_files, require_build_output_dir, write_input_list  # noqa: E402

INPUT_LIST_FILE_NAME = "RunGenerators.deps"   # GenerateConfigConstants.cmake 가 읽어 CMAKE_CONFIGURE_DEPENDS 에 넣는다


class RunGeneratorsCommand(Command):
    name = "run-generators"
    help = "configure 생성기를 모두 돌고 읽은 입력 목록을 쓴다(GenerateConfigConstants.cmake 가 부른다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("header_dir", type=Path, help="C++ 헤더를 쓸 폴더(<빌드>/Intermediate/Generated/sw/config)")
        parser.add_argument("table_dir", type=Path, help="CMake 표 · 입력 목록을 쓸 폴더(<빌드>/Intermediate/Config)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        require_build_output_dir(args.header_dir)
        require_build_output_dir(args.table_dir)
        with record_read_files(context.root, args.header_dir, args.table_dir) as read_files:
            for generator in find_generators():
                generator.generate(args.header_dir, args.table_dir)
        write_input_list(args.table_dir / INPUT_LIST_FILE_NAME, read_files, tag="RunGenerators")
        return ExitCode.PASSED

