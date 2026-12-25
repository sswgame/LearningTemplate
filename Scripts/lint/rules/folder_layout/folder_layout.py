"""
Scripts/lint/rules/folder_layout/folder_layout.py

파일 자리 규칙(`docs/agents/FolderLayout.md` 4 절)을 경로로 막는다 — 표는 `Config/Lint/FolderLayout.json`.
  1. 잡동사니 폴더 이름(`Util` · `Utility` · `Helpers` · `Misc` …) 금지 — 하는 일(Encoding · Algorithm · Hash …)로 묶는다.
     최상위 층 이름(`_layerOnlyFolderNames` — Foundation)도 층 안 폴더 이름으로 쓰지 않는다(`Runtime` 안의 `Foundation` 폴더가 층 `Foundation` 과 겹쳤다).
  2. 기능 폴더의 `Component/` 에는 컴포넌트(`*Component` · 허용 끝말)만 — 씬 서비스 · 질의 · 검사는 `<기능>/Scene/`.
  3. 잡동사니 파일 줄기(`_bannedFileStems` — 끝 낱말이 `Types` · `Support` · `Defines` · `Helpers` · `Misc`) 금지 — 파일 이름은 내용으로. 온라인 키트의 `<Kit>Types.h` 와 그 테스트 `Test<Kit>Types.cpp` 만 뼈대가 짓는 자리다.
  4. 파일 이름 = 주 형식: `X.h` 는 형식 · 이름공간 · 별칭 `X` 를 선언하고(인터페이스는 `IX.h`), 짝 헤더 없는 `X.cpp` 는 `X`(또는 `X` 의 앞머리 형식)의 멤버를 정의하거나
     진입점(`main` · 테스트 케이스)이다. `*Fwd.h` · `*Macros.h` · `pch.h` · 생성 파일 · `<Kit>Types.h` 는 뺀다. 여러 형식을 일부러 모은 헤더는 `_multiTypeHeaders` 에 까닭과 함께.
     파일 이름으로 형식을 찾는다(언리얼 · 유니티도 형식 하나에 파일 하나) — `ParserDefines` · `AppearanceTypes` 처럼 이름이 내용을 말하지 못한 파일이 쌓였다(2026-11-27 이름 점검).

왜 린트인가. 폴더 자리는 형식이 말하지 못한다. 기준표 없이 "처음 쓰는 쪽" · 이름 낱말로 자리를 정해 RegistrationList(String 폴더) · StringUtil(Container) 같은
어긋남이 쌓였다(FolderMoves 13 절, 2026-11-08 전수 조사). 1 · 2 · 3 은 경로만, 4 는 헤더 · .cpp 글을 본다.
3 · 4 의 지금 위반은 기준선(`Scripts/lint/rules/folder_layout/FolderLayoutBaseline.json`, 파일 → 종류 → 수)에 두고 새 파일만 멈춘다. 줄면 `--ratchet`, 올리는 것은 통합의 `--accept` 뿐이다.
  5. 구성이 빼는 폴더의 자리 표(`Config/Build/DevFolders.json` · `TargetFolders.json`)가 실제 폴더와 맞는다: `Source/` 의 `Dev/` · `Client/` · `Server/` · `Headless/` 는
     표가 연 자리에만 있고, 표의 줄은 있는 폴더를 가리킨다. CMake(`ExcludedSources.cmake`)는 같은 표로 빼는 정규식만 만든다. 표 밖 `Dev/` 를 배포가 조용히 짓지 않게
     커밋에서 막는다(구성마다 소스 트리 전체를 다시 훑지 않는다). 표 줄 검사는 저장소 전체 · 표를 고친 커밋 · `Source/` 에서 지운 파일이 있는 커밋에서 돈다.
  6. `Engine`(과 `Dev/Engine` · 테스트 거울) 최상위에는 분류 폴더만, 형제 폴더 이름에 `Core` · `Notify` 를 붙인 평행 폴더 금지(`AnimationCore` 가 `Animation` 곁에 섰다).
"""

