"""
식별자 이름을 저장소 전체에서 한 번에 바꾼다 — 코드(Source · Test · Scripts · Tools) · 데이터(Content — 리플렉션 칸 · 감시 값 · 개발 명령 이름이 글로 든다) ·
설정(Config) · 문서(docs · 스킬). IDE 의 "Rename Symbol"(VS Code F2 · Visual Studio Ctrl+R,R) 자리다. 언리얼은 CoreRedirects 로 옛 이름을 읽어 주지만
이 저장소는 옛 이름을 남기지 않고 데이터까지 한 번에 옮긴다.

  py -3 -m Scripts rename-symbol isCursorCaptured=shouldShowCursor --why "실제 값은 UI 가 커서를 보이길 바란다" [--dry-run]  # keep-old-name
  py -3 -m Scripts rename-symbol --pairs <scratchpad>/<표>.tsv --why "…" --dry-run   # `naming-census --audit` 가 낸 표에 새 이름을 채운 것(`rename_table.py`). .json 쌍 표도 받는다. 표는 저장소 밖에만 둔다
  py -3 -m Scripts rename-symbol --pairs <이름 표>.json --pairs <이동 표>.txt --dry-run   # 형식 · 파일 · 폴더를 한 번에. 표 하나에 섞어 적어도 된다
  py -3 -m Scripts rename-symbol --reapply                         # 옛 바탕 갈래를 합친 뒤: 금지 이름 표의 안내로 남은 옛 이름을 바꾼다
  py -3 -m Scripts rename-symbol MonsterStatsDef._radius=_bodyRadius   # 한 형식의 칸(또는 `열거형.값=새값`)만 — 다른 형식의 같은 이름은 둔다
  py -3 -m Scripts rename-symbol --verify                          # 바꾸지 않고 데이터 문서 · 글로 읽는 자리(`text_readers.py`)의 이름만 본다(CTest `Scripts.RenameSymbol`)

안전 규칙(기본은 안전한 쪽, 풀려면 옵션):
- 낱말 경계로만 바꾼다(부분 일치 없음). 옛 이름을 일부러 적은 줄은 `keep-old-name` 표지로 남고, 금지 이름 표의 키 · 이름 기준선은 지킨다(`source_edit/move_source.py`).
- 뒤에 `/` 가 오는 낱말은 경로의 폴더 이름이라 바꾸지 않는다(`FooPanel/FooPanel.h` 의 폴더 — 이 도구는 폴더를 옮기지 않는다).
- C 계열(C++ · HLSL) · 파이썬 소스의 문자열 리터럴 안은 건너뛰고 그 파일을 알린다 — 파일 매직("OggS") · JSON 키 · 내보내기 기호처럼 바깥이 정한 철자다(`--include-strings`).
- 셰이더(.hlsl · .hlsli)의 주석 밖 코드에 옛 이름이 있으면 셰이더가 따로 가진 이름이라 파일 · 줄을 알리고 멈춘다. 셰이더 주석 속 이름과
  공유 선언(`shader_shared.h` 를 include 해 C++ 와 함께 컴파일하는 헤더)은 바꾼다(`--include-shader-code`, 쌍 표는 `"shaders": true`).
- 옛 이름이 바깥 헤더(ThirdParty/ · vcpkg 설치 include · Windows SDK)의 식별자와 같은 철자면 저장소 전체 개명은 그 헤더를 적고 거절한다. `paths` 범위와
  `--reapply` 는 멤버 접근(`.x` · `->x`) 자리를 두고 바꾼다(쌍 표 `"externalName": true` 면 우리 이름으로 보고 다 바꾼다). 그런 옛 이름은 금지 이름 표에 올리지 않는다.
  색인은 `build/rename-symbol/` 에 캐시하고 헤더 내용 해시가 바뀌면 다시 만든다.
- 짧거나 흔한 이름(낱말 하나 · 6 글자 미만, 멤버는 4 글자 미만)은 거절한다 — 낱말 치환이 엉뚱한 식별자를 바꾼다(`--allow-common-name`).
- 새 이름이 코드에 이미 있으면 겹친 파일을 알리고 멈춘다(`--force`, 쌍 표는 `"allowExisting": true`). `--reapply` 는 병합 뒤 다시 돌리기라 겹침을 보지 않는다.
- 리플렉션 칸(`PROPERTY`)의 개명은 데이터 문서를 형식 정보로 걸어 그 형식의 칸만 고친다(`source_edit/serialized_rename.py`).
  원소의 형식을 정할 수 없는 자리가 있으면 `파일:줄` 을 알리고 아무것도 바꾸지 않는다(`--bind 루트/원소=형식`, 리플렉션 칸이 아니면 `=-`).
- 바꾼 글로 데이터 문서 전부의 이름을 선언과 견주고, 이 개명이 읽는 곳을 없앤 이름이 있으면 아무 파일도 바꾸지 않는다.
- `형식.칸=새칸` · `열거형.값=새값`(쌍 표는 `"old": "형식.칸"`)은 그 형식 하나만 바꾼다. 코드는 선언 본문 · 짝 .cpp · `형식::칸` · `paths` 만 고치고 남은 `.칸` · `->칸` 자리를
  알린다(컴파일이 확인한다). 흔한 이름도 받고 금지 이름 표에 올리지 않는다.
- 옛 이름을 `_bannedNames`(`rename_scan.BANNED_NAMES_PATH`)에 올려 다른 갈래 · 붙여 넣은 코드가 되살리지 못하게 하고 이름 기준선을 줄인다(`--no-ban`, 쌍 표는 `"ban": false`).
  새 이름이 표의 옛 이름이면 거절한다. 그 줄이 옛 이름을 가리키면(되돌리기) 받고 그 줄을 지운다 — 남기면 A → B → A 고리가 된다.
  개명이 저장소에 남기는 것은 이 줄(옛 이름 → 새 이름 안내)뿐이다 — 쌍 표는 끝난 일의 기록이라 저장소 밖에 두고, 기록은 git 이 갖는다.
- `--reapply`(쌍 없이): 옛 바탕 갈래를 합친 뒤 금지 이름 표의 안내(`새 이름 — 까닭(날짜)`)로 아직 남은 옛 이름을 바꾼다. 안내가 식별자로 시작하지 않거나
  `reapply 하지 않는다` 를 적은 줄은 건너뛴다.
- 경로 줄: 옛 이름에 `/` 가 들면 저장소 기준 파일 · 폴더다(`Source/A/Old.h=Source/B/New.h`, 뿌리 폴더는 `Tools/=…`). 새 이름에 `/` 가 없으면 같은 폴더에서 이름만 바꾼다.
  이름 쌍과 한 표에 섞어 적고 `--pairs` 를 여러 번 주어도 된다(.txt 는 `move-source --pairs-file` 꼴의 `옛=새` 줄이다). 파일마다 최종 자리를 먼저 정해 디스크에서는 한 번만 옮기며,
  결과는 형식 → 파일 → 폴더 차례로 옮긴 것과 같다: 이름은 파일 줄, 없으면 형식 쌍이 정하고, 이름만 바꾼 줄은 바깥 폴더 줄을 따라간다. 다른 폴더를 적은 줄은 그 경로가 최종 자리다.
  경로를 적은 글(include · CMake · 층 표 · 문서)은 `move-source`, `Content/` 줄은 `move-asset` 의 계획을 쓴다. 옮긴 뒤 없어지는 경로 조각 · 이름이 글에 남으면 자리를 알린다.
- 형식 이름과 같은 줄기의 소스 파일(`Old.h` · `TestOld.cpp`)과 모듈 매니페스트(`Old.module.json`)는 `git mv` 로 옮긴다 — include 경로는 같은 치환이 따라간다.
- 표 하나를 한 번에 적용한다: `형식.칸` → 파일을 좁힌 쌍(`paths`) → 저장소 전체 차례로 메모리의 글을 고치고 파일은 맨 끝에 옮긴다. 앞 단계가 옮긴 파일을 뒤 쌍이 놓치지 않고,
  한 파일의 쌍 여럿은 동시에 바뀐다(A → B, B → C 가 A → C 로 이어지지 않는다). 다른 단계의 새 이름을 저장소 전체 쌍이 다시 바꾸면 거절한다.
- .tsv 표의 쌍은 새 이름의 겹침을 저장소 전체의 철자가 아니라 범위마다 본다: 한 형식과 그 기반, 한 함수, 이름공간(`scoped_names.find_rename_clashes`).
- 바꾸지 않은 옛 이름은 까닭과 함께 `build/rename-symbol/leftover.tsv` 에 적고 화면에는 수와 사람이 볼 몇 줄만 찍는다. 까닭 없이 남은 옛 이름이 있거나 좁힌 쌍의 파일에 옛 이름이 없으면 실패다.
- 계획 → 적용 두 단계다. 옮길 자리 · 쌍 표 모양 · 금지 이름 표 · 쓰기 권한 중 하나라도 어긋나면 아무 파일도 바꾸지 않고, 적용 중 실패하면 되돌린다.
쌍 표: `[{"old": …, "new": …, "why": …}, …]`. `"scope": "cmake"` 면 CMake 파일(`*.cmake` · `CMakeLists.txt`)만 바꾼다(CMake 지역 변수 — 낙타 · 밑줄 꼴만 받는다).
`"paths": [파일 · 폴더, …]` 면 그 파일 · 폴더 아래만 바꾼다(지역 변수 · 매개변수 — 같은 철자가 다른 곳에서 다른 뜻이라 저장소 전체 치환을 못 할 때).
범위가 좁아 흔한 이름도 받고, 파일을 옮기지 않고, 옛 이름을 막지 않는다. 리플렉션 칸은 거절한다.
"""

from __future__ import annotations

import argparse
import bisect
import functools
import hashlib
import io
import json
import os
import re
import sys
import tokenize
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Iterator, Mapping, NamedTuple, Sequence

from assets.move_asset import CONTENT_FOLDER, apply_asset_moves, plan_asset_moves, to_asset_id
from common.command_output import Problem, output
from common.config_file import read_json, require_table
from common.script_command import Command, CommandError, ScriptContext
from common.run_process import ExitCode, flat_map_in_interpreters, map_in_threads
from common.project_constants import SHADER_SOURCE_EXTENSIONS, is_shader_source
from common.project_paths import CODE_ROOTS
from common.git import list_tracked_files, move_tracked_file
from common.module_manifest import MANIFEST_SUFFIX
from common.repo_index import compute_version, is_under
from source_edit.move_source import (
    BANNED_NAMES_PATH, C_LIKE_SUFFIX, CPP_SUFFIX, KEEP_OLD_NAME_MARKER, TEXT_SUFFIX, dump_naming_table, find_path_leftovers, find_target_problems, is_rename_table, list_tracked_text,
    order_moves, plan_moves, read_pairs_file, read_text, remove_empty_folders, rewrite_rename_target, write_naming_table, write_text,
)
from source_edit.rename_table import TABLE_SUFFIX, is_path_name, make_table_pairs, read_rename_rows
from source_edit.scoped_names import Rename as ScopedRename, collect_scoped_names, find_rename_clashes
from source_edit.serialized_rename import (DATA_ROOTS, DataMigration, MigrationResult, Rename, find_data_name_problems, is_data_path, make_field_rename,
                                           make_serialized_pattern, migrate_texts, replace_serialized_name)
from source_edit.text_readers import find_text_reader_problems
from common.cpp_text import CPP_COMMENT_PATTERN, CPP_IDENTIFIER, CPP_LITERAL_PATTERN, get_line_of, is_our_cpp
from common.reflection_schema import Schema, make_serialized_name, read_schema, rename_list_macro_enumerator
from lint.lint_rule import get_banned_new_name

