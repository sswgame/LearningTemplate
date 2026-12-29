"""
Scripts/Test/source_edit/test_create_kit.py

키트 뼈대 만들기(`create-kit` — 일반 키트와 Runtime · Server 로 나뉜 온라인 키트) 검사와, 만든 뼈대가 저장소 규칙을 지키는지 보는 판정.

실행: python -X utf8 Scripts/Test/source_edit/test_create_kit.py (CTest `Scripts.CreateKit`).
"""

from __future__ import annotations

import functools
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.cpp_text import CPP_COMMENT_PATTERN, CPP_IDENTIFIER, CPP_LITERAL_PATTERN, merge_text  # noqa: E402
from common.include_graph import QUOTED_INCLUDE  # noqa: E402
from common.module_manifest import fill_kit_manifest, find_kit_manifest_problem  # noqa: E402
from common.project_constants import CPP_PAIR_SUFFIXES, FILE_CATALOG_REFERENCE_TABLE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from source_edit.create_kit import (GROUP as ONLINE_GROUP, KIT_NAME_HEADER, KIT_ROOT, ONLINE_KIT_ROOT, add_kit_name,
                                    add_reference_rows, describe_invalid_request, find_free_method_range, find_genre_base_module, make_files, make_online_files, make_plan)  # noqa: E402


# ------------------------------------------------------------------------------
# 키트 뼈대(create-kit 의 일반 · 온라인 키트)의 C++ 이 지금 저장소의 API 와 맞는지 빌드 없이 본다.
#
# 뼈대는 글이라 엔진 형식의 이름 · 자리가 바뀌어도 아무 빌드도 깨지지 않는다(키트 이름 상수가 다른 헤더로 옮겨진 뒤 온라인 뼈대가 조용히 낡았다).
# 파일마다 include 를 저장소에서 끝까지 따라가, 쓴 이름(대문자로 시작하는 이름 · 부르는 함수)이 그 헤더들이나 뼈대 자신에 있는지 대조한다.
# ------------------------------------------------------------------------------
PCH = "Engine/pch.h"   # GameFramework 모듈이 쓰는 pch
NOISE = re.compile(rf'{CPP_COMMENT_PATTERN}|{CPP_LITERAL_PATTERN}|^\s*#\s*include[^\n]*', re.S | re.M)
USED_NAME = re.compile(r"(?<![\w$])([A-Z]\w+)|(?<![\w$])([a-z]\w*)\s*\(")
KEYWORDS = frozenset({"if", "for", "while", "switch", "return", "sizeof", "catch", "static_assert", "decltype", "alignof"})
DLL_API_RULES = "cmake/Modules/Build/TargetCompileRules.cmake"
DLL_API_MACRO_LIST = re.compile(r"set\(macros_\w+ ([^)]*)\)")


def _read_dll_api_macros() -> frozenset[str]:
    """내보내기 매크로(`SW_KIT_API` · `…_EXTERN_TEMPLATE`) 이름. 값은 CMake 가 컴파일 정의로 주어 어느 헤더에도 정의가 없다(`sw_get_dll_api_macros`)."""
    text = (get_project_root() / DLL_API_RULES).read_text(encoding="utf-8")
    names = frozenset(name for group in DLL_API_MACRO_LIST.findall(text) for name in CPP_IDENTIFIER.findall(group))
    if not names:
        raise RuntimeError(f"{DLL_API_RULES}: sw_get_dll_api_macros 의 매크로 목록을 읽지 못했다")
    return names


def _scan_text(text: str) -> tuple[frozenset[str], tuple[str, ...]]:
    """글 하나의 (낱말, 따옴표 include)."""
    return frozenset(CPP_IDENTIFIER.findall(text)), tuple(QUOTED_INCLUDE.findall(text))


@functools.cache
def _scan_repository_include(include: str) -> tuple[frozenset[str], tuple[str, ...]] | None:
    """저장소의 include 뿌리(`Source/` · 개발 구성의 `Test/`)에 있는 헤더의 `_scan_text`. 없으면 None.
    뼈대 파일마다 같은 엔진 헤더 닫힘(pch 아래 수백 개)을 다시 읽고 훑지 않게 프로세스에 한 번만 본다(테스트 하나 안에서 저장소는 바뀌지 않는다)."""
    for root in ("Source", "Test"):
        path = get_project_root() / root / include
        if path.is_file():
            return _scan_text(path.read_text(encoding="utf-8", errors="replace"))
    return None


