"""
Scripts/environment_setup/clangd_db.py

clangd 가 읽는 컴파일 DB(`build/compile_commands.json`, `.clangd` 의 `CompilationDatabase: build`)를 만든다.

  py -3 -m Scripts clangd-db                       # 본 트리 build/Ninja-Debug 의 DB
  py -3 -m Scripts clangd-db --preset Ninja-Release

본 트리 `build/<프리셋>/compile_commands.json` 을 읽어 유니티 묶음 항목을 원본 .cpp 하나씩의 항목으로 펼쳐 쓴다(`expand_unity_entries`).
유니티 구성의 DB 에는 묶음 TU 만 있어, clangd 가 항목이 없는 .cpp 에 이웃 파일의 명령을 빌려 쓰고 폴더 가드 -I 가 다른 폴더 것으로 붙었다.
원본이 DB 에 없는 헤더는 clangd 가 같은 이름의 .cpp 에서 명령을 고른다.

VS Code 는 CMake Tools 의 `cmake.postConfigureTask` 가 구성이 끝날 때마다 고른 프리셋으로 부른다(.vscode/settings.json · tasks.json).
명령줄 구성은 Ninja-Debug 의 전체 빌드가 DB 가 바뀐 때만 부른다(cmake/Modules/Build/ClangdDatabase.cmake).
CMake Tools 의 `cmake.copyCompileCommands` 는 묶음 DB 를 그대로 복사해 쓰지 않는다.
"""

from __future__ import annotations

import argparse
import json
from collections import Counter
from pathlib import Path

from common.include_graph import SOURCE_EXTENSIONS, expand_unity_entries, iterate_files, read_database, read_other_platform_folders
from common.run_process import ExitCode
from common.project_constants import DEBUG_PRESET
from common.script_command import Command, CommandError, ScriptContext
from generators.generator_output import write_generated_file


def _write_database(tree_root: Path, list_entry: list[dict]) -> Path:
    """같으면 쓰지 않는다 — clangd 는 DB 가 바뀔 때마다 다시 읽는다."""
    path = tree_root / "build" / "compile_commands.json"
    write_generated_file(path, json.dumps(list_entry, indent=2, ensure_ascii=False) + "\n", tag="clangd-db", newline="\n", quiet=True)
    return path


def find_missing_sources(main_root: Path, list_entry: list[dict]) -> list[str]:
    """`Source/` 의 .cpp 가운데 @p list_entry 에 항목이 없는 것(`Source/…` 꼴). 이 호스트가 짓지 않는 다른 플랫폼 폴더는 뺀다."""
    other_platform_folders = read_other_platform_folders(main_root)
    set_file = {entry["file"].replace("\\", "/").lower() for entry in list_entry}
    list_missing = []
    for found in iterate_files(main_root / "Source", SOURCE_EXTENSIONS):
        relative = Path(found.path).relative_to(main_root)
        if other_platform_folders.isdisjoint(relative.parent.parts) and (main_root / relative).as_posix().lower() not in set_file:
            list_missing.append(relative.as_posix())
    return sorted(list_missing)


class ClangdDbCommand(Command):
    name = "clangd-db"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--preset", default=DEBUG_PRESET, help=f"읽을 구성 프리셋(기본 {DEBUG_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        # 고른 프리셋이 없으면 VS Code 가 `${command:cmake.activeConfigurePresetName}` 을 빈 글로 넘긴다. 그대로 두면 build/compile_commands.json(이 명령의 출력)을 다시 읽는다.
        if not args.preset.strip():
            raise CommandError("--preset 이 비었다 — CMake Tools 에서 구성 프리셋을 고른 뒤 다시 구성한다")
        main_root = context.main_root
        try:
            list_entry = read_database(main_root, args.preset)
            list_expanded = expand_unity_entries(list_entry)
        except RuntimeError as error:
            raise CommandError(str(error)) from error
        path = _write_database(main_root, list_expanded)
        list_missing = find_missing_sources(main_root, list_expanded)
        count_by_folder = Counter(Path(missing).parts[1] for missing in list_missing)
        print(f"[clangd-db] {args.preset}: 항목 {len(list_entry)} → {len(list_expanded)} → {path}")
        print(f"[clangd-db] Source .cpp 가운데 DB 에 없는 것 {len(list_missing)} 개(다른 플랫폼 폴더 뺌)"
              + "".join(f" · {folder} {count}" for folder, count in sorted(count_by_folder.items())))
        return ExitCode.PASSED