TAG = "[rename-symbol]"
#: 데이터 · 설정의 글 형식 가운데 소스 이동(`move-source`)이 보지 않는 것 — 머티리얼 칸 이름 · 설정 키에 식별자가 든다.
RENAME_TEXT_SUFFIX = TEXT_SUFFIX | {".material", ".ini", ".yaml", ".yml"}
#: 새 이름이 이미 있는지 보는 코드 파일(문서는 새 이름을 미리 적을 수 있어 보지 않는다).
CLASH_SUFFIX = CPP_SUFFIX | {".xxx", ".natvis", ".txt", ".cmake"}
CMAKE_SCOPE = "cmake"
FILE_READ_WORKERS = 32
MIN_LENGTH = 6
MIN_MEMBER_LENGTH = 4
WORD = re.compile(r"[A-Za-z0-9_]+")
PLACE_LINE = re.compile(r"([^\s:]+):(\d+): (.*)", re.DOTALL)   # `파일:줄: 설명`(`serialized_rename.format_place`)
LEFTOVER_PATH = "build/rename-symbol/leftover.tsv"   # 바꾸지 않고 남긴 자리 전부(`파일:줄 · 쌍 · 까닭`)
SCRATCH_FOLDER = ".scratch"   # git 이 보지 않는 작업자 임시 폴더
BY_HAND = "손으로 고칠 파일"
GONE_FILE = "표에 적혔는데 없는 파일(옛 이름이 든 같은 이름의 파일도 없다)"
OUT_OF_SCOPE = "적힌 파일 밖에서 주인 형식과 함께 쓰는 파일"
PATH_LEFT = "옮긴 뒤 없는 경로를 적은 글"
PATH_NAME_LEFT = "옮긴 파일 · 폴더의 옛 이름을 적은 문자열"
MOVE_WARNING = "옮기기 경고"
STALE_PATH_NAME = "옛 이름이 남는 파일 · 폴더 이름(글 속 이름은 바뀐다 — 표에 경로 줄을 더한다)"
NAME_MISMATCH = "파일 이름과 주 형식 이름이 어긋난다"
SHARED_NAME = "적힌 파일 안에서 다른 형식이 선언한 같은 이름(함께 바뀐다)"
#: 화면에 찍는 줄 수 — 나머지는 `LEFTOVER_PATH` 에 있다
LISTED_REASONS = 12
LISTED_PLACES = 5
MOVES_PATH = "build/rename-symbol/moves.tsv"   # 파일마다 정한 최종 자리(`옛 · 새`)
WORD_SPLIT = re.compile(r"[A-Z]+(?![a-z])|[A-Z]?[a-z0-9]+")
ANGLE_INCLUDE = re.compile(r"#[ \t]*include[ \t]*<[^>\n]*>")   # <…> include 는 서드파티 · 시스템 헤더다(`<Jolt/Jolt.h>`, 쌍 표 이름이 든 예를 적으면 --reapply 가 이 주석을 바꾼다)
#: 바깥 라이브러리 이름공간 — 이것으로 한정한 이름(`JPH::PhysicsSystem`)은 우리 이름과 철자가 같아도 바깥 이름이다
EXTERNAL_NAMESPACES = ("JPH", "std", "ImGui", "Microsoft", "WRL", "nlohmann", "wgpu")
EXTERNAL_QUALIFIER = re.compile(r"(?<![\w:])(?:" + "|".join(EXTERNAL_NAMESPACES) + r")::(?:\w+::)*$")
THIRD_PARTY_ROOT = "ThirdParty/"   # 감싸기 CMake 만 우리 것이다 — 그 밖의 파일은 남의 코드다
#: 바깥 헤더 식별자 색인. 앞 개명(0b6c27f0b7)이 ImGui · Vulkan · WebGPU 필드(io.MousePos · srcImage · SrcAlpha 따위) 35 개를 우리 이름으로 알고 바꿨다.
EXTERNAL_HEADER_SUFFIX = {".h", ".hpp", ".hh", ".hxx", ".inl"}
EXTERNAL_INDEX_PATH = "build/rename-symbol/external-identifiers.json"
#: 색인은 선언 이름만 담는다. 헤더의 낱말을 다 담으면 매개변수 이름(pSrc · val · argIndex)도 바깥 철자로 잡혀 우리 이름의 저장소 전체 개명이 거절된다.
EXTERNAL_TOKEN = re.compile(r"[A-Za-z_]\w*|->|&&|::|\S")
EXTERNAL_DIRECTIVE = re.compile(r"^[ \t]*#(?:\\\r?\n|[^\n])*", re.M)
EXTERNAL_DEFINE = re.compile(r"#[ \t]*define[ \t]+([A-Za-z_]\w*)")
FUNCTION_QUALIFIER_TOKENS = {"const", "volatile", "noexcept", "override", "final", "mutable", "&", "&&"}
ATTRIBUTE_CALLS = {"alignas", "__declspec", "__attribute__", "DECLSPEC_ALIGN", "DECLSPEC_UUID",
                   "DECLARE_INTERFACE", "DECLARE_INTERFACE_", "DECLARE_INTERFACE_IID_"}   # `struct alignas(16) {` 의 `)` 뒤는 함수 몸통이 아니다
MACRO_CASE = re.compile(r"[A-Z][A-Z0-9_]*")   # `f() ABSL_ATTRIBUTE_LIFETIME_BOUND {` 의 한정어 매크로
TYPE_KEYWORDS = {"struct", "class", "union", "enum", "typename"}
MEMBER_ACCESS = re.compile(r"(?:\.|->)$")   # 띄어 쓰지 않는다(clang-format) — 띄우면 주석 속 문장 끝 `. ` 까지 멤버 접근으로 읽는다
SHADER_SHARED_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"(?:[^"\n]*/)?shader_shared\.h"', re.M)   # 이것을 include 하는 헤더는 셰이더와 C++ 가 같은 글을 컴파일한다
URL = re.compile(r"https?://[^\s\"'<>()\[\]`]+")   # 주석 · 문서의 주소는 바깥 철자다(`docs.vulkan.org/spec/…` 의 spec 은 지역 변수 spec 이 아니다)

# C 계열 소스의 문자열 · 문자 리터럴과 주석. 문자열 안은 기본으로 건너뛴다 — 약어 일괄 변경(1dafbae0c9)이 그 안까지 바꿔 .ogg 디코드 · 구매 응답 ·
# 머티리얼 깃발을 깨뜨렸다. 주석과 `#include "…"` 경로는 우리 이름이라 바꾼다(형식 이름 파일을 `git mv` 로 옮기면 include 가 따라가야 한다).
C_LITERAL_OR_COMMENT = re.compile(rf'(?P<include>^[ \t]*#[ \t]*include[ \t]*"[^"\n]*")|(?P<comment>{CPP_COMMENT_PATTERN})|(?:u8|[uUL])?(?:{CPP_LITERAL_PATTERN})', re.S | re.M)
#: 파이썬 토큰 가운데 건너뛸 글 — 스크립트의 문자열은 테스트 글 · 바깥 철자라, 금지 명사 이전(1692df1e3a)이
#: NamingWords 테스트 글 `hasPendingWork` 를 바꿔 자체 테스트가 늘 졌다.
PYTHON_LITERAL_TOKEN = {tokenize.STRING, tokenize.COMMENT} | ({tokenize.FSTRING_MIDDLE} if hasattr(tokenize, "FSTRING_MIDDLE") else set())


def _count_words(name: str) -> int:
    return len([part for chunk in name.strip("_").split("_") for part in WORD_SPLIT.findall(chunk)])


def _split_pair(pair: dict) -> tuple[str, str, str]:
    """(형식, 옛 이름, 새 이름). `형식.칸=새칸` · `열거형.값=새값` 꼴이 아니면 형식은 빈 글이다."""
    owner, _, old = pair.get("old", "").rpartition(".")
    new = pair.get("new", "")
    return owner, old, new.removeprefix(f"{owner}.") if owner else new


def _make_owner_rename(schema: Schema, owner: str, old: str, new: str) -> Rename | str:
    """`형식.칸` · `열거형.값` 개명이 데이터에서 바꿀 것. 못 하면 그 까닭이다. 선언을 이미 새 이름으로 고친 뒤에도 같은 결과다."""
    if CPP_IDENTIFIER.fullmatch(old) is None or CPP_IDENTIFIER.fullmatch(new) is None or old == new:
        return "식별자가 아니거나 같은 이름이다"
    if owner in schema.enums:
        if not {old, new} & set(schema.enums[owner].values):
            return f"열거형 {owner} 에 값 {old} 이 없다"
        return Rename(frozenset({owner}), {old: new}, enum=True, member=old)
    if owner not in schema.types:
        return f"{owner} 는 리플렉션 형식 · 열거형이 아니다"
    rename = make_field_rename(schema, old, new, {owner, *(name for name, reflected in schema.types.items() if owner in reflected.flattened)})   # 펼친 칸은 바깥 형식의 이름으로 적혀 있다
    return rename or f"{owner} 가 {old} 칸을 선언하지 않는다(바탕 형식의 칸이면 그 형식을 적는다. `Name =` 을 적은 칸은 데이터 이름이 그대로다)"


def _split_name_users(schema: Schema, rename: Rename, owner: str) -> tuple[set[str], set[str]]:
    """@p owner 의 칸을 물려받는 형식(자신 포함)과, 같은 이름의 칸을 따로 선언한 다른 형식."""
    if rename.enum:
        return {owner}, set()
    family = {name for name in schema.types if any(item.name == owner for item in schema.chain(name))}
    return family, {name for name, reflected in schema.types.items() if name not in family and any(item.member == rename.member for item in reflected.fields)}


def _rename_owned_in_code(path: Path, relative: str, text: str, schema: Schema, rename: Rename, owner: str, name_users: tuple[set[str], set[str]],
                          include_strings: bool, in_paths: bool) -> tuple[str, int]:
    """
    `형식.칸` · `열거형.값` 개명의 코드 · 문서. 선언 본문, `형식::칸`, 그 형식만 아는 파일(같은 이름의 칸을 가진 다른 형식을 적지 않은 C 계열),
    짝 .cpp 의 이름만 적은 자리, `paths` 아래를 고친다. (바꾼 글, 형식을 적은 파일에 남긴 자리 수).
    shortcut: C++ 를 글로 읽어 다른 파일의 `.칸` · `->칸` 은 남을 수 있다(컴파일이 잡는다). 잦으면 clangd rename 으로 바꾼다.
    """
    old = rename.member
    if old not in text:
        return text, 0
    new = rename.names[old]
    family, others = name_users
    words = set(re.findall(r"[A-Za-z_]\w*", text))
    declared = (schema.enums if rename.enum else schema.types)[owner]
    is_code = path.suffix.lower() in C_LIKE_SUFFIX
    is_exclusive = bool(words & family) and not words & others
    changed = text
    if in_paths or (is_code and is_exclusive and not rename.enum):
        changed = rename_in_text(path, relative, changed, old, new, include_strings)[0]
    elif relative == declared.path:
        # 같은 파일을 앞선 쌍이 고쳤으면 본문 자리가 밀렸다 — 지금 글에서 다시 읽는다
        current = read_schema({relative: text})
        start, end = (current.enums if rename.enum else current.types)[owner].body
        changed = changed[:start] + rename_in_text(path, relative, changed[start:end], old, new, include_strings)[0] + changed[end:]
    elif not rename.enum and relative == str(Path(declared.path).with_suffix(".cpp").as_posix()):
        changed = rename_in_text(path, relative, changed, old, new, include_strings, keep_member_access=True)[0]
        changed = re.sub(rf"\bthis->{re.escape(old)}(?![A-Za-z0-9_])", f"this->{new}", changed)
    if rename.enum:   # 열거자를 목록 매크로로 내면 몸통에 글자가 없다 — 이 파일이 정의한 목록의 열거자 칸을 고친다
        changed = rename_list_macro_enumerator(changed, declared.lists, old, new)
    changed = re.sub(rf"(?<![A-Za-z0-9_]){re.escape(owner)}(::|\.){re.escape(old)}(?![A-Za-z0-9_])", lambda match: f"{owner}{match.group(1)}{new}", changed)
    serialized = (make_serialized_name(old), make_serialized_name(new))
    if not rename.enum and is_exclusive and serialized[0] != serialized[1] and not is_data_path(relative):
        changed = replace_serialized_name(changed, *serialized, relative)[0]
    return changed, replace_word(changed, old, old)[1] if is_code and words & family else 0


