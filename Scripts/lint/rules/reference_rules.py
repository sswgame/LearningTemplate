"""
Scripts/lint/rules/reference_rules.py

가리키는 것이 있는지 보는 규칙 — 에셋(`assets`), 기능 참조(`feature-refs`), 셰이더(`shaders`).
"""

from __future__ import annotations

import hashlib
import json
import os
import re
from dataclasses import dataclass, field
from typing import AbstractSet, Any, Callable, Iterable, Mapping, Sequence
from xml.etree import ElementTree

from common import cpp_text, project_constants
from common.command_output import Problem, Severity
from common.config_file import read_json
from common.include_graph import QUOTED_INCLUDE
from common.key_tables import ScriptMember
from common.content_layout import (AUTHORED, AssetIDParts, ContentLayout, DEVELOPMENT, LAYOUT, SOURCE, find_layout_of, find_scenario_uses, list_content_layouts,
                                   load_content_layout)
from common.cpp_text import (CPP_TOKEN, DEV_COMMAND, DEV_HUD, DEV_STEP, DEV_WATCH, DevRegistration, REFLECTED_ENTRY, find_dev_registrations, find_reflected_dev_entries,
                             get_line_of, is_reflection_input, match_brace, match_paren, read_xml_catalog_roots, strip_code)
from common.file_store import lock_shared_file
from common.project_constants import (CONTENT_FOLDERS_FILE, DIR_CONFIG, DIR_RUNTIME_GAME_PRESET, ENGINE_CPP_TABLE_SUFFIXES, FILE_CATALOG_REFERENCE_TABLE, GAME_NAME,
                                      SHADER_SOURCE_EXTENSIONS, is_shader_source)
from common.project_paths import CODE_ROOTS, SKIP_THIRD_PARTY, SOURCE_FOLDER, SOURCE_ROOT, TEST_ROOT, THIRD_PARTY_FOLDER, is_test_path
from common.repo_index import (Facts, LintScope, compute_version, digest_file, expand_facts, fold_facts, get_cache_root, get_index_digest, get_index_keys, get_repo_digest,
                               list_repo_files, open_facts, read_staged_renames, read_text, write_json)
from assets.asset_guid import (CONTENT_FOLDER, GUID_LENGTH, META_EXTENSION, RULES_PATH, add_identity_redirect, collect_issues, create_guid, find_asset_id,
                               find_staged_asset_guid_problems, is_extracted_source, is_guid, iterate_imported_sources, list_worktree_ids, load_rules, make_meta_text,
                               make_output_guid, make_output_id, make_source_disk_path, open_index_guid_rows, open_index_outputs, parse_meta, read_output_ids,
                               read_worktree_texts)
from assets.asset_reference_scan import (CONFIG_PATH, FieldConfig, MISSING_TABLE_MESSAGE, Reference, collect_pattern_problems, collect_reference_problems,
                                         collect_undeclared_problems, extract_config_patterns, extract_references, find_field_table, find_path_reference_problems,
                                         find_undeclared_path_values, is_checked_path, is_config_referrer, list_pattern_files, list_referrers, load_config,
                                         make_asset_set, needs_guid_reference, read_staged_texts, rewrite_path_references)
from assets.pack_files import MANIFEST_SUFFIX, read_data_rows, sort_data_lines
from lint.lint_rule import Baseline, ExceptionTable, LintRule, RulePart, SourceFile, read_table
from lint.rules import flag_pairs


# ------------------------------------------------------------------------------
# 에셋(Content) 글의 결함 — 1 · 2 갈래는 같은 에셋 파일과 같은 정체성 표(`Config/Dev/AssetIdentity.json`)를 보고, 고치는 명령이 다르다.
#
# 1. 정체성(`identity`): 짝 없는 .meta · .meta 없는 파일, GUID 겹침, HEAD 경로의 GUID 바뀜, 대문자 파일 · 폴더 이름. 판정 · 고치기는 `assets/asset_guid.py`,
#    고치는 명령은 `py -3 -m Scripts asset-ids --fix`.
# 2. 참조(`references`): 끊어진 에셋 경로 · 옮긴 에셋의 옛 id(지우거나 옮긴 에셋을 가리키던 다른 파일도), 시나리오가 연 폴더에 없는 에셋 이름, 곁 .meta 가 있는 에셋을 `guid:` 대신 경로로 적은 경로 칸 · 글 칸. 칸 읽기 · 풀기는 `assets/asset_reference_scan.py`,
#    옮기는 명령은 `py -3 -m Scripts move-asset`, 경로로 적은 참조를 `guid:` 로 고쳐 쓰는 명령은 `py -3 -m Scripts asset-ids --rewrite-references`.
# 3. 이름(`snakeCase`): 낱말을 `_` 없이 붙여 쓴 파일 · 폴더 이름. 낱말은 이름 표(`NamingWords.json`)로 나누고 한 낱말은 `ContentFolders.json` 의 `_singleWords` 에 적는다.
# 4. 폴더 모양(`structure`): 파일과 하위 폴더의 섞임, 형식 폴더와 겹치는 하위 폴더 이름, `<배포처>/<팩>` 두 단, 배포 도메인의 시험 자료, 미니게임 묶음 · 주제가 아닌 폴더, 없앤 폴더 이름(산출물도 본다). 이름은 `ContentFolders.json` 의 `_layout` 에서 온다.
#    묶음은 게임마다 모으고(`list_content_layouts`), 그 게임과 DLC 의 배포 · 원본 뿌리가 같은 묶음 이름을 쓰는지 본다.
# 5. 팩 매니페스트(`packManifest`): `<Data>` 줄의 차례와 같은 (종류 = 파일 접미사, owner) 두 줄. 차례는 `py -3 -m Scripts sort-pack-manifest` 가 고친다.
# 6. 컴포넌트 키(`componentKeys`): 씬 · 프리팹의 컴포넌트 지역 id(`_localID`)와 그것을 가리키는 키(`#<16진>`, C++ `ComponentStableKey`). 한 오브젝트 안의 겹친 id,
#    같은 부모 아래 중첩 프리팹 노드의 겹친 `localID`, 없는 컴포넌트를 가리키는 부착 키 · 컴포넌트 핸들 · 프리팹 덮어쓰기 키 — 손 · 병합으로 id 하나가 바뀐 파일을 커밋 전에 잡는다.
#
#   py -3 -m Scripts lint assets [--self-check]
# ------------------------------------------------------------------------------
NAMING_WORDS_FILE = "Scripts/lint/tables/NamingWords.json"   # 주인은 naming-words 규칙이다(inputs 에 적지 않는다). 새 낱말이 이미 있던 이름을 나누게 되면 저장소 전체 린트가 잡는다


class IdentityPart(RulePart):
    key = "identity"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """커밋 훅은 스테이지의 바뀐 파일과 그 짝만, 저장소 전체면 작업 트리 전체."""
        if not scope.whole_repo:
            return find_staged_asset_guid_problems(self.root, scope) or []
        rules = load_rules(self.root)
        list_issue, _ = collect_issues(read_worktree_texts(self.root, list_worktree_ids(self.root), rules), rules)
        return [issue.to_problem() for issue in list_issue]

    def self_check(self) -> None:
        """C++ `AssetGUIDTest` 와 같은 사례 · 규칙 파일의 산출물 폴더가 참조 칸 표의 임포트 폴더와 같은가."""
        sample = "0123456789abcdef0011223344556677"
        other = create_guid()
        assert not is_guid(sample.upper()) and not is_guid("0" * GUID_LENGTH) and not is_guid(sample[:-1])
        assert parse_meta(make_meta_text("a/b/hit.ogg", sample)) == (sample, "hit.ogg", (), (), ())
        overrides = (("animationCodec", "raw"), ("generateMips", "false"))
        assert parse_meta(make_meta_text("a/horse.glb", sample, overrides)) == (sample, "horse.glb", overrides, (), ())
        outputs = ((".mesh", other), ("/materials/mi_eyes.material", sample))
        with_outputs = make_meta_text("a/horse.glb", sample, overrides, outputs=outputs)
        assert with_outputs.endswith(f'\t<_listOutput>\n\t\t<AssetImportOutput _name=".mesh" _guid="{other}" />\n'
                                     f'\t\t<AssetImportOutput _name="/materials/mi_eyes.material" _guid="{sample}" />\n\t</_listOutput>\n</AssetMeta>'), with_outputs   # C++ `AssetMeta::toXML` 의 꼴
        assert parse_meta(with_outputs) == (sample, "horse.glb", overrides, outputs, ())
        assert parse_meta(make_meta_text("a/horse.glb", sample, outputs=outputs)) == (sample, "horse.glb", (), outputs, ())
        assert parse_meta(with_outputs.replace(f'_guid="{other}" />', '_guid="nope" />')) is None
        assert parse_meta(make_meta_text("a/horse.glb", sample, outputs=((".mesh", other), (".MESH", sample)))) is None   # 겹친 이름
        swapped = f'<AssetMeta _guid="{sample}" _source="horse.glb">\n\t<_listOutput>\n\t\t<AssetImportOutput _name=".mesh" _guid="{other}" />\n\t</_listOutput>\n\t<_listImportOverride />\n</AssetMeta>'
        assert parse_meta(swapped) is None   # 칸 순서도 리플렉션 직렬화와 같아야 한다
        assert parse_meta(make_meta_text("a/horse.glb", sample, overrides).replace('_value="raw"', '_value="raw" _note="x"')) is None
        assert parse_meta(f'<AssetMeta _guid="{sample}" _source="hit.ogg"><Other /></AssetMeta>') is None
        assert parse_meta(f'<AssetMeta _guid="{sample}" _source="hit.ogg" _extra="1" />') is None
        stored_source = f"store:{'0a' * 32}/horse.glb"   # 저장소 밖 원본 — C++ AssetMetaTest.StoredSourceAddressIsOneOfTwoForms 와 같은 사례
        stored = make_meta_text("a/horse.glb", sample, overrides, stored_source)
        assert parse_meta(stored) == (sample, stored_source, overrides, (), ())
        assert parse_meta(make_meta_text("b/pony.glb", sample, overrides, stored_source)) == (sample, f"store:{'0a' * 32}/pony.glb", overrides, (), ())
        for wrong in (f"store:{'0A' * 32}/horse.glb", "store:0a/horse.glb", f"store:{'0a' * 32}/", f"store:{'0a' * 32}/a/horse.glb", "a/horse.glb", "..", "C:horse.glb", ""):
            assert parse_meta(f'<AssetMeta _guid="{sample}" _source="{wrong}" />') is None, wrong
        remaps = (("Body", f"guid:{other}"),)   # 머티리얼 리맵 — C++ AssetMetaTest.MaterialRemapRoundTripsAndRejectsPaths 와 같은 사례
        with_remaps = make_meta_text("a/horse.glb", sample, overrides, outputs=outputs, remaps=remaps)
        assert with_remaps.endswith(f'\t<_listMaterialRemap>\n\t\t<AssetMaterialRemap _slot="Body" _material="guid:{other}" />\n\t</_listMaterialRemap>\n</AssetMeta>'), with_remaps
        assert parse_meta(with_remaps) == (sample, "horse.glb", overrides, outputs, remaps)
        assert parse_meta(make_meta_text("a/horse.glb", sample, remaps=(("Body", "common/materials/body.material"),))) is None   # 경로 글은 리맵이 아니다
        assert parse_meta(make_meta_text("a/horse.glb", sample, remaps=remaps * 2)) is None   # 겹친 슬롯

        rules = load_rules(self.root)
        assert make_output_guid("0123456789abcdef0011223344556677", ".MESH") == "28016f06802dfbf1a257d90c3347b2fb"   # C++ AssetGUIDTest.OutputIdentityComesFromSourceAndOutputName 과 같은 글
        assert make_output_guid("d9ed600a167bad934702f36c3592934b", ".dds") == "0aca38b81bc717fbf1700db82f217064"   # 같은 C++ 테스트와 같은 글 — 식이 바뀌면 커밋한 표와 어긋난다
        # 원본 자리는 배치 규칙(`ImportedFolder.make_source_path`)으로 짓는다 — 사례가 배치를 따로 적지 않게 한다.
        models = next(imported for imported in rules.list_imported if imported.folder == "models")
        glb = models.make_source_path("common", "a.glb")
        for source_id in (glb, models.make_source_path("game", "x"), models.make_source_path("common", "a/b.glb")):
            assert models.make_source_path(*(models.split_source_path(source_id) or ("", "x"))) == source_id, source_id
            assert find_asset_id(make_source_disk_path(source_id)) == source_id, source_id
        assert find_asset_id("Content/common/resource/a.xml") == "common/a.xml" and find_asset_id("Source/a.cpp") is None
        # 산출물은 원본과 같은 콘텐츠 경로이고, 모델의 클립 · 머티리얼 · 스켈레톤만 형식 폴더의 같은 상대 경로다(C++ `AssetIdentityTest.ImportSourceSitsAtTheSameRelativePathInTheSourceDomain`)
        assert next(iterate_imported_sources("common/models/a/b/c.mesh", rules.list_imported)) == (models.make_source_path("common", "a/b/c.glb"), ".mesh")
        assert next(iterate_imported_sources(models.make_source_path("common", "a/b/c.mesh"), rules.list_imported), None) is None   # 원본 트리는 산출물 자리가 아니다
        assert make_output_id(glb, "/b/c.mesh", rules.list_imported) == "common/models/a/b/c.mesh"
        assert make_output_id(models.make_source_path("common", "A.glb"), ".mesh", rules.list_imported) == "common/models/a.mesh"
        assert make_output_id(glb, ".facial.xml", rules.list_imported) is None   # glb 는 표정 표를 내지 않는다
        assert make_output_id(models.make_source_path("common", "a.vrm"), "/a.facial.xml", rules.list_imported) == "common/models/a/a.facial.xml"
        assert make_output_id("common/sounds/a.ogg", ".mesh", rules.list_imported) is None
        deep = models.make_source_path("common", "a/b.glb")
        assert make_output_id(deep, "/materials/x.material", rules.list_imported) == "common/materials/a/b/x.material"
        assert (deep, "/materials/x.material") in iterate_imported_sources("common/materials/a/b/x.material", rules.list_imported)
        assert make_output_id(deep, "/animation/run.animclip", rules.list_imported) == "common/animation/a/b/run.animclip"
        assert make_output_id(deep, "/rigs/b.skeleton.xml", rules.list_imported) == "common/rigs/a/b/b.skeleton.xml"
        assert (deep, "/materials") in iterate_imported_sources("common/materials/a/b", rules.list_imported)   # 산출물 폴더
        assert next(iterate_imported_sources("common/models/a/b/materials/x.material", rules.list_imported), None) is None   # 모델 폴더 안의 옛 자리
        assert make_output_id("common/voice/a.ogg", ".visemes.xml", rules.list_imported) == "common/voice/a.visemes.xml"
        assert make_output_id("common/sounds/a.ogg", ".visemes.xml", rules.list_imported) is None   # 팩 포함 줄은 원본 폴더 밖을 보지 않는다
        third = create_guid()
        model_meta = make_meta_text(glb, sample, outputs=((".mesh", other), ("/materials/mi_eyes.material", third)))
        list_issue, map_guid = collect_issues({glb: "", glb + ".meta": model_meta}, rules)
        assert not list_issue and map_guid == {sample: glb, other: "common/models/a.mesh", third: "common/materials/a/mi_eyes.material"}, (list_issue, map_guid)
        # 참조 검사의 산출물은 표에 오른 이름만 있다 — 원본이 있어도 표에 없는 이름은 없다(감시자 6차, C++ `AssetReferenceFieldsTest.ImportedOutputsResolveOnlyWhenTheyExist`)
        listed = make_asset_set(["Content/common/raw/models/a.glb"], read_output_ids(glb, model_meta, rules))
        assert listed.contains("common/materials/a/mi_eyes.material") and listed.contains("common/materials/a")
        assert not listed.contains("common/materials/a/typo.material") and not listed.contains("common/models/a/a.skeleton.xml")
        list_issue, _ = collect_issues({glb: "", glb + ".meta": make_meta_text(glb, sample, outputs=((".mesh", sample),))}, rules)
        assert [issue.category for issue in list_issue] == ["duplicate"], list_issue   # 표의 줄도 정체성이다 — 원본 GUID 와 겹치면 결함
        list_issue, _ = collect_issues({"a/w.ogg": "", "a/w.ogg.meta": make_meta_text("a/w.ogg", sample, outputs=((".mesh", other),))}, rules)
        assert [issue.category for issue in list_issue] == ["invalid-meta"], list_issue   # 임포트하지 않는 자리의 원본에 산출물 표
        table = add_identity_redirect('<Redirects>\n</Redirects>\n', sample, other)
        assert table == f'<Redirects>\n\t<IdentityRedirect from="{sample}" to="{other}" />\n</Redirects>\n', table
        assert add_identity_redirect(table, sample, "0" * 31 + "1").count("IdentityRedirect") == 1   # 같은 옛 GUID 의 줄은 바꾼다
        list_issue, _ = collect_issues({"a/x.prefab.xml": "", "a/x.prefab.xml.meta": make_meta_text("x.prefab.xml", sample),
                                      "a/y.prefab.xml": "", "a/y.prefab.xml.meta": make_meta_text("y.prefab.xml", sample),
                                      "a/z.ogg": "", "a/w.ogg.meta": make_meta_text("a/w.ogg", other), "a/retargeted/q.animclip": ""}, rules)
        # 곁 .meta 없는 콘텐츠 파일은 원본 서술이 있으면 산출물이고(표에 없으면 원본 GUID + 이름), 없으면 .meta 가 빠진 결함이다. 곁 .meta 가 있으면 손 에셋이다
        outputs, map_output = collect_issues({glb: "", glb + ".meta": make_meta_text(glb, sample), "common/models/a/a.prefab.xml": "", "common/models/b/b.prefab.xml": "",
                                              "common/models/a/a.mirrortable.xml": "", "common/models/a/a.mirrortable.xml.meta": make_meta_text("a.mirrortable.xml", other)}, rules)
        assert [(issue.category, issue.asset_id) for issue in outputs] == [("missing-meta", "common/models/b/b.prefab.xml")], outputs
        assert map_output == {sample: glb, make_output_guid(sample, "/a.prefab.xml"): "common/models/a/a.prefab.xml", other: "common/models/a/a.mirrortable.xml"}, map_output
        assert [(issue.category, issue.asset_id) for issue in list_issue] == [("orphan-meta", "a/w.ogg.meta"), ("duplicate", "a/y.prefab.xml"), ("missing-meta", "a/z.ogg")], list_issue
        list_issue, map_guid = collect_issues({"a/horse.glb.meta": stored}, rules)   # 원본이 저장소 밖에 있다 — 짝 잃은 서술이 아니다
        assert not list_issue and map_guid == {sample: "a/horse.glb"}, list_issue
        list_issue, _ = collect_issues({"a/horse.glb.meta": stored, "a/horse.glb": ""}, rules)   # 곁에도 있으면 어느 쪽이 원본인지 둘이다
        assert [issue.category for issue in list_issue] == ["invalid-meta"], list_issue
        list_issue, _ = collect_issues({"a/B/hit.ogg": "", "a/B/hit.ogg.meta": make_meta_text("a/B/hit.ogg", sample), "a/b/retargeted/Q.animclip": ""}, rules)   # 건너뛰는 파일도 이름 규칙은 본다
        assert [(issue.category, issue.asset_id) for issue in list_issue] == [("uppercase-name", "a/B/hit.ogg"), ("uppercase-name", "a/B/hit.ogg.meta"), ("uppercase-name", "a/b/retargeted/Q.animclip")], list_issue


SCENARIO_STEP = re.compile(r"<!--.*?-->|<(\w+)\b([^>]*)>", re.DOTALL)
STEP_ATTRIBUTE = re.compile(r"([\w.:-]+)\s*=\s*\"([^\"]*)\"")
CONTENT_OPEN = "content.open "
ASSET_MARK = "contentBrowser.asset."
SEARCH_MARK = "contentBrowser.search"


def _find_opened_folder_references(relative_path: str, text: str) -> list[Reference]:
    """
    시나리오가 `content.open <폴더>` 로 연 폴더에서 이름으로 고르는 에셋(`contentBrowser.asset.<이름>` 마크, 검색 칸에 친 파일 이름)을 `<폴더>/<이름>` 참조로 냅니다.
    폴더는 남아 명령 줄 검사를 통과해도 그 이름의 파일이 다른 폴더로 옮겨졌으면 여기서 걸린다. 점이 없는 검색 글(`zzz` · 이름 일부)은 파일 이름이 아니라 보지 않는다.
    """
    if not relative_path.endswith(".scenario.xml"):
        return []
    out: list[Reference] = []
    folder, typing_search = "", False
    for step in SCENARIO_STEP.finditer(text):
        tag = step.group(1)
        if tag is None:
            continue   # 주석
        line = get_line_of(text, step.start())
        for attribute in STEP_ATTRIBUTE.finditer(step.group(2)):
            name, value = attribute.group(1), attribute.group(2)
            if tag == "DevCommand" and name == "line" and value.startswith(CONTENT_OPEN):
                folder, typing_search = value[len(CONTENT_OPEN):].strip().replace("\\", "/").lower(), False
            elif tag == "EditorClick" and name == "mark":
                typing_search = value == SEARCH_MARK
            asset_name = value[len(ASSET_MARK):] if value.startswith(ASSET_MARK) else value if tag == "EditorText" and name == "value" and typing_search and "." in value else ""
            if folder and asset_name:
                out.append(Reference(line, CONTENT_OPEN.strip(), step.start(), step.end(), f"{folder}/{asset_name.lower()}"))
    return out