from __future__ import annotations

import functools
import re
from typing import Any, Callable, Mapping, Sequence
from common.config_file import require_table
from common.project_paths import SOURCE_ROOT, UNIT_TEST_ROOT, find_module_path, is_test_path
from common.project_constants import CPP_PAIR_SUFFIXES, DEV_FOLDERS_FILE, ENGINE_CPP_SUFFIXES, ONLINE_KIT_ROOT

from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_staged_renames
from lint.name_collection import split_words
from lint.rule_tables import Baseline, ExceptionTable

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
TARGET_FOLDER_TABLE = "Config/Build/TargetFolders.json"
#: (표, 칸, 그 칸이 여는 폴더 이름) — ExcludedSources.cmake 의 `sw_read_source_folder_table`(SourceFolderTable.cmake) 호출과 같은 넷
SOURCE_FOLDER_SECTIONS = ((DEV_FOLDERS_FILE, "_devFolderAllowed", "Dev"), (TARGET_FOLDER_TABLE, "_clientOnlyFolders", "Client"),
                          (TARGET_FOLDER_TABLE, "_serverOnlyFolders", "Server"), (TARGET_FOLDER_TABLE, "_dedicatedServerOnlyFolders", "Headless"))
ENGINE_FOLDER_SECTION = "_serverExcludedEngineFolders"   # 전용 서버가 통째로 짓지 않는 엔진 폴더(TargetFolders.json)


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


def _find_main_type_problem(path: str, code: str, has_header: bool, registration_suffixes: Sequence[str] = ()) -> str | None:
    stem = _get_stem(path)
    if stem.endswith(tuple(registration_suffixes)):   # 등록 파일(`<X>Watches` · `<X>DevCommands` · `<X>SelfTests` …)은 등록하는 것으로 이름 짓는다
        return None
    if path.endswith(".h") and not _declares_main_type(stem, code):
        return (f"{path}: 헤더 이름 '{stem}' 와 같은 형식 · 이름공간을 선언하지 않는다 — 파일을 주 형식 이름으로 바꾸거나, 주 형식이 없으면 쓰는 주인 헤더로 합친다"
                f"(작은 형식은 한 헤더에 함께 둔다, FolderLayout 4 절)")
    if path.endswith(".cpp") and not has_header and not _defines_owner_members(stem, code):
        return f"{path}: 짝 헤더가 없는데 '{stem}'(또는 그 앞머리) 형식의 멤버도 진입점도 없다 — 정의하는 형식 이름으로 바꾼다(FolderLayout 4 절)"
    return None


def _resolve_header_rows(found: Mapping[str, list[tuple[str, str]]], has_header: Callable[[str], bool]) -> dict[str, list[tuple[str, str]]]:
    """inspect 의 `NO_HEADER` 줄을 짝 헤더가 없는 .cpp 에서만 앞머리를 떼고 남긴다. 헤더는 그런 줄이 있는 파일만 묻는다."""
    def resolve(path: str, rows: list[tuple[str, str]]) -> list[tuple[str, str]]:
        if not any(kind.startswith(NO_HEADER) for kind, _ in rows):
            return rows
        keep = not has_header(path)
        return [(kind.removeprefix(NO_HEADER), text) for kind, text in rows if keep or not kind.startswith(NO_HEADER)]

    return {path: resolve(path, rows) for path, rows in found.items()}