def validate_pair(old: str, new: str, scope: str | None = None, allow_common_name: bool = False) -> str | None:
    """바꿀 수 없는 쌍이면 그 까닭입니다."""
    if CPP_IDENTIFIER.fullmatch(old) is None or CPP_IDENTIFIER.fullmatch(new) is None:
        return "식별자가 아니다"
    if old == new:
        return "같은 이름이다"
    if scope == CMAKE_SCOPE:
        # CMake 명령 · 키워드는 모두 소문자 한 낱말이나 대문자다 — 낙타 꼴 · 밑줄 이름만 우리 것이라 낱말 단위 치환이 안전하다
        is_ours = re.search(r"[a-z][A-Z]|_", old) is not None
        return None if is_ours else f"'{old}' 는 CMake 낱말과 겹칠 수 있는 꼴이다 — 손으로 옮긴다"
    if scope is not None:
        return f"모르는 scope '{scope}'"
    if allow_common_name:
        return None
    member = old.startswith("_")   # 멤버(`_bNot`)는 머리 `_` 가 있어 짧아도 다른 식별자와 겹치지 않는다
    is_common = len(old) < MIN_MEMBER_LENGTH if member else (len(old) < MIN_LENGTH or _count_words(old) < 2)
    if is_common:
        return f"'{old}' 는 흔한 이름이라 낱말 치환이 엉뚱한 식별자를 바꾼다 — 손으로 옮기거나 --allow-common-name"
    return None


def is_cmake_file(path: Path) -> bool:
    return path.suffix.lower() == ".cmake" or path.name == "CMakeLists.txt"


def _is_in_scope(relative: str, pair: dict) -> bool:
    if relative.startswith(THIRD_PARTY_ROOT) and not is_cmake_file(Path(relative)):
        return False
    if (list_scope := pair.get("paths")) and not is_under(relative, list_scope):
        return False
    if relative in pair.get("byHand", ()):
        return False
    return pair.get("scope") != CMAKE_SCOPE or is_cmake_file(Path(relative))


def replace_word(text: str, old: str, new: str) -> tuple[str, int]:
    if old not in text:   # 정규식 전에 거른다 — 쌍 수백 개 × 저장소 전체 파일이면 정규식만으로 몇 분이 걸린다
        return text, 0
    return re.compile(r"(?<![A-Za-z0-9_])" + re.escape(old) + r"(?![A-Za-z0-9_])").subn(new, text)


def find_literal_spans(path: Path, text: str) -> list[tuple[int, int]]:
    """C 계열 · 파이썬 글에서 건너뛸 문자열 리터럴(파이썬은 주석도)의 [시작, 끝) 구간입니다. 그 밖의 형식은 빈 목록입니다."""
    suffix = path.suffix.lower()
    if suffix in C_LIKE_SUFFIX:
        return [match.span() for match in C_LITERAL_OR_COMMENT.finditer(text) if match.group("comment") is None and match.group("include") is None]
    if suffix != ".py":
        return []
    # 줄 나눔은 tokenize 가 읽는 readline 과 같아야 한다 — splitlines 는 \x0c · \x1c ·   에서도 줄을 갈라 토큰 줄 번호와 어긋난다.
    list_line_start = [0]
    for line in io.StringIO(text).readlines():
        list_line_start.append(list_line_start[-1] + len(line))
    list_span = []
    for token in tokenize.generate_tokens(io.StringIO(text).readline):
        if token.type in PYTHON_LITERAL_TOKEN:
            list_span.append((list_line_start[token.start[0] - 1] + token.start[1], list_line_start[token.end[0] - 1] + token.end[1]))
    return list_span


def _find_marked_spans(text: str) -> list[tuple[int, int]]:
    """옛 이름을 일부러 적은 줄(`keep-old-name` 표지)의 [시작, 끝) 구간입니다."""
    if KEEP_OLD_NAME_MARKER not in text:
        return []
    list_span = []
    position = 0
    for line in text.splitlines(keepends=True):
        if KEEP_OLD_NAME_MARKER in line:
            list_span.append((position, position + len(line)))
        position += len(line)
    return list_span


def _find_span(list_span: Sequence[tuple[int, int]], position: int) -> tuple[int, int] | None:
    """차례로 늘어놓은 @p list_span 가운데 @p position 을 담은 구간."""
    index = bisect.bisect_right(list_span, (position, sys.maxsize)) - 1
    return list_span[index] if index >= 0 and list_span[index][0] <= position < list_span[index][1] else None


def _list_external_include_roots(main_root: Path) -> list[tuple[Path, Path]]:
    """
    바깥 헤더 폴더와 알림에 적을 경로의 기준 폴더 쌍 — ThirdParty/ · vcpkg 설치 include · Windows SDK(um · shared · ucrt).
    SDK 는 clang-cl 이 찾는 자리와 같은 레지스트리 · 개발자 셸 변수로 찾는다(컴파일 DB 에는 없다). ThirdParty/ 도 메인 작업 폴더 것을 본다 — 워크트리마다
    경로가 달라 캐시 열쇠가 갈리면 갈래마다 색인을 다시 만든다(3 분).
    """
    from environment_setup.toolchain_detect import find_windows_sdk_path

    installed = main_root / "build" / "vcpkg_installed"
    list_root = [(main_root / "ThirdParty", main_root)] + [(include, installed) for include in sorted(installed.glob("*/include"))]
    sdk_dir, sdk_version = find_windows_sdk_path()
    if sdk_dir:
        sdk_include = Path(sdk_dir) / "Include" / sdk_version
        list_root += [(sdk_include / part, sdk_include) for part in ("um", "shared", "ucrt")]
    return [(include, base) for include, base in list_root if include.is_dir()]


def _list_external_headers(list_root: Sequence[tuple[Path, Path]]) -> list[tuple[Path, str]]:
    """바깥 헤더 파일과 알림에 적을 경로(기준 폴더에서 본 경로)."""
    return [(path, path.relative_to(base).as_posix()) for include, base in list_root for path in sorted(include.rglob("*"))
            if path.suffix.lower() in EXTERNAL_HEADER_SUFFIX and path.is_file()]


def _hash_external_headers(list_header: Sequence[tuple[Path, str]]) -> str:
    """헤더 경로와 내용의 해시. 폴더 시각은 바로 아래 항목이 바뀔 때만 움직여서 깊은 폴더의 헤더 변경을 놓친다(헤더 4 천여 개 · 190MB 에 1 초 남짓)."""
    digest = hashlib.blake2b(digest_size=16)
    for path, header in list_header:
        digest.update(header.encode("utf-8") + b"\0" + path.read_bytes() + b"\0")
    return digest.hexdigest()


def _is_function_body_start(list_token: Sequence[str], index: int) -> bool:
    """
    `{` 앞이 `)` 면(`const` · `noexcept` · 대문자 매크로 한정어와 뒤따르는 반환 형식 `-> T` 는 건너뛴다) 함수 몸통입니다. 생성자 초기화 목록의 `:` 앞도 같이 봅니다.
    `alignas(16)` 같은 속성 괄호는 뺍니다.
    """
    def skip_qualifier_tokens(position: int) -> int:
        while position >= 0 and (list_token[position] in FUNCTION_QUALIFIER_TOKENS or MACRO_CASE.fullmatch(list_token[position])):
            position -= 1
        return position

    position = skip_qualifier_tokens(index - 1)
    if position >= 0 and list_token[position] != ")":
        arrow = position
        while arrow >= 0 and list_token[arrow] not in ("->", ";", "{", "}"):
            arrow -= 1
        if arrow >= 0 and list_token[arrow] == "->":
            position = skip_qualifier_tokens(arrow - 1)
    if position < 0 or list_token[position] != ")":
        return False
    depth = 0
    while position >= 0:
        depth += {")": 1, "(": -1}.get(list_token[position], 0)
        if depth == 0:
            break
        position -= 1
    return position <= 0 or list_token[position - 1] not in ATTRIBUTE_CALLS


def _is_parameter_name(list_token: Sequence[str], index: int) -> bool:
    """괄호 안 식별자가 매개변수 이름(`const T* pSrc,` 의 pSrc)인지 봅니다. 형식 이름, 매크로 인자(`FOO(A, B)`), 함수 포인터 선언자(`(*Name)(`)는 아닙니다."""
    after = list_token[index + 1] if index + 1 < len(list_token) else ""
    if after not in (",", ")", "[", "="):
        return False
    if after == ")" and index + 2 < len(list_token) and list_token[index + 2] == "(":
        return False
    before = list_token[index - 1] if index else ""
    return before in ("*", "&", "&&", ">") or (CPP_IDENTIFIER.fullmatch(before) is not None and before not in TYPE_KEYWORDS)


def collect_external_declaration_names(text: str) -> set[str]:
    """
    주석 · 문자열을 지운 바깥 헤더 글에서 선언 이름(형식 · 함수 · 필드 · 열거자 · 전역 · 매크로)을 모읍니다. 함수 몸통 안의 지역 이름과 매개변수 이름은 뺍니다.
    shortcut: 토큰 꼴로 가리는 어림이라 `#if` 갈래마다 몸통을 따로 연 헤더는 그 뒤 이름을 덜 담는다, 놓친 바깥 이름이 개명에 걸리면 libclang 선언 순회로 바꾼다.
    """
    names = {match.group(1) for match in map(EXTERNAL_DEFINE.match, EXTERNAL_DIRECTIVE.findall(text)) if match}   # 매크로는 이름만 담는다. 몸통과 인자는 선언이 아니다
    list_token = EXTERNAL_TOKEN.findall(EXTERNAL_DIRECTIVE.sub(" ", text))
    body_depth = paren_depth = 0
    in_parens: set[str] = set()   # 이 선언의 괄호 안 이름. 매개변수는 SAL · decltype 괄호(`strlen(pSrc)`)에서 다시 쓰여 선언이 끝날 때 함께 뺀다
    parameters: set[str] = set()
    in_initializer = False   # 생성자 초기화 목록(`) : m_data{ cnt, val } {`) — 괄호 · 중괄호 인자를 건너뛰고 몸통까지 간다
    for index, token in enumerate(list_token):
        if body_depth:
            body_depth += {"{": 1, "}": -1}.get(token, 0)
        elif in_initializer:
            if token == "{":
                body_depth = 1
                in_initializer = CPP_IDENTIFIER.fullmatch(list_token[index - 1]) is not None or list_token[index - 1] == ">"   # `name{` 는 멤버 초기화, `}{` · `){` 는 몸통
            in_initializer = in_initializer and token != ";"
        elif token == ":" and paren_depth == 0 and _is_function_body_start(list_token, index):
            names |= in_parens - parameters
            in_parens.clear()
            parameters.clear()
            in_initializer = True
        elif token in ("{", "}", ";"):
            names |= in_parens - parameters
            in_parens.clear()
            parameters.clear()
            paren_depth = 0   # 지운 전처리 줄이 괄호 짝을 깨도 다음 선언부터 다시 읽는다
            body_depth = 1 if token == "{" and _is_function_body_start(list_token, index) else 0
        elif token == "(":
            paren_depth += 1
        elif token == ")":
            paren_depth = max(0, paren_depth - 1)
        elif not CPP_IDENTIFIER.fullmatch(token):
            continue
        elif paren_depth == 0:
            names.add(token)
        elif _is_parameter_name(list_token, index):
            parameters.add(token)
        else:
            in_parens.add(token)
    return names | (in_parens - parameters)


def _make_external_index(list_header: Sequence[tuple[Path, str]]) -> dict[str, str]:
    """바깥 헤더의 선언 이름(`collect_external_declaration_names`) → 처음 나온 헤더(기준 폴더에서 본 경로)."""
    index: dict[str, str] = {}
    for path, header in list_header:
        text = C_LITERAL_OR_COMMENT.sub(" ", path.read_text(encoding="utf-8", errors="replace"))
        for word in collect_external_declaration_names(text):
            index.setdefault(word, header)
    return index


