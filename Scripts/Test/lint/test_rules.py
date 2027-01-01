"""
Scripts/Test/lint/test_rules.py

규칙 하나하나의 판정 검사 — 에셋 정체성 읽기, 문서 꼴, 기능 참조, JSON 겹친 키, 병합 충돌 표지, 모듈 의존, 이름 계약.

실행: python -X utf8 Scripts/Test/lint/test_rules.py (CTest `Scripts.Rules`).
"""

from __future__ import annotations

import builtins
import io
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, IO
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import HOOK_GIT_ENVIRONMENT  # noqa: E402
from common.command_output import Severity  # noqa: E402
from common.config_file import ConfigError, require_config  # noqa: E402
from common.cpp_text import strip_code  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.module_manifest import add_game_kit_dependencies  # noqa: E402
from common.project_constants import DIR_CACHE, DIR_STATE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.repo_index import FactsStore, LintScope, clear_read_cache, make_staged_scope  # noqa: E402
from assets.asset_guid import RULES_PATH, find_staged_asset_guid_problems, make_meta_text  # noqa: E402
from lint.lint import list_blob_reads  # noqa: E402
from lint.lint_rule import SourceFile, TABLE_FOLDER  # noqa: E402
from lint.rules.file_rules import (DocsShapeRule, JsonDuplicateKeysRule, MergeConflictMarkerRule, exists_in, find_duplicate_key, find_index_problems, find_marker_lines,
                                   find_reference_problems, scan_document)  # noqa: E402
from lint.rules import flag_pairs  # noqa: E402
from lint.rules.flag_pairs import find_flag_problems  # noqa: E402
from lint.rules.layers import extract_manifest, find_dependency_problems, find_includes, make_manifest  # noqa: E402
from lint.rules.naming_rules import NameTable, NamingContractsRule  # noqa: E402
from lint.rules.reference_rules import KillOrderPart, ShadersRule, Sources, find_feature_ref_problems, make_table  # noqa: E402
from lint.source_facts import collect_functions  # noqa: E402


# ------------------------------------------------------------------------------
# 에셋 정체성 커밋 훅(`asset_guid.find_staged_asset_guid_problems`)의 읽기 한도 — 에셋을 옮긴 스테이지에서 그 에셋을 `guid:` 로 가리키는 파일(씬 · 프리팹)을 열지 않는다.
# GUID 겹침은 정체성 색인(`_open_index_identities`) 요약으로 판정하고, 겹침이 있을 때만 사실을 읽어 겹친 파일 이름을 낸다.
# ------------------------------------------------------------------------------
MOVED_GUID = "0123456789abcdef0011223344556677"
OTHER_GUID = "fedcba98765432100011223344556677"


def _write_asset(root: Path, path: str, text: str, guid: str) -> None:
    write_fixture_file(root / path, text)
    write_fixture_file(root / f"{path}.meta", make_meta_text(path, guid))


def _make_repository(root: Path) -> None:
    """옮길 애니 그래프 하나와 그것을 GUID 로 가리키는 씬 · 프리팹, 그리고 커밋."""
    run_fixture_git(root, "init", "-q")
    write_fixture_file(root / RULES_PATH, (get_project_root() / RULES_PATH).read_text(encoding="utf-8"))
    _write_asset(root, "Content/common/resource/data/anim/hero.animgraph.xml", "<AnimGraph/>\n", MOVED_GUID)
    _write_asset(root, "Content/common/resource/prefabs/hero.prefab.xml", f'<Prefab _animGraph="guid:{MOVED_GUID}"/>\n', OTHER_GUID)
    for index in range(3):
        _write_asset(root, f"Content/game/hub/resource/p/maps/m{index}.scene.xml", f'<Scene _animGraph="guid:{MOVED_GUID}"/>\n', f"{index + 1:031x}a")
    run_fixture_git(root, "add", "-A")
    run_fixture_git(root, "commit", "-q", "-m", "t")


