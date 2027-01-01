"""
Scripts/lint/rules/file_rules.py

파일 하나의 자리 · 꼴을 보는 규칙 — 파일 자리(`folder-layout`), CMake 함수 보임 · 로그 머리 · 경로 대소문자, 문서 꼴(`docs-shape`), JSON 겹친 키, 병합 충돌 표지.
"""

from __future__ import annotations

import bisect
import functools
import json
import posixpath
import re
from typing import AbstractSet, Any, Callable, Iterable, Mapping, Sequence

from common.command_output import Problem
from common.config_file import DuplicateKeyError, reject_duplicate_keys, require_table
from common.cpp_text import get_line_of
from common.host_platform import PLATFORM_FOLDER_RULE, list_platform_folders
from common.layer_rules import TARGET_FOLDER_FILE
from common.project_constants import CPP_PAIR_SUFFIXES, DEV_FOLDERS_FILE, ENGINE_CPP_SUFFIXES, NEXT_DOCUMENT, ONLINE_KIT_ROOT
from common.project_paths import DEV_FOLDER, SKIP_THIRD_PARTY, SOURCE_FOLDER, SOURCE_ROOT, TEST_ROOT, UNIT_TEST_ROOT, collect_folders, find_module_path, is_test_path
from common.repo_index import LintScope, expand_facts, fold_facts, get_repo_digest, list_repo_files, list_repo_folders, open_facts, read_staged_renames, read_text
from lint.lint_rule import Baseline, ExceptionTable, LintRule, SourceFile
from lint.source_facts import is_cmake_path, split_words


# ------------------------------------------------------------------------------
# 파일 자리 규칙(`docs/agents/FolderLayout.md` 4 절)을 경로로 막는다 — 표는 `Scripts/lint/tables/FolderLayout.json`.
#   1. 잡동사니 폴더 이름(`Util` · `Utility` · `Helpers` · `Misc` …) 금지 — 하는 일(Encoding · Algorithm · Hash …)로 묶는다.
#      최상위 층 이름(`_layerOnlyFolderNames` — Foundation)도 층 안 폴더 이름으로 쓰지 않는다(`Runtime` 안의 `Foundation` 폴더가 층 `Foundation` 과 겹쳤다).
#      같은 일의 다른 낱말 · 복수형(`_folderSynonyms` — `Debug` · `Widgets`)과 `Platform/<OS>/`(플랫폼 폴더 이름은 `TargetPlatform.cmake` 의 표에서 읽는다)도 막는다.
#   2. 기능 폴더의 `Component/` 에는 컴포넌트(`*Component` · 허용 끝말)만 — 씬 서비스 · 질의 · 검사는 `<기능>/Scene/`.
#   3. 잡동사니 파일 줄기(`_bannedFileStems` — 끝 낱말이 `Types` · `Support` · `Defines` · `Helpers` · `Misc`) 금지 — 파일 이름은 내용으로. 온라인 키트의 `<Kit>Types.h` 와 그 테스트 `Test<Kit>Types.cpp` 만 뼈대가 짓는 자리다.
#   4. 파일 이름 = 주 형식: `X.h` 는 형식 · 이름공간 · 별칭 `X` 를 선언하고(인터페이스는 `IX.h`), 짝 헤더 없는 `X.cpp` 는 `X`(또는 `X` 의 앞머리 형식)의 멤버를 정의하거나
#      진입점(`main` · 테스트 케이스)이다. `*Fwd.h` · `*Macros.h` · `pch.h` · 생성 파일 · `<Kit>Types.h` 는 뺀다. 여러 형식을 일부러 모은 헤더는 `_multiTypeHeaders` 에 까닭과 함께.
#      파일 이름으로 형식을 찾는다(언리얼 · 유니티도 형식 하나에 파일 하나) — `ParserDefines` · `AppearanceTypes` 처럼 이름이 내용을 말하지 못한 파일이 쌓였다(2026-11-27 이름 점검).
#
# 왜 린트인가. 폴더 자리는 형식이 말하지 못한다. 기준표 없이 "처음 쓰는 쪽" · 이름 낱말로 자리를 정해 RegistrationList(String 폴더) · StringUtil(Container) 같은
# 어긋남이 쌓였다(2026-11-08 전수 조사). 1 · 2 · 3 은 경로만, 4 는 헤더 · .cpp 글을 본다.
# 3 · 4 의 지금 위반은 기준선(`Scripts/lint/tables/FolderLayoutBaseline.json`, 파일 → 종류 → 수)에 두고 새 파일만 멈춘다. 줄면 `--ratchet`, 올리는 것은 통합의 `--accept` 뿐이다.
#   5. 구성이 빼는 폴더의 자리 표(`Config/Build/DevFolders.json` · `TargetFolders.json`)가 실제 폴더와 맞는다: `Source/` 의 `Dev/` · `Client/` · `Server/` · `Headless/` 는
#      표가 연 자리에만 있고, 표의 줄은 있는 폴더를 가리킨다. CMake(`ExcludedSources.cmake`)는 같은 표로 빼는 정규식만 만든다. 표 밖 `Dev/` 를 배포가 조용히 짓지 않게
#      커밋에서 막는다(구성마다 소스 트리 전체를 다시 훑지 않는다). 표 줄 검사는 저장소 전체 · 표를 고친 커밋 · `Source/` 에서 지운 파일이 있는 커밋에서 돈다.
#   6. `Engine`(과 테스트 거울) 최상위에는 분류 폴더만, 형제 폴더 이름에 `Core` · `Notify` 를 붙인 평행 폴더 금지(`AnimationCore` 가 `Animation` 곁에 섰다).
# ------------------------------------------------------------------------------
BASELINE_COMMENT = ("folder-layout 의 기준선 — 파일 → 종류(main-type: 파일 이름 = 주 형식, stem:<낱말>: 잡동사니 파일 줄기) → 수. 새 파일만 멈춘다. "
                    "줄면 `py -3 -m Scripts lint folder-layout --ratchet`, 올리는 것은 통합의 `--accept <파일 · 폴더>` 뿐이다(손으로 고치지 않는다).")
MAIN_TYPE_SKIP_SUFFIXES = ("Fwd", "Macros", "API", "Exports")   # API · Exports: 모듈 C-ABI 표 · 진입점 매크로 헤더(`GameAPI.h` · `GameModuleExports.h`)
KEPT = "kept"   # inspect 줄 종류 — 예외 칸이 판정을 막았다(기준선에 세지 않고 낡은 예외 판정에만 쓴다)
NO_HEADER = "noHeader:"   # inspect 줄 종류 앞머리 — 짝 헤더가 없을 때만 남는 .cpp 줄(`FolderLayoutRule.resolve_rows`)
#: 진입점 — 테스트 자식 프로세스 역할(`SW_TEST_CHILD_ROLE`)도 테스트 실행기가 부르는 진입점이다
ENTRY_POINT = re.compile(r"\b(?:w?main|WinMain|wWinMain|android_main)\s*\(|\bSW_TEST_(?:CASE(?:_\w+)?|CHILD_ROLE)\s*\(")
# 이름을 박은 정규식은 파일마다 새로 컴파일된다(파일 줄기가 저마다 다르다) — 선언 이름을 모두 모아 집합으로 묻는다
DECLARED_CHAIN = re.compile(r"\b(?:class|struct|union|enum(?:\s+class|\s+struct)?|namespace)\s+(?:(?:SW_\w+(?:\s*\([^)]*\))?|alignas\s*\([^)]*\)|\[\[[^\]]*\]\])\s+)*((?:\w+::)*\w+)")
USING_ALIAS = re.compile(r"\busing\s+(\w+)\s*=")
TRAILING_ALIAS = re.compile(r"\btypedef\b[^;]*?\b(\w+)\s*;")
CONSTANT_NAMESPACE = re.compile(r"\bnamespace\s+(?:\w+::)*constant\b")
MEMBER_OWNER = re.compile(r"\b(\w+)::")
#: (표, 칸, 그 칸이 여는 폴더 이름) — ExcludedSources.cmake 의 `sw_read_source_folder_table`(SourceFolderTable.cmake) 호출과 같은 넷
SOURCE_FOLDER_SECTIONS = ((DEV_FOLDERS_FILE, "_devFolderAllowed", DEV_FOLDER), (TARGET_FOLDER_FILE, "_clientOnlyFolders", "Client"),
                          (TARGET_FOLDER_FILE, "_serverOnlyFolders", "Server"), (TARGET_FOLDER_FILE, "_dedicatedServerOnlyFolders", "Headless"))
ENGINE_FOLDER_SECTION = "_serverExcludedEngineFolders"   # 전용 서버가 통째로 짓지 않는 엔진 폴더(TargetFolders.json)
PLATFORM_WRAPPER_FOLDER = "Platform"   # 플랫폼 폴더(`<OS>/`)를 한 겹 더 싸던 이름 — 구성은 경로 어디든 `/<OS>/` 로 걸러 깊이가 달라도 지어졌다
SINGLE_FOLDER_SUFFIXES = (*ENGINE_CPP_SUFFIXES, ".java", ".js")   # 폴더 모양을 셀 때의 코드 파일 — 매니페스트 · CMakeLists 는 세지 않는다


def _is_online_kit_types(path: str) -> bool:
    """온라인 키트 뼈대가 짓는 `<Kit>/…/<Kit>Types.h` 이거나 그 테스트 `Test<Kit>Types.cpp` 인가(테스트 이름은 테스트하는 파일 이름을 따른다)."""
    module_path = find_module_path(path)   # `Test/Unit/<경로>` 는 `Source/<경로>` 와 같은 자리로 읽는다
    online_kit_module_root = ONLINE_KIT_ROOT[len(SOURCE_ROOT):]
    if module_path is None or not module_path.startswith(online_kit_module_root):
        return False
    kit = module_path[len(online_kit_module_root):].split("/")[0]
    return _get_stem(path) in (f"{kit}Types", f"Test{kit}Types")


def _get_stem(path: str) -> str:
    return path.rsplit("/", 1)[-1].split(".")[0]


