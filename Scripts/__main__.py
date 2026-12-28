"""
Scripts/__main__.py

스크립트 명령의 입구 하나. 명령 목록은 표 `COMMANDS`(`common/script_command.py`) 하나다.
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

from common.script_command import COMMANDS, run_command  # noqa: E402
from common.run_process import ExitCode  # noqa: E402


#: 명령이 든 폴더 → 목록 머리. 폴더 이름이 그대로 머리인 것은 적지 않는다. 빌드 내부 폴더는 `--help --all` 에서만 보인다(사람이 치지 않는다).
FOLDER_TITLES = {"network_sessions": "network_sessions (ctest 항목이 부른다)", "generators": "generators (빌드가 부른다)"}
INTERNAL_FOLDERS = ("generators",)


def _make_command_listing(show_all: bool) -> str:
    """폴더(= 명령 묶음)마다 머리를 달아 찍는다. 빌드 내부 묶음은 `--all` 일 때만."""
    group_map: dict[str, list[str]] = {}
    for name in sorted(COMMANDS):
        group_map.setdefault(COMMANDS[name].module.split(".")[0], []).append(name)
    line_list = []
    for folder in sorted(group_map):
        if folder in INTERNAL_FOLDERS and not show_all:
            line_list.append(f"[{FOLDER_TITLES[folder]}] {len(group_map[folder])} 개 — `--help --all` 로 본다")
            continue
        line_list.append(f"[{FOLDER_TITLES.get(folder, folder)}]")
        line_list.extend(f"  {name:<22} {COMMANDS[name].help}" for name in group_map[folder])
    return "\n".join(line_list)


def main(argv: Sequence[str] | None = None) -> int:
    # 출력은 늘 UTF-8 — Windows 콘솔 기본(cp949)으로는 `—` · 일부 글자에서 UnicodeEncodeError 로 명령이 죽는다. 읽는 쪽(run_process · 로그)도 UTF-8 이다.
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    argument_list = list(sys.argv[1:] if argv is None else argv)
    if argument_list and argument_list[0] in COMMANDS:
        return run_command(argument_list[0], argument_list[1:])
    show_all = "--all" in argument_list
    if show_all:
        argument_list.remove("--all")
    parser = argparse.ArgumentParser(
        prog="py -3 -m Scripts",
        description="SW Engine 통합 개발 도구체인 CLI",
        epilog=_make_command_listing(show_all),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("command", choices=sorted(COMMANDS), metavar="명령", help="아래 목록의 하나 — 나머지 인자는 그 명령에 그대로 넘어간다")

    if not argument_list:
        parser.print_help()
        return ExitCode.FAILURE
    return run_command(parser.parse_args(argument_list[:1]).command, argument_list[1:])


if __name__ == "__main__":
    sys.exit(main())