def _find_problems(list_path: list[str], table: dict) -> list[str]:
    banned = {name.lower(): reason for name, reason in table["_bannedFolderNames"].items()}
    layer_only = table.get("_layerOnlyFolderNames", {})
    component_roots = tuple(table["_componentFolderModel"])
    component_suffixes = tuple(table["_componentSuffixes"])
    list_problem: list[str] = []
    seen_folder: set[str] = set()
    for relative in list_path:
        parts = relative.split("/")
        for index, folder in enumerate(parts[:-1]):
            prefix = "/".join(parts[: index + 1]) + "/"
            if prefix in seen_folder:
                continue
            if folder.lower() in banned:
                seen_folder.add(prefix)
                list_problem.append(f"{prefix}: 잡동사니 폴더 '{folder}' — {banned[folder.lower()]}")
            elif index > 1 and folder in layer_only:   # `Source/<층>/` 자리(index 1)만 층 이름을 쓴다
                seen_folder.add(prefix)
                list_problem.append(f"{prefix}: '{folder}' 는 최상위 층 이름이라 층 안 폴더 이름으로 쓰지 않는다 — {layer_only[folder]}")
        if "Component" in parts[:-1] and not is_test_path(relative) and not relative.startswith(component_roots):
            stem = parts[-1].split(".")[0]
            if not stem.endswith(component_suffixes):
                list_problem.append(f"{relative}: `Component/` 에는 컴포넌트만 — 씬 서비스 · 질의 · 검사는 `<기능>/Scene/`(FolderLayout 4 절)")
    return list_problem


def _find_category_problems(list_path: Sequence[str], table: Mapping[str, Any], folder_exists: Callable[[str], bool]) -> list[str]:
    """`Engine`(과 거울) 최상위의 분류 밖 폴더, 그리고 형제 `X/` 곁의 `XCore/` · `XNotify/` 평행 폴더."""
    categories = set(table["_engineCategories"])
    suffixes = tuple(table["_parallelFolderSuffixes"])
    set_configuration = {name for _, _, name in SOURCE_FOLDER_SECTIONS}   # `Client/` 같은 구성 폴더의 자리는 5 의 표가 본다
    list_problem: list[str] = []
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
                list_problem.append(f"{prefix}: `Engine` 최상위에는 분류 폴더만 둔다 — {' · '.join(table['_engineCategories'])} 아래로 옮긴다(FolderLayout 2 절)")
            for suffix in suffixes:
                base = folder.removesuffix(suffix)
                if base and base != folder and folder_exists(f"{parent}{base}"):
                    list_problem.append(f"{prefix}: `{base}/` 곁의 평행 폴더다 — `{base}/{suffix}/` 로 넣는다(FolderLayout 2 절)")
    return list_problem


def _find_named_folder(path: str, name: str) -> str | None:
    """@p path 의 첫 `<name>/` 폴더까지(`Source/<폴더>/Dev/<하위>/<파일>` → `Source/<폴더>/Dev/`). 더 깊은 같은 이름 폴더는 바깥 폴더를 따른다. 없으면 None."""
    index = f"/{path}".find(f"/{name}/")
    return None if index == -1 else path[:index + len(name) + 1]


def _find_folder_table_problems(list_source: Sequence[str], tables: Mapping[str, Mapping[str, Any]], check_rows: bool) -> list[str]:
    """
    `Source/` 파일 @p list_source 와 자리 표 @p tables(표 경로 → JSON)를 견준다. 표 밖 `<이름>/` 폴더는 늘, 가리키는 폴더가 없는 줄은 @p check_rows 일 때만 낸다
    (@p list_source 가 저장소 전체여야 "없다" 고 말할 수 있다). 줄이 `<이름>/` 로 끝나면 그 폴더 하나, 아니면 그 아래 어느 `<이름>/` 든이다.
    """
    list_problem: list[str] = []
    for table_path, section, name in SOURCE_FOLDER_SECTIONS:
        rows = tables[table_path][section]
        set_used: set[str] = set()
        for folder in sorted({folder for path in list_source if (folder := _find_named_folder(path, name)) is not None}):
            list_hit = [row for row in rows if folder.startswith(row)]
            set_used.update(list_hit)
            if not list_hit:
                list_problem.append(f"{folder}: `{name}/` 폴더가 {table_path} 의 {section} 밖에 있다 — 까닭과 함께 줄을 적거나, 그 구성이 지어야 하는 코드면 폴더 이름을 바꾼다")
        if check_rows:
            list_problem += [f"{table_path}: {section} 의 '{row}' 가 가리키는 `{name}/` 폴더가 없다 — 옮겼으면 줄도 고친다" for row in rows if row not in set_used]
    if check_rows:
        list_problem += [f"{TARGET_FOLDER_TABLE}: {ENGINE_FOLDER_SECTION} 의 '{row}' 폴더가 없다 — 옮겼으면 줄도 고친다"
                         for row in tables[TARGET_FOLDER_TABLE][ENGINE_FOLDER_SECTION] if not any(path.startswith(row) for path in list_source)]
    return list_problem


