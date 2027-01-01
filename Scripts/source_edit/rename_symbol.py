"""
식별자 이름을 저장소 전체에서 한 번에 바꾼다 — 코드(Source · Test · Scripts · Tools) · 데이터(Content — 리플렉션 칸 · 감시 값 · 개발 명령 이름이 글로 든다) ·
설정(Config) · 문서(docs · 스킬). IDE 의 "Rename Symbol"(VS Code F2 · Visual Studio Ctrl+R,R) 자리다. 언리얼은 CoreRedirects 로 옛 이름을 읽어 주지만
이 저장소는 옛 이름을 남기지 않고 데이터까지 한 번에 옮긴다.

  py -3 -m Scripts rename-symbol isCursorCaptured=shouldShowCursor --why "실제 값은 UI 가 커서를 보이길 바란다" [--dry-run]  # keep-old-name
  py -3 -m Scripts rename-symbol --pairs <scratchpad>/<표>.json   # 쌍 표는 저장소 밖(scratchpad · 임시 파일)에만 둔다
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
- 형식 이름과 같은 줄기의 소스 파일(`Old.h` · `TestOld.cpp`)과 모듈 매니페스트(`Old.module.json`)는 `git mv` 로 옮긴다 — include 경로는 같은 치환이 따라간다.
- 계획 → 적용 두 단계다. 옮길 자리 · 쌍 표 모양 · 금지 이름 표 · 쓰기 권한 중 하나라도 어긋나면 아무 파일도 바꾸지 않고, 적용 중 실패하면 되돌린다.
쌍 표: `[{"old": …, "new": …, "why": …}, …]`. `"scope": "cmake"` 면 CMake 파일(`*.cmake` · `CMakeLists.txt`)만 바꾼다(CMake 지역 변수 — 낙타 · 밑줄 꼴만 받는다).
`"paths": [파일 · 폴더, …]` 면 그 파일 · 폴더 아래만 바꾼다(지역 변수 · 매개변수 — 같은 철자가 다른 곳에서 다른 뜻이라 저장소 전체 치환을 못 할 때).
범위가 좁아 흔한 이름도 받고, 파일을 옮기지 않고, 옛 이름을 막지 않는다. 리플렉션 칸은 거절한다.
"""

from __future__ import annotations

import argparse
import bisect
import hashlib
import io
import json
import os
import re
import sys
import tokenize
from pathlib import Path
from typing import Sequence

from common.command_output import Problem, output
from common.config_file import read_json, require_table
from common.script_command import Command, CommandError, ScriptContext
from common.run_process import ExitCode, map_in_threads
from common.project_constants import SHADER_SOURCE_EXTENSIONS, is_shader_source
from common.project_paths import CODE_ROOTS
from common.git import move_tracked_file
from common.module_manifest import MANIFEST_SUFFIX
from common.repo_index import compute_version
from source_edit.move_source import (
    BANNED_NAMES_PATH, C_LIKE_SUFFIX, CPP_SUFFIX, KEEP_OLD_NAME_MARKER, TEXT_SUFFIX, dump_naming_table, is_rename_table, list_tracked_text, read_text, rewrite_rename_target,
    write_naming_table, write_text,
)
from source_edit.serialized_rename import (DataMigration, MigrationResult, Rename, find_data_name_problems, group_places, is_data_path, make_field_rename,
                                           make_serialized_pattern, migrate_texts, replace_serialized_name)
from source_edit.text_readers import find_text_reader_problems
from common.cpp_text import CPP_COMMENT_PATTERN, CPP_IDENTIFIER, CPP_LITERAL_PATTERN, get_line_of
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


def _is_in_scope(path: Path, relative: str, pair: dict) -> bool:
    if relative.startswith(THIRD_PARTY_ROOT) and not is_cmake_file(path):
        return False
    if (list_scope := pair.get("paths")) and not any(relative == item or relative.startswith(item.rstrip("/") + "/") for item in list_scope):
        return False
    return pair.get("scope") != CMAKE_SCOPE or is_cmake_file(path)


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