def _find_banned_stem(path: str, banned: Mapping[str, str]) -> str | None:
    """끝 낱말이 금지 줄기인 파일 이름이면 그 낱말."""
    words = split_words(_get_stem(path))
    if words and words[-1] in banned and not _is_online_kit_types(path):
        return words[-1]
    return None


def _is_main_type_target(path: str) -> bool:
    """파일 이름 = 주 형식 판정을 받는 파일인가 — Source 의 .h · .cpp(생성 · pch · Fwd · Macros · 온라인 키트 Types 제외)."""
    name = path.rsplit("/", 1)[-1]
    stem = _get_stem(path)
    return (find_module_path(path) is not None and path.endswith(CPP_PAIR_SUFFIXES) and name.count(".") == 1 and stem != "pch"
            and not stem.endswith(MAIN_TYPE_SKIP_SUFFIXES) and not _is_online_kit_types(path))


def _collect_declared_names(code: str) -> set[str]:
    """글이 선언하는 형식 · 이름공간 · 별칭 이름(`A::B` 는 둘 다)."""
    set_name = {part for chain in DECLARED_CHAIN.findall(code) for part in chain.split("::")}
    set_name.update(USING_ALIAS.findall(code))
    set_name.update(TRAILING_ALIAS.findall(code))
    return set_name


def _declares_main_type(stem: str, code: str) -> bool:
    """헤더 글이 형식 · 이름공간 · 별칭 @p stem 을 선언하는가. `<X>Constants.h` 는 층의 상수 이름공간 `constant` 가 주인이다(`_bannedFileStems` 의 Defines 안내가 가리키는 자리)."""
    if stem.endswith("Constants") and CONSTANT_NAMESPACE.search(code):
        return True
    return stem in _collect_declared_names(code)


def _defines_owner_members(stem: str, code: str) -> bool:
    """짝 헤더 없는 .cpp 가 형식 @p stem 을 정의하거나, 그 앞머리 · 꼬리 형식(`CodeGenerator` ← `CodeGeneratorProperty.cpp`, `Process` ← `PosixProcess.cpp`)의 멤버를 정의하거나, 진입점인가."""
    if ENTRY_POINT.search(code) or _declares_main_type(stem, code):
        return True
    words = split_words(stem)
    set_owner = {"".join(words[:count]) for count in range(1, len(words) + 1)} | {"".join(words[count:]) for count in range(len(words))}
    return not set_owner.isdisjoint(MEMBER_OWNER.findall(code))


def _find_main_type_problem(path: str, code: str, has_header: bool, registration_suffixes: Sequence[str] = ()) -> Problem | None:
    stem = _get_stem(path)
    if stem.endswith(tuple(registration_suffixes)):   # 등록 파일(`<X>Watches` · `<X>DevCommands` · `<X>SelfTests` …)은 등록하는 것으로 이름 짓는다
        return None
    if path.endswith(".h") and not _declares_main_type(stem, code):
        return (Problem(f"헤더 이름 '{stem}' 와 같은 형식 · 이름공간을 선언하지 않는다 — 파일을 주 형식 이름으로 바꾸거나, 주 형식이 없으면 쓰는 주인 헤더로 합친다"
                        f"(작은 형식은 한 헤더에 함께 둔다, FolderLayout 4 절)", path))
    if path.endswith(".cpp") and not has_header and not _defines_owner_members(stem, code):
        return Problem(f"짝 헤더가 없는데 '{stem}'(또는 그 앞머리) 형식의 멤버도 진입점도 없다 — 정의하는 형식 이름으로 바꾼다(FolderLayout 4 절)", path)
    return None


def _resolve_header_rows(found: Mapping[str, list[tuple[str, str]]], has_header: Callable[[str], bool]) -> dict[str, list[tuple[str, str]]]:
    """inspect 의 `NO_HEADER` 줄을 짝 헤더가 없는 .cpp 에서만 앞머리를 떼고 남긴다. 헤더는 그런 줄이 있는 파일만 묻는다."""
    def resolve(path: str, rows: list[tuple[str, str]]) -> list[tuple[str, str]]:
        if not any(category.startswith(NO_HEADER) for category, _ in rows):
            return rows
        keep = not has_header(path)
        return [(category.removeprefix(NO_HEADER), text) for category, text in rows if keep or not category.startswith(NO_HEADER)]

    return {path: resolve(path, rows) for path, rows in found.items()}


def _find_problems(list_path: list[str], table: dict, platform_folders: Sequence[str] = ()) -> list[Problem]:
    banned = {name.lower(): reason for name, reason in table["_bannedFolderNames"].items()}
    layer_only = table.get("_layerOnlyFolderNames", {})
    synonyms = table.get("_folderSynonyms", {})
    component_roots = tuple(table["_componentFolderModel"])
    component_suffixes = tuple(table["_componentSuffixes"])
    list_problem: list[Problem] = []
    seen_folder: set[str] = set()
    for relative in list_path:
        parts = relative.split("/")
        for index, folder in enumerate(parts[:-1]):
            prefix = "/".join(parts[: index + 1]) + "/"
            if prefix in seen_folder:
                continue
            if folder.lower() in banned:
                seen_folder.add(prefix)
                list_problem.append(Problem(f"잡동사니 폴더 '{folder}' — {banned[folder.lower()]}", prefix))
            elif index > 1 and folder in layer_only:   # `Source/<층>/` 자리(index 1)만 층 이름을 쓴다
                seen_folder.add(prefix)
                list_problem.append(Problem(f"'{folder}' 는 최상위 층 이름이라 층 안 폴더 이름으로 쓰지 않는다 — {layer_only[folder]}", prefix))
            elif folder in synonyms:
                seen_folder.add(prefix)
                list_problem.append(Problem(f"폴더 이름 '{folder}' — {synonyms[folder]}", prefix))
            elif folder in platform_folders and parts[index - 1] == PLATFORM_WRAPPER_FOLDER:
                seen_folder.add(prefix)
                list_problem.append(Problem(f"플랫폼 폴더 '{folder}' 는 기능 폴더 바로 아래에 둔다 — 사이의 `{PLATFORM_WRAPPER_FOLDER}/` 을 없앤다(FolderLayout 4 절)", prefix))
        if "Component" in parts[:-1] and not is_test_path(relative) and not relative.startswith(component_roots):
            stem = parts[-1].split(".")[0]
            if not stem.endswith(component_suffixes):
                list_problem.append(Problem("`Component/` 에는 컴포넌트만 — 씬 서비스 · 질의 · 검사는 `<기능>/Scene/`(FolderLayout 4 절)", relative))
    return list_problem


def _find_single_folder_problems(list_path: Sequence[str], table: Mapping[str, Any], platform_folders: Sequence[str]) -> tuple[list[Problem], set[str]]:
    """
    `Source/` 의 코드 파일만 보고 (안내, 쓴 예외 줄). 파일들 곁에 홀로 선 하위 폴더(파일 둘 이하)와 하위 폴더 하나만 든 빈 폴더를 막는다.
    구성 · 플랫폼 · 종류 폴더와 거울(`_mirrorRoots`)은 보지 않는다. 그 밖의 예외는 표 `_singleFolderExceptions`(폴더 앞머리).
    """
    exempt_names = set(table["_singleFolderExemptNames"]) | set(platform_folders)
    mirrors = tuple(table["_mirrorRoots"])
    exceptions = table["_singleFolderExceptions"]
    file_count: dict[str, int] = {}
    children: dict[str, set[str]] = {}
    for path in list_path:
        if not path.startswith(SOURCE_ROOT) or not path.endswith(SINGLE_FOLDER_SUFFIXES):
            continue
        parts = path.split("/")
        folder = "/".join(parts[:-1])
        file_count[folder] = file_count.get(folder, 0) + 1
        for index in range(1, len(parts) - 1):
            children.setdefault("/".join(parts[:index]), set()).add("/".join(parts[: index + 1]))

    list_problem: list[Problem] = []
    set_used: set[str] = set()
    for parent, set_child in sorted(children.items()):
        if parent.count("/") < 1 or len(set_child) != 1:   # `Source/<층>` 아래부터
            continue
        child = next(iter(set_child))
        parent_name, child_name = parent.rsplit("/", 1)[-1], child.rsplit("/", 1)[-1]
        if child_name in exempt_names or f"{child}/".startswith(mirrors):
            continue
        if parent not in file_count and parent_name not in exempt_names:
            folder, text = f"{parent}/", f"하위 폴더 `{child_name}/` 하나만 든 빈 폴더다"
        elif parent in file_count and child not in children and file_count[child] <= 2:
            folder, text = f"{child}/", f"파일들 곁에 홀로 선 파일 {file_count[child]} 개짜리 폴더다"
        else:
            continue
        row = next((row for row in exceptions if f"{child}/".startswith(row)), None)
        if row is not None:
            set_used.add(row)
        else:
            list_problem.append(Problem(f"{text} — 부모 폴더에 합친다(FolderLayout 4 절, 예외는 FolderLayout.json 의 _singleFolderExceptions)", folder))
    return list_problem, set_used


def _find_test_place_problems(list_path: Sequence[str], table: Mapping[str, Any]) -> tuple[list[Problem], set[str]]:
    """(안내, 쓴 예외 줄). `Test/Unit/<경로>/Test<X>.cpp` 는 `X` 의 소스가 `Source/<경로>/` 에 있어야 한다(`X` 라는 소스가 없으면 보지 않는다)."""
    map_folder: dict[str, set[str]] = {}
    for path in list_path:
        if path.startswith(SOURCE_ROOT) and path.endswith(CPP_PAIR_SUFFIXES):
            map_folder.setdefault(_get_stem(path), set()).add(path.rsplit("/", 1)[0])
    exceptions = table["_testPlacementExceptions"]
    list_problem: list[Problem] = []
    set_used: set[str] = set()
    for path in list_path:
        stem = _get_stem(path)
        if not (path.startswith(UNIT_TEST_ROOT) and path.endswith(".cpp") and stem.startswith("Test")):
            continue
        set_folder = map_folder.get(stem.removeprefix("Test"))
        if set_folder is None or SOURCE_ROOT + path[len(UNIT_TEST_ROOT):].rsplit("/", 1)[0] in set_folder:
            continue
        if path in exceptions:
            set_used.add(path)
        else:
            list_problem.append(Problem(f"테스트하는 `{stem.removeprefix('Test')}` 는 `{sorted(set_folder)[0]}/` 에 있다 — 그 거울 폴더로 옮긴다(`move-source`). "
                                        f"다른 모듈 · 위 층의 픽스처가 있어야 도는 테스트만 까닭과 함께 FolderLayout.json 의 _testPlacementExceptions 에 적는다", path))
    return list_problem, set_used