def _scan_included_file(include: str, include_path: str, map_file: dict[str, str]) -> tuple[frozenset[str], tuple[str, ...]] | None:
    """include 의 `_scan_text`. 뼈대 안의 파일(`include_path` 머리)이면 뼈대에서, 아니면 저장소에서 읽는다. 없으면 None."""
    if include.startswith(include_path + "/"):
        text = map_file.get(include[len(include_path) + 1:])
        return None if text is None else _scan_text(text)
    return _scan_repository_include(include)


def _find_problems(map_file: dict[str, str], include_path: str, tag: str, set_own: set[str]) -> list[str]:
    """
    `map_file` 은 키트 폴더 기준 경로 → 글, `include_path` 는 키트 폴더의 include 머리(`Game/Framework/Kits/<묶음>/<이름>`), `tag` 는 키트 이름(그 이름이 든 것은 뼈대 자신의 것),
    `set_own` 은 키트 이름이 들지 않은 뼈대 자신의 이름이다.
    """
    list_problem: list[str] = []
    set_dll_api_macro = _read_dll_api_macros()
    for relative, text in map_file.items():
        if not relative.endswith(CPP_PAIR_SUFFIXES):
            continue
        set_known: set[str] = set(set_dll_api_macro)
        set_seen: set[str] = set()
        list_pending = QUOTED_INCLUDE.findall(text)
        for include in list_pending:
            if _scan_included_file(PCH if include == "pch.h" else include, include_path, map_file) is None:
                list_problem.append(f"{relative}: include '{include}' 가 없다")
        while list_pending:
            include = list_pending.pop()
            include = PCH if include == "pch.h" else include
            if include in set_seen:
                continue
            set_seen.add(include)
            scanned = _scan_included_file(include, include_path, map_file)
            if scanned is None:
                continue   # 생성 헤더 · 외부 헤더 — 뼈대가 직접 적은 것은 위에서 봤다
            set_known.update(scanned[0])
            list_pending.extend(scanned[1])
        for match in USED_NAME.finditer(NOISE.sub(" ", text)):
            name = match.group(1) or match.group(2)
            if name not in KEYWORDS | set_own and tag not in name and tag[0].lower() + tag[1:] not in name and name not in set_known:
                list_problem.append(f"{relative}: '{name}' 이 include 한 어느 헤더에도 없다")
    return sorted(set(list_problem))


def _find_split_namespace_files(map_file: dict[str, str]) -> list[str]:
    """합칠 수 있는 `namespace sw` 블록이 남은 뼈대 파일(CppStyle.md — 파일마다 블록 하나). 뼈대 글은 저장소에 없어 `cpp-style` 린트가 보지 못한다."""
    return sorted(relative for relative, text in map_file.items() if relative.endswith(CPP_PAIR_SUFFIXES) and merge_text(text)[1])


def _find_naming_problems(map_file: dict[str, str], kit_root: str, tag: str) -> list[str]:
    """
    뼈대를 `kit_root`(저장소 기준 `Source/…/<키트>`) 아래 파일처럼 이름 린트(naming-words)에 다시 넣는다 — 뼈대 글은 저장소에 없어 커밋 훅이 보지 못하고,
    뼈대로 만든 키트마다 같은 금지 낱말 · 끝말이 새로 들어온다. 키트 이름(`tag`)이 든 이름은 낱말 표에 없는 것이 당연해 뺀다. 새 파일이라 기준선은 0 이다.
    """
    from lint.lint_rule import SourceFile, find_rules

    rule = find_rules(get_project_root())["naming-words"]
    lowered = tag[0].lower() + tag[1:]
    list_problem: list[str] = []
    for relative, text in sorted(map_file.items()):
        path = f"{kit_root}/{relative}"
        rows = (rule.inspect(SourceFile(path, text)) if rule.selects(path) else []) + rule.names.classify_path(path)
        # "kept" 줄은 예외 칸이 판정을 막았다는 표시다(낡은 예외 판정용) — 문제로 세지 않는다
        list_problem += [row.hint for row in rows if row.rule != "kept" and tag not in row.name and lowered not in row.name]
    return list_problem