def _is_inside(list_span: Sequence[tuple[int, int]], position: int) -> bool:
    index = bisect.bisect_right(list_span, (position, sys.maxsize)) - 1
    return index >= 0 and list_span[index][0] <= position < list_span[index][1]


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


def rename_in_text(path: Path, relative: str, text: str, old: str, new: str, include_strings: bool, keep_member_access: bool = False) -> tuple[str, int]:
    """
    @p text 의 @p old 를 낱말 경계로 @p new 로 바꾼다. 표지 줄은 지키고, C 계열 · 파이썬은 문자열 안을 건너뛴다(@p include_strings 면 바꾼다).
    @p keep_member_access 면(옛 이름이 바깥 헤더 철자) 멤버 접근 자리(`.x` · `->x`)는 바깥 형식의 필드라 둔다.
    반환은 (바꾼 글, 문자열 안이라 건너뛴 수). 금지 이름 표 · 이름 기준선 · 쌍 표는 `rewrite_rename_target` 이 따로 다룬다.
    """
    if old not in text:
        return text, 0
    if is_rename_table(relative):
        return rewrite_rename_target(relative, text, lambda part: replace_word(part, old, new)[0]), 0
    list_marked = sorted(_find_marked_spans(text) + [match.span() for match in (*URL.finditer(text), *ANGLE_INCLUDE.finditer(text))])
    list_literal = [] if include_strings else sorted(find_literal_spans(path, text))
    skipped = 0

    def replace(match: re.Match[str]) -> str:
        nonlocal skipped
        if _is_inside(list_marked, match.start()) or EXTERNAL_QUALIFIER.search(text, max(0, match.start() - 80), match.start()):
            return match.group(0)
        if keep_member_access and MEMBER_ACCESS.search(text, max(0, match.start() - 8), match.start()):
            return match.group(0)
        if _is_inside(list_literal, match.start()):
            skipped += 1
            return match.group(0)
        if text.startswith("/", match.end()):   # 경로의 폴더 낱말(`FooPanel/FooPanel.h`) — 이 도구는 폴더를 옮기지 않으니 바꾸면 include 가 깨진다
            return match.group(0)
        return new

    return re.compile(r"(?<![A-Za-z0-9_])" + re.escape(old) + r"(?![A-Za-z0-9_])").sub(replace, text), skipped


def _find_shader_code_lines(path: Path, text: str, old: str) -> list[int]:
    """
    셰이더(.hlsl · .hlsli)의 주석 · 문자열 · 표지 줄 밖에서 @p old 가 나오는 줄 번호입니다. C++ 와 함께 컴파일하는 글(shared 의 `.h` 와 shader_shared.h 를 include 하는 `.hlsli`)은
    C++ 와 같은 이름 공간이라 빈 목록입니다. 1c98cada06 의 일괄 개명이 GPU 버퍼 원소를 읽는 셰이더 함수까지 C++ 의 XML 읽기 이름으로 바꿨다.
    """
    if path.suffix.lower() not in SHADER_SOURCE_EXTENSIONS or old not in text or SHADER_SHARED_INCLUDE.search(text):
        return []
    list_skip = sorted([match.span() for match in C_LITERAL_OR_COMMENT.finditer(text)] + _find_marked_spans(text))
    return sorted({get_line_of(text, match.start()) for match in re.finditer(r"(?<![A-Za-z0-9_])" + re.escape(old) + r"(?![A-Za-z0-9_])", text)
                   if not _is_inside(list_skip, match.start())})


def _find_files_named(list_file: Sequence[Path], root: Path, stem: str) -> list[Path]:
    """파일 줄기가 @p stem 인 코드 뿌리(`CODE_ROOTS`) 파일(형식 이름 = 파일 이름) — 테스트 파일 `Test<stem>.cpp` 와 모듈 매니페스트 `<stem>.module.json`(파일 이름이 모듈 이름과 같아야 한다 — 키트의 이름은 폴더가 정한다)도."""
    return [path for path in list_file if path.relative_to(root).as_posix().startswith(CODE_ROOTS) and (path.stem in (stem, f"Test{stem}") or path.name == f"{stem}{MANIFEST_SUFFIX}")]


