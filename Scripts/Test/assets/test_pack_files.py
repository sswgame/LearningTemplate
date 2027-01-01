"""
Scripts/Test/assets/test_pack_files.py

팩 고르기 · 팩 항목 목록(`pack_files.py`)과 현지화 표 다시 쓰기(`rewrite_localization.py`) 검사.

실행: python -X utf8 Scripts/Test/assets/test_pack_files.py (CTest `Scripts.PackFiles`).
"""

from __future__ import annotations

import json
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.command_output import Problem  # noqa: E402
from common.config_file import ConfigError  # noqa: E402
from common.git import run_git  # noqa: E402
from common.key_tables import ScriptMember  # noqa: E402
from common.project_constants import DIR_RUNTIME_GAME_PRESET, GAME_NAME  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.repo_index import make_staged_scope  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from assets.asset_guid import make_source_disk_path  # noqa: E402
from assets.pack_files import (BUILD_RECORD_FILE_NAME, FLAG_ENCRYPTED, FLAG_HAS_STRING_POOL, HEADER, MAGIC, PackIndexError, PackageError, list_pack_name_of_game,
                               make_manifest_path, read_pack_list_manifests, read_pack_paths, select_staged_packs)  # noqa: E402
from assets.rewrite_localization import compute_source_hash, find_changed_files, find_localization_problems, make_project_files, read_sources, read_translations  # noqa: E402
from verify.shipping_check import find_missing_redirect_tables  # noqa: E402


# ------------------------------------------------------------------------------
# 배포 패키지가 담는 팩 이름과 게임이 싣는 팩 목록(`read_pack_list`).
#
# 공통 사례(`Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json`)는 C++ `ContentPackListTest.SharedCasesMatchThePythonTool` 이 함께 읽는다.
# ------------------------------------------------------------------------------
CASES_PATH = Path("Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json")


class PackFilesTest(unittest.TestCase):
    def test_game_pack_and_declared_game_dependencies(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / DIR_RUNTIME_GAME_PRESET).mkdir(parents=True)
            (root / DIR_RUNTIME_GAME_PRESET / "Sample.json").write_text(json.dumps({ScriptMember.GameConfig._packRoot: "game"}), encoding="utf-8")
            # 게임 팩과 DLC 는 그 게임의 폴더에서 찾는다 — 빌드가 고른 게임의 폴더가 아니다.
            self.assertEqual(make_manifest_path(root, "Sample", "game").relative_to(root).as_posix(), "Content/game/sample/resource/game.pack.xml")
            self.assertEqual(make_manifest_path(root, "Sample", "dlc/arena").relative_to(root).as_posix(), "Content/game/sample/dlc/arena/resource/arena.pack.xml")
            self.assertEqual(make_manifest_path(root, "Sample", "dev/common").relative_to(root).as_posix(), "Content/common/dev/common.pack.xml")
            with self.assertRaises(ConfigError):   # 매니페스트가 없으면 함께 담을 팩을 모른다
                list_pack_name_of_game(root, "Sample", include_automation=False)
            for pack, text in (("game", '<ContentPack><Depends pack="common"/><Depends pack="dev/game" automationOnly="true"/></ContentPack>'),
                               ("common", "<ContentPack/>"), ("dev/game", '<ContentPack automationOnly="true"/>'), ("dlc/arena", '<ContentPack dlcAppID="10"/>')):
                make_manifest_path(root, "Sample", pack).parent.mkdir(parents=True, exist_ok=True)
                make_manifest_path(root, "Sample", pack).write_text(text, encoding="utf-8")
            # 배포 패키지는 자동화 전용 팩(dev/game)과 따로 파는 DLC 팩(arena)을 뺀다.
            list_base = ["engine/engine.pack", "common/common.pack", "game/game.pack"]
            self.assertEqual(list_pack_name_of_game(root, "Sample", include_automation=False), list_base)
            self.assertEqual(list_pack_name_of_game(root, "Sample", include_automation=True), [*list_base, "dev/dev_game.pack"])
            # 패키지는 고른 팩 · 그 형제 팩(도메인 폴더와 chunks/)과 빌드 기록을 싣는다. 빌드 기록이 없으면 나중의 패치가 설치된 빌드를 몰라 멈춘다.
            pack_dir = root / "Packs"
            list_sibling = ["game/game.1.pack", "chunks/game.map_a.0.pack"]
            for name in (*list_base, *list_sibling, "dlc/dlc_arena.pack", "chunks/dlc_arena.map_a.0.pack"):
                (pack_dir / name).parent.mkdir(parents=True, exist_ok=True)
                (pack_dir / name).write_bytes(b"x")
            with self.assertRaises(PackageError):
                select_staged_packs(root, pack_dir, "Sample", include_automation=False)
            (pack_dir / BUILD_RECORD_FILE_NAME).write_bytes(b"x")
            self.assertEqual([path.relative_to(pack_dir).as_posix() for path in select_staged_packs(root, pack_dir, "Sample", include_automation=False)],
                             [*list_base, *list_sibling, BUILD_RECORD_FILE_NAME])

    def test_shared_cases_match_the_cpp_list(self) -> None:
        document = json.loads((get_project_root() / CASES_PATH).read_text(encoding="utf-8"))
        self.assertTrue(document["_listCase"])
        for case in document["_listCase"]:
            with self.subTest(case=case["_name"]), tempfile.TemporaryDirectory() as folder:
                project_root = Path(folder)
                for manifest in case["_listManifest"]:
                    path = make_manifest_path(project_root, GAME_NAME, manifest["_pack"])
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(manifest["_text"], encoding="utf-8")
                if case.get("_bError", False):
                    with self.assertRaises(ConfigError):
                        read_pack_list_manifests(project_root, GAME_NAME, case["_game"])
                    continue
                list_pack = read_pack_list_manifests(project_root, GAME_NAME, case["_game"])
                self.assertEqual([pack for pack, _ in list_pack], case["_listPack"])
                self.assertEqual([pack for pack, manifest in list_pack if manifest.automation_only], case["_listAutomationOnly"])