# ------------------------------------------------------------------------------
# create-kit 회귀 검사 — 뼈대의 파일 자리 · 매니페스트 의존 · 이름 바꿔 넣기, 카탈로그 키 표 줄, 만들 수 없는 요청의 거절.
# ------------------------------------------------------------------------------
GROUP = "Feature/World"


def _list_dependency(text: str) -> list[str]:
    """뼈대 매니페스트 글 @p text 가 적은 의존(폴더가 채우는 늘 있는 의존은 빠져 있다)."""
    return [row["_name"] for row in json.loads(text).get("_listDependency", [])]


def _find_manifest_problems(files: dict[str, str], kit_path: str) -> list[str]:
    """뼈대 매니페스트 가운데 자리가 틀렸거나, 채워지는 칸을 적었거나, 파일 이름이 폴더가 정하는 이름과 다른 것."""
    list_problem: list[str] = []
    for relative, text in files.items():
        if relative.endswith(".module.json"):
            folder = f"{kit_path}/{relative}".removeprefix("Source/").rpartition("/")[0]
            problem = find_kit_manifest_problem(json.loads(text), folder)
            if problem is not None or f"{fill_kit_manifest(json.loads(text), folder)['_name']}.module.json" != relative.rpartition("/")[2]:
                list_problem.append(f"{relative}: {problem}")
    return list_problem