def format_changed(root: Path, list_path: list[Path]) -> int:
    """이름 길이가 바뀌면 clang-format 의 정렬 칸이 어긋난다 — 바꾼 C++ 파일만 다시 포맷한다."""
    from lint.lint import filter_cpp_format_targets, run_clang_format_batch

    list_cpp = filter_cpp_format_targets([path for path in list_path if path.suffix.lower() in CPP_SUFFIX], root)
    return run_clang_format_batch(list_cpp, cwd=root) if list_cpp else ExitCode.PASSED


def _validate_pairs(root: Path, list_pair: Sequence[dict], map_text: dict[Path, str], options: argparse.Namespace,
                    external: dict[str, str], schema: Schema) -> tuple[int, dict[str, Rename]]:
    """쌍마다 안전 규칙을 본다. (문제 수, 쌍의 old → 데이터 이전). 리플렉션 칸 · 열거형 값의 개명만 이전이 있다."""
    problems = 0
    banned: dict[str, str] = require_table(root / BANNED_NAMES_PATH)["_bannedNames"]
    for pair in list_pair:
        old, new = pair.get("old", ""), pair.get("new", "")
        # 새 이름이 금지된 옛 이름이면 바꾼 즉시 린트가 막는다. 그 줄이 old 를 가리키면 되돌리기라 받고, 그 줄은 _rename_all 이 지운다(새 방향이 정본).
        if not options.reapply and new in banned and get_banned_new_name(banned[new]) != old:
            output.problem(Problem(f"{old} → {new}: 새 이름이 금지 이름 표 {BANNED_NAMES_PATH} 의 옛 이름이다({new}: {banned[new]})"))
            problems += 1
    for pair in list_pair:
        # 저장소 전체 개명은 바깥 필드 · 함수를 부르는 자리까지 바꾼다. paths 범위(지역 이름)와 --reapply 는 멤버 접근 자리만 두고 바꾼다.
        header = external.get(pair.get("old", ""))
        if header is not None and not pair.get("paths") and pair.get("scope") is None and not options.reapply and pair.get("externalName") is not True:
            output.problem(Problem(f"{pair['old']} → {pair.get('new')}: 바깥 헤더 {header} 에 같은 철자의 식별자가 있다 — 바깥 형식의 필드 · 함수를 쓰는 자리까지 바뀐다. "
                  "paths 로 좁히면 멤버 접근(.x · ->x) 자리는 두고 바꾸고, 우리 이름뿐임을 확인했으면 쌍 표에 \"externalName\": true"))
            problems += 1
    plans: dict[str, Rename] = {}
    for pair in list_pair:
        old, new = pair.get("old", ""), pair.get("new", "")
        owner, bare_old, bare_new = _split_pair(pair)
        if owner:   # 한 형식의 칸 · 열거형 값 — 흔한 이름도 받고, 셰이더 · 저장소 전체의 새 이름 겹침은 보지 않는다
            planned = _make_owner_rename(schema, owner, bare_old, bare_new) if pair.get("scope") is None else "scope 와 함께 쓸 수 없다"
            if isinstance(planned, str):
                output.problem(Problem(f"{old} → {new}: {planned}"))
                problems += 1
                continue
            plans[old] = planned
            taken = schema.enums[owner].values if planned.enum else [item.member for reflected in schema.chain(owner) for item in reflected.fields]
            if bare_new in taken and not (options.reapply or options.force or pair.get("allowExisting") is True):
                output.problem(Problem(f"{old} → {new}: {owner} 에 '{bare_new}' 이 이미 있다"))
                problems += 1
            continue
        reason = validate_pair(old, new, pair.get("scope"), options.allow_common_name or bool(pair.get("paths")))   # paths 범위는 좁혀서 흔한 이름도 받는다
        if reason is not None:
            output.problem(Problem(f"{old} → {new}: {reason}"))
            problems += 1
            continue
        if pair.get("scope") is None:
            # paths 범위면 그 아래에서 선언한 형식의 칸만 대상이다 — 다른 형식의 같은 이름 칸(`_stamp`)은 데이터에서 그대로 둔다
            owners = {name for name, reflected in schema.types.items() if _is_in_scope(root / reflected.path, reflected.path, pair)} if pair.get("paths") else None
            if (rename := make_field_rename(schema, old, new, owners)) is not None:
                plans[old] = rename
        if pair.get("scope") is None and not (options.include_shader_code or pair.get("shaders") is True):
            list_shader = [f"{path.relative_to(root).as_posix()}:{line}" for path, text in map_text.items() if _is_in_scope(path, path.relative_to(root).as_posix(), pair)
                           for line in _find_shader_code_lines(path, text, old)]
            if list_shader:
                output.problem(Problem(f"{old} → {new}: 셰이더 코드가 같은 철자를 따로 쓴다: " + ", ".join(list_shader[:10]) + (" …" if len(list_shader) > 10 else "")
                      + ". 뜻이 다르면 셰이더 이름을 먼저 다른 이름으로 바꾸고, 같은 이름이면 --include-shader-code(쌍 표는 \"shaders\": true)"))
                problems += 1
        if options.reapply or options.force or pair.get("allowExisting") is True or pair.get("scope") == CMAKE_SCOPE:
            continue
        list_clash = [path for path, text in map_text.items() if path.suffix.lower() in CLASH_SUFFIX and _is_in_scope(path, path.relative_to(root).as_posix(), pair)
                      and replace_word(text, new, new)[1] > 0]
        if list_clash:
            output.problem(Problem(f"'{new}' 이 이미 쓰인다: " + ", ".join(path.relative_to(root).as_posix() for path in list_clash[:5])
                  + " — 겹치는 이름이면 다른 이름을, 일부러 합치는 것이면 --force(쌍 표는 \"allowExisting\": true)"))
            problems += 1
    return problems, plans