def _load_external_index(main_root: Path) -> dict[str, str]:
    """바깥 식별자 색인. 메인 작업 폴더의 build/ 에 캐시하고, 헤더 폴더 목록이나 헤더 내용이 바뀌면 다시 만든다."""
    list_root = _list_external_include_roots(main_root)
    list_header = _list_external_headers(list_root)
    # 색인에 담는 이름을 정하는 코드(이 파일과 import 닫힘)의 해시가 열쇠에 든다 — 뽑는 코드를 고치면 옛 색인을 버린다(손으로 올리는 판 번호를 두지 않는다).
    key = [compute_version([__file__]), [include.as_posix() for include, _ in list_root], _hash_external_headers(list_header)]
    cache = main_root / EXTERNAL_INDEX_PATH
    try:
        saved = json.loads(cache.read_text(encoding="utf-8"))
        if saved.get("key") == key:
            return saved["index"]
    except (OSError, ValueError, AttributeError):
        pass
    output.detail(f"{TAG} 바깥 헤더 식별자 색인을 만든다: " + (", ".join(include.as_posix() for include, _ in list_root) or "바깥 헤더 폴더 없음"))
    index = _make_external_index(list_header)
    cache.parent.mkdir(parents=True, exist_ok=True)
    cache.write_text(json.dumps({"key": key, "index": index}), encoding="utf-8")
    return index


@dataclass(frozen=True)
class WordRename:
    """한 파일에 적용할 낱말 하나의 개명. 쌍마다 파일을 다시 훑지 않고 한 번에 바꾼다 — A → B 와 B → C 가 한 표에 있어도 A 가 C 가 되지 않는다."""

    new: str
    keep_member_access: bool = False   # 옛 이름이 바깥 헤더 철자면 멤버 접근 자리(`.x` · `->x`)는 바깥 형식의 필드라 둔다
    rename_data_name: bool = False     # `PROPERTY( Name = "옛" )` — 데이터의 그 낱말도 함께 바뀌는 저장소 전체 개명이면 선언의 글도 바꾼다


class KeptName(NamedTuple):
    """낱말은 같은데 바꾸지 않은 자리."""

    old: str
    line: int
    reason: str
    literal: str = ""   # 문자열 안이면 그 문자열의 글


STRING_CALL = "문자열로 부르는 이름"   # 글 전체가 그 이름이다(`ReflectedMethod{ "readRow" }`) — 컴파일은 되고 부르는 때에 진다
STRING_WORD = "문자열 속 낱말"
DATA_STRING = "데이터의 같은 글만 바뀌는 문자열(--include-strings 로 함께 바꾼다)"   # 코드는 옛 이름, 데이터는 새 이름을 찾아 실행 중에만 드러난다
LITERAL_BODY = re.compile(r"\w*(?P<quote>\"{3}|'{3}|[\"'])(?P<body>.*)(?P=quote)", re.S)
#: 화면에도 자리를 찍는 까닭 — 사람이 정하거나 고쳐야 한다
LISTED_REASON = frozenset({STRING_CALL, DATA_STRING, BY_HAND, GONE_FILE, OUT_OF_SCOPE, SHARED_NAME, PATH_LEFT, PATH_NAME_LEFT, MOVE_WARNING, STALE_PATH_NAME, NAME_MISMATCH})
DATA_NAME_ARGUMENT = re.compile(r"\b(?:Name|Alias)\s*=\s*\"$")


def rename_words_in_text(path: Path, relative: str, text: str, map_rename: Mapping[str, WordRename], include_strings: bool) -> tuple[str, list[KeptName]]:
    """
    @p text 의 낱말 @p map_rename 을 낱말 경계로 한 번에 바꾼다. 표지 줄은 지키고, C 계열 · 파이썬은 문자열 안을 건너뛴다(@p include_strings 면 바꾼다).
    금지 이름 표 · 이름 기준선은 `rewrite_rename_target` 이 따로 다룬다.
    """
    list_old = [old for old in map_rename if old in text]
    if not list_old:
        return text, []
    pattern = re.compile(r"(?<![A-Za-z0-9_])(?:" + "|".join(map(re.escape, list_old)) + r")(?![A-Za-z0-9_])")
    if is_rename_table(relative):
        return rewrite_rename_target(relative, text, lambda part: pattern.sub(lambda match: map_rename[match.group()].new, part)), []
    list_marked = _find_marked_spans(text)
    list_external = sorted(match.span() for match in (*URL.finditer(text), *ANGLE_INCLUDE.finditer(text)))
    list_literal = [] if include_strings else sorted(find_literal_spans(path, text))
    list_kept: list[KeptName] = []

    def find_keep_reason(match: re.Match[str]) -> str | None:
        start, rename = match.start(), map_rename[match.group()]
        if _find_span(list_marked, start) is not None:
            return "표지 줄(keep-old-name)"
        if _find_span(list_external, start) is not None:
            return "주소 · <…> include"
        if EXTERNAL_QUALIFIER.search(text, max(0, start - 80), start):
            return "바깥 이름공간"
        if rename.keep_member_access and MEMBER_ACCESS.search(text, max(0, start - 8), start):
            return "바깥 형식의 멤버일 수 있는 자리"
        if (literal := _find_span(list_literal, start)) is not None:
            if rename.rename_data_name and text[match.end():match.end() + 1] == '"' and DATA_NAME_ARGUMENT.search(text, max(0, start - 40), start):
                return None
            return STRING_CALL if re.fullmatch(r"[\"'](?:[\w.]*(?:\.|::))?" + re.escape(match.group()) + r"[\"']", text[slice(*literal)]) else STRING_WORD
        if text.startswith("/", match.end()):   # 경로의 폴더 낱말(`FooPanel/FooPanel.h`) — 이 도구는 폴더를 옮기지 않으니 바꾸면 include 가 깨진다
            return "경로의 폴더 이름"
        return None

    def replace(match: re.Match[str]) -> str:
        reason = find_keep_reason(match)
        if reason is None:
            return map_rename[match.group()].new
        body = LITERAL_BODY.fullmatch(text[slice(*_find_span(list_literal, match.start()))]) if reason in (STRING_CALL, STRING_WORD) else None
        list_kept.append(KeptName(match.group(), get_line_of(text, match.start()), reason, body.group("body") if body else ""))
        return match.group()

    return pattern.sub(replace, text), list_kept


def rename_in_text(path: Path, relative: str, text: str, old: str, new: str, include_strings: bool, keep_member_access: bool = False) -> tuple[str, int]:
    """이름 하나만 바꾼다(`rename_words_in_text`). 반환은 (바꾼 글, 문자열 안이라 건너뛴 수)."""
    changed, list_kept = rename_words_in_text(path, relative, text, {old: WordRename(new, keep_member_access)}, include_strings)
    return changed, sum(kept.reason in (STRING_CALL, STRING_WORD) for kept in list_kept)


def _find_shader_code_lines(path: Path, text: str, old: str) -> list[int]:
    """
    셰이더(.hlsl · .hlsli)의 주석 · 문자열 · 표지 줄 밖에서 @p old 가 나오는 줄 번호입니다. C++ 와 함께 컴파일하는 글(shared 의 `.h` 와 shader_shared.h 를 include 하는 `.hlsli`)은
    C++ 와 같은 이름 공간이라 빈 목록입니다. 1c98cada06 의 일괄 개명이 GPU 버퍼 원소를 읽는 셰이더 함수까지 C++ 의 XML 읽기 이름으로 바꿨다.
    """
    if path.suffix.lower() not in SHADER_SOURCE_EXTENSIONS or old not in text or SHADER_SHARED_INCLUDE.search(text):
        return []
    list_skip = sorted([match.span() for match in C_LITERAL_OR_COMMENT.finditer(text)] + _find_marked_spans(text))
    return sorted({get_line_of(text, match.start()) for match in re.finditer(r"(?<![A-Za-z0-9_])" + re.escape(old) + r"(?![A-Za-z0-9_])", text)
                   if _find_span(list_skip, match.start()) is None})


def _find_files_named(list_file: Iterable[str], stem: str) -> list[str]:
    """파일 줄기가 @p stem 인 코드 뿌리(`CODE_ROOTS`) 파일(형식 이름 = 파일 이름) — 테스트 파일 `Test<stem>.cpp` 와 모듈 매니페스트 `<stem>.module.json`(파일 이름이 모듈 이름과 같아야 한다 — 키트의 이름은 폴더가 정한다)도."""
    def is_named(name: str) -> bool:
        return name.rpartition(".")[0] in (stem, f"Test{stem}") or name == f"{stem}{MANIFEST_SUFFIX}"

    return [path for path in list_file if stem in path and path.startswith(CODE_ROOTS) and is_named(path.rsplit("/", 1)[-1])]


def format_changed(root: Path, list_path: list[Path]) -> int:
    """이름 길이가 바뀌면 clang-format 의 정렬 칸이 어긋난다 — 바꾼 C++ 파일만 다시 포맷한다."""
    from lint.lint import filter_cpp_format_targets, run_clang_format_batch

    list_cpp = filter_cpp_format_targets([path for path in list_path if path.suffix.lower() in CPP_SUFFIX], root)
    return run_clang_format_batch(list_cpp, cwd=root) if list_cpp else ExitCode.PASSED


class _Workspace:
    """
    메모리에서 고치는 저장소 글과, 개명에 나오는 낱말이 든 파일의 색인. 열쇠는 원래 경로다 — 파일은 맨 끝에 옮기므로 좁힌 쌍의 `paths` 가 끝까지 맞고,
    앞 단계가 옮긴 파일을 뒤 단계가 놓치지 않는다.
    """

    def __init__(self, map_text: dict[str, str], set_word: set[str]) -> None:
        self.map_text = map_text
        self.map_original = dict(map_text)
        self.map_target: dict[str, str] = {}   # 원래 경로 → 옮길 경로
        self.map_moved_text: dict[str, str] = {}   # 옮긴 경로만 고친 글
        self._set_word = set_word
        self.map_word_file: dict[str, set[str]] = {}
        for relative, text in map_text.items():
            self._index(relative, text)

    def _index(self, relative: str, text: str) -> None:
        for word in self._set_word.intersection(WORD.findall(text)):
            self.map_word_file.setdefault(word, set()).add(relative)

    def list_files_with(self, word: str) -> list[str]:
        """@p word 가 낱말로 든 파일. 고친 파일이 이미 잃은 낱말도 남아 있을 수 있다(부르는 쪽이 글에서 다시 찾는다)."""
        return sorted(self.map_word_file.get(word, ()))

    def add(self, relative: str, text: str) -> None:
        """훑는 뿌리 밖의 글을 더한다(이미 있으면 그대로다)."""
        self.map_text.setdefault(relative, text)
        self.map_original.setdefault(relative, text)

    def write_moved(self, map_moved_text: Mapping[str, str]) -> None:
        for relative, text in map_moved_text.items():
            self.write(relative, text)
        self.map_moved_text = dict(map_moved_text)

    def has_declared_word(self, relative: str, word: str) -> bool:
        """@p word 가 글에 있는가. 옮긴 경로가 넣은 것(`#include "B/New.h"`)은 이름이 이미 쓰인다는 뜻이 아니라서 뺀다."""
        def count(text: str) -> int:
            return replace_word(text, word, word)[1]

        return count(self.map_text[relative]) > (count(self.map_moved_text[relative]) - count(self.map_original[relative]) if relative in self.map_moved_text else 0)

    def write(self, relative: str, text: str) -> bool:
        if self.map_text[relative] == text:
            return False
        self.map_text[relative] = text
        self._index(relative, text)
        return True

    def list_changed(self) -> list[str]:
        return [relative for relative in sorted(self.map_text) if self.map_text[relative] != self.map_original[relative] or relative in self.map_target]


def _list_pair_words(list_pair: Sequence[dict]) -> set[str]:
    set_word: set[str] = set()
    for pair in list_pair:
        _, old, new = _split_pair(pair)
        set_word.update((old, new, make_serialized_name(old), *pair.get("owners", ())))
    return set_word