def _compare_rows(found: Mapping[str, list[tuple[str, str]]], baseline: Baseline, list_path: Sequence[str], map_old: Mapping[str, str]) -> list[str]:
    """(종류, 안내) 를 파일마다 기준선과 견준다 — 늘면 그 종류의 안내, 줄면 래칫 안내."""
    list_problem: list[str] = []
    for path, kind, limit, count in baseline.find_changes(_count_rows(found), list_path, map_old):
        if count > limit:
            list_problem += [hint for row_kind, hint in found[path] if row_kind == kind]
        else:
            list_problem.append(baseline.describe_lowered(path, kind, limit, count, FolderLayoutRule.id))
    return list_problem


def _count_rows(found: Mapping[str, list[tuple[str, str]]]) -> dict[str, dict[str, int]]:
    map_count: dict[str, dict[str, int]] = {}
    for path, rows in found.items():
        for kind, _ in rows:
            if kind == KEPT:
                continue
            map_count.setdefault(path, {}).setdefault(kind, 0)
            map_count[path][kind] += 1
    return map_count


class FolderLayoutRule(LintRule):
    id = "folder-layout"
    group = "경계"
    blocks = "잡동사니 폴더 · Component 폴더 · 잡동사니 파일 줄기 · 파일 이름 = 주 형식 · 구성이 빼는 폴더의 자리 표"
    why_not_type = "파일 자리 · 이름은 형식이 아니다"
    tables = ("", "Baseline")

    roots = (SOURCE_ROOT, UNIT_TEST_ROOT)
    suffixes = ENGINE_CPP_SUFFIXES

    caches_inspect = True

    def inspect(self, file: SourceFile) -> list[tuple[str, str]]:
        """
        (기준선 종류, 안내) — 잡동사니 줄기와 주 형식. 예외가 판정을 막았으면 (`kept`, 칸) 줄 — inspect 는 자식 프로세스라 표의 쓴 줄 기록이 부모에 닿지 않는다.
        .cpp 는 짝 헤더가 없다고 보고 판정해 종류 앞에 `NO_HEADER` 를 붙인다. 짝 헤더가 있는지는 `resolve_rows` 가 부모에서 묻는다(결과가 파일 글로만 정해져야 캐시된다).
        """
        table = self.table
        rows: list[tuple[str, str]] = []
        stem_word = _find_banned_stem(file.path, table["_bannedFileStems"])
        if stem_word is not None:
            rows.append((f"stem:{stem_word}", f"{file.path}: 파일 줄기 끝 '{stem_word}' 는 잡동사니 이름이다 — {table['_bannedFileStems'][stem_word]}"))
        if _is_main_type_target(file.path):
            problem = _find_main_type_problem(file.path, file.code_with_macros, file.path.endswith(".h"), table["_registrationFileSuffixes"])
            if problem is not None:
                kind, text = (KEPT, "_multiTypeHeaders") if file.path in table["_multiTypeHeaders"] else ("main-type", problem)
                rows.append((NO_HEADER + kind if file.path.endswith(".cpp") else kind, text))
        return rows

    def resolve_rows(self, found: Mapping[str, list[tuple[str, str]]]) -> dict[str, list[tuple[str, str]]]:
        """짝 헤더는 디스크에서 묻는다(스테이지 범위에서도 inspect 가 묻던 대로)."""
        return _resolve_header_rows(found, lambda path: (self.root / (path[:-len(".cpp")] + ".h")).is_file())

    @functools.cached_property
    def table(self) -> dict:
        return self.read_table()

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[str, str]]]) -> list[str]:
        found = self.resolve_rows(found)
        table = self.read_table()
        exceptions = ExceptionTable(self.get_table(), table, ("_multiTypeHeaders",))
        for path, rows in found.items():
            for kind, section in rows:
                if kind == KEPT:
                    exceptions.mark_used(section, path)
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_problem = _find_problems(scope.select(("Source",)), table) + _compare_rows(found, baseline, list_path, map_old)
        list_problem += self.find_folder_table_problems(scope)
        list_problem += _find_category_problems(list_path, table, lambda folder: (self.root / folder).is_dir())
        if scope.whole_repo:
            list_problem += baseline.list_missing(set(scope.list_file))
        return list_problem + exceptions.list_problems(scope.whole_repo)

    def find_folder_table_problems(self, scope: LintScope) -> list[str]:
        """자리 표 검사(5). 표 줄은 저장소 전체를 봐야 판정하므로 표를 고쳤거나 `Source/` 파일을 지운 커밋이면 git 이 아는 `Source/` 파일 전체로 본다."""
        set_table = {DEV_FOLDERS_FILE, TARGET_FOLDER_TABLE}
        check_rows = (scope.whole_repo or any(path in set_table for path in (*scope.list_file, *scope.list_removed))
                      or any(path.startswith(SOURCE_ROOT) for path in scope.list_removed))
        if check_rows and not scope.whole_repo:
            list_source = [path for path in list_repo_files(self.root) if path.startswith(SOURCE_ROOT)]
        else:
            list_source = scope.select(("Source",))
        tables = {path: require_table(self.root / path) for path in sorted(set_table)}
        return _find_folder_table_problems(list_source, tables, check_rows)

    baseline_comment = BASELINE_COMMENT

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        return _count_rows(self.resolve_rows(found))

    def self_check(self) -> None:
        table = {"_bannedFolderNames": {"Utils": "기능 이름으로"}, "_componentFolderModel": ["Source/Game/Framework/Runtime/"], "_componentSuffixes": ["Component"]}
        list_problem = _find_problems(["Source/Engine/Utils/A.h", "Source/Engine/utils/B.h", "Source/Engine/X/Component/FooComponent.h",
                                    "Source/Engine/X/Component/FooQuery.h", "Source/Game/Framework/Runtime/Component/Any.h", "Test/Unit/Engine/X/Component/T.cpp"], table)
        assert list_problem == ["Source/Engine/Utils/: 잡동사니 폴더 'Utils' — 기능 이름으로", "Source/Engine/utils/: 잡동사니 폴더 'utils' — 기능 이름으로",
                               "Source/Engine/X/Component/FooQuery.h: `Component/` 에는 컴포넌트만 — 씬 서비스 · 질의 · 검사는 `<기능>/Scene/`(FolderLayout 4 절)"], list_problem
        layer_table = {**table, "_layerOnlyFolderNames": {"Foundation": "바닥은 Base"}}
        assert _find_problems(["Source/Foundation/Network/A.h"], layer_table) == []   # 음성: 최상위 층 자리
        assert _find_problems(["Source/Game/Framework/Runtime/Foundation/A.h"], layer_table) == [
            "Source/Game/Framework/Runtime/Foundation/: 'Foundation' 는 최상위 층 이름이라 층 안 폴더 이름으로 쓰지 않는다 — 바닥은 Base"]   # 양성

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
        assert _find_main_type_problem("Source/A/SpinLock.h", 'class SW_CAPABILITY( "SpinLock" ) SpinLock { };', True) is None   # 인자 있는 속성 매크로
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

        category_table = {"_categoryRoots": ["Source/Engine/"], "_engineCategories": ["Animation"], "_parallelFolderSuffixes": ["Core", "Notify"]}
        set_folder = {"Source/Engine/Animation", "Source/Kits/Online"}
        list_category = _find_category_problems(["Source/Engine/Animation/Core/a.h", "Source/Engine/a.h", "Source/Engine/Client/c.h", "Source/Kits/Online/OnlineCore/b.h"], category_table, set_folder.__contains__)
        assert list_category == [], list_category   # 음성: 분류 폴더 · 뿌리의 파일 · 형제 `Online/` 이 없는 OnlineCore
        list_category = _find_category_problems(["Source/Engine/AnimationCore/a.h", "Source/Engine/Client/Renderer/b.h"], category_table, set_folder.__contains__)
        assert [line.split(":")[0] for line in list_category] == ["Source/Engine/AnimationCore/"] * 2 + ["Source/Engine/Client/Renderer/"], list_category   # 양성: 분류 밖 · 평행 · 구성 폴더 안

        assert _find_named_folder("Source/A/Dev/B/Dev/x.h", "Dev") == "Source/A/Dev/" and _find_named_folder("Source/A/Devices/x.h", "Dev") is None
        tables = {DEV_FOLDERS_FILE: {"_devFolderAllowed": {"Source/Dev/": "", "Source/Game/Samples/": ""}},
                  TARGET_FOLDER_TABLE: {"_clientOnlyFolders": {"Source/Game/Kits/": ""}, "_serverOnlyFolders": {"Source/Engine/Net/Server/": ""},
                                        "_dedicatedServerOnlyFolders": {"Source/Engine/Platform/Window/Headless/": ""}, ENGINE_FOLDER_SECTION: {"Source/Engine/Audio/": ""}}}
        list_good = ["Source/Dev/Tools/a.cpp", "Source/Game/Samples/Hub/Dev/b.cpp", "Source/Game/Kits/Chat/Client/Sub/Client/c.cpp", "Source/Engine/Net/Server/d.cpp",
                     "Source/Engine/Platform/Window/Headless/e.cpp", "Source/Engine/Audio/f.cpp"]
        assert _find_folder_table_problems(list_good, tables, True) == []   # 음성: 표가 연 자리 · 바깥 폴더를 따르는 깊은 `Client/`
        list_stray = _find_folder_table_problems(["Source/Engine/World/Scene/Dev/a.cpp", "Source/Engine/Gameplay/Server/b.cpp", "Source/Engine/Platform/Window/Headless/Sub/c.cpp"], tables, False)
        assert [line.split(":")[0] for line in list_stray] == ["Source/Engine/World/Scene/Dev/", "Source/Engine/Gameplay/Server/"], list_stray   # 양성: 표 밖 폴더(줄 검사는 꺼짐)
        list_row = _find_folder_table_problems(["Source/Dev/x.h"], tables, True)
        assert len(list_row) == 5 and all("없다" in line for line in list_row), list_row   # 양성: 가리키는 폴더가 없는 줄(Samples · Kits · Server · Headless · Audio)
        assert _find_folder_table_problems(["Source/Engine/Net/Server/Sub/x.cpp"], tables, False) == []   # 음성: `Server/` 로 끝나는 줄은 그 폴더 하나 — 그 아래는 같은 폴더

        baseline = Baseline("t.json", {"_comment": "t", "_files": {"Source/A/B.h": {"main-type": 1}}})
        found = {"Source/A/B.h": [("main-type", "b")], "Source/A/C.h": [("stem:Types", "c")]}
        assert _compare_rows(found, baseline, ["Source/A/B.h", "Source/A/C.h"], {}) == ["c"]   # 기준선 안은 통과, 새 파일은 멈춘다
        assert "줄었다" in _compare_rows({}, baseline, ["Source/A/B.h"], {})[0]