def _find_category_problems(list_path: Sequence[str], table: Mapping[str, Any], folder_exists: Callable[[str], bool]) -> list[Problem]:
    """`Engine`(과 거울) 최상위의 분류 밖 폴더, 그리고 형제 `X/` 곁의 `XCore/` · `XNotify/` 평행 폴더."""
    categories = set(table["_engineCategories"])
    suffixes = tuple(table["_parallelFolderSuffixes"])
    set_configuration = {name for _, _, name in SOURCE_FOLDER_SECTIONS}   # `Client/` 같은 구성 폴더의 자리는 5 의 표가 본다
    list_problem: list[Problem] = []
    seen_folder: set[str] = set()
    for relative in list_path:
        parts = relative.split("/")
        for index, folder in enumerate(parts[:-1]):
            parent = "/".join(parts[:index]) + "/"
            prefix = f"{parent}{folder}/"
            if prefix in seen_folder:
                continue
            seen_folder.add(prefix)
            is_top = any(parent == root or parent in {f"{root}{name}/" for name in set_configuration} for root in table["_categoryRoots"])
            if is_top and folder not in categories and folder not in set_configuration:
                list_problem.append(Problem(f"`Engine` 최상위에는 분류 폴더만 둔다 — {' · '.join(table['_engineCategories'])} 아래로 옮긴다(FolderLayout 2 절)", prefix))
            for suffix in suffixes:
                base = folder.removesuffix(suffix)
                if base and base != folder and folder_exists(f"{parent}{base}"):
                    list_problem.append(Problem(f"`{base}/` 곁의 평행 폴더다 — `{base}/{suffix}/` 로 넣는다(FolderLayout 2 절)", prefix))
    return list_problem


def _find_named_folder(path: str, name: str) -> str | None:
    """@p path 의 첫 `<name>/` 폴더까지(`Source/<폴더>/Dev/<하위>/<파일>` → `Source/<폴더>/Dev/`). 더 깊은 같은 이름 폴더는 바깥 폴더를 따른다. 없으면 None."""
    index = f"/{path}".find(f"/{name}/")
    return None if index == -1 else path[:index + len(name) + 1]


def _find_folder_table_problems(list_source: Sequence[str], tables: Mapping[str, Mapping[str, Any]], check_rows: bool) -> list[Problem]:
    """
    `Source/` 파일 @p list_source 와 자리 표 @p tables(표 경로 → JSON)를 견준다. 표 밖 `<이름>/` 폴더는 늘, 가리키는 폴더가 없는 줄은 @p check_rows 일 때만 낸다
    (@p list_source 가 저장소 전체여야 "없다" 고 말할 수 있다). 줄이 `<이름>/` 로 끝나면 그 폴더 하나, 아니면 그 아래 어느 `<이름>/` 든이다.
    """
    list_problem: list[Problem] = []
    for table_path, section, name in SOURCE_FOLDER_SECTIONS:
        rows = tables[table_path][section]
        set_used: set[str] = set()
        for folder in sorted({folder for path in list_source if (folder := _find_named_folder(path, name)) is not None}):
            list_hit = [row for row in rows if folder.startswith(row)]
            set_used.update(list_hit)
            if not list_hit:
                list_problem.append(Problem(f"`{name}/` 폴더가 {table_path} 의 {section} 밖에 있다 — 까닭과 함께 줄을 적거나, 그 구성이 지어야 하는 코드면 폴더 이름을 바꾼다", folder))
        if check_rows:
            list_problem += [Problem(f"{section} 의 '{row}' 가 가리키는 `{name}/` 폴더가 없다 — 옮겼으면 줄도 고친다", table_path) for row in rows if row not in set_used]
    if check_rows:
        list_problem += [Problem(f"{ENGINE_FOLDER_SECTION} 의 '{row}' 폴더가 없다 — 옮겼으면 줄도 고친다", TARGET_FOLDER_FILE)
                         for row in tables[TARGET_FOLDER_FILE][ENGINE_FOLDER_SECTION] if not any(path.startswith(row) for path in list_source)]
    return list_problem


def _compare_rows(found: Mapping[str, list[tuple[str, Any]]], baseline: Baseline, list_path: Sequence[str], map_old: Mapping[str, str]) -> list[Problem]:
    """(종류, 안내) 를 파일마다 기준선과 견준다 — 늘면 그 종류의 안내, 줄면 래칫 안내."""
    list_problem: list[Problem] = []
    for path, category, limit, count in baseline.find_changes(_count_rows(found), list_path, map_old):
        if count > limit:
            list_problem += [hint for row_type, hint in found[path] if row_type == category]
        else:
            list_problem.append(baseline.describe_lowered(path, category, limit, count, FolderLayoutRule.id))
    return list_problem


def _count_rows(found: Mapping[str, list[tuple[str, Any]]]) -> dict[str, dict[str, int]]:
    map_count: dict[str, dict[str, int]] = {}
    for path, rows in found.items():
        for category, _ in rows:
            if category == KEPT:
                continue
            map_count.setdefault(path, {}).setdefault(category, 0)
            map_count[path][category] += 1
    return map_count