def _split_phases(list_pair: Sequence[dict]) -> list[tuple[str, list[dict]]]:
    """
    한 번에 적용하는 차례 — `형식.칸`, 파일을 좁힌 쌍, 저장소 전체. 좁은 것이 먼저라야 넓은 쌍이 그 자리를 먼저 바꾸지 않고, 단계마다 스키마를 다시 읽어야
    같은 옛 이름의 쌍 여럿이 저마다 제 형식의 데이터를 옮긴다.
    """
    map_phase: dict[str, list[dict]] = {"형식.칸": [], "파일을 좁힌 쌍": [], "저장소 전체": []}
    for pair in list_pair:
        map_phase["형식.칸" if _split_pair(pair)[0] else "파일을 좁힌 쌍" if pair.get("paths") else "저장소 전체"].append(pair)
    return [(name, pairs) for name, pairs in map_phase.items() if pairs]


def _find_chain_problems(list_pair: Sequence[dict]) -> list[str]:
    """앞 단계의 새 이름이 뒤 단계의 옛 이름이면 두 번 바뀐다."""
    set_whole = {pair["old"] for pair in list_pair if not pair.get("paths") and not pair.get("handOnly")}
    return [f"{_describe_pair(pair)}: 새 이름을 저장소 전체 쌍이 다시 바꾼다 — 두 줄 가운데 하나의 새 이름을 바꾼다" for pair in list_pair
            if (pair.get("paths") or _split_pair(pair)[0]) and _split_pair(pair)[2] in set_whole]


def _describe_pair(pair: dict) -> str:
    """알림 줄의 머리 — 표에서 온 쌍은 `표:줄` 로 시작해 편집기에서 바로 연다."""
    return (f"{pair['table']}: " if "table" in pair else "") + f"{pair['old']} → {pair['new']}"


def _validate_pairs(root: Path, workspace: _Workspace, list_pair: Sequence[dict], options: argparse.Namespace, external: dict[str, str],
                    schema: Schema) -> tuple[list[str], dict[int, Rename]]:
    """쌍마다 안전 규칙을 본다. (거절 줄, 쌍의 자리 → 데이터 이전). 리플렉션 칸 · 열거형 값의 개명만 이전이 있다."""
    list_problem: list[str] = []
    banned: dict[str, str] = require_table(root / BANNED_NAMES_PATH)["_bannedNames"]
    set_old = {pair["old"] for pair in list_pair}
    plans: dict[int, Rename] = {}

    def refuse(pair: dict, reason: str) -> None:
        list_problem.append(f"{_describe_pair(pair)}: {reason}")

    for index, pair in enumerate(list_pair):
        old, new = pair["old"], pair["new"]
        # 새 이름이 금지된 옛 이름이면 바꾼 즉시 린트가 막는다. 그 줄이 old 를 가리키면 되돌리기라 받고, 그 줄은 _update_banned_names 가 지운다(새 방향이 정본).
        if not options.reapply and new in banned and get_banned_new_name(banned[new]) != old:
            refuse(pair, f"새 이름이 금지 이름 표 {BANNED_NAMES_PATH} 의 옛 이름이다({new}: {banned[new]})")
        # 저장소 전체 개명은 바깥 필드 · 함수를 부르는 자리까지 바꾼다. paths 범위(지역 이름)와 --reapply 는 멤버 접근 자리만 두고 바꾼다.
        header = external.get(old)
        if header is not None and not pair.get("paths") and pair.get("scope") is None and not options.reapply and pair.get("externalName") is not True:
            refuse(pair, f"바깥 헤더 {header} 에 같은 철자의 식별자가 있다 — 바깥 형식의 필드 · 함수를 쓰는 자리까지 바뀐다. "
                         "paths 로 좁히면 멤버 접근(.x · ->x) 자리는 두고 바꾸고, 우리 이름뿐임을 확인했으면 쌍 표에 \"externalName\": true")
        owner, bare_old, bare_new = _split_pair(pair)
        allow_existing = options.reapply or options.force or pair.get("allowExisting") is True
        if owner:   # 한 형식의 칸 · 열거형 값 — 흔한 이름도 받고, 셰이더 · 저장소 전체의 새 이름 겹침은 보지 않는다
            planned = _make_owner_rename(schema, owner, bare_old, bare_new) if pair.get("scope") is None else "scope 와 함께 쓸 수 없다"
            if isinstance(planned, str):
                refuse(pair, planned)
                continue
            plans[index] = planned
            taken = schema.enums[owner].values if planned.enum else [item.member for reflected in schema.chain(owner) for item in reflected.fields]
            if bare_new in taken and not allow_existing:
                refuse(pair, f"{owner} 에 '{bare_new}' 이 이미 있다")
            continue
        # paths 범위는 좁혀서, 표의 줄은 사람이 쓰는 곳을 보고 정해서 흔한 이름도 받는다
        reason = validate_pair(old, new, pair.get("scope"), options.allow_common_name or bool(pair.get("paths")))
        if reason is not None:
            refuse(pair, reason)
            continue
        if pair.get("scope") is None:
            # paths 범위면 그 아래에서 선언한 형식의 칸만 대상이다 — 다른 형식의 같은 이름 칸(`_stamp`)은 데이터에서 그대로 둔다
            owners = {name for name, reflected in schema.types.items() if _is_in_scope(reflected.path, pair)} if pair.get("paths") else None
            if (owners is None or owners) and (rename := make_field_rename(schema, old, new, owners)) is not None:
                plans[index] = rename
            if not (options.include_shader_code or pair.get("shaders") is True):
                list_shader = [f"{relative}:{line}" for relative in workspace.list_files_with(old) if _is_in_scope(relative, pair)
                               for line in _find_shader_code_lines(Path(relative), workspace.map_text[relative], old)]
                if list_shader:
                    refuse(pair, "셰이더 코드가 같은 철자를 따로 쓴다: " + ", ".join(list_shader[:10]) + (" …" if len(list_shader) > 10 else "")
                           + ". 뜻이 다르면 셰이더 이름을 먼저 다른 이름으로 바꾸고, 같은 이름이면 --include-shader-code(쌍 표는 \"shaders\": true)")
        if allow_existing or pair.get("scopeClash") or pair.get("scope") == CMAKE_SCOPE or (new in set_old and not pair.get("paths")):   # 비우는 이름을 이어받는 것은 겹침이 아니다
            continue
        list_clash = [relative for relative in workspace.list_files_with(new) if Path(relative).suffix.lower() in CLASH_SUFFIX and _is_in_scope(relative, pair)
                      and workspace.has_declared_word(relative, new)]
        if list_clash:
            refuse(pair, f"'{new}' 이 이미 쓰인다: " + ", ".join(list_clash[:5]) + " — 겹치는 이름이면 다른 이름을, 일부러 합치는 것이면 --force(쌍 표는 \"allowExisting\": true)")
    return list_problem, plans


def _collect_names_job(root: Path, relative: str) -> list[tuple[str, tuple]]:
    return [(relative, collect_scoped_names((root / relative).read_bytes().decode("utf-8", "replace")))]


def _inspect_declarations(root: Path, list_file: Sequence[str], list_pair: Sequence[dict]) -> tuple[list[str], list[tuple[str, str, str]]]:
    """
    표의 쌍을 선언과 견준다 — (한 형식(기반 포함) · 한 함수의 두 이름을 하나로 합치는 자리, 적힌 파일 안에서 주인이 아닌 형식이 선언해 함께 바뀌는 같은 이름).
    다른 형식이 새 이름을 이미 쓰는 것은 겹침이 아니다.
    """
    list_checked = [pair for pair in list_pair if pair.get("scopeClash") and not pair.get("handOnly") and not _split_pair(pair)[0]]
    if not list_checked:
        return [], []
    list_code = [relative for relative in list_file if is_our_cpp(relative)]
    map_file = dict(flat_map_in_interpreters(functools.partial(_collect_names_job, root), list_code))
    list_rename = []
    list_shared: list[tuple[str, str, str]] = []
    for pair in list_checked:
        set_path = frozenset(relative for relative in list_code if _is_in_scope(relative, pair)) if pair.get("paths") or pair.get("byHand") else None
        list_rename.append(ScopedRename(pair["old"], pair["new"], set_path))
        if pair.get("paths") and (owners := pair.get("owners")):
            list_shared += [(f"{relative}:{item.line}", _describe_pair(pair), SHARED_NAME) for relative in sorted(set_path or ()) for item in map_file[relative][0]
                            if item.name == pair["old"] and item.category in ("function", "member") and item.owner not in owners]
    map_table = {(pair["old"], pair["new"]): pair["table"] for pair in list_checked}
    return [f"{map_table[old, new]}: {old} → {new}: {why}" for old, new, why in find_rename_clashes(map_file, list_rename) if (old, new) in map_table], list_shared


def _migrate_data(workspace: _Workspace, schema: Schema, list_rename: Sequence[Rename], map_bind: dict[str, str]) -> MigrationResult:
    """리플렉션 이름의 개명을 데이터 문서에 형식 정보로 적용한다. 낱말 치환 전의 글을 본다."""
    if not list_rename:
        return MigrationResult()
    data_migration = DataMigration(schema, {relative: text for relative, text in workspace.map_text.items() if relative.startswith(CODE_ROOTS)}, workspace.map_text, map_bind)
    return migrate_texts(data_migration, {relative: text for relative, text in workspace.map_text.items() if is_data_path(relative) and not is_rename_table(relative)}, list_rename)


def _read_code_schema(map_relative: dict[str, str]) -> Schema:
    """코드 뿌리의 선언에서 스키마를 읽는다. 셰이더와 함께 읽는 목록 파일은 목록 매크로로 낸 열거자를 펴는 데만 쓴다."""
    return read_schema({relative: text for relative, text in map_relative.items() if relative.startswith(CODE_ROOTS)},
                       {relative: text for relative, text in map_relative.items() if is_shader_source(relative)})


def _find_new_data_problems(map_before: dict[str, str], map_after: dict[str, str]) -> list[str]:
    """이 개명 뒤 읽는 곳이 없는 데이터 이름 · 어긋난 글 이름(`text_readers`) 가운데 전에는 없던 것. 글의 열쇠는 저장소 기준 경로다."""
    def find_problems(map_text: dict[str, str]) -> list[str]:
        schema = _read_code_schema(map_text)
        return find_data_name_problems(schema, map_text) + find_text_reader_problems(schema, map_text)

    list_problem = find_problems(map_after)
    set_before = set(find_problems(map_before)) if list_problem else set()
    return [problem for problem in list_problem if problem not in set_before]


def _find_pair_shape_problem(list_pair: object) -> str | None:
    """쌍 표가 `[{"old": 글, "new": 글, …}, …]` 모양이 아니면 그 까닭입니다."""
    if not isinstance(list_pair, list):
        return "쌍 표가 목록이 아니다"
    for index, pair in enumerate(list_pair):
        if not isinstance(pair, dict) or not isinstance(pair.get("old"), str) or not isinstance(pair.get("new"), str):
            return f"{index} 번째 쌍에 글 old · new 가 없다"
        if not isinstance(pair.get("why", ""), str) or not isinstance(pair.get("paths", []), list):
            return f"{index} 번째 쌍의 why 는 글, paths 는 목록이어야 한다"
    return None


def _apply_plan(root: Path, workspace: _Workspace, list_move: Sequence[tuple[str, str]], list_changed: Sequence[str]) -> int:
    """계획을 디스크에 옮긴다(파일 옮기기 → 글 쓰기 → 금지 이름 표). 중간에 실패하면 옮긴 파일을 거꾸로 되돌리고 바꾼 글을 원래대로 쓴다."""
    list_moved: list[tuple[str, str]] = []
    try:
        for source, target in list_move:
            move_tracked_file(root, str(root / source), str(root / target))
            list_moved.append((source, target))
        remove_empty_folders(root, [source for source, _ in list_moved])
        for relative in list_changed:
            if relative == BANNED_NAMES_PATH:
                write_naming_table(root / relative, json.loads(workspace.map_text[relative]))
            else:
                write_text(root / workspace.map_target.get(relative, relative), workspace.map_text[relative])
    except (OSError, RuntimeError, ValueError) as error:
        output.problem(Problem(f"적용 중 실패해 되돌린다: {error}"))
        for source, target in reversed(list_moved):
            move_tracked_file(root, str(root / target), str(root / source))
        for relative in list_changed:
            write_text(root / relative, workspace.map_original[relative])
        return ExitCode.FAILURE
    return ExitCode.PASSED