PATH_MARK = "path:"   # 색인 요약의 토큰 머리 — `guid:` 로 적어야 하는 칸이 경로로 적은 에셋(에셋 id 에는 `:` 이 없다)


class ReferencePart(RulePart):
    key = "references"

    def self_check(self) -> None:
        text = ('<Scenario>\n<EditorClick mark="contentBrowser.asset.early.mesh"/>\n<DevCommand line="content.open game/p/Models"/>\n'
                '<EditorClick mark="contentBrowser.search"/>\n<EditorText value="zzz"/>\n<EditorKey key="Ctrl+A"/>\n<EditorText value="crate.mesh"/>\n'
                '<!-- <EditorClick mark="contentBrowser.asset.comment.mesh"/> -->\n<EditorDrag mark="contentBrowser.asset.crate.mesh" toMark="sceneView.canvas"/>\n'
                '<EditorClick mark="sceneView.canvas"/>\n<EditorText value="renamed.mesh"/>\n</Scenario>\n')
        found = [(reference.line, reference.path) for reference in _find_opened_folder_references("Content/a/x.scenario.xml", text)]
        assert found == [(7, "game/p/models/crate.mesh"), (9, "game/p/models/crate.mesh")], found   # 연 폴더 앞 마크 · 점 없는 검색 글 · 주석 · 검색 칸 밖 글은 보지 않는다
        assert _find_opened_folder_references("Content/a/x.xml", text) == []
        config = FieldConfig(("game",), (), (".xml", ".json"), frozenset({"_prefab", "_out"}), (), (), (), ("DevCommand.line",), (), (), ("_out",))
        guid = "0123456789abcdef0011223344556677"
        xml = f'<A>\n<B _prefab="game/a.prefab.xml"/>\n<B _prefab="guid:{guid}" _out="game/a.prefab.xml"/>\n<B _prefab="game/made.mesh"/>\n<DevCommand line="prefab.spawn game/a.prefab.xml"/>\n</A>\n'
        json_text = '{ "_prefab": "game/a.prefab.xml" }'
        map_reference = {path: extract_references(path, body, config) for path, body in (("Content/x.xml", xml), ("Config/Engine/E.json", json_text), ("Config/Editor/E.json", json_text))}
        list_problem = find_path_reference_problems(map_reference, {"game/a.prefab.xml": guid}, config)
        # 산출물(.meta 없음) · 쓰는 자리 · 엔진 설정은 경로로 적는다. 글 칸(`DevCommand.line`)은 경로 칸과 같이 guid 로 적는다
        assert [(problem.path, problem.line) for problem in list_problem] == [("Content/x.xml", 2), ("Content/x.xml", 5), ("Config/Editor/E.json", 1)], list_problem
        rewritten, count = rewrite_path_references("Content/x.xml", xml, {"game/a.prefab.xml": guid}, config)
        assert count == 2 and rewritten == xml.replace('_prefab="game/a.prefab.xml"/>', f'_prefab="guid:{guid}"/>').replace("prefab.spawn game/a.prefab.xml", f"prefab.spawn guid:{guid}"), rewritten

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """
        인덱스 전체의 끊어진 참조 — 지우거나 옮긴 에셋을 가리키던 다른 파일(역참조)까지 잡으려고 판정은 늘 전체로 낸다.
        참조 파일마다 뽑은 경로는 블롭 id 를 키로 한 색인(`repo_index`)에 두어 바뀐 파일만 다시 읽는다. 커밋 훅은 Content · Config · CMake 참조 파일이 바뀌었을 때만 돈다
        (규칙 파일이 바뀌면 `inputs` 가 저장소 전체로 돌린다. 빌드가 표를 바꾼 뒤의 전체 검사는 preflight 의 `lint assets --all` 이다).
        """
        table_path = find_field_table(self.root)
        if table_path is None:
            return [Problem(f"에셋 참조 검사를 건너뜀: {MISSING_TABLE_MESSAGE}", severity=Severity.WARNING)]
        config = load_config(self.root)
        if not scope.whole_repo and not scope.touches((CONTENT_FOLDER, DIR_CONFIG), files=config.list_cmake_file):
            return []
        map_key = get_index_keys(self.root)
        list_index = list(map_key)
        rules = load_rules(self.root)
        outputs = open_index_outputs(self.root, rules)
        list_tree_input = [get_index_digest(self.root), outputs.digest, digest_file(table_path)]   # 어느 에셋이 있고 어느 파일을 훑는지는 이것과 규칙의 표로 정해진다

        def list_source_files() -> list[list[str]]:
            """[참조를 훑는 파일, 패턴 · 경로 칸을 보는 설정 파일]"""
            list_referrer = list_referrers(list_index, config, outputs.summary, rules)
            return [list_referrer, sorted(set(list_pattern_files(list_index, config)) | {path for path in list_referrer if is_config_referrer(path, config)})]

        list_referrer, list_config_file = self.rule.remember(scope, "referenceFiles", list_tree_input, list_source_files)

        def open_references(**options: Any) -> Facts:
            return open_facts(self.root, "assets-references", [__file__, str(self.root / CONFIG_PATH), str(table_path), str(self.root / RULES_PATH), str(LAYOUT.table_path)], list_referrer,
                             lambda path, text: [[reference.line, reference.field, reference.start, reference.end, reference.path]
                                                 for reference in extract_references(path, text, config) + _find_opened_folder_references(path, text)],
                             map_key=map_key, read_texts=lambda list_path: read_staged_texts(self.root, list_path),
                             contribute=lambda path, list_row: [token for row in list_row if row[1] not in config.list_write_target_field
                                                                for token in ((row[4], PATH_MARK + row[4]) if needs_guid_reference(path, row[1], config) else (row[4],))], **options)

        # 설정 파일 — 뽑은 패턴과 선언 밖 경로 모양 칸은 색인에 두고, 패턴 판정은 지금 있는 에셋으로 늘 다시 낸다(에셋이 바뀌어도 걸린다).
        facts = open_facts(self.root, "assets-config", [__file__, str(self.root / CONFIG_PATH), str(table_path), extract_config_patterns.__code__.co_filename, str(LAYOUT.table_path)],
                           list_config_file, lambda path, text: [extract_config_patterns(path, text, config), find_undeclared_path_values(path, text, config)],
                           map_key=map_key, read_texts=lambda list_path: read_staged_texts(self.root, list_path), contribute=fold_facts)
        references = open_references()

        def find_broken() -> list[Any]:
            """[설정 파일의 문제 줄, 없는 경로를 가리킨 참조가 있는가, 경로로 적은 곁 `.meta` 있는 에셋]"""
            map_config = expand_facts(facts.summary)
            assets = make_asset_set(list_index, outputs.summary)
            set_sidecar = {(find_asset_id(path) or "").lower().removesuffix(META_EXTENSION) for path in list_index if path.endswith(META_EXTENSION)}
            return [collect_pattern_problems({path: fact[0] for path, fact in map_config.items()}, assets, config)
                    + collect_undeclared_problems({path: fact[1] for path, fact in map_config.items()}),
                    any(not token.startswith(PATH_MARK) and is_checked_path(token, config) and not assets.contains(token) for token in references.summary),
                    sorted({token.removeprefix(PATH_MARK) for token in references.summary if token.startswith(PATH_MARK)} & set_sidecar)]

        # 판정은 참조한 경로만으로 난다(없는 경로) — 요약(경로마다 참조 수)으로 거르고, 걸린 것이 있을 때만 사실 전체를 읽어 줄 번호를 낸다.
        list_problem, is_missing, list_path_written = self.remember(scope, [*list_tree_input, facts.digest, references.digest], find_broken)
        if not is_missing and not list_path_written:
            return list_problem
        set_path_written = set(list_path_written)
        assets = make_asset_set(list_index, outputs.summary)   # 커밋한 파일에 원본 `.meta` 표에 오른 산출물 이름을 더한다
        map_fact = open_references(want=list_referrer).map_fact   # 걸린 때만 — 줄 번호를 내려고 모든 사실을 읽는다
        map_reference = {path: [Reference(*row) for row in list_row] for path, list_row in map_fact.items()}
        map_guid = {asset_id.lower(): guid for list_row in open_index_guid_rows(self.root, rules).map_fact.values() for guid, asset_id in list_row if asset_id.lower() in set_path_written}
        return collect_reference_problems(map_reference, assets, config) + find_path_reference_problems(map_reference, map_guid, config) + list_problem


PLACEMENT = "placement"
MAP_FOLDER = "maps"               # 미니게임 정의의 맵이 든 하위 폴더 이름이 묶음 이름이다 — 다른 형식 폴더의 묶음 폴더가 이 이름을 쓴다
MINIGAMES_SUFFIX = ".minigames.xml"
SCENE_META_SUFFIX = ".scene.xml" + META_EXTENSION
AUTOMATION_FOLDER = "automation"   # 시나리오 접미사의 형식 폴더 — 개발 전용 폴더에만 있다
CHECKED_DOUBLE_EXTENSIONS = (".xml", ".json")   # 이중 접미사(`.x.xml`)가 형식을 말하는 끝 확장자 — 그 밖(`foo.v2.png`)은 이름의 점일 수 있다


DEFAULT_FORMAT_FOLDER_KEY = "_defaultFormatFolder"   # 표에 줄이 없는 이중 접미사의 자리(`definitions`)


def _collect_format_folders(table: Mapping[str, Any]) -> set[str]:
    """형식 폴더 이름 — 접미사 줄의 폴더, 줄이 없는 이중 접미사의 기본 자리, 접미사 줄이 없는 폴더, 임포트 폴더."""
    return {*table["_formatFolders"].values(), table[DEFAULT_FORMAT_FOLDER_KEY], *table["_folders"], *table["_importFolders"]}


def _find_default_row_problems(table: Mapping[str, Any]) -> list[Problem]:
    """기본 자리를 다시 적은 접미사 줄 — 새 데이터 종류마다 표에 줄을 더하던 꼴로 돌아가지 않게 막는다."""
    return [Problem(f"_formatFolders 의 '{suffix}' 줄은 기본 자리({folder}, {DEFAULT_FORMAT_FOLDER_KEY})와 같다 — 줄을 지운다", CONTENT_FOLDERS_FILE)
            for suffix, folder in table["_formatFolders"].items() if folder == table[DEFAULT_FORMAT_FOLDER_KEY]]


def _find_placement_problem(path: str, table: Mapping[str, Any], list_layout: tuple[ContentLayout, ...] = (LAYOUT,)) -> Problem | None:
    """
    콘텐츠 뿌리 아래 파일 하나의 자리 문제(없으면 None) — `Content/<도메인 폴더>/<종류 폴더>/<형식 폴더>/…`. 도메인 폴더의 첫 층은 종류 폴더뿐이다(도메인 폴더 하나가 서브모듈이 될 수 있게).
    미니게임 이름은 형식 폴더 뒤 상대 경로에 든다. 형식 폴더는 표의 이름, 접미사가 표에 있으면 그 폴더,
    이중 접미사가 표에 없으면 기본 자리(`_defaultFormatFolder`)다 — 새 접미사가 여러 폴더에 흩어지지 않고, 데이터 종류를 더할 때 표를 고치지 않는다
    (종류는 팩 매니페스트의 `<Data>` 줄이 가리키는 파일의 접미사다). 게임 폴더는 @p list_layout 의 게임마다 하나이고 모든 게임 · DLC 뿌리가 같은 표를 따른다.
    """
    if path.endswith(META_EXTENSION):
        return None
    found = find_layout_of(path, list_layout)
    parts = found[0].split_asset_id(found[1]) if found is not None else None
    if parts is None:
        list_domain_folder = dict.fromkeys(domain.folder for layout in list_layout for domain in layout.domains)
        return (Problem(f"콘텐츠 자리가 아니다 — {CONTENT_FOLDER}/<도메인>/ 의 첫 층은 {' · '.join(category.folder for category in LAYOUT.categories)} 뿐이다"
                        f"(도메인 폴더 {' · '.join(list_domain_folder)}, DLC 는 <게임 폴더>/{LAYOUT.dlc_folder}/<이름>)", path))
    is_raw = parts.category == SOURCE   # 원본 폴더에는 임포트 종류 폴더(`_rawFolders`)만 둔다
    rest = parts.relative.split("/")
    if len(rest) < 2:
        return None   # 도메인 뿌리 파일(credits.md · *.pack.xml)은 형식 폴더 밖이다
    map_format: Mapping[str, str] = table["_formatFolders"]
    set_folder = set(table["_rawFolders"]) if is_raw else {*_collect_format_folders(table), *table["_exemptFolders"]}
    folder = rest[0]
    if folder not in set_folder:
        return Problem(f"'{folder}' 는 형식 폴더가 아니다 — {parts.domain} 의 첫 층은 {CONTENT_FOLDERS_FILE} 의 형식 폴더다", path)
    if folder == AUTOMATION_FOLDER and parts.category != DEVELOPMENT:
        return Problem(f"시나리오와 테스트 자료는 개발 전용 폴더 {LAYOUT.development_domain}/<도메인>/{AUTOMATION_FOLDER}/ 에 둔다 — 배포 콘텐츠에 섞지 않는다", path)
    if is_raw or folder in table["_exemptFolders"]:
        return None
    if folder in table["_importFolders"]:
        return None   # 임포트 원본 · 산출물의 곁 파일 접미사는 형식 폴더를 말하지 않는다
    name = rest[-1].lower()
    suffix = max((key for key in map_format if name.endswith(key)), key=len, default="")
    if suffix:
        return None if map_format[suffix] == folder else Problem(f"'{suffix}' 는 {map_format[suffix]}/ 에 둔다(지금 {folder}/)", path)
    parts = name.split(".")
    default_folder = table[DEFAULT_FORMAT_FOLDER_KEY]
    if len(parts) >= 3 and name.endswith(CHECKED_DOUBLE_EXTENSIONS) and folder != default_folder:
        return (Problem(f"접미사 '.{'.'.join(parts[-2:])}' 는 {CONTENT_FOLDERS_FILE} 의 _formatFolders 에 줄이 없어 {default_folder}/ 에 둔다(지금 {folder}/) — "
                        f"다른 형식 폴더에 둘 형식이면 그 폴더와 함께 한 줄 더한다", path))
    return None


def _find_game_list_problems(list_file: Iterable[str]) -> list[Problem]:
    """게임마다 프리셋(`Config/Game/<게임>.json`)과 콘텐츠 폴더(`Content/game/<게임 소문자>`)가 한 쌍인가. 게임이 둘 이상이면 id 로 색인하는 갈래가 보지 못하는 게임이 있다고 알린다."""
    list_file = list(list_file)
    set_preset = {path[len(DIR_RUNTIME_GAME_PRESET) + 1:-len(".json")].lower() for path in list_file if path.startswith(DIR_RUNTIME_GAME_PRESET + "/") and path.endswith(".json")}
    game_root = f"{CONTENT_FOLDER}/{LAYOUT.game.name}/"
    set_folder = {path[len(game_root):].split("/", 1)[0] for path in list_file if path.startswith(game_root)}
    # shortcut: 정체성 · 참조 · 층 갈래와 옮기기 도구는 에셋 id 로 색인해(`asset_guid.LAYOUT`) 빌드가 고른 게임만 본다. 두 번째 게임을 더할 때 게임마다 돌게 고치고 이 줄을 지운다.
    list_unchecked = [Problem(f"게임이 {len(set_preset)} 개다 — 정체성 · 참조 · 층 검사는 고른 게임({GAME_NAME})만 봐서 나머지 게임의 콘텐츠가 검사 없이 지난다. 그 갈래를 게임마다 돌게 고친다", f"{DIR_RUNTIME_GAME_PRESET}/")
                      ] if len(set_preset) > 1 else []
    return ([Problem(f"게임 '{name}' 의 콘텐츠 폴더 {game_root}{name} 이 없다", f"{DIR_RUNTIME_GAME_PRESET}/") for name in sorted(set_preset - set_folder)]
            + [Problem(f"게임 프리셋 {DIR_RUNTIME_GAME_PRESET}/<게임>.json 이 없다", f"{game_root}{name}") for name in sorted(set_folder - set_preset)] + list_unchecked)


class PlacementPart(RulePart):
    """Content 배치 — 경로만 보므로 파일을 읽지 않고 `evaluate` 에서 판정한다. 이전 중인 옛 자리는 기준선(`AssetsBaseline.json`)이 들고, 옮길 때마다 `--ratchet` 으로 줄인다."""

    key = PLACEMENT

    def find_problems(self, list_path: list[str]) -> dict[str, Problem]:
        table = read_table(self.root, CONTENT_FOLDERS_FILE)
        list_layout = list_content_layouts(self.root)
        return {path: problem for path in list_path if (problem := _find_placement_problem(path, table, list_layout))}

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        list_path = scope.select((CONTENT_FOLDER,))
        map_problem = self.find_problems(list_path)
        baseline = Baseline.load(self.root, self.id)
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_change = baseline.find_changes({path: {PLACEMENT: 1} for path in map_problem}, list_path, map_old, (PLACEMENT,))
        # 기준선 밖의 새 자리는 자리 문제를, 옮겨서 규칙 안에 든 옛 자리는 기준선 낮추기를 낸다.
        list_problem = [map_problem[path] if count > limit else Baseline.describe_lowered(path, category, limit, count, self.id)
                        for path, category, limit, count in list_change]
        if scope.whole_repo or scope.touches((CONTENT_FOLDERS_FILE,)):
            list_problem += _find_default_row_problems(read_table(self.root, CONTENT_FOLDERS_FILE))
        if scope.whole_repo:
            list_problem += baseline.list_missing(set(scope.list_file)) + _find_game_list_problems(scope.list_file)
        return list_problem

    def self_check(self) -> None:
        table = {"_formatFolders": {".input.xml": "input", ".scene.xml": "maps", ".settings.xml": "settings"}, DEFAULT_FORMAT_FOLDER_KEY: "definitions",
                 "_folders": {"sounds": ""}, "_importFolders": {"models": ""}, "_exemptFolders": {"automation": ""},
                 "_rawFolders": {"textures": "", "models": ""}}
        assert _find_default_row_problems(table) == [] and len(_find_default_row_problems(table | {"_formatFolders": {".raid.xml": "definitions"}})) == 1
        list_pass = ["Content/game/hub/raw/textures/p/a.png", "Content/game/hub/raw/models/p/a.glb", "Content/common/raw/textures/ui/a.png", "Content/engine/resource/input/a.input.xml", "Content/common/resource/credits.md",
                     "Content/game/hub/resource/maps/p/a.scene.xml", "Content/game/hub/resource/definitions/p/a.xml", "Content/game/hub/resource/game.pack.xml", "Content/game/hub/resource/models/p/a.mirrortable.xml",
                     "Content/common/resource/definitions/a.unknown.xml",   # 줄이 없는 이중 접미사의 기본 자리
                     "Content/game/hub/dev/automation/p/x/a.scene.xml", "Content/engine/dev/automation/engine/a.scenario.xml", "Content/common/dev/maps/a.scene.xml", "Content/engine/dev/engine.pack.xml",
                     "Content/engine/raw/dev/textures/a.png", "Content/game/hub/dlc/winter/resource/maps/a.scene.xml", "Content/game/hub/resource/input/p/a.input.xml", "Content/common/resource/sounds/a.ogg",
                     "Content/game/hub/resource/maps/p/a.scene.xml.meta"]
        assert [path for path in list_pass if _find_placement_problem(path, table)] == [], [_find_placement_problem(path, table) for path in list_pass]
        list_fail = ["Content/common/resource/definitions/a.input.xml", "Content/engine/dev/textures/test/a.sprite.xml", "Content/engine/resource/character/a.xml", "Content/game/hub/resource/p/maps/a.scene.xml", "Content/game/hub/resource/stuff/p/a.xml",
                     "Content/common/resource/input/a.unknown.xml", "Content/game/hub/resource/input/p/a.scene.xml", "Content/game/hub/resource/definitions/dlc_w/a.input.xml", "Content/game/hub/resource/definitions/p/a.settings.xml",
                     "Content/common/raw/definitions/a.png", "Content/game/hub/raw/maps/p/a.png", "Content/game/hub/resource/textures_raw/p/a.png",
                     "Content/game/hub/resource/automation/p/x/a.scene.xml", "Content/engine/dev/maps/a.input.xml", "Content/engine/dev/stuff/a.xml",
                     "Content/engine/maps/a.scene.xml", "Content/engine/readme.md", "Content/dev/maps/a.scene.xml", "Content/game/resource/maps/a.scene.xml", "Content/game/other/resource/maps/a.scene.xml", "Content/game/hub/dlc/resource/a.xml"]
        assert all(_find_placement_problem(path, table) for path in list_fail), [(path, _find_placement_problem(path, table)) for path in list_fail]
        # 게임이 둘이면 두 게임 폴더와 그 DLC 가 모두 자리다. 목록에 없는 게임 폴더는 여전히 자리가 아니다.
        two_games = (LAYOUT, load_content_layout(self.root, "Other"))
        for path in ("Content/game/other/resource/maps/a.scene.xml", "Content/game/other/dlc/winter/raw/textures/a.png", "Content/game/hub/resource/maps/p/a.scene.xml", "Content/engine/resource/input/a.input.xml"):
            assert _find_placement_problem(path, table, two_games) is None, path
        for path in ("Content/game/third/resource/maps/a.scene.xml", "Content/game/other/resource/stuff/a.xml", "Content/game/other/dlc/winter/resource/input/a.scene.xml"):
            assert _find_placement_problem(path, table, two_games) is not None, path
        assert _find_game_list_problems(["Config/Game/Hub.json", "Content/game/hub/resource/a.xml"]) == []
        assert len(_find_game_list_problems(["Config/Game/Hub.json", "Content/game/other/resource/a.xml"])) == 2
        assert len(_find_game_list_problems(["Config/Game/Hub.json", "Config/Game/Other.json", "Content/game/hub/resource/a.xml", "Content/game/other/resource/a.xml"])) == 1   # 짝은 맞고, id 검사가 못 보는 게임이 남는다