class FolderLayoutRule(LintRule):
    id = "folder-layout"
    group = "경계"
    blocks = "잡동사니 폴더 · 같은 일의 다른 폴더 이름 · Platform/<OS> 폴더 · Component 폴더 · 잡동사니 파일 줄기 · 파일 이름 = 주 형식 · 구성이 빼는 폴더의 자리 표"
    why_not_type = "파일 자리 · 이름은 형식이 아니다"
    tables = ("", "Baseline")
    inputs = (PLATFORM_FOLDER_RULE.as_posix(),)

    roots = (SOURCE_ROOT, UNIT_TEST_ROOT)
    suffixes = ENGINE_CPP_SUFFIXES

    caches_inspect = True

    def inspect(self, file: SourceFile) -> list[tuple[str, Any]]:
        """
        (기준선 종류, 문제) — 잡동사니 줄기와 주 형식. 예외가 판정을 막았으면 (`kept`, 칸) 줄 — inspect 는 자식 프로세스라 표의 쓴 줄 기록이 부모에 닿지 않는다.
        .cpp 는 짝 헤더가 없다고 보고 판정해 종류 앞에 `NO_HEADER` 를 붙인다. 짝 헤더가 있는지는 `resolve_rows` 가 부모에서 묻는다(결과가 파일 글로만 정해져야 캐시된다).
        """
        table = self.table
        rows: list[tuple[str, Any]] = []
        stem_word = _find_banned_stem(file.path, table["_bannedFileStems"])
        if stem_word is not None:
            rows.append((f"stem:{stem_word}", Problem(f"파일 줄기 끝 '{stem_word}' 는 잡동사니 이름이다 — {table['_bannedFileStems'][stem_word]}", file.path)))
        if _is_main_type_target(file.path):
            problem = _find_main_type_problem(file.path, file.code_with_macros, file.path.endswith(".h"), table["_registrationFileSuffixes"])
            if problem is not None:
                category, text = (KEPT, "_multiTypeHeaders") if file.path in table["_multiTypeHeaders"] else ("main-type", problem)
                rows.append((NO_HEADER + category if file.path.endswith(".cpp") else category, text))
        return rows

    def resolve_rows(self, found: Mapping[str, list[tuple[str, str]]]) -> dict[str, list[tuple[str, str]]]:
        """짝 헤더는 디스크에서 묻는다(스테이지 범위에서도 inspect 가 묻던 대로)."""
        return _resolve_header_rows(found, lambda path: (self.root / (path[:-len(".cpp")] + ".h")).is_file())

    @functools.cached_property
    def table(self) -> dict:
        return self.read_table()

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[str, str]]]) -> list[Problem]:
        found = self.resolve_rows(found)
        table = self.read_table()
        exceptions = ExceptionTable(self.get_table(), table, ("_multiTypeHeaders", "_singleFolderExceptions", "_testPlacementExceptions"))
        for path, rows in found.items():
            for category, section in rows:
                if category == KEPT:
                    exceptions.mark_used(section, path)
        # 폴더 모양 · 테스트 자리는 저장소 전체를 봐야 판정한다(소스만 옮긴 커밋도 테스트 자리를 어긋나게 한다)
        def find_tree_problems() -> list[list[Any]]:
            list_repo = list_repo_files(self.root)
            return [[section, list_found, sorted(set_used)] for section, (list_found, set_used) in (
                ("_singleFolderExceptions", _find_single_folder_problems(list_repo, table, list_platform_folders(self.root))),
                ("_testPlacementExceptions", _find_test_place_problems(list_repo, table)))]

        # 파일 목록과 표만 보므로 내용만 고친 커밋은 지난 판정을 쓴다
        list_folder_problem: list[Problem] = []
        for section, list_found, list_used in self.remember(scope, "", (get_repo_digest(self.root),), find_tree_problems):
            list_folder_problem += list_found
            for row in list_used:
                exceptions.mark_used(section, row)
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_problem = _find_problems(scope.select((SOURCE_FOLDER,)), table, list_platform_folders(self.root)) + _compare_rows(found, baseline, list_path, map_old)
        list_problem += list_folder_problem + self.find_folder_table_problems(scope)
        list_problem += _find_category_problems(list_path, table, lambda folder: (self.root / folder).is_dir())
        if scope.whole_repo:
            list_problem += baseline.list_missing(set(scope.list_file))
        return list_problem + exceptions.list_problems(scope.whole_repo)

    def find_folder_table_problems(self, scope: LintScope) -> list[Problem]:
        """자리 표 검사(5). 표 줄은 저장소 전체를 봐야 판정하므로 표를 고쳤거나 `Source/` 파일을 지운 커밋이면 git 이 아는 `Source/` 파일 전체로 본다."""
        set_table = {DEV_FOLDERS_FILE, TARGET_FOLDER_FILE}
        check_rows = (scope.whole_repo or any(path in set_table for path in (*scope.list_file, *scope.list_removed))
                      or any(path.startswith(SOURCE_ROOT) for path in scope.list_removed))
        if check_rows and not scope.whole_repo:
            list_source = [path for path in list_repo_files(self.root) if path.startswith(SOURCE_ROOT)]
        else:
            list_source = scope.select((SOURCE_FOLDER,))
        tables = {path: require_table(self.root / path) for path in sorted(set_table)}
        return _find_folder_table_problems(list_source, tables, check_rows)

    baseline_comment = BASELINE_COMMENT

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        return _count_rows(self.resolve_rows(found))

    def self_check(self) -> None:
        table = {"_bannedFolderNames": {"Utils": "기능 이름으로"}, "_componentFolderModel": ["Source/Game/Framework/Runtime/"], "_componentSuffixes": ["Component"]}
        list_problem = _find_problems(["Source/Engine/Utils/A.h", "Source/Engine/utils/B.h", "Source/Engine/X/Component/FooComponent.h",
                                    "Source/Engine/X/Component/FooQuery.h", "Source/Game/Framework/Runtime/Component/Any.h", "Test/Unit/Engine/X/Component/T.cpp"], table)
        assert list_problem == [Problem("잡동사니 폴더 'Utils' — 기능 이름으로", "Source/Engine/Utils/"), Problem("잡동사니 폴더 'utils' — 기능 이름으로", "Source/Engine/utils/"),
                                Problem("`Component/` 에는 컴포넌트만 — 씬 서비스 · 질의 · 검사는 `<기능>/Scene/`(FolderLayout 4 절)", "Source/Engine/X/Component/FooQuery.h")], list_problem
        layer_table = {**table, "_layerOnlyFolderNames": {"Foundation": "바닥은 Base"}}
        assert _find_problems(["Source/Foundation/Network/A.h"], layer_table) == []   # 음성: 최상위 층 자리
        assert _find_problems(["Source/Game/Framework/Runtime/Foundation/A.h"], layer_table) == [
            Problem("'Foundation' 는 최상위 층 이름이라 층 안 폴더 이름으로 쓰지 않는다 — 바닥은 Base", "Source/Game/Framework/Runtime/Foundation/")]   # 양성
        name_table = {**table, "_folderSynonyms": {"Debug": "`Diagnostics` 로"}}
        list_name = _find_problems(["Source/Engine/X/Debug/A.h", "Source/Engine/X/DebugDraw/B.h", "Source/Engine/X/Platform/Linux/C.h", "Source/Engine/Platform/Window/Linux/D.h"], name_table, ("Linux",))
        assert list_name == [Problem("폴더 이름 'Debug' — `Diagnostics` 로", "Source/Engine/X/Debug/"),
                             Problem("플랫폼 폴더 'Linux' 는 기능 폴더 바로 아래에 둔다 — 사이의 `Platform/` 을 없앤다(FolderLayout 4 절)", "Source/Engine/X/Platform/Linux/")], list_name   # 음성: 기능 이름에 든 낱말 · 기능 폴더 바로 아래의 플랫폼 폴더

        folder_table = {"_singleFolderExemptNames": ["Client", "Component"], "_mirrorRoots": ["Source/Dev/Game/"], "_singleFolderExceptions": {"Source/Engine/T/ACL/": "서드파티"}}
        list_single, set_used = _find_single_folder_problems(
            ["Source/Engine/A/a.h", "Source/Engine/A/Lone/l.h", "Source/Engine/B/Only/o.h", "Source/Engine/C/c.h", "Source/Engine/C/Component/x.h",
             "Source/Engine/T/t.h", "Source/Engine/T/ACL/a.h", "Source/Dev/Game/D/d.h", "Source/Dev/Game/D/Sub/s.h", "Source/Engine/E/e.h",
             "Source/Engine/E/Big/1.h", "Source/Engine/E/Big/2.h", "Source/Engine/E/Big/3.h", "Source/Engine/F/G/g.module.json"], folder_table, ("Linux",))
        assert [problem.path for problem in list_single] == ["Source/Engine/A/Lone/", "Source/Engine/B/"], list_single   # 음성: 구성 · 거울 · 예외 · 파일 셋 · 코드 아닌 파일
        assert set_used == {"Source/Engine/T/ACL/"}, set_used
        list_place, set_kept = _find_test_place_problems(
            ["Source/Engine/A/Foo.h", "Test/Unit/Engine/A/TestFoo.cpp", "Test/Unit/Engine/B/TestFoo.cpp", "Test/Unit/Engine/C/TestFoo.cpp", "Test/Unit/Engine/B/TestNoSource.cpp"],
            {"_testPlacementExceptions": {"Test/Unit/Engine/C/TestFoo.cpp": "픽스처"}})
        assert [problem.path for problem in list_place] == ["Test/Unit/Engine/B/TestFoo.cpp"] and set_kept == {"Test/Unit/Engine/C/TestFoo.cpp"}, list_place

        banned = {"Types": "내용으로", "Defines": "내용으로"}
        assert _find_banned_stem("Source/Engine/Gameplay/AppearanceTypes.h", banned) == "Types"   # 양성
        assert _find_banned_stem("Source/Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h", banned) is None   # 음성: 온라인 키트 뼈대 자리
        assert _find_banned_stem("Test/Unit/Game/Framework/Kits/Feature/Online/Chat/Runtime/TestChatTypes.cpp", banned) is None   # 음성: 뼈대 자리의 테스트
        assert _find_banned_stem("Test/Unit/Game/Framework/Kits/Feature/Online/Chat/Runtime/TestTradeTypes.cpp", banned) == "Types"   # 양성: 다른 키트 이름
        assert _find_banned_stem("Source/Engine/Gameplay/TypeRegistry.h", banned) is None   # 음성: 끝 낱말이 아니다

        assert _find_main_type_problem("Source/A/Foo.h", "namespace sw { class SW_API Foo final { }; }", True) is None
        assert _find_main_type_problem("Source/A/IFoo.h", "struct IFoo { virtual void run() = 0; };", True) is None
        assert _find_main_type_problem("Source/A/FooMath.h", "namespace sw::FooMath { float f(); }", True) is None   # 이름공간도 주인이다
        assert not _is_main_type_target("Source/A/FooAPI.h") and not _is_main_type_target("Source/A/FooExports.h")   # 내보내기 매크로 헤더
        assert _find_main_type_problem("Test/Unit/A/TestFoo.cpp", "SW_TEST_CHILD_ROLE( FooTest, Write ) {}", False) is None   # 테스트 자식 역할도 진입점
        assert _find_main_type_problem("Source/A/ParserDefines.h", "namespace sw { constexpr int kA = 1; struct Annotation {}; }", True) is not None   # 양성
        assert _find_main_type_problem("Source/A/Foo.h", "class FooBar {};", True) is not None   # 양성: 앞머리만 같은 이름
        assert _find_main_type_problem("Source/A/spin_lock.h", 'class SW_CAPABILITY( "spin_lock" ) spin_lock { };', True) is None   # 인자 있는 속성 매크로
        assert _find_main_type_problem("Source/A/RHIConstants.h", "namespace sw::constant::render { constexpr int kA = 1; }", True) is None   # 층 상수 이름공간
        assert _find_main_type_problem("Source/A/RHIConstants.h", "namespace sw::spirv { constexpr int kA = 1; }", True) is not None   # 양성: constant 가 아니다
        assert _find_main_type_problem("Source/A/CodeGeneratorProperty.cpp", "void CodeGenerator::emitProperty() {}", False) is None   # 앞머리 형식의 멤버
        assert _find_main_type_problem("Source/A/TestFoo.cpp", "SW_TEST_CASE( Foo, Bar ) {}", False) is None   # 진입점
        assert _find_main_type_problem("Source/A/Loose.cpp", "static void helper() {}", False) is not None   # 양성: 주인 없는 .cpp
        assert _find_main_type_problem("Source/A/Loose.cpp", "static void helper() {}", True) is None   # 짝 헤더가 있으면 헤더가 본다
        assert _find_main_type_problem("Source/A/Posix/PosixProcess.cpp", "int Process::run() { return 0; }", False) is None   # 플랫폼 구현은 꼬리 형식의 멤버
        assert _find_main_type_problem("Source/A/Bend.cpp", "class Bend final : public Modifier {};", False) is None   # .cpp 안에서 정의한 형식
        assert _find_main_type_problem("Source/A/FooWatches.cpp", "SW_WATCH( a );", False, ["Watches"]) is None   # 등록 파일
        assert not _is_main_type_target("Source/A/FooFwd.h") and not _is_main_type_target("Source/A/Foo.gen.h") and not _is_main_type_target("Source/A/pch.h")
        pending = {"Source/A/Loose.cpp": [("stem:Types", "s"), (NO_HEADER + "main-type", "m")], "Source/A/B.h": [("main-type", "b")]}
        assert _resolve_header_rows(pending, lambda path: False)["Source/A/Loose.cpp"] == [("stem:Types", "s"), ("main-type", "m")]   # 짝 헤더 없음: 앞머리를 뗀다
        assert _resolve_header_rows(pending, lambda path: True) == {"Source/A/Loose.cpp": [("stem:Types", "s")], "Source/A/B.h": [("main-type", "b")]}   # 짝 헤더 있음: 뺀다

        category_table = {"_categoryRoots": ["Source/Engine/"], "_engineCategories": {"Animation": "재생"}, "_parallelFolderSuffixes": ["Core", "Notify"]}
        set_folder = {"Source/Engine/Animation", "Source/Kits/Online"}
        list_category = _find_category_problems(["Source/Engine/Animation/Core/a.h", "Source/Engine/a.h", "Source/Engine/Client/c.h", "Source/Kits/Online/OnlineCore/b.h"], category_table, set_folder.__contains__)
        assert list_category == [], list_category   # 음성: 분류 폴더 · 뿌리의 파일 · 형제 `Online/` 이 없는 OnlineCore
        list_category = _find_category_problems(["Source/Engine/AnimationCore/a.h", "Source/Engine/Client/Renderer/b.h"], category_table, set_folder.__contains__)
        assert [problem.path for problem in list_category] == ["Source/Engine/AnimationCore/"] * 2 + ["Source/Engine/Client/Renderer/"], list_category   # 양성: 분류 밖 · 평행 · 구성 폴더 안

        assert _find_named_folder("Source/A/Dev/B/Dev/x.h", "Dev") == "Source/A/Dev/" and _find_named_folder("Source/A/Devices/x.h", "Dev") is None
        tables = {DEV_FOLDERS_FILE: {"_devFolderAllowed": {"Source/Dev/": "", "Source/Game/Samples/": ""}},
                  TARGET_FOLDER_FILE: {"_clientOnlyFolders": {"Source/Game/Kits/": ""}, "_serverOnlyFolders": {"Source/Engine/Network/Server/": ""},
                                        "_dedicatedServerOnlyFolders": {"Source/Engine/Platform/Window/Headless/": ""}, ENGINE_FOLDER_SECTION: {"Source/Engine/Audio/": ""}}}
        list_good = ["Source/Dev/Tools/a.cpp", "Source/Game/Samples/Hub/Dev/b.cpp", "Source/Game/Kits/Chat/Client/Sub/Client/c.cpp", "Source/Engine/Network/Server/d.cpp",
                     "Source/Engine/Platform/Window/Headless/e.cpp", "Source/Engine/Audio/f.cpp"]
        assert _find_folder_table_problems(list_good, tables, True) == []   # 음성: 표가 연 자리 · 바깥 폴더를 따르는 깊은 `Client/`
        list_stray = _find_folder_table_problems(["Source/Engine/World/Scene/Dev/a.cpp", "Source/Engine/Gameplay/Server/b.cpp", "Source/Engine/Platform/Window/Headless/Sub/c.cpp"], tables, False)
        assert [problem.path for problem in list_stray] == ["Source/Engine/World/Scene/Dev/", "Source/Engine/Gameplay/Server/"], list_stray   # 양성: 표 밖 폴더(줄 검사는 꺼짐)
        list_row = _find_folder_table_problems(["Source/Dev/x.h"], tables, True)
        assert len(list_row) == 5 and all("없다" in problem.message for problem in list_row), list_row   # 양성: 가리키는 폴더가 없는 줄(Samples · Kits · Server · Headless · Audio)
        assert _find_folder_table_problems(["Source/Engine/Network/Server/Sub/x.cpp"], tables, False) == []   # 음성: `Server/` 로 끝나는 줄은 그 폴더 하나 — 그 아래는 같은 폴더

        baseline = Baseline("t.json", {"_comment": "t", "_files": {"Source/A/B.h": {"main-type": 1}}})
        found = {"Source/A/B.h": [("main-type", "b")], "Source/A/C.h": [("stem:Types", "c")]}
        assert _compare_rows(found, baseline, ["Source/A/B.h", "Source/A/C.h"], {}) == ["c"]   # 기준선 안은 통과, 새 파일은 멈춘다
        assert "줄었다" in str(_compare_rows({}, baseline, ["Source/A/B.h"], {})[0])