def _read_texts(list_file: Sequence[Path]) -> dict[Path, str]:
    """저장소 글을 스레드로 읽는다 — 디스크 캐시가 식은 채 차례로 열면 파일 1 만여 개에 100 초가 넘는다(백신 검사를 기다린다)."""
    return dict(zip(list_file, map_in_threads(read_text, list_file, FILE_READ_WORKERS)))


class _PhaseResult(NamedTuple):
    list_problem: list[str]
    list_leftover: list[tuple[str, str, str]]   # (`파일:줄` · 파일, 쌍, 까닭)


def _apply_owner_pairs(workspace: _Workspace, list_pair: Sequence[dict], plans: dict[int, Rename], schema: Schema, options: argparse.Namespace) -> Iterator[tuple[str, str, str]]:
    """`형식.칸` · `열거형.값` 쌍의 코드 · 문서. 데이터는 `_migrate_data` 가 옮겼다. `paths` 는 코드를 더 넓게 고칠 곳이다. 남긴 자리를 내준다."""
    for index, pair in enumerate(list_pair):
        owner, old, _ = _split_pair(pair)
        name_users = _split_name_users(schema, plans[index], owner)
        for relative in workspace.list_files_with(old):
            if is_data_path(relative) or is_rename_table(relative) or relative.startswith(THIRD_PARTY_ROOT):
                continue
            in_paths = bool(pair.get("paths")) and _is_in_scope(relative, pair)
            changed, remaining = _rename_owned_in_code(Path(relative), relative, workspace.map_text[relative], schema, plans[index], owner, name_users, options.include_strings, in_paths)
            workspace.write(relative, changed)
            if remaining:
                yield relative, _describe_pair(pair), f"{owner} 도 적은 파일의 같은 철자 {remaining} 곳(컴파일이 확인한다)"


def _is_changed_in_data(workspace: _Workspace, old: str, literal: str) -> bool:
    """코드에 남긴 문자열 @p literal 의 @p old 가 든 토막(이스케이프 · 안쪽 따옴표로 나눈 글, 점으로 이은 이름 `Editor.<old>`)이 데이터에서는 바뀌었는가."""
    list_token = [token for token in re.split(r"\\.|[\"'\n]", literal) if token] + [token for token in re.findall(r"[\w.]+", literal) if "." in token.strip(".")]
    list_data = [relative for relative in workspace.list_files_with(old) if relative.startswith(DATA_ROOTS) and Path(relative).suffix.lower() not in C_LIKE_SUFFIX]
    return any(replace_word(workspace.map_original[relative], token, token)[1] > replace_word(workspace.map_text[relative], token, token)[1]
               for token in list_token if old in WORD.findall(token) for relative in list_data)


def _apply_word_pairs(workspace: _Workspace, list_pair: Sequence[dict], plans: dict[int, Rename], options: argparse.Namespace, external: dict[str, str]) -> _PhaseResult:
    """낱말로 바꾸는 쌍들을 파일마다 한 번에 적용한다."""
    result = _PhaseResult([], [])
    map_file_rename: dict[str, dict[str, WordRename]] = {}
    map_pair: dict[tuple[str, str], dict] = {}
    for index, pair in enumerate(list_pair):
        old, new = pair["old"], pair["new"]
        for relative in workspace.list_files_with(old):
            # 리플렉션 칸의 데이터는 형식을 아는 `_migrate_data` 가 옮겼다
            if not _is_in_scope(relative, pair) or (index in plans and is_data_path(relative) and not is_rename_table(relative)):
                continue
            keep_member_access = old in external and pair.get("externalName") is not True and Path(relative).suffix.lower() in C_LIKE_SUFFIX
            taken = map_file_rename.setdefault(relative, {}).setdefault(old, WordRename(new, keep_member_access, rename_data_name=not pair.get("paths")))
            if taken.new != new:
                result.list_problem.append(f"{_describe_pair(pair)}: 같은 파일의 같은 이름을 {_describe_pair(map_pair[relative, old])} 이 먼저 바꾼다 — {relative}")
            map_pair.setdefault((relative, old), pair)
    list_file_kept: list[tuple[str, KeptName]] = []
    for relative, map_rename in map_file_rename.items():
        changed, list_kept = rename_words_in_text(Path(relative), relative, workspace.map_text[relative], map_rename, options.include_strings)
        workspace.write(relative, changed)
        list_file_kept += [(relative, kept) for kept in list_kept]
    map_stale: dict[tuple[str, str], bool] = {}
    for relative, kept in list_file_kept:
        if kept.literal and (key := (kept.old, kept.literal)) not in map_stale:
            map_stale[key] = _is_changed_in_data(workspace, *key)
        reason = DATA_STRING if map_stale.get((kept.old, kept.literal)) else kept.reason
        result.list_leftover.append((f"{relative}:{kept.line}", _describe_pair(map_pair[relative, kept.old]), reason))
    for index, rename in plans.items():   # 직렬화 이름은 코드 문자열 · 문서에도 산다 — 흔한 이름은 대상 형식을 적은 파일만 바꾼다
        pair = list_pair[index]
        serialized = (make_serialized_name(pair["old"]), make_serialized_name(pair["new"]))
        if serialized[0] == serialized[1]:
            continue
        is_distinctive = len(serialized[0]) >= MIN_LENGTH and _count_words(serialized[0]) >= 2
        for relative in workspace.list_files_with(serialized[0]):
            if not _is_in_scope(relative, pair) or (is_data_path(relative) and not is_rename_table(relative)):
                continue
            text = workspace.map_text[relative]
            if is_distinctive or any(name in text for name in rename.targets):
                workspace.write(relative, rewrite_rename_target(relative, text, lambda part, relative=relative, serialized=serialized: replace_serialized_name(part, *serialized, relative)[0]))
            elif match := make_serialized_pattern(serialized[0]).search(text):
                result.list_leftover.append((f"{relative}:{get_line_of(text, match.start())}", _describe_pair(pair), f"직렬화 이름 '{serialized[0]}' 과 같은 철자"))
    return result


def _make_path_pairs(list_pair: Sequence[dict]) -> tuple[list[dict], list[tuple[str, str]], list[str]]:
    """경로 줄을 (저장소 기준 전체 경로 쌍, 에셋 id 쌍, 거절 줄)로. 새 이름에 `/` 가 없으면 같은 폴더에서 이름만 바꾼다."""
    list_path_pair: list[dict] = []
    list_asset_pair: list[tuple[str, str]] = []
    list_problem: list[str] = []
    for pair in list_pair:
        old, new = (pair[key].replace("\\", "/") for key in ("old", "new"))
        old = old.strip("/")
        folder = old.rpartition("/")[0]
        new = new.strip("/") if "/" in new or not folder else f"{folder}/{new}"
        is_asset = old.startswith(f"{CONTENT_FOLDER}/")
        if not new or old == new or any(part in ("", ".", "..") for part in f"{old}/{new}".split("/")) or ":" in new:
            list_problem.append(f"{_describe_pair(pair)}: 저장소 기준의 서로 다른 두 경로가 아니다")
        elif is_asset != new.startswith(f"{CONTENT_FOLDER}/"):
            list_problem.append(f"{_describe_pair(pair)}: 에셋(`{CONTENT_FOLDER}/`)과 소스는 서로의 자리로 옮기지 않는다")
        elif is_asset:
            try:
                list_asset_pair.append((to_asset_id(old), to_asset_id(new)))
            except ValueError as problem:
                list_problem.append(f"{_describe_pair(pair)}: {problem}")
        elif any(taken["old"] == old and taken["new"] != new for taken in list_path_pair):
            list_problem.append(f"{_describe_pair(pair)}: 같은 경로를 다른 줄이 다른 자리로 옮긴다")
        else:
            list_path_pair.append({**pair, "old": old, "new": new})
    return list_path_pair, list_asset_pair, list_problem


class _Moves(NamedTuple):
    list_problem: list[str]
    list_leftover: list[tuple[str, str, str]]
    map_listed: dict[str, str]                     # 경로 줄이 옮기는 파일의 옛 → 최종 자리
    list_folder_prefix: list[tuple[str, str]]      # 경로 줄이 옮기는 폴더(`옛/`, `새/`) — 긴 것 먼저
    list_tracked: list[str]


def _plan_moves(root: Path, workspace: _Workspace, list_word_pair: Sequence[dict], list_path_pair: Sequence[dict]) -> _Moves:
    """
    파일마다 최종 자리를 하나로 정해 `workspace.map_target` 에 적는다. 형식 이름이 바꾸는 파일, 파일 줄, 폴더 줄이 겹쳐도 디스크에서는 한 번만 옮긴다.
    형식 쌍을 먼저 적용한 뒤 경로를 옮기면 표의 옛 경로가 이미 없고, 거꾸로 하면 새 경로 속 이름이 겹침 검사에 걸린다.
    """
    map_row = {pair["old"]: pair for pair in list_path_pair}
    list_whole_pair = [pair for pair in list_word_pair if pair.get("scope") is None and not pair.get("paths") and not pair.get("handOnly") and not _split_pair(pair)[0]]
    set_whole_old = {pair["old"] for pair in list_whole_pair}
    map_type_name: dict[str, str] = {}   # 파일 → 형식 쌍이 정한 이름
    map_described: dict[str, str] = {}
    for pair in list_whole_pair:
        for relative in _find_files_named(workspace.map_text, pair["old"]):
            map_type_name[relative] = relative.rsplit("/", 1)[-1].replace(pair["old"], pair["new"], 1)
            map_described[relative] = _describe_pair(pair)
    moves = _Moves([], [], {}, [], list_tracked_files(root) if map_row or set_whole_old else [])
    set_folder = {parent for file in moves.list_tracked for parent in _list_parents(file)}

    @functools.lru_cache(maxsize=None)
    def resolve(path: str) -> str:
        folder, _, name = path.rpartition("/")
        new_folder, _, new_name = map_row[path]["new"].rpartition("/") if path in map_row else (folder, "", name)
        if new_name == name:
            new_name = map_type_name.get(path, name)
        if new_folder == folder and folder:   # 이름만 바꾼 줄은 바깥 폴더를 따라간다
            new_folder = resolve(folder)
        return f"{new_folder}/{new_name}" if new_folder else new_name

    set_tracked = set(moves.list_tracked)
    for old, pair in map_row.items():
        if old in set_folder:
            moves.list_folder_prefix.append((f"{old}/", f"{resolve(old)}/"))
        elif old not in set_tracked and (root / pair["new"]).exists():
            moves.list_leftover.append(("-", _describe_pair(pair), "이미 옮긴 경로다(옛 자리는 없고 새 자리가 있다)"))
        elif old not in set_tracked:
            moves.list_problem.append(f"{_describe_pair(pair)}: 옮길 {old} 이 추적 파일 · 폴더에 없다")
    moves.list_folder_prefix.sort(key=lambda prefix: -len(prefix[0]))
    for file in moves.list_tracked if map_row else []:
        row = next((map_row[path] for path in (file, *_list_parents(file)) if path in map_row), None)
        if row is not None and resolve(file) != file:
            moves.map_listed[file] = resolve(file)
            map_described[file] = _describe_pair(row)
    workspace.map_target.update({file: resolve(file) for file in map_type_name}, **moves.map_listed)

    moves.list_problem.extend(f"{map_described[old]}: {problem}" for old, problem in find_target_problems(root, workspace.map_target))
    for path, target in {**moves.map_listed, **{old: resolve(old) for old in map_row}}.items():
        if taken := set_whole_old.intersection(WORD.findall(target.rsplit("/", 1)[-1])):   # 경로를 먼저 고치므로 낱말 치환이 새 경로까지 다시 바꾼다
            moves.list_problem.append(f"{path} → {target}: 새 이름에 다른 쌍의 옛 이름 {' · '.join(sorted(taken))} 이 든다 — 표를 둘로 나눠 돌린다")
    for file, name in map_type_name.items():
        if (new_name := workspace.map_target[file].rsplit("/", 1)[-1]) != name:
            moves.list_leftover.append((file, f"파일 줄은 {new_name}, 형식 쌍은 {name}", NAME_MISMATCH))
    set_stale = {(path, name) for file in moves.list_tracked if set_whole_old and not file.startswith(THIRD_PARTY_ROOT) for path in _list_parents(workspace.map_target.get(file, file))
                 if (name := path.rsplit("/", 1)[-1]) in set_whole_old}
    set_stale |= {(file, name) for file in moves.list_tracked if file not in workspace.map_target and not file.startswith(THIRD_PARTY_ROOT)
                  for name in set_whole_old.intersection(WORD.findall(file.rsplit("/", 1)[-1]))}
    moves.list_leftover.extend((path, name, STALE_PATH_NAME) for path, name in sorted(set_stale))
    return moves