def _migrate_data(root: Path, map_text: dict[Path, str], schema: Schema, plans: dict[str, Rename], map_bind: dict[str, str]) -> MigrationResult:
    """리플렉션 이름의 개명을 데이터 문서에 형식 정보로 적용한다. 낱말 치환 전의 글을 본다."""
    if not plans:
        return MigrationResult()
    map_relative = {path.relative_to(root).as_posix(): text for path, text in map_text.items()}
    data_migration = DataMigration(schema, {relative: text for relative, text in map_relative.items() if relative.startswith(CODE_ROOTS)}, map_relative, map_bind)
    return migrate_texts(data_migration, {relative: text for relative, text in map_relative.items() if is_data_path(relative) and not is_rename_table(relative)},
                         list(plans.values()))


def _read_code_schema(map_relative: dict[str, str]) -> Schema:
    """코드 뿌리의 선언에서 스키마를 읽는다. 셰이더와 함께 읽는 목록 파일은 목록 매크로로 낸 열거자를 펴는 데만 쓴다."""
    return read_schema({relative: text for relative, text in map_relative.items() if relative.startswith(CODE_ROOTS)},
                       {relative: text for relative, text in map_relative.items() if is_shader_source(relative)})


def _find_new_data_problems(root: Path, map_before: dict[Path, str], map_after: dict[Path, str]) -> list[str]:
    """이 개명 뒤 읽는 곳이 없는 데이터 이름 · 어긋난 글 이름(`text_readers`) 가운데 전에는 없던 것."""
    def find_problems(map_text: dict[Path, str]) -> list[str]:
        map_relative = {path.relative_to(root).as_posix(): text for path, text in map_text.items()}
        schema = _read_code_schema(map_relative)
        return find_data_name_problems(schema, map_relative) + find_text_reader_problems(schema, map_relative)

    list_problem = find_problems(map_after)
    set_before = set(find_problems(map_before)) if list_problem else set()
    return [problem for problem in list_problem if problem not in set_before]


def _report_places(list_place: Sequence[str], fix: str = "") -> None:
    """`파일:줄: 설명`(`serialized_rename.format_place`) 목록을 문제로 낸다."""
    for place in list_place:
        path, line, why = place.split(":", 2)
        output.problem(Problem(why.strip(), path, int(line), fix=fix))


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


