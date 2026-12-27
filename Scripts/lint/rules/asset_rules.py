"""
Scripts/lint/rules/asset_rules.py

에셋(Content) 글의 결함 — 1 · 2 갈래는 같은 에셋 파일과 같은 정체성 표(`Config/Dev/AssetIdentity.json`)를 보고, 고치는 명령이 다르다.

1. 정체성(`identity`): 짝 없는 .meta · .meta 없는 파일, GUID 겹침, HEAD 경로의 GUID 바뀜, 대문자 파일 · 폴더 이름. 판정 · 고치기는 `assets/asset_guid.py`,
   고치는 명령은 `py -3 -m Scripts asset-ids --fix`.
2. 참조(`references`): 끊어진 에셋 경로 · 옮긴 에셋의 옛 id(지우거나 옮긴 에셋을 가리키던 다른 파일도), 시나리오가 연 폴더에 없는 에셋 이름, 곁 .meta 가 있는 에셋을 `guid:` 대신 경로로 적은 경로 칸 · 글 칸. 칸 읽기 · 풀기는 `assets/asset_reference_scan.py`,
   옮기는 명령은 `py -3 -m Scripts move-asset`, 경로로 적은 참조를 `guid:` 로 고쳐 쓰는 명령은 `py -3 -m Scripts asset-ids --rewrite-references`.
3. 이름(`snakeCase`): 낱말을 `_` 없이 붙여 쓴 파일 · 폴더 이름. 낱말은 이름 표(`NamingWords.json`)로 나누고 한 낱말은 `ContentFolders.json` 의 `_singleWords` 에 적는다.
4. 폴더 모양(`structure`): 파일과 하위 폴더의 섞임, 형식 폴더와 겹치는 하위 폴더 이름, `<배포처>/<팩>` 두 단, 배포 도메인의 시험 자료, 미니게임 묶음 · 주제가 아닌 폴더, 없앤 폴더 이름(산출물도 본다). 이름은 `ContentFolders.json` 의 `_layout` 에서 온다.
   묶음은 게임마다 모으고(`list_content_layouts`), 그 게임과 DLC 의 배포 · 원본 뿌리가 같은 묶음 이름을 쓰는지 본다.
5. 팩 매니페스트(`packManifest`): `<Data>` 줄의 차례와 `kind` = 파일 접미사. 차례는 `py -3 -m Scripts sort-pack-manifest` 가 고친다.

  py -3 -m Scripts lint assets [--self-check]
"""

from __future__ import annotations

import re
from typing import AbstractSet, Any, Iterable, Mapping

from assets.asset_guid import (
    CONTENT_FOLDER, GUID_LENGTH, LAYOUT, META_EXTENSION, RULES_PATH, add_identity_redirect, collect_issues, create_guid, find_asset_id, find_staged_asset_guid_problems,
    is_extracted_source, is_guid, iterate_imported_sources, list_worktree_ids, load_rules, make_meta_text, make_output_guid, make_output_id, make_source_disk_path, open_index_guid_rows, open_index_outputs, parse_meta,
    read_output_ids, read_worktree_texts,
)
from common.content_layout import AUTHORED, DEVELOPMENT, SOURCE, AssetIDParts, ContentLayout, find_layout_of, list_content_layouts, load_content_layout
from common.cpp_text import get_line_of, read_xml_catalog_roots
from common.project_constants import CONTENT_FOLDERS_FILE, DIR_CONFIG, DIR_RUNTIME_GAME_PRESET, GAME_NAME
from assets.pack_manifest import MANIFEST_SUFFIX, read_data_rows, sort_data_lines
from assets.asset_reference_scan import (CONFIG_PATH, MISSING_TABLE_MESSAGE, FieldConfig, Reference, collect_pattern_problems, collect_reference_problems, collect_undeclared_problems,
                                         extract_config_patterns, extract_references, find_path_reference_problems, find_undeclared_path_values, is_checked_path, is_config_referrer, list_pattern_files,
                                         find_field_table, list_referrers, load_config, make_asset_set, read_staged_texts, needs_guid_reference, rewrite_path_references)
from common.repo_index import Facts, LintScope, expand_facts, fold_facts, get_index_keys, open_facts, read_staged_renames, read_text
from lint.lint_rule import LintRule, RulePart, SourceFile
from lint.rule_tables import Baseline, read_table

NAMING_WORDS_FILE = "Scripts/lint/tables/NamingWords.json"   # 주인은 naming-words 규칙이다(inputs 에 적지 않는다). 새 낱말이 이미 있던 이름을 나누게 되면 저장소 전체 린트가 잡는다