def _list_parents(path: str) -> Iterator[str]:
    """@p path 를 담은 폴더(안쪽 먼저)."""
    while path := path.rpartition("/")[0]:
        yield path


def _rewrite_moved_paths(root: Path, workspace: _Workspace, moves: _Moves) -> list[tuple[str, str, str]]:
    """경로 줄이 옮기는 파일을 적은 글을 고친다(`move-source` 의 계획). 글의 경로는 옛 이름이라 이름 쌍보다 먼저 한다. 반환은 사람이 볼 경고다."""
    if not moves.map_listed:
        return []
    plan = plan_moves(root, "", moves.map_listed, moves.list_folder_prefix, workspace.map_text)
    for relative in plan.map_text:
        if relative not in workspace.map_text:
            workspace.add(relative, read_text(root / relative))
    workspace.write_moved(plan.map_text)
    return [(place, warning, MOVE_WARNING) for place, _, warning in (line.partition(": ") for line in plan.list_warning)]


def _find_move_leftovers(root: Path, workspace: _Workspace, moves: _Moves) -> list[tuple[str, str, str]]:
    """경로 줄을 적용한 뒤의 글에서 사람이 볼 자리 — 없어진 경로 조각 · 이름과, 파일 이름만 바뀌어 주 형식과 어긋난 헤더."""
    list_after = [workspace.map_target.get(file, file) for file in moves.list_tracked]
    list_leftover = [(f"{left.path}:{left.line}", f"{left.old} → {left.targets}", PATH_NAME_LEFT if left.quoted else PATH_LEFT)
                     for left in find_path_leftovers(list_after, moves.map_listed, workspace.map_text)] if moves.map_listed else []
    for old, new in moves.map_listed.items():
        old_stem, new_stem = (path.rsplit("/", 1)[-1].partition(".")[0] for path in (old, new))
        if old_stem != new_stem and old.endswith(".h") and _declares(workspace.map_text[old], old_stem) and not _declares(workspace.map_text[old], new_stem):
            list_leftover.append((old, f"파일은 {new_stem}, 형식은 {old_stem}", NAME_MISMATCH))
    return list_leftover


def _declares(text: str, name: str) -> bool:
    return re.search(rf"^[ \t]*(?:class|struct|enum|union|namespace)\b[^;{{}}\n]*\b{re.escape(name)}\b", text, re.M) is not None


def _update_banned_names(root: Path, workspace: _Workspace, list_pair: Sequence[dict], options: argparse.Namespace, external: dict[str, str]) -> list[str]:
    """옛 이름을 금지 이름 표에 올리고, 되돌린 이름의 줄은 지운다. 반환은 표를 고칠 수 없는 까닭이다."""
    try:
        table = json.loads(workspace.map_text[BANNED_NAMES_PATH]) if BANNED_NAMES_PATH in workspace.map_text else require_table(root / BANNED_NAMES_PATH)
        banned = table["_bannedNames"]
        before = dict(banned)
        for pair in list_pair:
            old, new = pair["old"], pair["new"]
            if not options.reapply and new in before:   # 검증이 받은 금지 새 이름은 되돌리기뿐이다 — 반대 방향 줄을 남기면 A → B → A 고리다
                del banned[new]
                (output.data if options.dry_run else output.detail)(f"    금지 이름 표에서 되돌린 이름 {new} 의 줄을 지웠다")
            # paths 범위의 옛 이름은 다른 곳에서 계속 쓰고, 바깥 철자를 막으면 naming-words 가 바깥 형식의 필드 · 함수를 쓰는 자리까지 잡는다
            if pair.get("ban", not pair.get("paths")) is not False and not options.no_ban and old not in external:
                why = pair.get("why", "")   # 날짜 · 이력은 git 에 둔다. 끝에 붙은 새 키는 dump_naming_table 이 표지 위로 옮긴다
                banned[old] = why if why.startswith(f"{new} — ") else f"{new} — {why}"   # 쌍 표가 안내 꼴로 적었으면 새 이름을 다시 붙이지 않는다(76 줄이 겹쳤다)
        if banned != before:
            workspace.map_text.setdefault(BANNED_NAMES_PATH, "")
            workspace.map_original.setdefault(BANNED_NAMES_PATH, "")
            workspace.write(BANNED_NAMES_PATH, dump_naming_table(table))
    except (KeyError, TypeError, ValueError) as error:
        return [f"금지 이름 표 {BANNED_NAMES_PATH} 를 고칠 수 없다({error})"]
    return []


def _find_missed_pairs(workspace: _Workspace, list_pair: Sequence[dict]) -> tuple[list[str], list[tuple[str, str, str]]]:
    """(적힌 파일 어디에도 없는 옛 이름이 다른 파일에는 있는 좁힌 쌍, 알릴 자리). 적용하면 그 이름이 조용히 남는다."""
    list_problem: list[str] = []
    list_leftover: list[tuple[str, str, str]] = []
    for pair in list_pair:
        bare_old = _split_pair(pair)[1]
        list_using = [relative for relative in workspace.list_files_with(bare_old) if not is_rename_table(relative) and not relative.startswith(THIRD_PARTY_ROOT)]
        list_leftover += [(relative, _describe_pair(pair), GONE_FILE) for relative in pair.get("gone", ())]
        list_leftover += [(relative, _describe_pair(pair), BY_HAND) for relative in pair.get("byHand", ()) if relative in list_using]
        if not list_using:
            list_leftover.append(("-", _describe_pair(pair), "옛 이름이 저장소에 이미 없다"))
        elif pair.get("paths") and not _split_pair(pair)[0]:
            if not any(_is_in_scope(relative, pair) for relative in list_using):
                list_problem.append(f"{_describe_pair(pair)}: 적힌 파일에는 없고 다른 {len(list_using)} 파일에 있다({', '.join(list_using[:3])}) — `paths` 를 고친다")
            set_owner_file = {relative for owner in pair.get("owners", ()) for relative in workspace.list_files_with(owner)}
            list_leftover += [(relative, _describe_pair(pair), OUT_OF_SCOPE) for relative in list_using
                              if relative in set_owner_file and is_our_cpp(relative) and not _is_in_scope(relative, pair) and relative not in pair.get("byHand", ())]
    return list_problem, list_leftover


def _find_silently_kept(workspace: _Workspace, list_pair: Sequence[dict], list_leftover: Sequence[tuple[str, str, str]]) -> list[str]:
    """저장소 전체 쌍의 옛 이름이 까닭 없이 남은 자리 — 도구가 조용히 건너뛴 것이라 실패다."""
    set_new = {_split_pair(pair)[2] for pair in list_pair}
    set_known = {(place, described) for place, described, _ in list_leftover}
    list_problem: list[str] = []
    for pair in list_pair:
        if pair.get("paths") or pair.get("scope") is not None or _split_pair(pair)[0] or pair.get("handOnly") or pair["old"] in set_new:
            continue
        pattern = re.compile(r"(?<![A-Za-z0-9_])" + re.escape(pair["old"]) + r"(?![A-Za-z0-9_])")
        described = _describe_pair(pair)
        for relative in workspace.list_files_with(pair["old"]):
            if not _is_in_scope(relative, pair) or is_rename_table(relative) or is_data_path(relative):   # 데이터에 남긴 것은 이전이 까닭과 함께 알린다
                continue
            text = workspace.map_text[relative]
            list_problem += [f"{relative}:{line}: {described} 이 까닭 없이 남았다" for line in dict.fromkeys(get_line_of(text, match.start()) for match in pattern.finditer(text))
                             if (f"{relative}:{line}", described) not in set_known]
    return list_problem


def _report_leftovers(root: Path, list_leftover: Sequence[tuple[str, str, str]], map_target: Mapping[str, str] = {}) -> None:
    """알릴 자리는 까닭마다 수만 찍고, 사람이 볼 까닭은 앞의 몇 줄도 찍는다. 전부는 파일에 쓴다. @p map_target 을 주면 옮긴 뒤의 경로로 적는다."""
    def get_new_place(place: str) -> str:
        relative, colon, line = place.partition(":")
        return map_target.get(relative, relative) + colon + line

    list_leftover = [(get_new_place(place), described, reason) for place, described, reason in list_leftover]
    if not list_leftover:
        return
    path = root / LEFTOVER_PATH
    path.parent.mkdir(parents=True, exist_ok=True)
    list_row = sorted(set(list_leftover), key=lambda row: (row[2], row[0], row[1]))
    path.write_text("".join(f"{place}\t{described}\t{reason}\n" for place, described, reason in list_row), encoding="utf-8", newline="\n")
    output.step(f"{TAG} 알릴 자리 {len(list_row)} 곳(바꾸지 않았거나 함께 바뀐 이름) — 전부는 {path.as_posix()}")
    map_reason: dict[str, list[tuple[str, str]]] = {}
    for place, described, reason in list_row:
        map_reason.setdefault(reason, []).append((place, described))
    for reason, list_place in sorted(map_reason.items(), key=lambda item: -len(item[1]))[:LISTED_REASONS]:
        output.step(f"  {reason}: {len(list_place)}")
        for place, described in list_place[:LISTED_PLACES] if reason in LISTED_REASON else []:
            output.step(f"    {place}: {described}")


def _report_problems(list_problem: Sequence[str], fix: str = "") -> None:
    """거절한 까닭을 문제로 낸다. `파일:줄: 설명` 꼴이면 그 자리를 가리킨다."""
    for line in list_problem:
        place = PLACE_LINE.match(line)
        output.problem(Problem(place[3], place[1], int(place[2]), fix=fix) if place else Problem(line, fix=fix))


def _refuse(list_problem: Sequence[str]) -> int:
    _report_problems(list_problem)
    output.add_summary("계획에서 멈췄다 — 아무 파일도 바꾸지 않았다")
    return ExitCode.FAILURE


