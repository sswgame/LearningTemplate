"""
Scripts/Test/generators/test_config_headers.py

`Config/` 표를 C++ 헤더로 옮기는 configure 생성기(`Scripts/generators/config_headers.py`) 검사 — 콘텐츠 뿌리, 개발 전용 소스 자리, 종료 코드, 보고 키, 스크립트가 읽는 칸 이름, Shipping 호스트 기본값, 시한, 에디터 이름 목록, 입력 맵의 액션 · 레이어 이름 상수.

실행: python -X utf8 Scripts/Test/generators/test_config_headers.py (CTest `Scripts.ConfigHeaders`).
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.content_layout import (AUTHORED, ContentLayout, DEVELOPMENT, TYPES, ROLES, SOURCE, find_layout_of, list_content_layouts, list_game_names,
                                   load_content_layout, load_domain_roles)  # noqa: E402
from common.fixture_files import write_fixture_file, write_fixture_json  # noqa: E402
from common.key_tables import (AppExitCode, AppExitLabel, MemberHeader, REPORT_KEYS_PATH, ReportKey, SCRIPT_KEYS_PATH, ScriptMember, StateLayoutKey,
                               get_chain_kill_seconds, read_exit_codes, read_report_keys, read_script_read_keys, read_time_limit_sections)  # noqa: E402
from common.project_constants import (CONTENT_FOLDERS_FILE, DEV_FOLDERS_FILE, DIR_RUNTIME_GAME_PRESET, DIR_RUNTIME_PLATFORM_CONFIG, FILE_RUNTIME_RENDER_QUALITY,
                                      GAME_NAME)  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.repo_index import list_repo_files  # noqa: E402
from generators.config_headers import (CONFIG_RELATIVE, ICON_HEADER_NAME, INPUT_ACTION_TABLES, InputActionTable, THEME_HEADER_NAME,
                                       collect_platform_overrides, get_member_header_name, load_render_quality, load_rows, load_tables, make_checked_names_header,
                                       make_content_roots_header, make_dev_source_folders_header, make_editor_checked_names_headers,
                                       make_exit_codes_cmake_text, make_exit_codes_header, make_input_action_names_header, make_input_action_names_headers,
                                       make_keys_header_text, make_members_header_text, make_report_keys_header, make_time_limits_header, platform_override_lines,
                                       read_icon_names, read_input_map_names, read_theme_keys, require_script_limits, require_test_folders,
                                       to_time_limit_constant_name)  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402


# ------------------------------------------------------------------------------
# 콘텐츠 배치 표 검사 — 저장소 표가 종류 순서로 읽히고, 에셋 id 와 디스크 자리가 서로 되돌아오며(도메인이 아닌 id · 종류 폴더 밖 경로는 자리가 없다), 게임마다 배치가 하나이고 게임 목록은 프리셋 폴더에서 나오며, 종류가 빠지거나 겹친 표 · 이름이 겹치는 표는 오류이고, 생성 글이 줄마다 매크로 줄을 낸다. 도메인 역할 표는 역할 순서로 읽히고 _parent 를 따라 이름을 잇는다. 역할이 빠지거나 겹치거나 이름 모양이 틀리거나 이름이 겹치면 오류다.
# ------------------------------------------------------------------------------
GOOD_TYPES = [{"_folder": "raw", "_type": "source", "_domain": "raw"}, {"_folder": "resource", "_type": "authored", "_domain": ""},
              {"_folder": "dev", "_type": "development", "_domain": "dev"}]
GOOD_DOMAINS = [{"_domain": "engine", "_bPerGame": False}, {"_domain": "game", "_bPerGame": True, "_dlcFolder": "dlc"}]
GOOD_ROLES = [{"_role": "Scratch", "_domain": "work"}, {"_role": "ImportScratch", "_parent": "Scratch", "_domain": "import"},
              {"_role": "Automation", "_domain": "kept"}, {"_role": "Autosave", "_domain": "recover"}, {"_role": "ScenarioFixture", "_domain": "testdata"}]
GAME_FOLDER = f"Content/game/{GAME_NAME.lower()}"


class ContentRootsTest(unittest.TestCase):
    def _write(self, folder: str, type_rows: object, domain_rows: object, role_rows: object, platform_folder: object = "platform") -> Path:
        write_fixture_json(Path(folder) / CONTENT_FOLDERS_FILE, {"_comment": "테스트 표", "_contentFolder": "Content", "_platformFolder": platform_folder, "_typeFolders": type_rows, "_domains": domain_rows, "_domainRoles": role_rows})
        return Path(folder)

    def _load(self, type_rows: object = GOOD_TYPES, domain_rows: object = GOOD_DOMAINS) -> ContentLayout:
        with tempfile.TemporaryDirectory() as folder:
            return load_content_layout(self._write(folder, type_rows, domain_rows, GOOD_ROLES))

    def _load_roles(self, role_rows: object) -> dict[str, str]:
        with tempfile.TemporaryDirectory() as folder:
            return load_domain_roles(self._write(folder, GOOD_TYPES, GOOD_DOMAINS, role_rows))

    def test_repository_table_loads(self) -> None:
        layout = load_content_layout(get_project_root())
        self.assertEqual(list(TYPES), [category.category for category in layout.categories])
        self.assertEqual("", layout.categories[0].domain)
        self.assertEqual(list(ROLES), list(load_domain_roles(get_project_root())))

    def test_asset_id_and_path_round_trip(self) -> None:
        layout = self._load()
        for asset_id, path, category in (("engine/maps/a.xml", "Content/engine/resource/maps/a.xml", AUTHORED), ("engine", "Content/engine/resource", AUTHORED),
                                     ("raw/engine/textures/a.png", "Content/engine/raw/textures/a.png", SOURCE), ("dev/engine", "Content/engine/dev", DEVELOPMENT),
                                     ("raw/dev/engine/textures/a.png", "Content/engine/raw/dev/textures/a.png", SOURCE), ("game/maps/a.xml", f"{GAME_FOLDER}/resource/maps/a.xml", AUTHORED),
                                     ("dev/game/automation/x/a.scenario.xml", f"{GAME_FOLDER}/dev/automation/x/a.scenario.xml", DEVELOPMENT),
                                     ("dlc/snow/maps/a.xml", f"{GAME_FOLDER}/dlc/snow/resource/maps/a.xml", AUTHORED), ("raw/dlc/snow/a.png", f"{GAME_FOLDER}/dlc/snow/raw/a.png", SOURCE)):
            with self.subTest(asset_id):
                self.assertEqual(path, layout.make_content_path(asset_id))
                self.assertEqual(asset_id, layout.find_asset_id(path))
                self.assertEqual(category, layout.find_path_type(path))

    def test_folder_ids_give_the_same_answer_as_whole_paths(self) -> None:
        """폴더마다 한 번 푼 id 에 이름을 이은 답이 경로 전체를 푼 답과 저장소의 모든 경로와 `dev` 마디 자리에서 같다."""
        layout = load_content_layout(get_project_root())
        list_path = [*list_repo_files(get_project_root()), "Content/engine/raw/dev", "Content/engine/raw/DEV", "Content/engine/raw/dev/dev", "Content\\engine\\resource\\a.xml",
                     "content/Engine/resource/maps/a.xml", "Content/engine/resource/", "Content", ""]
        self.assertEqual([path for path in list_path if layout.find_asset_id(path) != layout._parse_asset_id(path)], [])

    def test_text_without_a_place(self) -> None:
        layout = self._load()
        for asset_id in ("maps/a.xml", "dev/maps/a.xml", "dev", "raw", "dlc", "dlc/", "work/a.xml", ""):
            with self.subTest(asset_id), self.assertRaises(ValueError):
                layout.make_content_path(asset_id)
        for path in ("Content/engine/maps/a.xml", "Content/engine", "Content/other/resource/a.xml", "Content/game/othergame/resource/a.xml", "Config/a.json", "Content"):
            with self.subTest(path):
                self.assertIsNone(layout.find_asset_id(path))

    def test_platform_path_keeps_the_base_id(self) -> None:
        layout = self._load()
        for platform_path, base_path, asset_id in (("Content/engine/platform/android/resource/maps/a.xml", "Content/engine/resource/maps/a.xml", "engine/maps/a.xml"),
                                                   ("Content/engine/platform/web/dev/maps/a.xml", "Content/engine/dev/maps/a.xml", "dev/engine/maps/a.xml"),
                                                   (f"{GAME_FOLDER}/platform/android/resource/a.xml", f"{GAME_FOLDER}/resource/a.xml", "game/a.xml"),
                                                   (f"{GAME_FOLDER}/dlc/snow/platform/android/resource/a.xml", f"{GAME_FOLDER}/dlc/snow/resource/a.xml", "dlc/snow/a.xml")):
            with self.subTest(platform_path):
                platform = "web" if "/web/" in platform_path else "android"
                self.assertEqual((platform, base_path), layout.split_platform_path(platform_path))
                self.assertEqual(platform_path, layout.make_platform_path(base_path, platform))
                self.assertIsNone(layout.find_asset_id(platform_path))   # 그 id 의 주인은 기본 파일이다 — 색인이 한 id 를 두 번 싣지 않는다
                self.assertEqual(asset_id, layout.find_base_asset_id(platform_path))
                self.assertEqual(asset_id, layout.find_base_asset_id(base_path))
        for path in ("Content/engine/resource/platform/android/a.xml", "Content/engine/platform", "Content/platform/android/resource/a.xml", "Config/platform/android/a.json", "Content/game/othergame/platform/android/resource/a.xml"):
            with self.subTest(path):
                self.assertIsNone(layout.split_platform_path(path))

    def test_bad_platform_folder_is_rejected(self) -> None:
        for platform_folder in (None, "", "Platform", "a/b", "raw", "dlc", "engine"):
            with self.subTest(platform_folder), tempfile.TemporaryDirectory() as folder, self.assertRaises(ConfigError):
                load_content_layout(self._write(folder, GOOD_TYPES, GOOD_DOMAINS, GOOD_ROLES, platform_folder))

    def test_each_game_has_its_own_layout(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = self._write(folder, GOOD_TYPES, GOOD_DOMAINS, GOOD_ROLES)
            for name in ("Beta", "Alpha"):
                write_fixture_json(root / DIR_RUNTIME_GAME_PRESET / f"{name}.json", {})
            self.assertEqual(("Alpha", "Beta"), list_game_names(root))
            alpha, beta = list_content_layouts(root)
        self.assertEqual("Content/game/alpha/resource/maps/a.xml", alpha.make_content_path("game/maps/a.xml"))
        self.assertEqual("Content/game/beta/dlc/snow/raw/a.png", beta.make_content_path("raw/dlc/snow/a.png"))
        self.assertEqual("Content/engine/resource/a.xml", beta.make_content_path("engine/a.xml"))
        self.assertIsNone(alpha.find_asset_id("Content/game/beta/resource/maps/a.xml"))   # 다른 게임의 폴더는 이 게임의 id 가 아니다
        self.assertEqual((beta, "dlc/snow/maps/a.xml"), find_layout_of("Content/game/beta/dlc/snow/resource/maps/a.xml", (alpha, beta)))
        self.assertEqual((alpha, "engine/a.xml"), find_layout_of("Content/engine/resource/a.xml", (alpha, beta)))
        self.assertIsNone(find_layout_of("Content/game/gamma/resource/a.xml", (alpha, beta)))   # 프리셋 없는 폴더는 게임이 아니다
        self.assertIn(GAME_NAME, list_game_names(get_project_root()))

    def test_header_has_every_table(self) -> None:
        text = make_content_roots_header(self._load(), self._load_roles(GOOD_ROLES))
        for line in ('    X( Source, "raw", "raw" )', '    X( Authored, "resource", "" )', f'    X( "game", "game/{GAME_NAME.lower()}" )', f'SW_CONTENT_DLC_FOLDER "game/{GAME_NAME.lower()}/dlc"', 'SW_CONTENT_PLATFORM_FOLDER "platform"', '    X( ImportScratch, "work/import" )'):
            self.assertIn(line, text)

    def test_roles_come_in_role_order_and_follow_parent(self) -> None:
        names = self._load_roles(list(reversed(GOOD_ROLES)))
        self.assertEqual(list(ROLES), list(names))
        self.assertEqual({"Scratch": "work", "ImportSource": "raw", "ImportScratch": "work/import", "Automation": "kept", "Autosave": "recover",
                          "ScenarioFixture": "testdata"}, names)

    def test_bad_role_rows_are_errors(self) -> None:
        for role_rows in (GOOD_ROLES[1:], GOOD_ROLES + [GOOD_ROLES[0]], GOOD_ROLES + [{"_role": "ImportSource", "_domain": "src"}],
                          [{**GOOD_ROLES[0], "_domain": "Work"}, *GOOD_ROLES[1:]], [{**GOOD_ROLES[0], "_domain": "a/b"}, *GOOD_ROLES[1:]],
                          [GOOD_ROLES[0], {**GOOD_ROLES[1], "_parent": "Nothing"}, *GOOD_ROLES[2:]], [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "kept"}, *GOOD_ROLES[4:]],
                          [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "raw"}, *GOOD_ROLES[4:]], [*GOOD_ROLES[:3], {**GOOD_ROLES[3], "_domain": "engine"}, *GOOD_ROLES[4:]],
                          [{**GOOD_ROLES[0], "_extra": "x"}, *GOOD_ROLES[1:]], {"Scratch": "work"}):
            with self.assertRaises(ConfigError, msg=str(role_rows)):
                self._load_roles(role_rows)

    def test_bad_layout_rows_are_errors(self) -> None:
        raw, resource, dev = GOOD_TYPES
        engine, game = GOOD_DOMAINS
        for type_rows in (GOOD_TYPES[:2], [*GOOD_TYPES, raw], [raw, {**resource, "_domain": "content"}, dev], [{**raw, "_domain": ""}, resource, dev], [{**raw, "_folder": "raw/x"}, resource, dev],
                          [{**raw, "_domain": "Raw"}, resource, dev], [raw, resource, {**dev, "_domain": "raw"}], [raw, resource, {**dev, "_folder": "raw"}],
                          [*GOOD_TYPES, {"_folder": "derived", "_type": "derived", "_domain": "imported"}], {"resource": ""}):
            with self.assertRaises(ConfigError, msg=str(type_rows)):
                self._load(type_rows=type_rows)
        for domain_rows in ([engine], [engine, engine, game], [engine, game, {**game, "_domain": "other"}], [engine, {**game, "_dlcFolder": "engine"}], [{**engine, "_dlcFolder": "dlc"}, game],
                            [{**engine, "_domain": "dev"}, game], [engine, {"_domain": "game", "_bPerGame": True}], {"engine": ""}):
            with self.assertRaises(ConfigError, msg=str(domain_rows)):
                self._load(domain_rows=domain_rows)


# ------------------------------------------------------------------------------
# 개발 전용 소스 자리 표 생성 검사 — 저장소 표가 읽히고, `Source/` 밖 · `/` 로 끝나지 않는 · 없는 폴더 · 빈 표는 오류이며, 생성 글이 표의 접두어를 `Source/` 를 떼고 낸다.
# ------------------------------------------------------------------------------
GOOD = {"_comment": "테스트 표", "_devFolderAllowed": {"Source/Game/Samples/": "x"}, "_devModuleRoots": {"Source/Dev/Tools/": "x"}, "_editorFolderAllowed": {"Source/Game/Samples/": "x"}}


class DevSourceFoldersTest(unittest.TestCase):
    def _load(self, data: dict[str, object]) -> dict[str, list[str]]:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Source/Game/Samples").mkdir(parents=True)
            (root / "Source/Dev/Tools").mkdir(parents=True)
            path = root / DEV_FOLDERS_FILE
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps(data), encoding="utf-8")
            return load_tables(root)

    def test_repository_table_loads(self) -> None:
        tables = load_tables(get_project_root())
        self.assertIn("Dev/Tools/", tables["_devModuleRoots"])
        self.assertIn("Game/Samples/", tables["_devFolderAllowed"])
        self.assertNotIn("Game/Framework/Kits/", tables["_devFolderAllowed"])  # 키트의 개발 몫은 Source/Dev/Features 의 개발 기능 DLL 이다

    def test_prefixes_lose_the_source_folder(self) -> None:
        tables = self._load(GOOD)
        self.assertEqual(["Game/Samples/"], tables["_devFolderAllowed"])
        self.assertIn('inline constexpr const char* kArrDevModuleRoot[] = { "Dev/Tools/" };', make_dev_source_folders_header(tables))

    def test_header_carries_folder_names(self) -> None:
        text = make_dev_source_folders_header(self._load(GOOD))
        for line in ('inline constexpr const char* kSourceFolderName = "Source";', 'inline constexpr const char* kUnitTestFolderName = "Unit";',
                     'inline constexpr const char* kArrTestFolderName[] = { "Unit", "Framework", "Integration", "Mods" };'):
            self.assertIn(line, text)

    def test_test_folders_match_the_table(self) -> None:
        require_test_folders(get_project_root())
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in ("Unit", "Framework", "Integration", "Mods"):
                (root / "Test" / name).mkdir(parents=True)
            require_test_folders(root)
            (root / "Test/Golden").mkdir()   # 표에 없는 폴더는 C++ 판정이 테스트로 읽지 못한다
            with self.assertRaises(GeneratorError):
                require_test_folders(root)

    def test_bad_rows_are_errors(self) -> None:
        for section, prefix in (("_devModuleRoots", "Source/Missing/"), ("_devModuleRoots", "Engine/"), ("_devFolderAllowed", "Source/Game/Samples"), ("_editorFolderAllowed", "Source\\Games/")):
            data = json.loads(json.dumps(GOOD))
            data[section] = {prefix: "x"}
            with self.assertRaises(GeneratorError, msg=f"{section} {prefix}"):
                self._load(data)
        with self.assertRaises(GeneratorError):
            self._load({**GOOD, "_devModuleRoots": {}})


# ------------------------------------------------------------------------------
# 프로세스 종료 코드 생성 검사 — 저장소 표가 읽히고, 범위 밖 · 예약된 코드 · 겹친 줄 · 0 이 Passed 가 아닌 표는 오류이며, 생성 글이 표의 줄을 그대로 낸다.
# ------------------------------------------------------------------------------
PASSED = {"name": "Passed", "code": 0, "label": "passed"}


class ProcessExitCodesTest(unittest.TestCase):
    def _load(self, rows: list[dict[str, object]], reserved: list[dict[str, object]] | None = None) -> list[tuple[str, int, str]]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "ProcessExitCodes.json"
            path.write_text(json.dumps({"exit_codes": rows, "reserved_codes": reserved or []}), encoding="utf-8")
            return load_rows(path)

    def _assert_rejected(self, rows: list[dict[str, object]], reserved: list[dict[str, object]] | None = None) -> None:
        with self.assertRaises(GeneratorError):
            self._load(rows, reserved)

    def test_repository_table_loads(self) -> None:
        names = [name for name, _, _ in load_rows(get_project_root() / CONFIG_RELATIVE)]
        self.assertIn("RHIUnusableHere", names)

    def test_scripts_read_the_same_table_as_the_generated_header(self) -> None:
        # 스크립트의 종료 코드 · 결과 이름(common.key_tables)과 C++ · CMake 를 만드는 줄이 같은 표다 — 손으로 다시 적은 숫자가 어긋날 자리가 없다.
        rows = read_exit_codes()
        self.assertEqual(rows, load_rows(get_project_root() / CONFIG_RELATIVE))
        self.assertEqual({name: code for name, code, _ in rows}, vars(AppExitCode))
        self.assertEqual({name: label for name, _, label in rows}, vars(AppExitLabel))

    def test_codes_outside_the_platform_range_are_errors(self) -> None:
        for code in (-1, 126, 127, 128, 256, 3.0, "10", True):
            self._assert_rejected([PASSED, {"name": "Other", "code": code, "label": "other"}])
        self.assertEqual(self._load([PASSED, {"name": "Other", "code": 125, "label": "other"}])[1], ("Other", 125, "other"))

    def test_reserved_codes_are_errors(self) -> None:
        reserved = [{"code": 14, "reason": "removed"}]
        self._assert_rejected([PASSED, {"name": "Other", "code": 14, "label": "other"}], reserved)
        self._assert_rejected([PASSED], [{"code": 14}])
        self._assert_rejected([PASSED], [{"code": 300, "reason": "outside"}])

    def test_zero_is_passed_and_rows_are_unique(self) -> None:
        self._assert_rejected([{"name": "Failed", "code": 0, "label": "failed"}])
        self._assert_rejected([{"name": "Failed", "code": 10, "label": "failed"}])
        self._assert_rejected([{"name": "Passed", "code": 10, "label": "passed"}])
        for duplicate in ({"name": "A", "code": 11, "label": "b"}, {"name": "B", "code": 10, "label": "b"}, {"name": "B", "code": 11, "label": "a"}):
            self._assert_rejected([PASSED, {"name": "A", "code": 10, "label": "a"}, duplicate])
        self._assert_rejected([PASSED, {"name": "not-an-identifier", "code": 10, "label": "a"}])

    def test_generated_texts_carry_every_row(self) -> None:
        rows = self._load([PASSED, {"name": "Failed", "code": 10, "label": "failed"}])
        header = make_exit_codes_header(rows)
        self.assertIn("Failed = 10,", header)
        self.assertIn('case 10:\n                return "failed";', header)
        self.assertIn("set(SW_EXIT_CODE_Failed 10)", make_exit_codes_cmake_text(rows))


# ------------------------------------------------------------------------------
# 자동화 보고 키 표 검사 — 저장소 표가 읽히고, 겹친 키 · camelCase 가 아닌 키 · 빈 표는 오류이며, 생성 헤더가 키마다 상수 하나를 낸다.
# ------------------------------------------------------------------------------
class AutomationReportKeysTest(unittest.TestCase):
    def _read(self, list_key: object) -> list[str]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / REPORT_KEYS_PATH
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps({"_comment": "테스트 표", "_keys": list_key}), encoding="utf-8")
            return read_report_keys(Path(folder))

    def test_repository_table_loads(self) -> None:
        self.assertEqual(ReportKey.startedAtUnixMs, "startedAtUnixMs")
        self.assertIn("goldenSamples", read_report_keys())

    def test_bad_tables_are_errors(self) -> None:
        for list_key in ([], ["name", "name"], ["Name"], ["exit_code"], [3]):
            with self.assertRaises(ConfigError, msg=repr(list_key)):
                self._read(list_key)

    def test_header_has_one_constant_per_key(self) -> None:
        text = make_report_keys_header(self._read(["name", "startedAtUnixMs"]))
        self.assertIn('inline constexpr const char* kName = "name";', text)
        self.assertIn('inline constexpr const char* kStartedAtUnixMs = "startedAtUnixMs";', text)


# ------------------------------------------------------------------------------
# 스크립트가 읽는 칸 이름 표(`ScriptReadKeys.json`) 검사 — 저장소 표가 읽히고, 틀린 모양은 오류이며, 생성 헤더가 키마다 상수 · 멤버마다 이름 검사를 내며, 표의 `source` .cpp 가 그 헤더를 include 한다.
# ------------------------------------------------------------------------------
class ScriptReadKeysTest(unittest.TestCase):
    def _read(self, keys: object, members: object) -> tuple[dict[str, list[str]], dict[str, MemberHeader]]:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / SCRIPT_KEYS_PATH
            path.parent.mkdir(parents=True)
            path.write_text(json.dumps({"_comment": "테스트 표", "_keys": keys, "_members": members}), encoding="utf-8")
            return read_script_read_keys(Path(folder))

    def test_repository_table_loads(self) -> None:
        self.assertEqual("states", StateLayoutKey.states)
        self.assertEqual("_p95FrameMicro", ScriptMember.FrameProfileReport._p95FrameMicro)

    def test_bad_tables_are_errors(self) -> None:
        keys = {"Key": ["a", "_b"]}
        members = {"A.h": {"source": "A.cpp", "types": {"A": ["_a"]}}}
        self._read(keys, members)
        for bad_keys in ({"Key": []}, {"Key": ["a", "a"]}, {"Key": ["A"]}, {"Key": ["__a"]}):
            with self.assertRaises(ConfigError, msg=repr(bad_keys)):
                self._read(bad_keys, members)
        for bad_members in ({"A.h": {"source": "A.cpp", "types": {"A": ["a"]}}}, {"A.h": {"source": "A.cpp", "types": {}}}, {"A.h": {"types": {"A": ["_a"]}}},
                            {**members, "Folder/A.h": {"source": "B.cpp", "types": {"B": ["_b"]}}}, {**members, "B.h": {"source": "B.cpp", "types": {"A": ["_b"]}}}):
            with self.assertRaises(ConfigError, msg=repr(bad_members)):
                self._read(keys, bad_members)

    def test_headers(self) -> None:
        map_key, map_header = self._read({"StateLayoutKey": ["states"], "DevConfigSection": ["_derivedData"]}, {"Folder/A.h": {"source": "A.cpp", "types": {"Report": ["_a", "_b"]}}})
        text = make_keys_header_text(map_key)
        self.assertIn('inline constexpr const char* kStates = "states";', text)
        self.assertIn('inline constexpr const char* kDerivedData = "_derivedData";', text)
        text = make_members_header_text("Folder/A.h", map_header["Folder/A.h"])
        self.assertIn('#include "Folder/A.h"', text)
        self.assertIn("template struct sw::ScriptReadMember::ACheck<&sw::Report::_a>;", text)
        self.assertIn("template struct sw::ScriptReadMember::ACheck<&sw::Report::_b>;", text)
        self.assertIn('inline constexpr const char* kReport[] = { "_a", "_b" };', text)

    def test_every_member_header_is_included_by_its_source(self) -> None:
        """include 하는 .cpp 가 없으면 멤버 이름이 바뀌어도 컴파일이 멈추지 않는다."""
        for header, row in read_script_read_keys()[1].items():
            text = (get_project_root() / "Source" / row.source).read_text(encoding="utf-8")
            self.assertIn(f'#include "sw/config/ScriptReadMembers/{get_member_header_name(header)}"', text, header)


# ------------------------------------------------------------------------------
# 플랫폼 덮어쓰기 굽기 회귀 검사 — Config/Platform/<플랫폼>/EngineConfig.json 만 받고, 플랫폼이 아닌 폴더 · 객체가 아닌 글은 configure 오류이며,
# 생성 줄은 빌드 플랫폼(SW_PLATFORM_NAME)의 글을 고르고 없으면 nullptr 이다.
# ------------------------------------------------------------------------------
class PlatformOverrideTest(unittest.TestCase):
    def _write(self, root: Path, platform: str, text: str) -> None:
        write_fixture_file(root / DIR_RUNTIME_PLATFORM_CONFIG / platform / "EngineConfig.json", text)

    def test_collect_platform_files_and_select_by_platform_name(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self.assertEqual(collect_platform_overrides(root), {})
            self._write(root, "Android", '{ "_window": { "_width": 1280 } }')
            overrides = collect_platform_overrides(root)
            self.assertEqual(list(overrides), ["Android"])
            lines = platform_override_lines(overrides)
            self.assertIn('isSamePlatformName( SW_PLATFORM_NAME, "Android" )', lines)
            self.assertIn(": nullptr;", lines)
        self.assertIn("kEngineConfigPlatformOverrideJSON = nullptr;", platform_override_lines({}))

    def test_unknown_platform_folder_and_non_object_are_errors(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self._write(root, "Andriod", "{}")
            with self.assertRaises(GeneratorError):
                collect_platform_overrides(root)
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self._write(root, "Web", "[1]")
            with self.assertRaises(ConfigError):
                collect_platform_overrides(root)


class RenderQualityTest(unittest.TestCase):
    def _write(self, root: Path, text: str) -> None:
        write_fixture_file(root / FILE_RUNTIME_RENDER_QUALITY, text)

    def test_quality_level_table_is_required_object_of_objects(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaises(ConfigError):
                load_render_quality(root)   # 없는 표는 오류 — 기동이 단계를 이 표에서 찾는다
            self._write(root, '{ "High": {}, "Low": { "_maxExtraViewCount": 4 } }')
            self.assertIn('"Low"', load_render_quality(root))
            for bad, error in (("[1]", ConfigError), ("{}", GeneratorError), ('{ "High": 1 }', GeneratorError)):
                self._write(root, bad)
                with self.assertRaises(error):
                    load_render_quality(root)


# ------------------------------------------------------------------------------
# 시한 정본(`Config/Dev/TimeLimits.json`) → C++ 상수 헤더 생성기(`key_tables.py`) 회귀 검사 — 칸 이름이 상수 이름으로 바뀌고, 스크립트 ctest 시한이
# App 의 체인 프로세스 시한보다 짧으면 configure 가 멈춘다. 지금 저장소의 표로 헤더를 만든다.
# ------------------------------------------------------------------------------
class TimeLimitsTest(unittest.TestCase):
    def test_constant_name(self) -> None:
        self.assertEqual(to_time_limit_constant_name("_processStallSeconds"), "kProcessStallSeconds")
        with self.assertRaises(GeneratorError):
            to_time_limit_constant_name("processStallSeconds")

    def test_real_table_writes_header(self) -> None:
        root = get_project_root()
        sections = read_time_limit_sections(root)
        require_script_limits(sections, root)
        text = make_time_limits_header(sections)
        self.assertIn(f"inline constexpr uint32 kProcessKillSeconds = {sections['_scenario']['_processKillSeconds']}u;", text)
        self.assertNotIn("_scripts", text)

    def test_ctest_limit_shorter_than_process_kill_is_configure_error(self) -> None:
        root = get_project_root()
        sections = read_time_limit_sections(root)
        sections["_scripts"] = dict(sections["_scripts"], _singleScenarioCtestSeconds=get_chain_kill_seconds(1, root))
        with self.assertRaises(GeneratorError):
            require_script_limits(sections, root)


# ------------------------------------------------------------------------------
# 에디터 이름 목록 생성기 검사 — 저장소의 아이콘 표 · 바탕 테마 벌에서 목록이 나오고, 이름이 비었거나 겹치거나 리터럴에 못 넣는 표와 바탕 벌이 하나가 아닌 테마 폴더는 오류이며,
# 생성 헤더가 이름마다 한 줄을 낸다. 잘못된 표는 임시 폴더에 만든다.
# ------------------------------------------------------------------------------
DARK = {"_name": "dark", "_color": {"Base.Text": "#FFFFFF", "Base.Accent": "#4591FF"}, "_metric": {"Radius.Window": 4}}
LIGHT = {"_name": "light", "_base": "dark.tokens.json", "_color": {"Base.Text": "#000000"}}


class EditorCheckedNamesTest(unittest.TestCase):
    def _read_icons(self, rows: str) -> list[str]:
        with tempfile.TemporaryDirectory() as folder:
            return read_icon_names(write_fixture_file(Path(folder) / "icons.glyphs.xml", f"<EditorIconGlyphTable><_listIcon>{rows}</_listIcon></EditorIconGlyphTable>"))

    def _read_themes(self, map_theme: dict[str, object]) -> tuple[str, list[str], list[str]]:
        with tempfile.TemporaryDirectory() as folder:
            for name, theme in map_theme.items():
                write_fixture_json(Path(folder) / f"{name}.tokens.json", theme)
            path, list_color, list_metric = read_theme_keys(Path(folder))
            return path.name, list_color, list_metric

    def test_repository_data_loads(self) -> None:
        map_header = make_editor_checked_names_headers(get_project_root())
        self.assertEqual([ICON_HEADER_NAME, THEME_HEADER_NAME], list(map_header))
        for line in ("struct EditorIconNameList", '            "Missing",', "// SSOT: Content/editor/resource/fonts/sw_editor_icons.glyphs.xml"):
            self.assertIn(line, map_header[ICON_HEADER_NAME])
        for line in ("struct EditorThemeColorKeyList", "struct EditorThemeMetricKeyList", '            "Base.Accent",', '            "Typography.FontSize",'):
            self.assertIn(line, map_header[THEME_HEADER_NAME])

    def test_icon_names_come_in_row_order(self) -> None:
        self.assertEqual(["Save", "Missing"], self._read_icons('<EditorIconGlyph _name="Save" _codepoint="U+E003" /><EditorIconGlyph _name="Missing" _codepoint="U+E060" />'))

    def test_bad_icon_tables_are_errors(self) -> None:
        for rows in ("", '<EditorIconGlyph _codepoint="U+E003" />', '<EditorIconGlyph _name="Sa&quot;ve" />', '<EditorIconGlyph _name="Save" /><EditorIconGlyph _name="Save" />', "<EditorIconGlyph"):
            with self.subTest(rows), self.assertRaises(GeneratorError):
                self._read_icons(rows)

    def test_theme_keys_come_from_the_one_base_theme(self) -> None:
        self.assertEqual(("dark.tokens.json", ["Base.Text", "Base.Accent"], ["Radius.Window"]), self._read_themes({"dark": DARK, "light": LIGHT}))

    def test_bad_theme_folders_are_errors(self) -> None:
        for map_theme in ({}, {"light": LIGHT}, {"dark": DARK, "other": {**DARK, "_name": "other"}}, {"dark": {**DARK, "_color": {}}}, {"dark": {"_name": "dark", "_color": DARK["_color"]}}):
            with self.subTest(list(map_theme)), self.assertRaises((GeneratorError, ConfigError)):   # 칸이 빠진 벌은 설정 읽기가 멈춘다
                self._read_themes(map_theme)

    def test_header_has_one_row_per_name(self) -> None:
        text = make_checked_names_header(Path("Content/a.xml"), {"FirstList": ["A", "B.C"], "SecondList": ["D"]})
        for line in ("namespace sw::editor", "    struct FirstList", '            "A",\n            "B.C",', "    struct SecondList", '            "D",', "// SSOT: Content/a.xml"):
            self.assertIn(line, text)


# ------------------------------------------------------------------------------
# 입력 맵 이름 상수 생성기 검사 — 저장소의 맵마다 헤더가 나오고 손으로 적던 이름이 그 안에 있으며, 액션은 적힌 차례 · 레이어는 한 번씩 읽히고,
# 액션이 없거나 겹치거나 접두어가 빠졌거나 C++ 이름으로 못 옮기는 맵은 오류다. 에디터 목록은 명령의 액션을 뺀 것이 이름 차례로 나온다. 잘못된 맵은 임시 폴더에 만든다.
# ------------------------------------------------------------------------------
UI_TABLE = InputActionTable("engine/input/actions/ui.input.xml", "UIActionName", "UI.")
PLAIN_TABLE = InputActionTable("common/input/common.input.xml", "CommonInputActions", "")


class InputActionNamesTest(unittest.TestCase):
    def _read_map(self, body: str) -> tuple[list[str], list[str]]:
        with tempfile.TemporaryDirectory() as folder:
            return read_input_map_names(write_fixture_file(Path(folder) / "test.input.xml", f"<InputMap>{body}</InputMap>"))

    def _make_header(self, table: InputActionTable, list_action: list[str], list_layer: list[str]) -> str:
        return make_input_action_names_header(Path("Content/a.input.xml"), table, list_action, list_layer)

    def test_repository_maps_generate(self) -> None:
        map_header = make_input_action_names_headers(get_project_root())
        self.assertEqual([f"{table.struct_name}.gen.h" for table in INPUT_ACTION_TABLES], list(map_header))
        for file_name, list_line in {
                "UIActionName.gen.h": ("struct UIActionName", 'static constexpr utf8 kAccept[] = "UI.Accept";', 'static constexpr utf8 kUIGlobal[] = "UIGlobal";',
                                       "// SSOT: Content/engine/resource/input/actions/ui.input.xml"),
                "CommonInputActions.gen.h": ('static constexpr utf8 kMove[] = "Move";', 'static constexpr utf8 kCameraLookHold[] = "Camera.LookHold";',
                                             'static constexpr utf8 kMovement[] = "Movement";'),
                "DefaultInputActions.gen.h": ('static constexpr utf8 kDevConsoleToggle[] = "DevConsoleToggle";', 'static constexpr utf8 kTitle[] = "Title";'),
                "PhotoModeInputActions.gen.h": ('static constexpr utf8 kExposure[] = "Photo.Exposure";',),
                "CutsceneInputActions.gen.h": ('static constexpr utf8 kSkip[] = "Cutscene.Skip";', 'static constexpr utf8 kCutscene[] = "Cutscene";'),
        }.items():
            for line in list_line:
                self.assertIn(line, map_header[file_name])

    def test_actions_come_in_file_order_and_layers_once(self) -> None:
        body = ('<layers><layer name="Menu" enabled="1"/></layers>'
                '<layer name="Menu"><action name="UI.Back" trigger="Pressed"><bind source="Keyboard" code="Escape" layer="Global"/></action></layer>'
                '<action name="UI.Accept" layer="Play"/>')
        self.assertEqual((["UI.Back", "UI.Accept"], ["Menu", "Global", "Play"]), self._read_map(body))

    def test_bad_maps_are_errors(self) -> None:
        for body in ("", '<layer name="A"/>', '<action layer="A"/>', '<action name="A" layer="A"/><action name="A" layer="A"/>', '<action name="A&quot;" layer="A"/>',
                     '<action name="A"/>', "<action"):
            with self.subTest(body), self.assertRaises(GeneratorError):
                self._read_map(body)

    def test_header_has_one_constant_per_name(self) -> None:
        text = self._make_header(UI_TABLE, ["UI.Accept", "UI.TabNext"], ["UI", "Editor.Panel.content_browser"])
        for line in ("struct UIActionName", '        static constexpr utf8 kAccept[] = "UI.Accept";\n        static constexpr utf8 kTabNext[] = "UI.TabNext";', "        struct Layer",
                     '            static constexpr utf8 kUI[] = "UI";', '            static constexpr utf8 kEditorPanelContentBrowser[] = "Editor.Panel.content_browser";',
                     "`engine/input/actions/ui.input.xml`", "// SSOT: Content/a.input.xml"):
            self.assertIn(line, text)

    def test_bad_constant_names_are_errors(self) -> None:
        for table, list_action in ((UI_TABLE, ["UI.Accept", "Back"]),            # 접두어가 빠진 액션
                                   (UI_TABLE, ["UI."]),                         # 접두어뿐인 이름
                                   (PLAIN_TABLE, ["Camera.Look", "CameraLook"]),   # 상수 이름이 겹친다
                                   (PLAIN_TABLE, ["Move", "move"]),             # 대소문자만 다르다 — 엔진은 같은 이름으로 읽는다
                                   (PLAIN_TABLE, ["Squad.1st"]),                # 숫자로 시작하는 마디
                                   (PLAIN_TABLE, ["Squad..Fire"])):             # 빈 마디
            with self.subTest(list_action), self.assertRaises(GeneratorError):
                self._make_header(table, list_action, ["Layer"])


if __name__ == "__main__":
    unittest.main()