def _apply_plan(root: Path, list_move: Sequence[tuple[Path, Path]], map_write: dict[Path, str], map_origin: dict[Path, Path], map_original: dict[Path, str],
                naming_path: Path, naming_table: dict | None) -> int:
    """
    계획을 디스크에 옮긴다(파일 옮기기 → 글 쓰기 → 금지 이름 표). 중간에 실패하면 옮긴 파일을 거꾸로 되돌리고 바꾼 글을 원래대로 쓴다.
    @p map_origin 은 옮긴 뒤 경로 → 원래 경로, @p map_original 은 원래 경로 → 원래 글이다.
    """
    list_moved: list[tuple[Path, Path]] = []
    try:
        for source, target in list_move:
            move_tracked_file(root, str(source), str(target))
            list_moved.append((source, target))
        for path, text in map_write.items():
            if path == naming_path and naming_table is not None:
                write_naming_table(path, naming_table)
            else:
                write_text(path, text)
    except (OSError, RuntimeError, ValueError) as error:
        output.problem(Problem(f"적용 중 실패해 되돌린다: {error}"))
        for source, target in reversed(list_moved):
            move_tracked_file(root, str(target), str(source))
        for path in map_write:
            if (origin := map_origin.get(path, path)) in map_original:
                write_text(origin, map_original[origin])
        return ExitCode.FAILURE
    return ExitCode.PASSED


def _read_texts(list_file: Sequence[Path]) -> dict[Path, str]:
    """저장소 글을 스레드로 읽는다 — 디스크 캐시가 식은 채 차례로 열면 파일 1 만여 개에 100 초가 넘는다(백신 검사를 기다린다)."""
    return dict(zip(list_file, map_in_threads(read_text, list_file, FILE_READ_WORKERS)))