class IdentityPart(RulePart):
    key = "identity"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """커밋 훅은 스테이지의 바뀐 파일과 그 짝만, 저장소 전체면 작업 트리 전체."""
        if not scope.whole_repo:
            return find_staged_asset_guid_problems(self.root, scope) or []
        rules = load_rules(self.root)
        list_issue, _ = collect_issues(read_worktree_texts(self.root, list_worktree_ids(self.root), rules), rules)
        return [str(issue) for issue in list_issue]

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
        # 산출물은 원본과 같은 콘텐츠 경로이고, 모델의 클립 · 머티리얼 · 스켈레톤만 형식 폴더의 같은 상대 경로다(C++ `AssetDatabaseTest.ImportSourceSitsAtTheSameRelativePathInTheSourceDomain`)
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
        assert [issue.kind for issue in list_issue] == ["duplicate"], list_issue   # 표의 줄도 정체성이다 — 원본 GUID 와 겹치면 결함
        list_issue, _ = collect_issues({"a/w.ogg": "", "a/w.ogg.meta": make_meta_text("a/w.ogg", sample, outputs=((".mesh", other),))}, rules)
        assert [issue.kind for issue in list_issue] == ["invalid-meta"], list_issue   # 임포트하지 않는 자리의 원본에 산출물 표
        table = add_identity_redirect('<Redirects>\n</Redirects>\n', sample, other)
        assert table == f'<Redirects>\n\t<IdentityRedirect from="{sample}" to="{other}" />\n</Redirects>\n', table
        assert add_identity_redirect(table, sample, "0" * 31 + "1").count("IdentityRedirect") == 1   # 같은 옛 GUID 의 줄은 바꾼다
        list_issue, _ = collect_issues({"a/x.prefab.xml": "", "a/x.prefab.xml.meta": make_meta_text("x.prefab.xml", sample),
                                      "a/y.prefab.xml": "", "a/y.prefab.xml.meta": make_meta_text("y.prefab.xml", sample),
                                      "a/z.ogg": "", "a/w.ogg.meta": make_meta_text("a/w.ogg", other), "a/retargeted/q.animclip": ""}, rules)
        # 곁 .meta 없는 콘텐츠 파일은 원본 서술이 있으면 산출물이고(표에 없으면 원본 GUID + 이름), 없으면 .meta 가 빠진 결함이다. 곁 .meta 가 있으면 손 에셋이다
        outputs, map_output = collect_issues({glb: "", glb + ".meta": make_meta_text(glb, sample), "common/models/a/a.prefab.xml": "", "common/models/b/b.prefab.xml": "",
                                              "common/models/a/a.mirrortable.xml": "", "common/models/a/a.mirrortable.xml.meta": make_meta_text("a.mirrortable.xml", other)}, rules)
        assert [(issue.kind, issue.asset_id) for issue in outputs] == [("missing-meta", "common/models/b/b.prefab.xml")], outputs
        assert map_output == {sample: glb, make_output_guid(sample, "/a.prefab.xml"): "common/models/a/a.prefab.xml", other: "common/models/a/a.mirrortable.xml"}, map_output
        assert [(issue.kind, issue.asset_id) for issue in list_issue] == [("orphan-meta", "a/w.ogg.meta"), ("duplicate", "a/y.prefab.xml"), ("missing-meta", "a/z.ogg")], list_issue
        list_issue, map_guid = collect_issues({"a/horse.glb.meta": stored}, rules)   # 원본이 저장소 밖에 있다 — 짝 잃은 서술이 아니다
        assert not list_issue and map_guid == {sample: "a/horse.glb"}, list_issue
        list_issue, _ = collect_issues({"a/horse.glb.meta": stored, "a/horse.glb": ""}, rules)   # 곁에도 있으면 어느 쪽이 원본인지 둘이다
        assert [issue.kind for issue in list_issue] == ["invalid-meta"], list_issue
        list_issue, _ = collect_issues({"a/B/hit.ogg": "", "a/B/hit.ogg.meta": make_meta_text("a/B/hit.ogg", sample), "a/b/retargeted/Q.animclip": ""}, rules)   # 건너뛰는 파일도 이름 규칙은 본다
        assert [(issue.kind, issue.asset_id) for issue in list_issue] == [("uppercase-name", "a/B/hit.ogg"), ("uppercase-name", "a/B/hit.ogg.meta"), ("uppercase-name", "a/b/retargeted/Q.animclip")], list_issue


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
        assert [problem.split(": ")[0] for problem in list_problem] == ["Content/x.xml:2", "Content/x.xml:5", "Config/Editor/E.json:1"], list_problem
        rewritten, count = rewrite_path_references("Content/x.xml", xml, {"game/a.prefab.xml": guid}, config)
        assert count == 2 and rewritten == xml.replace('_prefab="game/a.prefab.xml"/>', f'_prefab="guid:{guid}"/>').replace("prefab.spawn game/a.prefab.xml", f"prefab.spawn guid:{guid}"), rewritten

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """
        인덱스 전체의 끊어진 참조 — 지우거나 옮긴 에셋을 가리키던 다른 파일(역참조)까지 잡으려고 판정은 늘 전체로 낸다.
        참조 파일마다 뽑은 경로는 블롭 id 를 키로 한 색인(`repo_index`)에 두어 바뀐 파일만 다시 읽는다. 커밋 훅은 Content · Config · CMake 참조 파일이 바뀌었을 때만 돈다
        (규칙 파일이 바뀌면 `inputs` 가 저장소 전체로 돌린다. 빌드가 표를 바꾼 뒤의 전체 검사는 preflight 의 `lint assets --all` 이다).
        """
        table_path = find_field_table(self.root)
        if table_path is None:
            print(f"[assets] 에셋 참조 검사를 건너뜀: {MISSING_TABLE_MESSAGE}", flush=True)
            return []
        config = load_config(self.root)
        if not scope.whole_repo and not scope.touches((CONTENT_FOLDER, DIR_CONFIG), files=config.list_cmake_file):
            return []
        map_key = get_index_keys(self.root)
        list_index = list(map_key)
        rules = load_rules(self.root)
        set_output_id = open_index_outputs(self.root, rules).summary
        assets = make_asset_set(list_index, set_output_id)   # 커밋한 파일에 원본 `.meta` 표에 오른 산출물 이름을 더한다
        list_referrer = list_referrers(list_index, config, set_output_id, rules)
        def open_references(**options: Any) -> Facts:
            return open_facts(self.root, "assets-references", [__file__, str(self.root / CONFIG_PATH), str(table_path), str(self.root / RULES_PATH), str(LAYOUT.table_path)], list_referrer,
                             lambda path, text: [[reference.line, reference.field, reference.start, reference.end, reference.path]
                                                 for reference in extract_references(path, text, config) + _find_opened_folder_references(path, text)],
                             map_key=map_key, read_texts=lambda list_path: read_staged_texts(self.root, list_path),
                             contribute=lambda path, list_row: [token for row in list_row if row[1] not in config.list_write_target_field
                                                                for token in ((row[4], PATH_MARK + row[4]) if needs_guid_reference(path, row[1], config) else (row[4],))], **options)

        # 설정 파일 — 뽑은 패턴과 선언 밖 경로 모양 칸은 색인에 두고, 패턴 판정은 지금 있는 에셋으로 늘 다시 낸다(에셋이 바뀌어도 걸린다).
        list_config_file = sorted(set(list_pattern_files(list_index, config)) | {path for path in list_referrer if is_config_referrer(path, config)})
        facts = open_facts(self.root, "assets-config", [__file__, str(self.root / CONFIG_PATH), str(table_path), extract_config_patterns.__code__.co_filename, str(LAYOUT.table_path)],
                           list_config_file, lambda path, text: [extract_config_patterns(path, text, config), find_undeclared_path_values(path, text, config)],
                           map_key=map_key, read_texts=lambda list_path: read_staged_texts(self.root, list_path), contribute=fold_facts)
        map_config = expand_facts(facts.summary)
        list_problem = (collect_pattern_problems({path: fact[0] for path, fact in map_config.items()}, assets, config)
                        + collect_undeclared_problems({path: fact[1] for path, fact in map_config.items()}))
        # 판정은 참조한 경로만으로 난다(없는 경로) — 요약(경로마다 참조 수)으로 거르고, 걸린 것이 있을 때만 사실 전체를 읽어 줄 번호를 낸다.
        set_token = set(open_references().summary)
        set_sidecar = {(find_asset_id(path) or "").lower().removesuffix(META_EXTENSION) for path in list_index if path.endswith(META_EXTENSION)}
        is_missing = any(not token.startswith(PATH_MARK) and is_checked_path(token, config) and not assets.contains(token) for token in set_token)
        set_path_written = {token.removeprefix(PATH_MARK) for token in set_token if token.startswith(PATH_MARK)} & set_sidecar
        if not is_missing and not set_path_written:
            return list_problem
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


