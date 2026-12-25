"""
Scripts/__main__.py

스크립트 명령의 입구 하나. 명령 목록은 어디에도 적지 않는다 — `Scripts/<폴더>/**/*.py` 의 `Command` 하위 클래스가 곧 명령이다(`common/script_command.py`).
명령 파일은 따로 실행하지 않는다(`if __name__` 없음). CMake · 훅 · WSL 처럼 작업 폴더가 저장소가 아닌 곳은 `<python> <저장소>/Scripts <명령>` 으로 이 파일을 부른다.

  py -3 -m Scripts --help     # 무엇이 있는지는 이 명령이 답한다(폴더별 묶음, 빌드 내부 묶음은 --help --all)
  py -3 -m Scripts <명령> ... # 나머지 인자는 그대로 넘어간다
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path
from typing import Sequence

sys.path.insert(0, str(Path(__file__).resolve().parent))   # Scripts — import 루트는 하나다

from common.script_command import CommandEntry, find_command, find_commands  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402


#: 명령이 든 폴더 → 목록 머리. 폴더 이름이 그대로 머리인 것은 적지 않는다. 빌드 내부 폴더는 `--help --all` 에서만 보인다(사람이 치지 않는다).
FOLDER_TITLES = {"build_checks": "build_checks (빌드 중 CMake 가 부른다)", "network_sessions":"network_sessions (ctest 항목이 부른다)", "generators": "generators (빌드가 부른다)"}
INTERNAL_FOLDERS = ("generators",)


def _make_command_listing(map_command: dict[str, CommandEntry], show_all: bool) -> str:
    """폴더(= 명령 묶음)마다 머리를 달아 찍는다. 빌드 내부 묶음은 `--all` 일 때만."""
    map_group: dict[str, list[str]] = {}
    for name in sorted(map_command):
        map_group.setdefault(map_command[name].module.split(".")[0], []).append(name)
    list_line = []
    for folder in sorted(map_group):
        if folder in INTERNAL_FOLDERS and not show_all:
            list_line.append(f"[{FOLDER_TITLES[folder]}] {len(map_group[folder])} 개 — `--help --all` 로 본다")
            continue
        list_line.append(f"[{FOLDER_TITLES.get(folder, folder)}]")
        list_line.extend(f"  {name:<22} {map_command[name].help}" for name in map_group[folder])
    return "\n".join(list_line)


def main(argv: Sequence[str] | None = None) -> int:
    # 출력은 늘 UTF-8 — Windows 콘솔 기본(cp949)으로는 `—` · 일부 글자에서 UnicodeEncodeError 로 명령이 죽는다. 읽는 쪽(run_process · 로그)도 UTF-8 이다.
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    list_argument = list(sys.argv[1:] if argv is None else argv)
    entry = find_command(list_argument[0]) if list_argument and not list_argument[0].startswith("-") else None
    if entry is not None:
        return entry.run(list_argument[1:])
    map_command = find_commands()   # 도움말 · 모르는 이름 — 표 전체를 훑어 안내한다
    show_all = "--all" in list_argument
    if show_all:
        list_argument.remove("--all")
    parser = argparse.ArgumentParser(
        prog="py -3 -m Scripts",
        description="SW Engine 통합 개발 도구체인 CLI",
        epilog=_make_command_listing(map_command, show_all),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("command", choices=sorted(map_command), metavar="명령", help="아래 목록의 하나 — 나머지 인자는 그 명령에 그대로 넘어간다")

    if not list_argument:
        parser.print_help()
        return ExitCode.FAILURE
    return map_command[parser.parse_args(list_argument[:1]).command].run(list_argument[1:])


if __name__ == "__main__":
    sys.exit(main())