JOINED_WORD_LENGTH = 3   # 이보다 짧은 낱말은 아무 이름이나 나누므로 `SHORT_WORDS` 만 본다
SHORT_WORDS = ("ui", "2d", "3d")


def _make_joined_pattern(set_word: AbstractSet[str]) -> re.Pattern[str]:
    """낱말 둘 이상이 그대로 이어진 글."""
    list_word = sorted({word for word in set_word if len(word) >= JOINED_WORD_LENGTH} | set(SHORT_WORDS))
    return re.compile("(?:" + "|".join(map(re.escape, list_word)) + "){2,}")


def _find_joined_words(meta_path: str, set_single: AbstractSet[str], joined: re.Pattern[str]) -> list[str]:
    """
    곁 `.meta` @p meta_path 의 에셋 이름에서 붙여 쓴 토막들. `.meta` 가 있는 것만 보면 임포트 산출물이 빠진다 — 산출물 이름은 원본이 정한다.
    형식 접미사(첫 `.` 뒤)는 이름이 아니다.
    """
    if not meta_path.endswith(META_EXTENSION):
        return []
    list_segment = meta_path.split("/")[1:]
    list_segment[-1] = list_segment[-1].split(".", 1)[0]
    list_token = [token.rstrip("0123456789") for segment in list_segment for token in re.split(r"[_.\-]", segment)]
    return [token for token in dict.fromkeys(list_token) if token not in set_single and joined.fullmatch(token)]


def _is_extracted_image(meta_path: str, meta_text: str) -> bool:
    """모델에서 꺼낸 이미지의 곁 `.meta` 인가 — 산출물처럼 이름을 원본(모델 안 이미지 이름)이 정한다."""
    meta, asset_id = parse_meta(meta_text), find_asset_id(meta_path.removesuffix(META_EXTENSION))
    return meta is not None and asset_id is not None and is_extracted_source(asset_id, meta[0])


def _make_name_words(table: Mapping[str, object]) -> tuple[set[str], set[str]]:
    """이름 표의 (나누는 데 쓰는 낱말, 그대로 낱말인 것). `_scopedWords` 는 뒤에만 넣는다 — 빠지면 `footprint` 를 `foot` + `print` 로 붙여 썼다고 보고,
    나누는 낱말에 넣으면 한 낱말인 지금 이름까지 새로 걸린다."""
    set_word = {word for key, list_word in table["_words"].items() if key != "_comment" for word in list_word}
    return set_word, set_word | {word for word in table["_scopedWords"] if word != "_comment"}


class SnakeCasePart(RulePart):
    """파일 · 폴더 이름의 낱말 나누기 — 경로만 본다. 기준선 없이 바로 막는다."""

    key = "snakeCase"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        list_path = [path for path in scope.select((CONTENT_FOLDER,)) if path.endswith(META_EXTENSION)]
        if not list_path:
            return []
        set_word, set_known = _make_name_words(read_table(self.root, NAMING_WORDS_FILE))
        set_single = {word for key, list_word in read_table(self.root, CONTENT_FOLDERS_FILE)["_singleWords"].items() if key != "_comment" for word in list_word}
        joined = _make_joined_pattern(set_word)
        map_token = {path: list_token for path in list_path if (list_token := _find_joined_words(path, set_known | set_single, joined))}
        map_text = read_staged_texts(self.root, list(map_token))
        return [Problem(f"이름의 '{token}' 은 붙여 쓴 낱말이다 — `move-asset` 으로 낱말을 `_` 로 나눈다(한 낱말이면 {CONTENT_FOLDERS_FILE} 의 _singleWords)", path.removesuffix(META_EXTENSION))
                for path, list_token in map_token.items() if not _is_extracted_image(path, map_text[path]) for token in list_token]

    def self_check(self) -> None:
        set_word = {"common", "tree", "hub", "match", "ability", "gate", "data", "break", "point"}
        assert _make_name_words({"_words": {"a": ["foot", "print"]}, "_scopedWords": {"_comment": "", "footprint": {}}}) == ({"foot", "print"}, {"foot", "print", "footprint"})
        joined = _make_joined_pattern(set_word)
        map_expected = {"Content/common/raw/models/commontree_1.gltf.meta": ["commontree"], "Content/game/hub/resource/hubmatch/abilitygate3d.scene.xml.meta": ["hubmatch", "abilitygate3d"],
                        "Content/common/raw/models/common_tree_1.gltf.meta": [], "Content/game/hub/resource/definitions/a.datagate.xml.meta": [], "Content/common/resource/models/commontree_1/commontree_1.prefab.xml": [],
                        "Content/engine/resource/settings/hubmatch.xml.meta": ["hubmatch"], "Content/game/hub/resource/definitions/breakpoint.xml.meta": []}
        found = {path: _find_joined_words(path, set_word | {"breakpoint"}, joined) for path in map_expected}
        assert found == map_expected, found
        image_meta = "Content/common/raw/textures/a/hairback.png" + META_EXTENSION
        image_id = find_asset_id(image_meta.removesuffix(META_EXTENSION)) or ""
        assert _is_extracted_image(image_meta, make_meta_text(image_id, make_output_guid("", image_id)))
        assert not _is_extracted_image(image_meta, make_meta_text(image_id, create_guid()))


GUID_TOKEN = re.compile(r"(?<![0-9a-fA-F])[0-9a-f]{32}(?![0-9a-fA-F])")


def _find_layer_problem(source: AssetIDParts, target: AssetIDParts, table: Mapping[str, Any]) -> str | None:
    """도메인 @p source 의 파일이 도메인 @p target 의 에셋을 가리켜도 되는지(안 되면 까닭). 방향은 @p table(`_layerReferences`)이 도메인마다 적는다."""
    if target.category == SOURCE:
        return None
    if source.category == AUTHORED and target.category == DEVELOPMENT:
        return f"{source.domain} 은 개발 전용 {target.domain} 을 가리키지 않는다 — 배포 콘텐츠에 없다"
    list_lower = table["_development" if source.category == DEVELOPMENT else "_authored"][source.layer.split("/", 1)[0]]
    if target.layer == source.layer or target.layer.split("/", 1)[0] in list_lower:
        return None
    return f"{source.domain} 은 {target.domain} 을 가리키지 않는다(자기와 {' · '.join(list_lower) or '없음'} 만) — 가리키는 쪽을 높은 도메인으로 옮기거나 가리키는 것을 {source.domain} 로 옮긴다"


class LayerPart(RulePart):
    """층 사이 참조 방향 — 경로 참조와 GUID 참조를 모두 본다(`ContentFolders.json` 의 `_layerReferences`). 위반은 기준선 없이 바로 막는다."""

    key = "layers"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        if not scope.whole_repo:
            return []   # shortcut: 참조를 GUID 로 풀려면 저장소 전체 지도가 필요해 커밋 훅(스테이지 범위)에서는 건너뛴다. 묶음 검증의 `lint --all` 이 본다.
        if find_field_table(self.root) is None:
            return [Problem(f"층 사이 참조 검사를 건너뜀: {MISSING_TABLE_MESSAGE}", severity=Severity.WARNING)]
        config = load_config(self.root)
        rules = load_rules(self.root)
        list_index = list(get_index_keys(self.root))
        list_referrer = [path for path in list_referrers(list_index, config, open_index_outputs(self.root, rules).summary, rules) if LAYOUT.is_asset_path(path)]
        map_text = read_staged_texts(self.root, list_referrer)
        map_guid = {guid: asset_id for list_row in open_index_guid_rows(self.root, rules).map_fact.values() for guid, asset_id in list_row}
        table = read_table(self.root, CONTENT_FOLDERS_FILE)["_layerReferences"]
        list_problem: list[Problem] = []
        for path, text in map_text.items():
            asset_id = find_asset_id(path) or path
            source = LAYOUT.split_asset_id(asset_id)
            if source is None:
                continue
            set_target = {reference.path for reference in extract_references(path, text, config) if is_checked_path(reference.path, config)}
            set_target |= {map_guid[token].lower() for token in set(GUID_TOKEN.findall(text)) if token in map_guid}
            set_target.discard(asset_id.lower())
            for target_id in sorted(set_target):
                target = LAYOUT.split_asset_id(target_id)   # 작업 사본 같은 역할 도메인은 층이 아니다
                problem = _find_layer_problem(source, target, table) if target is not None else None
                if problem:
                    list_problem.append(Problem(f"{target_id} — {problem}", path))
        return list_problem

    def self_check(self) -> None:
        table = read_table(self.root, CONTENT_FOLDERS_FILE)["_layerReferences"]
        set_name = {domain.name for domain in LAYOUT.domains} | {LAYOUT.dlc_folder}
        for section in ("_authored", "_development"):
            assert set(table[section]) == set_name and all(set(list_lower) <= set_name for list_lower in table[section].values()), section

        def find_problem(source: str, target: str) -> str | None:
            source_parts, target_parts = LAYOUT.split_asset_id(source), LAYOUT.split_asset_id(target)
            assert source_parts is not None and target_parts is not None, (source, target)
            return _find_layer_problem(source_parts, target_parts, table)

        for source, target in (("game", "engine"), ("game", "common"), ("game", "game"), ("common", "common"), ("editor", "common"), ("dev/game", "game"), ("dev/game", "dev/editor"),
                               ("dev/engine", "dev/engine"), ("dev/engine", "engine"), ("dlc/a", "game"), ("dlc/a", "dlc/a")):
            assert find_problem(source, target) is None, (source, target)
        for source, target in (("engine", "common"), ("common", "game"), ("engine", "game"), ("editor", "game"), ("common", "editor"), ("game", "editor"), ("game", "dev/game"), ("engine", "dev/engine"),
                               ("dev/engine", "common"), ("dev/engine", "dev/game"), ("dev/common", "game"), ("game", "dlc/a"), ("dlc/a", "dlc/b")):
            assert find_problem(source, target) is not None, (source, target)




def _find_repeated_cooked_rows(map_root: Mapping[str, list[str]], table_text: str) -> list[Problem]:
    set_cooked = set(re.findall(r'<Cooked root="(\w+)"', table_text))
    return [Problem(f"`<Cooked root=\"{root}\"/>` 줄을 지운다 — {path} 의 kXMLRootName 선언을 configure 가 쿠킹 루트로 굽는다(다시 적으면 겹친 줄이라 표가 읽히지 않는다)", FILE_CATALOG_REFERENCE_TABLE)
            for path, list_root in map_root.items() for root in list_root if root in set_cooked]


class CookedRootPart(RulePart):
    """`XMLCatalog` 프레임의 루트를 쿠킹 줄로 다시 적었는가. 프레임 루트는 선언(`kXMLRootName`)을 configure 가 엔진에 굽고(`generators/cmake_tables.py`), 표에 겹쳐 적은 줄은
    실행해야(표 읽기 오류) 드러난다. shortcut: 헤더의 선언만 본다(.cpp 안에 선언한 프레임은 지금 없다). 생기면 `suffixes` 에 더한다."""

    key = "cookedRoot"
    roots = (SOURCE_ROOT,)
    suffixes = (".h",)

    def inspect(self, file: SourceFile) -> list[str]:
        return read_xml_catalog_roots(file.text) or []   # 읽지 못한 선언은 configure 가 멈춘다

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        return _find_repeated_cooked_rows(found, read_text(self.root / FILE_CATALOG_REFERENCE_TABLE) or "") if found else []

    def self_check(self) -> None:
        assert len(_find_repeated_cooked_rows({"a.h": ["A", "B"]}, '<Cooked root="A"/><Cooked root="Chart"/>')) == 1
        assert read_xml_catalog_roots('    static constexpr const utf8* kXMLRootName = "A";\n * static constexpr const utf8* kXMLRootName = "Doc";\n') == ["A"]
        assert read_xml_catalog_roots("    static constexpr const utf8* kXMLRootName = kOther;\n") is None


class StructurePart(RulePart):
    """형식 폴더 안의 모양 — 이름은 `ContentFolders.json` 의 `_layout` 표에서 온다. 기준선 없이 바로 막는다."""

    key = "structure"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        if not scope.touches((CONTENT_FOLDER,)) and not scope.whole_repo:
            return []
        map_key = get_index_keys(self.root)
        list_path = [path for path in map_key if path.startswith(f"{CONTENT_FOLDER}/") and path.endswith((MINIGAMES_SUFFIX, SCENE_META_SUFFIX))]
        list_layout = list_content_layouts(self.root)
        facts = open_facts(self.root, "assets-minigame-folders", [__file__, str(self.root / CONTENT_FOLDERS_FILE)], list_path, lambda path, text: _list_map_tokens(path, text, list_layout),
                           map_key=map_key, read_texts=lambda list_stale: dict(read_staged_texts(self.root, list_stale)), contribute=lambda _, list_token: list_token)

        def find_problems() -> list[Problem]:
            table = read_table(self.root, CONTENT_FOLDERS_FILE)
            # 묶음은 게임마다 따로다. 공용 도메인의 문제는 게임 수만큼 나오므로 한 번씩만 남긴다.
            return list(dict.fromkeys(problem for layout in list_layout
                                      for problem in _find_structure_problems(map_key.keys(), _collect_minigame_folders(facts.summary.keys(), layout), table, layout)))

        return self.remember(scope, (get_index_digest(self.root), facts.digest, repr(list_layout)), find_problems)

    def self_check(self) -> None:
        table = {"_formatFolders": {".scene.xml": "maps", ".scenario.xml": "automation"}, DEFAULT_FORMAT_FOLDER_KEY: "definitions", "_folders": {"sounds": ""}, "_importFolders": {"textures": "", "models": ""},
                 "_layout": {"_mixedFolders": {"automation": ""}, "_packFolders": ["sounds"], "_vendors": ["kenney"], "_testFolders": ["test"], "_retiredFolders": {"imported": "모델마다 둔다"}, "_topics": ["rendering"], "_gameFolders": {"vfx_sheets": ""},
                             "_scenarioGroups": {"engine": "", "testbed": ""}}}
        resource, dev = "Content/game/hub/resource/", "Content/game/hub/dev/"
        automation = f"{dev}{AUTOMATION_FOLDER}/"
        farm, stray = "0" * 31 + "1", "0" * 31 + "2"
        definitions = f'<Minigames>\n  <!-- <Minigame name="old" map="guid:{stray}"/> -->\n  <Minigame name="farm" map="guid:{farm}"/>\n</Minigames>\n'
        map_text = {resource + "definitions/hub/hub.minigames.xml": definitions}
        for bundle, guid in (("farm", farm), ("stray", stray)):
            map_text[f"{resource}maps/{bundle}/{bundle}{SCENE_META_SUFFIX}"] = make_meta_text(f"{bundle}.scene.xml", guid)
        other = load_content_layout(self.root, "Other")
        other_meta = f"Content/{other.game.folder}/resource/maps/annex/annex{SCENE_META_SUFFIX}"
        map_text[other_meta] = make_meta_text("annex.scene.xml", stray)
        set_token = {token for path, text in map_text.items() for token in _list_map_tokens(path, text, (LAYOUT, other))}
        set_bundle = _collect_minigame_folders(set_token, LAYOUT)
        assert set_bundle == {"farm"}, set_bundle   # 정의가 가리키지 않는 맵의 폴더는 묶음이 아니다
        assert _collect_minigame_folders(set_token | {stray}, LAYOUT) == {"farm", "stray"} and _collect_minigame_folders(set_token | {stray}, other) == {"annex"}   # 묶음은 그 게임 것만
        assert _list_map_tokens(other_meta, map_text[other_meta], (LAYOUT,)) == []   # 목록에 없는 게임의 맵

        def find_structure_problems(*list_path: str) -> list[Problem]:
            return _find_structure_problems({name for path in list_path for name in (path, path + META_EXTENSION)}, set_bundle, table, LAYOUT)

        raw, dlc, dlc_raw = "Content/game/hub/raw/", f"Content/{LAYOUT.dlc_parent}/winter/", f"Content/{LAYOUT.dlc_parent}/winter/raw/"
        list_pass = [resource + "maps/farm/farm.scene.xml", resource + "textures/farm/a.png", resource + "textures/vfx_sheets/a.png", dev + "maps/rendering/a.scene.xml", automation + "farm/a.scenario.xml", automation + "rendering/a.scenario.xml",
                     automation + "testbed/load/a.scenario.xml", "Content/common/resource/sounds/kenney/ui/a.ogg", raw + "models/farm/kenney/city/a.glb", raw + "dev/textures/anything/a.png",
                     dlc + "resource/maps/farm/b.scene.xml", dlc + "resource/textures/winter/a.png", dlc_raw + "textures/winter/a.png", dlc + "dev/automation/farm/a.scenario.xml"]
        assert find_structure_problems(*list_pass) == [], find_structure_problems(*list_pass)
        for path in (raw + "textures/stray/a.png", dlc + "resource/textures/stray/a.png", dlc_raw + "models/summer/a.glb"):   # 원본 · DLC 뿌리도 본편과 같은 묶음 이름을 쓴다
            assert len(find_structure_problems(path)) == 1, (path, find_structure_problems(path))
        assert len(find_structure_problems(resource + "maps/farm/farm.scene.xml", resource + "maps/farm/deep/b.scene.xml")) == 1   # 파일과 하위 폴더가 섞였다
        for path in (resource + "textures/farm/maps/a.png",                   # 형식 폴더 이름의 하위 폴더
                     "Content/common/raw/textures/kenney_ui/a.png",           # <배포처>_<팩>
                     "Content/common/resource/sounds/kenney/a.ogg",           # 팩 폴더가 없는 소리
                     "Content/common/resource/textures/test/a.png",           # 배포 도메인의 시험 자료
                     resource + "textures/stray/a.png",                       # 묶음도 표의 이름도 아닌 폴더
                     resource + "maps/stray/stray.scene.xml",                 # 정의 없는 maps 폴더
                     dev + "maps/stray/a.scene.xml", dev + "maps/rendering/deep/a.scene.xml", automation + "stray/a.scenario.xml", automation + "testbed/a.scenario.xml"):
            assert len(find_structure_problems(path)) == 1, (path, find_structure_problems(path))
        assert len(_find_structure_problems({resource + "materials/imported/a.material"}, set_bundle, table, LAYOUT)) == 1   # 없앤 폴더 — 곁 `.meta` 없는 산출물도 막는다


def _is_game_layer(parts: AssetIDParts, game_layout: ContentLayout) -> bool:
    """게임 폴더 안의 도메인(게임과 그 DLC)인가 — 미니게임 묶음 이름을 쓰는 뿌리다."""
    return parts.layer.split("/", 1)[0] in (game_layout.game.name, game_layout.dlc_folder)


def _list_map_tokens(path: str, text: str, list_layout: tuple[ContentLayout, ...]) -> list[str]:
    """묶음 판정의 색인 토큰 — 정의(`*.minigames.xml`)는 `map` 의 GUID 마다 `<GUID>`, 게임 · DLC 의 배포 맵의 `.meta` 는 `<GUID> <게임 폴더> <maps/ 의 폴더>`."""
    if path.endswith(MINIGAMES_SUFFIX):
        return re.findall(r'<Minigame\b[^>]*\smap="guid:([0-9a-f]{32})"', re.sub(r"<!--.*?-->", "", text, flags=re.S))
    found = find_layout_of(path, list_layout)
    parts = found[0].split_asset_id(found[1]) if found is not None else None
    if found is None or parts is None or parts.category != AUTHORED or not _is_game_layer(parts, found[0]) or (meta := parse_meta(text)) is None:
        return []   # 깨진 .meta 는 정체성 검사가 알린다
    rest = parts.relative.split("/")
    return [f"{meta[0]} {found[0].game.folder} {rest[1]}"] if rest[0] == MAP_FOLDER and len(rest) > 2 else []