def _find_default_row_problems(table: Mapping[str, Any]) -> list[str]:
    """기본 자리를 다시 적은 접미사 줄 — 새 데이터 종류마다 표에 줄을 더하던 꼴로 돌아가지 않게 막는다."""
    return [f"{CONTENT_FOLDERS_FILE}: _formatFolders 의 '{suffix}' 줄은 기본 자리({folder}, {DEFAULT_FORMAT_FOLDER_KEY})와 같다 — 줄을 지운다"
            for suffix, folder in table["_formatFolders"].items() if folder == table[DEFAULT_FORMAT_FOLDER_KEY]]


def _find_placement_problem(path: str, table: Mapping[str, Any], list_layout: tuple[ContentLayout, ...] = (LAYOUT,)) -> str | None:
    """
    콘텐츠 뿌리 아래 파일 하나의 자리 문제(없으면 None) — `Content/<도메인 폴더>/<종류 폴더>/<형식 폴더>/…`. 도메인 폴더의 첫 층은 종류 폴더뿐이다(도메인 폴더 하나가 서브모듈이 될 수 있게).
    미니게임 이름은 형식 폴더 뒤 상대 경로에 든다. 형식 폴더는 표의 이름, 접미사가 표에 있으면 그 폴더,
    이중 접미사가 표에 없으면 기본 자리(`_defaultFormatFolder`)다 — 새 접미사가 여러 폴더에 흩어지지 않고, 데이터 종류를 더할 때 표를 고치지 않는다
    (종류는 팩 매니페스트의 `<Data kind>` 가 선언하고 `packManifest` 갈래가 접미사와 맞춘다). 게임 폴더는 @p list_layout 의 게임마다 하나이고 모든 게임 · DLC 뿌리가 같은 표를 따른다.
    """
    if path.endswith(META_EXTENSION):
        return None
    found = find_layout_of(path, list_layout)
    parts = found[0].split_asset_id(found[1]) if found is not None else None
    if parts is None:
        list_domain_folder = dict.fromkeys(domain.folder for layout in list_layout for domain in layout.domains)
        return (f"{path}: 콘텐츠 자리가 아니다 — {CONTENT_FOLDER}/<도메인>/ 의 첫 층은 {' · '.join(kind.folder for kind in LAYOUT.kinds)} 뿐이다"
                f"(도메인 폴더 {' · '.join(list_domain_folder)}, DLC 는 <게임 폴더>/{LAYOUT.dlc_folder}/<이름>)")
    is_raw = parts.kind == SOURCE   # 원본 폴더에는 임포트 종류 폴더(`_rawFolders`)만 둔다
    rest = parts.relative.split("/")
    if len(rest) < 2:
        return None   # 도메인 뿌리 파일(credits.md · *.pack.xml)은 형식 폴더 밖이다
    map_format: Mapping[str, str] = table["_formatFolders"]
    set_folder = set(table["_rawFolders"]) if is_raw else {*_collect_format_folders(table), *table["_exemptFolders"]}
    folder = rest[0]
    if folder not in set_folder:
        return f"{path}: '{folder}' 는 형식 폴더가 아니다 — {parts.domain} 의 첫 층은 {CONTENT_FOLDERS_FILE} 의 형식 폴더다"
    if folder == AUTOMATION_FOLDER and parts.kind != DEVELOPMENT:
        return f"{path}: 시나리오와 테스트 자료는 개발 전용 폴더 {LAYOUT.development_domain}/<도메인>/{AUTOMATION_FOLDER}/ 에 둔다 — 배포 콘텐츠에 섞지 않는다"
    if is_raw or folder in table["_exemptFolders"]:
        return None
    if folder in table["_importFolders"]:
        return None   # 임포트 원본 · 산출물의 곁 파일 접미사는 형식 폴더를 말하지 않는다
    name = rest[-1].lower()
    suffix = max((key for key in map_format if name.endswith(key)), key=len, default="")
    if suffix:
        return None if map_format[suffix] == folder else f"{path}: '{suffix}' 는 {map_format[suffix]}/ 에 둔다(지금 {folder}/)"
    parts = name.split(".")
    default_folder = table[DEFAULT_FORMAT_FOLDER_KEY]
    if len(parts) >= 3 and name.endswith(CHECKED_DOUBLE_EXTENSIONS) and folder != default_folder:
        return (f"{path}: 접미사 '.{'.'.join(parts[-2:])}' 는 {CONTENT_FOLDERS_FILE} 의 _formatFolders 에 줄이 없어 {default_folder}/ 에 둔다(지금 {folder}/) — "
                f"다른 형식 폴더에 둘 형식이면 그 폴더와 함께 한 줄 더한다")
    return None


