"""
소스 파일 · 폴더를 옮기고 저장소의 참조를 한 번에 고친다 — 구조 개편 단계마다 같은 방법으로 옮기려고 둔다. 이름 바꾸기는 `refactor/rename_symbol.py`(`rename-symbol`)다.

  py -3 -m Scripts move-source Engine/Object/SceneAnimation=Engine/Animation/Scene Engine/A/B.h=Engine/C/B.h [--dry-run]
  py -3 -m Scripts move-source --base . cmake/Engine=cmake/Modules/Build
  py -3 -m Scripts move-source --base . --pairs-file <파일> [--dry-run]   (쌍이 수백 개일 때 — 한 줄에 old=new 하나)
  py -3 -m Scripts move-source --base . --test-root [--dry-run]          (테스트를 맨 위 `Test/` 로. 옛 자리에 새 테스트가 생기면 다시 돌린다)

move-source: 경로는 `Source/` 기준(폴더면 안의 파일 전부, 하위 폴더 포함). `--base .` 이면 저장소 루트 기준(`cmake/` · `Config/` 처럼 Source 밖 파일). 하는 일:
  1. `git mv`
  2. 추적 중인 텍스트 파일(Source · Tools · cmake · Scripts · docs · 스킬 · 최상위 CMake)에서 옮긴 파일의 전체 경로(`Engine/X/Y.h`)와
     폴더 접두어(`Engine/X/` — CMake 정규식 · 주석)를 새 경로로
  3. 같은 폴더 짧은 include(`#include "Y.h"`)가 옮긴 뒤 다른 폴더를 가리키게 되면 전체 경로로
  4. 폴더 없이 적은 옛 파일 이름(설명 글의 `X.h` — 옮긴 뒤 같은 이름 파일이 없을 때만)과 CMake 파일이 제 폴더 기준으로 적은 상대 경로(`${CMAKE_CURRENT_SOURCE_DIR}/Resources/App.rc` · `Resources/App.rc`)를 새 자리로(`rewrite_cmake_relative`)
  5. 고친 C++ 파일을 clang-format 으로(include 순서 · 묶음 · 정렬 칸)
  6. `--base .` 에서 include 뿌리(`Source/` · `Test/`)를 건너는 헤더는 include 글도 바꾼다(`Core/TestFramework/X.h` → `Framework/X.h`, `map_include_paths`)
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

from common.command import Command, ScriptContext
from common.exit_code import ExitCode
from common.git import list_tracked_files, move_tracked_file
from refactor.rename_files import CPP_SUFFIX, C_LIKE_SUFFIX, TEXT_SUFFIX, list_tracked_text, read_text, rewrite_unmarked_lines, write_text

BARE_INCLUDE = re.compile(r'^(\s*#\s*include\s*")([^"/]+)(")', re.M)


def expand_moves(source: Path, list_pair: list[str]) -> dict[str, str]:
    """`old=new` 쌍을 파일 단위 사상(Source 기준 posix 경로)으로 편다. 없는 원본 · 이미 있는 대상은 오류다."""
    map_file: dict[str, str] = {}
    for pair in list_pair:
        old, sep, new = pair.partition("=")
        if not sep or not old or not new:
            raise ValueError(f"'{pair}' 은 old=new 모양이 아니다")
        old, new = old.strip("/"), new.strip("/")
        old_path = source / old
        if old_path.is_file():
            map_file[old] = new
        elif old_path.is_dir():
            for file in sorted(p for p in old_path.rglob("*") if p.is_file()):
                relative = file.relative_to(old_path).as_posix()
                map_file[f"{old}/{relative}"] = f"{new}/{relative}"
        else:
            raise FileNotFoundError(f"{old_path} 이 없다")
    map_old_of_new: dict[str, str] = {}
    for old, new in map_file.items():
        if (source / new).exists():
            raise FileExistsError(f"{source / new} 이 이미 있다")
        if new in map_old_of_new:   # 폴더를 펼치면 두 원본이 한 대상으로 모일 수 있다(`A/Tests/B/x` 와 `A/B/Tests/x` → `…/A/B/x`)
            raise FileExistsError(f"{map_old_of_new[new]} 와 {old} 가 같은 {new} 로 간다")
        map_old_of_new[new] = old
    return map_file


# include 뿌리(빌드의 include 경로, 루트 CMakeLists.txt 의 sw_public_source_includes). 헤더의 include 글은 뿌리 뒤 경로다.
INCLUDE_ROOTS = ("Source/", "Test/")
HEADER_SUFFIX = (".h", ".hpp", ".inl")


def map_include_paths(map_file: dict[str, str]) -> dict[str, str]:
    """저장소 기준 이동(`--base .`)에서 include 뿌리를 건너는 헤더의 include 글 사상 — `Source/Core/TestFramework/X.h` → `Test/Framework/X.h` 면
    (`Core/TestFramework/X.h`, `Framework/X.h`). 뿌리가 같으면 뿌리 뒤 경로가 그대로 바뀐 것이라 같은 식으로 받는다."""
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


# 테스트 뿌리로 옮기는 폴더(저장소 기준). 옛 자리가 없으면(이미 옮겼으면) 건너뛴다.
TEST_ROOT_FOLDER_PAIRS = (("Source/Core/TestFramework", "Test/Framework"), ("IntegrationTests", "Test/Integration"))
OLD_TEST_FOLDER = "Tests"


def list_test_root_pairs(list_tracked: list[str], set_existing_folder: set[str]) -> list[str]:
    """
    테스트를 맨 위 `Test/` 로 옮기는 `old=new` 쌍(`--base .`). `Source/<경로>/Tests` 는 `Test/Unit/<경로>` 로, 테스트 틀 · 통합 테스트 폴더는 `TEST_ROOT_FOLDER_PAIRS` 대로 간다.
    @p list_tracked 는 추적 파일(저장소 기준 posix), @p set_existing_folder 는 지금 있는 폴더다. 옮긴 뒤 다시 돌리면 옛 자리에 새로 생긴 테스트(합칠 갈래가 더한 것)만 잡는다.
    `Tests` 쌍은 폴더 쌍 뒤에 둔다. `Source/Core/TestFramework/Tests` 는 틀 폴더 쌍이 펼친 것을 뒤 쌍이 덮어 `Test/Unit/Core/TestFramework` 로 간다.
    """
    list_pair = [f"{old}={new}" for old, new in TEST_ROOT_FOLDER_PAIRS if old in set_existing_folder]
    set_test_folder: set[str] = set()
    for path in list_tracked:
        parts = path.split("/")
        if parts[0] == "Source" and OLD_TEST_FOLDER in parts[1:-1]:
            set_test_folder.add("/".join(parts[:parts.index(OLD_TEST_FOLDER, 1) + 1]))
    for folder in sorted(set_test_folder):
        list_pair.append(f"{folder}=Test/Unit/{folder[len('Source/'):-len('/' + OLD_TEST_FOLDER)]}")
    return list_pair


def folder_prefixes(list_pair: list[str], source: Path) -> list[tuple[str, str]]:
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
        if not (source / old_target).is_file():
            return match.group(0)  # pch.h · 생성 헤더처럼 이 폴더 밖에서 풀리는 이름
        new_target = map_file.get(old_target, old_target)
        if new_target.rpartition("/")[0] == new_folder:
            return match.group(0)
        return f"{match.group(1)}{new_target}{match.group(3)}"

    return BARE_INCLUDE.sub(replace, text)


def list_renamed_file_stem(source: Path, map_file: dict[str, str]) -> list[tuple[str, str]]:
    """이름을 바꾼 설정 · 데이터 파일(C 계열 · 파이썬 밖)의 줄기 쌍 — `Config/Server/Old.json` → `Config/Server/New.json` 이면 (`Config/Server/Old`, `Config/Server/New`).
    곁 이름(`Old.online.json` — `OnlineServerConfig::makeConfigPath`)과 확장자 없는 이름(`"Config/Server/Old"`)이 같은 줄기로 적힌다.
    옛 폴더에 같은 줄기로 시작하는 옮기지 않는 파일이 있으면 그 파일을 가리키는 글이라 두지 않는다. 옮기기 전에 잰다."""
    list_stem = []
    moved_set = set(map_file)
    for old, new in map_file.items():
        old_folder, _, old_name = old.rpartition("/")
        new_folder, _, new_name = new.rpartition("/")
        old_stem, _, old_rest = old_name.partition(".")
        new_stem, _, new_rest = new_name.partition(".")
        if Path(old).suffix.lower() in C_LIKE_SUFFIX | {".py"} or old_stem == new_stem or old_rest != new_rest or not old_folder:
            continue
        list_sibling = [f"{old_folder}/{path.name}" for path in (source / old_folder).glob(f"{old_stem}.*") if path.is_file()]
        if any(sibling not in moved_set for sibling in list_sibling):
            continue
        list_stem.append((f"{old_folder}/{old_stem}", f"{new_folder}/{new_stem}"))
    return list_stem


def make_path_rule(map_file: dict[str, str], list_folder_prefix: list[tuple[str, str]], root_base: bool = False,
                   list_stem: list[tuple[str, str]] = ()) -> tuple[re.Pattern[str], object]:
    """파일 경로 · 폴더 접두어를 한 번 훑기 규칙 하나로 묶는다(긴 것 먼저).
    차례로 적용하면 앞 규칙이 바꾼 글을 뒤 규칙이 다시 바꿨다 — 폴더를 자기 아래로 옮기면(`A=A/Server`) 파일 규칙이 만든 `A/Server/X.h` 를
    폴더 규칙 `A/` 가 다시 `A/Server/Server/X.h` 로 바꿨다. 정규식 하나의 sub 는 바꾼 자리를 다시 보지 않는다.
    전체 경로는 낱말 경계로 — `Engine/A/B.h` 가 `MyEngine/A/B.h` 안에서 바뀌지 않게(`Source/Engine/A/B.h` 처럼 앞에 `/` 가 오는 것은 바꾼다)."""
    map_new: dict[str, str] = {}
    list_alternative: list[tuple[int, str]] = []
    for old, new in map_file.items():
        map_new[old] = new
        list_alternative.append((len(old), re.escape(old) + r"(?![\w.])"))
    for old, new in list_folder_prefix:
        map_new[old] = new
        list_alternative.append((len(old), re.escape(old)))
        bare_old = old.rstrip("/")
        if "/" in bare_old:   # 끝 `/` 없는 폴더 이름(`<item>Source/Games/Old</item>` — 로컬라이제이션 codeRoots). 한 낱말 폴더(`Engine`)는 일반 낱말과 겹쳐 두지 않는다
            map_new[bare_old] = new.rstrip("/")
            list_alternative.append((len(bare_old), re.escape(bare_old) + r"(?![\w./-])"))
    for old, new in list_stem:
        map_new[old] = new
        list_alternative.append((len(old), re.escape(old) + r"(?=\.[\w-]|[^\w./-]|$)"))   # 곁 이름 · 확장자 없는 이름 — 같은 줄기의 파일 경로 자체는 위의 긴 규칙이 먼저 받는다
    list_alternative.sort(key=lambda item: -item[0])
    # 루트 기준 경로(`cmake/Modules/…`)는 바깥 경로 가운데(`emscripten/cmake/Modules/Platform/`)와 겹친다 — `낱말/` 뒤는 받지 않고 `${ROOT}/` 뒤만 받는다.
    # Source 기준은 `Source/Engine/…` 처럼 앞에 폴더가 붙는 것이 정상이라 그대로 둔다.
    root_guard = r"(?<![\w.-]/)" if root_base else ""
    pattern = re.compile(r"(?<![\w.-])" + root_guard + "(?:" + "|".join(part for _, part in list_alternative) + ")")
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
        pattern = re.compile(r"(\$\{CMAKE_CURRENT_SOURCE_DIR\}/|(?<=[\s\"(]))" + re.escape(relative_old) + r"(?=[\s\")]|$)", re.M)
        text = pattern.sub(lambda match, relative_new=relative_new: match.group(1) + relative_new, text)
    return text


def rewrite_own_file_tag(text: str, old_name: str, new_name: str) -> str:
    """옮긴 파일 자신의 머리 `@file <이름>`(폴더 없이 적은 것)을 새 이름으로 — 다른 파일의 같은 이름은 보지 않는다."""
    return re.sub(r"(@file\s+)" + re.escape(old_name) + r"(?![\w.])", lambda match: match.group(1) + new_name, text)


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
    pattern = re.compile(r"(?<![\w/.])(" + "|".join(map(re.escape, sorted(map_name, key=len, reverse=True))) + r")(?![\w.])")
    return pattern, lambda match: map_name[match.group(1)]


def make_file_tag_rules(map_file: dict[str, str]) -> list[tuple[re.Pattern[str], object]]:
    """`@file` 은 최상위 폴더 없이 적은 곳도 있다(`@file Utility/X.h`). 폴더가 하나 남는 것만 받는다 — 최상위 폴더를 옮기면(`IntegrationTests/CMakeLists.txt`)
    남는 것이 파일 이름뿐이라 다른 폴더의 같은 이름(뿌리의 `@file CMakeLists.txt`)까지 바꿨다."""
    list_rule = []
    for old, new in map_file.items():
        short_old = old.partition("/")[2]
        if "/" in short_old:
            list_rule.append((re.compile(r"(@file\s+)" + re.escape(short_old) + r"\b"), lambda match, new=new: match.group(1) + new))
    return list_rule


class MoveSourceCommand(Command):
    name = "move-source"
    help = "소스 파일 · 폴더를 옮기고 include · CMake · 문서 참조를 고친다(Source 기준 old=new)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("pair", nargs="*", help="--base 기준 old=new (파일 또는 폴더)")
        parser.add_argument("--pairs-file", type=Path, help="old=new 를 한 줄에 하나씩 적은 파일(명령줄 쌍에 더한다)")
        parser.add_argument("--test-root", action="store_true",
                            help="테스트를 맨 위 Test/ 로 옮기는 쌍을 더한다(--base . 와 함께. Source/**/Tests · Core/TestFramework · IntegrationTests). 다시 돌려도 된다")
        parser.add_argument("--base", default="Source", help="경로의 기준 폴더(저장소 루트 기준, 기본 Source — 루트는 `.`)")
        parser.add_argument("--dry-run", action="store_true", help="옮길 파일 목록만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        source = root / args.base   # pathlib 가 `.` 을 접는다
        base_prefix = "" if source == root else source.relative_to(root).as_posix() + "/"
        list_pair = [*args.pair, *(read_pairs_file(args.pairs_file) if args.pairs_file else [])]
        if args.test_root:
            if base_prefix != "":
                print("[move-source] --test-root 는 --base . 와 함께 쓴다")
                return ExitCode.USAGE_ERROR
            set_existing = {old for old, _ in TEST_ROOT_FOLDER_PAIRS if (root / old).is_dir()}
            list_pair += list_test_root_pairs(list_tracked_files(root, "Source"), set_existing)
            if not list_pair:
                print("[move-source] 옮길 테스트가 없다(이미 Test/ 에 있다)")
                return ExitCode.PASSED
        if not list_pair:
            print("[move-source] old=new 쌍이 없다(명령줄 또는 --pairs-file)")
            return ExitCode.USAGE_ERROR
        map_file = expand_moves(source, list_pair)
        # 폴더 접두어는 옮기기 전에 잰다 — 옮긴 뒤에는 옛 폴더가 없어 규칙이 비고, 폴더 이동의 설정 · 문서 경로(`Source/X/Old/`)가 그대로 남았다.
        list_folder_prefix = folder_prefixes(list_pair, source)
        list_stem = list_renamed_file_stem(source, map_file)
        map_include = map_include_paths(map_file) if base_prefix == "" else {}
        if args.dry_run:
            for old, new in map_file.items():
                print(f"{old} -> {new}")
            for old, new in map_include.items():
                print(f"include {old} -> {new}")
            print(f"[move-source] 파일 {len(map_file)} · include 글 {len(map_include)}")
            return ExitCode.PASSED

        # 짧은 include 는 옮기기 전 자리에서 풀어야 하므로 내용 재작성을 먼저 계산한다.
        map_moved_text: dict[str, str] = {}
        for old, new in map_file.items():
            path = source / old
            if path.suffix.lower() in CPP_SUFFIX:
                text = rewrite_bare_includes(read_text(path), old.rpartition("/")[0], new.rpartition("/")[0], source, map_file)
                map_moved_text[new] = rewrite_own_file_tag(text, Path(old).name, Path(new).name)
        list_neighbour_text: dict[Path, str] = {}
        moved_set = set(map_file)
        for path in list_tracked_text(root):
            relative = path.relative_to(source).as_posix() if path.is_relative_to(source) else None
            if relative is None or relative in moved_set or path.suffix.lower() not in CPP_SUFFIX:
                continue
            folder = relative.rpartition("/")[0]
            text = read_text(path)
            rewritten = rewrite_bare_includes(text, folder, folder, source, map_file)
            if rewritten != text:
                list_neighbour_text[path] = rewritten

        for old, new in map_file.items():
            move_tracked_file(root, f"{base_prefix}{old}", f"{base_prefix}{new}")
        for new, text in map_moved_text.items():
            write_text(source / new, text)
        for path, text in list_neighbour_text.items():
            write_text(path, text)
        for old in map_file:
            folder = (source / old).parent
            while folder != source and folder.is_dir() and not any(folder.iterdir()):
                folder.rmdir()
                folder = folder.parent

        # include 글(뿌리 뒤 경로)은 저장소 기준 경로보다 짧아 같은 규칙 안에서 긴 것 먼저로 겨룬다 — `Source/Core/X.h` 안의 `Core/X.h` 는 앞의 긴 경로가 먼저 받는다.
        list_rule = [make_path_rule({**map_include, **map_file}, list_folder_prefix, root_base=base_prefix == "", list_stem=list_stem)]
        list_rule += make_file_tag_rules(map_file)
        bare_rule = make_bare_name_rule(map_file, {path.name for path in list_tracked_text(root, CPP_SUFFIX)})
        list_rule += [bare_rule] if bare_rule is not None else []
        changed_cpp_set = {source / new for new in map_moved_text} | set(list_neighbour_text)
        # 옮긴 파일은 새 자리로 훑는다 — 훑는 뿌리 자체를 옮기면(`Test` → `IntegrationTests`) 뿌리 목록에 새 이름이 없어 그 안의 참조가 그대로 남았다.
        list_moved_text = [source / new for new in map_file.values() if Path(new).suffix.lower() in TEXT_SUFFIX]
        for path in sorted(set(list_tracked_text(root)) | set(list_moved_text)):
            text = read_text(path)
            def rewrite_paths(part: str) -> str:
                for pattern, replacement in list_rule:
                    part = pattern.sub(replacement, part)
                return part

            rewritten = rewrite_unmarked_lines(text, rewrite_paths)
            if (path.suffix.lower() == ".cmake" or path.name == "CMakeLists.txt") and path.is_relative_to(source):
                cmake_folder = path.parent.relative_to(source).as_posix()
                rewritten = rewrite_cmake_relative(rewritten, "" if cmake_folder == "." else cmake_folder, map_file)
            if rewritten != text:
                write_text(path, rewritten)
                if path.suffix.lower() in CPP_SUFFIX:
                    changed_cpp_set.add(path)
        list_changed_cpp = sorted(changed_cpp_set)

        from lint.format_files import run_clang_format_batch

        run_clang_format_batch(list_changed_cpp, cwd=root)  # 경로가 바뀌면 include 순서와 정렬 칸이 어긋난다
        print(f"[move-source] {len(map_file)} 파일을 옮기고 C++ {len(list_changed_cpp)} 파일의 참조 · include 순서를 고쳤다")
        return ExitCode.PASSED