def _collect_minigame_folders(set_token: AbstractSet[str], game_layout: ContentLayout) -> set[str]:
    """게임 @p game_layout 의 미니게임 묶음 이름 — 정의의 `map` 이 가리키는 그 게임 · DLC 의 배포 맵의 `maps/<폴더>`(`_list_map_tokens` 의 토큰에서)."""
    return {row[2] for row in (token.split(" ") for token in set_token) if len(row) == 3 and row[1] == game_layout.game.folder and row[0] in set_token}


def _find_structure_problems(set_index: AbstractSet[str], set_minigame_folder: AbstractSet[str], table: Mapping[str, Any], game_layout: ContentLayout) -> list[Problem]:
    """
    게임 @p game_layout 과 공용 도메인에서, 정체성을 가진 콘텐츠 파일(곁 `.meta` 가 있는 것 — 임포트 산출물은 원본을 따른다)의 폴더 모양 문제들.
    게임 · DLC 의 배포 · 원본 뿌리는 형식 폴더 아래 같은 묶음 이름을 쓴다(DLC 는 자기 이름의 묶음도).
    """
    layout = table["_layout"]
    set_format = _collect_format_folders(table)
    list_entry = [(path, parts, parts.relative.split("/")) for path in set_index
                  if not path.endswith(META_EXTENSION) and path.startswith(f"{CONTENT_FOLDER}/") and path + META_EXTENSION in set_index
                  and (asset_id := game_layout.find_asset_id(path)) is not None and (parts := game_layout.split_asset_id(asset_id)) is not None]
    set_bundle = set_minigame_folder | layout["_gameFolders"].keys()
    retired: Mapping[str, str] = layout["_retiredFolders"]   # 산출물 폴더도 막으려고 곁 `.meta` 를 묻지 않는다
    list_problem = [Problem(f"'{name}' 폴더는 없앴다 — {retired[name]}", path) for path in sorted(set_index)
                    if path.startswith(f"{CONTENT_FOLDER}/") and (name := next((name for name in path.split("/")[:-1] if name in retired), None)) is not None]
    map_file: dict[str, str] = {}   # 폴더 → 그 폴더 바로 아래의 파일 하나
    set_parent: set[str] = set()    # 하위 폴더가 있는 폴더

    for path, parts, rest in sorted(list_entry, key=lambda entry: entry[0]):
        if len(rest) < 2 or rest[0] == "layers":
            continue   # 도메인 뿌리 파일, 덮는 경로를 흉내 내는 층
        folder, list_middle = rest[0], rest[1:-1]
        if folder not in layout["_mixedFolders"]:
            root = path[:-len("/".join(rest[1:])) - 1]
            for end in range(len(list_middle)):
                set_parent.add("/".join([root, *list_middle[:end]]))
            map_file.setdefault("/".join([root, *list_middle]), path)
        list_reason = []
        if folder != AUTOMATION_FOLDER and (name := next((name for name in list_middle if name in set_format), None)) is not None:
            list_reason.append(f"하위 폴더 '{name}' 가 형식 폴더 이름과 겹친다 — 무엇을 담는지로 이름을 바꾼다")
        if (name := next((name for name in list_middle if name.startswith(tuple(f"{vendor}_" for vendor in layout["_vendors"]))), None)) is not None:
            list_reason.append(f"'{name}' 는 `<배포처>/<팩>` 두 단으로 나눈다")
        if folder in layout["_packFolders"] and parts.domain == "common" and len(list_middle) < 2:
            list_reason.append(f"{folder}/ 아래는 `<배포처>/<팩>/` 두 단이다")
        if parts.category == AUTHORED and (name := next((name for name in list_middle if name in layout["_testFolders"]), None)) is not None:
            list_reason.append(f"배포 도메인에 시험 자료 폴더 '{name}' 를 두지 않는다 — {LAYOUT.development_domain}/<도메인>/ 으로 옮긴다")
        is_shipped_root = parts.category == AUTHORED or (parts.category == SOURCE and not parts.is_development)   # 개발 전용과 그 원본은 주제 · 기능 폴더를 쓴다
        if is_shipped_root and _is_game_layer(parts, game_layout) and list_middle and list_middle[0] not in set_bundle and list_middle[0] != parts.layer.partition("/")[2]:
            list_reason.append(f"'{list_middle[0]}' 는 미니게임 묶음(*.minigames.xml 의 맵이 든 maps/ 폴더)이 아니다 — 여럿이 쓰는 묶음이면 {CONTENT_FOLDERS_FILE} 의 _layout._gameFolders 에 적는다"
                               "(DLC 는 자기 이름의 폴더도 쓴다)")
        if parts.category == DEVELOPMENT and folder == MAP_FOLDER and (len(list_middle) != 1 or list_middle[0] not in layout["_topics"]):
            list_reason.append(f"개발 전용 맵은 `maps/<주제>/` 바로 아래에 둔다(주제: {' · '.join(layout['_topics'])})")
        if folder == AUTOMATION_FOLDER and path.endswith(".scenario.xml"):
            group = list_middle[0] if list_middle else ""
            if group == "testbed" and len(list_middle) < 2:
                list_reason.append(f"{AUTOMATION_FOLDER}/testbed/ 에는 실행 방식의 하위 폴더만 둔다 — 시나리오는 그 미니게임 묶음이나 주제 폴더로 옮긴다")
            elif group not in set_bundle and group not in layout["_topics"] and group not in layout["_scenarioGroups"]:
                list_reason.append(f"시나리오 폴더 '{group}' 가 미니게임 묶음도 주제(_layout._topics)도 아니다")
        list_problem += [Problem(reason, path) for reason in list_reason]
    return list_problem + [Problem(f"{folder}/ 에 파일과 하위 폴더가 섞여 있다 — 파일을 주제 하위 폴더로 옮긴다", map_file[folder]) for folder in sorted(set_parent & map_file.keys())]


class PackManifestPart(RulePart):
    """팩 매니페스트의 `<Data>` 줄 — 차례(owner 없는 줄이 먼저, owner · GUID 순)와, 같은 (종류, owner)를 두 번 적지 않았는가(종류는 가리키는 파일의 접미사)."""

    key = "packManifest"
    roots = (f"{CONTENT_FOLDER}/",)
    suffixes = (MANIFEST_SUFFIX,)

    def inspect(self, file: SourceFile) -> dict[str, Any]:
        return {"sorted": sort_data_lines(file.text) == file.text, "rows": [(row.get("owner", ""), row.get("type", ""), row.get("asset", "")) for row in read_data_rows(file.text)]}

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[Problem]:
        list_problem = [Problem("<Data> 줄이 owner(없으면 앞) · GUID 순이 아니다 — `py -3 -m Scripts sort-pack-manifest`", path) for path, fact in found.items() if not fact["sorted"]]
        if not scope.whole_repo:
            return list_problem   # shortcut: GUID 를 파일로 풀려면 저장소 전체 지도가 필요해 커밋 훅에서는 차례만 본다. 묶음 검증의 `lint --all` 이 본다.
        map_guid = {guid: asset_id for list_row in open_index_guid_rows(self.root, load_rules(self.root)).map_fact.values() for guid, asset_id in list_row}
        return list_problem + [problem for path, fact in found.items() for problem in _find_repeated_types(path, fact["rows"], map_guid)]

    def self_check(self) -> None:
        text = '<ContentPack>\n  <Depends pack="b"/>\n  <Data owner="a" asset="2"/>\n  <Data owner="a" asset="1"/>\n  <Data type="y" folder="d"/>\n  <Data asset="3"/>\n</ContentPack>\n'
        assert sort_data_lines(text) == '<ContentPack>\n  <Depends pack="b"/>\n  <Data asset="3"/>\n  <Data type="y" folder="d"/>\n  <Data owner="a" asset="1"/>\n  <Data owner="a" asset="2"/>\n</ContentPack>\n'
        map_guid = {"1": "game/definitions/a/a.monsters.xml", "2": "game/definitions/b/b.monsters.xml", "3": "game/definitions/flags.xml"}
        assert _find_repeated_types("p", [("", "", "1"), ("b", "", "2"), ("", "", "3"), ("", "appearance", "")], map_guid) == []
        assert len(_find_repeated_types("p", [("a", "", "1"), ("a", "", "2")], map_guid)) == 1
        assert len(_find_repeated_types("p", [("", "", "3"), ("", "flags", "")], map_guid)) == 1


def _find_repeated_types(path: str, list_row: Iterable[tuple[str, str, str]], map_guid: Mapping[str, str]) -> list[Problem]:
    """같은 (owner, 종류)를 적은 둘째 줄부터. 종류는 가리키는 파일의 접미사(`a.monsters.xml` → `monsters`), 폴더 줄은 적은 `type` 다. 끊어진 GUID 는 다른 검사가 본다."""
    list_problem: list[Problem] = []
    map_first: dict[tuple[str, str], str] = {}
    for owner, folder_type, guid in list_row:
        name = map_guid.get(guid, "").rsplit("/", 1)[-1]
        category = name.split(".")[-2] if name else folder_type
        if not category:
            continue
        if (owner, category) in map_first:
            list_problem.append(Problem(f"종류 '{category}'(owner '{owner}')를 두 줄이 적는다({map_first[owner, category]} · {name or '폴더 줄'}) — 어느 것인지 정할 수 없다, 하나만 남긴다", path))
        map_first.setdefault((owner, category), name or "폴더 줄")
    return list_problem


PREFAB_SUFFIX = ".prefab.xml"
PREFAB_META_SUFFIX = PREFAB_SUFFIX + META_EXTENSION
SCENE_SUFFIX = SCENE_META_SUFFIX[:-len(META_EXTENSION)]
GUID_REFERENCE_PREFIX = "guid:"
COMPONENT_KEY_SHAPE = re.compile(r"#[0-9a-f]{16}")   # C++ `ComponentStableKey::formatKey`
HANDLE_SHAPE = re.compile(r"(\d+):(#[0-9a-f]{16})")   # 컴포넌트 핸들 칸의 파일 꼴 — `<대상 오브젝트의 파일 id(0 은 자기 오브젝트)>:<키>`(C++ `ReferenceWriter::writeComponent`)
VARIANT_DEPTH_LIMIT = 16                             # 변형 사슬이 돌면 멈춘다(엔진은 `findInheritanceMaxDepth` 로 로드를 거절한다)
# 원소 · 속성 이름 — C++ `SceneDocument`(node · id · name · prefab · scene) · `PrefabAsset`(Prefab · GameObject · PrefabInstance · localID · `_base`) · `DataInheritance`(`_op`) · `PrefabOverrides`(나머지).
NODE_LIST_TAG, NODE_TAG, PREFAB_TAG, OBJECT_TAG, NESTED_TAG, OVERRIDES_TAG = "gameObjects", "node", "Prefab", "GameObject", "PrefabInstance", "PrefabOverrides"
OVERRIDE_TAG, REMOVE_TAG, ADD_TAG, PART_TAG = "Override", "Remove", "Add", "Part"
_ObjectField, _ComponentField, _SceneField = ScriptMember.GameObject, ScriptMember.Component, ScriptMember.SceneComponent


def _format_component_key(local_id: int) -> str:
    return f"#{local_id:016x}"


def _read_local_id(component: ElementTree.Element) -> int | None:
    """적힌 지역 id. 없거나 0 이면 None — 엔진이 이름 · 순번의 해시로 정해 글만으로는 모른다."""
    text = component.get(_ComponentField._localID, "")
    return int(text) if text.isdigit() and int(text) != 0 else None


def _read_key_references(component: ElementTree.Element) -> list[list[str]]:
    """컴포넌트가 다른 컴포넌트를 키로 가리키는 자리마다 [대상 오브젝트(자기 오브젝트면 빈 글, 아니면 `id:<파일 id>` — id 가 없으면 `name:<이름>`), 키, 칸 이름].
    부착은 엔진도 id 가 있으면 id 로만, 없으면 저장된 이름으로 찾는다(`ObjectStateBatch::findAttachOwner`). 핸들은 어느 깊이의 칸 · 원소 글이든 꼴로 알아본다."""
    list_reference = []
    key = component.get(_SceneField._attachComponent, "")
    if COMPONENT_KEY_SHAPE.fullmatch(key) is not None:
        owner_id, owner_name = component.get(_SceneField._attachOwnerID, "0"), component.get(_SceneField._attachOwner, "None")
        owner = f"id:{owner_id}" if owner_id not in ("", "0") else "" if owner_name in ("", "None") else f"name:{owner_name}"
        list_reference.append([owner, key, _SceneField._attachComponent])
    for element in component.iter():
        for field_name, value in (*element.attrib.items(), (element.tag, element.text or "")):
            match = HANDLE_SHAPE.fullmatch(value.strip())
            if match is not None:
                list_reference.append(["" if match[1] == "0" else f"id:{match[1]}", match[2], field_name])
    return list_reference


def _read_override_keys(overrides: Iterable[ElementTree.Element]) -> list[list[str]]:
    """덮어쓰기 항목이 가리키는 컴포넌트 [항목 종류, 키]."""
    list_key = [[entry.tag, entry.get("after" if entry.tag == ADD_TAG else "key", "")] for entry in overrides if entry.tag in (OVERRIDE_TAG, REMOVE_TAG, ADD_TAG)]
    return [row for row in list_key if row[1]]


def _read_added_components(overrides: Iterable[ElementTree.Element]) -> list[ElementTree.Element]:
    """`<Add>` 가 더하는 컴포넌트 원소들."""
    return [component for entry in overrides if entry.tag == ADD_TAG for component in entry]


def _read_part_overrides(overrides: Iterable[ElementTree.Element]) -> list[dict[str, Any]]:
    """부품 덮어쓰기(`<Part>`)마다 경로 · 가리키는 키 · 더한 컴포넌트의 id · 그 안의 부품 덮어쓰기(씬 인스턴스 멤버가 프리팹이면 `<Part>` 안에 다시 `<Part>` 가 온다)."""
    parts = []
    for part in overrides:
        if part.tag == PART_TAG:
            inner = list(part.find(OVERRIDES_TAG) or [])
            parts.append({"path": part.get("path", ""), "keys": _read_override_keys(inner), "added": [_read_local_id(component) for component in _read_added_components(inner)],
                          "parts": _read_part_overrides(inner)})
    return parts


def _read_key_unit(label: str, name: str, node_id: str, prefab: str, holder: ElementTree.Element) -> dict[str, Any]:
    """컴포넌트 목록 하나의 주인(씬 오브젝트 · 프리팹 루트 · 중첩 인스턴스) — 전체 상태(`<GameObject>`)의 id 목록과, 프리팹 위에 얹는 덮어쓰기의 키.
    적지 않은 것은 None 이다 — 바탕 씬(`_base`)의 같은 id 노드에서 물려받는다."""
    game_object, overrides = holder.find(OBJECT_TAG), holder.find(OVERRIDES_TAG)
    list_full = None if game_object is None else list(game_object.iterfind(f"{_ObjectField._listComponent}/*"))
    list_entry = None if overrides is None else list(overrides)
    list_added = None if list_entry is None else _read_added_components(list_entry)
    # 가리키는 자리는 칸이 모두 적힌 컴포넌트에서만 읽는다 — `<Override>` 의 컴포넌트는 다른 칸만 적혀 부착의 부모 오브젝트 칸이 빠져 있을 수 있다.
    return {"label": label, "name": name or None, "id": node_id, "prefab": prefab or None, "scene": holder.get("scene") or None, "op": holder.get("_op") or None,
            "nodeKey": holder.get("localID", ""),   # 중첩 인스턴스만 적는다 — 부품 경로(`<Part path>`)의 한 토막
            "ids": None if list_full is None else [_read_local_id(component) for component in list_full],
            "added": None if list_added is None else [_read_local_id(component) for component in list_added],
            "keys": None if list_entry is None else _read_override_keys(list_entry), "parts": None if list_entry is None else _read_part_overrides(list_entry),
            "references": None if list_full is None else [reference for component in list_full for reference in _read_key_references(component)],
            "addedReferences": None if list_added is None else [reference for component in list_added for reference in _read_key_references(component)]}


def _find_repeated_node_ids(parent: ElementTree.Element, label: str) -> list[str]:
    """같은 부모 아래 중첩 프리팹 노드 둘의 같은 `localID` — 부품 키가 겹쳐 엔진이 프리팹을 읽지 않는다(`PrefabAsset.NestedLocalIDDuplicate`)."""
    list_child = parent.findall(NESTED_TAG)
    list_id = [child.get("localID", "") for child in list_child]
    list_problem = [f"{label}: 중첩 프리팹 노드 둘에 같은 localID {local_id} 가 적혀 있다 — 한쪽에 새 id 를 준다(엔진은 이 프리팹을 읽지 않는다)"
                    for local_id in sorted({local_id for local_id in list_id if local_id and list_id.count(local_id) > 1})]
    return list_problem + [problem for child in list_child for problem in _find_repeated_node_ids(child, label)]


def _read_component_key_facts(path: str, text: str) -> dict[str, Any]:
    """파일 하나의 사실 — 씬 · 프리팹 곁 .meta 는 GUID, 씬 · 프리팹은 컴포넌트 목록의 주인들(프리팹은 루트가 첫째)과 파일 안에서 끝나는 문제, 씬은 바탕 씬 참조."""
    if path.endswith(META_EXTENSION):
        meta = parse_meta(text)
        return {"guid": meta[0]} if meta is not None else {}
    try:
        root = ElementTree.fromstring(text)
    except ElementTree.ParseError:
        return {}   # 읽히지 않는 글은 엔진 로드가 알린다
    if root.tag == PREFAB_TAG:
        name = root.get("name", "")
        if root.find(OBJECT_TAG) is None and not root.get("_base"):
            return {}   # 상태도 원형도 없는 프리팹은 엔진 로드가 알린다
        root_unit = _read_key_unit(f"프리팹 '{name}'", "", "", root.get("_base", ""), root)
        list_unit = [_read_key_unit(f"중첩 인스턴스 '{nested.get('name', '')}'", "", "", nested.get("prefab", ""), nested) for nested in root.iter(NESTED_TAG)]
        return {"units": [root_unit] + list_unit, "problems": _find_repeated_node_ids(root, f"프리팹 '{name}'")}
    list_unit = [_read_key_unit(f"오브젝트 '{node.get('name', '')}'(id {node.get('id', '')})", node.get("name", ""), node.get("id", ""), node.get("prefab", ""), node)
                 for node in root.iterfind(f"{NODE_LIST_TAG}/{NODE_TAG}")]
    return {"units": list_unit, "problems": [], "base": root.get("_base", "")}


