"""
Scripts/generators/build_steps.py

빌드 단계가 부르는 생성 명령 — 에셋 경로 칸 표, 전용 서버가 짓지 않는 형식 표, 쿠커 코드 지문, 입력이 바뀌었을 때만 쿠킹, 엔진 ABI 다이제스트.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
from collections.abc import Iterable
from pathlib import Path
from typing import Sequence

from common.config_file import read_json
from common.cpp_text import get_line_of, strip_comments_and_strings
from common.file_store import FileDigestCache, update_shared_text_file
from common.key_tables import GeneratedFileKey
from common.project_constants import CPP_HEADER_SUFFIXES, DIR_SOURCE_GAMES
from common.project_paths import is_test_path
from common.run_process import ExitCode, run_process
from common.script_command import Command, CommandError, ScriptContext
from generators.generator_output import GeneratorError, make_generated_header, write_generated_file
from generators.third_party_notices import read_installed_status, read_manifest_ports


# ------------------------------------------------------------------------------
# 리플렉션 파서가 대상마다 쓴 칸 목록(`AssetReferenceFieldListCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


GAME_OWNER_PREFIX = "game:"   # 게임 주인 `game:<폴더>`(CMake CONTENT_OWNER)
GENERATOR_PATH = "Scripts/generators/build_steps.py"
KEY_FIELD = "listProperty"                     # 경로 칸 이름 전부(검사 · 옮기기가 읽는다)
KEY_WRITE_TARGET = "listWriteTargetProperty"   # 그중 값이 쓰는 자리(PROPERTY(WriteTarget)). 참조 검사가 있는지 보지 않는다
USE_READ = "read"                           # 파서 목록 셋째 열(`ReflectionPipeline` 이 쓴다)
USE_WRITE = "write"


def read_built_owners(inputs_path: Path) -> dict[str, tuple[set[str], set[str]]]:
    """이 구성이 짓는 주인 → (경로 칸 이름들, 그중 쓰는 자리 이름들)입니다. `inputs_path` 의 줄은 `<주인>TAB<목록>`(CMake), 목록의 줄은 `<이름>TAB<대상>TAB<쓰임>`(파서)입니다.
    목록이 없거나 줄 꼴이 틀리면 예외입니다. 다른 판 파서의 줄을 짐작해 읽지 않는다(파서가 바뀌면 모든 스탬프가 무효가 되어 다시 쓴다)."""
    map_owner: dict[str, tuple[set[str], set[str]]] = {}
    for input_line in inputs_path.read_text(encoding="utf-8").splitlines():
        if not input_line.strip():
            continue
        owner, separator, list_path = input_line.partition("\t")
        if not separator or not list_path:
            raise ValueError(f"{inputs_path}: '<주인>TAB<목록>' 꼴이 아닌 줄: {input_line!r}")
        set_field, set_write = map_owner.setdefault(owner, (set(), set()))
        for field_line in Path(list_path).read_text(encoding="utf-8").splitlines():
            list_column = field_line.split("\t")
            if len(list_column) != 3 or not all(list_column) or list_column[2] not in (USE_READ, USE_WRITE):
                raise ValueError(f"{list_path}: '<이름>TAB<대상>TAB<{USE_READ}|{USE_WRITE}>' 꼴이 아닌 줄: {field_line!r}")
            set_field.add(list_column[0])
            if list_column[2] == USE_WRITE:
                set_write.add(list_column[0])
    return map_owner


def _make_row(owner: str, list_field: Iterable[str], list_write: Iterable[str]) -> dict:
    """표의 주인 줄 하나입니다. 쓰는 자리가 없는 주인은 그 키를 적지 않는다."""
    row = {"owner": owner, KEY_FIELD: sorted(list_field)}
    if list_write:
        row[KEY_WRITE_TARGET] = sorted(list_write)
    return row


def merge_owners(list_existing: list[dict], map_built: dict[str, tuple[set[str], set[str]]], add_only: bool = False) -> list[dict]:
    """있던 표에 이 구성의 주인 줄을 갈아 끼웁니다. 주인 순으로 정렬합니다. 칸이 없는 주인은 적지 않고, 모르는 옛 키는 떨군다."""
    map_merged = {entry["owner"]: _make_row(entry["owner"], entry[KEY_FIELD], entry.get(KEY_WRITE_TARGET, [])) for entry in list_existing}
    for owner, (set_field, set_write) in map_built.items():
        old = map_merged.get(owner, {}) if add_only else {}
        map_merged[owner] = _make_row(owner, set_field | set(old.get(KEY_FIELD, [])), set_write | set(old.get(KEY_WRITE_TARGET, [])))
    return [row for _, row in sorted(map_merged.items()) if row[KEY_FIELD]]


def drop_removed_games(list_owner: list[dict], set_game: set[str]) -> list[dict]:
    """지운 게임의 주인 줄을 뺍니다(@p set_game 은 저장소에 있는 게임 폴더 이름)."""
    return [entry for entry in list_owner if not entry["owner"].startswith(GAME_OWNER_PREFIX) or entry["owner"][len(GAME_OWNER_PREFIX):] in set_game]


def _format_table(list_owner: list[dict]) -> str:
    """표 글입니다. 머리 칸 `_generated` 가 이 파일이 생성물임을 적는다."""
    return json.dumps({GeneratedFileKey._generated: GENERATOR_PATH, "listOwner": list_owner}, ensure_ascii=False, indent=2) + "\n"


def read_table_owners(current: str) -> list[dict] | None:
    """있던 표의 주인 줄입니다. 표가 비었거나 키가 지금 꼴이 아니면(키 이름을 바꾸기 전 빌드가 남긴 표) None 입니다 — 표는 생성물이라 구성마다 제 줄을 다시 쓴다.
    옛 꼴에서 멈추면 빌드 폴더가 남아 있는 모든 체크아웃이 표를 손으로 지워야 다시 지어진다. 린트도 이 판정으로 옛 표를 없는 것으로 본다(`asset_reference_scan.find_field_table`)."""
    if not current:
        return None
    list_owner = json.loads(current).get("listOwner")
    if not isinstance(list_owner, list) or not all(isinstance(entry, dict) and "owner" in entry and KEY_FIELD in entry for entry in list_owner):
        return None
    return list_owner


def update_table(output_path: Path, map_built: dict[str, tuple[set[str], set[str]]], set_game: set[str], add_only: bool = False) -> bool:
    """표에 이 구성의 주인 줄을 잠금 안에서 갈아 끼우고(@p add_only 면 더하기만) 지운 게임의 줄을 뺍니다. 표가 없거나 옛 꼴이면 새로 만듭니다. 바뀌었으면 True."""
    def merge_text(current: str) -> str:
        return _format_table(drop_removed_games(merge_owners(read_table_owners(current) or [], map_built, add_only), set_game))
    return update_shared_text_file(output_path, merge_text)


class AssetReferenceFieldListCommand(Command):
    """
    리플렉션 파서가 대상마다 쓴 칸 목록(`AssetReferenceFields.list`, `<이름>\t<대상>\t<쓰임>` 줄)을 경로 칸 표(`common.project_constants.FILE_ASSET_REFERENCE_FIELD_TABLE`, `build/` 아래)로 모은다.

    - 표는 빌드 생성물이라 커밋하지 않는다. 커밋 전 린트(`Scripts/assets/asset_reference_scan.py`)와 `move-asset` 은 마지막 빌드의 표를 읽고, 워크트리는 메인 작업 폴더의 것을 읽는다.
    - 표는 주인(`CONTENT_OWNER` — 엔진은 빈 글, 게임은 `game:<폴더>`)별이다. 한 구성은 게임 하나만 지으므로 이 구성이 짓는 주인의 줄만 갈아 끼우고 나머지는 그대로 둔다.
      저장소에서 지운 게임(`Source/Game/Samples/<폴더>` 없음)의 줄은 아무 구성도 다시 짓지 않으므로 여기서 뺀다.
    - 낡음은 `App --check-asset-refs` 가 리플렉션과 표를 대조해 잡는다. 내용이 같으면 쓰지 않는다.
    - 칸을 일부만 짓는 구성(서버 · Client · 정적)은 `--add-only` 로 있던 줄에 더하기만 한다(서버만 지은 새 체크아웃도 표가 있고, 다른 구성이 쓴 칸은 지우지 않는다).
    - 여러 빌드 폴더가 동시에 갱신한다(구성 · 게임마다). 읽기 → 합치기 → 쓰기를 프로세스 사이 잠금 하나로 묶고 원자 교체로 쓴다(`common.file_store`) —
      예전에는 둘이 같은 옛 표를 읽고 차례로 덮어 앞 빌드의 주인 줄을 잃었다. 회귀 검사: `Scripts/Test/generators/test_build_steps.py`(CTest `Scripts.BuildSteps`).
    """

    name = "asset-reference-field-list"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--inputs", type=Path, required=True, help="CMake 가 쓴 `<주인>\\t<목록>` 줄 파일")
        parser.add_argument("--output", type=Path, required=True, help="경로 칸 표")
        parser.add_argument("--add-only", action="store_true", help="있던 줄에 더하기만 한다(칸을 일부만 짓는 구성)")
        parser.add_argument("--stamp", type=Path, required=True, help="마치면 건드리는 파일(빌드 의존)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        game_folder = context.root / DIR_SOURCE_GAMES
        update_table(args.output, read_built_owners(args.inputs), {path.name for path in game_folder.iterdir() if path.is_dir()}, args.add_only)
        args.stamp.touch()
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 전용 서버가 짓지 않는 소스(`ClientOnlyTypesCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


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
                raise CommandError(f"{header}:{get_line_of(text, match.start())} 의 REFLECT 다음에서 형식 이름을 읽지 못했다 - build_steps.py 의 REFLECTED_TYPE 이 아는 꼴로 적거나 꼴을 더한다")
        set_name.update(match.group(1) for match in list_match)
    return sorted(set_name)


def _make_table_text(list_name: list[str]) -> str:
    """C++ 헤더 글 — 이름마다 한 줄, 끝은 nullptr(빈 표도 배열이 서도록)."""
    list_row = [f'        "{name}",' for name in list_name]
    return "\n".join([
        "// 빌드 산출물 — Scripts/generators/build_steps.py 가 쓴다. 전용 서버가 짓지 않는 소스의 리플렉션 형식 이름이다(ClientOnlyTypeTable).",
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
    """
    전용 서버가 짓지 않는 소스(`SW_EXCLUDED_ENGINE_FOLDERS` 의 엔진 폴더 — 오디오 · 렌더러 · UI, `…/Client/`)의 리플렉션 형식 이름을 표로 모은다.

    - 왜 표인가: 서버는 그 소스를 짓지 않아 형식을 모른다. 씬 · 프리팹에 HUD · 마커 · 월드 위젯 · 소리(에미터 · 리스너 · 잔향 존) 컴포넌트가 있으면 서버는 모르는 형식을 만나는데,
      이름 바꾸기 · 빠진 모듈(오류)과 클라이언트 전용(정상)을 가르려면 이 이름들을 서버도 알아야 한다. 서버의 직렬화기는 표의 형식이면 만들지 않고 조용히
      건너뛴다(`ClientOnlyTypeTable`. 언리얼은 클래스를 서버도 지어 두고 액터를 띄우지 않는다. 여기는 클래스를 짓지 않으니 이름만 싣는다).
    - 누가 쓰는가: Engine 빌드(`Source/Engine/CMakeLists.txt`)가 헤더 목록을 넘겨 C++ 헤더(`ClientOnlyTypeNames.gen.h`)로 쓰고 `ObjectStateSerializer.cpp`(`ClientOnlyTypeTable`)가 Engine 이미지에 굽는다.
      실행 파일과 표가 한 이미지라 어긋나지 않고 패키지에 따로 싣는 파일이 없다. 저장소에는 두지 않는다(낡을 사본이 없다).

      python -m Scripts client-only-types --headers <헤더 목록 파일> --output <빌드>/ClientOnlyTypeNames.gen.h
    """

    name = "client-only-types"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--headers", type=Path, required=True, help="헤더 · 리플렉션 매크로가 있는 .cpp 절대 경로를 한 줄에 하나씩 적은 파일")
        parser.add_argument("--output", type=Path, required=True, help="쓸 C++ 헤더(Engine 의 ClientOnlyTypeNames.gen.h)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_header = [Path(line) for line in args.headers.read_text(encoding="utf-8").splitlines() if line.strip()]
        count = write_table(list_header, args.output)
        print(f"[ClientOnlyTypes] {args.output} ({count} 형식)")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 쿠커 코드의 지문과 셰이더 도구(`CookCodeDigestCommand`)
# ------------------------------------------------------------------------------
SOURCE_EXTENSIONS = (".h", ".hpp", ".cpp", ".inl", ".xxx")
# 셰이더 바이트를 내는 도구 꾸러미 — DXC(DXIL · SPIR-V · GL)와 Tint(SPIR-V → WGSL, dawn[tint-tools]). 판이 바뀌면 셰이더 DDC · 쿠킹본이 낡는다.
# 언리얼은 셰이더 형식마다 컴파일러 판(IShaderFormat::GetVersion)을 셰이더 맵 키에 넣는다. FXC(d3dcompiler_47)는 OS 의 것이라 vcpkg 기록에 없다 —
# DXBC 캐시 키가 실린 d3dcompiler 의 내용 해시를 따로 넣는다(ShaderCompilerBackend.cpp getFxcLibraryHash).
LIST_SHADER_TOOL_PACKAGE = ("directx-dxc", "dawn")
#: 출력 바이트를 외부 컴파일러가 내는 쿠커 — 우리 빌드 설정(툴체인 CMake · vcpkg.json)은 키에 넣지 않는다. 도구 판은 `kShaderCompilerVersion`, 인자는 입력 목록의 소스가 든다.
#: (2026-12-27: Vcpkg.cmake 잠금 한 줄을 고쳐 셰이더 캐시가 통째로 낡았다)
SET_EXTERNAL_TOOL_COOKER = frozenset({"ShaderCompiler"})


def _collect_files(repository_root: Path, list_input: Sequence[str]) -> list[str]:
    """입력 경로(폴더 · 파일)의 소스를 저장소 기준 경로 순으로 모읍니다. 없는 경로는 오류입니다."""
    list_path: list[str] = []
    for input_path in list_input:
        absolute_path = repository_root / input_path
        if absolute_path.is_file():
            list_path.append(input_path)
            continue
        if not absolute_path.is_dir():
            raise ValueError(f"cook code input does not exist: {input_path}")
        for dir_path, list_dir_name, list_file_name in os.walk(absolute_path):
            for file_name in list_file_name:
                relative = (Path(dir_path) / file_name).relative_to(repository_root).as_posix()
                if file_name.endswith(SOURCE_EXTENSIONS) and not is_test_path(relative):
                    list_path.append(relative)
    return sorted(set(list_path))


def _collect_build_files(repository_root: Path) -> list[str]:
    """모든 쿠커가 함께 보는 파일 — 툴체인 CMake(컴파일 플래그)와 `vcpkg.json`(의존 판). 없으면 오류입니다."""
    # `Toolchain/Vcpkg*.cmake` 는 의존을 푸는 방법(잠금 · 캐시)이지 출력 바이트가 아니다 — 의존 판은 `vcpkg.json` 이 든다.
    list_path = [path.relative_to(repository_root).as_posix() for path in (repository_root / "cmake" / "Toolchain").rglob("*.cmake")
                 if not path.name.startswith("Vcpkg")]
    if not list_path or not (repository_root / "vcpkg.json").is_file():
        raise ValueError(f"cook code build inputs do not exist under {repository_root}")
    return sorted(list_path) + ["vcpkg.json"]


def compute_digest(repository_root: Path, name: str, list_input: Sequence[str], cache: FileDigestCache) -> int:
    """경로와 내용 지문(줄 끝은 LF)을 차례로 넣은 SHA-1 의 앞 64 비트입니다. 0 은 "없음" 이라 쓰지 않습니다."""
    list_path = _collect_files(repository_root, list_input) + ([] if name in SET_EXTERNAL_TOOL_COOKER else _collect_build_files(repository_root))
    return int.from_bytes(cache.tree_digest(repository_root, list_path)[:8], "big") or 1


def _read_installed_version(list_paragraph: list[dict[str, str]], package_name: str, status_path: Path) -> str:
    """
    설치 기록의 그 트리플릿 단락(@p list_paragraph)에서 패키지 핵심 단락의 판. 포트 판(`Port-Version`)이 0 이 아니면 `<판>#<포트 판>` 이다(vcpkg 표기) —
    같은 업스트림 판에 패치만 더한 포트도 셰이더 바이트를 바꾼다. 없거나 둘 이상이면 오류입니다.
    """
    list_version = [paragraph["Version"] + (f"#{paragraph['Port-Version']}" if paragraph.get("Port-Version", "0") != "0" else "")
                    for paragraph in list_paragraph if paragraph.get("Package") == package_name and "Feature" not in paragraph]
    if len(list_version) != 1:
        raise ValueError(f"{package_name} 의 설치 기록 단락이 {len(list_version)} 개다(하나여야 한다): {status_path}")
    return list_version[0]


def make_tool_version_text(status_path: Path, triplet: str, manifest_path: Path) -> str:
    """
    셰이더 도구 꾸러미마다 `<이름> <판>` 을 `; ` 로 이은 글입니다. @p triplet 에 깔린 단락만 봅니다. 매니페스트(@p manifest_path)가 그 트리플릿에
    까는 꾸러미가 설치 기록에 없으면 오류이고, 깔지 않는 꾸러미(arm64 리눅스 서버 — 셰이더를 굽지 않는다)는 `<이름> none` 입니다.
    """
    list_paragraph = read_installed_status(status_path, triplet)
    set_port = read_manifest_ports(manifest_path, triplet)
    return "; ".join(f"{name} {_read_installed_version(list_paragraph, name, status_path) if name in set_port else 'none'}"
                     for name in LIST_SHADER_TOOL_PACKAGE)


def make_cook_code_header(map_digest: dict[str, int], compiler_version: str) -> str:
    list_row = [f'        {{ "{name}", 0x{value:016x}ull }},\n' for name, value in sorted(map_digest.items())]
    return make_generated_header(
        __file__, "쿠커별 입력 목록(--inputs) · vcpkg 설치 기록",
        "\nnamespace sw::cookcode\n{\n"
        f'    inline constexpr const utf8* kShaderCompilerVersion = "{compiler_version}";\n\n'
        "    inline constexpr CookCodeDigest::Row kArrRow[] = {\n"
        + "".join(list_row)
        + "    };\n"
        "} // namespace sw::cookcode\n")


class CookCodeDigestCommand(Command):
    """
    쿠커 코드의 지문과 셰이더 도구(DXC · Tint) 버전을 C++ 헤더로 씁니다 — 쿠킹 재사용 판단의 입력을 사람이 올리지 않고 산출합니다.

    쿠킹은 입력이 그대로면 옛 결과를 재사용합니다. 손으로 올리는 쿠커 번호를 키에 넣으면 형식이나 규칙을 고치고 번호를
    잊었을 때 옛 쿠킹본이 배포본에 실립니다(프리팹 형식 2 → 3 에서 실제로 났다). 쿠커 코드의 내용을 키에 넣으면 잊을 번호가 없습니다.

    쿠커마다 볼 폴더 · 파일은 `Config/Build/CookCodeInputs.json` 이 정합니다. 없는 경로는 오류입니다(조용히 빠지면 지문이 그 코드를 못 본다).
    컴파일 플래그(`cmake/Toolchain`)와 의존 판(`vcpkg.json`)은 소스가 그대로여도 쿠킹 바이트를 바꾸므로 모든 쿠커의 지문에 섞습니다.
    리플렉션 · 직렬화 폴더는 넣지 않습니다. 커밋 대부분이 그 폴더를 건드려 씬 · 프리팹 재사용이 0 이었습니다(7 일 310 커밋 중 73 개).
    그쪽이 쿠킹본에 닿는 길은 설정 해시인 직렬화 형식 스냅숏(`CookReflectionDigest`: 타입 표 · 기본값 · 형식 판)이 맡습니다. 언리얼의 쿠커별 DDC 판 GUID · 커스텀 버전 자리입니다.
    지문은 내용 전부(주석 포함)입니다 — 주석만 고쳐도 그 쿠커는 다시 굽는데, 쿠커가 어떤 변경이 출력에 닿는지 판단하지 않는 쪽이 안전합니다.
    테스트(`is_test_path`)는 쿠커 출력에 닿지 않으므로 뺍니다. 줄 끝은 LF 로 맞춰 어느 체크아웃 · OS 에서나 같은 값입니다.
    파일마다의 내용 지문은 빌드 트리의 캐시(`--cache`)에서 (mtime, 크기)가 같으면 다시 읽지 않습니다(`file_store.py` — 쿠커끼리 겹치는 파일도 한 번).

    임포터(`TextureImport` · `ModelImport` · `HeightfieldImport`)의 지문은 DDC 키에만 들어갑니다 — 어긋남 판정(`import.stamp`)은 그대로 사람이 올리는
    `kImporterVersion` 입니다. 텍스처 BC7 은 장당 수 분이라 소스를 고칠 때마다 모두 다시 임포트할 수 없고, DDC 는 어긋난 원본을 임포트하기 전에만 찾으므로
    지문이 바뀌어도 임포트가 늘지 않습니다(다른 코드가 쓴 항목을 받지 않을 뿐입니다).

    사용법: py -3 -m Scripts cook-code-digest --root <repo> --inputs <json> --vcpkg-status <status> --vcpkg-triplet <트리플릿> --out <path/CookCodeDigest.gen.h> --cache <빌드 트리 안 json>
    """

    name = "cook-code-digest"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--root", required=True, help="저장소 루트")
        parser.add_argument("--inputs", required=True, help="쿠커별 입력 경로 JSON")
        parser.add_argument("--vcpkg-status", required=True, help="vcpkg 설치 기록(<installed>/vcpkg/status)")
        parser.add_argument("--vcpkg-triplet", required=True, help="쿠킹하는 쪽의 vcpkg 트리플릿 — 설치 기록에서 이 트리플릿 단락만 읽는다")
        parser.add_argument("--out", required=True, help="쓸 헤더 경로")
        parser.add_argument("--cache", required=True, help="파일 지문 캐시(빌드 트리 안 JSON)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        repository_root = Path(os.path.normpath(Path(args.root).absolute()))
        try:
            map_input: dict[str, list[str]] = read_json(Path(args.inputs))
            cache = FileDigestCache(Path(args.cache))
            map_digest = {name: compute_digest(repository_root, name, list_input, cache) for name, list_input in map_input.items()}
            cache.save()
            compiler_version = make_tool_version_text(Path(args.vcpkg_status), args.vcpkg_triplet, repository_root / "vcpkg.json")
        except (OSError, ValueError, TypeError, AttributeError) as error:
            raise GeneratorError(Path(args.inputs), f"쿡 코드 입력을 읽지 못했다({error})") from error
        # 빌드마다 도는 단계라 바뀐 때만 한 줄 찍는다. 내용이 같으면 파일을 다시 쓰지 않아 Ninja 의 restat 이 그 뒤를 멈춘다.
        write_generated_file(Path(args.out), make_cook_code_header(map_digest, compiler_version), tag="CookCodeDigest", newline="\n", report_unchanged=False)
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 정적 모듈 구성(`CookIfInputsChangedCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


COOK_IF_INPUTS_CHANGED_TAG = "CookIfInputsChanged"
#: 쿠커 실행 파일 폴더(`--binaries`)에서 지문에 넣는 파일 — 실행 파일 · 공유 라이브러리(`.so.1` 도) · 그 설정(JSON). 개발 빌드 Bin 에는 실행 로그 · 사진이 쌓여 바뀔 때마다 다시 구웠다.
LIST_BINARY_SUFFIX = {"", ".exe", ".dll", ".json"}
COMMAND_SEPARATOR = "--then"


def _is_cooker_binary(name: str) -> bool:
    return Path(name).suffix.lower() in LIST_BINARY_SUFFIX or ".so" in Path(name).suffixes


def compute_inputs_digest(list_path: Sequence[Path], list_flat: Sequence[Path] = ()) -> str:
    """
    경로들(폴더면 그 아래 모든 파일)과 바로 아래 파일만 볼 폴더들(`list_flat` — 실행 파일 폴더: 그 아래 실행 산출물 폴더의 20 만 개를 훑지 않는다)의
    (경로, 크기, 수정 시각) 목록 지문. 없는 경로(`list_path`)도 '없음' 으로 들어간다(생기면 바뀐다).
    없는 실행 파일 폴더(`list_flat`)는 빈 폴더와 같다 — 쿠커 파일이 없기는 같고, 배포 구성은 `Bin/ThirdParty` · `Bin/Modules/<성격>` 을 만들지 않는다(빈 폴더를 지워도 다시 굽지 않는다).
    """
    digest = hashlib.sha256()
    for folder in list_flat:
        digest.update(f"flat {folder.as_posix()}\n".encode("utf-8"))
        if not folder.is_dir():
            continue
        for entry in sorted(os.scandir(folder), key=lambda item: item.name):
            if entry.is_file() and _is_cooker_binary(entry.name):
                stat = entry.stat()
                digest.update(f"{entry.name} {stat.st_size} {stat.st_mtime_ns}\n".encode("utf-8"))
    for root in list_path:
        digest.update(f"root {root.as_posix()}\n".encode("utf-8"))
        if root.is_file():
            stat = root.stat()
            digest.update(f"{stat.st_size} {stat.st_mtime_ns}\n".encode("utf-8"))
            continue
        if not root.is_dir():
            digest.update(b"missing\n")
            continue
        list_entry: list[tuple[str, int, int]] = []
        for folder, list_folder, list_file in os.walk(root):
            list_folder.sort()
            for name in list_file:
                path = Path(folder) / name
                try:
                    stat = path.stat()
                except OSError:
                    continue   # 훑는 사이 지워진 임시 파일
                list_entry.append((path.relative_to(root).as_posix(), stat.st_size, stat.st_mtime_ns))
        for relative, size, mtime in sorted(list_entry):
            digest.update(f"{relative} {size} {mtime}\n".encode("utf-8"))
    return digest.hexdigest()


def split_commands(list_argument: Sequence[str]) -> list[list[str]]:
    """`a b --then c d` → [[a, b], [c, d]]. 빈 명령은 오류."""
    list_command: list[list[str]] = [[]]
    for argument in list_argument:
        if argument == COMMAND_SEPARATOR:
            list_command.append([])
        else:
            list_command[-1].append(argument)
    if any(not command for command in list_command):
        raise ValueError(f"empty command around '{COMMAND_SEPARATOR}'")
    return list_command


def _run(stamp: Path, list_input: Sequence[Path], list_binary: Sequence[Path], list_output: Sequence[Path],
         list_command: Sequence[Sequence[str]]) -> int:
    list_watched = [*list_input, *list_output]
    before = compute_inputs_digest(list_watched, list_binary)
    if stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == before:
        print(f"[{COOK_IF_INPUTS_CHANGED_TAG}] inputs and outputs unchanged since the last cook - skipped ({stamp})")
        return 0
    for command in list_command:
        result = run_process(command, capture=False)
        if result.return_code != 0:
            stamp.unlink(missing_ok=True)   # 실패한 쿠킹 뒤에는 다음 빌드가 반드시 다시 돈다
            if not result.launched:
                print(f"[{COOK_IF_INPUTS_CHANGED_TAG}] {result.stderr}")
            return result.return_code
    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text(compute_inputs_digest(list_watched, list_binary) + "\n", encoding="utf-8")
    return 0


class CookIfInputsChangedCommand(Command):
    """
    정적 모듈 구성(배포 · 웹 · Android 개발)의 `CookAssets` 는 기본 빌드에 든다 — 바뀐 것이 없어도 빌드마다 App 을 띄워 쿠킹 판정(10 초대)을 했다.
    이 도구는 쿠킹 입력(콘텐츠 · 설정 폴더, 쿠커 실행 파일 · 모듈)과 출력(스테이징 · 팩 폴더)의 파일 목록 지문이 지난 쿠킹 뒤와 같으면 명령을 건너뛰고,
    다르면 명령을 차례로 돌린 뒤 돌린 뒤의 지문을 적는다(임포트가 콘텐츠에 쓰는 산출물까지 넣어 다음 빌드가 다시 돌지 않게).

    Ninja depfile 이 아니라 지문인 까닭: 교차 빌드의 쿠커는 호스트 빌드 산출물이라 같은 빌드 그래프 밖에 있다 — depfile 에 적은 호스트 파일은 빌드 첫머리에
    stat 되어, 같은 빌드에서 호스트를 다시 지은 변경이 한 빌드 늦게 보인다. 지문은 명령을 돌리기 직전에 잰다(호스트 빌드는 그 앞 명령이다).
    언리얼 쿠커의 증분 쿠킹(입력 해시)처럼 판정은 내용이 아니라 크기 · 시각이다 — ninja · git 색인과 같은 판정이라 시각을 되돌린 같은 크기 바뀜은 셋 다 놓친다(입력 수만 개의 해시를 빌드마다 세지 않는다).

      python -m Scripts cook-if-inputs-changed --stamp <파일> --input <폴더|파일>... --binaries <폴더>... --output <폴더>... -- <명령> [--then <명령>]...
    """

    name = "cook-if-inputs-changed"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--stamp", type=Path, required=True, help="지문 파일 — 출력 폴더 밖(안에 두면 쓴 지문이 다음 지문을 바꾼다)")
        parser.add_argument("--input", type=Path, action="append", required=True, help="입력 폴더 · 파일(여럿)")
        parser.add_argument("--binaries", type=Path, action="append", default=[], help="쿠커 실행 파일 폴더(여럿) — 바로 아래 파일만 본다")
        parser.add_argument("--output", type=Path, action="append", default=[], help="출력 폴더(여럿) — 지우거나 고치면 다시 돈다")
        parser.add_argument("commands", nargs="+", metavar="-- 명령", help="지문이 다르면 차례로 도는 명령들")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        try:
            list_command = split_commands(args.commands)
        except ValueError as error:
            self.parser.error(str(error))
        return _run(args.stamp, args.input, args.binaries, args.output, list_command)


# ------------------------------------------------------------------------------
# Core · Engine 헤더 내용의 지문을 C++ 헤더로 씁니다(`EngineABIDigestCommand`)
# ------------------------------------------------------------------------------
# 핫 리로드가 갈아 끼우지 않는 쪽의 헤더다: Core · Foundation · Engine(한 이미지, 모듈과 호스트의 계약 `Engine/Base/Module` 포함), 공용 모듈(GameFramework — 섀도 복사 없이 한 번
# 올리고 다시 올리지 않는다). 키트(Game/Framework/Kits)는 스스로 리로드되는 모듈이라 뺀다. X 매크로 표(.xxx)도 넣는다 — `PredefinedNameType.xxx` 가
# 예약 이름 색인을 정한다. 주의: 표를 빼면 거기에 줄을 더한 모듈이 같은 다이제스트로 옛 엔진에 올라 엉뚱한 이름을 읽는다.
HEADER_ROOTS = ("Source/Core", "Source/Foundation", "Source/Engine", "Source/Game/Framework")
EXCLUDED_ROOTS = ("Source/Game/Framework/Kits",)


def drop_comments(content: bytes) -> bytes:
    """주석을 빈칸 하나로 바꾸고(C++ 번역 단계 3 과 같다) 빈 줄 · 줄 끝 공백을 뺍니다. 문자열 · 숫자 구분자(1'000) 안의 `//` · `'` 는 `cpp_text` 렉서가 넘긴다."""
    code = strip_comments_and_strings(content.decode("latin-1"), fingerprint=True)   # latin-1 은 바이트와 글자가 일대일이라 되돌려도 같다
    return b"\n".join(line for line in (line.rstrip() for line in code.encode("latin-1").split(b"\n")) if line)


def _collect_header_paths(repository_root: Path) -> list[str]:
    """해시할 헤더를 저장소 기준 경로 순으로 모읍니다. 순서가 다이제스트에 들어가므로 정렬합니다."""
    list_path: list[str] = []
    for header_root in HEADER_ROOTS:
        for dir_path, _, list_file_name in os.walk(repository_root / header_root):
            for file_name in list_file_name:
                if not file_name.endswith(CPP_HEADER_SUFFIXES):
                    continue
                relative_path = (Path(dir_path) / file_name).relative_to(repository_root).as_posix()
                if relative_path.startswith(tuple(excluded_root + "/" for excluded_root in EXCLUDED_ROOTS)):
                    continue
                list_path.append(relative_path)
    list_path.sort()
    return list_path


def _compute_digest(repository_root: Path, cache: FileDigestCache) -> str:
    """헤더 경로와 코드 지문(줄 끝은 LF 로 맞춤)을 차례로 넣은 SHA-1 입니다. 체크아웃마다 다른 CRLF 가 다이제스트를 바꾸지 않게 합니다."""
    return cache.tree_digest(repository_root, _collect_header_paths(repository_root)).hex()


def _make_header_text(digest: str) -> str:
    return make_generated_header(
        __file__, "Source/Core · Foundation · Engine · GameFramework 헤더",
        "// Core · Engine 헤더 내용의 지문입니다. Engine 과 모듈이 같은 값을 박고, 핫 리로드가 올리기 전에 대조합니다.\n"
        "// 머리(swEngineABIDigest:)는 C++ 한 곳(Engine/Base/Module/EngineABIDigestMacros.h)이 정한다 — 생성기는 지문만 낸다.\n"
        "#define SW_ENGINE_ABI_DIGEST \"" + digest + "\"\n")


class EngineABIDigestCommand(Command):
    """
    Core · Engine 헤더 내용의 지문을 C++ 헤더로 씁니다 — 핫 리로드의 엔진 ABI 다이제스트.

    핫 리로드는 모듈 DLL/SO 만 갈아 끼우고 Engine 은 그대로 둡니다. 그런데 Engine 헤더를 고친 빌드에서 `Engine.dll` 은 실행 중이라
    다시 링크되지 못해도(잠김) 모듈은 새 헤더로 빌드되어 써질 수 있습니다. 그 모듈을 올리면 돌고 있는 엔진과 구조체 배치 · vtable 이
    어긋나 조용히 망가집니다. 그래서 Engine 과 모듈이 같은 헤더 지문을 바이너리에 박고, 핫 리로드는 올리기 전에 둘을 대조합니다.

    지문은 헤더의 코드(주석 · 빈 줄을 뺀 것)입니다 — 경로와 파일마다의 SHA-1 을 차례로 넣은 SHA-1 이고, 파일 지문은 빌드 트리의 캐시(`--cache`)에서
    (mtime, 크기)가 같으면 다시 읽지 않습니다(`file_store.py`). 주석은 배치 · vtable 을 바꾸지 않습니다 — 넣으면 헤더의 설명 한 줄에 모든 모듈이 다시 링크되고
    핫 리로드가 거절됩니다(C++ 모듈 인터페이스 · Rust 크레이트의 ABI 지문도 토큰만 본다). 내용이 같으면 파일을 다시 쓰지 않아(재빌드를 부르지 않는다)
    Ninja 의 restat 이 그 뒤를 멈춥니다.

    사용법: py -3 -m Scripts engine-abi-digest --root <repo> --out <path/EngineABIDigest.gen.h> --cache <빌드 트리 안 json>
    """

    name = "engine-abi-digest"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--root", required=True, help="저장소 루트")
        parser.add_argument("--out", required=True, help="쓸 헤더 경로")
        parser.add_argument("--cache", required=True, help="파일 지문 캐시(빌드 트리 안 JSON)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        cache = FileDigestCache(Path(args.cache), drop_comments)
        text = _make_header_text(_compute_digest(Path(os.path.normpath(Path(args.root).absolute())), cache))
        cache.save()
        # 빌드마다 도는 단계라 바뀐 때만 한 줄 찍는다. 줄끝은 LF(어느 체크아웃에서나 같은 바이트).
        write_generated_file(Path(args.out), text, tag="EngineABIDigest", newline="\n", report_unchanged=False)
        return ExitCode.PASSED