def _rename_all(root: Path, list_pair: Sequence[dict], options: argparse.Namespace, external: dict[str, str]) -> int:
    """
    두 단계로 바꾼다. 계획(메모리에서 글을 바꾸고 옮길 자리 · 금지 이름 표 · 쓰기 권한을 모두 본다)이 하나라도 어긋나면 아무 파일도 건드리지 않는다.
    @p external 은 바깥 헤더 식별자 → 헤더(`_load_external_index`)다.
    """
    if (shape_problem := _find_pair_shape_problem(list_pair)) is not None:
        output.problem(Problem(f"{shape_problem}"))
        return ExitCode.FAILURE
    list_file = list_tracked_text(root, RENAME_TEXT_SUFFIX)
    map_text = _read_texts(list_file)
    schema = _read_code_schema({path.relative_to(root).as_posix(): text for path, text in map_text.items()})
    problems, plans = _validate_pairs(root, list_pair, map_text, options, external, schema)
    if problems:
        return ExitCode.FAILURE

    map_original = dict(map_text)
    map_bind = dict(item.partition("=")[::2] for item in options.bind)
    migration = _migrate_data(root, map_text, schema, plans, map_bind)
    if migration.list_unresolved:
        _report_places(migration.list_unresolved, "--bind 루트/원소=형식 으로 알려 주거나, 리플렉션 칸이 아니면 --bind 루트/원소=-")
        output.add_summary("형식을 정할 수 없어 멈췄다 — 아무 파일도 바꾸지 않았다")
        return ExitCode.FAILURE
    map_origin: dict[Path, Path] = {}   # 옮긴 뒤 경로 → 원래 경로
    set_moved_away: set[Path] = set()
    list_move: list[tuple[Path, Path]] = []
    naming_path = root / BANNED_NAMES_PATH
    banned = require_table(naming_path)["_bannedNames"]
    naming_table: dict | None = None
    set_changed: set[Path] = set()
    list_skipped: list[str] = []
    for relative, text in migration.changed.items():
        map_text[root / relative] = text
        set_changed.add(root / relative)
    if plans:
        (output.data if options.dry_run else output.detail)(f"{TAG} 데이터 이전: 파일 {len(migration.changed)} · 다른 형식의 것이라 둔 자리 {migration.skipped}")
    if migration.list_mention:
        output.step("\n    ".join([f"데이터에 옛 이름을 남긴 자리 {len(migration.list_mention)} 곳(이 개명의 것이면 손으로):", *group_places(migration.list_mention)]))
    for pair in list_pair:
        old, new = pair["old"], pair["new"]
        owner = _split_pair(pair)[0]
        rename = plans.get(old)
        name_users = _split_name_users(schema, rename, owner) if owner else (set(), set())
        touched: list[Path] = []
        header = external.get(old)
        list_kept: list[str] = []
        list_remaining: list[str] = []
        for path in list_file:
            relative = path.relative_to(root).as_posix()
            if owner:   # 데이터는 위에서 옮겼다. `paths` 는 코드를 더 넓게 고칠 곳이다
                changed, remaining = map_text[path], 0
                if not is_data_path(relative) and not is_rename_table(relative) and not relative.startswith(THIRD_PARTY_ROOT):
                    in_paths = bool(pair.get("paths")) and _is_in_scope(path, relative, pair)
                    changed, remaining = _rename_owned_in_code(path, relative, changed, schema, rename, owner, name_users, options.include_strings, in_paths)
                if remaining:
                    list_remaining.append(f"{relative}({remaining})")
                if changed != map_text[path]:
                    map_text[path] = changed
                    touched.append(path)
                continue
            if not _is_in_scope(path, relative, pair) or (rename is not None and is_data_path(relative) and not is_rename_table(relative)):
                continue
            keep_member_access = header is not None and pair.get("externalName") is not True and path.suffix.lower() in C_LIKE_SUFFIX
            changed, skipped = rename_in_text(path, relative, map_text[path], old, new, options.include_strings, keep_member_access)
            if keep_member_access and (kept := replace_word(changed, old, old)[1]):
                list_kept.append(f"{relative}({kept})")
            if rename is not None:   # 직렬화 이름은 코드 문자열 · 문서에도 산다 — 흔한 이름은 대상 형식을 적은 파일만 바꾼다
                serialized = (make_serialized_name(old), make_serialized_name(new))
                is_distinctive = len(serialized[0]) >= MIN_LENGTH and _count_words(serialized[0]) >= 2
                if serialized[0] != serialized[1] and (is_distinctive or any(name in changed for name in rename.targets)):
                    changed = rewrite_rename_target(relative, changed, lambda part, relative=relative: replace_serialized_name(part, *serialized, relative)[0])
                elif serialized[0] != serialized[1] and (found := len(make_serialized_pattern(serialized[0]).findall(changed))):
                    list_remaining.append(f"{relative}({found})")
            if skipped:
                list_skipped.append(f"{relative}({skipped})")
            if changed != map_text[path]:
                map_text[path] = changed
                touched.append(path)
        (output.data if options.dry_run else output.detail)(f"{TAG} {old} → {new}: 코드 · 설정 · 문서 {len(touched)}" + (" (dry-run)" if options.dry_run else ""))
        if list_remaining:
            output.step("    고치지 않은 같은 철자(이 개명의 것이면 손으로): " + ", ".join(list_remaining))
        if list_kept:
            output.step(f"    바깥 헤더 {header} 와 같은 철자라 멤버 접근 · 문자열 · 바깥 이름공간 자리는 두었다(우리 형식 필드면 손으로): " + ", ".join(list_kept[:10]))
        set_changed.update(touched)
        for path in _find_files_named(list_file, root, old) if pair.get("scope") is None and not pair.get("paths") and not owner else []:
            target = path.with_name(path.name.replace(old, new, 1))
            # 옮길 자리에 파일이 있으면 멈춘다. 앞선 쌍이 비운 자리는 빈 자리로 본다(Windows 경로 비교는 대소문자를 가리지 않아 대소문자만 바꾸면 target == path).
            if target != path and (target in map_text or (target.exists() and target not in set_moved_away)):
                output.problem(Problem(f"{old} → {new}: 옮길 자리 {target.relative_to(root).as_posix()} 에 파일이 이미 있다"))
                problems += 1
                continue
            list_move.append((path, target))
            set_moved_away.add(map_origin.get(path, path))
            map_origin[target] = map_origin.pop(path, path)
            list_file = [target if item == path else item for item in list_file]
            map_text[target] = map_text.pop(path)
            set_changed.discard(path)
            set_changed.add(target)
            (output.data if options.dry_run else output.detail)(f"    파일 {path.relative_to(root).as_posix()} → {target.name}")
        ban = pair.get("ban", not pair.get("paths")) is not False and not options.no_ban and not owner   # paths 범위 · `형식.칸` 의 옛 이름은 다른 곳에서 계속 쓴다
        if ban and header is not None:   # 바깥 철자를 막으면 naming-words 가 바깥 형식의 필드 · 함수를 쓰는 자리까지 잡는다
            (output.data if options.dry_run else output.detail)(f"    {old} 는 바깥 헤더 {header} 와 같은 철자라 금지 이름 표에 올리지 않는다")
            ban = False
        revert = not options.reapply and new in banned   # 검증이 받은 금지 새 이름은 되돌리기뿐이다 — 반대 방향 줄을 남기면 A → B → A 고리다
        if not ban and not revert:
            continue
        try:
            table = json.loads(map_text[naming_path]) if naming_path in map_text else require_table(naming_path)
            if revert:
                del table["_bannedNames"][new]
                (output.data if options.dry_run else output.detail)(f"    금지 이름 표에서 되돌린 이름 {new} 의 줄을 지웠다")
            if ban:
                why = pair.get("why", "")   # 날짜 · 이력은 git 에 둔다. 끝에 붙은 새 키는 dump_naming_table 이 표지 위로 옮긴다
                table["_bannedNames"][old] = why if why.startswith(f"{new} — ") else f"{new} — {why}"   # 쌍 표가 안내 꼴로 적었으면 새 이름을 다시 붙이지 않는다(76 줄이 겹쳤다)
            map_text[naming_path] = dump_naming_table(table)
        except (KeyError, TypeError, ValueError) as error:
            output.problem(Problem(f"{old} → {new}: 금지 이름 표 {BANNED_NAMES_PATH} 를 고칠 수 없다({error})"))
            problems += 1
            continue
        naming_table = table
        set_changed.add(naming_path)
    if list_skipped:
        output.step(f"{TAG} 문자열 안은 건너뛰었다 — 데이터 · 바깥 이름이면 그대로 두고, 우리 이름이면 손으로 고치거나 --include-strings: "
              + ", ".join(list_skipped[:20]) + (" …" if len(list_skipped) > 20 else ""))
    map_write = {path: map_text[path] for path in sorted(set_changed) if map_text[path] != map_original.get(map_origin.get(path, path))}
    if not problems and (list_data_problem := _find_new_data_problems(root, map_original, map_text)):
        _report_places(list_data_problem, "바꾸면 읽는 곳이 없어지는 이름이다 — 글자열이 한쪽만 남으면 --include-strings, 그 밖은 그 자리를 먼저 고친다")
        problems += len(list_data_problem)
    list_locked = [path for path in map_write if not os.access(map_origin.get(path, path), os.W_OK)]
    for path in list_locked:
        output.problem(Problem("쓸 수 없는 파일이다", path.relative_to(root).as_posix()))
    if problems or list_locked:
        output.add_summary("계획에서 멈췄다 — 아무 파일도 바꾸지 않았다")
        return ExitCode.FAILURE
    if options.dry_run:
        return ExitCode.PASSED
    if (result := _apply_plan(root, list_move, map_write, map_origin, map_original, naming_path, naming_table)) != ExitCode.PASSED:
        return result
    return format_changed(root, sorted(set_changed))