def _find_component_key_problems(map_fact: Mapping[str, Mapping[str, Any]]) -> list[Problem]:
    """겹친 지역 id 와 끊긴 키. 파일을 건너는 판정(프리팹 · 바탕 씬 · 내부 씬)은 그 파일과 곁 .meta 가 @p map_fact 에 있을 때만 한다(커밋 훅은 바뀐 파일만 준다)."""
    map_asset = {fact["guid"]: path[:-len(META_EXTENSION)] for path, fact in map_fact.items() if "guid" in fact}

    def find_asset(reference: str | None) -> Mapping[str, Any]:
        if not reference or not reference.startswith(GUID_REFERENCE_PREFIX):
            return {}
        return map_fact.get(map_asset.get(reference.removeprefix(GUID_REFERENCE_PREFIX), ""), {})

    def make_unit_key(index: int, unit: Mapping[str, Any]) -> str:
        return unit["id"] or f"?{index}"

    def collect_units(fact: Mapping[str, Any], depth: int = 0) -> dict[str, Mapping[str, Any]] | None:
        """씬의 주인들(열쇠는 노드 id). 바탕 씬이 있으면 엔진의 상속 합치기처럼 같은 id 의 노드가 적은 것만 덮는다. 바탕이 범위에 없으면 None."""
        map_unit: dict[str, Mapping[str, Any]] = {}
        if fact.get("base"):
            base = find_asset(fact["base"])
            inherited_units = collect_units(base, depth + 1) if "units" in base and depth < VARIANT_DEPTH_LIMIT else None
            if inherited_units is None:
                return None
            map_unit = inherited_units
        for index, unit in enumerate(fact.get("units", [])):
            key = make_unit_key(index, unit)
            if unit["op"] == "Remove":
                map_unit.pop(key, None)
                continue
            inherited = {} if unit["op"] == "Replace" else map_unit.get(key, {})
            map_unit[key] = {name: inherited.get(name) if value is None else value for name, value in unit.items()}
        return map_unit

    def is_state_final(unit: Mapping[str, Any]) -> bool:
        """프리팹 · 씬 인스턴스 노드에 전체 상태가 실렸으면 그 상태가 기준이라 덮어쓰기를 얹지 않는다. 프리팹 없는 노드는 상태(바탕 씬의 것) 위에 얹는다(`SceneDocument` 의 상태 덮어쓰기)."""
        return unit["ids"] is not None and bool(unit["prefab"] or unit["scene"])

    def collect_base_keys(unit: Mapping[str, Any], depth: int = 0) -> set[str] | None:
        """덮어쓰기가 얹히는 바탕의 컴포넌트 키 — 상태가 실렸으면 그 상태, 없으면 프리팹. id 가 적히지 않은 컴포넌트가 있거나 원형을 못 찾으면 None(판정하지 않는다)."""
        if unit["ids"] is None:
            return collect_prefab_keys(unit["prefab"], depth + 1)
        return None if None in unit["ids"] else {_format_component_key(local_id) for local_id in unit["ids"]}

    def collect_keys(unit: Mapping[str, Any], depth: int = 0) -> set[str] | None:
        """주인의 컴포넌트 키 집합."""
        base = collect_base_keys(unit, depth)
        if base is None or is_state_final(unit):
            return base
        added = unit["added"] or []
        if None in added:
            return None
        return (base - {key for tag, key in unit["keys"] or [] if tag == REMOVE_TAG}) | {_format_component_key(local_id) for local_id in added}

    def collect_prefab_keys(reference: str | None, depth: int) -> set[str] | None:
        list_unit = find_asset(reference).get("units")
        return collect_keys(list_unit[0], depth) if list_unit and depth < VARIANT_DEPTH_LIMIT else None

    def apply_part_overrides(keys: set[str] | None, parts: Iterable[Mapping[str, Any]] | None, part_path: str) -> set[str] | None:
        """부품의 키 집합 @p keys 에, 경로가 @p part_path 인 덮어쓰기가 지우고 더한 컴포넌트를 반영한 것."""
        for part in parts or []:
            if keys is None or part["path"] != part_path:
                continue
            if None in part["added"]:
                return None
            keys = (keys - {key for tag, key in part["keys"] if tag == REMOVE_TAG}) | {_format_component_key(local_id) for local_id in part["added"]}
        return keys

    def collect_part_keys(reference: str | None, part_path: str, depth: int = 0) -> set[str] | None:
        """프리팹 @p reference 의 인스턴스가 스폰하는 부품(`#<노드 id>/…`)의 컴포넌트 키 — 안쪽 노드 · 변형이 그 부품에 덮어쓴 것까지 얹은 것이다. 없는 부품이면 빈 집합, 프리팹이 범위에 없으면 None."""
        list_unit = find_asset(reference).get("units")
        if not list_unit or depth >= VARIANT_DEPTH_LIMIT:
            return None
        node_key, _, rest = part_path.partition("/")
        nested = next((unit for unit in list_unit[1:] if unit["nodeKey"] == node_key), None)
        if nested is not None and rest:
            keys = apply_part_overrides(collect_part_keys(nested["prefab"], rest, depth + 1), nested["parts"], rest)
        elif nested is not None:
            keys = collect_keys(nested, depth + 1)
        else:
            keys = collect_part_keys(list_unit[0]["prefab"], part_path, depth + 1) if list_unit[0]["prefab"] else set()   # 변형은 원형의 부품을 물려받는다
        return apply_part_overrides(keys, list_unit[0]["parts"], part_path)

    def find_part_problems(parts: Iterable[Mapping[str, Any]] | None, prefab: str | None, inner_parts: Iterable[Mapping[str, Any]] | None = None) -> list[str]:
        """프리팹 @p prefab 의 부품에 얹는 덮어쓰기 가운데 없는 컴포넌트를 가리키는 것들. @p inner_parts 는 그보다 먼저 얹히는 덮어쓰기(내부 씬의 것)다."""
        problems = []
        for part in parts or []:
            keys = apply_part_overrides(collect_part_keys(prefab, part["path"]), inner_parts, part["path"])
            if keys is not None:
                problems += [f"<{PART_TAG} path='{part['path']}'> <{tag}> 가 가리키는 컴포넌트 {key} 가 그 부품에 없다 — 프리팹의 중첩 노드 localID · 컴포넌트 {_ComponentField._localID} 가 바뀌었는지 본다"
                             for tag, key in part["keys"] if key not in keys]
        return problems

    def find_instance_member(unit: Mapping[str, Any], part_path: str) -> Mapping[str, Any] | None:
        """씬 인스턴스의 `<Part path="내부 id/…">` 가 가리키는 내부 씬의 주인. 판정할 수 없으면(내부 씬이 범위에 없음 · 프리팹 부품 경로 `#…`) None, 없는 id 면 빈 것."""
        target = unit
        for segment in part_path.split("/"):
            inner = find_asset(target.get("scene"))
            map_inner = collect_units(inner) if "units" in inner and segment.isdigit() else None
            if map_inner is None:
                return None
            if segment not in map_inner:
                return {}
            target = map_inner[segment]
        return target

    list_problem = []
    for path, fact in map_fact.items():
        list_written_unit = fact.get("units", [])
        list_problem += [Problem(problem, path) for problem in fact.get("problems", [])]
        set_own = {make_unit_key(index, unit) for index, unit in enumerate(list_written_unit)}
        map_unit = collect_units(fact)
        if map_unit is None:
            map_unit = {make_unit_key(index, unit): unit for index, unit in enumerate(list_written_unit)}   # 바탕 씬이 범위에 없다 — 이 파일에 적은 것만
        list_name = [unit["name"] for unit in map_unit.values()]
        map_owner = {f"name:{unit['name']}": key for key, unit in map_unit.items() if unit["name"] and list_name.count(unit["name"]) == 1}   # 같은 이름이 둘이면 엔진은 앞의 것을 고른다 — 가리지 않는다
        map_owner.update({f"id:{unit['id']}": key for key, unit in map_unit.items() if unit["id"]})
        for unit_key, unit in map_unit.items():
            label = unit["label"]
            own = unit_key in set_own
            overlaid = not is_state_final(unit)
            if own:   # 물려받기만 한 노드의 자기 문제는 바탕 파일에서 본다
                base = collect_base_keys(unit) if overlaid and unit["keys"] is not None else None
                prefab_keys = collect_prefab_keys(unit["prefab"], 0) if unit["ids"] is None else None
                list_written = [local_id for local_id in (unit["ids"] or []) + (unit["added"] or [] if overlaid else []) if local_id is not None]
                list_taken = list_written + sorted(int(key[1:], 16) for key in prefab_keys or ())
                for local_id in sorted({local_id for local_id in list_written if list_taken.count(local_id) > 1}):
                    list_problem.append(Problem(f"{label} 의 컴포넌트 둘에 같은 {_ComponentField._localID} {local_id}({_format_component_key(local_id)})가 적혀 있다 — 한쪽에 새 id 를 준다"
                                                "(엔진은 이 오브젝트의 상태를 읽지 않는다)", path))
                if base is not None:
                    list_problem += [Problem(f"{label} 의 <{tag}> 가 가리키는 컴포넌트 {key} 가 바탕(프리팹 · 바탕 씬의 상태)에 없다 — 대상의 {_ComponentField._localID} 가 바뀌었는지 본다(덮어쓴 것이 얹히지 않는다)", path)
                                     for tag, key in unit["keys"] if key not in base]
                if unit["prefab"]:
                    list_problem += [Problem(f"{label} 의 {problem}", path) for problem in find_part_problems(unit["parts"], unit["prefab"])]
                for part in unit["parts"] or [] if unit["scene"] else []:
                    part_path = part["path"]
                    target = find_instance_member(unit, part_path)
                    set_key = None if target is None else collect_keys(target) if target else set()
                    if set_key is not None:
                        list_problem += [Problem(f"{label} 의 <{PART_TAG} path='{part_path}'> <{tag}> 가 가리키는 컴포넌트 {key} 가 내부 씬에 없다 — 내부 씬의 노드 id · {_ComponentField._localID} 가 바뀌었는지 본다", path)
                                         for tag, key in part["keys"] if key not in set_key]
                    if target and target["prefab"]:
                        list_problem += [Problem(f"{label} 의 <{PART_TAG} path='{part_path}'> 안 {problem}", path) for problem in find_part_problems(part["parts"], target["prefab"], target["parts"])]
            for owner, key, field_name in (unit["references"] or []) + (unit["addedReferences"] or [] if overlaid else []):
                target_key = unit_key if not owner else map_owner.get(owner)
                if target_key is None or not (own or target_key in set_own):
                    continue
                set_key = collect_keys(map_unit[target_key])
                if set_key is not None and key not in set_key:
                    list_problem.append(Problem(f"{label} 의 {field_name} 가 가리키는 컴포넌트 {key} 가 {map_unit[target_key]['label']} 에 없다 — 대상의 {_ComponentField._localID} 가 바뀌었는지 본다", path))
    return list_problem


