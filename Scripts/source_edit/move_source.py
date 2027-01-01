"""
Scripts/source_edit/move_source.py

소스 파일 · 폴더 옮기기(`move-source`)와, 옮기기 · 이름 바꾸기 도구가 함께 쓰는 예외 규칙.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Callable, Collection, Iterable, Mapping, NamedTuple, Sequence

from common.command_output import Problem, output
from common.git import list_tracked_files, move_tracked_file
from common.project_constants import CMAKE_PRESETS_FILE, CPP_TEXT_SUFFIXES, SHADER_SOURCE_EXTENSIONS
from common.project_paths import SOURCE_FOLDER, SOURCE_ROOT, TEST_FOLDER, TEST_ROOT
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from lint.lint_rule import BANNED_NAMES_END_KEY, BANNED_NAMES_END_TEXT, get_table_path


# ------------------------------------------------------------------------------
# 이름 · 경로 바꾸기 도구(`move-source` · `rename-symbol`)가 함께 쓰는 예외 규칙.
#
# 문서도 코드와 같이 바꾼다 — 문서를 건너뛰면 개명마다 규칙 문서(`docs/agents/`)의 이름 · 경로가 낡는다.
# 옛 이름을 일부러 적은 줄("쓰지 않는 것" 예, 이력)만 그 줄에 표지 `keep-old-name` 를 적어 남긴다(Markdown 은 `<!-- keep-old-name -->`).
# 린트 예외 표(`Scripts/lint/tables/` 의 JSON)도 지금 이름을 가리키니 함께 고친다 — 옛 이름을 일부러 적는 두 곳만 지킨다(`rewrite_rename_target`).
# ------------------------------------------------------------------------------
KEEP_OLD_NAME_MARKER = "keep-old-name"
BANNED_NAMES_PATH = get_table_path("naming-words", "BannedNames")     # 이름 이력 — `_bannedNames` 의 키가 옛 이름이다

TEXT_SUFFIX = {".h", ".hpp", ".inl", ".cpp", ".c", ".cmake", ".txt", ".md", ".json", ".in", ".py", ".toml", ".xxx", ".natvis", ".hlsl", ".hlsli", ".xml", ".po", ".tpl",
               ".manifest", ".sh", ".js"}   # .js — `Tools/` 의 우리 VS Code 확장(launch-args · comment-fold · asset-guid · shader-assist)
CPP_SUFFIX = frozenset(CPP_TEXT_SUFFIXES)
SCAN_ROOT = [SOURCE_FOLDER, "Content", "cmake", "Scripts", "Tools", "docs", "Config", TEST_FOLDER, "ThirdParty",
             "CMakeLists.txt", CMAKE_PRESETS_FILE, "AGENTS.md", "CLAUDE.md", ".claude/skills", ".claude/hooks"]
SKIP_SCAN_PART = "/vcpkg-port/"   # ThirdParty 는 우리 감싸기 CMake 만 — vcpkg 포트는 남의 코드다
#: 소스 이름 바꾸기에서 문자열을 건너뛰는 C 계열 형식(`rename_symbol`) — 파일 줄기 바꾸기도 이 형식은 짧은 이름 규칙을 쓰지 않는다.
C_LIKE_SUFFIX = CPP_SUFFIX | SHADER_SOURCE_EXTENSIONS | {".c", ".xxx"}


def list_tracked_text(root: Path, suffixes: set[str] = TEXT_SUFFIX) -> list[Path]:
    """`SCAN_ROOT` 아래 추적 중인 글 파일(@p suffixes 형식)."""
    return [root / line for line in list_tracked_files(root, *SCAN_ROOT)
            if Path(line).suffix.lower() in suffixes and SKIP_SCAN_PART not in line and (root / line).is_file()]


def read_text(path: Path) -> str:
    return path.read_bytes().decode("utf-8", "surrogateescape")


def write_text(path: Path, text: str) -> None:
    path.write_bytes(text.encode("utf-8", "surrogateescape"))


def dump_naming_table(data: dict) -> str:
    """
    금지 이름 표 글. 끝 표지(`BANNED_NAMES_END_KEY`)를 늘 맨 끝 줄로 옮겨 쓴다. dict 에 새 키를 넣으면 끝에 붙어 표지 뒤로 갔고(2026-11-29 두 번),
    표를 쓰는 길은 모두 이 함수를 지나므로 여기서 한 번 맞춘다.
    쓴 글을 다시 읽어 같은 표인지 본다. 표가 깨지면 모든 린트가 서고, 작업자 프로세스 안에서는 까닭이 BrokenProcessPool 로만 보였다.
    """
    banned = data.get("_bannedNames")
    if not isinstance(banned, dict):
        raise ValueError("금지 이름 표의 `_bannedNames` 가 객체여야 한다")
    banned[BANNED_NAMES_END_KEY] = banned.pop(BANNED_NAMES_END_KEY, BANNED_NAMES_END_TEXT)
    text = json.dumps(data, ensure_ascii=False, indent=2) + "\n"
    if json.loads(text) != data:
        raise ValueError("금지 이름 표를 쓰기 전 되읽기가 맞지 않는다")
    return text


def write_naming_table(path: Path, data: dict) -> None:
    """금지 이름 표를 쓰고 파일에서 다시 읽어 JSON 인지 본다(손 편집 · 병합이 깬 표를 개명 도구가 덮어 감추지 않게)."""
    write_text(path, dump_naming_table(data))
    if json.loads(read_text(path)) != data:
        raise ValueError(f"{path}: 쓴 금지 이름 표를 다시 읽으니 다르다")


def is_rename_table(relative_path: str) -> bool:
    """옛 이름을 일부러 적는 표(이름 이력)면 true — `rewrite_rename_target` 이 따로 다룬다. 쌍 표는 저장소에 두지 않는다(`rename-symbol --pairs`)."""
    return relative_path == BANNED_NAMES_PATH


def rewrite_rename_target(relative_path: str, text: str, rewrite: Callable[[str], str]) -> str:
    """
    이름 바꾸기 도구가 파일 하나(@p relative_path — 저장소 기준 posix)를 고친다. 예전에 두 도구가 따로 짰을 때 한 도구는 린트 표를 통째로 건너뛰고
    한 도구는 금지 이름 표의 키까지 바꿔, 개명마다 예외 표가 낡거나 금지 이름이 지워졌다 — 그래서 이 함수 하나로 둔다.
    """
    if relative_path == BANNED_NAMES_PATH:
        data = json.loads(text)
        data["_bannedNames"] = {old: rewrite_unmarked_lines(advice, rewrite) for old, advice in data["_bannedNames"].items()}   # 키(옛 이름)는 지키고 안내의 새 이름은 따라간다
        return dump_naming_table(data)
    return rewrite_unmarked_lines(text, rewrite)


def rewrite_unmarked_lines(text: str, rewrite: Callable[[str], str]) -> str:
    """@p text 의 줄 가운데 표지가 없는 줄에만 @p rewrite 를 적용한다(표지가 없는 글은 한 번에 바꾼다)."""
    if KEEP_OLD_NAME_MARKER not in text:
        return rewrite(text)
    return "".join(line if KEEP_OLD_NAME_MARKER in line else rewrite(line) for line in text.splitlines(keepends=True))


# ------------------------------------------------------------------------------
# 소스 파일 · 폴더를 옮기고 저장소의 참조를 한 번에 고친다(`MoveSourceCommand`)
# ------------------------------------------------------------------------------
BARE_INCLUDE = re.compile(r'^(\s*#\s*include\s*")([^"/]+)(")', re.M)
#: 빌드가 폴더와 무관하게 푸는 진입 헤더(`sw_add_pch_entry_folder`). 뿌리 곁 파일을 옮기면 `#include "pch.h"` 가 `Engine/pch.h` 로 바뀌어 맨 앞 자리를 잃고 층 순환이 났다.
PCH_ENTRY_NAME = "pch.h"


def expand_moves(source: Path, list_pair: Sequence[str]) -> tuple[dict[str, str], list[str]]:
    """`old=new` 쌍을 파일 단위 사상(@p source 기준 posix 경로)으로 편다. 같은 파일이 여러 쌍에 들면 뒤 쌍이 이긴다. 반환은 (사상, 펼 수 없는 쌍의 까닭)이다."""
    map_file: dict[str, str] = {}
    list_problem: list[str] = []
    for pair in list_pair:
        old, sep, new = pair.partition("=")
        old, new = old.strip("/"), new.strip("/")
        if not sep or not old or not new:
            list_problem.append(f"'{pair}' 은 old=new 모양이 아니다")
            continue
        old_path = source / old
        if old_path.is_file():
            list_found = [(old, new)]
        elif old_path.is_dir():
            list_found = [(f"{old}/{relative}", f"{new}/{relative}") for file in sorted(old_path.rglob("*")) if file.is_file() for relative in [file.relative_to(old_path).as_posix()]]
        else:
            list_problem.append(f"옮길 {old} 이 없다({pair})")
            continue
        map_file.update(list_found)
    return map_file, list_problem


def find_target_problems(source: Path, map_file: Mapping[str, str]) -> list[tuple[str, str]]:
    """(옛 경로, 그 자리로 옮길 수 없는 까닭) — 이 표가 비우지 않는 이미 있는 대상과, 두 원본이 모이는 대상."""
    list_problem: list[tuple[str, str]] = []
    set_vacated = {old.lower() for old, new in map_file.items() if old.lower() != new.lower()}
    map_old_of_new: dict[str, str] = {}
    for old, new in map_file.items():
        if (source / new).exists() and new.lower() not in set_vacated and not (source / new).samefile(source / old):   # 대소문자만 바꾸면 NTFS 에서는 같은 파일이다
            list_problem.append((old, f"옮길 자리 {new} 에 파일이 이미 있다({old})"))
        if (other := map_old_of_new.setdefault(new.lower(), old)) != old:   # 폴더를 펼치면 두 원본이 한 대상으로 모일 수 있다(`A/Tests/B/x` 와 `A/B/Tests/x` → `…/A/B/x`)
            list_problem.append((old, f"{other} 와 {old} 가 같은 {new} 로 간다"))
    return list_problem


def order_moves(map_file: Mapping[str, str]) -> list[tuple[str, str]] | None:
    """옮기는 차례 — 다른 파일이 비울 자리로 가는 파일은 그 파일 뒤다. 서로의 자리로 가는 고리면 None 이다."""
    map_left = dict(map_file)
    list_move: list[tuple[str, str]] = []
    while map_left:
        set_source = {source.lower() for source in map_left}
        list_free = [(source, target) for source, target in map_left.items() if target.lower() not in set_source - {source.lower()}]
        if not list_free:
            return None
        list_move += list_free
        for source, _ in list_free:
            del map_left[source]
    return list_move


def remove_empty_folders(root: Path, list_old: Iterable[str]) -> None:
    """옮긴 파일 @p list_old 이 비운 폴더를 지운다."""
    for folder in sorted({(root / old).parent for old in list_old}, key=lambda path: -len(path.parts)):
        while folder != root and folder.is_dir() and not any(folder.iterdir()):
            folder.rmdir()
            folder = folder.parent


# include 뿌리(빌드의 include 경로, 루트 CMakeLists.txt 의 sw_public_source_includes). 헤더의 include 글은 뿌리 뒤 경로다.
INCLUDE_ROOTS = (SOURCE_ROOT, TEST_ROOT)
HEADER_SUFFIX = (".h", ".hpp", ".inl", ".xxx")   # `.xxx` 는 X 매크로 표 — include 로만 읽힌다


def map_include_paths(map_file: dict[str, str]) -> dict[str, str]:
    """저장소 기준 이동(`--base .`)에서 include 뿌리를 건너는 헤더의 include 글 사상 — `Source/Core/<옛 폴더>/<파일>` → `Test/<새 폴더>/<파일>` 이면
    (`Core/<옛 폴더>/<파일>`, `<새 폴더>/<파일>`). 뿌리가 같으면 뿌리 뒤 경로가 그대로 바뀐 것이라 같은 식으로 받는다."""
    map_include: dict[str, str] = {}
    for old, new in map_file.items():
        if not old.endswith(HEADER_SUFFIX):
            continue
        old_root = next((root for root in INCLUDE_ROOTS if old.startswith(root)), None)
        new_root = next((root for root in INCLUDE_ROOTS if new.startswith(root)), None)
        if old_root is not None and new_root is not None:
            map_include[old[len(old_root):]] = new[len(new_root):]
    return map_include


def read_pairs_file(path: Path) -> list[str]:
    """`old=new` 를 한 줄에 하나씩 적은 파일(빈 줄 · `#` 줄은 건너뛴다). 쌍이 수백 개면 명령줄 길이 한도(Windows 32K)를 넘는다."""
    return [line.strip() for line in path.read_text(encoding="utf-8").splitlines() if line.strip() and not line.lstrip().startswith("#")]


def _list_folder_prefixes(list_pair: Iterable[str], source: Path) -> list[tuple[str, str]]:
    """폴더 이동의 접두어 쌍(긴 것 먼저 — 안쪽 폴더가 바깥 폴더 규칙에 먼저 먹히지 않게)."""
    list_prefix = []
    for pair in list_pair:
        old, _, new = pair.partition("=")
        if (source / old.strip("/")).is_dir():
            list_prefix.append((old.strip("/") + "/", new.strip("/") + "/"))
    return sorted(list_prefix, key=lambda item: -len(item[0]))


def rewrite_bare_includes(text: str, old_folder: str, new_folder: str, source: Path, map_file: dict[str, str]) -> str:
    """파일이 `oldFolder` 에서 `newFolder` 로 갔을 때, 짧은 include 가 다른 폴더를 가리키게 되면 전체 경로로 바꾼다."""

    def replace(match: re.Match[str]) -> str:
        name = match.group(2)
        old_target = f"{old_folder}/{name}" if old_folder else name
        new_target = map_file.get(old_target, old_target)
        if name == PCH_ENTRY_NAME or new_target.rpartition("/")[0] == new_folder or not (source / old_target).is_file():
            return match.group(0)  # 여전히 같은 폴더이거나, pch.h · 생성 헤더처럼 이 폴더 밖에서 풀리는 이름
        return f"{match.group(1)}{new_target}{match.group(3)}"

    return BARE_INCLUDE.sub(replace, text)


def _list_renamed_file_stem(source: Path, map_file: dict[str, str]) -> list[tuple[str, str]]:
    """이름을 바꾼 설정 · 데이터 파일(C 계열 · 파이썬 밖)의 줄기 쌍 — `Config/Server/<옛>.json` → `Config/Server/<새>.json` 이면 (`Config/Server/<옛>`, `Config/Server/<새>`).
    곁 이름(`<옛>.online.json` — `OnlineServerConfig::makeConfigPath`)과 확장자 없는 이름(`"Config/Server/<옛>"`)이 같은 줄기로 적힌다.
    옛 폴더에 같은 줄기로 시작하는 옮기지 않는 파일이 있으면 그 파일을 가리키는 글이라 두지 않는다. 옮기기 전에 잰다."""
    list_stem = []
    set_moved = set(map_file)
    for old, new in map_file.items():
        old_folder, _, old_name = old.rpartition("/")
        new_folder, _, new_name = new.rpartition("/")
        old_stem, _, old_rest = old_name.partition(".")
        new_stem, _, new_rest = new_name.partition(".")
        if Path(old).suffix.lower() in C_LIKE_SUFFIX | {".py"} or old_stem == new_stem or old_rest != new_rest or not old_folder:
            continue
        list_sibling = [f"{old_folder}/{path.name}" for path in (source / old_folder).glob(f"{old_stem}.*") if path.is_file()]
        if any(sibling not in set_moved for sibling in list_sibling):
            continue
        list_stem.append((f"{old_folder}/{old_stem}", f"{new_folder}/{new_stem}"))
    return list_stem


def _make_choice_pattern(list_text: Iterable[tuple[str, str]]) -> str:
    """
    (글, 뒤따름 조건)들 가운데 가장 긴 것을 받는 정규식. `/` 마디마다 묶는다 — 쌍 천여 개를 한 줄로 늘어놓으면 글의 자리마다 모두 견줘
    쌍 1,381 개의 미리보기가 15 분 걸렸다.
    """
    map_child: dict[str, list[tuple[str, str]]] = {}
    map_end: dict[str, list[str]] = {}
    for text, guard in list_text:
        head, slash, rest = text.partition("/")
        map_child.setdefault(head, [])
        if slash:
            map_child[head].append((rest, guard))
        else:
            map_end.setdefault(head, []).append(guard)
    list_branch: list[str] = []
    for head in sorted(map_child, key=len, reverse=True):
        children = ["/" + _make_choice_pattern(map_child[head])] if map_child[head] else []
        list_branch.append(f"{re.escape(head)}(?:{'|'.join([*children, *map_end.get(head, ())])})")
    return f"(?:{'|'.join(list_branch)})"


def make_path_rule(map_file: dict[str, str], list_folder_prefix: list[tuple[str, str]], root_base: bool = False,
                   list_stem: list[tuple[str, str]] = ()) -> tuple[re.Pattern[str], object]:
    """파일 경로 · 폴더 접두어를 한 번 훑기 규칙 하나로 묶는다(긴 것 먼저).
    차례로 적용하면 앞 규칙이 바꾼 글을 뒤 규칙이 다시 바꿨다 — 폴더를 자기 아래로 옮기면(`A=A/Server`) 파일 규칙이 만든 `A/Server/X.h` 를
    폴더 규칙 `A/` 가 다시 `A/Server/Server/X.h` 로 바꿨다. 정규식 하나의 sub 는 바꾼 자리를 다시 보지 않는다.
    전체 경로는 낱말 경계로 — `Engine/<경로>` 가 `MyEngine/<경로>` 안에서 바뀌지 않게(`Source/Engine/<경로>` 처럼 앞에 `/` 가 오는 것은 바꾼다)."""
    map_new: dict[str, str] = {}
    list_alternative: list[tuple[str, str]] = []
    for old, new in map_file.items():
        map_new[old] = new
        list_alternative.append((old, r"(?![\w.])"))
    list_prefix = list(list_folder_prefix)
    if root_base:   # `Source/` 를 뗀 폴더 글(TargetLayers `[guard]` 의 `GameFramework/Kits`, include 머리, 주석)도 함께 바꾼다
        list_prefix += [(old[len(SOURCE_PREFIX):], new[len(SOURCE_PREFIX):], True) for old, new in list_folder_prefix
                        if old.startswith(SOURCE_PREFIX) and new.startswith(SOURCE_PREFIX)]
    for old, new, *short in list_prefix:
        map_new[old] = new
        bare_old = old.rstrip("/")
        # 한 마디 폴더(`GameFramework/`)를 뗀 글은 뒤에 한 마디가 더 있을 때만 받는다. 홀로 선 `GameFramework` 는 모듈 · 타깃 이름과 겹친다
        list_alternative.append((old, r"(?=\w)" if short and "/" not in bare_old else ""))
        if "/" in bare_old:   # 끝 `/` 없는 폴더 이름(`<item>Source/Games/Old</item>` — 로컬라이제이션 codeRoots). 한 낱말 폴더(`Engine`)는 일반 낱말과 겹쳐 두지 않는다
            map_new[bare_old] = new.rstrip("/")
            list_alternative.append((bare_old, r"(?![\w./-])"))
    for old, new in list_stem:
        map_new[old] = new
        list_alternative.append((old, r"(?=\.[\w-]|[^\w./-]|$)"))   # 곁 이름 · 확장자 없는 이름 — 같은 줄기의 파일 경로 자체는 위의 긴 규칙이 먼저 받는다
    # 루트 기준 경로(`cmake/Modules/…`)는 바깥 경로 가운데(`emscripten/cmake/Modules/Platform/`)와 겹친다 — `낱말/` 뒤는 받지 않고 `${ROOT}/` 뒤만 받는다.
    # Source 기준은 `Source/Engine/…` 처럼 앞에 폴더가 붙는 것이 정상이라 그대로 둔다.
    root_guard = r"(?<![\w.-]/)" if root_base else ""
    pattern = re.compile(r"(?<![\w.-])" + root_guard + _make_choice_pattern(list_alternative))
    return pattern, lambda match: map_new[match.group(0)]


def rewrite_cmake_relative(text: str, cmake_folder: str, map_file: dict[str, str]) -> str:
    """
    CMake 파일(@p cmake_folder 는 기준 폴더에서 본 그 파일의 폴더, 뿌리면 빈 글)이 제 폴더 기준으로 적은 상대 경로를 옮긴 자리로 고친다.
    `${CMAKE_CURRENT_SOURCE_DIR}/` 뒤이거나 따옴표 · 공백 · 여는 괄호 뒤에서 시작해 따옴표 · 공백 · 닫는 괄호로 끝나는 글만 바꾼다(전체 경로는 경로 규칙이 맡는다).
    새 자리가 그 폴더 밖이면 `../` 를 쓰지 않고 그대로 둔다 — 그런 이동은 CMake 소스 목록을 옮긴 폴더 쪽으로 손으로 옮겨야 한다.
    """
    head = cmake_folder.rstrip("/") + "/" if cmake_folder else ""
    for old, new in map_file.items():
        if not old.startswith(head) or not new.startswith(head):
            continue
        relative_old, relative_new = old[len(head):], new[len(head):]
        if relative_old not in text:
            continue
        pattern = re.compile(r"(\$\{CMAKE_CURRENT_SOURCE_DIR\}/|(?<=[\s\"(]))" + re.escape(relative_old) + r"(?=[\s\")]|$)", re.M)
        text = pattern.sub(lambda match, relative_new=relative_new: match.group(1) + relative_new, text)
    return text


def rewrite_own_file_tag(text: str, new_name: str) -> str:
    """옮긴 파일 자신의 머리(첫 `@file`)를 새 이름으로. 옛 이름과 같을 때만 바꾸면 이미 어긋난 머리가 그대로 남는다(린트 cpp-style 규칙 27)."""
    return re.sub(r"(@file[ \t]+)\S+", lambda match: match.group(1) + new_name, text, count=1)


def make_bare_name_rule(map_file: dict[str, str], set_name_after: set[str]) -> tuple[re.Pattern[str], object] | None:
    """
    폴더 없이 파일 이름만 적은 자리(설명 글의 `` `X.h` ``)의 규칙 — 옮긴 뒤 저장소에 같은 이름의 파일이 없는 옛 이름만 바꾼다.
    @p set_name_after 는 옮긴 뒤 추적 파일의 이름 집합이다. 같은 이름이 남아 있으면 그 이름이 어느 파일인지 가릴 수 없어 두고, C++ 소스 이름(.h · .cpp)만 본다.
    """
    map_name: dict[str, str] = {}
    for old, new in map_file.items():
        old_name, new_name = Path(old).name, Path(new).name
        if old_name != new_name and old_name not in set_name_after and Path(old_name).suffix in (".h", ".cpp"):
            map_name[old_name] = new_name
    if not map_name:
        return None
    pattern = re.compile(r"(?<![\w/.])\w[\w.]*\.(?:h|cpp)(?![\w.])")
    return pattern, lambda match: map_name.get(match.group(), match.group())


def make_file_tag_rules(map_file: dict[str, str]) -> list[tuple[re.Pattern[str], object]]:
    """`@file` 은 최상위 폴더 없이 적은 곳도 있다(`@file Utility/X.h`). 폴더가 하나 남는 것만 받는다 — 최상위 폴더를 옮기면(`IntegrationTests/CMakeLists.txt`)
    남는 것이 파일 이름뿐이라 다른 폴더의 같은 이름(뿌리의 `@file CMakeLists.txt`)까지 바꿨다."""
    map_new = {short_old: new for old, new in map_file.items() if "/" in (short_old := old.partition("/")[2])}
    if not map_new:
        return []
    pattern = re.compile(r"(@file\s+)(" + _make_choice_pattern((short_old, r"\b") for short_old in map_new) + ")")
    return [(pattern, lambda match: match.group(1) + map_new[match.group(2)])]


SOURCE_PREFIX = INCLUDE_ROOTS[0]
TABLE_SECTION = re.compile(r"^\s*\[([^\]]+)\]")
TABLE_KEY = re.compile(r'^(\s*)(?:"([^"]*)"|([\w.<>-]+))(?=\s*=)')
TABLE_CODE_AND_COMMENT = re.compile(r'^((?:[^"#\n]|"[^"\n]*")*)(.*)$', re.S)


def to_source_moves(list_pair: list[tuple[str, str]], base_prefix: str) -> list[tuple[str, str | None]]:
    """--base 기준 (옛, 새) 쌍을 `Source/` 기준으로 바꾼다. 새 자리가 Source 밖이면 None 이다. 긴 옛 경로가 먼저 온다(안쪽 이동이 바깥 이동보다 앞서게)."""
    list_move: list[tuple[str, str | None]] = []
    for old, new in list_pair:
        old_full, new_full = base_prefix + old.rstrip("/"), base_prefix + new.rstrip("/")
        if old_full.startswith(SOURCE_PREFIX):
            list_move.append((old_full[len(SOURCE_PREFIX):], new_full[len(SOURCE_PREFIX):] if new_full.startswith(SOURCE_PREFIX) else None))
    return sorted(list_move, key=lambda move: -len(move[0]))


def _list_layer_table_rules(root: Path) -> list[tuple[Path, dict[str, tuple[str, str]]]]:
    """층 표마다 (경로, 절 → (경로가 있는 자리 `key`·`value`, 기준 폴더)). 기준 폴더는 표를 읽는 코드의 값을 가져온다.
    기준이 `Source/` 인 경로 가운데 `/` 가 있는 것은 저장소 전체를 고치는 경로 규칙(`make_path_rule`)이 이미 바꾼다. 그 규칙이 일부러 건너뛰는 한 마디 폴더 이름(`App`)만 여기 적는다."""
    from common.layer_rules import GRID_FILE, MODULE_RELATIVE_SECTIONS, MODULE_ROOT_FOLDER, TARGET_LAYERS_FILE, get_layer_table_path

    list_spec = [(get_layer_table_path(module, root), {section: ("key", MODULE_ROOT_FOLDER[module]) for section in list_section})
                 for module, list_section in MODULE_RELATIVE_SECTIONS.items()]
    list_spec.append((root / TARGET_LAYERS_FILE, {section: ("value", "") for section in ("guard", "devAllow", "allow")}))   # [guardFolder] 값은 경로가 아닌 폴더 이름이다
    list_spec.append((root / GRID_FILE, {"cell": ("key", "")}))
    return list_spec


def _map_table_path(token: str, base: str, list_move: list[tuple[str, str | None]], list_warning: list[str], table: str) -> str:
    """표의 경로 글 하나(@p base 기준)를 옮긴 자리로 바꾼다. 새 자리가 기준 폴더 밖이면 그대로 두고 경고를 남긴다."""
    if not base and "/" in token:
        return token
    full = f"{base}/{token}" if base else token
    for old, new in list_move:
        if full != old and not full.startswith(old + "/"):
            continue
        moved = None if new is None else new + full[len(old):]
        if moved is not None and not base:
            return moved
        if moved is not None and moved.startswith(base + "/"):
            return moved[len(base) + 1:]
        list_warning.append(f"{table}: '{token}' 이 옮긴 뒤 기준 폴더 Source/{base} 밖이라 고치지 못했다. 손으로 옮긴다")
        return token
    return token


def _rewrite_layer_table(text: str, spec: dict[str, tuple[str, str]], list_move: list[tuple[str, str | None]], list_warning: list[str], table: str) -> str:
    """층 표 글 하나에서 @p spec 의 절이 적은 경로(키 또는 값 문자열)를 옮긴 자리로 바꾼다. 주석은 건드리지 않는다."""
    list_line = []
    section = ""
    for line in text.splitlines(keepends=True):
        if match := TABLE_SECTION.match(line):
            section = match.group(1).strip()
        slot = spec.get(section)
        if slot is None or KEEP_OLD_NAME_MARKER in line:
            list_line.append(line)
            continue
        where, base = slot
        code, comment = TABLE_CODE_AND_COMMENT.match(line).groups()
        key_match = TABLE_KEY.match(code)
        if where == "key" and key_match:
            old_key = key_match.group(2) if key_match.group(2) is not None else key_match.group(3)
            new_key = _map_table_path(old_key, base, list_move, list_warning, table)
            if new_key != old_key:
                quoted = new_key if key_match.group(3) is not None and re.fullmatch(r"[\w-]+", new_key) else f'"{new_key}"'
                code = key_match.group(1) + quoted + code[key_match.end():]
        elif where == "value":
            head = key_match.end() if key_match else 0   # 키 없는 줄은 여러 줄 배열의 이어진 값이다
            code = code[:head] + re.sub(r'"([^"]*)"', lambda m: f'"{_map_table_path(m.group(1), base, list_move, list_warning, table)}"', code[head:])
        list_line.append(code + comment)
    return "".join(list_line)


def rewrite_layer_tables(root: Path, list_move: list[tuple[str, str | None]], map_pending: dict[Path, str] | None = None) -> list[str]:
    """층 표(`Config/Build/Layers/*.toml` · `Scripts/common/LayerGrid.toml`)의 모듈 기준 키와 한 마디 폴더 이름을 옮긴 자리로 고친다. 경고 줄을 돌려준다.
    @p map_pending 을 주면 파일에 쓰지 않고 고친 글을 거기 담는다(미리보기)."""
    list_warning: list[str] = []
    for path, spec in _list_layer_table_rules(root):
        text = read_text(path)
        rewritten = _rewrite_layer_table(text, spec, list_move, list_warning, path.relative_to(root).as_posix())
        if rewritten != text:
            _store_text(path, rewritten, map_pending)
    return list_warning


#: 한 마디 폴더 이름(`"Engine"`)을 `Source/` 기준 폴더로 적는 파이썬 표: (파일, 변수, 경로가 있는 자리). 경로 규칙은 한 마디 이름을 건너뛰므로 여기서 바꾼다.
PYTHON_FOLDER_TABLES = (("Scripts/common/layer_rules.py", "MODULE_ROOT_FOLDER", "value"), ("Scripts/lint/rules/layers.py", "NAME_GUARDS", "key"))
PYTHON_TABLE_STRING = {"key": re.compile(r'()"([^"]*)"(?=\s*:)'), "value": re.compile(r'(:\s*)"([^"]*)"')}


def rewrite_python_folder_tables(root: Path, list_move: list[tuple[str, str | None]], map_pending: dict[Path, str] | None = None) -> list[str]:
    """`PYTHON_FOLDER_TABLES` 의 한 줄 표(`<변수> = {...}`)에서 한 마디 폴더 이름을 옮긴 자리로 고친다. 여러 마디 경로는 경로 규칙이 맡는다(`_map_table_path`).
    변수 줄이 없으면 멈춘다. 변수 이름이 바뀌었는데 조용히 건너뛰면 옛 폴더 이름이 남는다."""
    list_warning: list[str] = []
    for relative, variable, where in PYTHON_FOLDER_TABLES:
        path = root / relative
        text = read_text(path)
        list_line = text.splitlines(keepends=True)
        index = next((i for i, line in enumerate(list_line) if line.startswith(f"{variable} = {{")), None)
        if index is None:
            raise ValueError(f"{relative} 에 `{variable} = {{` 줄이 없다. move_source.py 의 PYTHON_FOLDER_TABLES 를 고친다")
        code, comment = TABLE_CODE_AND_COMMENT.match(list_line[index]).groups()
        code = PYTHON_TABLE_STRING[where].sub(lambda m: f'{m.group(1)}"{_map_table_path(m.group(2), "", list_move, list_warning, relative)}"', code)
        list_line[index] = code + comment
        if "".join(list_line) != text:
            _store_text(path, "".join(list_line), map_pending)
    return list_warning


def _store_text(path: Path, text: str, map_pending: dict[Path, str] | None) -> None:
    if map_pending is None:
        write_text(path, text)
    else:
        map_pending[path] = text


CLANG_FORMAT_TOP_FOLDER = re.compile(r"""(Regex\s*:\s*'\^")([\w-]+)/'""")


def rewrite_clang_format(path: Path, list_folder_move: list[tuple[str, str | None]], map_pending: dict[Path, str] | None = None) -> list[str]:
    """최상위 폴더를 옮기면 `.clang-format` 의 include 묶음(`'^"App/'`)을 새 최상위 폴더 이름으로 바꾼다.
    새 이름의 묶음이 이미 있거나 Source 밖으로 가면 묶음 차례를 사람이 정해야 해서 바꾸지 않고 경고만 남긴다."""
    text = read_text(path)
    set_top = {match.group(2) for match in CLANG_FORMAT_TOP_FOLDER.finditer(text)}
    list_warning: list[str] = []
    for old, new in list_folder_move:
        if "/" in old or old not in set_top:
            continue
        new_top = None if new is None else new.partition("/")[0]
        if new_top == old:
            continue
        if new_top is None or new_top in set_top:
            list_warning.append(f".clang-format: include 묶음 '^\"{old}/' 은 옮긴 뒤 쓰이지 않는다. '{new_top}/' 묶음과 합치거나 지운다")
            continue
        text = re.sub(r"""(Regex\s*:\s*'\^")""" + re.escape(old) + "/'", lambda match: f"{match.group(1)}{new_top}/'", text)
        set_top = (set_top - {old}) | {new_top}
        _store_text(path, text, map_pending)
    return list_warning


def find_split_view_folders(root: Path, list_file_move: list[tuple[str, str | None]]) -> list[str]:
    """에디터 View 허용 폴더(`EditorLayers.toml` `[panelViewAllowedFolders]`)의 일부 파일만 옮겼는데 새 자리가 허용 목록 밖이면 경고한다.
    새 폴더가 값 헤더 폴더인지는 사람이 판단하므로 목록에 더하지는 않는다. 옮기기 전에 잰다(옛 폴더에 남는 파일을 본다)."""
    from common.config_file import require_config
    from common.layer_rules import get_layer_table_path

    list_folder = list(require_config(get_layer_table_path("Editor", root)).get("panelViewAllowedFolders", {}))
    map_move = dict(list_file_move)
    set_new_folder: set[str] = set()
    for folder in list_folder:
        list_moved = [old for old in map_move if old.startswith(folder)]
        list_file = [path.relative_to(root / SOURCE_PREFIX).as_posix() for path in (root / SOURCE_PREFIX / folder).rglob("*") if path.is_file()]
        if not list_moved or all(file in map_move for file in list_file):
            continue
        for old in list_moved:
            new = map_move[old]
            if new is not None and not any(new.startswith(allowed) for allowed in list_folder):
                set_new_folder.add(new.rpartition("/")[0] + "/")
    return [f"새 폴더 {folder} 가 허용 목록(EditorLayers.toml [panelViewAllowedFolders])에 없다. 값 헤더 폴더면 줄을 더한다" for folder in sorted(set_new_folder)]


#: 글 고치기에서 빼는 파일. 이 도구와 그 테스트는 예시 경로(`Engine/<경로>` · `Games/<옛 폴더>/<파일>`)를 적고, 고치면 예시와 픽스처가 깨진다.
SKIP_REWRITE = frozenset({"Scripts/source_edit/move_source.py", "Scripts/Test/source_edit/test_source_rewrites.py"})


def _make_text_rules(map_file: dict[str, str], map_include: dict[str, str], list_folder_prefix: list[tuple[str, str]], list_stem: list[tuple[str, str]],
                     root_base: bool, set_name_after: set[str]) -> list[tuple[re.Pattern[str], object]]:
    """저장소 글에 거는 규칙 묶음. include 글(뿌리 뒤 경로)은 저장소 기준 경로보다 짧아 같은 규칙 안에서 긴 것 먼저로 겨룬다.
    `Source/Core/<파일>` 안의 `Core/<파일>` 은 앞의 긴 경로가 먼저 받는다."""
    list_rule = [make_path_rule({**map_include, **map_file}, list_folder_prefix, root_base=root_base, list_stem=list_stem), *make_file_tag_rules(map_file)]
    bare_rule = make_bare_name_rule(map_file, set_name_after)
    return list_rule + ([bare_rule] if bare_rule is not None else [])


def _rewrite_text(path: Path, text: str, list_rule: list[tuple[re.Pattern[str], object]], source: Path, map_file: dict[str, str]) -> str:
    def rewrite_paths(part: str) -> str:
        for pattern, replacement in list_rule:
            part = pattern.sub(replacement, part)
        return part

    rewritten = rewrite_unmarked_lines(text, rewrite_paths)
    if (path.suffix.lower() == ".cmake" or path.name == "CMakeLists.txt") and path.is_relative_to(source):
        cmake_folder = path.parent.relative_to(source).as_posix()
        rewritten = rewrite_cmake_relative(rewritten, "" if cmake_folder == "." else cmake_folder, map_file)
    return rewritten


class MovePlan(NamedTuple):
    map_text: dict[str, str]   # 고친 글. 열쇠는 옮기기 전의 저장소 기준 경로다
    list_warning: list[str]


def plan_moves(root: Path, base_prefix: str, map_file: dict[str, str], list_folder_prefix: list[tuple[str, str]], map_text: Mapping[str, str]) -> MovePlan:
    """
    @p map_file(기준 폴더에서 본 옛 → 새)을 옮길 때 고칠 글을 아무것도 쓰지 않고 짓는다. `move-source` 의 적용 · 미리보기와 `rename-symbol --pairs` 가 함께 쓴다.
    @p map_text 는 옮기기 전의 저장소 글(저장소 기준 경로 → 글)이다.
    """
    source = root / base_prefix
    map_moved = {base_prefix + old: base_prefix + new for old, new in map_file.items()}
    list_folder_move = to_source_moves(list_folder_prefix, base_prefix)
    list_file_move = to_source_moves(list(map_file.items()), base_prefix)
    list_table_move = sorted([*list_file_move, *list_folder_move], key=lambda move: -len(move[0]))
    map_pending: dict[Path, str] = {}
    list_warning = (find_split_view_folders(root, list_file_move) + rewrite_layer_tables(root, list_table_move, map_pending)   # 층 표의 모듈 기준 키는 경로 규칙이 보지 못한다
                    + rewrite_python_folder_tables(root, list_table_move, map_pending) + rewrite_clang_format(root / ".clang-format", list_folder_move, map_pending))
    map_result = {path.relative_to(root).as_posix(): text for path, text in map_pending.items()}
    set_name_after = {Path(map_moved.get(path, path)).name for path in map_text if Path(path).suffix.lower() in CPP_SUFFIX}
    map_include = map_include_paths(map_file) if base_prefix == "" else {}
    list_rule = _make_text_rules(map_file, map_include, list_folder_prefix, _list_renamed_file_stem(source, map_file), base_prefix == "", set_name_after)
    # 훑는 뿌리 밖에서 옮겨 오는 글 파일도 고친다
    map_extra = {old: read_text(root / old) for old in map_moved if old not in map_text and Path(old).suffix.lower() in TEXT_SUFFIX}
    for path, original in {**map_text, **map_extra}.items():
        if path in SKIP_REWRITE:
            continue
        new_path = map_moved.get(path, path)
        text = map_result.get(path, original)
        if Path(path).suffix.lower() in CPP_SUFFIX and path.startswith(base_prefix):
            old_folder, new_folder = (file[len(base_prefix):].rpartition("/")[0] for file in (path, new_path))
            text = rewrite_bare_includes(text, old_folder, new_folder, source, map_file)
            if path in map_moved:
                old_name, new_name = Path(path).name, Path(new_path).name
                text = rewrite_own_file_tag(text, new_name).replace(f'"{old_name}.gen.', f'"{new_name}.gen.')   # 생성 본문 include(`X.cpp.gen.inl`)는 파일 이름을 따른다
        text = _rewrite_text(root / new_path, text, list_rule, source, map_file)
        if text != original:
            map_result[path] = text
    return MovePlan(map_result, list_warning)


# ------------------------------------------------------------------------------
# 옮긴 뒤 남는 옛 이름 — 규칙은 전체 경로만 바꾸므로 조각 경로 · 이름 하나를 적은 글은 사람이 본다
# ------------------------------------------------------------------------------
PATH_LIKE = re.compile(r"[\w.-]+(?:/[\w.-]+)+")
QUOTED_NAME = re.compile(r"(?P<quote>[\"'])([\w.-]+)(?P=quote)")
JOINED_NAMES = re.compile(r"[\"'][\w.-]+[\"'](?:\s*[/,]\s*[\"'][\w.-]+[\"'])+")   # `"Engine" / "Pool"` · `join( "Engine", "Pool" )`
#: 낱말 하나인 이름(`Model` · `Status`)은 게임 데이터 · C++ 문자열에서 흔한 값이라, 경로를 조각으로 잇는 도구 · 설정에서만 본다
PLAIN_WORD = re.compile(r"[A-Z]?[a-z]+")
PLAIN_WORD_ROOTS = (SOURCE_ROOT, TEST_ROOT, "Content/")


class PathLeftover(NamedTuple):
    path: str
    line: int
    old: str        # 글에 남은 옛 경로 조각 · 이름
    targets: str    # 그 자리의 파일이 간 폴더 · 새 이름
    quoted: bool    # 글 전체가 이름 하나인 문자열이다(경로를 조각으로 잇거나 이름으로 찾는다)


def _list_runs(path: str, longest: int = sys.maxsize) -> Iterable[str]:
    """@p path 의 두 마디 이상, @p longest 마디 이하로 이어진 조각(긴 것 먼저)."""
    parts = path.split("/")
    for size in range(min(len(parts), longest), 1, -1):
        for start in range(len(parts) - size + 1):
            yield "/".join(parts[start:start + size])


def find_path_leftovers(list_after: Collection[str], map_moved: Mapping[str, str], map_text: Mapping[str, str]) -> list[PathLeftover]:
    """@p map_moved(저장소 기준 옛 → 새) 뒤에 가리키는 파일 · 폴더가 없어진 경로 조각과 이름이 @p map_text(고친 글)에 남은 자리. @p list_after 는 옮긴 뒤의 추적 파일이다."""
    # 테스트 폴더는 `Source/` 를 비춘다 — 소스만 옮기면 거울의 같은 경로 조각이 남아 있어도 소스를 가리키던 글은 낡았다
    set_alive_outside_test = {run for file in list_after if not file.startswith(TEST_ROOT) for run in _list_runs(file)}
    set_alive = set_alive_outside_test | {run for file in list_after if file.startswith(TEST_ROOT) for run in _list_runs(file)}
    set_alive_name = {name for file in list_after for part in file.split("/") for name in (part, part.partition(".")[0])}
    map_target: dict[str, set[str]] = {}
    for old, new in map_moved.items():
        old_parts, new_parts = old.split("/"), new.split("/")
        for run in _list_runs(old):
            if run not in (set_alive if old.startswith(TEST_ROOT) else set_alive_outside_test):
                map_target.setdefault(run, set()).add(new if old.endswith(run) else new.rpartition("/")[0])
        for index, part in enumerate(old_parts[:-1]):
            if part not in set_alive_name:
                map_target.setdefault(part, set()).add(new_parts[index] if len(new_parts) == len(old_parts) else new.rpartition("/")[0])
        for name, new_name in ((old_parts[-1], new_parts[-1]), (old_parts[-1].partition(".")[0], new_parts[-1].partition(".")[0])):
            if name not in set_alive_name:
                map_target.setdefault(name, set()).add(new_name)
    list_found: list[PathLeftover] = []
    longest = max((run.count("/") + 1 for run in map_target), default=0)   # 따옴표 이름 천 개가 이어진 표도 한 글로 온다 — 묶지 않으면 조각이 그 제곱이다
    map_run: dict[str, str] = {}   # 경로 글 → 남은 옛 조각(없으면 빈 글)

    def find_run(text: str) -> str:
        if text not in map_run:
            path_text = text.strip("./")
            map_run[text] = next((run for run in _list_runs(path_text, longest) if run in map_target and (not path_text.startswith(TEST_ROOT) or run.startswith(TEST_ROOT))), "")
        return map_run[text]

    for path, text in map_text.items():
        if path in SKIP_REWRITE or is_rename_table(path):
            continue
        for match in (*PATH_LIKE.finditer(text), *JOINED_NAMES.finditer(text), *QUOTED_NAME.finditer(text)):
            quoted = match.re is not PATH_LIKE
            if match.re is QUOTED_NAME:
                old = match.group(2) if match.group(2) in map_target else ""
            else:
                old = find_run(match.group() if match.re is PATH_LIKE else "/".join(re.findall(r"[\w.-]+", match.group())))
            if not old or (quoted and PLAIN_WORD.fullmatch(old) and path.startswith(PLAIN_WORD_ROOTS)):
                continue
            start, end = text.rfind("\n", 0, match.start()) + 1, text.find("\n", match.end())
            if KEEP_OLD_NAME_MARKER not in text[start:end if end >= 0 else len(text)]:
                targets = sorted(map_target[old])
                list_found.append(PathLeftover(path, text.count("\n", 0, match.start()) + 1, old, " · ".join(targets[:3]) + (" …" if len(targets) > 3 else ""), quoted))
    return list_found


class MoveSourceCommand(Command):
    """
    소스 파일 · 폴더를 옮기고 저장소의 참조를 한 번에 고친다 — 구조 개편 단계마다 같은 방법으로 옮기려고 둔다. 이름 바꾸기는 `source_edit/rename_symbol.py`(`rename-symbol`)다.

      py -3 -m Scripts move-source Engine/Object/SceneAnimation=Engine/Animation/Scene Engine/A/B.h=Engine/C/B.h [--dry-run]
      py -3 -m Scripts move-source --base . cmake/Engine=cmake/Modules/Build
      py -3 -m Scripts move-source --base . --pairs-file <파일> [--dry-run]   (쌍이 수백 개일 때 — 한 줄에 old=new 하나)

    move-source: 경로는 `Source/` 기준(폴더면 안의 파일 전부, 하위 폴더 포함). `--base .` 이면 저장소 루트 기준(`cmake/` · `Config/` 처럼 Source 밖 파일). 하는 일:
      1. `git mv`
      2. 추적 중인 텍스트 파일(Source · Tools · cmake · Scripts · docs · 스킬 · 최상위 CMake)에서 옮긴 파일의 전체 경로(`Engine/<폴더>/<파일>`)와
         폴더 접두어(`Engine/<폴더>/` — CMake 정규식 · 주석)를 새 경로로. `--base .` 에서 `Source/` 아래 폴더를 옮기면 `Source/` 를 뗀 글도 바꾼다
         (`GameFramework/Kits` → `Game/Framework/Kits`, 두 마디 이상만). 도구 자신과 그 테스트(`SKIP_REWRITE`)는 예시 경로라 건드리지 않는다
      3. 같은 폴더 짧은 include(`#include "Y.h"`)가 옮긴 뒤 다른 폴더를 가리키게 되면 전체 경로로
      4. 폴더 없이 적은 옛 파일 이름(설명 글의 `X.h` — 옮긴 뒤 같은 이름 파일이 없을 때만)과 CMake 파일이 제 폴더 기준으로 적은 상대 경로(`${CMAKE_CURRENT_SOURCE_DIR}/Resources/App.rc` · `Resources/App.rc`)를 새 자리로(`rewrite_cmake_relative`)
      5. 고친 C++ 파일을 clang-format 으로(include 순서 · 묶음 · 정렬 칸)
      6. `--base .` 에서 include 뿌리(`Source/` · `Test/`)를 건너는 헤더는 include 글도 바꾼다(`Core/<옛 폴더>/<파일>` → `<새 폴더>/<파일>`, `map_include_paths`)
      7. 층 표(`Config/Build/Layers/*.toml` · `Scripts/common/LayerGrid.toml`)의 모듈 폴더 기준 키(EngineLayers 의 `Reflection/X.h`)와 한 마디 폴더 이름(TargetLayers · LayerGrid 의 `App`)을
         새 자리로(`rewrite_layer_tables`). 새 자리가 표의 기준 폴더 밖이면 경고한다. 파이썬 표의 한 마디 폴더 이름(`MODULE_ROOT_FOLDER` 값 · `NAME_GUARDS` 키)도 같이 바꾼다
      8. 최상위 폴더를 옮기면 `.clang-format` 의 include 묶음(`'^"App/'`)을 새 최상위 이름으로. 그 이름의 묶음이 이미 있으면 경고한다
      9. 에디터 View 허용 폴더(EditorLayers `[panelViewAllowedFolders]`)의 일부만 옮겨 새 폴더가 목록 밖이면 경고한다(목록에 더하지는 않는다)
    `--dry-run` 은 같은 계획(`plan_moves`)을 메모리에서 돌려, 고칠 글 파일 수와 고친 뒤에도 옮겨 간 경로 조각 · 이름이 남는 줄(손으로 볼 곳)을 찍는다.
    형식 이름과 함께 바꾸면 `rename-symbol --pairs` 에 경로 줄을 섞어 적는다(같은 계획을 쓴다).
    """

    name = "move-source"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("pair", nargs="*", help="--base 기준 old=new (파일 또는 폴더)")
        parser.add_argument("--pairs-file", type=Path, help="old=new 를 한 줄에 하나씩 적은 파일(명령줄 쌍에 더한다)")
        parser.add_argument("--base", default=SOURCE_FOLDER, help=f"경로의 기준 폴더(저장소 루트 기준, 기본 {SOURCE_FOLDER} — 루트는 `.`)")
        parser.add_argument("--dry-run", action="store_true",
                            help="옮기지 않고 옮길 파일 목록, 고칠 글 파일 수, 고친 뒤에도 옛 경로 · 이름이 남는 줄(손으로 볼 곳)을 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        source = root / args.base   # pathlib 가 `.` 을 접는다
        base_prefix = "" if source == root else source.relative_to(root).as_posix() + "/"
        list_pair = [*args.pair, *(read_pairs_file(args.pairs_file) if args.pairs_file else [])]
        if not list_pair:
            output.problem(Problem("old=new 쌍이 없다(명령줄 또는 --pairs-file)"))
            return ExitCode.USAGE_ERROR
        map_file, list_problem = expand_moves(source, list_pair)
        list_problem += [problem for _, problem in find_target_problems(source, map_file)]
        list_move = order_moves(map_file)
        if list_move is None:
            list_problem.append("파일들이 서로의 자리로 옮겨 간다 — 두 번으로 나눠 옮긴다")
        if list_problem:
            for problem in list_problem:
                output.problem(Problem(problem))
            output.add_summary("아무것도 옮기지 않았다")
            return ExitCode.FAILURE
        list_folder_prefix = _list_folder_prefixes(list_pair, source)
        map_text = {path.relative_to(root).as_posix(): read_text(path) for path in list_tracked_text(root)}
        plan = plan_moves(root, base_prefix, map_file, list_folder_prefix, map_text)
        map_moved = {base_prefix + old: base_prefix + new for old, new in map_file.items()}
        if args.dry_run:
            for old, new in map_file.items():
                output.data(f"{old} -> {new}")
            list_left = find_path_leftovers([map_moved.get(file, file) for file in list_tracked_files(root)], map_moved, {**map_text, **plan.map_text})
            for left in list_left:
                output.data(f"[move-source] 남음 {left.path}:{left.line}: {'문자열 ' if left.quoted else ''}{left.old} (간 곳: {left.targets})")
            for warning in plan.list_warning:
                output.data(f"[move-source] 경고: {warning}")
            output.data(f"[move-source] 미리보기: 파일 {len(map_file)} 개를 옮기고 글 파일 {len(plan.map_text)} 개를 고친다 · 옛 경로 · 이름이 남는 자리 {len(list_left)} 곳 · 경고 {len(plan.list_warning)} 개")
            return ExitCode.PASSED

        for old, new in list_move:
            move_tracked_file(root, f"{base_prefix}{old}", f"{base_prefix}{new}")
        for old, text in plan.map_text.items():
            write_text(root / map_moved.get(old, old), text)
        remove_empty_folders(root, map_moved)

        from lint.lint import filter_cpp_format_targets, run_clang_format_batch

        list_changed_cpp = sorted(root / map_moved.get(old, old) for old in plan.map_text if Path(old).suffix.lower() in CPP_SUFFIX)
        run_clang_format_batch(filter_cpp_format_targets(list_changed_cpp, root), cwd=root)  # 경로가 바뀌면 include 순서와 정렬 칸이 어긋난다
        for warning in plan.list_warning:
            output.step(f"[move-source] 경고: {warning}")
        output.add_summary(f"{len(map_file)} 파일을 옮기고 C++ {len(list_changed_cpp)} 파일의 참조 · include 순서를 고쳤다")
        return ExitCode.PASSED