# ------------------------------------------------------------------------------
# 팩 경로 목록 읽기(`pack_files.py`)와 배포 확인의 리다이렉트 표 검사(`shipping_check.find_missing_redirect_tables`) 회귀 검사.
# ------------------------------------------------------------------------------
def _write_pack(path: Path, list_path: list[str], flags: int = FLAG_HAS_STRING_POOL) -> None:
    """페이로드 8 바이트 뒤에 경로 목록과 헤더만 있는 팩."""
    pool = b"".join(name.encode("utf-8") + b"\0" for name in list_path)
    header = HEADER.pack(MAGIC, 3, 0, 0, 0, 2048, flags, len(list_path), 0, 0, 8, len(pool), 8, 0, 0, 0, 65536, 2000, b"")
    path.write_bytes(b"\0" * 8 + pool + header)


class PackIndexTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.root = Path(self._folder.name)

    def tearDown(self) -> None:
        self._folder.cleanup()

    def test_header_matches_the_engine_layout(self) -> None:
        self.assertEqual(HEADER.size, 96)   # PackHeader.h static_assert( sizeof( PackHeader ) == 96 )

    def test_reads_paths_and_rejects_others(self) -> None:
        _write_pack(self.root / "a.pack", ["game/x", "maps/A.scene.bin"])
        self.assertEqual(read_pack_paths(self.root / "a.pack"), {"game/x", "maps/a.scene.bin"})
        _write_pack(self.root / "b.pack", ["x"], FLAG_HAS_STRING_POOL | FLAG_ENCRYPTED)
        (self.root / "c.pack").write_bytes(b"\0" * 200)
        for name in ("b.pack", "c.pack", "none.pack"):
            with self.assertRaises(PackIndexError):
                read_pack_paths(self.root / name)

    def test_finds_redirect_tables_missing_from_the_shipped_packs(self) -> None:
        for domain in ("engine", "game", "editor"):
            table = self.root / make_source_disk_path(f"{domain}/redirects.xml")
            table.parent.mkdir(parents=True)
            table.write_text("<Redirects/>", encoding="utf-8")
        for folder in ("engine", "common", "game", "chunks"):
            (self.root / folder).mkdir()
        _write_pack(self.root / "engine/engine.pack", ["engine", "redirects.xml"])
        _write_pack(self.root / "common/common.pack", ["common"])
        _write_pack(self.root / "game/game.pack", ["game"])
        list_name = ["engine/engine.pack", "common/common.pack", "game/game.pack"]
        self.assertEqual(find_missing_redirect_tables(self.root, self.root, list_name), (2, ["game/redirects.xml (game/game.pack)"]))
        _write_pack(self.root / "chunks/game.map_a.0.pack", ["game", "redirects.xml"])   # 나눈 팩(chunks/)에 있어도 된다
        self.assertEqual(find_missing_redirect_tables(self.root, self.root, list_name), (2, []))