class ComponentKeyPart(RulePart):
    """씬 · 프리팹 글의 컴포넌트 지역 id 가 겹치거나, 부착 키 · 컴포넌트 핸들 · 프리팹 덮어쓰기 키가 없는 컴포넌트를 가리키는가. 엔진은 겹친 id 를 로드 오류로, 끊긴 키를 경고로 알리는데
    그때는 이미 커밋된 뒤다. 프리팹을 건너는 판정은 그 프리팹이 범위에 있을 때만 한다 — 커밋 훅은 바뀐 파일만 주므로 프리팹만 고친 커밋은 묶음 검증의 `lint --all` 이 잡는다.
    shortcut: id 가 적히지 않은 컴포넌트가 있는 오브젝트는 보지 않는다(엔진이 이름 · 순번의 해시로 정한다), 그 자리에서 끊긴 키가 커밋되면 올린다."""

    key = "componentKeys"
    roots = (f"{CONTENT_FOLDER}/",)
    suffixes = (SCENE_SUFFIX, SCENE_META_SUFFIX, PREFAB_SUFFIX, PREFAB_META_SUFFIX)

    def inspect(self, file: SourceFile) -> dict[str, Any]:
        return _read_component_key_facts(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[Problem]:
        return _find_component_key_problems(found)

    def self_check(self) -> None:
        local_id, attach, attach_owner = _ComponentField._localID, _SceneField._attachComponent, _SceneField._attachOwnerID
        guid = "0123456789abcdef0011223344556677"
        prefab = (f'<Prefab name="Lamp"><GameObject><{_ObjectField._listComponent}><A {local_id}="1"/><B {local_id}="2" {attach}="#0000000000000001"/></{_ObjectField._listComponent}></GameObject>'
                  '<PrefabInstance name="L" prefab="x" localID="#0000000000000007"/><PrefabInstance name="R" prefab="x" localID="#0000000000000007"/></Prefab>')
        scene = ('<Scene><gameObjects>'
                 f'<node id="1" name="Twin"><GameObject><{_ObjectField._listComponent}><A {local_id}="5"/><B {local_id}="5"/><C {local_id}="6" {attach}="#0000000000000009" _target="0:#000000000000000a" _other="0:#0000000000000005"/></{_ObjectField._listComponent}></GameObject></node>'
                 f'<node id="2" name="Placed" prefab="guid:{guid}"><PrefabOverrides><Override key="#0000000000000002"><B/></Override><Remove key="#00000000000000ff"/>'
                 f'<Add after="#0000000000000001"><C {local_id}="2"/></Add></PrefabOverrides></node>'
                 f'<node id="3" name="Child"><GameObject><{_ObjectField._listComponent}><A {local_id}="3" {attach_owner}="2" {attach}="#0000000000000003"/>'
                 f'<B {local_id}="4" {attach_owner}="2" {attach}="#0000000000000001"/><C {attach}="#0000000000000004"/></{_ObjectField._listComponent}></GameObject></node>'
                 f'<node id="8" name="Full"><GameObject><{_ObjectField._listComponent}><A {local_id}="8"/></{_ObjectField._listComponent}></GameObject></node>'
                 '</gameObjects></Scene>')
        map_fact = {"p.prefab.xml": _read_component_key_facts("p.prefab.xml", prefab), "p.prefab.xml.meta": _read_component_key_facts("p.prefab.xml.meta", make_meta_text("p.prefab.xml", guid)),
                    "s.scene.xml": _read_component_key_facts("s.scene.xml", scene)}
        list_problem = _find_component_key_problems(map_fact)
        # 중첩 노드 겹침 1 · Twin 의 겹친 id 1 · Twin 의 끊긴 부착 1 · 끊긴 핸들 1 · Placed 의 더한 컴포넌트가 프리팹 id 와 겹침 1 · 없는 것을 지움 1 · Child 가 Placed 에 없는 컴포넌트에 붙음 1.
        # Child 의 셋째 컴포넌트는 id 가 없어 그 오브젝트 안의 부착(#…04)은 가리지 않는다.
        assert len(list_problem) == 7, list_problem
        assert sum(problem.path == "s.scene.xml" for problem in _find_component_key_problems({"s.scene.xml": map_fact["s.scene.xml"]})) == 3   # 프리팹이 범위에 없으면 파일 안에서 끝나는 것만
        # 바탕 씬의 노드에 얹는 덮어쓰기(프리팹 · 상태는 바탕이 안다)와 씬 인스턴스의 `<Part>`. 바탕이 범위에 없으면 판정하지 않는다.
        derived_guid = "f" * 32
        derived = (f'<Scene _base="guid:{derived_guid}"><gameObjects><node id="2"><PrefabOverrides><Override key="#0000000000000001"/><Remove key="#00000000000000ee"/></PrefabOverrides></node>'
                   '<node id="8"><PrefabOverrides><Override key="#0000000000000008"/><Remove key="#00000000000000cc"/></PrefabOverrides></node>'
                   f'<node id="9" name="House" scene="guid:{derived_guid}"><PrefabOverrides><Part path="1"><PrefabOverrides><Override key="#0000000000000005"/><Override key="#00000000000000dd"/>'
                   '</PrefabOverrides></Part><Part path="77"><PrefabOverrides><Remove key="#0000000000000005"/></PrefabOverrides></Part></PrefabOverrides></node></gameObjects></Scene>')
        map_fact["d.scene.xml"] = _read_component_key_facts("d.scene.xml", derived)
        map_fact["s.scene.xml.meta"] = _read_component_key_facts("s.scene.xml.meta", make_meta_text("s.scene.xml", derived_guid))
        list_derived = [problem for problem in _find_component_key_problems(map_fact) if problem.path == "d.scene.xml"]
        # 프리팹에 없는 …ee 를 지움 · 바탕 상태에 없는 …cc 를 지움 · 내부 씬의 1 에 없는 …dd · 내부 씬에 없는 노드 77 · 물려받은 Child 가 다시 쓴 Placed 에 없는 컴포넌트에 붙음.
        assert len(list_derived) == 5, list_derived
        assert not _find_component_key_problems({"d.scene.xml": map_fact["d.scene.xml"]})

        # 프리팹 부품(`<Part path="#…">`) — 중첩 노드 · 두 단 경로 · 변형 · 씬 인스턴스 멤버의 부품.
        def make_part(part_path: str, *entries: str) -> str:
            return f'<Part path="{part_path}"><PrefabOverrides>{"".join(entries)}</PrefabOverrides></Part>'

        def make_override(key: int) -> str:
            return f'<Override key="{_format_component_key(key)}"/>'

        wheel, cart, variant, inner = ("1" * 32, "2" * 32, "3" * 32, "4" * 32)
        state = f'<GameObject><{_ObjectField._listComponent}><A {local_id}="1"/></{_ObjectField._listComponent}></GameObject>'
        first, second = _format_component_key(1), _format_component_key(2)
        texts = {
            "wheel.prefab.xml": (wheel, f'<Prefab name="Wheel">{state}</Prefab>'),
            "cart.prefab.xml": (cart, f'<Prefab name="Cart">{state}<PrefabInstance name="W" prefab="guid:{wheel}" localID="{first}"><PrefabOverrides><Add><B {local_id}="2"/></Add></PrefabOverrides></PrefabInstance></Prefab>'),
            "variant.prefab.xml": (variant, f'<Prefab name="Van" _base="guid:{cart}"><PrefabOverrides>{make_part(first, f"<Remove key={chr(34)}{second}{chr(34)}/>", make_override(3))}</PrefabOverrides>'
                                            f'<PrefabInstance name="C" prefab="guid:{cart}" localID="{second}"/></Prefab>'),
            "inner.scene.xml": (inner, f'<Scene><gameObjects><node id="1" name="Van" prefab="guid:{variant}"/></gameObjects></Scene>')}
        parts = (make_part(first, make_override(1), make_override(2)), make_part(f"{second}/{first}", make_override(2), make_override(4)), make_part(_format_component_key(9), make_override(1)))
        texts["placed.scene.xml"] = ("5" * 32, f'<Scene><gameObjects><node id="1" name="Van" prefab="guid:{variant}"><PrefabOverrides>{"".join(parts)}</PrefabOverrides></node>'
                                               f'<node id="2" name="House" scene="guid:{inner}"><PrefabOverrides>{make_part("1", *parts)}</PrefabOverrides></node></gameObjects></Scene>')
        part_facts = {path: _read_component_key_facts(path, text) for path, (_, text) in texts.items()}
        part_facts.update({path + META_EXTENSION: _read_component_key_facts(path + META_EXTENSION, make_meta_text(path, part_guid)) for path, (part_guid, _) in texts.items()})
        part_problems = _find_component_key_problems(part_facts)
        # 변형이 부품에 없는 3 을 덮어씀 1 · 씬의 두 자리마다 변형이 지운 2 · 두 단 아래 없는 4 · 없는 부품 9 의 1.
        assert sum(problem.path == "variant.prefab.xml" for problem in part_problems) == 1, part_problems
        assert sum(problem.path == "placed.scene.xml" for problem in part_problems) == 6 and len(part_problems) == 7, part_problems
        assert not _find_component_key_problems({"placed.scene.xml": part_facts["placed.scene.xml"]})   # 프리팹이 범위에 없으면 판정하지 않는다


class AssetsRule(LintRule):
    id = "assets"
    group = "참조"
    blocks = "에셋 정체성 결함(곁 .meta · GUID 겹침 · HEAD 경로의 GUID 바뀜 · 대문자 이름) · 끊어진 에셋 경로 · 옮긴 에셋의 옛 id · 곁 .meta 가 있는 에셋을 경로로 적은 참조 · 형식 폴더 · 소유자 층 밖의 Content 자리 · 낱말을 붙여 쓴 이름 · 층을 거슬러 가리키는 참조(engine → common, common → 게임 팩, 선언 없는 팩 → 팩) · 형식 폴더 안의 모양(섞임 · 묶음 · 주제 · 배포처/팩) · 팩 매니페스트의 <Data> 차례와 겹친 종류 · 씬 · 프리팹의 겹친 컴포넌트 지역 id 와 없는 컴포넌트를 가리키는 부착 · 핸들 · 덮어쓰기 키"
    why_not_type = ("정체성은 곁 .meta 의 글이라 형식이 말하지 못하고, 글로 남는 참조(CMake · 명령 줄 · 정체성 없는 폴더 · 작업 사본)가 있는지도 형식이 말하지 못한다"
                    "(고치는 것은 `asset-ids --fix` · `move-asset`). 에셋 자리는 파일 경로라 형식이 말하지 못한다")
    tables = ("Baseline",)
    inputs = ("Config/Dev/AssetIdentity.json", "Config/Dev/AssetReferenceFields.json", CONTENT_FOLDERS_FILE, FILE_CATALOG_REFERENCE_TABLE)
    parts = (IdentityPart, ReferencePart, PlacementPart, SnakeCasePart, LayerPart, CookedRootPart, StructurePart, PackManifestPart, ComponentKeyPart)
    caches_inspect = True   # inspect 하는 갈래는 헤더 글(cookedRoot)과 씬 · 프리팹 글(componentKeys)을 본다. 저장소 전체 실행이 같은 파일을 매번 다시 읽었다
    baseline_comment = ("Content 배치 이전 기준선(assets 의 placement) — ContentFolders.json 규칙 밖에 있는 옛 자리. 옮기면 `py -3 -m Scripts lint assets --ratchet` 으로 줄을 지운다. "
                        "새 줄을 더하지 않는다(새 파일은 규칙 자리에 둔다).")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """배치는 경로만 보므로 `inspect` 결과가 아니라 범위의 경로로 센다."""
        part = next(part for part in self.list_part if isinstance(part, PlacementPart))
        return {path: {PLACEMENT: 1} for path in part.find_problems(scope.select((CONTENT_FOLDER,)))}


# ------------------------------------------------------------------------------
# 만들어 두고 아무 데도 싣지 않은 기능을 잡는다 — 리플렉션 컴포넌트 · 감시 값 · 개발 명령마다 콘텐츠 · 시나리오 · 코드의 참조를 세어 0 이면 위반이다.
# 왜 린트인가. "쓰는 곳이 있다" 는 형식이 말할 수 없다(컴포넌트는 데이터가 이름으로 부른다). 그래서 이 틈만 글로 본다. 근본 원인은 기능을 "코드 + 단위 테스트" 까지만 만들고
# 사용처를 완료 조건에 두지 않은 것이다.
#
# - 컴포넌트: `REFLECT` 가 붙은 `*Component`(테스트 제외). 참조 = `Content` 글 파일의 그 이름, 코드(테스트 제외)의 `addComponent<이름>`, 그 이름을 기반으로 삼은 클래스.
# - 감시 값: `SW_AUTOMATION_*WATCH` 와 반사 메타데이터 `PROPERTY | FUNCTION( Watch = "이름" )`. 참조 = 시나리오의 `watch="이름"`, 등록 줄 밖 코드 · 스크립트의 `"이름"` 글자.
# - 개발 명령: `SW_DEV_*COMMAND` 와 `FUNCTION( DevCommand = "이름" )`. 참조 = 시나리오 `line="…"` 의 낱말, 등록 줄 밖 코드 · 스크립트 글자의 첫 낱말.
#   등록 줄은 `common.cpp_text.find_dev_registrations` 한 곳이 읽는다(설명 글의 `;` · 괄호에 끊기지 않는다). 정의한 파일의 글자는 그 이름의 참조가 아니다 —
#   명령의 답 글(`"cheat.heal healed …"`)이 제 명령을 쓰이는 것으로 만들었다.
# - 자동화 단계: `SW_AUTOMATION_STEP`. 참조 = 시나리오의 태그(`<이름 …>`, 주석 제외), 테스트 코드 글자 안의 태그.
# - 디버그 HUD 섹션 · 분류: `SW_DEBUG_HUD_SECTION | CATEGORY`. 참조 = 시나리오 `line="hud… <이름>"` 의 낱말(`hud.print` · `hud.csv` · `hud <분류> on`).
# - 등록 없는 명령 함수: 명령 모양(`static DevCommandResult f( const vector<string>& )`)의 함수가 그 파일에서 정의 말고 한 번도 불리지 않으면 위반이다 —
#   `*DevCommands.cpp` 를 기능 파일로 합칠 때(165e16647c) `SW_DEV_COMMAND` 줄만 빠져 치트 명령 아홉이 함수만 남았는데, 익명 구조체의 static 멤버는 컴파일러가 경고하지 않는다.
# - 낡은 기대 로그 id(방향이 거꾸로, 참조가 정의를 요구한다): `SW_EXPECT_LOG( "X" )` · 시나리오 `<ExpectLog id="X">` · `<AllowLog id="X">` 의 X 가 정의에 없으면 위반이다 —
#   id 를 바꾸거나 지우면 기대가 조용히 무의미해진다(`docs/agents/Testing.md` 시나리오). 정의 = 테스트 밖 C++ 의 id 모양(`영역.사건`) 글자 리터럴 전부(주석 · `SW_EXPECT_LOG` 인자 제외),
#   테스트(`is_test_path`) 안에서는 `SW_*_ID( "X"` 의 첫 인자. 로그 매크로만 보지 않는 까닭: id 는 `addErrorWithID` · `report` · `parseBoolToken` · `#define SW_LOG_ID_…` 같은 도우미를 거쳐
#   매크로에 닿아(`"" id` 이어 붙이기) 매크로 자리에는 이름만 남는다. 실행 중에 이어 붙인 id 는 리터럴이 없으니 예외 표(`_logIDs`)에 까닭과 함께 둔다.
#
# 예외는 데이터 한 곳(`Scripts/lint/tables/FeatureRefs.json`, 칸마다 이름 → 까닭)에 둔다. 까닭이 비었거나, 이제 참조가 생겼거나, 정의가 사라진 예외도 위반이다 — 표 형식(`lint_rule.ExceptionTable`)이 판정이 묻지 않은 줄을 낡은 예외로 낸다.
#
# `py -3 -m Scripts lint feature-refs [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
RULE_ID = "feature-refs"
SECTIONS = ("_folders", "_components", "_watches", "_devCommands", "_steps", "_hudSections", "_logIDs")
CONTENT_EXTENSIONS = (".xml", ".json")
SCRIPT_EXTENSIONS = (".py", ".cmake", ".sh", ".txt")

CLASS_PATTERN = re.compile(r'^\s*class\s+(?:SW_\w+\s+)?(\w+Component)\b[^;{]*?:\s*(?:public|private|protected)\s+([\w:]+)', re.M)
BASE_PATTERN = re.compile(r'^\s*(?:class|struct)\s+(?:SW_\w+\s+)?\w+\b[^;{(]*?:\s*(?:public|private|protected)\s+(?:\w+::)*(\w+Component)\b', re.M)
ADD_COMPONENT_PATTERN = re.compile(r'addComponent<\s*(?:\w+::)*(\w+Component)\s*>')
COMMAND_RUNNER_PATTERN =re.compile(r'static\s+DevCommandResult\s+(\w+)\(\s*const\s+vector<string>&\s*\w+\s*\)')
HUD_COMMAND_PREFIX = "hud"   # `hud` · `hud.print` · `hud.csv` · `hud.sort` — 뒤 낱말이 섹션 · 분류 이름이다
WORD_PATTERN = re.compile(r'[A-Za-z_]\w*')
LITERAL_PATTERN = re.compile(r'"([A-Za-z][\w.]*)(?:[ "])')
REFLECT_LOOK_BACK_LINES = 6
LOG_ID_SHAPE = re.compile(r'[A-Za-z]\w*(?:\.\w+)+')
LOG_ID_CALL_PATTERN = re.compile(r'\bSW_\w+_ID\(\s*"([^"]*)"')
EXPECT_LOG_PATTERN = re.compile(r'\bSW_EXPECT_LOG\(\s*"([^"]*)"\s*\)')


@dataclass
class Sources:
    """훑을 글 묶음 — 테스트가 파일 없이 넣을 수 있게 내용으로 든다."""

    dict_header: dict[str, str] = field(default_factory=dict)      # 경로 → 글(테스트 밖 C++)
    dict_test_code: dict[str, str] = field(default_factory=dict)    # 경로 → 글(테스트 C++)
    dict_content: dict[str, str] = field(default_factory=dict)     # 경로 → 글(Content 글 파일)
    dict_script: dict[str, str] = field(default_factory=dict)      # 경로 → 글(Scripts · Test/Integration · CMake)


def _classify_path(relative: str) -> str | None:
    """파일이 드는 묶음(`Sources` 의 칸 이름) — 훑지 않는 파일은 None."""
    suffix = os.path.splitext(relative)[1].lower()   # 저장소 파일 모두(약 1.7 만)를 커밋마다 고르므로 Path 를 만들지 않는다
    if suffix in ENGINE_CPP_TABLE_SUFFIXES and is_test_path(relative):
        return "dict_test_code"
    if relative.startswith(CODE_ROOTS) and suffix in ENGINE_CPP_TABLE_SUFFIXES:
        return "dict_header"
    if suffix in CONTENT_EXTENSIONS and LAYOUT.is_asset_path(relative):
        return "dict_content"
    if relative.startswith(("Scripts/", "Test/Integration/")) and suffix in SCRIPT_EXTENSIONS and relative != "Scripts/lint/rules/reference_rules.py":
        return "dict_script"
    return None


def _strip_registrations(text: str, list_registration: list[DevRegistration]) -> str:
    """등록 줄(@p list_registration 의 자리)과 반사 메타데이터를 뺀 글 — 등록 줄 안의 이름 · 사용법 글은 참조가 아니다."""
    list_piece: list[str] = []
    copied = 0
    for registration in list_registration:
        list_piece.append(text[copied:registration.start])
        copied = max(copied, registration.end)
    list_piece.append(text[copied:])
    return REFLECTED_ENTRY.sub("", "".join(list_piece))


def _find_hud_words(list_command_line: list[str]) -> list[str]:
    """시나리오 명령 줄에서 `hud…` 명령 뒤의 낱말 — 섹션 · 분류 이름이 여기 있다(다른 프로세스로 넘기는 줄 `netplay.command clients hud.print x` 도 같다)."""
    list_word: list[str] = []
    for line in list_command_line:
        list_part = line.split()
        hud_index = next((index for index, part in enumerate(list_part) if part.startswith(HUD_COMMAND_PREFIX)), None)
        if hud_index is not None:
            list_word += list_part[hud_index + 1:hud_index + 2]   # 첫 낱말만 — 뒤는 거르개 · 행 이름이다(`hud.print levels objects`)
    return list_word


def _extract_facts(bucket: str, path: str, text: str) -> dict[str, list[str]]:
    """파일 하나의 사실 — 정의(컴포넌트 · 감시 값 · 명령 · 단계 · HUD 섹션), 참조(컴포넌트 이름 · 글자 첫 낱말 · 시나리오 낱말 · 태그), 등록 없는 명령 함수. 색인(`repo_index`)에 둔다."""
    facts: dict[str, list[str]] = {}
    list_registration = find_dev_registrations(text) if bucket != "dict_content" else []
    if bucket == "dict_header":
        if is_reflection_input(path, text):   # 헤더 · .cpp(`<이름>.cpp.gen.inl`) — 생성 단계와 같은 판정
            facts["component"] = [match.group(1) for match in CLASS_PATTERN.finditer(text)
                                  if any("REFLECT(" in line for line in text[:match.start()].splitlines()[-REFLECT_LOOK_BACK_LINES:])]
        if not (path.endswith("AutomationWatchRegistration.h") or path.endswith("AutomationComponentWatch.h")):   # 매크로 정의 자체
            facts["watch"] = [registration.name for registration in list_registration if registration.category == DEV_WATCH] + find_reflected_dev_entries(text, "Watch")
            facts["command"] = [registration.name for registration in list_registration if registration.category == DEV_COMMAND] + find_reflected_dev_entries(text, "DevCommand")
            facts["step"] = [registration.name for registration in list_registration if registration.category == DEV_STEP]
            facts["hud"] = [registration.name for registration in list_registration if registration.category == DEV_HUD]
        facts["componentReference"] = ADD_COMPONENT_PATTERN.findall(text) + BASE_PATTERN.findall(text)
        facts["lostRunner"] = [match.group(1) for match in COMMAND_RUNNER_PATTERN.finditer(text) if len(re.findall(rf"\b{match.group(1)}\b", text)) < 2]
        facts["logID"] = sorted({body for match in CPP_TOKEN.finditer(EXPECT_LOG_PATTERN.sub("", text))
                                 if (body := match.group("body")) is not None and LOG_ID_SHAPE.fullmatch(body)})
    if bucket == "dict_test_code":
        facts["logID"] = LOG_ID_CALL_PATTERN.findall(text)   # 테스트가 스스로 내는 로그만 — 테스트 글자 표는 정의가 아니다
        facts["logReference"] = EXPECT_LOG_PATTERN.findall(text)
        # 테스트가 시나리오 글을 글자로 지어 단계를 돌린다(`"<Fail reason=…/>"` · 원시 문자열) — 글자 안의 태그만 본다(`vector<string>` 은 태그가 아니다).
        facts["stepUse"] = sorted({tag for match in CPP_TOKEN.finditer(text) if match.group(0)[0] in '"R' for tag in find_scenario_uses(match.group(0)).step})
    if bucket in ("dict_header", "dict_test_code", "dict_script"):
        facts["literal"] = sorted(set(LITERAL_PATTERN.findall(_strip_registrations(text, list_registration))))
    if bucket == "dict_content":
        facts["componentReference"] = sorted({word for word in WORD_PATTERN.findall(text) if word.endswith("Component")})
        if path.endswith(".scenario.xml"):
            uses = find_scenario_uses(text)
            facts["scenarioWatch"] = uses.watch
            facts["commandWord"] = [word for line in uses.command_line for word in line.split()]
            facts["hudWord"] = _find_hud_words(uses.command_line)
            facts["stepUse"] = sorted(set(uses.step))
            facts["logReference"] = uses.log_id
    return facts


DEFINE_KEYS = ("component", "watch", "command", "step", "hud", "logReference")   # 짝이 있어야 하는 이름(경로와 함께) — 로그 id 는 참조 쪽이 정의를 요구한다
COLLECT_KEYS = ("componentReference", "literal", "scenarioWatch", "commandWord", "stepUse", "hudWord", "logID")
OWN_LITERAL_KEYS = ("watch", "command")   # 이 정의의 이름과 같은 제 파일의 글자는 참조로 세지 않는다


def _fold_tokens(path: str, facts: dict[str, list[str]]) -> list[str]:
    """파일 하나의 사실을 판정이 쓰는 토큰으로 — 정의(이름 · 경로), 참조 낱말(경로 없이), 등록 없는 명령 함수(경로 · 차례). 요약은 이 토큰의 수다."""
    list_token = [f"D	{key}	{name}	{path}" for key in DEFINE_KEYS for name in facts.get(key, ())]   # 탭으로 가른다 — 이름 · 경로에 탭은 없다
    # 정의한 파일의 글자는 그 이름의 참조가 아니다 — 명령의 답 글이 제 이름으로 시작해도(`"cheat.heal healed …"`) 부르는 곳이 생긴 것이 아니다.
    set_own_name = {name for key in OWN_LITERAL_KEYS for name in facts.get(key, ())}
    for key in COLLECT_KEYS:
        set_name = set(facts.get(key, ()))
        if key == "literal":
            set_name -= set_own_name
        list_token += [f"C	{key}	{name}" for name in sorted(set_name)]
    list_token += [f"L	{path}	{index}	{name}" for index, name in enumerate(facts.get("lostRunner", ()))]
    return list_token


def _evaluate_facts(map_fact: dict[str, dict[str, list[str]]], table: ExceptionTable) -> list[Problem]:
    """저장소 전체 사실(경로 → 사실, 경로 순)로 참조 0 을 가린다 — 자체 검사의 입구. 커밋 훅은 접은 요약(`_evaluate_summary`)을 쓴다."""
    return _evaluate_summary([token for path, facts in sorted(map_fact.items()) for token in _fold_tokens(path, facts)], table)


def _evaluate_summary(list_token: Iterable[str], table: ExceptionTable) -> list[Problem]:
    """요약 토큰으로 참조 0 을 가린다 — 참조는 어느 파일에서 와도 되므로 판정은 늘 전체(의 요약)로 낸다."""
    map_define: dict[str, dict[str, str]] = {key: {} for key in DEFINE_KEYS}
    map_collect: dict[str, set[str]] = {key: set() for key in COLLECT_KEYS}
    list_lost: list[tuple[str, int, str]] = []
    for token in list_token:
        row = token.split("	")
        if row[0] == "D":
            _, key, name, path = row
            map_define[key][name] = max(path, map_define[key].get(name, path))   # 같은 이름은 경로 순으로 뒤 파일이 이긴다
        elif row[0] == "C":
            map_collect[row[1]].add(row[2])
        else:
            list_lost.append((row[1], int(row[2]), row[3]))

    def collect(key: str) -> set[str]:
        return map_collect[key]

    def define(key: str) -> dict[str, str]:
        return map_define[key]

    list_problem: list[Problem] = []
    dict_component = define("component")
    set_component_reference = collect("componentReference")
    for name, path in sorted(dict_component.items()):
        if name in set_component_reference or table.allows("_components", name):
            continue
        folder = next((folder for folder in table.get("_folders") if path.startswith(folder + "/")), None)
        if folder is not None:
            table.mark_used("_folders", folder)
            continue
        list_problem.append(Problem(f"컴포넌트 {name} 를 콘텐츠도 코드도 쓰지 않는다 — 배치하거나 {table.hint('_components')}", path))

    dict_watch = define("watch")
    dict_command = define("command")
    set_literal = collect("literal")
    set_watch_reference = collect("scenarioWatch") | set_literal
    set_command_reference = collect("commandWord") | set_literal
    for name, path in sorted(dict_watch.items()):
        if name not in set_watch_reference and not table.allows("_watches", name):
            list_problem.append(Problem(f"감시 값 {name} 를 아무도 읽지 않는다 — 판정에 쓰거나 지우거나 {table.hint('_watches')}", path))
    for name, path in sorted(dict_command.items()):
        if name not in set_command_reference and not table.allows("_devCommands", name):
            list_problem.append(Problem(f"개발 명령 {name} 를 자동화가 부르지 않는다 — 시나리오로 잇거나 {table.hint('_devCommands')}", path))
    set_step_reference = collect("stepUse")
    for name, path in sorted(define("step").items()):
        if name not in set_step_reference and not table.allows("_steps", name):
            list_problem.append(Problem(f"자동화 단계 {name} 를 쓰는 시나리오 · 테스트가 없다 — 쓰는 시나리오를 두거나 지우거나 {table.hint('_steps')}", path))
    set_hud_reference = collect("hudWord")
    for name, path in sorted(define("hud").items()):
        if name not in set_hud_reference and not table.allows("_hudSections", name):
            list_problem.append(Problem(f"디버그 HUD 섹션 {name} 를 찍는 시나리오가 없다 — `hud.print {name}` 로 잇거나 {table.hint('_hudSections')}", path))
    dict_log_reference = define("logReference")
    set_log_id = collect("logID")
    for name, path in sorted(dict_log_reference.items()):
        if name not in set_log_id and not table.allows("_logIDs", name):
            list_problem.append(Problem(f"기대 로그 id {name} 를 내는 코드가 없다(바꿨거나 지웠다) — 지금 id 로 고치거나 기대를 지우거나 {table.hint('_logIDs')}", path))
    for path, _, name in sorted(list_lost):
        list_problem.append(Problem(f"명령 함수 {name} 를 등록(SW_DEV_COMMAND)도 호출도 하지 않는다 — 등록 줄을 되살리거나 함수를 지운다", path))
    # 참조는 어느 파일에서 와도 되므로 판정은 늘 전체 요약이다. 낡은 줄(이제 참조 · 정의가 생겼거나 이름이 사라진 줄)도 늘 센다.
    return list_problem + table.list_problems(whole_repo=True)


def find_feature_ref_problems(sources: Sources, table: ExceptionTable) -> list[Problem]:
    map_fact = {path: _extract_facts(bucket, path, text) for bucket in ("dict_header", "dict_test_code", "dict_content", "dict_script")
               for path, text in getattr(sources, bucket).items()}
    return _evaluate_facts(map_fact, table)


def make_table(**sections: dict[str, str]) -> ExceptionTable:
    """판정 테스트의 표 — 빠진 칸은 빈 칸이다."""
    return ExceptionTable.make(RULE_ID, **{**{section: {} for section in SECTIONS}, **sections})


class FeatureRefsRule(LintRule):
    id = "feature-refs"
    group = "참조"
    blocks = "참조 0 인 컴포넌트 · 감시 값 · 개발 명령 · 자동화 단계 · 디버그 HUD 섹션, 정의 없는 기대 로그 id, 읽기만 하고 아무도 세우지 않는 게임 플래그"
    why_not_type = "쓰는 곳 · 내는 곳이 있는지는 형식이 말하지 못한다"
    tables = ("",)
    result_inputs = (CONTENT_FOLDERS_FILE,)   # `_classify_path` 가 `LAYOUT` 으로 콘텐츠 에셋을 가린다. 표의 주인은 assets 규칙이라 판에만 넣는다

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """커밋 훅은 훑는 파일이 바뀌었을 때만 돈다(지운 파일 포함 — 참조를 지우면 참조 0 이 생긴다)."""
        if not scope.whole_repo and not any(_classify_path(path) for path in (*scope.list_file, *scope.list_removed)):
            return []
        # 저장소에 있는 파일만 본다(git 이 아는 파일 — 빌드 산출물 · 임포트 산출물을 줍지 않는다). 내용이 바뀐 파일만 다시 읽고(`repo_index`), 판정은 접은 토큰만 읽는다.
        # 훑을 파일은 경로만으로 정해져 파일 목록이 그대로인 커밋은 지난번 목록을 꺼낸다 — 저장소 2 만 2 천 경로를 커밋마다 가리는 데 30 ~ 60 ms 였다(2026-12-28).
        list_path = self.remember(scope, "paths", (get_repo_digest(self.root),), lambda: [path for path in list_repo_files(self.root) if _classify_path(path) is not None])
        facts = open_facts(self.root, "feature-refs", [__file__, cpp_text.__file__, project_constants.__file__, str(LAYOUT.table_path)], list_path,
                           lambda path, text: _extract_facts(_classify_path(path), path, text), errors="ignore", contribute=_fold_tokens)
        # 정의 · 참조 토큰과 예외 표(규칙의 판)가 그대로면 다시 가리지 않는다.
        list_problem = self.remember(scope, "", (facts.digest,), lambda: _evaluate_summary(list(facts.summary), self.load_exceptions(*SECTIONS)))
        if not scope.whole_repo:
            return list_problem
        # 플래그의 세움 · 읽음 짝은 데이터와 선언 전부를 봐야 안다 — 묶음 검증(`lint --all`)에서만 돈다. 세우기만 하는 플래그는 알리기만 한다.
        return list_problem + flag_pairs.find_repo_flag_problems(self.root, list_repo_files(self.root))

    def self_check(self) -> None:
        """규칙 자체의 테스트 — 저장소를 읽지 않는다."""
        sources = Sources()
        sources.dict_header["Source/A/Used.h"] = 'REFLECT( Category = "A" )\nclass SW_API UsedComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Lonely.h"] = 'REFLECT()\nclass SW_API LonelyComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Base.h"] = 'REFLECT()\nclass SW_API BaseThingComponent : public Component\n{\n};\nclass DerivedOne : public BaseThingComponent\n{\n};\n'
        sources.dict_header["Source/A/Plain.h"] = 'class SW_API PlainComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Coded.h"] = 'REFLECT()\nclass CodedComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Spawner.cpp"] = 'void f( GameObject& o ) { o.addComponent<CodedComponent>(); }\n'
        sources.dict_header["Source/A/W.cpp"] = ('SW_AUTOMATION_WATCH( a, "A.Read", "tip", &read );\nSW_AUTOMATION_WALL_WATCH( b,\n "A.Unread", "tip", &read );\n'
                                                'SW_DEV_COMMAND( c, "cmd.used", "cmd.used", "tip", &run );\nSW_DEV_COMMAND( d, "cmd.alone", "cmd.alone <x>",\n "tip", &run );\n'
                                                'SW_DEV_COMMAND( e, "cmd.sent", "cmd.sent", "tip", &run );\n'
                                                # 설명 글의 `;` · 괄호에 등록 줄이 끊기지 않는다(끊기면 정의로 세지 않아 참조 0 이 통과했다). 씬 명령도 명령이다.
                                                'SW_AUTOMATION_WATCH( s, "A.Semicolon", "shown; -1 when closed (see)", &read );\n'
                                                'SW_DEV_COMMAND( sc, "cmd.scene", "cmd.scene", "tip", &run );\n'
                                                # 정의한 파일의 답 글은 제 명령의 참조가 아니다.
                                                'SW_DEV_COMMAND( r, "cmd.reply", "cmd.reply", "tip", &run );\nDevCommandResult reply() { return ok( "cmd.reply done" ); }\n'
                                                'SW_AUTOMATION_STEP( u, "UsedStep", &run, schema, desc, Simulation );\nSW_AUTOMATION_STEP( v, "LonelyStep", &run, schema, desc, Simulation );\n'
                                                'SW_AUTOMATION_STEP( t, "TestedStep", &run, schema, desc, Simulation );\n'
                                                'SW_DEBUG_HUD_SECTION( h, "usedhud", "Used", 0, 0, &draw );\nSW_DEBUG_HUD_CATEGORY( i, "lonelyhud", "Lonely", 0, 0, &draw, nullptr, nullptr );\n')
        sources.dict_header["Source/A/Sender.cpp"] = 'void g() { send( "cmd.sent 1" ); }\n'   # 다른 파일이 보내는 명령은 쓰이는 것이다
        sources.dict_test_code["Test/Unit/A/TestStep.cpp"] = 'void t() { run( "<TestedStep frames=\\"1\\"/>" ); vector<LonelyStep> list; }\n'
        sources.dict_header["Source/A/Cmd.cpp"] = ('struct I { static DevCommandResult runLost( const vector<string>& listArgument ) { return string{}; }\n'
                                                  ' static DevCommandResult runKept( const vector<string>& listArgument ) { return string{}; } };\n'
                                                  'SW_DEV_COMMAND( k, "cmd.kept", "cmd.kept", "tip", &I::runKept );\n')
        # 반사 메타데이터도 정의다. 툴팁 글 안의 괄호에 덩이가 끊기지 않고, 덩이 안의 이름 글자는 참조로 세지 않는다.
        sources.dict_header["Source/A/Reflected.h"] = ('PROPERTY( NoSave, Tooltip = "count (of things)", Watch = "A.Field" )\nuint32 _count;\n'
                                                      'FUNCTION( DevCommand = "cmd.reflected", Tooltip = "t" )\nvoid run();\n'
                                                      'FUNCTION( Watch = "A.Lonely", Tooltip = "t" )\nuint32 get() const;\n')
        sources.dict_content["Content/x.scene.xml"] = "<UsedComponent/>\n"
        sources.dict_content["Content/x.scenario.xml"] = ('<Expect watch="A.Read" equals="1"/>\n<Expect watch="A.Field" equals="1"/>\n'
                                                          '<DevCommand line="netplay.command clients cmd.used 3"/>\n<DevCommand line="cmd.kept"/>\n'
                                                          '<UsedStep frames="1"/>\n<!-- <LonelyStep/> 는 주석이라 쓰는 것이 아니다 -->\n<DevCommand line="hud.print usedhud"/>\n')

        empty = make_table()
        list_problem = find_feature_ref_problems(sources, empty)
        list_expected = ("runLost", "LonelyComponent", "A.Unread", "cmd.alone", "A.Lonely", "cmd.reflected", "A.Semicolon", "cmd.scene", "cmd.reply", "LonelyStep", "lonelyhud")
        assert len(list_problem) == len(list_expected), list_problem
        for expected in list_expected:
            assert any(expected in str(line) for line in list_problem), (expected, list_problem)

        # 예외: 까닭과 함께면 받고, 낡은 줄은 위반이다.
        assert [line for line in find_feature_ref_problems(sources, make_table(_folders={"Source/A": "x"}, _watches={"A.Unread": "x", "A.Lonely": "x", "A.Semicolon": "x"},
                                                                    _devCommands={"cmd.alone": "x", "cmd.reflected": "x", "cmd.scene": "x", "cmd.reply": "x"},
                                                                    _steps={"LonelyStep": "x"}, _hudSections={"lonelyhud": "x"})) if "runLost" not in str(line)] == []
        list_stale = find_feature_ref_problems(sources, make_table(_components={"LonelyComponent": "", "UsedComponent": "x", "GoneComponent": "x"}, _watches={"A.Unread": "x"}, _devCommands={"cmd.alone": "x"}))
        assert sum("까닭이 비었다" in str(line) for line in list_stale) == 1, list_stale
        assert sorted(line.message.split("'")[1] for line in list_stale if "낡은 예외" in str(line)) == ["GoneComponent", "UsedComponent"], list_stale   # 이제 참조가 있다 · 정의가 없다


# ------------------------------------------------------------------------------
# 셰이더(`is_shader_source`, Content · Source)의 모양 — 1 · 2 번 갈래는 같은 셰이더 글(주석 · 전처리 줄을 같은 길이의 공백으로 지운 코드, `common/cpp_text.strip_code`)을 본다.
#
# 1. 겹친 조건 사슬(`branchChains`): `if ( a && b ) { … } else if ( a ) { … }` 처럼 앞 갈래의 `&&` 조건과 같은 항을 뒤 `else if` 가 다시 묻는 사슬.
#    NVIDIA GL(ARB_gl_spirv)은 DXC 가 낸 이 모양의 SPIR-V 를 잘못 컴파일해 a 가 거짓인 점도 a 쪽 갈래를 탔다 — 캐스케이드 상자 밖 바닥이 어두웠고 같은 SPIR-V 의
#    Vulkan 은 맞았다(커밋 46c0d6ad17). 고치는 모양은 겹친 분기다: `if ( a ) { if ( b ) { … } else { … } }`. 조건은 맨 바깥 `&&` 로 나눈 항으로 본다.
# 2. 버린 뒤 미분(`killOrder`): 픽셀 버리기(`clip` · `discard` · `SW_APPEARANCE_CLIP`) 뒤에 미분을 쓰는 읽기(암묵 밉 `Sample` · `SampleBias` · `SampleCmp`, `ddx` · `ddy` ·
#    `fwidth`)가 오는 함수. Vulkan 1.2 타깃의 `clip` 은 OpKill 이라 버린 픽셀이 쿼드 이웃의 미분에서 빠져 이웃의 밉 선택이 틀린다(binding.hlsli 8-1 절).
#    1.3 의 demote 를 요구하지 않으려고 순서로 막는다. 미분 · 버리기를 부르는 함수는 셰이더 전체의 호출 닫힘이라 저장소 전체 색인(바뀐 파일만 다시 뽑는다)으로 판정한다.
#    이름은 `::` 뒤의 마지막 이름으로 본다 — 같은 이름의 정의가 여럿(`#if` 갈래)이면 하나라도 쓰면 쓴다고 본다. 전처리 갈래는 보지 않는다(보수적).
#
# 3. C++ · 셰이더 경계(`includeBoundary`): C++ 와 함께 컴파일하는 셰이더 헤더는 `Content/engine/resource/shaders/shared/` 에만 둔다(언리얼의 Shaders/Shared 와 같은 자리).
#    C++ 는 `"shared/…"` 의 셰이더 헤더만 include 하고, shared 의 파일은 shared 만 include 하며, shared 밖의 `.h` 를 include 하는 셰이더 파일은 바닥 파일(`shader_shared.h`) 하나다.
# 4. 이름 꼴(`names`): 구조체 · 필드 · 함수 · include 가드의 철자(docs/agents/NamingCpp.md "HLSL"). C++ 이름은 린트 `naming-words` 가 보지만 셰이더는 읽지 않는다.
# 5. 바인딩 갈래(`bindingBranch`): 바인딩 방식 · 단계 텍스처 한도의 매크로(`SW_NATIVE_BINDLESS` · `SW_STAGE_TEXTURE_UNIT_LIMIT`)로 가르는 전처리 줄은 `binding/` 과 `common/common.hlsli` 에만 둔다.
#    기능 셰이더가 그 매크로로 갈라 `return 1` 을 적으면 그 백엔드에서 기능이 아무 말 없이 꺼진다(가상 그림자 · 물 잔물결이 DX11 · GL 에서 그랬다). 기능 셰이더는 기능 이름(`SW_SURFACE_READS_*`)을 본다.
#
# 왜 형식이 아니라 린트인가. HLSL 에는 분기 모양 · "이 함수는 미분을 쓴다" 를 형식으로 적을 자리가 없고, C++ 와 셰이더가 include 디렉터리 하나를 함께 써 컴파일러는 경계를 모른다.
# 매크로는 include 한 파일 모두에 보이고, 끝에서 `#undef` 하면 밖의 `defined( … )` 가 오류 없이 거짓이 되어 5 번을 오히려 숨긴다.
#
#   py -3 -m Scripts lint shaders [--self-check]
# ------------------------------------------------------------------------------
EXTENSIONS = (*sorted(SHADER_SOURCE_EXTENSIONS), ".h")   # `.h` 는 `shared/` 의 것만 셰이더라 `is_shader_source` 로 한 번 더 가린다
SHARED_FOLDER = "Content/engine/resource/shaders/shared/"

IF_PATTERN = re.compile(r"\bif\s*\(")
ELSE_PATTERN = re.compile(r"\s*else\b")
ELSE_IF_PATTERN = re.compile(r"\s*else\s+(?:SW_\w+\s+)?if\s*\(")
FUNCTION_PATTERN = re.compile(r"(?:^|[;}\n])[ \t]*(?:static[ \t]+|inline[ \t]+|precise[ \t]+)*[\w:<>,]+[ \t]+([A-Za-z_][\w:]*)[ \t]*\(([^;{}()]|\([^;{}()]*\))*\)\s*(?::\s*\w+\s*|SW_RETURN_SEMANTIC\s*\(\s*\w+\s*\)\s*)?\{")
DERIVATIVE_PATTERN = re.compile(r"\.(?:Sample|SampleBias|SampleCmp)\s*\(|\b(?:ddx|ddy|ddx_coarse|ddy_coarse|ddx_fine|ddy_fine|fwidth)\s*\(")
KILL_PATTERN = re.compile(r"\bclip\s*\(|\bdiscard\b|\bSW_APPEARANCE_CLIP\s*\(")
CALL_PATTERN = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
KEYWORDS = {"if", "for", "while", "switch", "return", "clip", "discard"}


def _skip_statement(code: str, index: int) -> int:
    """@p index 에서 시작하는 문장(블록 · 한 줄 · 겹친 if 사슬)의 끝 다음 자리를 돌려준다."""
    while index < len(code) and code[index].isspace():
        index += 1
    if index < len(code) and code[index] == "{":
        return match_brace(code, index) + 1
    match = re.compile(r"(?:SW_\w+\s+)?if\s*\(").match(code, index)
    if match:
        index = _skip_statement(code, match_paren(code, match.end() - 1) + 1)
        if ELSE_PATTERN.match(code, index):
            return _skip_statement(code, ELSE_PATTERN.match(code, index).end())
        return index
    depth = 0
    while index < len(code):
        if code[index] in "([":
            depth += 1
        elif code[index] in ")]":
            depth -= 1
        elif code[index] == ";" and depth == 0:
            return index + 1
        index += 1
    return index


def _strip_outer(term: str) -> str:
    term = re.sub(r"\s+", "", term)
    while term.startswith("(") and match_paren(term, 0) == len(term) - 1:
        term = term[1:-1]
    return term


def _split_conjuncts(condition: str) -> list[str]:
    condition = _strip_outer(condition)
    list_term: list[str] = []
    depth = 0
    start = 0
    for index, char in enumerate(condition):
        if char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        elif depth == 0 and condition.startswith("&&", index):
            list_term.append(condition[start:index])
            start = index + 2
    list_term.append(condition[start:])
    if any("||" in term and _strip_outer(term) == term for term in list_term):
        return [condition]  # 맨 바깥에 || 가 있으면 && 항으로 나누지 않는다
    return [_strip_outer(term) for term in list_term]


def _find_problems_in_text(path: str, text: str) -> list[Problem]:
    code = strip_code(text)
    list_problem: list[Problem] = []
    set_else_if_start: set[int] = set()
    for match in IF_PATTERN.finditer(code):
        if match.start() in set_else_if_start:
            continue
        list_condition: list[list[str]] = []
        open_index = match.end() - 1
        while True:
            close_index = match_paren(code, open_index)
            list_term = _split_conjuncts(code[open_index + 1:close_index])
            shared = next((term for earlier in list_condition if len(earlier) > 1 for term in list_term if term in earlier), None)
            if shared is not None:
                line = get_line_of(code, open_index)
                list_problem.append(Problem(f"else if 가 앞 갈래의 && 항 `{shared}` 를 다시 묻는다 — NVIDIA GL(ARB_gl_spirv)이 이 모양을 잘못 컴파일한다(46c0d6ad17). "
                                   f"`if ( {shared} ) {{ if ( 나머지 ) … else … }}` 로 겹친다", path, line))
            list_condition.append(list_term)
            next_match = ELSE_IF_PATTERN.match(code, _skip_statement(code, close_index + 1))
            if not next_match:
                break
            if_start = IF_PATTERN.search(code, next_match.start())
            set_else_if_start.add(if_start.start())
            open_index = next_match.end() - 1
    return list_problem


class ShaderPart(RulePart):
    """셰이더 소스를 파일마다 보는 갈래."""

    roots = ("Content/", SOURCE_ROOT)
    suffixes = EXTENSIONS
    skip_parts = SKIP_THIRD_PARTY

    def selects(self, path: str) -> bool:
        return super().selects(path) and is_shader_source(path)


class BranchChainPart(ShaderPart):
    key = "branchChains"

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_problems_in_text(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_found in found.values() for problem in list_found]

    def self_check(self) -> None:
        bad = "float f( bool a, bool b )\n{\n    float x = 0;\n    if ( a && b )\n    {\n        x = 1;\n    }\n    else if ( a )\n        x = 2;\n    return x;\n}\n"
        bad_branch = "void f() { SW_BRANCH if ( ( inside ) && usesSoft() ) { x = 1; } else if ( c ) { } else SW_BRANCH if ( inside ) { x = 2; } }"
        bad_nested = "void f() { if ( a && b ) { if ( c ) { x = 1; } else { x = 3; } } else if ( b && d ) { x = 2; } }"
        good = "void f() { SW_BRANCH if ( a ) { SW_BRANCH if ( b ) { x = 1; } else { x = 2; } } }"
        good_or = "void f() { if ( a || b && c ) { x = 1; } else if ( a ) { x = 2; } }"
        good_separate = "void f() { if ( a && b ) { x = 1; } if ( a ) { x = 2; } }"
        good_single = "void f() { if ( a ) { x = 1; } else if ( a && b ) { x = 2; } }"
        assert len(_find_problems_in_text("a.hlsl", bad)) == 1, _find_problems_in_text("a.hlsl", bad)
        assert ":8:" in str(_find_problems_in_text("a.hlsl", bad)[0])
        assert len(_find_problems_in_text("a.hlsl", bad_branch)) == 1, _find_problems_in_text("a.hlsl", bad_branch)
        assert len(_find_problems_in_text("a.hlsl", bad_nested)) == 1, _find_problems_in_text("a.hlsl", bad_nested)
        for text in (good, good_or, good_separate, good_single, "// if ( a && b ) {} else if ( a ) {}\n"):
            assert _find_problems_in_text("a.hlsl", text) == [], (text, _find_problems_in_text("a.hlsl", text))


def _collect_functions(path: str, text: str) -> list[tuple[str, str, str]]:
    """글 하나의 (경로, 마지막 이름, 본문) 들을 돌려준다. 전처리 줄은 지운다(갈래를 모두 본문으로 본다)."""
    code = strip_code(text)
    list_function: list[tuple[str, str, str]] = []
    for match in FUNCTION_PATTERN.finditer(code):
        name = match.group(1).split("::")[-1]
        if name in KEYWORDS:
            continue
        open_index = match.end() - 1
        list_function.append((path, name, code[open_index + 1:match_brace(code, open_index)]))
    return list_function


def _close_over(list_function: list[tuple[str, str, str]], pattern: re.Pattern) -> set[str]:
    """본문에 @p pattern 이 있거나 그런 함수를 부르는 함수 이름의 닫힘이다."""
    set_name = {name for _, name, body in list_function if pattern.search(body)}
    changed = True
    while changed:
        changed = False
        for _, name, body in list_function:
            if name in set_name:
                continue
            if any(call in set_name for call in CALL_PATTERN.findall(body)):
                set_name.add(name)
                changed = True
    return set_name


def _find_first_kill(body: str, set_kill: set[str]) -> int:
    first = len(body)
    match = KILL_PATTERN.search(body)
    if match:
        first = match.start()
    for call in CALL_PATTERN.finditer(body):
        if call.group(1) in set_kill and call.start() < first:
            first = call.start()
    return first if first < len(body) else -1


def _find_problems(list_source: Iterable[tuple[str, str]]) -> list[Problem]:
    return _find_problems_in_functions([function for path, text in list_source for function in _collect_functions(path, text)])


def _evaluate_function(path: str, name: str, body: str, set_kill: set[str], set_derivative: set[str]) -> Problem | None:
    """함수 하나의 위반(없으면 None) — 버리기 · 미분 닫힘(`set_kill` · `set_derivative`)과 그 함수 본문만 본다."""
    kill_index = _find_first_kill(body, set_kill)
    if kill_index < 0:
        return None
    rest = body[kill_index:]
    # 버리기 자신은 건너뛴다. `discard` 는 괄호 없는 문장이라 낱말만 — 뒤의 첫 `(` 까지 건너뛰면 `discard; … .Sample(` 의 미분 읽기를 삼킨다
    rest = rest[len("discard"):] if re.match(r"discard\b", rest) else rest[rest.find("(") + 1:] if rest[:1].isalpha() else rest
    derivative = DERIVATIVE_PATTERN.search(rest)
    late_call = next((call.group(1) for call in CALL_PATTERN.finditer(rest) if call.group(1) in set_derivative and call.group(1) != name), None)
    if not (derivative or late_call):
        return None
    what = derivative.group(0).strip() if derivative else f"{late_call}()"
    return Problem(f"{name} 이 픽셀을 버린 뒤 미분을 쓰는 읽기({what})를 한다 — 버리기를 출력을 다 만든 뒤로 옮긴다(binding.hlsli 8-1 절)", path)


def _find_problems_in_functions(list_function: list[tuple[str, str, str]]) -> list[Problem]:
    """(경로, 이름, 몸) 목록 — 버리기 · 미분을 부르는 함수 닫힘은 파일을 건너므로 셰이더 전체를 넘긴다(자체 검사의 입구)."""
    set_derivative = _close_over(list_function, DERIVATIVE_PATTERN)
    set_kill = _close_over(list_function, KILL_PATTERN)
    return [problem for path, name, body in list_function if (problem := _evaluate_function(path, name, body, set_kill, set_derivative)) is not None]


def _fold_functions(path: str, list_function: list[list[str]]) -> list[str]:
    """파일 하나의 함수마다 요약 토큰 — (경로, 차례, 이름, 본문 해시, 직접 버리기, 직접 미분, 부르는 이름들). 본문은 사실에만 둔다."""
    return ["\t".join([path, str(index), name, hashlib.sha1(body.encode("utf-8")).hexdigest()[:16], "1" if KILL_PATTERN.search(body) else "0",
                       "1" if DERIVATIVE_PATTERN.search(body) else "0", ",".join(sorted(set(CALL_PATTERN.findall(body))))])
            for index, (name, body) in enumerate(list_function)]


@dataclass(frozen=True)
class FunctionRow:
    path: str
    index: int
    name: str
    body_hash: str
    has_kill: bool
    has_derivative: bool
    set_call: frozenset[str]


def _parse_row(token: str) -> FunctionRow:
    path, index, name, body_hash, kill, derivative, calls = token.split("\t")
    return FunctionRow(path, int(index), name, body_hash, kill == "1", derivative == "1", frozenset(calls.split(",")) - {""})


def _close_over_rows(list_row: list[FunctionRow], is_direct: Callable[[FunctionRow], bool]) -> set[str]:
    """`_close_over` 와 같은 닫힘을 역방향 간선(부르는 이름 → 그 이름을 부르는 함수 이름)으로 — 본문 없이 요약만으로."""
    map_caller: dict[str, set[str]] = {}
    for row in list_row:
        for call in row.set_call:
            map_caller.setdefault(call, set()).add(row.name)
    set_name = {row.name for row in list_row if is_direct(row)}
    list_pending = list(set_name)
    while list_pending:
        for caller in map_caller.get(list_pending.pop(), ()):
            if caller not in set_name:
                set_name.add(caller)
                list_pending.append(caller)
    return set_name


def _evaluate_incremental(list_row: list[FunctionRow], map_cached: Mapping[str, Any], read_bodies: Callable[[list[str]], dict[str, list[list[str]]]],
                     list_path_order: Sequence[str]) -> tuple[list[Problem], dict[str, Any]]:
    """
    요약(함수마다의 행)으로 닫힘을 내고, 버리기에 닿는 함수(직접 버리거나 버리는 이름을 부른다)만 판정한다. 판정은 (경로, 차례, 이름, 본문 해시, 부르는 이름 중 닫힘에 든 것)을
    열쇠로 `map_cached` 에서 꺼내고, 없을 때만 그 파일의 본문(`read_bodies`)을 읽는다 — 바뀐 파일의 함수와, 닫힘 소속이 바뀐 이름을 부르는 함수만 다시 판정한다.
    돌려주는 것은 (문제, 새 판정 캐시).
    """
    set_kill = _close_over_rows(list_row, lambda row: row.has_kill)
    set_derivative = _close_over_rows(list_row, lambda row: row.has_derivative)
    map_key: dict[str, FunctionRow] = {}
    for row in list_row:
        if row.has_kill or row.set_call & set_kill:
            map_key[json.dumps([row.path, row.index, row.name, row.body_hash, sorted(row.set_call & set_kill), sorted(row.set_call & set_derivative)])] = row
    list_miss = sorted({row.path for key, row in map_key.items() if key not in map_cached})
    map_body = read_bodies(list_miss) if list_miss else {}
    map_result: dict[str, Any] = {}   # 열쇠 → 문제(캐시에서 꺼내면 리스트) 또는 빈 글
    for key, row in map_key.items():
        if key in map_cached:
            map_result[key] = map_cached[key]
        else:
            name, body = map_body[row.path][row.index]
            map_result[key] = _evaluate_function(row.path, name, body, set_kill, set_derivative) or ""
    map_order = {path: order for order, path in enumerate(list_path_order)}
    list_problem = [Problem(*map_result[key]) for key, row in sorted(map_key.items(), key=lambda item: (map_order.get(item[1].path, len(map_order)), item[1].path, item[1].index))
                   if map_result[key]]
    return list_problem, map_result


class KillOrderPart(RulePart):
    key = "killOrder"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """
        Content · Source 의 셰이더 함수 — 함수마다의 요약 행(`_fold_functions`)만 읽어 버리기 · 미분 닫힘을 내고(역방향 간선), 버리기에 닿는 함수의 판정은
        `result.json` 에 둔다. 본문(사실)은 판정이 없는(바뀐 파일 · 닫힘 소속이 바뀐 이름을 부르는) 함수의 파일만 읽는다(`_evaluate_incremental`).
        """
        if not scope.whole_repo and not any(is_shader_source(path) for path in (*scope.list_file, *scope.list_removed)):
            return []
        list_path = [path for path in list_repo_files(self.root)
                    if path.startswith(("Content/", SOURCE_ROOT)) and is_shader_source(path) and THIRD_PARTY_FOLDER not in path.split("/")]

        def open_functions(want: Iterable[str]) -> Facts:
            return open_facts(self.root, "shaders-kill-order", [__file__], list_path, lambda path, text: [[name, body] for _, name, body in _collect_functions(path, text)],
                             want=want, contribute=_fold_functions)

        list_row = [_parse_row(token) for token in open_functions(()).summary]
        version = compute_version([__file__])   # 판정 글이 바뀌면 캐시한 판정을 버린다
        # 판 폴더 안에 둔다(사실과 같은 판). 판마다 한 파일이면 이 파일이 다른 워크트리와 판이 갈릴 때 서로 덮어써 매번 모두 다시 판정했다.
        result_path = get_cache_root(self.root) / "shaders-kill-order" / version / "results.cache"
        with lock_shared_file(result_path):   # 워크트리끼리 같은 파일을 읽고 고쳐 쓴다. 잠금 밖이면 겹친 실행이 서로 더한 판정을 지운다
            try:
                document = read_json(result_path)
                map_cached = document["results"] if document.get("version") == version else {}
            except (OSError, ValueError, KeyError):
                map_cached = {}
            list_problem, map_result = _evaluate_incremental(list_row, map_cached, lambda list_miss: open_functions(list_miss).map_fact, list_path)
            # 열쇠가 내용이라 다른 작업 폴더의 판정을 남긴다 — 이 트리 것만 쓰면 서로 지워 본문을 다시 읽는다.
            # shortcut: 한 판 안에서 지난 내용의 판정은 지우지 않는다(사실 줄과 같다). 파일이 커져 느려지면 지운다.
            map_merged = {**map_cached, **map_result}
            if map_merged != map_cached:
                result_path.parent.mkdir(parents=True, exist_ok=True)
                write_json(result_path, {"version": version, "results": map_merged})
        return list_problem

    def self_check(self) -> None:
        helper = "float4 readAlbedo( float2 uv )\n{\n    return g_Albedo.Sample( g_Sampler, uv );\n}\n"
        killer = "static void Appearance::clipDither( float a, float2 p )\n{\n    clip( a - 0.5f );\n}\n"
        bad = helper + killer + "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    Appearance::clipDither( 0.5f, uv );\n    return readAlbedo( uv );\n}\n"
        good = helper + killer + "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    const float4 albedo = readAlbedo( uv );\n    Appearance::clipDither( 0.5f, uv );\n    return albedo;\n}\n"
        direct = "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    clip( uv.x - 0.5f );\n    return float4( ddx( uv ), 0.0f, 1.0f );\n}\n"
        level = "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    discard;\n    return g_Albedo.SampleLevel( g_Sampler, uv, 0.0f );\n}\n"
        assert len(_find_problems([("a.hlsl", bad)])) == 1, _find_problems([("a.hlsl", bad)])
        assert _find_problems([("a.hlsl", good)]) == [], _find_problems([("a.hlsl", good)])
        assert len(_find_problems([("a.hlsl", direct)])) == 1
        assert _find_problems([("a.hlsl", level)]) == []  # 밉을 적은 읽기는 미분을 쓰지 않는다
        discard = level.replace("SampleLevel( g_Sampler, uv, 0.0f )", "Sample( g_Sampler, uv )")
        assert len(_find_problems([("a.hlsl", discard)])) == 1, "discard 뒤의 첫 괄호가 미분 읽기여도 잡는다"
        assert _find_problems([("a.hlsl", "// clip( x ); g.Sample( s, uv );\nfloat f() { return 1.0f; }\n")]) == []
        # 요약 + 판정 캐시(증분)가 전체 판정과 같다 — 처음(캐시 없음), 그대로(본문을 읽지 않는다), 버리기 함수를 고친 뒤(그 이름을 부르는 함수만 다시 판정).
        map_source = {"a.hlsl": helper + killer, "b.hlsl": "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    Appearance::clipDither( 0.5f, uv );\n    return readAlbedo( uv );\n}\n",
                     "c.hlsl": good.replace("PSMain", "PSGood"), "d.hlsl": direct}

        def incremental(map_text: dict[str, str], map_cached: dict[str, Any]) -> tuple[list[Problem], dict[str, Any], list[str]]:
            map_fact = {path: [[name, body] for _, name, body in _collect_functions(path, text)] for path, text in map_text.items()}
            list_read: list[str] = []
            list_row = [_parse_row(token) for path in sorted(map_fact) for token in _fold_functions(path, map_fact[path])]
            list_problem, map_result = _evaluate_incremental(list_row, map_cached, lambda list_miss: (list_read.extend(list_miss), {path: map_fact[path] for path in list_miss})[1], sorted(map_text))
            assert list_problem == _find_problems(sorted(map_text.items())), (list_problem, _find_problems(sorted(map_text.items())))
            return list_problem, map_result, list_read

        list_problem, map_cached, list_read = incremental(map_source, {})
        assert len(list_problem) == 2 and list_read, list_problem
        assert incremental(map_source, map_cached)[2] == [], "바뀐 것이 없으면 본문을 읽지 않는다"
        map_split = {"h.hlsl": helper, "k.hlsl": killer, "p.hlsl": map_source["b.hlsl"], "d.hlsl": direct}
        _, map_cached, _ = incremental(map_split, {})
        list_problem, _, list_read = incremental(dict(map_split, **{"h.hlsl": helper.replace("g_Albedo.Sample( g_Sampler, uv )", "float4( uv, 0.0f, 1.0f )")}), map_cached)
        assert list_read == ["p.hlsl"] and len(list_problem) == 1, (list_read, list_problem)   # 미분 닫힘에서 빠진 이름을 부르는 함수의 파일만 다시 읽는다


SHARED_FLOOR = SHARED_FOLDER + "common/shader_shared.h"


def _find_boundary_problems(path: str, text: str) -> list[Problem]:
    """include 줄 하나마다 경계를 본다. 주석 처리한 include 는 줄 머리가 `#` 이 아니라 걸리지 않는다."""
    is_shader = is_shader_source(path)
    list_problem: list[Problem] = []
    for match in QUOTED_INCLUDE.finditer(text):
        target = match.group(1)
        line = get_line_of(text, match.start())
        if target.endswith(".hlsli") and not target.startswith("shared/") and (not is_shader or path.startswith(SHARED_FOLDER)):
            who = "shared 헤더" if is_shader else "C++"
            list_problem.append(Problem(f'{who} 가 shared 밖의 셰이더 헤더 `{target}` 을 include 한다 — 함께 컴파일하는 선언 · 식은 {SHARED_FOLDER} 에 두고 "shared/…" 로 include 한다', path, line))
        elif is_shader and target.endswith(".h") and not target.startswith("shared/") and path != SHARED_FLOOR:
            list_problem.append(Problem(f"셰이더가 C++ 헤더 `{target}` 를 include 한다 — C++ 판 형식 · 내장 함수는 ShaderInterop.h 에 두고 {SHARED_FLOOR} 만 include 한다", path, line))
    return list_problem


class IncludeBoundaryPart(RulePart):
    key = "includeBoundary"
    roots = ("Content/", SOURCE_ROOT, TEST_ROOT)
    suffixes = EXTENSIONS + (".cpp", ".inl")
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_boundary_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_found in found.values() for problem in list_found]

    def self_check(self) -> None:
        include = '#include "{}"\n'.format
        for path, target in (("Source/a.cpp", "light_grid.hlsli"), ("Test/a.h", "binding/binding.hlsli"), (SHARED_FOLDER + "a.h", "common.hlsli"),
                             (SHARED_FOLDER + "a.h", "Core/Math/VectorMath.h"), ("Content/engine/resource/shaders/a.hlsl", "Core/Base/TypeAliases.h")):
            assert len(_find_boundary_problems(path, include(target))) == 1, (path, target)
        for path, target in (("Source/a.cpp", "shared/lighting/light_data.h"), ("Source/a.cpp", "Core/Math/VectorMath.h"), (SHARED_FOLDER + "a.hlsli", "shared/common/hash.hlsli"),
                             (SHARED_FOLDER + "a.h", "shared/lighting/light_data.h"),
                             (SHARED_FLOOR, "Engine/Rendering/Graphics/Shader/ShaderInterop.h"), ("Content/engine/resource/shaders/a.hlsl", "common.hlsli")):
            assert _find_boundary_problems(path, include(target)) == [], (path, target)
        assert _find_boundary_problems("Source/a.cpp", '// #include "light_grid.hlsli"\n') == []


