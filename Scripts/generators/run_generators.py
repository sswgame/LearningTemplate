"""
Scripts/generators/run_generators.py

configure 가 파이썬에게 시키는 일을 한 프로세스로 모두 돈다. 명령마다 파이썬을 띄우면 시작 · import 만 0.1 초씩 들고, 생성기 하나마다 띄우던 때는 configure 시간의
3 할 가까이가 파이썬이었다(Ninja-Debug 실측: 생성기 일곱 1007 ms / configure 3486 ms). 차례는 셋이고 무엇을 쓰는지는 각 단계의 파일이 정한다.

1. `setup` — 도구 경로를 찾아 `build/Environment/ToolchainConfig.json` 과 `ToolchainVars.cmake` 를 쓴다(environment_setup/setup.py). 지면 뒤 단계를 돌지 않는다.
2. configure 생성기(`CodeGenerator` 하위 클래스, `Scripts/generators/*.py`). 도는 동안 읽은 파일을 `RunGenerators.deps` 로 적어 CMake 가 configure 의존으로 삼는다.
3. `resolve-modules` — 모듈 매니페스트를 이 구성으로 해석한다(resolve_modules.py). `--resolve-modules` 뒤의 인자를 그대로 넘긴다.

다른 명령은 이름으로 찾아 같은 프로세스에서 돈다(명령 모듈끼리는 import 하지 않는다 — `setup` 이 `clean-dev-caches` 를 부르는 길과 같다).

  python -m Scripts run-generators <헤더 폴더> <CMake 표 폴더> --resolve-modules --platform Windows --configuration Dev --target-type Game --prune-unused-kits
"""

from __future__ import annotations

import argparse
from pathlib import Path

from common.script_command import Command, CommandError, ScriptContext, find_command  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from generators.generator_output import find_generators, record_read_files, require_build_output_dir, write_input_list  # noqa: E402

INPUT_LIST_FILE_NAME = "RunGenerators.deps"   # GenerateConfigConstants.cmake 가 읽어 CMAKE_CONFIGURE_DEPENDS 에 넣는다
TOOLCHAIN_VARS_FILE_NAME = "ToolchainVars.cmake"   # DetectToolchain.cmake 가 include 한다
MODULE_RESOLUTION_FILE_NAME = "ModuleResolution.cmake"   # GenerateConfigConstants.cmake 가 include 한다(옆의 .deps 도 읽는다)
MODULE_TABLE_HEADER_NAME = "ModuleTable.gen.h"   # 실행 파일에 드는 모듈 표(Engine/System/Module/ModuleCatalog)


def _run_step(name: str, list_argument: list[str]) -> None:
    """명령 @p name 을 같은 프로세스에서 돈다. 지면(까닭은 그 명령이 찍었다) 멈춘다."""
    entry = find_command(name)
    if entry is None:
        raise CommandError(f"명령 '{name}' 이 없다 — run-generators 가 이름으로 부르는 단계다")
    if entry.run(list_argument) != ExitCode.PASSED:
        raise CommandError(f"{name} 가 실패했다")


class RunGeneratorsCommand(Command):
    name = "run-generators"
    help = "configure 의 파이썬 단계(setup · 생성기 · 모듈 해석)를 한 프로세스로 돈다(GenerateConfigConstants.cmake 가 부른다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("header_dir", type=Path, help="C++ 헤더를 쓸 폴더(<빌드>/Intermediate/Generated/sw/config)")
        parser.add_argument("table_dir", type=Path, help="CMake 표 · 입력 목록을 쓸 폴더(<빌드>/Intermediate/Config)")
        parser.add_argument("--resolve-modules", nargs=argparse.REMAINDER, required=True,
                            help="뒤의 인자를 모두 resolve-modules 에 넘긴다(--platform · --configuration · --target-type …). 출력 자리는 이 명령이 정한다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        require_build_output_dir(args.header_dir)
        require_build_output_dir(args.table_dir)
        _run_step("setup", ["--cmake-vars", str(args.table_dir / TOOLCHAIN_VARS_FILE_NAME)])
        with record_read_files(context.root, args.header_dir, args.table_dir) as read_files:
            for generator in find_generators():
                generator.generate(args.header_dir, args.table_dir)
        write_input_list(args.table_dir / INPUT_LIST_FILE_NAME, read_files, tag="RunGenerators")
        _run_step("resolve-modules", ["--output", str(args.table_dir / MODULE_RESOLUTION_FILE_NAME), "--header", str(args.header_dir / MODULE_TABLE_HEADER_NAME),
                                      *args.resolve_modules])
        return ExitCode.PASSED