def _count_reads(root: Path, scope: LintScope) -> tuple[list[str] | None, list[str]]:
    """판정과, 판정이 연 저장소 파일 · 읽은 인덱스 블롭(`lint.find_read_bound_problems` 와 같은 셈, 규칙 표 · 사실 캐시는 빼고)."""
    resolved_root = root.resolve()
    list_opened: list[str] = []
    original_open, original_run = io.open, subprocess.run

    def counting_open(file: Any, *args: Any, **kwargs: Any) -> IO[Any]:   # io.open 과 같은 인자
        if isinstance(file, (str, Path)) and resolved_root in Path(file).resolve().parents:
            relative = Path(file).resolve().relative_to(resolved_root).as_posix()
            if not relative.startswith(("Config/", TABLE_FOLDER, f"{DIR_CACHE}/", f"{DIR_STATE}/", ".git/")):
                list_opened.append(relative)
        return original_open(file, *args, **kwargs)

    def counting_run(list_argument: Any, *args: Any, **kwargs: Any) -> subprocess.CompletedProcess:   # subprocess.run 과 같은 인자
        if isinstance(list_argument, (list, tuple)):
            list_opened.extend(relative for revision, relative in list_blob_reads([str(part) for part in list_argument], kwargs.get("input")) if not revision)
        return original_run(list_argument, *args, **kwargs)

    find_staged_asset_guid_problems(root, scope)   # 정체성 색인 데우기
    clear_read_cache()
    io.open = builtins.open = counting_open
    subprocess.run = counting_run
    try:
        list_problem = find_staged_asset_guid_problems(root, scope)
    finally:
        io.open = builtins.open = original_open
        subprocess.run = original_run
    return list_problem, list_opened