_STRUCT_RE = re.compile(r"\bstruct\s+(\w+)[^{;()]*\{")
_FIELD_RE = re.compile(r"[\w>]\s+(\w+)\s*(?:\[[^\]]*\]\s*)*(?::\s*\w+\s*)?$")
_MACRO_USE_RE = re.compile(r"\bSW_\w+")   # 필드 뒤의 초깃값 매크로(`SW_SHADER_SHARED_VALUE_INIT`)
_FUNCTION_RE = re.compile(r"^[ \t]*(?:(?:static|inline|precise)\s+)*[A-Za-z_]\w*(?:<[^<>;]*>)?\s+(?:\w+::)?(\w+)\s*\([^;{}]*\)\s*(?::\s*\w+\s*)?\{", re.MULTILINE)
_GUARD_RE = re.compile(r"#\s*ifndef\s+(\w+)\s*\n\s*#\s*define\s+\1\b")
_TYPE_NAME_RE = re.compile(r"[A-Z][A-Za-z0-9]*")
_FIELD_NAME_RE = re.compile(r"_[a-z]\w*")
_FUNCTION_NAME_RE = re.compile(r"[a-z][A-Za-z0-9]*|[VHDGPCAM]S[A-Z]\w*|[A-Z]\w*Main|SW_[A-Z0-9_]+")   # 진입점은 파이프라인 XML 이 문자열로 부르고, `SW_NUMTHREADS( … )` 줄은 매크로다
_MAP_GUARD_NAME_RE = {".hlsli": re.compile(r"SW_[A-Z0-9_]+_HLSLI"), ".h": re.compile(r"SW_[A-Z0-9_]+_H")}