class RenameSymbolCommand(Command):
    name = "rename-symbol"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("pair", nargs="*", help="Old=New, 형식.칸=새칸, 열거형.값=새값")
        parser.add_argument("--bind", action="append", default=[], help="데이터 원소의 형식을 알려 준다: 루트/원소=형식(리플렉션 칸이 아니면 -)")
        parser.add_argument("--pairs", help="쌍 표(저장소 밖 JSON 목록: old · new · why[, scope · paths · ban · allowExisting · shaders])")
        parser.add_argument("--why", default="", help="금지 이름 표에 적을 까닭(Old=New 쌍)")
        parser.add_argument("--dry-run", action="store_true")
        parser.add_argument("--reapply", action="store_true", help="병합 뒤 다시 돌린다(새 이름이 이미 있어도 옛 이름을 마저 바꾼다) — 쌍이 없으면 금지 이름 표의 안내로")
        parser.add_argument("--force", action="store_true", help="새 이름이 이미 쓰여도 바꾼다")
        parser.add_argument("--include-strings", action="store_true", help="C 계열 · 파이썬 소스의 문자열 리터럴 안도 바꾼다")
        parser.add_argument("--allow-common-name", action="store_true", help="짧거나 흔한 이름도 바꾼다")
        parser.add_argument("--include-shader-code", action="store_true", help="셰이더(.hlsl · .hlsli) 코드의 같은 철자도 C++ 와 같은 이름으로 보고 바꾼다")
        parser.add_argument("--verify", action="store_true", help="바꾸지 않고 데이터 문서와 이름을 글로 읽는 자리가 선언과 맞는지만 본다")
        parser.add_argument("--no-ban", action="store_true", help="옛 이름을 금지 이름 표에 올리지 않는다(지역 변수 — 옛 철자가 다른 뜻으로 다시 쓰일 수 있다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.verify:
            list_problem = _find_new_data_problems(context.root, {}, _read_texts(list_tracked_text(context.root, RENAME_TEXT_SUFFIX)))
            _report_places(list_problem)
            return ExitCode.FAILURE if list_problem else ExitCode.PASSED
        list_pair: list[dict] = _read_pair_table(Path(args.pairs), [context.root, context.main_root]) if args.pairs else []
        for text in args.pair:
            old, separator, new = text.partition("=")
            if not separator:
                self.parser.error(f"'{text}' 은 Old=New 모양이 아니다")
            list_pair.append({"old": old, "new": new, "why": args.why})
        if not list_pair and args.reapply:
            list_pair = _read_banned_pairs(context.root, list_tracked_text(context.root, RENAME_TEXT_SUFFIX))
            output.step(f"{TAG} 금지 이름 표에서 아직 남은 옛 이름 {len(list_pair)} 개를 다시 바꾼다")
            if not list_pair:
                return ExitCode.PASSED
        if not list_pair:
            self.parser.error("Old=New 쌍이나 --pairs 표(저장소 밖)를 주거나, 금지 이름 표로 다시 돌릴 때는 --reapply 만 준다")
        return _rename_all(context.root, list_pair, args, _load_external_index(context.main_root))


def _read_pair_table(path: Path, list_repository: Sequence[Path]) -> list[dict]:
    """저장소 밖의 쌍 표. 저장소 안 경로면 멈춘다 — 끝난 개명의 쌍이 Config 에 기록처럼 쌓였다(2026-11-28). 저장소에 남는 것은 금지 이름 표의 줄이다."""
    resolved = path.resolve()
    if any(resolved.is_relative_to(root.resolve()) for root in list_repository):
        raise CommandError(f"쌍 표 {path} 는 저장소 안이다 — scratchpad · 임시 폴더에 두고 다시 준다(적용한 쌍은 도구가 금지 이름 표에 올린다)")
    return read_json(resolved)


def _read_banned_pairs(root: Path, list_file: Sequence[Path]) -> list[dict]:
    """
    금지 이름 표의 안내(`새 이름 — 까닭(날짜)`)를 쌍으로 — 추적 파일에 옛 이름이 아직 남은 것만(옛 바탕 갈래를 합친 자리). 안내가 식별자로 시작하지 않거나
    `reapply 하지 않는다` 를 적은 줄(새 끝점이 옛 철자를 다시 쓴다)은 건너뛴다. 이미 금지 표에 있으니 다시 올리지 않는다(`ban: false`).
    """
    banned: dict[str, str] = require_table(root / BANNED_NAMES_PATH)["_bannedNames"]
    set_word: set[str] = set()
    for path in list_file:
        if path.relative_to(root).as_posix() != BANNED_NAMES_PATH:
            set_word.update(re.findall(r"[A-Za-z_]\w*", read_text(path)))
    list_pair = []
    for old, advice in sorted(banned.items()):
        new = get_banned_new_name(advice)
        if old in set_word and new is not None and "reapply 하지 않는다" not in advice and new != old:
            list_pair.append({"old": old, "new": new, "why": advice, "ban": False})
    return list_pair