# ------------------------------------------------------------------------------
# rewrite-localization 회귀 검사. 해시가 C++ `SourceTextEntry::computeSourceHash` 와 같고, 커밋된 표를 그대로 다시 쓰며, 흐트러뜨린 표를 수집 꼴로 되돌린다.
# ------------------------------------------------------------------------------
CONTENT = get_project_root() / "Content"
HUB = get_project_root() / make_source_disk_path("game/localization/hub")
HUB_FILES = ("hub.locproject.xml", "hub.strings.xml", "ko.translation.xml", "tm/ko.tm.xml", "po/ko.po")


class RewriteLocalizationTest(unittest.TestCase):
    def test_hash_matches_committed_rows(self) -> None:
        """커밋된 번역 줄의 sourceHash 는 C++ 수집이 썼다. 모든 줄이 파이썬 해시와 같아야 한다."""
        self.assertEqual(compute_source_hash("Ability Catalog"), 0xC1624BAE5AA53BAE)
        compared = 0
        for table_path in CONTENT.rglob("*.translation.xml"):
            map_source = {key: row for strings_path in table_path.parent.glob("*.strings.xml") for key, row in read_sources(strings_path)[1].items()}
            for key, row in read_translations(table_path)[1].items():
                if key in map_source and row.source_hash:
                    self.assertEqual(row.source_hash, compute_source_hash(map_source[key].source), f"{table_path}: {key}")
                    compared += 1
        self.assertGreater(compared, 1000)

    def test_committed_tables_are_unchanged(self) -> None:
        """커밋된 표와 PO 는 이미 수집 꼴이다. 다시 쓴 글이 바이트까지 같아야 한다(어긋나면 C++ 직렬화기와 이 명령이 갈라졌거나 표만 고치고 PO 를 두었다)."""
        changed = find_changed_files(sorted(CONTENT.rglob("*.locproject.xml")))
        self.assertEqual(sorted(path.relative_to(CONTENT).as_posix() for path in changed), [])

    def test_lint_fails_a_table_only_commit(self) -> None:
        """원문 표의 출처만 고친 커밋은 PO 를 다시 쓰고 git add 할 때까지 `lint` 의 현지화 단계에서 진다."""
        with tempfile.TemporaryDirectory() as folder_text:
            root = Path(folder_text).resolve()
            project = root / "Content/game/hub/resource/localization/hub"
            for name in HUB_FILES:
                (project / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(HUB / name, project / name)
            self.assertTrue(run_git(["init", "-q"], cwd=root).succeeded)
            self.assertTrue(run_git(["add", "."], cwd=root).succeeded)
            self.assertEqual(find_localization_problems(root, make_staged_scope(root)), [])

            strings_path, po = project / "hub.strings.xml", "Content/game/hub/resource/localization/hub/po/ko.po"
            strings = strings_path.read_bytes().decode("utf-8")
            moved = re.sub(r"<item>[^<]+</item>", "<item>Source/Moved.cpp</item>", strings, count=1)
            self.assertNotEqual(moved, strings)
            strings_path.write_bytes(moved.encode("utf-8"))
            self.assertTrue(run_git(["add", "."], cwd=root).succeeded)
            self.assertEqual(find_localization_problems(root, make_staged_scope(root)), [Problem("표에서 다시 쓴 글과 다르다", po)])

            for path, text in find_changed_files([project / "hub.locproject.xml"]).items():
                path.write_bytes(text.encode("utf-8"))
            self.assertEqual(find_localization_problems(root, make_staged_scope(root)), [Problem("스테이지 안 된 변경이 있다 — 표와 PO 를 함께 git add 한다", po)])
            self.assertTrue(run_git(["add", "."], cwd=root).succeeded)
            self.assertEqual(find_localization_problems(root, make_staged_scope(root)), [])

    def test_po_only_edit_stops_the_rewrite(self) -> None:
        """번역가가 PO 에만 적은 번역은 다시 쓰기를 멈춘다. 표에서 고친 번역의 옛 글은 번역 메모리에 있어 멈추지 않는다."""
        with tempfile.TemporaryDirectory() as folder_text:
            project = Path(folder_text) / "hub"
            for name in HUB_FILES:
                (project / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(HUB / name, project / name)
            project_path, table_path, po_path = project / "hub.locproject.xml", project / "ko.translation.xml", project / "po/ko.po"

            def find_edits() -> dict[Path, list[str]]:
                po_edits: dict[Path, list[str]] = {}
                make_project_files(project_path, po_edits)
                return po_edits

            self.assertEqual(find_edits(), {})
            table, po = table_path.read_bytes().decode("utf-8"), po_path.read_bytes().decode("utf-8")
            sources, (_, translations) = read_sources(project / "hub.strings.xml")[1], read_translations(table_path)
            key = next(key for key, row in sorted(translations.items()) if row.text.isalnum() and [other.source for other in sources.values()].count(sources[key].source) == 1)
            table_path.write_bytes(re.sub(rf'(key="{re.escape(key)}"\s+text=")[^"]*', r"\1표에서 고침", table).encode("utf-8"))
            self.assertEqual(find_edits(), {})
            table_path.write_bytes(table.encode("utf-8"))
            edited, count = re.subn(rf'(msgctxt "{re.escape(key)}"\nmsgid "[^\n]*"\nmsgstr ")[^\n]*"', r'\1번역가가 고침"', po)
            self.assertEqual(count, 1)
            po_path.write_bytes(edited.encode("utf-8"))
            self.assertEqual(find_edits(), {po_path: [key]})

    def test_lone_quote_before_argument_is_rejected(self) -> None:
        """`'{path}'` 는 인자 대신 글자 "{path}" 를 보인다. 원문 · 번역 표 모두 읽을 때 멈추고, 겹따옴표 `''{path}''` 는 받는다."""
        with tempfile.TemporaryDirectory() as folder_text:
            strings_path, translation_path = Path(folder_text) / "a.strings.xml", Path(folder_text) / "ko.translation.xml"
            strings_path.write_text("<SourceStringTable culture=\"en\"><entries><entry key=\"A.B\" source=\"Open ''{path}''\" /></entries></SourceStringTable>",
                                    encoding="utf-8", newline="")
            self.assertEqual(read_sources(strings_path)[1]["A.B"].source, "Open ''{path}''")
            strings_path.write_text("<SourceStringTable culture=\"en\"><entries><entry key=\"A.B\" source=\"Open '{path}'\" /></entries></SourceStringTable>",
                                    encoding="utf-8", newline="")
            translation_path.write_text("<TranslationTable culture=\"ko\"><entries><entry key=\"A.B\" text=\"'{path}' 열기\" /></entries></TranslationTable>",
                                        encoding="utf-8", newline="")
            with self.assertRaises(CommandError):
                read_sources(strings_path)
            with self.assertRaises(CommandError):
                read_translations(translation_path)

    def test_edited_copy_returns_to_committed_bytes(self) -> None:
        """키 순서를 뒤집고, sourceHash 하나와 그 메모리 줄을 지우고, 원문 없는 번역을 더한 사본이 손대지 않은 원본을 다시 쓴 네 파일과 같아진다."""
        map_expected = {path.relative_to(HUB): text for path, text in make_project_files(HUB / "hub.locproject.xml").items()}
        with tempfile.TemporaryDirectory() as folder_text:
            folder = Path(folder_text)
            for name in HUB_FILES:
                (folder / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(HUB / name, folder / name)
            strings_path, translation_path, memory_path = folder / "hub.strings.xml", folder / "ko.translation.xml", folder / "tm/ko.tm.xml"

            strings = strings_path.read_text(encoding="utf-8")
            list_entry = re.findall(r"\t\t<entry .*?(?:/>|</entry>)\n", strings, re.S)
            self.assertGreater(len(list_entry), 2)
            strings_path.write_text(strings.replace("".join(list_entry), "".join(reversed(list_entry))), encoding="utf-8", newline="")

            translation = translation_path.read_text(encoding="utf-8")
            match = re.search(r'<entry key="([^"]+)" text="([^"]+)" sourceHash="[0-9a-f]{16}" />', translation)
            self.assertIsNotNone(match)
            source = read_sources(strings_path)[1][match.group(1)].source
            unhashed = translation.replace(match.group(0), f'<entry key="{match.group(1)}" text="{match.group(2)}" />')
            orphan = unhashed.replace("\t<entries>\n", '\t<entries>\n\t\t<entry key="Gone.Key" text="사라진 키" />\n', 1)
            translation_path.write_text(orphan, encoding="utf-8", newline="")

            memory = memory_path.read_text(encoding="utf-8")
            memory_line = re.search(rf'\t\t<entry source="{re.escape(source)}"[^>]*/>\n', memory, re.S)
            self.assertIsNotNone(memory_line)
            memory_path.write_text(memory.replace(memory_line.group(0), ""), encoding="utf-8", newline="")

            map_actual = {path.relative_to(folder): text for path, text in make_project_files(folder / "hub.locproject.xml").items()}
            self.assertEqual(sorted(map_actual), sorted(map_expected))
            for path, text in map_actual.items():
                self.assertEqual(text, map_expected[path], path.name)


if __name__ == "__main__":
    unittest.main()