# ------------------------------------------------------------------------------
# CMake 함수의 `_internal` 접미가 실제 호출 범위와 맞는지 본다: 정의한 파일 안에서만 부르면 `_internal`, 다른 파일이 부르면 없다.
#
# 왜 린트인가: CMake 에는 private 함수가 없어 어느 파일에서나 부를 수 있다. 이름이 말하지 않으면 고치는 사람이 함수 하나의 영향 범위를 저장소 전체에서 찾아야 한다.
# ------------------------------------------------------------------------------
_COMMENT_LINE_RE = re.compile(r"^\s*#.*$", re.MULTILINE)
_DEFINITION_RE = re.compile(r"^\s*(?:function|macro)\s*\(\s*(sw_\w+)", re.MULTILINE | re.IGNORECASE)
_NAME_RE = re.compile(r"\bsw_\w+")
_SUFFIX = "_internal"


def _extract_names(text: str) -> dict[str, list[str]]:
    """CMake 글 하나가 정의한 `sw_` 함수와 적은 `sw_` 낱말(주석 줄 제외). 색인(`repo_index`)에 둔다."""
    code = _COMMENT_LINE_RE.sub("", text)
    return {"defined": _DEFINITION_RE.findall(code), "used": sorted(set(_NAME_RE.findall(code)))}


def _evaluate_visibility(map_fact: Mapping[str, Mapping[str, list[str]]]) -> list[Problem]:
    """CMake 파일(경로 → `_extract_names`) 전부에서 접미와 호출 범위가 어긋난 함수를 문제로 돌려준다."""
    map_user: dict[str, set[str]] = {}
    for path, fact in map_fact.items():
        for name in fact.get("used", ()):
            map_user.setdefault(name, set()).add(path)

    list_problem: list[Problem] = []
    for path, fact in sorted(map_fact.items()):
        for name in fact.get("defined", ()):
            list_outside = sorted(map_user.get(name, set()) - {path})
            if list_outside and name.endswith(_SUFFIX):
                list_problem.append(Problem(f"'{name}' 을 다른 파일({list_outside[0]})이 부른다 — `_internal` 을 뗀다", path))
            elif not list_outside and not name.endswith(_SUFFIX):
                list_problem.append(Problem(f"'{name}' 은 이 파일만 부른다 — `_internal` 을 붙인다", path))
    return list_problem


class CMakeFunctionVisibilityRule(LintRule):
    id = "cmake-function-visibility"
    group = "이름"
    blocks = "호출 범위와 어긋난 CMake 함수의 `_internal` 접미"
    why_not_type = "CMake 에는 private 함수가 없다"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """판정이 다른 파일의 호출에 달려 있어 늘 CMake 파일 전부를 읽는다. 커밋 훅은 CMake 파일이 바뀌었거나 지워졌을 때만 돈다."""
        if not scope.whole_repo and not scope.list_removed and not scope.touches(("",), suffixes=(".cmake", "CMakeLists.txt")):
            return []
        list_cmake = [file for file in list_repo_files(self.root) if is_cmake_path(file)]
        facts = open_facts(self.root, self.id, [__file__], list_cmake, lambda _, text: _extract_names(text), errors="ignore", contribute=fold_facts)
        return self.remember(scope, "", (facts.digest,), lambda: _evaluate_visibility(expand_facts(facts.summary)))

    def self_check(self) -> None:
        def evaluate(map_text: Mapping[str, str]) -> list[Problem]:
            return _evaluate_visibility({path: _extract_names(text) for path, text in map_text.items()})

        map_text = {"a.cmake": "function(sw_helper_internal)\nendfunction()\nfunction(sw_add_tool)\n  sw_helper_internal()\nendfunction()\n",
                    "CMakeLists.txt": "sw_add_tool()\n# sw_helper_internal 은 주석이다\n"}
        assert evaluate(map_text) == [], evaluate(map_text)
        list_violation = evaluate({"a.cmake": "function(sw_helper)\nendfunction()\nfunction(sw_shared_internal)\nendfunction()\n",
                                   "b.cmake": "sw_shared_internal()\n"})
        assert len(list_violation) == 2 and "붙인다" in str(list_violation[0]) and "뗀다" in str(list_violation[1]), list_violation


# ------------------------------------------------------------------------------
# 우리 CMake 파일이 `message()` 를 직접 부르는지 본다. 로그는 `sw_log()`(cmake/Modules/Config/Log.cmake)로 찍어 `[SW-<단계>] ` 가 붙는다.
#
# 왜 린트인가: CMake 는 내장 명령을 가릴 수 없어 `message()` 를 못 쓰게 만들 방법이 없다.
# ------------------------------------------------------------------------------
# CHECK_PASS · CHECK_FAIL 은 CHECK_START 줄에 이어 붙어 접두어가 없다.
_MESSAGE_RE = re.compile(r"^[ \t]*message\s*\(\s*(?!CHECK_PASS\b|CHECK_FAIL\b)", re.MULTILINE | re.IGNORECASE)
_CALL_RE = re.compile(r"^[ \t]*sw_log\(", re.MULTILINE)
_STAGE_RE = re.compile(r"^[ \t]*sw_log\(\s*(\S+)", re.MULTILINE)
_LOG_MODULE ="cmake/Modules/Config/Log.cmake"


def _get_log_stage(path: str) -> str:
    """CMake 파일(저장소 기준 posix 경로)이 `sw_log` 에 적는 단계."""
    name = path.rsplit("/", 1)[-1]
    if path.startswith(("ThirdParty/", "cmake/Toolchain/Vcpkg")) or name == "ThirdPartyLibs.cmake":
        return "ThirdParty"
    if path.startswith(("cmake/Toolchain/", "cmake/Modules/Environment/")):
        return "Toolchain"
    if path.startswith(TEST_ROOT):
        return "Test"
    if "Reflection" in name or "ReflectionParser" in path:
        return "Reflection"
    if name == "CookTargets.cmake":
        return "Cook"
    if path.startswith("cmake/Modules/Config/") or path == "CMakeLists.txt":
        return "Config"
    return "Module" if path.startswith(SOURCE_ROOT) else "Build"


