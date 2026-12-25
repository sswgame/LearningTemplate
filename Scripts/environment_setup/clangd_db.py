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

워크트리는 구성하지 않아 DB 가 없고, 그 안의 `.clangd` 가 `build` 를 가리켜 clangd 가 기본 명령으로 읽다 오류를 쏟았다.
그래서 같은 DB 의 소스 경로만 워크트리로 바꿔(`rewrite_command`) 워크트리마다 `build/compile_commands.json` 을 쓴다.
새 워크트리는 git `post-checkout` 훅(`git_hooks.py`)이 `--worktree` 로 부른다.
"""

from __future__ import annotations

import argparse
import json
from collections import Counter
from pathlib import Path

from common.compile_database import (SOURCE_EXTENSIONS, expand_pch_headers, expand_unity_entries, iterate_files, read_database,
                                     read_other_platform_folders, rewrite_command)
from common.config_file import read_json
from common.exit_code import ExitCode
from common.git import list_worktree_roots
from common.project_constants import DEBUG_PRESET
from common.script_command import Command, CommandError, ScriptContext
from generators.generator_output import write_generated_file

#: 워크트리들의 부모 폴더에 쓰는 clangd 설정. clangd 는 상위 `.clangd` 도 합치므로 워크트리마다 3000 개를 배경 색인해 빌드와 CPU 를 다투지 않는다.
PARENT_CONFIG_MARKER = "# py -3 -m Scripts clangd-db 가 쓴다"
PARENT_CONFIG = f"{PARENT_CONFIG_MARKER} — 워크트리는 열린 파일만 분석하고 배경 색인을 하지 않는다.\nIndex:\n  Background: Skip\n"


def _write_if_changed(path: Path, text: str) -> None:
    """같으면 쓰지 않는다 — clangd 는 DB · 설정 파일이 바뀔 때마다 다시 읽는다."""
    write_generated_file(path, text, tag="clangd-db", newline="\n", quiet=True)


def _format_database(list_entry: list[dict]) -> str:
    return json.dumps(list_entry, indent=2, ensure_ascii=False) + "\n"


def _write_database(tree_root: Path, text: str) -> Path:
    path = tree_root / "build" / "compile_commands.json"
    _write_if_changed(path, text)
    return path


def write_worktree_database(main_root: Path, list_entry: list[dict], list_tree_root: list[Path]) -> int:
    """@p list_tree_root 마다 소스 경로를 그 트리로 바꾼 DB 를 쓰고 쓴 트리 수를 돌려준다. build · Tools 아래(생성 헤더 · 도구)는 본 트리 것을 쓴다."""
    main_root = main_root.resolve()
    # 명령 고쳐 쓰기는 트리마다 같으므로 자리표 트리로 한 번만 하고 트리마다 경로만 바꾼다 — 트리마다 고치면 트리 하나에 십수 초가 든다.
    placeholder = Path("__SW_TREE_ROOT__")
    template = _format_database([{**entry, "file": rewrite_command(entry["file"], main_root, placeholder),
                                  "command": rewrite_command(expand_pch_headers(entry["command"]), main_root, placeholder)} for entry in list_entry])
    count = 0
    for tree_root in (path.resolve() for path in list_tree_root):
        # 부모가 본 트리의 조상이면 그 부모의 설정이 본 트리의 색인까지 끄므로, 그런 자리의 워크트리는 쓰지 않는다.
        if tree_root == main_root or not tree_root.is_dir() or main_root.is_relative_to(tree_root.parent):
            continue
        config_path = tree_root.parent / ".clangd"
        if not config_path.is_file() or config_path.read_text(encoding="utf-8").startswith(PARENT_CONFIG_MARKER):
            _write_if_changed(config_path, PARENT_CONFIG)
        # Windows 는 `/` 와 `\` 를 섞어도 읽으므로 트리 경로는 `/` 하나로 넣는다.
        _write_database(tree_root, template.replace(placeholder.name, tree_root.as_posix()))
        count += 1
    return count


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
    help = "clangd 컴파일 DB(build/compile_commands.json)를 프리셋 DB 에서 유니티 묶음을 펼쳐 만든다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--preset", default=DEBUG_PRESET, help=f"읽을 구성 프리셋(기본 {DEBUG_PRESET})")
        parser.add_argument("--worktree", type=Path, help="본 트리의 build/compile_commands.json 으로 이 워크트리의 DB 만 쓴다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.worktree is not None:
            source = context.main_root / "build" / "compile_commands.json"
            if not source.is_file():
                raise CommandError(f"{source} 가 없다 — 본 트리에서 `py -3 -m Scripts clangd-db --preset <프리셋>` 을 먼저 돌린다")
            write_worktree_database(context.main_root, read_json(source), [args.worktree])
            return ExitCode.PASSED
        # 고른 프리셋이 없으면 VS Code 가 `${command:cmake.activeConfigurePresetName}` 을 빈 글로 넘긴다. 그대로 두면 build/compile_commands.json(이 명령의 출력)을 다시 읽는다.
        if not args.preset.strip():
            raise CommandError("--preset 이 비었다 — CMake Tools 에서 구성 프리셋을 고른 뒤 다시 구성한다")
        main_root = context.main_root
        try:
            list_entry = read_database(main_root, args.preset)
            list_expanded = expand_unity_entries(list_entry)
        except RuntimeError as error:
            raise CommandError(str(error)) from error
        path = _write_database(main_root, _format_database(list_expanded))
        count_tree = write_worktree_database(main_root, list_expanded, list_worktree_roots(main_root))
        print(f"[clangd-db] 워크트리 {count_tree} 개에도 DB 를 썼다")
        list_missing = find_missing_sources(main_root, list_expanded)
        count_by_folder = Counter(Path(missing).parts[1] for missing in list_missing)
        print(f"[clangd-db] {args.preset}: 항목 {len(list_entry)} → {len(list_expanded)} → {path}")
        print(f"[clangd-db] Source .cpp 가운데 DB 에 없는 것 {len(list_missing)} 개(다른 플랫폼 폴더 뺌)"
              + "".join(f" · {folder} {count}" for folder, count in sorted(count_by_folder.items())))
        return ExitCode.PASSED