def _rename_all(root: Path, list_pair: Sequence[dict], options: argparse.Namespace, external: dict[str, str], map_text: dict[str, str]) -> int:
    """
    계획(메모리에서 글을 바꾸고 옮길 자리 · 금지 이름 표 · 쓰기 권한을 모두 본다)이 하나라도 어긋나면 아무 파일도 건드리지 않는다.
    @p external 은 바깥 헤더 식별자 → 헤더(`_load_external_index`), @p map_text 는 저장소 글이다.
    """
    list_path_pair, list_asset_pair, list_problem = _make_path_pairs([pair for pair in list_pair if is_path_name(pair["old"])])
    list_pair = [pair for pair in list_pair if not is_path_name(pair["old"])]
    workspace = _Workspace(map_text, _list_pair_words(list_pair))
    list_problem += _find_chain_problems(list_pair)
    if not options.reapply:
        list_missed, list_leftover = _find_missed_pairs(workspace, list_pair)
        list_clash, list_shared = _inspect_declarations(root, list(map_text), list_pair)
        list_problem += list_missed + list_clash
        list_leftover += list_shared
    else:
        list_leftover = []
    moves = _plan_moves(root, workspace, list_pair, list_path_pair)
    list_problem += moves.list_problem
    list_leftover += moves.list_leftover
    asset_plan = None
    if list_asset_pair and not list_problem:
        try:
            asset_plan = plan_asset_moves(root, list_asset_pair)
        except (ValueError, FileNotFoundError) as problem:
            list_problem.append(f"에셋 줄: {problem}")
    if list_problem:
        _report_leftovers(root, list_leftover)
        return _refuse(list_problem)
    list_leftover += _rewrite_moved_paths(root, workspace, moves)
    map_bind = dict(item.partition("=")[::2] for item in options.bind)
    list_phase = _split_phases([pair for pair in list_pair if not pair.get("handOnly")])
    for number, (phase, list_phase_pair) in enumerate(list_phase, 1):
        schema = _read_code_schema(workspace.map_text)
        list_problem, plans = _validate_pairs(root, workspace, list_phase_pair, options, external, schema)
        if list_problem:
            return _refuse(list_problem)
        migration = _migrate_data(workspace, schema, list(plans.values()), map_bind)
        if migration.list_unresolved:
            _report_problems(migration.list_unresolved, "--bind 루트/원소=형식 으로 알려 주거나, 리플렉션 칸이 아니면 --bind 루트/원소=-")
            output.add_summary("형식을 정할 수 없어 멈췄다 — 아무 파일도 바꾸지 않았다")
            return ExitCode.FAILURE
        for relative, text in migration.changed.items():
            workspace.write(relative, text)
        list_leftover += [(place, phase, f"데이터에 남긴 옛 이름: {why}") for place, _, why in (line.partition(": ") for line in migration.list_mention)]
        if phase == "형식.칸":
            list_leftover += _apply_owner_pairs(workspace, list_phase_pair, plans, schema, options)
        else:
            result = _apply_word_pairs(workspace, list_phase_pair, plans, options, external)
            list_leftover += result.list_leftover
            list_problem += result.list_problem
        if phase != "형식.칸":
            list_problem += _update_banned_names(root, workspace, list_phase_pair, options, external)
        if list_problem:
            return _refuse(list_problem)
        (output.data if options.dry_run else output.detail)(f"{TAG} {number}/{len(list_phase)} {phase} {len(list_phase_pair)} 쌍 — 바뀐 파일 {len(workspace.list_changed())}, 데이터 이전 {len(migration.changed)} 파일"
              + (" (dry-run)" if options.dry_run else ""))
    list_move = order_moves(workspace.map_target)
    if list_move is None:
        return _refuse(["파일들이 서로의 자리로 옮겨 간다 — 표를 둘로 나눠 돌린다: " + ", ".join(workspace.map_target)])
    for source, target in list_move[:LISTED_PLACES]:
        (output.data if options.dry_run else output.detail)(f"    파일 {source} → {target.rsplit('/', 1)[-1] if target.rpartition('/')[0] == source.rpartition('/')[0] else target}")
    if len(list_move) > LISTED_PLACES:
        (root / MOVES_PATH).parent.mkdir(parents=True, exist_ok=True)
        (root / MOVES_PATH).write_text("".join(f"{source}\t{target}\n" for source, target in list_move), encoding="utf-8", newline="\n")
        (output.data if options.dry_run else output.detail)(f"    … 파일 {len(list_move) - LISTED_PLACES} 개 더 옮긴다 — 전부는 {(root / MOVES_PATH).as_posix()}")
    list_leftover += _find_move_leftovers(root, workspace, moves)
    _report_leftovers(root, list_leftover, {} if options.dry_run else workspace.map_target)
    if not options.reapply:
        list_problem += _find_silently_kept(workspace, list_pair, list_leftover)
    map_after = {workspace.map_target.get(relative, relative): text for relative, text in workspace.map_text.items()}
    if list_data_problem := _find_new_data_problems(workspace.map_original, map_after):
        list_problem.append(f"바꾸면 읽는 곳이 없어지는 이름 {len(list_data_problem)} 곳(글자열이 한쪽만 남으면 --include-strings, 그 밖은 그 자리를 먼저 고친다)")
        list_problem += list_data_problem
    list_changed = [relative for relative in workspace.list_changed() if workspace.map_text[relative] != workspace.map_original[relative]]
    list_problem += [f"{relative} 에 쓸 수 없다" for relative in workspace.list_changed() if (root / relative).exists() and not os.access(root / relative, os.W_OK)]
    if list_problem:
        return _refuse(list_problem)
    if not options.dry_run and (result_code := _apply_plan(root, workspace, list_move, list_changed)) != ExitCode.PASSED:
        return result_code
    if asset_plan is not None:
        if apply_asset_moves(root, *asset_plan, options.dry_run):
            return ExitCode.FAILURE
    if options.dry_run:
        return ExitCode.PASSED
    return format_changed(root, [root / workspace.map_target.get(relative, relative) for relative in workspace.list_changed()])


class RenameSymbolCommand(Command):
    name = "rename-symbol"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("pair", nargs="*", help="Old=New, 형식.칸=새칸, 열거형.값=새값, 옛 경로=새 경로(저장소 기준 파일 · 폴더)")
        parser.add_argument("--bind", action="append", default=[], help="데이터 원소의 형식을 알려 준다: 루트/원소=형식(리플렉션 칸이 아니면 -)")
        parser.add_argument("--pairs", action="append", default=[], help="개명 표(저장소 밖, 여러 번 줄 수 있다). .tsv 는 naming-census --audit 가 낸 것, "
                            ".json 은 쌍 목록(old · new · why[, scope · paths · ban · allowExisting · shaders]), 그 밖은 `옛=새` 줄")
        parser.add_argument("--why", default="", help="금지 이름 표에 적을 까닭(Old=New 쌍과 .tsv 표)")
        parser.add_argument("--dry-run", action="store_true")
        parser.add_argument("--reapply", action="store_true", help="병합 뒤 다시 돌린다(새 이름이 이미 있어도 옛 이름을 마저 바꾼다) — 쌍이 없으면 금지 이름 표의 안내로")
        parser.add_argument("--force", action="store_true", help="새 이름이 이미 쓰여도 바꾼다")
        parser.add_argument("--include-strings", action="store_true", help="C 계열 · 파이썬 소스의 문자열 리터럴 안도 바꾼다")
        parser.add_argument("--allow-common-name", action="store_true", help="짧거나 흔한 이름도 바꾼다")
        parser.add_argument("--include-shader-code", action="store_true", help="셰이더(.hlsl · .hlsli) 코드의 같은 철자도 C++ 와 같은 이름으로 보고 바꾼다")
        parser.add_argument("--verify", action="store_true", help="바꾸지 않고 데이터 문서와 이름을 글로 읽는 자리가 선언과 맞는지만 본다")
        parser.add_argument("--no-ban", action="store_true", help="옛 이름을 금지 이름 표에 올리지 않는다(지역 변수 — 옛 철자가 다른 뜻으로 다시 쓰일 수 있다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        for table in args.pairs:
            _require_outside_repository(Path(table), [context.root, context.main_root])
        map_text = {path.relative_to(context.root).as_posix(): text for path, text in _read_texts(list_tracked_text(context.root, RENAME_TEXT_SUFFIX)).items()}
        if args.verify:
            list_problem = _find_new_data_problems({}, map_text)
            _report_problems(list_problem)
            return ExitCode.FAILURE if list_problem else ExitCode.PASSED
        list_pair: list[dict] = []
        list_problem: list[str] = []
        list_text_pair: list[str] = list(args.pair)
        for table in map(Path, args.pairs):
            if table.suffix.lower() == TABLE_SUFFIX:
                list_table_pair, list_table_problem = _read_table_pairs(table, map_text, args.why)
                list_pair += list_table_pair
                list_problem += list_table_problem
            elif table.suffix.lower() != ".json":
                list_text_pair += read_pairs_file(table)
            elif (shape_problem := _find_pair_shape_problem(list_json_pair := read_json(table))) is not None:
                list_problem.append(f"{table.as_posix()}: {shape_problem}")
            else:
                list_pair += list_json_pair
        if list_problem:
            return _refuse(list_problem)
        for text in list_text_pair:
            old, separator, new = text.partition("=")
            if not separator:
                self.parser.error(f"'{text}' 은 Old=New 모양이 아니다")
            list_pair.append({"old": old, "new": new, "why": args.why})
        if not list_pair and args.reapply:
            list_pair = _read_banned_pairs(context.root, map_text)
            output.step(f"{TAG} 금지 이름 표에서 아직 남은 옛 이름 {len(list_pair)} 개를 다시 바꾼다")
            if not list_pair:
                return ExitCode.PASSED
        if not list_pair:
            self.parser.error("Old=New 쌍이나 --pairs 표(저장소 밖)를 주거나, 금지 이름 표로 다시 돌릴 때는 --reapply 만 준다")
        external = {} if all(is_path_name(pair["old"]) for pair in list_pair) else _load_external_index(context.main_root)
        return _rename_all(context.root, list_pair, args, external, map_text)


def _require_outside_repository(path: Path, list_repository: Sequence[Path]) -> None:
    """저장소 안 경로의 쌍 표면 멈춘다 — 끝난 개명의 쌍이 Config 에 기록처럼 쌓였다(2026-11-28). 저장소에 남는 것은 금지 이름 표의 줄이다."""
    resolved = path.resolve()
    if any(resolved.is_relative_to(root.resolve()) and not resolved.is_relative_to(root.resolve() / SCRATCH_FOLDER) for root in list_repository):
        raise CommandError(f"쌍 표 {path} 는 저장소 안이다 — {SCRATCH_FOLDER}/ · scratchpad · 임시 폴더에 두고 다시 준다(적용한 쌍은 도구가 금지 이름 표에 올린다)")


def _read_table_pairs(table: Path, map_text: dict[str, str], why: str) -> tuple[list[dict], list[str]]:
    """개명 표(TSV)를 쌍으로. 옮겨진 파일을 찾으려고 옛 이름이 든 파일을 함께 센다."""
    list_row = read_rename_rows(table)
    set_old = {row.old.rpartition(".")[2] for _, row in list_row}
    map_word_file: dict[str, set[str]] = {}
    for relative, text in map_text.items():
        for word in set_old.intersection(WORD.findall(text)):
            map_word_file.setdefault(word, set()).add(relative)
    list_pair, list_problem = make_table_pairs(table, list_row, list(map_text), map_word_file, why)
    output.step(f"{TAG} 표 {table.as_posix()} — 줄 {len(list_row)}, 바꿀 쌍 {len(list_pair)}")
    return list_pair, list_problem


def _read_banned_pairs(root: Path, map_text: dict[str, str]) -> list[dict]:
    """
    금지 이름 표의 안내(`새 이름 — 까닭(날짜)`)를 쌍으로 — 추적 파일에 옛 이름이 아직 남은 것만(옛 바탕 갈래를 합친 자리). 안내가 식별자로 시작하지 않거나
    `reapply 하지 않는다` 를 적은 줄(새 끝점이 옛 철자를 다시 쓴다)은 건너뛴다. 이미 금지 표에 있으니 다시 올리지 않는다(`ban: false`).
    """
    banned: dict[str, str] = require_table(root / BANNED_NAMES_PATH)["_bannedNames"]
    set_word: set[str] = set()
    for relative, text in map_text.items():
        if relative != BANNED_NAMES_PATH:
            set_word.update(re.findall(r"[A-Za-z_]\w*", text))
    list_pair = []
    for old, advice in sorted(banned.items()):
        new = get_banned_new_name(advice)
        if old in set_word and new is not None and "reapply 하지 않는다" not in advice and new != old:
            list_pair.append({"old": old, "new": new, "why": advice, "ban": False})
    return list_pair