class CMakeLogPrefixRule(LintRule):
    id = "cmake-log-prefix"
    group = "모양"
    blocks = "`sw_log()` 를 거치지 않는 CMake message()"
    why_not_type = "CMake 는 내장 명령을 가릴 수 없다"

    caches_inspect = True

    def selects(self, path: str) -> bool:
        return is_cmake_path(path) and path != _LOG_MODULE and "/vcpkg-port/" not in path   # vcpkg 포트는 받아 온 코드다

    def inspect(self, file: SourceFile) -> list[Problem]:
        problems = [Problem("`message()` 대신 `sw_log()` 를 쓴다(`[SW-<단계>]` 접두어)", file.path, get_line_of(file.text, match.start()))
                    for match in _MESSAGE_RE.finditer(file.text)]
        stage = _get_log_stage(file.path)
        problems.extend(Problem(f"이 파일의 단계는 `{stage}` 다(`{match.group(1)}` 을 적었다)", file.path, get_line_of(file.text, match.start()))
                        for match in _STAGE_RE.finditer(file.text) if match.group(1) != stage)
        # 모듈은 `cmake -P` 가 하나만 include 해 쓴다 — 창구를 스스로 들이지 않으면 오류 경로에서야 "Unknown CMake command" 로 선다.
        if file.path.endswith(".cmake") and _CALL_RE.search(file.text) and 'Log.cmake")' not in file.text:
            problems.append(Problem("`sw_log()` 를 쓰는 모듈이 Log.cmake 를 include 하지 않는다", file.path))
        return problems

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for problems in found.values() for problem in problems]

    def self_check(self) -> None:
        assert _get_log_stage("cmake/Toolchain/Vcpkg.cmake") == "ThirdParty" and _get_log_stage("Source/Engine/CMakeLists.txt") == "Module"
        assert [match.group(1) for match in _STAGE_RE.finditer('  sw_log(Build STATUS "a")\n')] == ["Build"]
        text = 'sw_log(Build STATUS "a")\nmessage(CHECK_PASS "found")\n  message("c")\nMessage(FATAL_ERROR\n  "d")\n'
        assert [match.group(0).strip() for match in _MESSAGE_RE.finditer(text)] == ["message(", "Message("], "CHECK_PASS 와 sw_log 는 통과한다"


# ------------------------------------------------------------------------------
# CMake 의 `include()` · `add_subdirectory()` 경로가 저장소의 실제 이름과 대소문자까지 같은지 본다.
#
# 왜 린트인가: C++ include 는 컴파일러가 본다(`-Werror=nonportable-include-path`, cmake/Toolchain/CompilerClang.cmake). CMake 경로는 컴파일러 · clang-tidy 가
# 보지 않고, Windows 는 대소문자를 가리지 않아 Linux 구성에서야 "없는 파일" 로 선다(`RhiBackends.cmake` 를 `RHIBackends.cmake` 로 부르던 결함). 형식으로 막을 수 없는 틈이다.
# CMake 파일만이 아니라 이름 바꾸기도 참조를 깨므로 판정은 CMake 파일 전부의 색인(`repo_index`, 바뀐 파일만 다시 읽는다)으로 낸다.
# ------------------------------------------------------------------------------
_PATH_CALL_RE = re.compile(r'\b(?:include|add_subdirectory)\(\s*"?([^\s")]+)', re.IGNORECASE)
_ROOT_PATH_RE = re.compile(r'\$\{CMAKE_SOURCE_DIR\}/([^\s"$)<]+)')


def _extract_paths(text: str) -> dict[str, list[str]]:
    """CMake 글 하나가 적은 경로 — 저장소 루트 기준(`${CMAKE_SOURCE_DIR}/…`)과 `include()` · `add_subdirectory()` 인자. 색인(`repo_index`)에 둔다."""
    text = _COMMENT_LINE_RE.sub("", text)
    return {"root": [match.group(1) for match in _ROOT_PATH_RE.finditer(text)],
            "call": [match.group(1) for match in _PATH_CALL_RE.finditer(text) if "$" not in match.group(1) and "<" not in match.group(1)]}   # 변수 · 생성기 식은 구성 때에만 풀린다


def _evaluate_paths(set_file: AbstractSet[str], set_folder: AbstractSet[str], map_fact: Mapping[str, Mapping[str, list[str]]]) -> list[Problem]:
    """저장소의 파일 · 폴더와 CMake 파일마다 적은 경로(`_extract_paths`)로 대소문자만 다른 경로를 찾는다."""
    map_lower: dict[str, str] = {}   # 어긋난 경로가 있을 때만 짓는다(거의 없다)

    def find_actual(written: str) -> str | None:
        if not map_lower:
            map_lower.update((path.lower(), path) for path in (*set_file, *set_folder))
        return map_lower.get(written.lower())

    list_problem: list[Problem] = []
    for file, facts in map_fact.items():
        base_dir = file.rpartition("/")[0]
        # 스크립트 경로(`-P`) · 파일 인자처럼 저장소 루트에서 적은 경로도 같은 덫이다 — 윈도우는 통과하고 리눅스 구성 · 빌드가 선다.
        for written in facts["root"]:
            if written not in set_file and written not in set_folder and (actual := find_actual(written)) is not None:
                list_problem.append(Problem(f"'{written}' → 실제 이름 '{actual}'", file))
        for written in facts["call"]:
            candidates = [written, f"{base_dir}/{written}" if base_dir else written]
            if any(candidate in set_file or candidate in set_folder for candidate in candidates):
                continue
            actual = next((actual for candidate in candidates if (actual := find_actual(candidate)) is not None), None)
            if actual is not None:
                list_problem.append(Problem(f"'{written}' → 실제 이름 '{actual}'", file))
    return list_problem


class CMakePathCaseRule(LintRule):
    id = "cmake-path-case"
    group = "경계"
    blocks = "대소문자만 다른 CMake include · add_subdirectory 경로"
    why_not_type = "CMake 경로는 컴파일러가 보지 않는다(Linux 구성만 선다)"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """대소문자만 다른 CMake 경로를 문제로 돌려준다.
        이름 바꾸기도 바뀌지 않은 CMake 파일의 참조를 깨므로 판정은 늘 저장소 전체 색인으로 낸다 — 커밋 훅은 CMake 파일이 바뀌었거나 파일을 지웠을(옮겼을) 때만 돈다."""
        if not scope.whole_repo and not scope.list_removed and not scope.touches(("",), suffixes=(".cmake", "CMakeLists.txt")):
            return []
        list_file = list_repo_files(self.root)
        list_cmake = [file for file in list_file if file.endswith(".cmake") or file.endswith("CMakeLists.txt")]
        facts = open_facts(self.root, "cmake-path-case", [__file__], list_cmake, lambda _, text: _extract_paths(text), errors="ignore", contribute=fold_facts)
        return self.remember(scope, "", (facts.digest, get_repo_digest(self.root)),
                             lambda: _evaluate_paths(set(list_file), list_repo_folders(self.root), expand_facts(facts.summary)))

    def self_check(self) -> None:
        list_file = ["CMakeLists.txt", "cmake/Modules/Build/OutputLayout.cmake", "Source/Engine/CMakeLists.txt", "Source/Engine/Audio/CMakeLists.txt"]
        text = 'include(${CMAKE_SOURCE_DIR}/cmake/modules/build/OutputLayout.cmake)\nadd_subdirectory(Audio)\nadd_subdirectory(audio)\nadd_subdirectory(${X})\n'
        set_file, set_folder = set(list_file), collect_folders(list_file)
        list_problem = _evaluate_paths(set_file, set_folder, {"Source/Engine/CMakeLists.txt": _extract_paths(text)})
        assert list_problem == [Problem("'cmake/modules/build/OutputLayout.cmake' → 실제 이름 'cmake/Modules/Build/OutputLayout.cmake'", "Source/Engine/CMakeLists.txt"),
                                Problem("'audio' → 실제 이름 'Source/Engine/Audio'", "Source/Engine/CMakeLists.txt")], list_problem
        assert _evaluate_paths(set_file, set_folder, {"CMakeLists.txt": _extract_paths("add_subdirectory(Source/Engine)\n")}) == [], "맞는 대소문자는 통과한다"
        assert _extract_paths("  # include(audio) 는 주석이다\n") == {"root": [], "call": []}, "주석 줄은 호출이 아니다"


# ------------------------------------------------------------------------------
# 문서(.md) 꼴 두 가지를 본다. 표는 `Scripts/lint/tables/DocsShape.json`.
# - `_shapes`: 할 일 문서(`docs/NEXT.md`)에 규칙 · 결정 절, 진행 상태 표, 하지 않기로 한 목록의 꼴이 오면 옮길 곳을 알린다. docs 는 계획 · 할 일 · 규칙만이고 규칙은 `docs/agents/` 다(CLAUDE.md).
# - `_links`: git 이 아는 .md 전부(ThirdParty 빼고)의 가리킴이 살아 있는지 본다. 마크다운 링크 `[..](경로#절)` 의 파일 · 절 머리, 백틱 안의 저장소 상대 경로,
#   NEXT 의 절을 가리키는 글(`NEXT "절"` · `NEXT 의 절 이름 절`), 규칙 문서의 절을 가리키는 글(`[CppStyle](CppStyle.md) "절"` · `FolderLayout.md "절"`)이다.
#   파일을 옮기거나 절 이름을 바꾸면 가리킴이 소리 없이 낡는다.
# - `_links.index`: 목차 문서(`AGENTS.md`)가 규칙 폴더(`docs/agents/`)의 문서를 모두 가리키는지 본다. 목차에 없는 규칙 문서는 아무도 읽지 않는다.
# 왜 린트인가. 문서에 무엇을 적는지, 문서 글이 어느 파일을 가리키는지는 형식이 말하지 못한다.
# ------------------------------------------------------------------------------
_FENCE = re.compile(r"^\s*(```|~~~)")
_HEADING = re.compile(r"^#{1,6}\s+(.+?)\s*#*\s*$")
_LINK = re.compile(r"(?<!!)\[[^\]\n]*\]\(([^()\s]+)(?:\s+\"[^\"]*\")?\)")
_CODE_SPAN = re.compile(r"`([^`\n]+)`")
# NEXT 의 절 가리킴: `NEXT "절"` · `[NEXT](../NEXT.md) "절"` · `NEXT 의 「절」` · `NEXT 의 절 이름 절`
_NEXT_QUOTED = re.compile(r"NEXT(?:\.md)?(?:\]\([^)\s]*\))?`?(?:\s*의)?\s*[\"“「]([^\"”」\n]+)[\"”」]")
# 규칙 문서의 절 가리킴: `CppStyle "절"` · `CppStyle.md "절"` · `[CppStyle](CppStyle.md) 의 "절"`. 이름이 `docs/agents/` 의 문서가 아니면 판정에서 빠진다
_DOC_QUOTED = re.compile(r"\b([A-Z][A-Za-z]+)(?:\.md)?(?:\]\([^)\s]*\))?`?(?:\s*의)?\s*[\"“「]([^\"”」\n]+)[\"”」]")
RULE_FOLDER = "docs/agents/"
_NEXT_NAMED = re.compile(r"NEXT(?:\.md)?(?:\]\([^)\s]*\))?`?\s*의\s+([^\s\"“「`(]+(?:\s[^\s\"“「`(]+){0,3}?)\s+절")