def _find_game_list_problems(list_file: Iterable[str]) -> list[str]:
    """게임마다 프리셋(`Config/Game/<게임>.json`)과 콘텐츠 폴더(`Content/game/<게임 소문자>`)가 한 쌍인가. 게임이 둘 이상이면 id 로 색인하는 갈래가 보지 못하는 게임이 있다고 알린다."""
    list_file = list(list_file)
    set_preset = {path[len(DIR_RUNTIME_GAME_PRESET) + 1:-len(".json")].lower() for path in list_file if path.startswith(DIR_RUNTIME_GAME_PRESET + "/") and path.endswith(".json")}
    game_root = f"{CONTENT_FOLDER}/{LAYOUT.game.name}/"
    set_folder = {path[len(game_root):].split("/", 1)[0] for path in list_file if path.startswith(game_root)}
    # shortcut: 정체성 · 참조 · 층 갈래와 옮기기 도구는 에셋 id 로 색인해(`asset_guid.LAYOUT`) 빌드가 고른 게임만 본다. 두 번째 게임을 더할 때 게임마다 돌게 고치고 이 줄을 지운다.
    list_unchecked = [f"{DIR_RUNTIME_GAME_PRESET}/: 게임이 {len(set_preset)} 개다 — 정체성 · 참조 · 층 검사는 고른 게임({GAME_NAME})만 봐서 나머지 게임의 콘텐츠가 검사 없이 지난다. 그 갈래를 게임마다 돌게 고친다"
                      ] if len(set_preset) > 1 else []
    return ([f"{DIR_RUNTIME_GAME_PRESET}/: 게임 '{name}' 의 콘텐츠 폴더 {game_root}{name} 이 없다" for name in sorted(set_preset - set_folder)]
            + [f"{game_root}{name}: 게임 프리셋 {DIR_RUNTIME_GAME_PRESET}/<게임>.json 이 없다" for name in sorted(set_folder - set_preset)] + list_unchecked)