def _find_name_problems(path: str, text: str) -> list[Problem]:
    """이름 꼴이 어긋난 선언을 "파일:줄: 까닭" 줄로 돌려준다."""
    code = strip_code(text)
    list_problem: list[Problem] = []

    def require_shape(shape: re.Pattern, name: str, index: int, reason: str) -> None:
        if shape.fullmatch(name) is None:
            list_problem.append(Problem(f"'{name}' — {reason}", path, get_line_of(text, index)))

    for found in _STRUCT_RE.finditer(code):
        require_shape(_TYPE_NAME_RE, found[1], found.start(1), "형식은 PascalCase 다")
        offset, end = found.end(), match_brace(code, found.end() - 1)
        for statement in _blank_nested(code[offset:end]).split(";")[:-1]:
            field = _FIELD_RE.search(_MACRO_USE_RE.sub(lambda macro: " " * len(macro[0]), statement).rstrip())
            if field is not None:
                require_shape(_FIELD_NAME_RE, field[1], offset + field.start(1), "구조체 필드는 _camelCase 다")
            offset += len(statement) + 1
    for found in _FUNCTION_RE.finditer(code):
        if found[1] not in ("if", "for", "while", "switch"):
            require_shape(_FUNCTION_NAME_RE, found[1], found.start(1), "함수는 camelCase, 진입점은 단계 이름(`VSMain`)이다")
    guard_name = _MAP_GUARD_NAME_RE.get(os.path.splitext(path)[1])
    if guard_name is not None:
        guard = _GUARD_RE.search(text)
        require_shape(guard_name, guard[1] if guard is not None else "", guard.start(1) if guard is not None else 0, "include 가드는 SW_<분야>_<파일>_HLSLI(`.h` 는 _H)다")
    return list_problem


def _blank_nested(body: str) -> str:
    """구조체 몸통에서 안쪽 중괄호(멤버 함수 몸통)를 같은 길이로 지우고, 닫는 자리는 문장 끝(`;`)으로 바꾼다."""
    list_character: list[str] = []
    depth = 0
    for character in body:
        depth += character == "{"
        depth -= character == "}"
        is_close = character == "}" and depth == 0
        list_character.append(";" if is_close else " " if depth > 0 and character != "\n" else character)
    return "".join(list_character)


class NamePart(ShaderPart):
    key = "names"
    skip_parts = SKIP_THIRD_PARTY | {"material_graph"}   # 머티리얼 그래프가 짓는 생성물이다

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_name_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_problem in found.values() for problem in list_problem]

    def self_check(self) -> None:
        clean = ("#ifndef SW_COMMON_A_HLSLI\n#define SW_COMMON_A_HLSLI\nstruct InstanceData : Base\n{\n    float3 _position : POSITION;\n    float _arrWeight[4];\n    uint _slot SW_VALUE_INIT;\n"
                 "    static InstanceData load( uint slot );\n    float get()\n    {\n        float value = 1.0;\n        return value;\n    }\n    uint _count;\n};\n"
                 "InstanceData InstanceData::load( uint slot )\n{\n    if ( slot )\n    {\n    }\n}\nfloat4 PSMain( Varyings input ) : SV_Target\n{\n}\n#endif\n")
        assert _find_name_problems("a.hlsli", clean) == [], _find_name_problems("a.hlsli", clean)
        for bad, word in (("struct instance_t\n{\n};\n", "PascalCase"), ("struct A\n{\n    float get()\n    {\n    }\n    float position;\n};\n", "_camelCase"),
                          ("float LoadDepth( float2 uv )\n{\n}\n", "진입점")):
            list_problem = _find_name_problems("a.hlsl", bad)
            assert len(list_problem) == 1 and word in str(list_problem[0]), (bad, list_problem)
        assert len(_find_name_problems("a.hlsli", "float get()\n{\n}\n")) == 1
        assert len(_find_name_problems("a.h", clean)) == 1 and _find_name_problems("a.h", clean.replace("_HLSLI", "_H")) == []


_BINDING_BRANCH_RE = re.compile(r"^[ \t]*#[ \t]*(?:el)?if[^\n]*?\b(SW_NATIVE_BINDLESS|SW_STAGE_TEXTURE_UNIT_LIMIT)\b", re.M)
_BINDING_BRANCH_HOMES = ("Content/engine/resource/shaders/binding/", "Content/engine/resource/shaders/common/common.hlsli")


def _find_binding_branch_problems(path: str, text: str) -> list[Problem]:
    """바인딩 방식 · 텍스처 한도로 가르는 전처리 줄을 "파일:줄: 까닭" 으로 돌려준다. 줄 끝 주석은 보지 않는다."""
    if path.startswith(_BINDING_BRANCH_HOMES):
        return []
    code = re.sub(r"//[^\n]*", "", text)
    return [Problem(f"`{found[1]}` 로 가른다 — 백엔드마다 다른 바인딩은 binding/ 의 함수가 풀고, 텍스처 한도로 빠지는 읽기는 common.hlsli 예산의 "
                    "기능 이름(SW_SURFACE_READS_*)으로 가른다", path, get_line_of(code, found.start(1))) for found in _BINDING_BRANCH_RE.finditer(code)]


class BindingBranchPart(ShaderPart):
    key = "bindingBranch"

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_binding_branch_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_problem in found.values() for problem in list_problem]

    def self_check(self) -> None:
        shader = "Content/engine/resource/shaders/lighting/lighting.hlsli"
        for bad in ("#if defined( SW_NATIVE_BINDLESS )\n", "    #elif SW_STAGE_TEXTURE_UNIT_LIMIT <= 16\n", "#ifdef SW_NATIVE_BINDLESS\n", "# ifndef SW_NATIVE_BINDLESS\n"):
            assert len(_find_binding_branch_problems(shader, bad)) == 1, bad
            for home in _BINDING_BRANCH_HOMES:
                assert _find_binding_branch_problems(home if home.endswith(".hlsli") else home + "binding_texture.hlsli", bad) == [], (home, bad)
        assert _find_binding_branch_problems(shader, "#if defined( SW_SURFACE_READS_VIRTUAL_SHADOW ) // SW_NATIVE_BINDLESS 가 아니다\n") == []


class ShadersRule(LintRule):
    id = "shaders"
    caches_inspect = True   # inspect 하는 갈래(분기 사슬 · include 경계 · 이름 꼴 · 바인딩 갈래)는 파일 글만 본다. 저장소 전체 실행이 C++ · 셰이더 약 1.5 만 파일을 매번 다시 읽고 훑었다
    group = "셰이더"
    blocks = "`if ( a && b ) … else if ( a )` 사슬(NVIDIA GL 오컴파일) · 픽셀 버리기(clip · discard) 뒤의 미분 읽기 · shared 밖 셰이더 헤더의 C++ include · 바닥 파일 밖 셰이더의 C++ 헤더 include · 구조체 · 필드 · 함수 · include 가드의 이름 꼴 · binding/ 밖에서 바인딩 방식 · 텍스처 한도로 가르는 전처리 줄"
    why_not_type = "HLSL 에 분기 모양 · 미분을 쓰는 함수를 적을 형식이 없고, C++ 와 셰이더가 include 디렉터리를 함께 쓰며, 이름 꼴은 컴파일러가 보지 않고, 매크로는 include 한 파일 모두에 보인다"
    parts = (BranchChainPart, KillOrderPart, IncludeBoundaryPart, NamePart, BindingBranchPart)