def _find_document_shape_problems(path: str, text: str, shapes: Mapping[str, str]) -> list[Problem]:
    """문서 @p path 의 줄 가운데 `shapes`(줄 정규식 → 옮길 곳)에 맞는 줄마다 안내 하나."""
    list_problem: list[Problem] = []
    for pattern, hint in shapes.items():
        for match in re.finditer(pattern, text, re.M):
            line = get_line_of(text, match.start())
            list_problem.append(Problem(f"{hint}(DocsShape.json _shapes)", path, line))
    return list_problem


def _make_anchor(heading: str) -> str:
    """GitHub 식 절 앵커 — 소문자, 낱말 글자 · `-` · 공백만 남기고 공백은 `-`."""
    return re.sub(r"[^\w\- ]", "", heading.strip().lower()).replace(" ", "-")


def scan_document(path: str, text: str, roots: Sequence[str]) -> tuple[list[tuple[int, str, str, str]], list[str]]:
    """
    문서 @p path 를 한 번 훑어 (가리킴, 절 머리 글). 가리킴은 (줄, 종류, 저장소 기준 경로, 절)이고 종류는 `link`(마크다운 링크) · `path`(백틱 경로) ·
    `next`(NEXT 의 절) · `section`(규칙 문서의 절 — 없는 문서 이름이면 판정이 건너뛴다)다. 코드 울타리 안은 예시라 보지 않는다. 같은 문서 안 앵커 링크의 파일은 `path` 자신이다.
    줄마다 정규식을 돌기 전에 글자 하나로 거른다(문서 전체 약 640 KB 를 커밋 훅 예산 안에 훑는다).
    """
    list_reference: list[tuple[int, str, str, str]] = []
    list_heading: list[str] = []
    folder = posixpath.dirname(path)
    tuple_root = tuple(roots)
    in_fence = False
    for number, line in enumerate(text.split("\n"), 1):
        if "```" in line or "~~~" in line:
            if _FENCE.match(line):
                in_fence = not in_fence
                continue
        if in_fence:
            continue
        if line.startswith("#") and (match := _HEADING.match(line)):
            list_heading.append(match.group(1))
        if "](" in line:
            list_reference += _find_links(number, line, path, folder)
        if "`" in line and tuple_root:
            for match in _CODE_SPAN.finditer(line):
                for token in match.group(1).split():
                    token = token.strip("\"'()[],;")
                    if token.startswith(tuple_root):
                        list_reference.append((number, "path", re.sub(r"[:#].*$", "", token), ""))
        if "NEXT" in line:
            for pattern in (_NEXT_QUOTED, _NEXT_NAMED):
                for match in pattern.finditer(line):
                    list_reference.append((number, "next", NEXT_DOCUMENT, match.group(1).strip()))
        if "\"" in line or "“" in line or "「" in line:
            for match in _DOC_QUOTED.finditer(line):
                if match.group(1) != "NEXT":
                    list_reference.append((number, "section", f"{RULE_FOLDER}{match.group(1)}.md", match.group(2).strip()))
    return list_reference, list_heading


def _find_links(number: int, line: str, path: str, folder: str) -> list[tuple[int, str, str, str]]:
    list_reference: list[tuple[int, str, str, str]] = []
    for match in _LINK.finditer(line):
        target, _, anchor = match.group(1).partition("#")
        if re.match(r"^[a-z][a-z0-9+.-]*:", target, re.I):   # http: · mailto: · vscode: …
            continue
        resolved = path if not target else posixpath.normpath(target.lstrip("/") if target.startswith("/") else posixpath.join(folder, target))
        list_reference.append((number, "link", resolved, anchor))
    return list_reference


def exists_in(list_repo: Sequence[str], target: str) -> bool:
    """정렬된 저장소 파일 목록 @p list_repo 에 파일 @p target 이 있거나, 폴더면 그 아래 파일이 있는가(이분 탐색)."""
    stem = target.rstrip("/")
    for key in (stem, stem + "/"):
        index = bisect.bisect_left(list_repo, key)
        if index < len(list_repo) and (list_repo[index] == stem or list_repo[index].startswith(stem + "/")):
            return True
    return False


def find_reference_problems(path: str, references: Iterable[tuple[int, str, str, str]], list_repo: Sequence[str],
                            get_heading_list: Callable[[str], list[str]], skips: Sequence[str]) -> list[Problem]:
    """
    가리킴마다 파일(폴더면 그 아래 파일 하나라도) · 절 머리가 있는지. @p list_repo 는 정렬된 저장소 파일, @p get_heading_list 는 경로 → 절 머리 목록,
    @p skips 는 건너뛸 경로 정규식(글롭 · 자리표시 · 생성물).
    """
    list_problem: list[Problem] = []
    for line, category, target, section in references:
        if category == "section" and exists_in(list_repo, target) is False:
            continue   # 규칙 문서 이름이 아닌 낱말 뒤의 따옴표다
        if category not in ("next", "section") and any(re.search(skip, target) for skip in skips):
            continue
        if not exists_in(list_repo, target):
            list_problem.append(Problem(f"`{target}` 가 저장소에 없다 — 옮겼으면 새 경로로, 지웠으면 가리킴을 지운다(DocsShape.json _links)", path, line))
            continue
        if not section or not target.endswith(".md"):
            continue
        list_heading = get_heading_list(target)
        if category == "link" and section not in {_make_anchor(heading) for heading in list_heading}:
            list_problem.append(Problem(f"`{target}#{section}` 의 절이 없다(DocsShape.json _links)", path, line))
        elif category == "next" and not any(section in heading for heading in list_heading):
            list_problem.append(Problem(f"NEXT 에 \"{section}\" 절이 없다 — 지금 절 이름으로 고치거나 가리킴을 지운다(DocsShape.json _links)", path, line))
        elif category == "section" and not any(section in heading for heading in list_heading):
            list_problem.append(Problem(f"`{target}` 에 \"{section}\" 절이 없다 — 지금 절 이름으로 고치거나 가리킴을 지운다(DocsShape.json _links)", path, line))
    return list_problem


def find_index_problems(index_path: str, index_references: Iterable[tuple[int, str, str, str]], list_repo: Sequence[str], folder: str) -> list[Problem]:
    """목차 문서 @p index_path 의 링크가 @p folder 의 .md 를 모두 가리키는지. 빠진 문서마다 안내 하나."""
    linked = {target for _, category, target, _ in index_references if category == "link"}
    return [Problem(f"`{document}` 를 목차 표가 가리키지 않는다 — 언제 읽는지 한 줄을 표에 더한다(DocsShape.json _links.index)", index_path)
            for document in list_repo if document.startswith(folder) and document.endswith(".md") and "/" not in document[len(folder):] and document not in linked]