class PlacementPart(RulePart):
    """Content 배치 — 경로만 보므로 파일을 읽지 않고 `evaluate` 에서 판정한다. 이전 중인 옛 자리는 기준선(`AssetsBaseline.json`)이 들고, 옮길 때마다 `--ratchet` 으로 줄인다."""

    key = PLACEMENT

    def find_problems(self, list_path: list[str]) -> dict[str, str]:
        table = read_table(self.root, CONTENT_FOLDERS_FILE)
        list_layout = list_content_layouts(self.root)
        return {path: problem for path in list_path if (problem := _find_placement_problem(path, table, list_layout))}

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        list_path = scope.select((CONTENT_FOLDER,))
        map_problem = self.find_problems(list_path)
        baseline = Baseline.load(self.root, self.id)
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_change = baseline.find_changes({path: {PLACEMENT: 1} for path in map_problem}, list_path, map_old, (PLACEMENT,))
        # 기준선 밖의 새 자리는 자리 문제를, 옮겨서 규칙 안에 든 옛 자리는 기준선 낮추기를 낸다.
        list_problem = [map_problem[path] if count > limit else Baseline.describe_lowered(path, kind, limit, count, self.id)
                        for path, kind, limit, count in list_change]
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

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        list_path = [path for path in scope.select((CONTENT_FOLDER,)) if path.endswith(META_EXTENSION)]
        if not list_path:
            return []
        set_word, set_known = _make_name_words(read_table(self.root, NAMING_WORDS_FILE))
        set_single = {word for key, list_word in read_table(self.root, CONTENT_FOLDERS_FILE)["_singleWords"].items() if key != "_comment" for word in list_word}
        joined = _make_joined_pattern(set_word)
        map_token = {path: list_token for path in list_path if (list_token := _find_joined_words(path, set_known | set_single, joined))}
        map_text = read_staged_texts(self.root, list(map_token))
        return [f"{path.removesuffix(META_EXTENSION)}: 이름의 '{token}' 은 붙여 쓴 낱말이다 — `move-asset` 으로 낱말을 `_` 로 나눈다(한 낱말이면 {CONTENT_FOLDERS_FILE} 의 _singleWords)"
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
    if target.kind == SOURCE:
        return None
    if source.kind == AUTHORED and target.kind == DEVELOPMENT:
        return f"{source.domain} 은 개발 전용 {target.domain} 을 가리키지 않는다 — 배포 콘텐츠에 없다"
    list_lower = table["_development" if source.kind == DEVELOPMENT else "_authored"][source.layer.split("/", 1)[0]]
    if target.layer == source.layer or target.layer.split("/", 1)[0] in list_lower:
        return None
    return f"{source.domain} 은 {target.domain} 을 가리키지 않는다(자기와 {' · '.join(list_lower) or '없음'} 만) — 가리키는 쪽을 높은 도메인으로 옮기거나 가리키는 것을 {source.domain} 로 옮긴다"


class LayerPart(RulePart):
    """층 사이 참조 방향 — 경로 참조와 GUID 참조를 모두 본다(`ContentFolders.json` 의 `_layerReferences`). 위반은 기준선 없이 바로 막는다."""

    key = "layers"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        if not scope.whole_repo:
            return []   # shortcut: 참조를 GUID 로 풀려면 저장소 전체 지도가 필요해 커밋 훅(스테이지 범위)에서는 건너뛴다. 묶음 검증의 `lint --all` 이 본다.
        if find_field_table(self.root) is None:
            print(f"[assets] 층 사이 참조 검사를 건너뜀: {MISSING_TABLE_MESSAGE}", flush=True)
            return []
        config = load_config(self.root)
        rules = load_rules(self.root)
        list_index = list(get_index_keys(self.root))
        list_referrer = [path for path in list_referrers(list_index, config, open_index_outputs(self.root, rules).summary, rules) if LAYOUT.is_asset_path(path)]
        map_text = read_staged_texts(self.root, list_referrer)
        map_guid = {guid: asset_id for list_row in open_index_guid_rows(self.root, rules).map_fact.values() for guid, asset_id in list_row}
        table = read_table(self.root, CONTENT_FOLDERS_FILE)["_layerReferences"]
        list_problem: list[str] = []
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
                    list_problem.append(f"{path}: {target_id} — {problem}")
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


CATALOG_TABLE_FILE = "Content/engine/resource/settings/data_catalog_references.xml"


def _find_repeated_cooked_rows(map_root: Mapping[str, list[str]], table_text: str) -> list[str]:
    set_cooked = set(re.findall(r'<Cooked root="(\w+)"', table_text))
    return [f"{CATALOG_TABLE_FILE}: `<Cooked root=\"{root}\"/>` 줄을 지운다 — {path} 의 kXMLRootName 선언을 configure 가 쿠킹 루트로 굽는다(다시 적으면 겹친 줄이라 표가 읽히지 않는다)"
            for path, list_root in map_root.items() for root in list_root if root in set_cooked]


class CookedRootPart(RulePart):
    """`XMLCatalog` 프레임의 루트를 쿠킹 줄로 다시 적었는가. 프레임 루트는 선언(`kXMLRootName`)을 configure 가 엔진에 굽고(`generators/source_scan.py`), 표에 겹쳐 적은 줄은
    실행해야(표 읽기 오류) 드러난다. shortcut: 헤더의 선언만 본다(.cpp 안에 선언한 프레임은 지금 없다). 생기면 `suffixes` 에 더한다."""

    key = "cookedRoot"
    roots = ("Source/",)
    suffixes = (".h",)

    def inspect(self, file: SourceFile) -> list[str]:
        return read_xml_catalog_roots(file.text) or []   # 읽지 못한 선언은 configure 가 멈춘다

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        return _find_repeated_cooked_rows(found, read_text(self.root / CATALOG_TABLE_FILE) or "") if found else []

    def self_check(self) -> None:
        assert len(_find_repeated_cooked_rows({"a.h": ["A", "B"]}, '<Cooked root="A"/><Cooked root="Chart"/>')) == 1
        assert read_xml_catalog_roots('    static constexpr const utf8* kXMLRootName = "A";\n * static constexpr const utf8* kXMLRootName = "Doc";\n') == ["A"]
        assert read_xml_catalog_roots("    static constexpr const utf8* kXMLRootName = kOther;\n") is None


class StructurePart(RulePart):
    """형식 폴더 안의 모양 — 이름은 `ContentFolders.json` 의 `_layout` 표에서 온다. 기준선 없이 바로 막는다."""

    key = "structure"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        if not scope.touches((CONTENT_FOLDER,)) and not scope.whole_repo:
            return []
        map_key = get_index_keys(self.root)
        list_path = [path for path in map_key if path.startswith(f"{CONTENT_FOLDER}/") and path.endswith((MINIGAMES_SUFFIX, SCENE_META_SUFFIX))]
        list_layout = list_content_layouts(self.root)
        facts = open_facts(self.root, "assets-minigame-folders", [__file__, str(self.root / CONTENT_FOLDERS_FILE)], list_path, lambda path, text: _list_map_tokens(path, text, list_layout),
                           map_key=map_key, read_texts=lambda list_stale: dict(read_staged_texts(self.root, list_stale)), contribute=lambda _, list_token: list_token)
        table = read_table(self.root, CONTENT_FOLDERS_FILE)
        # 묶음은 게임마다 따로다. 공용 도메인의 문제는 게임 수만큼 나오므로 한 번씩만 남긴다.
        return list(dict.fromkeys(problem for layout in list_layout
                                  for problem in _find_structure_problems(map_key.keys(), _collect_minigame_folders(facts.summary.keys(), layout), table, layout)))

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

        def find_problems(*list_path: str) -> list[str]:
            return _find_structure_problems({name for path in list_path for name in (path, path + META_EXTENSION)}, set_bundle, table, LAYOUT)

        raw, dlc, dlc_raw = "Content/game/hub/raw/", f"Content/{LAYOUT.dlc_parent}/winter/", f"Content/{LAYOUT.dlc_parent}/winter/raw/"
        list_pass = [resource + "maps/farm/farm.scene.xml", resource + "textures/farm/a.png", resource + "textures/vfx_sheets/a.png", dev + "maps/rendering/a.scene.xml", automation + "farm/a.scenario.xml", automation + "rendering/a.scenario.xml",
                     automation + "testbed/load/a.scenario.xml", "Content/common/resource/sounds/kenney/ui/a.ogg", raw + "models/farm/kenney/city/a.glb", raw + "dev/textures/anything/a.png",
                     dlc + "resource/maps/farm/b.scene.xml", dlc + "resource/textures/winter/a.png", dlc_raw + "textures/winter/a.png", dlc + "dev/automation/farm/a.scenario.xml"]
        assert find_problems(*list_pass) == [], find_problems(*list_pass)
        for path in (raw + "textures/stray/a.png", dlc + "resource/textures/stray/a.png", dlc_raw + "models/summer/a.glb"):   # 원본 · DLC 뿌리도 본편과 같은 묶음 이름을 쓴다
            assert len(find_problems(path)) == 1, (path, find_problems(path))
        assert len(find_problems(resource + "maps/farm/farm.scene.xml", resource + "maps/farm/deep/b.scene.xml")) == 1   # 파일과 하위 폴더가 섞였다
        for path in (resource + "textures/farm/maps/a.png",                   # 형식 폴더 이름의 하위 폴더
                     "Content/common/raw/textures/kenney_ui/a.png",           # <배포처>_<팩>
                     "Content/common/resource/sounds/kenney/a.ogg",           # 팩 폴더가 없는 소리
                     "Content/common/resource/textures/test/a.png",           # 배포 도메인의 시험 자료
                     resource + "textures/stray/a.png",                       # 묶음도 표의 이름도 아닌 폴더
                     resource + "maps/stray/stray.scene.xml",                 # 정의 없는 maps 폴더
                     dev + "maps/stray/a.scene.xml", dev + "maps/rendering/deep/a.scene.xml", automation + "stray/a.scenario.xml", automation + "testbed/a.scenario.xml"):
            assert len(find_problems(path)) == 1, (path, find_problems(path))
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
    if found is None or parts is None or parts.kind != AUTHORED or not _is_game_layer(parts, found[0]) or (meta := parse_meta(text)) is None:
        return []   # 깨진 .meta 는 정체성 검사가 알린다
    rest = parts.relative.split("/")
    return [f"{meta[0]} {found[0].game.folder} {rest[1]}"] if rest[0] == MAP_FOLDER and len(rest) > 2 else []


def _collect_minigame_folders(set_token: AbstractSet[str], game_layout: ContentLayout) -> set[str]:
    """게임 @p game_layout 의 미니게임 묶음 이름 — 정의의 `map` 이 가리키는 그 게임 · DLC 의 배포 맵의 `maps/<폴더>`(`_list_map_tokens` 의 토큰에서)."""
    return {row[2] for row in (token.split(" ") for token in set_token) if len(row) == 3 and row[1] == game_layout.game.folder and row[0] in set_token}


def _find_structure_problems(set_index: AbstractSet[str], set_minigame_folder: AbstractSet[str], table: Mapping[str, Any], game_layout: ContentLayout) -> list[str]:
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
    list_problem = [f"{path}: '{name}' 폴더는 없앴다 — {retired[name]}" for path in sorted(set_index)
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
        if parts.kind == AUTHORED and (name := next((name for name in list_middle if name in layout["_testFolders"]), None)) is not None:
            list_reason.append(f"배포 도메인에 시험 자료 폴더 '{name}' 를 두지 않는다 — {LAYOUT.development_domain}/<도메인>/ 으로 옮긴다")
        is_shipped_root = parts.kind == AUTHORED or (parts.kind == SOURCE and not parts.is_development)   # 개발 전용과 그 원본은 주제 · 기능 폴더를 쓴다
        if is_shipped_root and _is_game_layer(parts, game_layout) and list_middle and list_middle[0] not in set_bundle and list_middle[0] != parts.layer.partition("/")[2]:
            list_reason.append(f"'{list_middle[0]}' 는 미니게임 묶음(*.minigames.xml 의 맵이 든 maps/ 폴더)이 아니다 — 여럿이 쓰는 묶음이면 {CONTENT_FOLDERS_FILE} 의 _layout._gameFolders 에 적는다"
                               "(DLC 는 자기 이름의 폴더도 쓴다)")
        if parts.kind == DEVELOPMENT and folder == MAP_FOLDER and (len(list_middle) != 1 or list_middle[0] not in layout["_topics"]):
            list_reason.append(f"개발 전용 맵은 `maps/<주제>/` 바로 아래에 둔다(주제: {' · '.join(layout['_topics'])})")
        if folder == AUTOMATION_FOLDER and path.endswith(".scenario.xml"):
            group = list_middle[0] if list_middle else ""
            if group == "testbed" and len(list_middle) < 2:
                list_reason.append(f"{AUTOMATION_FOLDER}/testbed/ 에는 실행 방식의 하위 폴더만 둔다 — 시나리오는 그 미니게임 묶음이나 주제 폴더로 옮긴다")
            elif group not in set_bundle and group not in layout["_topics"] and group not in layout["_scenarioGroups"]:
                list_reason.append(f"시나리오 폴더 '{group}' 가 미니게임 묶음도 주제(_layout._topics)도 아니다")
        list_problem += [f"{path}: {reason}" for reason in list_reason]
    return list_problem + [f"{map_file[folder]}: {folder}/ 에 파일과 하위 폴더가 섞여 있다 — 파일을 주제 하위 폴더로 옮긴다" for folder in sorted(set_parent & map_file.keys())]


class PackManifestPart(RulePart):
    """팩 매니페스트의 `<Data>` 줄 — 차례(owner 없는 줄이 먼저, owner · kind 순)와, `kind` 가 가리키는 파일의 접미사와 같은가."""

    key = "packManifest"
    roots = (f"{CONTENT_FOLDER}/",)
    suffixes = (MANIFEST_SUFFIX,)

    def inspect(self, file: SourceFile) -> dict[str, Any]:
        return {"sorted": sort_data_lines(file.text) == file.text, "rows": [(row.get("kind", ""), row.get("asset", "")) for row in read_data_rows(file.text)]}

    def evaluate(self, scope: LintScope, found: Mapping[str, Any]) -> list[str]:
        list_problem = [f"{path}: <Data> 줄이 owner(없으면 앞) · kind 순이 아니다 — `py -3 -m Scripts sort-pack-manifest`" for path, fact in found.items() if not fact["sorted"]]
        if not scope.whole_repo:
            return list_problem   # shortcut: GUID 를 파일로 풀려면 저장소 전체 지도가 필요해 커밋 훅에서는 차례만 본다. 묶음 검증의 `lint --all` 이 본다.
        map_guid = {guid: asset_id for list_row in open_index_guid_rows(self.root, load_rules(self.root)).map_fact.values() for guid, asset_id in list_row}
        return list_problem + [problem for path, fact in found.items() for problem in _find_kind_problems(path, fact["rows"], map_guid)]

    def self_check(self) -> None:
        text = '<ContentPack>\n  <Depends pack="b"/>\n  <Data kind="z" owner="a" asset="1"/>\n  <Data kind="b" owner="a" asset="2"/>\n  <Data kind="y" asset="3"/>\n</ContentPack>\n'
        assert sort_data_lines(text) == '<ContentPack>\n  <Depends pack="b"/>\n  <Data kind="y" asset="3"/>\n  <Data kind="b" owner="a" asset="2"/>\n  <Data kind="z" owner="a" asset="1"/>\n</ContentPack>\n'
        map_guid = {"1": "game/definitions/a/a.monsters.xml", "2": "game/definitions/flags.xml"}
        assert _find_kind_problems("p", [("monsters", "1"), ("flags", "2"), ("appearance", "")], map_guid) == []
        assert len(_find_kind_problems("p", [("MonsterCatalog", "1")], map_guid)) == 1


def _find_kind_problems(path: str, list_row: Iterable[tuple[str, str]], map_guid: Mapping[str, str]) -> list[str]:
    """`kind` 는 가리키는 파일의 접미사(`a.monsters.xml` → `monsters`)다. 폴더 줄 · 끊어진 GUID 는 다른 검사가 본다."""
    list_problem = []
    for kind, guid in list_row:
        name = map_guid.get(guid, "").rsplit("/", 1)[-1]
        if name and kind != name.split(".")[-2]:
            list_problem.append(f"{path}: kind '{kind}' 가 파일 접미사 '{name.split('.')[-2]}'({name})와 다르다 — 종류 이름은 접미사 하나로 쓴다(코드의 kDataKind 도 함께)")
    return list_problem


class AssetsRule(LintRule):
    id = "assets"
    group = "참조"
    blocks = "에셋 정체성 결함(곁 .meta · GUID 겹침 · HEAD 경로의 GUID 바뀜 · 대문자 이름) · 끊어진 에셋 경로 · 옮긴 에셋의 옛 id · 곁 .meta 가 있는 에셋을 경로로 적은 참조 · 형식 폴더 · 소유자 층 밖의 Content 자리 · 낱말을 붙여 쓴 이름 · 층을 거슬러 가리키는 참조(engine → common, common → 게임 팩, 선언 없는 팩 → 팩) · 형식 폴더 안의 모양(섞임 · 묶음 · 주제 · 배포처/팩) · 팩 매니페스트의 <Data> 차례와 kind"
    why_not_type = ("정체성은 곁 .meta 의 글이라 형식이 말하지 못하고, 글로 남는 참조(CMake · 명령 줄 · 정체성 없는 폴더 · 작업 사본)가 있는지도 형식이 말하지 못한다"
                    "(고치는 것은 `asset-ids --fix` · `move-asset`). 에셋 자리는 파일 경로라 형식이 말하지 못한다")
    tables = ("Baseline",)
    inputs = ("Config/Dev/AssetIdentity.json", "Config/Dev/AssetReferenceFields.json", CONTENT_FOLDERS_FILE, CATALOG_TABLE_FILE)
    parts = (IdentityPart, ReferencePart, PlacementPart, SnakeCasePart, LayerPart, CookedRootPart, StructurePart, PackManifestPart)
    caches_inspect = True   # inspect 하는 갈래는 cookedRoot 하나이고 헤더 글만 본다. 저장소 전체 실행이 Source 헤더를 매번 다시 읽었다
    baseline_comment = ("Content 배치 이전 기준선(assets 의 placement) — ContentFolders.json 규칙 밖에 있는 옛 자리. 옮기면 `py -3 -m Scripts lint assets --ratchet` 으로 줄을 지운다. "
                        "새 줄을 더하지 않는다(새 파일은 규칙 자리에 둔다).")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """배치는 경로만 보므로 `inspect` 결과가 아니라 범위의 경로로 센다."""
        part = next(part for part in self.list_part if isinstance(part, PlacementPart))
        return {path: {PLACEMENT: 1} for path in part.find_problems(scope.select((CONTENT_FOLDER,)))}