class NewKitTest(unittest.TestCase):
    def setUp(self) -> None:
        self._files = make_files("ZzFishing", GROUP)

    def test_manifests_write_only_what_the_folder_does_not_decide(self) -> None:
        self.assertEqual(_find_manifest_problems(self._files, f"{KIT_ROOT}/{GROUP}/ZzFishing"), [])
        self.assertEqual(list(json.loads(self._files["Game_ZzFishing.module.json"])), ["_description"])
        self.assertEqual(list(json.loads(self._files["Editor/Game_EditorPlugin_ZzFishing.module.json"])), ["_description"])
        self.assertEqual([relative for relative in self._files if relative.endswith("CMakeLists.txt")], [])   # 타깃은 매니페스트로 만든다(`sw_add_modules_of_type`)

    def test_includes_inside_the_kit_point_at_written_files(self) -> None:
        prefix = f'#include "Game/Framework/Kits/{GROUP}/ZzFishing/'
        for relative, text in self._files.items():
            for line in text.splitlines():
                if line.startswith(prefix):
                    self.assertIn(line[len(prefix):].rstrip('"'), self._files, relative)

    def test_code_uses_only_names_the_repository_has(self) -> None:
        set_own = {"getEntry", "findEntry", "getEntries", "hasEntry", "validateEntries", "ReadsEntriesAndRejectsDuplicates", "applyPlayerDamage", "getPlayerHealthRatio"}
        self.assertEqual(_find_problems(self._files, f"Game/Framework/Kits/{GROUP}/ZzFishing", "ZzFishing", set_own), [])

    def test_skeleton_passes_the_naming_lint(self) -> None:
        self.assertEqual(_find_naming_problems(self._files, f"{KIT_ROOT}/{GROUP}/ZzFishing", "ZzFishing"), [])
        bad = dict(self._files, **{"ZzFishingWatch.h": "struct LiveReloadWatch {};\n"})   # 음성 대조: 금지 구절을 넣으면 잡는다
        self.assertEqual(len(_find_naming_problems(bad, f"{KIT_ROOT}/{GROUP}/ZzFishing", "ZzFishing")), 1)

    def test_each_file_has_one_namespace_sw(self) -> None:
        self.assertEqual(_find_split_namespace_files(self._files), [])

    def test_game_mode_uses_the_runtime_types(self) -> None:
        game_mode = self._files["Component/ZzFishingGameModeComponent.cpp"]
        for expected in ("finishMatch( MatchResult::Lose )", "TeamAttitudeInfo::isHostileTeam(", "DepletionUtil::take(", "DepletionUtil::ratio("):
            self.assertIn(expected, game_mode)
        self.assertIn("public MatchGameModeComponent", self._files["Component/ZzFishingGameModeComponent.h"])

    def test_no_placeholder_is_left(self) -> None:
        for relative, text in self._files.items():
            self.assertNotIn("{name}", text, relative)
            self.assertEqual(text.count("{"), text.count("}"), relative)

    def test_reference_rows_are_added_once(self) -> None:
        table = (get_project_root() / FILE_CATALOG_REFERENCE_TABLE).read_bytes().decode("utf-8")
        added = add_reference_rows(table, "ZzFishing")
        self.assertIn('<CatalogKey tag="ZzFishingDef" catalog="ZzFishingCatalog" entry="Entry"/>', added)
        self.assertIn('<Field owner="ZzFishingComponent" field="_entry" tag="ZzFishingDef"/>', added)
        self.assertNotIn('<Cooked root="ZzFishingCatalog"', added)   # 프레임 루트는 선언에서 구워진다 — 표에 다시 적으면 겹친 줄이라 표가 읽히지 않는다
        self.assertIn('static constexpr const utf8* kXMLRootName = "ZzFishingCatalog";', self._files["ZzFishingCatalog.h"])
        self.assertEqual(add_reference_rows(added, "ZzFishing"), added)
        with self.assertRaises(RuntimeError):
            add_reference_rows("<Other/>", "ZzFishing")

    def test_plan_picks_the_skeleton_by_group(self) -> None:
        root = get_project_root()
        plan = make_plan(root, "ZzFishing", GROUP)
        self.assertIn(f"{KIT_ROOT}/{GROUP}/ZzFishing/Game_ZzFishing.module.json", plan.map_file)
        self.assertEqual([row[0] for row in plan.list_table], [FILE_CATALOG_REFERENCE_TABLE])
        online = make_plan(root, "ZzGuildHall", "Feature/Online")
        self.assertIn(f"{KIT_ROOT}/Feature/Online/ZzGuildHall/Server/Game_Server_ZzGuildHall.module.json", online.map_file)
        test_root = f"Test/Unit/{KIT_ROOT[len('Source/'):]}"   # 테스트는 키트 경로를 비춘 Test/Unit 아래다
        self.assertIn(f"{test_root}/{GROUP}/ZzFishing/TestZzFishingCatalog.cpp", plan.map_file)
        self.assertIn(f"{test_root}/Feature/Online/ZzGuildHall/Server/TestZzGuildHallService.cpp", online.map_file)
        self.assertFalse(any("/Tests/" in path for path in [*plan.map_file, *online.map_file]))
        self.assertEqual(len(online.list_table), 1)
        self.assertTrue(all(text != new_text for _, text, new_text in online.list_table))

    def test_genre_kit_depends_on_its_genre_base_kit(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / KIT_ROOT / "Genre/Action/ActionBase").mkdir(parents=True)
            (root / KIT_ROOT / "Genre/Casual").mkdir(parents=True)
            (root / KIT_ROOT / "Feature/World/WorldBase").mkdir(parents=True)
            self.assertEqual(find_genre_base_module(root, "ZzDuel", "Genre/Action"), "Game_ActionBase")
            self.assertIsNone(find_genre_base_module(root, "ActionBase", "Genre/Action"))   # 바탕 키트는 자신에게 기대지 않는다
            self.assertIsNone(find_genre_base_module(root, "ZzParty", "Genre/Casual"))      # 바탕 키트가 없는 장르
            self.assertIsNone(find_genre_base_module(root, "ZzFishing", "Feature/World"))   # 기능 키트는 장르 바탕을 보지 않는다
        self.assertEqual(_list_dependency(make_files("ZzDuel", "Genre/Action", "Game_ActionBase")["Game_ZzDuel.module.json"]), ["Game_ActionBase"])
        self.assertEqual(_list_dependency(self._files["Game_ZzFishing.module.json"]), [])

    def test_invalid_requests_are_refused(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for group in (GROUP, "Feature/Online"):
                (root / KIT_ROOT / group).mkdir(parents=True)
            self.assertIsNone(describe_invalid_request(root, "ZzFishing", GROUP))
            self.assertIn("PascalCase", describe_invalid_request(root, "fishing", GROUP) or "")
            self.assertIn("group folder", describe_invalid_request(root, "ZzFishing", "Feature/Nowhere") or "")
            self.assertIn("group folder", describe_invalid_request(root, "ZzFishing", "Feature/../Feature") or "")
            self.assertIsNone(describe_invalid_request(root, "ZzFishing", "Feature/Online"))   # 온라인 묶음은 온라인 뼈대의 검사를 지난다
            (root / KIT_ROOT / GROUP / "Other").mkdir()
            (root / KIT_ROOT / GROUP / "Other" / "Game_ZzFishing.module.json").write_text("{}", encoding="utf-8")
            self.assertIn("already exists", describe_invalid_request(root, "ZzFishing", GROUP) or "")


# ------------------------------------------------------------------------------
# 온라인 키트 뼈대(`create-kit --group Feature/Online`) 회귀 검사 — 뼈대의 파일 자리 · 매니페스트 의존과 대상 · 공유 쪽이 서버 헤더를 보지 않는지 · 쓴 이름이 저장소에 있는지,
# 메서드 영역 고르기, 중앙 표(서버 키트 이름)의 줄, 만들 수 없는 요청의 거절.
# ------------------------------------------------------------------------------
NAME = "ZzGuildHall"
INCLUDE_PATH = f"Game/Framework/Kits/Feature/Online/{NAME}"


def _read_repository_text(relative: str) -> str:
    return (get_project_root() / relative).read_bytes().decode("utf-8")


class NewOnlineKitTest(unittest.TestCase):
    def setUp(self) -> None:
        self._files = make_online_files(NAME, 0x7F00)

    def test_the_file_list(self) -> None:
        self.assertEqual(sorted(self._files), sorted([
            f"Runtime/Game_{NAME}.module.json", f"Runtime/{NAME}Protocol.h", f"Runtime/{NAME}Protocol.cpp", f"Runtime/{NAME}Client.h",
            f"Server/Game_Server_{NAME}.module.json", f"Server/{NAME}Service.h", f"Server/{NAME}Service.cpp",
            f"Server/{NAME}OnlineServerKit.cpp", f"Server/Tests/Test{NAME}Service.cpp"]))

    def test_manifests_split_the_shared_module_from_the_server_module(self) -> None:
        self.assertEqual(_find_manifest_problems(self._files, f"{ONLINE_KIT_ROOT}/{NAME}"), [])
        self.assertEqual(_list_dependency(self._files[f"Runtime/Game_{NAME}.module.json"]), [])
        self.assertEqual(_list_dependency(self._files[f"Server/Game_Server_{NAME}.module.json"]), ["Game_Server_OnlineCore"])

    def test_manifest_columns_match_the_existing_online_kit(self) -> None:
        for relative, existing in ((f"Runtime/Game_{NAME}.module.json", "LiveOps/Runtime/Game_LiveOps.module.json"),
                                   (f"Server/Game_Server_{NAME}.module.json", "LiveOps/Server/Game_Server_LiveOps.module.json")):
            self.assertEqual(list(json.loads(self._files[relative])), list(json.loads(_read_repository_text(f"{ONLINE_KIT_ROOT}/{existing}"))), relative)

    def test_includes_stay_inside_the_manifest_dependencies(self) -> None:
        for relative, text in self._files.items():
            for include in re.findall(r'#include "([^"]+)"', text):
                if relative.startswith("Runtime/"):
                    self.assertNotIn("/Server/", include, f"{relative}: 공유 모듈은 클라이언트에도 든다")
                if include.startswith("Game/Framework/Kits/"):
                    self.assertTrue(include.startswith((INCLUDE_PATH + "/", "Game/Framework/Kits/Feature/Online/OnlineCore/")), f"{relative}: {include}")

    def test_code_uses_only_names_the_repository_has(self) -> None:
        self.assertEqual(_find_problems(self._files, INCLUDE_PATH, NAME, {"Echo", "ResultName", "Table", "EchoIsInsideTheKitRange"}), [])

    def test_client_overrides_every_pure_function(self) -> None:
        """기반에 순수 가상이 늘면 틀도 따라간다 — 빠지면 새 키트의 클라이언트가 추상 클래스라 컴파일되지 않는다(계정 바뀜 훅이 그랬다)."""
        service = "Source/Game/Framework/Runtime/Online/Service"
        unique_pure_name = set(re.findall(r"(\w+)\([^()]*\)(?: const)? = 0;", _read_repository_text(f"{service}/OnlineServiceClient.h")))
        unique_final_name = set(re.findall(r"(\w+)\([^()]*\)(?: const)? final\b", _read_repository_text(f"{service}/OnlineProtocolClient.h")))
        self.assertIn("onServicePush", unique_pure_name & unique_final_name)
        self.assertEqual({name for name in unique_pure_name - unique_final_name if f" {name}(" not in self._files[f"Runtime/{NAME}Client.h"]}, set())

    def test_client_and_service_include_the_protocol(self) -> None:
        for relative in (f"Runtime/{NAME}Client.h", f"Server/{NAME}Service.h"):
            self.assertIn(f'#include "{INCLUDE_PATH}/Runtime/{NAME}Protocol.h"', self._files[relative], relative)

    def test_skeleton_passes_the_naming_lint(self) -> None:
        self.assertEqual(_find_naming_problems(self._files, f"{ONLINE_KIT_ROOT}/{NAME}", NAME), [])

    def test_each_file_has_one_namespace_sw(self) -> None:
        self.assertEqual(_find_split_namespace_files(self._files), [])

    def test_no_placeholder_is_left(self) -> None:
        for relative, text in self._files.items():
            self.assertNotIn("{name}", text, relative)
            self.assertEqual(text.count("{"), text.count("}"), relative)

    def test_the_method_range_is_the_next_free_one(self) -> None:
        self.assertIn("kMethodRange = 0x7F00;", self._files[f"Runtime/{NAME}Protocol.h"])
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaises(RuntimeError):
                find_free_method_range(root)   # 선언을 하나도 못 읽으면 첫 칸을 주지 않는다
            for kit, value in (("A", "0x0300"), ("B", "0x0100"), ("Game", "0x8000")):
                path = root / ONLINE_KIT_ROOT / kit / "Runtime" / f"{kit}Protocol.h"
                path.parent.mkdir(parents=True)
                path.write_text(f"static constexpr uint16 kMethodRange = {value};\n", encoding="utf-8")
            self.assertEqual(find_free_method_range(root), 0x0400)
        root = get_project_root()
        list_protocol = [path.read_text(encoding="utf-8") for path in (root / ONLINE_KIT_ROOT).rglob("*Protocol.h")]
        free = find_free_method_range(root)
        self.assertEqual(free & 0xFF, 0)
        self.assertFalse(any(f"0x{free:04X};" in text for text in list_protocol))

    def test_the_central_table_gets_one_row(self) -> None:
        names = _read_repository_text(KIT_NAME_HEADER)
        added = add_kit_name(names, NAME)
        self.assertIn(f'static constexpr const utf8* k{NAME} = "zzGuildHall";', added)
        self.assertEqual(add_kit_name(added, NAME), added)
        self.assertIn('kAccountBook = "accountBook"', add_kit_name(names, "AccountBook"))   # 이름이 앞부분만 같은 키트
        with self.assertRaises(RuntimeError):
            add_kit_name("struct Other {};", NAME)

    def test_invalid_requests_are_refused(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ONLINE_KIT_ROOT).mkdir(parents=True)
            self.assertIsNone(describe_invalid_request(root, NAME, ONLINE_GROUP))
            self.assertIn("PascalCase", describe_invalid_request(root, "guildHall", ONLINE_GROUP) or "")
            other = root / "Source/Game/Framework/Kits/Genre/Other"
            other.mkdir(parents=True)
            (other / f"Game_{NAME}.module.json").write_text("{}", encoding="utf-8")
            self.assertIn("already exists", describe_invalid_request(root, NAME, ONLINE_GROUP) or "")
            (other / f"Game_{NAME}.module.json").unlink()
            (other / f"Game_Server_{NAME}.module.json").write_text("{}", encoding="utf-8")   # 서버 모듈 이름도 겹침으로 본다
            self.assertIn("already exists", describe_invalid_request(root, NAME, ONLINE_GROUP) or "")
            (other / f"Game_Server_{NAME}.module.json").unlink()
            (root / ONLINE_KIT_ROOT / NAME).mkdir(parents=True)
            self.assertIn("already exists", describe_invalid_request(root, NAME, ONLINE_GROUP) or "")


if __name__ == "__main__":
    unittest.main()