class DocsShapeRule(LintRule):
    id = "docs-shape"
    group = "경계"
    blocks = "할 일 문서의 규칙 · 결정 · 진행 상태 꼴, 문서의 낡은 링크 · 경로 · 절 가리킴"
    why_not_type = "문서에 무엇을 적는지, 문서 글이 어느 파일을 가리키는지는 형식이 아니다"
    tables = ("",)
    roots = ("",)
    suffixes = (".md",)
    skip_parts = SKIP_THIRD_PARTY
    caches_inspect = True   # 문서 글과 표(`_links.roots` · `_shapes`)만 읽는다. 가리킨 파일이 있는지는 `evaluate` 가 본다

    @functools.cached_property
    def table(self) -> dict:
        return self.read_table()   # 문서마다 표를 다시 읽지 않는다

    def inspect(self, file: SourceFile) -> dict:
        table = self.table
        list_reference, list_heading = scan_document(file.path, file.text, table["_links"]["roots"])
        return {"references": list_reference, "heading": list_heading,
                "shapes": _find_document_shape_problems(file.path, file.text, table["_shapes"].get(file.path, {}))}

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        if not found and not scope.list_removed:
            return []   # 볼 문서 · 지운 파일이 없으면 저장소 목록(git ls-files)을 만들지 않는다(layers 와 같은 길)
        table = self.table
        list_repo = list_repo_files(self.root)   # git ls-files 한 번(캐시), 정렬된 목록
        map_document = self.read_documents(scope, found, list_repo)

        def get_heading_list(target: str) -> list[str]:
            return map_document[target]["heading"] if target in map_document else []

        list_problem: list[Problem] = []
        for path, value in found.items():
            list_problem += value["shapes"]
            list_problem += find_reference_problems(path, value["references"], list_repo, get_heading_list, table["_links"]["skip"])
        if not scope.whole_repo:
            list_problem += self.find_unchanged_document_problems(scope, found, map_document, list_repo, get_heading_list)
        index = table["_links"]["index"]
        if scope.whole_repo or any(path == index["document"] or path.startswith(index["folder"]) for path in found):
            index_references = map_document[index["document"]]["references"] if index["document"] in map_document else []
            list_problem += find_index_problems(index["document"], index_references, list(map_document), index["folder"])
        return list_problem

    def read_documents(self, scope: LintScope, found: Mapping[str, Any], list_repo: Sequence[str]) -> Mapping[str, Any]:
        """문서 전부의 가리킴 · 절 머리. 커밋 훅은 스테이지 밖 문서를 색인(`repo_index`)에서 읽는다 — 문서를 모두 열어 훑으면 `docs/NEXT.md` 한 줄에 100 ms 를 넘었다."""
        if scope.whole_repo:
            return found
        roots = self.table["_links"]["roots"]

        def extract(path: str, text: str) -> dict[str, Any]:
            if path in found:   # 스테이지 문서는 `inspect` 가 이미 훑었다
                return {"references": found[path]["references"], "heading": found[path]["heading"]}
            list_reference, list_heading = scan_document(path, text, roots)
            return {"references": list_reference, "heading": list_heading}

        list_document = [path for path in list_repo if path.endswith(self.suffixes) and self.selects(path)]
        facts = open_facts(self.root, "docs-shape", [__file__, str(self.root / self.get_table())], list_document, extract, contribute=fold_facts)
        return expand_facts(facts.summary)

    def find_unchanged_document_problems(self, scope: LintScope, found: Mapping[str, object], map_document: Mapping[str, Any], list_repo: Sequence[str],
                                         get_heading_list: Callable[[str], list[str]]) -> list[Problem]:
        """
        커밋 훅: 이 커밋이 지운 파일 · 고친 문서(절 머리)를 가리키는 스테이지 밖 문서의 낡은 가리킴. 바뀌지 않은 문서는 범위에 없어, 파일을 지우거나
        절 이름을 바꾼 커밋이 다른 문서의 가리킴을 낡게 만들어도 묶음 검증(`--all`)까지 지나갔다. 대상 줄기 낱말이 없는 문서는 넘긴다(폴더만 가리킨 줄은 `--all` 이 본다).
        """
        set_target = {*scope.list_removed, *found}
        if not set_target:
            return []
        list_stem = sorted({posixpath.basename(target).split(".")[0] for target in set_target})

        def is_affected(target: str) -> bool:
            folder = target.rstrip("/") + "/"
            return target in set_target or any(removed.startswith(folder) for removed in scope.list_removed)

        list_problem: list[Problem] = []
        for path, document in map_document.items():
            if path in found:
                continue
            list_reference = [reference for reference in document["references"] if is_affected(reference[2])]
            list_found = find_reference_problems(path, list_reference, list_repo, get_heading_list, self.table["_links"]["skip"])
            if list_found and any(stem in (read_text(self.root / path) or "") for stem in list_stem):
                list_problem += list_found
        return list_problem

    def self_check(self) -> None:
        shapes ={"^#{2,}\\s.*지킬 결정": "agents 로", "남김\\s*[(:]": "커밋으로"}
        assert _find_document_shape_problems("docs/NEXT.md", "# 할 일\n\n## 지킬 결정\n- a. 남김(까닭)\n", shapes) == [   # 양성: 머리말 · 목록 꼴, 줄 번호
            Problem("agents 로(DocsShape.json _shapes)", "docs/NEXT.md", 3),
            Problem("커밋으로(DocsShape.json _shapes)", "docs/NEXT.md", 4)]
        assert _find_document_shape_problems("docs/NEXT.md", "## 0.1 통합\n- 결정을 지킬 곳을 본다. 남긴 몫\n", shapes) == []   # 음성: 머리말이 아닌 줄 · 다른 활용
        assert _make_anchor("2. 결함 수정") == "2-결함-수정" and _make_anchor("A · B") == "a--b"
        text = "[a](../NEXT.md#2-결함-수정) `Scripts/x.py:3` [NEXT](../NEXT.md) \"결함\"\n```\n`Source/gone.h`\n```\n"
        assert find_index_problems("AGENTS.md", [(1, "link", "docs/agents/A.md", "")], ["docs/agents/A.md", "docs/agents/B.md", "docs/agents/x/C.md"], "docs/agents/") == [
            Problem("`docs/agents/B.md` 를 목차 표가 가리키지 않는다 — 언제 읽는지 한 줄을 표에 더한다(DocsShape.json _links.index)", "AGENTS.md")]
        assert scan_document("docs/agents/A.md", text, ("Source/", "Scripts/"))[0] == [
            (1, "link", "docs/NEXT.md", "2-결함-수정"), (1, "link", "docs/NEXT.md", ""), (1, "path", "Scripts/x.py", ""), (1, "next", "docs/NEXT.md", "결함")]


# ------------------------------------------------------------------------------
# 추적 JSON(Config · Content · Source · Scripts 의 `*.json` · `*.module.json`)의 같은 객체 안 중복 키를 막는다.
#
# 왜 린트인가. 표준 `json` 은 뒤 값을 조용히 남기지만 엔진의 JSON 읽기(`JSONDocument`)는 중복 키를 `JSON.ParseError` 로 거절한다. 파이썬이 읽는 표는
# `common.config_file` 이 같은 판정으로 멈추지만, 엔진만 읽는 JSON(`Config/Editor/EditorToolDefaults.json`)은 아무도 검사하지 않아 런타임에서야 에디터가 시작하지 못했다.
# 파일 글이 곧 데이터라 형식으로는 막지 못한다. 판정은 `common.config_file.reject_duplicate_keys` 하나다.
#
#   py -3 -m Scripts lint json-duplicate-keys [--self-check]
# ------------------------------------------------------------------------------
def find_duplicate_key(text: str) -> str | None:
    """@p text 의 첫 중복 키 문구(없거나 다른 이유로 JSON 이 아니면 None — 문법 오류는 이 규칙의 일이 아니다)."""
    try:
        json.loads(text, object_pairs_hook=reject_duplicate_keys)
    except DuplicateKeyError as error:
        return str(error)
    except ValueError:
        return None
    return None


class JsonDuplicateKeysRule(LintRule):
    id = "json-duplicate-keys"
    group = "모양"
    blocks = "JSON 객체의 중복 키(엔진 JSON 읽기가 거절한다)"
    why_not_type = "JSON 파일 글이 곧 데이터다 — 엔진 읽기만 중복을 거절하고 표준 파이썬 읽기는 조용히 넘긴다"
    roots = ("Config/", "Content/", SOURCE_ROOT, "Scripts/")
    suffixes = (".json",)
    caches_inspect = True

    def inspect(self, file: SourceFile) -> str | None:
        return find_duplicate_key(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, str]) -> list[Problem]:
        return [Problem(f"{problem} — 엔진 JSON 읽기가 거절한다. 한 키만 남긴다", path) for path, problem in found.items()]

    def self_check(self) -> None:
        assert find_duplicate_key('{"a": 1, "b": {"c": 1}}') is None
        assert find_duplicate_key('{"a": 1, "a": 2}') is not None
        assert find_duplicate_key('{"a": {"x": 1, "x": 2}}') is not None, "안쪽 객체도 본다"
        assert find_duplicate_key('{"a": {"x": 1}, "b": {"x": 2}}') is None, "다른 객체의 같은 키는 중복이 아니다"
        assert find_duplicate_key('{"a": [{"x": 1}, {"x": 2}]}') is None
        assert find_duplicate_key("{ broken") is None


# ------------------------------------------------------------------------------
# 추적 텍스트 파일에 커밋된 병합 충돌 표지를 막는다 — 줄 맨 앞의 `<<<<<<<` · `>>>>>>>`(뒤는 공백이거나 줄 끝), 그리고 `<<<<<<<` 로 열린 구간 안의 단독 `=======` 줄.
# 단독 `=======` 는 Markdown 제목 밑줄과 같은 모양이라 열린 구간 밖에서는 보지 않는다.
#
# 왜 린트인가. 충돌 표지는 파일 글이다. C++ 은 컴파일이 멈추지만 문서 · 스크립트 · 데이터 · 셰이더는 빌드가 늦게 또는 엉뚱한 자리에서 깨져, 린트를 통과한 채 커밋된 표지가
# 빌드를 막은 적이 있다. 형식으로 막지 못하는 파일 글의 틈이다.
#
#   py -3 -m Scripts lint merge-conflict-marker [--self-check]
# ------------------------------------------------------------------------------
TEXT_SUFFIXES = (".md", ".h", ".hpp", ".inl", ".cpp", ".py", ".json", ".xml", ".toml", ".hlsl", ".hlsli", ".cmake", ".txt", ".sh", ".yml", ".yaml", ".js", ".ts",
                 ".c", ".xxx", ".sql", ".java", ".rc", ".meta")
EDGE_MARKER = re.compile(r"(<<<<<<<|>>>>>>>)(?: |$)")
MIDDLE_MARKER = "======="


def find_marker_lines(text: str) -> list[int]:
    """충돌 표지 줄 번호(1 부터)."""
    list_line: list[int] = []
    is_open = False
    for number, line in enumerate(text.split("\n"), 1):
        edge = EDGE_MARKER.match(line)
        if edge is not None:
            is_open = edge.group(1).startswith("<")
            list_line.append(number)
        elif is_open and line == MIDDLE_MARKER:
            list_line.append(number)
    return list_line


class MergeConflictMarkerRule(LintRule):
    id = "merge-conflict-marker"
    group = "모양"
    blocks = "커밋된 병합 충돌 표지(`<<<<<<<` · `=======` · `>>>>>>>` 줄)"
    why_not_type = "충돌 표지는 파일 글이라 형식이 말하지 못하고, 컴파일러는 C++ 만 본다(문서 · 스크립트 · 데이터는 늦게 깨진다)"
    roots = ("",)
    suffixes = TEXT_SUFFIXES
    caches_inspect = True

    def inspect(self, file: SourceFile) -> list[int]:
        return find_marker_lines(file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[int]]) -> list[Problem]:
        return [Problem(f"병합 충돌 표지가 남았다(줄 {', '.join(map(str, lines))}) — 충돌을 풀고 표지를 지운다", path, lines[0]) for path, lines in found.items()]

    def self_check(self) -> None:
        conflict = "a\n<<<<<<< HEAD\nx\n=======\ny\n>>>>>>> w-ro\nb\n"
        assert find_marker_lines(conflict) == [2, 4, 6], find_marker_lines(conflict)
        assert find_marker_lines("제목\n=======\n본문\n") == [], "제목 밑줄은 충돌이 아니다"
        assert find_marker_lines("  <<<<<<< x\nx <<<<<<< y\n<<<<<<<<\n") == [], "줄 맨 앞의 표지만 본다"
        assert find_marker_lines("<<<<<<<\n=======\n>>>>>>>") == [1, 2, 3]
        assert find_marker_lines(">>>>>>> left\n=======\n") == [1], "열리지 않은 단독 ======= 는 보지 않는다"