class AssetIdentityReadsTest(unittest.TestCase):
    def test_moved_asset_does_not_open_its_referrers(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _make_repository(root)
            old, new = "Content/common/resource/data/anim/hero.animgraph.xml", "Content/common/resource/animation/hero.animgraph.xml"
            (root / new).parent.mkdir(parents=True)
            shutil.move(root / old, root / new)
            shutil.move(root / f"{old}.meta", root / f"{new}.meta")
            run_fixture_git(root, "add", "-A")
            list_problem, list_opened = _count_reads(root, LintScope((new, f"{new}.meta"), (old, f"{old}.meta"), False))
            self.assertEqual(list_problem, [])
            self.assertEqual(list_opened, [f"{new}.meta"], "옮긴 에셋 하나의 커밋이 그 .meta 만 한 번 읽어야 한다(GUID 로 가리키는 씬 · 프리팹을 열었다)")

    def test_copied_guid_is_still_found(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _make_repository(root)
            copy = "Content/common/resource/animation/hero_copy.animgraph.xml"
            write_fixture_file(root / copy, (root / "Content/common/resource/data/anim/hero.animgraph.xml").read_text(encoding="utf-8"))
            write_fixture_file(root / f"{copy}.meta", (root / "Content/common/resource/data/anim/hero.animgraph.xml.meta").read_text(encoding="utf-8").replace("hero.animgraph.xml", "hero_copy.animgraph.xml"))
            run_fixture_git(root, "add", "-A")
            list_problem, _ = _count_reads(root, LintScope((copy, f"{copy}.meta"), (), False))
            self.assertEqual(len(list_problem or []), 1, list_problem)
            self.assertIn("Content/common/resource/data/anim/hero.animgraph.xml", str(list_problem[0]))


# ------------------------------------------------------------------------------
# docs-shape 의 문서 가리킴 검사 — 마크다운 링크 · 절 앵커, 백틱 경로, NEXT 절 가리킴, 건너뛸 꼴.
# ------------------------------------------------------------------------------
ROOTS = ("Source/", "Scripts/", "Config/", "docs/", ".claude/")
SKIPS = ("[*?<>{}$]", "\\.\\.\\.|…")
REPO = sorted(["docs/NEXT.md", "docs/agents/Testing.md", "Scripts/lint/lint.py", "Source/Engine/Core/A.h"])
MAP_HEADING = {"docs/NEXT.md": ["할 일", "2. 결함 수정", "사용자에게 받을 것"], "docs/agents/Testing.md": ["Rules"]}


def _problems(text: str, path: str = "docs/agents/Testing.md") -> list[str]:
    return [str(problem) for problem in find_reference_problems(path, scan_document(path, text, ROOTS)[0], REPO, lambda target: MAP_HEADING.get(target, []), SKIPS)]


class DocLinkTest(unittest.TestCase):
    def test_live_references_pass(self) -> None:
        text = ("[NEXT](../NEXT.md#2-결함-수정) [위](#rules) [폴더](../agents/) `Scripts/lint/lint.py:12` `py -3 Scripts/lint/lint.py --all`\n"
                "`Source/Engine/` [NEXT](../NEXT.md) \"결함 수정\" NEXT 의 사용자에게 받을 것 절 [웹](https://example.com/x.md)\n")
        self.assertEqual(_problems(text), [])

    def test_missing_file_anchor_and_next_section_are_reported(self) -> None:
        list_problem = _problems("[a](../Gone.md) `Scripts/gone.py`\n[b](../NEXT.md#없는-절) [NEXT](../NEXT.md) \"지킬 결정\" NEXT 의 리소스 절\n")
        self.assertEqual(len(list_problem), 5, list_problem)
        self.assertTrue(list_problem[0].startswith("docs/agents/Testing.md:1: error: `docs/Gone.md`"))
        self.assertIn("`Scripts/gone.py`", list_problem[1])
        self.assertIn("docs/NEXT.md#없는-절", list_problem[2])
        self.assertIn("\"지킬 결정\"", list_problem[3])
        self.assertIn("\"리소스\"", list_problem[4])

    def test_globs_placeholders_and_code_blocks_are_skipped(self) -> None:
        text = "`Source/*/Tests/` `Scripts/<이름>.py` `Config/.../x.json` `docs/{a,b}.md`\n```\n`Scripts/gone.py` [x](gone.md)\n```\n"
        self.assertEqual(_problems(text), [])

    def test_folder_and_prefix_lookup(self) -> None:
        self.assertTrue(exists_in(REPO, "docs/agents"))
        self.assertTrue(exists_in(REPO, "docs/agents/"))
        self.assertFalse(exists_in(REPO, "docs/agent"))   # 앞머리만 같은 이름은 폴더가 아니다
        self.assertFalse(exists_in(REPO, "Source/Engine/Core/A"))

    def test_rule_document_section_references(self) -> None:
        """규칙 문서의 절 가리킴(`Testing "절"` · `[Testing](Testing.md) 의 "절"`)은 그 절이 있어야 한다. 규칙 문서가 아닌 낱말 뒤 따옴표는 보지 않는다."""
        self.assertEqual(_problems("[Testing](Testing.md) \"Rules\" Testing.md 의 \"Rul\" `Platform\": [ \"x\"`\n"), [])
        list_problem = _problems("[Testing](Testing.md) \"없는 절\"\n")
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("\"없는 절\"", list_problem[0])

    def test_index_lists_every_rule_document(self) -> None:
        index = scan_document("AGENTS.md", "| a | [Testing](docs/agents/Testing.md) |\n", ROOTS)[0]
        self.assertEqual(find_index_problems("AGENTS.md", index, REPO, "docs/agents/"), [])
        list_problem = find_index_problems("AGENTS.md", index, sorted(REPO + ["docs/agents/New.md"]), "docs/agents/")
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("docs/agents/New.md", list_problem[0].message)

    def test_heading_list_skips_code_blocks(self) -> None:
        self.assertEqual(scan_document("a.md", "# 하나\n```\n# 주석\n```\n## 둘 ##\n", ROOTS)[1], ["하나", "둘"])

    def test_commit_hook_checks_unchanged_documents_for_the_change(self) -> None:
        """커밋이 파일을 지우거나 문서 절 이름을 바꾸면, 스테이지 밖 문서의 그 가리킴도 커밋 훅이 본다(다른 가리킴 · 다른 문서는 보지 않는다)."""
        map_text = {"docs/agents/Testing.md": "`Scripts/gone.py` `Scripts/old.py` [NEXT](../NEXT.md) \"결함 수정\"\n", "docs/Other.md": "`Scripts/lint/lint.py`\n"}
        table = {"_comment": "t", "_links": {"roots": list(ROOTS), "skip": list(SKIPS), "index": {"document": "AGENTS.md", "folder": "docs/agents/"}}, "_shapes": {}}
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(HOOK_GIT_ENVIRONMENT, clear=True):
            root = Path(folder)
            rule = DocsShapeRule(root)
            run_fixture_git(root, "init", "-q")
            for path, text in {**map_text, "docs/NEXT.md": "# 할 일\n", "Scripts/lint/lint.py": "", rule.get_table(): json.dumps(table)}.items():
                write_fixture_file(root / path, text)
            make_staged_scope(root)   # 목록 캐시를 이 트리로
            list_problem = rule.evaluate(LintScope((), ("Scripts/gone.py",), False), {})
            self.assertEqual(len(list_problem), 1, list_problem)
            self.assertIn("`Scripts/gone.py`", list_problem[0].message)
            renamed = {"docs/NEXT.md": {"references": [], "heading": ["할 일"], "shapes": []}}
            list_problem = rule.evaluate(LintScope(("docs/NEXT.md",), (), False), renamed)
            self.assertEqual(len(list_problem), 1, list_problem)
            self.assertIn("\"결함 수정\"", list_problem[0].message)


# ------------------------------------------------------------------------------
# feature-refs 회귀 검사 — 낡은 기대 로그 id(`SW_EXPECT_LOG` · `<ExpectLog>` · `<AllowLog>` 의 id 를 내는 코드가 없음).
# ------------------------------------------------------------------------------
def _make_sources() -> Sources:
    sources = Sources()
    sources.dict_header["Source/A/Log.cpp"] = (
        'void f() { SW_LOG_ERROR_ID( "A.Direct", "x" ); }\n'
        'void g( Report& r ) { r.addErrorWithID( "A.ViaHelper", "x" ); }\n'   # 도우미를 거쳐 매크로에 닿는 id
        '#define SW_LOG_ID_A_MACRO "A.ViaMacro"\n'
        '// "A.InComment" 는 주석이라 정의가 아니다\n'
        "char c = '\"'; const char* p = \"A.AfterQuoteChar\";\n")
    sources.dict_test_code["Source/A/Tests/TestA.cpp"] = (
        'TEST_CASE( A ) { SW_LOG_WARNING_ID( "A.FromTest", "x" ); const char* k = "A.TableOnly";\n'
        ' SW_EXPECT_LOG( "A.Direct" ); SW_EXPECT_LOG( "A.ViaHelper" ); SW_EXPECT_LOG( "A.ViaMacro" ); SW_EXPECT_LOG( "A.FromTest" );\n'
        ' SW_EXPECT_LOG( "A.AfterQuoteChar" ); SW_EXPECT_LOG( "A.TableOnly" ); SW_EXPECT_LOG( kOther ); }\n')
    sources.dict_content["Content/a.scenario.xml"] = '<ExpectLog id="A.Direct" count="1"/>\n<AllowLog id="A.InComment" reason="x"/>\n<AllowLog id="A.Gone" reason="x"/>\n'
    return sources


def _log_problems(sources: Sources, dict_log_id: dict[str, str]) -> list[str]:
    return [line for line in map(str, find_feature_ref_problems(sources, make_table(_logIDs=dict_log_id))) if "로그 id" in line or "_logIDs" in line]


class ScenarioUseTest(unittest.TestCase):
    def test_lines_in_comments_are_not_uses(self) -> None:
        """시나리오 주석 안의 명령 줄 · 로그 id 는 쓰는 것이 아니다 — 바뀐 시나리오 고르기와 같은 읽기(`content_layout.find_scenario_uses`)."""
        sources = Sources()
        sources.dict_header["Source/A/Command.cpp"] = 'SW_DEV_COMMAND( restock, "shop.restock", "shop.restock", "x", &run );\n'
        sources.dict_content["Content/a.scenario.xml"] = '<!-- <DevCommand line="shop.restock"/>\n<AllowLog id="A.Gone" reason="x"/> -->\n'
        list_problem = find_feature_ref_problems(sources, make_table())
        self.assertEqual(len(list_problem), 1, list_problem)   # 낡은 기대(A.Gone)는 없고 부르는 곳 없는 명령만 남는다
        self.assertIn("shop.restock", list_problem[0].message)


class StaleLogIDTest(unittest.TestCase):
    def test_reference_without_definition_is_a_problem(self) -> None:
        list_problem = _log_problems(_make_sources(), {})
        stale = sorted(line.split("로그 id ")[1].split(" ")[0] for line in list_problem)
        # 주석 속 글자 · 테스트의 글자 표는 정의가 아니다. 도우미 · #define · 문자 리터럴 뒤 글자는 정의다.
        self.assertEqual(stale, ["A.Gone", "A.InComment", "A.TableOnly"])
        self.assertTrue(any(line.startswith("Content/a.scenario.xml:") for line in list_problem))

    def test_exception_with_reason_is_accepted(self) -> None:
        list_problem = _log_problems(_make_sources(), {"A.Gone": "실행 중에 이어 붙인다", "A.InComment": "x", "A.TableOnly": "x"})
        self.assertEqual(list_problem, [])

    def test_stale_exception_rows_are_problems(self) -> None:
        list_problem = _log_problems(_make_sources(), {"A.Gone": "", "A.Direct": "x", "A.Unused": "x", "A.InComment": "x", "A.TableOnly": "x"})
        self.assertEqual(sum("까닭이 비었다" in line for line in list_problem), 1, list_problem)
        # 이제 정의 리터럴이 있는 줄(A.Direct) · 참조가 없는 줄(A.Unused)은 낡은 예외다
        self.assertEqual(sorted(line.split("'")[1] for line in list_problem if "낡은 예외" in line), ["A.Direct", "A.Unused"], list_problem)


# ------------------------------------------------------------------------------
# json-duplicate-keys 회귀 검사 — 엔진 JSON 읽기가 거절하는 중복 키(`Config/Editor/EditorToolDefaults.json`)를 린트가 잡는가.
# ------------------------------------------------------------------------------
class JsonDuplicateKeysTest(unittest.TestCase):
    def test_duplicate_key_is_found_at_any_depth(self) -> None:
        self.assertIn("'a'", find_duplicate_key('{"a": 1, "a": 2}'))
        self.assertIn("'x'", find_duplicate_key('{"a": [{"x": 1, "x": 2}]}'))

    def test_same_key_in_different_objects_is_fine(self) -> None:
        self.assertIsNone(find_duplicate_key('{"a": {"x": 1}, "b": {"x": 2}, "c": [{"x": 3}, {"x": 4}]}'))

    def test_syntax_error_is_not_this_rules_problem(self) -> None:
        self.assertIsNone(find_duplicate_key('{"a": 1,'))

    def test_python_config_reader_rejects_too(self) -> None:
        """파이썬 설정 읽기와 린트가 같은 판정(`reject_duplicate_keys`)을 쓴다."""
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "probe.json"
            path.write_text('{"a": 1, "a": 2}', encoding="utf-8")
            with self.assertRaises(ConfigError):
                require_config(path)

    def test_rule_selects_tracked_json_roots(self) -> None:
        rule = JsonDuplicateKeysRule(Path("."))
        self.assertTrue(rule.selects("Config/Editor/EditorToolDefaults.json"))
        self.assertTrue(rule.selects("Source/Dev/Features/Economy/Server/DevFeature_Server_Economy.module.json"))
        self.assertTrue(rule.selects("Content/common/resource/data/a.json"))
        self.assertTrue(rule.selects("Scripts/lint/tables/DocsShape.json"))
        self.assertTrue(rule.selects("Scripts/verify/Verify.json"))
        self.assertFalse(rule.selects("Config/a.toml"))


# ------------------------------------------------------------------------------
# merge-conflict-marker 회귀 검사 — 커밋된 병합 충돌 표지를 잡고 Markdown 제목 밑줄은 잡지 않는가.
# ------------------------------------------------------------------------------
OPEN, MIDDLE, CLOSE = "<" * 7, "=" * 7, ">" * 7   # 이 파일에 표지가 줄 맨 앞에 오지 않게 조립한다


class MergeConflictMarkerTest(unittest.TestCase):
    def test_full_conflict_reports_all_three_lines(self) -> None:
        self.assertEqual(find_marker_lines(f"a\n{OPEN} HEAD\nx\n{MIDDLE}\ny\n{CLOSE} branch\n"), [2, 4, 6])

    def test_heading_underline_is_not_a_conflict(self) -> None:
        self.assertEqual(find_marker_lines(f"제목\n{MIDDLE}\n본문\n"), [])

    def test_leftover_edge_is_still_a_conflict(self) -> None:
        self.assertEqual(find_marker_lines(f"x\n{CLOSE} branch\n"), [2])

    def test_only_line_start_counts(self) -> None:
        self.assertEqual(find_marker_lines(f" {OPEN} a\nx {CLOSE} b\n{OPEN}<\n"), [])

    def test_rule_selects_text_files_only(self) -> None:
        rule = MergeConflictMarkerRule(Path("."))
        for path in ("docs/a.md", "Source/A.h", "Scripts/a.py", "Content/a.xml", "Config/a.toml", "Content/a.hlsl", "Source/CMakeLists.txt"):
            self.assertTrue(rule.selects(path), path)
        self.assertFalse(rule.selects("Content/a.png"))


# ------------------------------------------------------------------------------
# module-dependency 회귀 검사 — 모듈이 의존에 적지 않은 모듈의 헤더를 직접 include 하면(`DevFeature_Server_Economy` → `Game_Server_OnlineCore`) 잡는가.
# ------------------------------------------------------------------------------
CORE_FOLDER = "Game/Framework/Kits/Feature/Online/OnlineCore/Server"
ECONOMY_FOLDER = "Game/Framework/Kits/Feature/Online/Economy/Server"
FEATURE_FOLDER = "Dev/Features/Economy/Server"


def _make_modules(feature_dependency: list[str]) -> list:
    return [make_manifest(f"Source/{CORE_FOLDER}/Game_Server_OnlineCore.module.json", "Game_Server_OnlineCore", "Kit", []),
            make_manifest(f"Source/{ECONOMY_FOLDER}/Game_Server_Economy.module.json", "Game_Server_Economy", "Kit", []),
            make_manifest(f"Source/{FEATURE_FOLDER}/DevFeature_Server_Economy.module.json", "DevFeature_Server_Economy", "DevFeature", feature_dependency)]


class ModuleDependencyTest(unittest.TestCase):
    includes = {f"Source/{FEATURE_FOLDER}/FakeReceipt.cpp": [[3, f"{CORE_FOLDER}/OnlineCore.h"], [4, f"{ECONOMY_FOLDER}/Economy.h"]]}

    def test_include_of_module_missing_from_dependency_is_reported(self) -> None:
        list_problem = find_dependency_problems(self.includes, _make_modules(["Game_Server_Economy"]))
        self.assertEqual(len(list_problem), 1, list_problem)
        self.assertIn("FakeReceipt.cpp:3:", str(list_problem[0]))
        self.assertIn("Game_Server_OnlineCore", list_problem[0].message)

    def test_listed_dependency_passes(self) -> None:
        self.assertEqual(find_dependency_problems(self.includes, _make_modules(["Game_Server_Economy", "Game_Server_OnlineCore"])), [])

    def test_dependency_of_dependency_is_not_enough(self) -> None:
        """의존이 의존하는 모듈의 헤더를 직접 include 하면 그 DLL 이 직접 import 한다 — 직접 목록에 적어야 한다."""
        list_module = _make_modules(["Game_Server_Economy"])
        list_module[1] = make_manifest(f"Source/{ECONOMY_FOLDER}/Game_Server_Economy.module.json", "Game_Server_Economy", "Kit", ["Game_Server_OnlineCore"])
        self.assertEqual(len(find_dependency_problems(self.includes, list_module)), 1)

    def test_file_outside_modules_is_not_checked(self) -> None:
        self.assertEqual(find_dependency_problems({"Source/Engine/X.cpp": [[1, f"{CORE_FOLDER}/OnlineCore.h"]]}, _make_modules([])), [])

    def test_find_includes_keeps_only_quoted_paths_with_folder(self) -> None:
        self.assertEqual(find_includes('#include "A/B.h"\n#include <vector>\n#include "Local.h"\n// #include "C/D.h"\n'), [[1, "A/B.h"]])

    def test_extract_manifest(self) -> None:
        self.assertEqual(extract_manifest("x", '{"_name": "A", "_type": "Kit", "_listDependency": [{"_name": "B"}]}'), ["A", "Kit", ["B"], [], True])
        self.assertIsNone(extract_manifest("x", "{ broken"))
        # 키트는 적지 않은 칸을 폴더에서 채운다 — 제 공유 모듈 의존은 목록을 모은 뒤(`add_default_dependencies`)
        path = "Source/Game/Framework/Kits/A/B/Alpha/Client/Game_Client_Alpha.module.json"
        self.assertEqual(extract_manifest(path, '{"_description": "d"}'), ["Game_Client_Alpha", "Kit", ["GameFramework"], ["Client"], True])

    def test_game_includes_kits_it_does_not_list(self) -> None:
        """게임 매니페스트에 적지 않은 키트 공유 모듈은 의존이다. 서버 짝과 `_bGameDependency: false` 인 키트는 아니다."""
        kit = "Game/Framework/Kits/Genre/Casual"
        list_module = add_game_kit_dependencies([
            make_manifest("Source/Game/Samples/Hub/SWGame.module.json", "SWGame", "Game", ["GameFramework"]),
            make_manifest(f"Source/{kit}/Rhythm/Game_Rhythm.module.json", "Game_Rhythm", "Kit", []),
            make_manifest(f"Source/{kit}/Solo/Game_Solo.module.json", *extract_manifest("x", '{"_name": "Game_Solo", "_type": "Kit", "_bGameDependency": false}')),
            make_manifest(f"Source/{CORE_FOLDER}/Game_Server_OnlineCore.module.json", "Game_Server_OnlineCore", "Kit", [])])
        includes = {"Source/Game/Samples/Hub/Hub.cpp": [[1, f"{kit}/Rhythm/Chart.h"], [2, f"{kit}/Solo/Solo.h"], [3, f"{CORE_FOLDER}/OnlineCore.h"]]}
        list_problem = find_dependency_problems(includes, list_module)
        self.assertEqual([problem.line for problem in list_problem], [2, 3], list_problem)


# ------------------------------------------------------------------------------
# naming-contracts 회귀 검사: 함수 선언 읽기(반환 형식 · 인자 · const · 정적)와 기준선 판정(그대로면 통과, 늘면 이름을 짚고, 줄면 래칫).
# ------------------------------------------------------------------------------
HEADER = """namespace sw
{
    struct SW_API Table : public Base
    {
        Table();
        /** @brief bool getComment( int32& outValue ); */
        template <typename T, typename = enable_if_t<( sizeof( T ) < 8 )>>
        [[nodiscard]] static expected<T> requireRow( const pair<int32, T>& key, int32 count = compute( 1, 2 ) );
        virtual const vector<int32>& getRows( int32 index ) const noexcept = 0;
        bool operator==( const Table& other ) const;
        SW_FORCE_INLINE bool findRow( int32 id, Row*& pOutRow ) { return other( id ); }
    };
    bool Table::findOther( int32 id, Row& outRow ) { return true; }
    void makeAll( vector<Row>& outListRow );
}
"""


class BannedNameSearchTest(unittest.TestCase):
    def test_same_as_one_pattern_of_every_name(self) -> None:
        """덩어리 하나인 이름은 교집합으로, `A::b` 꼴은 첫 덩어리로 고른다 — 겹친 이름은 표 차례가 먼저인 것이 잡힌다."""
        code = "YawUtil::fromWorld( v ); OldThingExtra; OldThing; Missing::call();"
        for order, expected in ((("YawUtil", "OldThing", "YawUtil::fromWorld"), ["YawUtil", "OldThing"]),
                                (("YawUtil::fromWorld", "OldThing", "YawUtil"), ["YawUtil::fromWorld", "OldThing"])):
            names = NameTable({"_banned": {}, "_keep": {}, "_bannedNames": {name: "새 이름 — 까닭" for name in (*order, "Absent::call")}})
            self.assertEqual(names.find_banned_names(code), expected, order)


class BannedVerbTest(unittest.TestCase):
    def test_constructor_field_is_not_a_function(self) -> None:
        names = NameTable({"_banned": {"startup": "initialize"}, "_keep": {}, "_bannedNames": {}})
        found = names.classify_code("Source/Core/A.cpp", "A::A() : _startupExtension( extension ) { startupExtension( extension ); }")
        self.assertEqual([("verb", "startupExtension")], [(row[0], row[1]) for row in found if row[0] == "verb"])


class CollectFunctionsTest(unittest.TestCase):
    def test_reads_signatures(self) -> None:
        found = {function.name: function for function in collect_functions(strip_code(HEADER))}
        self.assertEqual(["findRow", "getRows", "makeAll", "requireRow"], sorted(found))   # 생성자 · 연산자 · 주석 · 바깥 정의는 없다
        self.assertEqual(("Table", True, "expected", ["const pair& key", "int32 count"]), found["requireRow"][1:5])
        self.assertEqual(("Table", False, "const vector&", ["int32 index"], "const noexcept = 0"), found["getRows"][1:6])
        self.assertEqual(("", "void", ["vector& outListRow"]), (found["makeAll"].owner, found["makeAll"].result, found["makeAll"].parameters))


class BaselineTest(unittest.TestCase):
    PATH = "Source/Core/Table.h"

    def find_problems(self, code: str, limits: dict[str, int]) -> list[str]:
        with tempfile.TemporaryDirectory() as folder:
            run_fixture_git(Path(folder), "init", "-q")   # 형식 표 겹침 검사가 저장소의 파일 목록을 읽는다
            rule = NamingContractsRule(Path(folder))
            table = Path(folder) / rule.get_table("Baseline")
            table.parent.mkdir(parents=True)
            table.write_text(json.dumps({"_comment": "테스트", "_files": {self.PATH: limits}}), encoding="utf-8")
            found = rule.inspect(SourceFile(self.PATH, code))
            return [str(problem) for problem in rule.evaluate(LintScope((self.PATH,), (), False), {self.PATH: found} if found else {})]

    def test_ratchet(self) -> None:
        limits = {"try-out": 1, "failing-require": 1}
        self.assertEqual([], self.find_problems(HEADER, limits))
        grown = self.find_problems(HEADER.replace("Table();", "Table();\n        bool getRow( Row& outRow ) const;"), limits)
        self.assertEqual(2, len(grown))   # 늘어난 꼴의 선언을 모두 짚는다
        self.assertIn("Table::getRow (1 -> 2)", grown[0])
        lowered = self.find_problems(HEADER.replace("requireRow", "validateRow"), limits)
        self.assertEqual(1, len(lowered))
        self.assertIn("--ratchet", lowered[0])


# ------------------------------------------------------------------------------
# 셰이더 버리기 판정 캐시(`reference_rules.KillOrderPart` 의 results.cache)는 워크트리들이 함께 쓴다. 열쇠가 내용이라 다른 작업 폴더의 판정을 남긴다.
# ------------------------------------------------------------------------------
class KillOrderCacheTest(unittest.TestCase):
    def test_other_worktree_keeps_my_results(self) -> None:
        """다른 워크트리가 제 셰이더로 판정해도 이 트리의 판정이 남는다. 덮어쓰면 다음 판정이 본문을 다시 달라고 해 `lint-shape` 가 진다."""
        shader = "static void clipDither( float a )\n{{\n    clip( a - {value} );\n}}\n"
        with tempfile.TemporaryDirectory() as folder:
            main, tree = Path(folder) / "main", Path(folder) / "tree"
            main.mkdir()
            run_fixture_git(main, "init", "-q")
            for name in ("a", "b"):
                write_fixture_file(main / f"Source/{name}.hlsl", shader.format(value="0.5f"))
            run_fixture_git(main, "add", "-A")
            run_fixture_git(main, "commit", "-q", "-m", "t")
            run_fixture_git(main, "worktree", "add", "-q", str(tree))
            for name in ("a", "b"):
                write_fixture_file(tree / f"Source/{name}.hlsl", shader.format(value="0.25f"))
            whole = LintScope((), (), True)
            part_main, part_tree = (KillOrderPart(ShadersRule(root)) for root in (main, tree))
            self.assertEqual(part_main.evaluate(whole, {}), [])
            self.assertEqual(part_tree.evaluate(whole, {}), [])
            with mock.patch.object(FactsStore, "read_wanted", return_value={}) as read_wanted:
                self.assertEqual(part_main.evaluate(whole, {}), [])
            self.assertEqual([row for call in read_wanted.call_args_list for row in call.args[0]], [], "본문을 다시 달라고 했다")


# ------------------------------------------------------------------------------
# 게임 플래그의 세움 · 읽음 짝(`flag_pairs.find_flag_problems`, `feature-refs`)
# ------------------------------------------------------------------------------
FLAG_CODE = """
REFLECT()
struct DoorDef
{
    PROPERTY( FlagUse = "Read" )
    FlagName _flag{};
};

REFLECT()
struct LeverDef
{
    PROPERTY( FlagUse = "Set" )
    FlagName _flag{};
};

REFLECT()
struct FlagSetParams
{
    PROPERTY( FlagUse = "Set" )
    FlagName flag{};
};
SW_GAME_ACTION( FlagSet, "flag.set", FlagSetParams, "" );
"""

FLAG_TABLE = """<Flags>
  <Flag name="opened" /><Flag name="neverSet" /><Flag name="neverRead" /><Flag name="byCode" codeUse="Set" /><Flag name="modded" /><Flag name="rule" />
</Flags>"""


class FlagPairsTest(unittest.TestCase):
    def _problems(self, data: str, code: str = FLAG_CODE, mod: str = "<Root/>") -> tuple[list[str], list[str]]:
        """(위반, 경고)의 글."""
        list_problem = find_flag_problems({"Source/A/Def.h": code}, {"Content/a.flags.xml": FLAG_TABLE, "Content/data.xml": data, "Test/Mods/m/data.xml": mod})
        return tuple([problem.message for problem in list_problem if problem.severity == severity] for severity in (Severity.ERROR, Severity.WARNING))

    def test_read_without_set_is_a_problem_and_set_without_read_is_a_warning(self) -> None:
        problems, warnings = self._problems('<Root><DoorDef flag="neverSet"/><LeverDef flag="neverRead"/><Gate when="byCode"/></Root>')
        self.assertEqual(1, len(problems))
        self.assertIn("`neverSet`", problems[0])
        self.assertEqual(1, len(warnings))
        self.assertIn("`neverRead`", warnings[0])

    def test_calls_gimmick_node_and_mod_pack_count_as_set(self) -> None:
        data = ('<Root><Gate when="opened &amp;&amp; modded &amp;&amp; neverRead &amp;&amp; byCode"/><Action call="flag.set(opened)"/>'
                '<Node type="Flag" params="flag=neverRead"/></Root>')
        self.assertEqual(([], []), self._problems(data, mod='<Root><Action task="flag.set" flag="modded"/></Root>'))

    def test_identity_attribute_is_not_a_read(self) -> None:
        _, warnings = self._problems('<Root><LeverDef id="rule" flag="rule"/><Gate when="byCode"/></Root>')
        self.assertEqual(1, len(warnings))
        self.assertIn("`rule`", warnings[0])

    def test_flag_field_without_use_is_a_problem(self) -> None:
        problems, _ = self._problems("<Root/>", code=FLAG_CODE.replace('PROPERTY( FlagUse = "Read" )', "PROPERTY()"))
        self.assertTrue(any("DoorDef::_flag" in line for line in problems), problems)

    def test_each_file_is_read_once(self) -> None:
        """표지(`CODE_MARKERS`)를 낱말마다 새로 읽으면 표지가 없는 파일은 세 번 풀린다."""
        list_read: list[str] = []
        with mock.patch.object(flag_pairs, "read_text", side_effect=lambda path, **_: list_read.append(path.name) or ""):
            flag_pairs.find_repo_flag_problems(Path("."), ["Source/A/Plain.cpp", "Content/a.xml"])
        self.assertEqual(["Plain.cpp", "a.xml"], list_read)


if __name__ == "__main__":
    unittest.main()
