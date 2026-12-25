#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/generators/client_only_types.py

전용 서버가 짓지 않는 소스(`SW_EXCLUDED_ENGINE_FOLDERS` 의 엔진 폴더 — 오디오 · 렌더러 · UI, `…/Client/`)의 리플렉션 형식 이름을 표로 모은다.

- 왜 표인가: 서버는 그 소스를 짓지 않아 형식을 모른다. 씬 · 프리팹에 HUD · 마커 · 월드 위젯 · 소리(에미터 · 리스너 · 잔향 존) 컴포넌트가 있으면 서버는 모르는 형식을 만나는데,
  이름 바꾸기 · 빠진 모듈(오류)과 클라이언트 전용(정상)을 가르려면 이 이름들을 서버도 알아야 한다. 서버의 직렬화기는 표의 형식이면 만들지 않고 조용히
  건너뛴다(`ClientOnlyTypeTable`. 언리얼은 클래스를 서버도 지어 두고 액터를 띄우지 않는다. 여기는 클래스를 짓지 않으니 이름만 싣는다).
- 누가 쓰는가: Engine 빌드(`Source/Engine/CMakeLists.txt`)가 헤더 목록을 넘겨 C++ 헤더(`ClientOnlyTypeNames.gen.h`)로 쓰고 `ObjectStateSerializer.cpp`(`ClientOnlyTypeTable`)가 Engine 이미지에 굽는다.
  실행 파일과 표가 한 이미지라 어긋나지 않고 패키지에 따로 싣는 파일이 없다. 저장소에는 두지 않는다(낡을 사본이 없다).

  python -m Scripts client-only-types --headers <헤더 목록 파일> --output <빌드>/ClientOnlyTypeNames.gen.h
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path
from typing import Sequence

from common.cpp_text import get_line_of  # noqa: E402
from common.script_command import Command, CommandError, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402

#: 인자가 여러 줄에 걸친 `REFLECT( …,\n … )` 도 잡는다(괄호 한 겹 안의 괄호까지) — 한 줄만 보던 꼴은 두 줄 REFLECT 아바타를 표에서 빠뜨려 서버 쿠킹이 졌다.
REFLECTED_TYPE = re.compile(r"^\s*REFLECT\s*\((?:[^()]|\([^()]*\))*\)\s*\n\s*(?:class|struct)\s+(?:SW_\w+\s+)?(\w+)", re.M)


#: 줄 머리의 `REFLECT(` — 이것마다 형식 이름이 하나 나와야 한다. 못 읽은 선언을 조용히 빼면 서버가 그 형식을 모르는 형식으로 보아 쿠킹 · 씬 읽기에서야 진다.
REFLECT_LINE = re.compile(r"^[ 	]*REFLECT\s*\(", re.M)


def _collect_type_names(list_header: Sequence[Path]) -> list[str]:
    """헤더 · .cpp 의 리플렉션 형식 이름(글자 순, 겹침 없음)입니다. 읽지 못하는 헤더 · 이름을 읽지 못한 `REFLECT(` 는 멈춘다(빠진 표로 대신하지 않는다)."""
    set_name: set[str] = set()
    for header in list_header:
        text = header.read_text(encoding="utf-8")
        list_match = list(REFLECTED_TYPE.finditer(text))
        set_read = {match.start() + len(match.group()) - len(match.group().lstrip()) for match in list_match}
        for match in REFLECT_LINE.finditer(text):
            if match.start() + len(match.group()) - len(match.group().lstrip()) not in set_read:
                raise CommandError(f"{header}:{get_line_of(text, match.start())} 의 REFLECT 다음에서 형식 이름을 읽지 못했다 - client_only_types.py 의 REFLECTED_TYPE 이 아는 꼴로 적거나 꼴을 더한다")
        set_name.update(match.group(1) for match in list_match)
    return sorted(set_name)


def _make_table_text(list_name: list[str]) -> str:
    """C++ 헤더 글 — 이름마다 한 줄, 끝은 nullptr(빈 표도 배열이 서도록)."""
    list_row = [f'        "{name}",' for name in list_name]
    return "\n".join([
        "// 빌드 산출물 — Scripts/generators/client_only_types.py 가 쓴다. 전용 서버가 짓지 않는 소스의 리플렉션 형식 이름이다(ClientOnlyTypeTable).",
        "#pragma once",
        "",
        "namespace sw::clientonly",
        "{",
        "    inline constexpr const char* const kArrTypeName[] = {",
        *list_row,
        "        nullptr,",
        "    };",
        "} // namespace sw::clientonly",
        "",
    ])


def write_table(list_header: Sequence[Path], output: Path) -> int:
    """표를 쓴다 — 글이 같으면 건드리지 않는다(시각이 바뀌지 않아 이를 include 한 .cpp 가 다시 컴파일되지 않는다). 돌려주는 것은 형식 수."""
    list_name = _collect_type_names(list_header)
    text = _make_table_text(list_name)
    if not output.is_file() or output.read_text(encoding="utf-8") != text:
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(text, encoding="utf-8", newline="\n")
    return len(list_name)


class ClientOnlyTypesCommand(Command):
    name = "client-only-types"
    help = "전용 서버가 짓지 않는 소스의 리플렉션 형식 이름 표를 쓴다(서버 구성 빌드가 부른다)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--headers", type=Path, required=True, help="헤더 · 리플렉션 매크로가 있는 .cpp 절대 경로를 한 줄에 하나씩 적은 파일")
        parser.add_argument("--output", type=Path, required=True, help="쓸 C++ 헤더(Engine 의 ClientOnlyTypeNames.gen.h)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_header = [Path(line) for line in args.headers.read_text(encoding="utf-8").splitlines() if line.strip()]
        count = write_table(list_header, args.output)
        print(f"[ClientOnlyTypes] {args.output} ({count} 형식)")
        return ExitCode.PASSED

