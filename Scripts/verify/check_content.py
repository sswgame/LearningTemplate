"""
Scripts/verify/check_content.py

콘텐츠 폴더(`Content/`)의 규칙(docs/agents/FolderLayout.md "5 콘텐츠")을 보는 명령 하나.

  py -3 -m Scripts check-content             # 저장소 전체(묶음 검증)
  py -3 -m Scripts check-content --staged    # 커밋 훅: 스테이지된 파일과 그 짝만. `lint`(인자 없음)가 끝에서 부른다
  py -3 -m Scripts check-content --ratchet   # 기준선(`Scripts/lint/tables/CheckContentBaseline.json`)을 줄어든 만큼 낮춘다

갈래(`ContentRule.parts`)와 고치는 길:

1. 정체성(`identity`): 짝 없는 .meta · .meta 없는 파일, GUID 겹침, HEAD 경로의 GUID 바뀜, 대문자 파일 · 폴더 이름. 판정 · 고치기는 `assets/asset_guid.py`,
   고치는 명령은 `py -3 -m Scripts asset-ids --fix`.
2. 참조(`references`): 끊어진 에셋 경로 · 옮긴 에셋의 옛 id(지우거나 옮긴 에셋을 가리키던 다른 파일도), 시나리오가 연 폴더에 없는 에셋 이름, 곁 .meta 가 있는 에셋을 `guid:` 대신 경로로 적은 경로 칸 · 글 칸.
   칸 읽기 · 풀기는 `assets/asset_reference_scan.py`, 옮기는 명령은 `py -3 -m Scripts move-asset`, 경로로 적은 참조를 `guid:` 로 고쳐 쓰는 명령은 `py -3 -m Scripts asset-ids --rewrite-references`.
3. 자리(`placement`): `ContentFolders.json` 의 도메인 · 종류 · 형식 폴더 밖의 파일, 게임 프리셋과 게임 폴더의 짝.
4. 이름(`snakeCase`): 낱말을 `_` 없이 붙여 쓴 파일 · 폴더 이름. 낱말은 이름 표(`NamingWords.json`)로 나누고 한 낱말은 `ContentFolders.json` 의 `_singleWords` 에 적는다.
5. 층(`layers`): 낮은 도메인이 높은 도메인을, 배포 콘텐츠가 개발 전용을 가리키는 참조.
6. 폴더 모양(`structure`): 파일과 하위 폴더의 섞임, 형식 폴더와 겹치는 하위 폴더 이름, `<배포처>/<팩>` 두 단, 배포 도메인의 시험 자료, 미니게임 묶음 · 주제가 아닌 폴더, 없앤 폴더 이름(산출물도 본다).
   이름은 `ContentFolders.json` 의 `_layout` 에서 온다. 묶음은 게임마다 모으고(`list_content_layouts`), 그 게임과 DLC 의 배포 · 원본 뿌리가 같은 묶음 이름을 쓰는지 본다.
7. 팩 매니페스트(`packManifest`): `<Data>` 줄의 차례와 같은 (종류 = 파일 접미사, owner) 두 줄. 차례는 `py -3 -m Scripts sort-pack-manifest` 가 고친다.
8. 컴포넌트 키(`componentKeys`): 씬 · 프리팹의 컴포넌트 지역 id(`_localID`)와 그것을 가리키는 키(`#<16진>`, C++ `ComponentStableKey`). 한 오브젝트 안의 겹친 id,
   같은 부모 아래 중첩 프리팹 노드의 겹친 `localID`, 없는 컴포넌트를 가리키는 부착 키 · 컴포넌트 핸들 · 프리팹 덮어쓰기 키. 손 · 병합으로 id 하나가 바뀐 파일을 커밋 전에 잡는다.
9. 출처(`credits`): `credits.md` 에 없는 에셋, 출처 · 라이선스 URL · SHA-256 · 날짜가 빠진 줄, 허용 표(`CheckContent.json`) 밖의 라이선스.
10. 압축(`compressedSources`): 압축해 두는 확장자(`DevConfig.json` 의 `_listCompressedExtension`)인데 날 파일로 커밋한 원본. 고치는 명령은 `App --compress-sources`.
11. 현지화: 표에서 다시 쓴 글과 다른 현지화 파일(`assets/rewrite_localization.py`). 고치는 명령은 `py -3 -m Scripts rewrite-localization`.

임포트 산출물이 원본보다 낡았는지는 지은 App 만 안다. 그것은 ctest `ToolCheck.imports`(`App --check-textures --check-models --check-heightfields`)가 묶음 검증의 gpu-release 단계에서 본다.
셰이더 글은 코드라 린트 `shaders` 가 본다.
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import re
import zlib
from typing import AbstractSet, Any, Iterable, Mapping
from xml.etree import ElementTree

from common.command_output import Problem, Severity, output
from common.comment_text import CODE_FENCE, CODE_SPAN
from common.config_file import require_table, require_value
from common.content_layout import AUTHORED, AssetIDParts, ContentLayout, DEVELOPMENT, LAYOUT, SOURCE, find_layout_of, list_content_layouts, load_content_layout
from common.cpp_text import get_line_of
from common.host_platform import PLATFORM_FOLDER_RULE, list_platform_names
from common.key_tables import ScriptMember
from common.project_constants import CONTENT_FOLDERS_FILE, DEV_CONFIG_FILE, DIR_CONFIG, DIR_RUNTIME_GAME_PRESET, GAME_NAME
from common.repo_index import (Facts, LintScope, digest_file, expand_facts, fold_facts, get_index_digest, get_index_keys, list_repo_files, make_staged_scope, make_whole_scope, open_facts,
                               read_staged_renames)
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from assets.asset_guid import (CONTENT_FOLDER, GUID_LENGTH, META_EXTENSION, RULES_PATH, add_identity_redirect, collect_issues, create_guid, find_asset_id, find_base_asset_id,
                               find_staged_asset_guid_problems, is_compressed_source, is_extracted_source, is_guid, iterate_imported_sources, list_worktree_ids, load_rules,
                               make_meta_text, make_output_guid, make_output_id, make_source_disk_path, open_index_guid_rows, open_index_outputs, parse_meta, read_output_ids,
                               read_worktree_texts)
from assets.asset_reference_scan import (CONFIG_PATH, FieldConfig, MISSING_TABLE_MESSAGE, Reference, collect_pattern_problems, collect_reference_problems,
                                         collect_undeclared_problems, extract_config_patterns, extract_references, find_field_table, find_path_reference_problems,
                                         find_undeclared_path_values, is_checked_path, is_config_referrer, list_pattern_files, list_referrers, load_config,
                                         make_asset_set, needs_guid_reference, read_staged_texts, rewrite_path_references)
from assets.pack_files import MANIFEST_SUFFIX, read_data_rows, sort_data_lines
from assets.rewrite_localization import find_localization_problems
from lint.lint import add_rule_modes, run_rule, run_rules
from lint.lint_rule import Baseline, LintRule, RulePart, SourceFile, find_rules, read_table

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
        (규칙 파일이 바뀌면 `inputs` 가 저장소 전체로 돌린다. 빌드가 표를 바꾼 뒤의 전체 검사는 묶음 검증이 Release 빌드 뒤 다시 부르는 `check-content` 다).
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


def _find_platform_problem(path: str, list_layout: tuple[ContentLayout, ...], set_platform: AbstractSet[str], set_index: AbstractSet[str]) -> Problem | None:
    """
    플랫폼이 덮는 파일(`<도메인 폴더>/platform/<플랫폼>/…`)만의 문제(덮는 파일이 아니거나 없으면 None). 형식 폴더 · 접미사는 기본 파일과 같은 규칙이 본다(`_find_placement_problem`).
    기본 파일이 없으면 다른 플랫폼에서 id 가 풀리지 않는다 — 쿠킹도 같은 이유로 멈춘다(C++ `AssetPaths::collectPlatformFiles`).
    """
    found = next((found for layout in list_layout if (found := layout.split_platform_path(path)) is not None), None)
    if found is None:
        return None
    platform, base_path = found
    if platform not in set_platform:
        return Problem(f"'{platform}' 는 플랫폼 이름({' · '.join(sorted(set_platform))}, {PLATFORM_FOLDER_RULE.as_posix()} 의 표를 소문자로)이 아니다 — 어느 빌드도 읽지 않는다", path)
    if path.endswith(META_EXTENSION):
        return Problem("플랫폼이 덮는 파일은 제 정체성을 두지 않는다 — 기본 파일의 .meta 하나가 그 id 의 것이다", path)
    if any(layout.find_path_type(base_path) == SOURCE for layout in list_layout):
        return Problem(f"임포트 원본({LAYOUT.source_domain}/)은 플랫폼마다 나누지 않는다 — 산출물 자리의 파일을 덮는다", path)
    return None if base_path in set_index else Problem(f"덮을 기본 파일 {base_path} 가 없다 — 다른 플랫폼에서 이 에셋 id 가 풀리지 않는다", path)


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


class BaselinePart(RulePart):
    """지금 어긋난 것을 기준선이 드는 갈래 — 새로 어긋난 것만 막고, 고치면 `--ratchet` 으로 줄인다."""

    categories: tuple[str, ...]   # 기준선의 종류(갈래끼리 겹치지 않는다)

    def find_problems(self, scope: LintScope) -> Mapping[str, Mapping[str, list[Problem]]]:
        """본 파일마다(어긋난 것이 없으면 빈 표) 종류 → 문제."""
        raise NotImplementedError(f"{self.id}.{self.key}: find_problems 를 채운다")

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        map_problem = self.find_problems(scope)
        map_old = read_staged_renames(self.root, scope) if map_problem else {}
        list_problem: list[Problem] = []
        for path, category, limit, count in Baseline.load(self.root, self.id).find_changes(_count_problems(map_problem), map_problem, map_old, self.categories):
            if count < limit:
                list_problem.append(Baseline.describe_lowered(path, category, limit, count, self.id))
            else:
                if limit > 0:
                    list_problem.append(Problem(f"{category} {limit} -> {count} — 늘었다, 새로 더한 것을 고친다", path))
                list_problem += map_problem[path][category]
        return list_problem


def _count_problems(map_problem: Mapping[str, Mapping[str, list[Problem]]]) -> dict[str, dict[str, int]]:
    """`BaselinePart.find_problems` 의 결과를 기준선의 꼴(파일 → 종류 → 수)로."""
    return {path: {category: len(list_line) for category, list_line in map_category.items()} for path, map_category in map_problem.items() if map_category}


class PlacementPart(BaselinePart):
    """Content 배치 — 경로만 본다."""

    key = PLACEMENT
    categories = (PLACEMENT,)

    def find_problems(self, scope: LintScope) -> dict[str, dict[str, list[Problem]]]:
        list_path = scope.select((CONTENT_FOLDER,))
        if not list_path:
            return {}
        table = read_table(self.root, CONTENT_FOLDERS_FILE)
        list_layout = list_content_layouts(self.root)
        has_platform_path = any(layout.split_platform_path(path) is not None for path in list_path for layout in list_layout)
        set_platform = {name.lower() for name in list_platform_names(self.root)} if has_platform_path else set()
        set_index = get_index_keys(self.root).keys()
        return {path: {PLACEMENT: [problem]} if (problem := _find_platform_problem(path, list_layout, set_platform, set_index) or _find_placement_problem(path, table, list_layout)) else {}
                for path in list_path}

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        list_problem = super().evaluate(scope, found)
        if scope.whole_repo or scope.touches((CONTENT_FOLDERS_FILE,)):
            list_problem += _find_default_row_problems(read_table(self.root, CONTENT_FOLDERS_FILE))
        if scope.whole_repo:
            list_problem += Baseline.load(self.root, self.id).list_missing(set(scope.list_file)) + _find_game_list_problems(scope.list_file)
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
        # 플랫폼이 덮는 파일은 기본 파일과 같은 자리 규칙을 따르고, 표에 있는 플랫폼과 같은 도메인의 기본 파일이 있어야 한다.
        set_platform = {name.lower() for name in list_platform_names(self.root)}
        set_index = {"Content/game/hub/resource/maps/p/a.scene.xml", "Content/game/hub/dlc/winter/resource/maps/a.scene.xml", "Content/game/hub/raw/textures/p/a.png", "Content/game/hub/resource/input/a.scene.xml"}
        for path, is_good in (("Content/game/hub/platform/android/resource/maps/p/a.scene.xml", True), ("Content/game/hub/dlc/winter/platform/android/resource/maps/a.scene.xml", True),
                              ("Content/game/hub/platform/Android/resource/maps/p/a.scene.xml", False), ("Content/game/hub/platform/console/resource/maps/p/a.scene.xml", False),
                              ("Content/game/hub/platform/android/resource/maps/a.scene.xml", False), ("Content/common/platform/android/resource/maps/p/a.scene.xml", False),
                              ("Content/game/hub/platform/android/resource/maps/p/a.scene.xml.meta", False), ("Content/game/hub/platform/android/raw/textures/p/a.png", False),
                              ("Content/game/hub/platform/android/resource/input/a.scene.xml", False), ("Content/game/hub/platform/readme.md", False)):
            problem = _find_platform_problem(path, (LAYOUT,), set_platform, set_index) or _find_placement_problem(path, table)
            assert (problem is None) == is_good, (path, problem)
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
            return []   # shortcut: 참조를 GUID 로 풀려면 저장소 전체 지도가 필요해 커밋 훅(스테이지 범위)에서는 건너뛴다. 묶음 검증의 저장소 전체 실행이 본다.
        if find_field_table(self.root) is None:
            return [Problem(f"층 사이 참조 검사를 건너뜀: {MISSING_TABLE_MESSAGE}", severity=Severity.WARNING)]
        config = load_config(self.root)
        rules = load_rules(self.root)
        list_index = list(get_index_keys(self.root))
        list_referrer = [path for path in list_referrers(list_index, config, open_index_outputs(self.root, rules).summary, rules) if path.startswith(f"{CONTENT_FOLDER}/")]
        map_text = read_staged_texts(self.root, list_referrer)
        map_guid = {guid: asset_id for list_row in open_index_guid_rows(self.root, rules).map_fact.values() for guid, asset_id in list_row}
        table = read_table(self.root, CONTENT_FOLDERS_FILE)["_layerReferences"]
        list_problem: list[Problem] = []
        for path, text in map_text.items():
            asset_id = find_base_asset_id(path) or path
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
            return list_problem   # shortcut: GUID 를 파일로 풀려면 저장소 전체 지도가 필요해 커밋 훅에서는 차례만 본다. 묶음 검증의 저장소 전체 실행이 본다.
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
    그때는 이미 커밋된 뒤다. 프리팹을 건너는 판정은 그 프리팹이 범위에 있을 때만 한다 — 커밋 훅은 바뀐 파일만 주므로 프리팹만 고친 커밋은 묶음 검증의 저장소 전체 실행이 잡는다.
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


CREDITS_SUFFIX = "/credits.md"
SOURCE_LIST_SUFFIX = ".sources.json"   # 묶음마다 원본 주소와 파일별 해시를 드는 목록 — 여기 해시가 있는 묶음은 credits 줄에 다시 적지 않아도 된다
#: 임포트하지 않고 그대로 읽는 받은 파일. 원본 폴더(`raw/`) 밖에서도 출처 줄이 있어야 한다. 글 에셋과 산출물(`.dds` · `.mesh`)은 저장소가 만든 것이라 보지 않는다.
DIRECT_SOURCE_SUFFIXES = (".ogg", ".wav", ".mp3", ".flac", ".ttf", ".otf")
CREDIT_SOURCE, CREDIT_LICENSE, CREDIT_HASH, CREDIT_DATE, UNCREDITED = "creditSource", "creditLicense", "creditHash", "creditDate", "uncredited"
MAP_CREDIT_LABEL = {CREDIT_SOURCE: "출처 URL", CREDIT_LICENSE: "라이선스 URL", CREDIT_HASH: "SHA-256", CREDIT_DATE: "받은 날짜"}

_CREDIT_HEADING = re.compile(r"(#+) ")
_CREDIT_SEPARATOR = re.compile(r"\|[-:| ]+\|\s*")
_CREDIT_URL = re.compile(r"https?://[^\s<>)|]+")
_LICENSE_URL = re.compile(r"licen[cs]e|publicdomain|creativecommons\.org|ofl", re.I)
_CREDIT_HASH = re.compile(r"(?<![0-9a-f])[0-9a-f]{64}(?![0-9a-f])")
_CREDIT_DATE = re.compile(r"\b20\d\d-\d\d-\d\d\b")
_OWN_OR_REFERENCE = re.compile(r"이 저장소|저장소의 `|credits\.md|(?<!\w)위 ")   # 주소가 없는 줄에서: 저장소가 만든 것이거나 출처를 적은 다른 줄을 가리킨다


def _expand_braces(token: str) -> list[str]:
    match = re.search(r"\{([^{}]*)\}", token)
    return [token] if match is None else [name for option in match[1].split(",") for name in _expand_braces(token[:match.start()] + option.strip() + token[match.end():])]


def _list_asset_patterns(text: str, domain: str, folder: str) -> list[str]:
    """글의 코드 조각이 가리키는 에셋 id 글롭. 도메인으로 시작하지 않는 경로는 그 credits 의 도메인 @p domain 아래이거나 앞 조각에서 줄여 쓴 것이고, 이름뿐이면 앞 조각의 폴더(처음은 @p folder)에 있다."""
    list_pattern: list[str] = []
    for span in CODE_SPAN.findall(text):
        for token in _expand_braces(re.sub(r"<[^<>]*>", "*", span.strip()).lower()):
            if re.search(r"[\s\"=]|//", token) or not re.search(r"[.*]", token.rsplit("/", 1)[-1]):
                continue   # 명령 · 주소 · 칸 이름 · 폴더(폴더째는 `폴더/*` 로 적는다)
            if LAYOUT.split_asset_id(token) is not None:
                list_pattern.append(token)
            elif "/" in token:
                list_pattern += [f"{domain}/{token}", f"*/{token}"]
            elif folder:
                list_pattern.append(f"{folder}/{token}")
            else:
                continue
            folder = next(pattern for pattern in list_pattern[::-1] if not pattern.startswith("*/")).rpartition("/")[0]
    return list_pattern


def _read_credits(path: str, text: str) -> dict[str, Any]:
    """
    credits.md 하나의 사실 — 에셋 표(첫 머리 칸이 `파일`)의 줄마다 [줄 번호, 첫 칸, 글롭, 빠진 종류], 라이선스 글 [줄 번호, 글], 표 밖 글이 가리키는 글롭.
    `##` 절의 제목과 표 앞 글에 적은 날짜 · 라이선스는 그 절의 줄 모두의 것이다. 첫 절(`#`)의 글은 여러 묶음의 설명이 섞여 있어 줄의 것으로 치지 않는다.
    shortcut: 표 없이 글로만 적은 절은 가리키는 파일만 읽고 빠진 칸은 보지 않는다, 그런 절이 늘면 올린다.
    """
    domain = (find_asset_id(path) or "").rpartition("/")[0]
    list_row: list[list[Any]] = []
    list_license: list[list[Any]] = []
    list_prose_pattern: list[str] = []
    intro, folder, header = "", "", None
    is_fenced = False
    list_line = text.split("\n")
    for index, line in enumerate(list_line):
        if CODE_FENCE.match(line):
            is_fenced = not is_fenced
        if is_fenced:
            continue
        if not line.startswith("|"):
            header = None
            heading = _CREDIT_HEADING.match(line)
            if heading is not None:
                intro, folder = line if len(heading[1]) > 1 else "", ""
            elif intro:
                intro += "\n" + line
                folder = folder or next((span.rpartition("/")[0].lower() for span in CODE_SPAN.findall(line) if span.startswith(f"{LAYOUT.source_domain}/")), "")
            list_prose_pattern += _list_asset_patterns(line, domain, folder)
            continue
        list_cell = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if header is None:
            header = list_cell if index + 1 < len(list_line) and _CREDIT_SEPARATOR.fullmatch(list_line[index + 1]) else []
            if header and header[0].startswith("파일"):
                folder = next((span.rpartition("/")[0].lower() for span in CODE_SPAN.findall(header[0])), folder)
                if "라이선스" not in header and intro:
                    list_license.append([index + 1, intro])
            continue
        if not header or not header[0].startswith("파일") or _CREDIT_SEPARATOR.fullmatch(line):
            continue
        list_pattern = _list_asset_patterns(list_cell[0], domain, folder)
        if "라이선스" in header:
            list_license.append([index + 1, list_cell[header.index("라이선스")] if header.index("라이선스") < len(list_cell) else ""])
        list_url = _CREDIT_URL.findall(line)
        list_missing: list[str] = []
        if list_url or _OWN_OR_REFERENCE.search(line) is None:
            common = f"{line}\n{intro}"
            map_written = {CREDIT_SOURCE: bool(list_url), CREDIT_LICENSE: any(_LICENSE_URL.search(url) for url in _CREDIT_URL.findall(common)),
                           CREDIT_HASH: _CREDIT_HASH.search(line) is not None, CREDIT_DATE: _CREDIT_DATE.search(common) is not None}
            list_missing = [category for category, is_written in map_written.items() if not is_written]
        list_row.append([index + 1, list_cell[0][:80], list_pattern, list_missing])
    return {"rows": list_row, "licenses": list_license, "patterns": list_prose_pattern}


def _read_source_list(path: str, text: str) -> dict[str, Any]:
    """`*.sources.json` 의 사실 — 모든 파일에 해시가 있는 묶음의 폴더 id 와, 묶음마다 [묶음 번째, 라이선스]."""
    domain = (find_asset_id(path) or "").rpartition("/")[0]
    list_pack = json.loads(text)["packs"]
    list_folder = [pack["folder"] if LAYOUT.split_asset_id(pack["folder"]) is not None else f"{domain}/{pack['folder']}" for pack in list_pack
                   if pack["files"] and all(_CREDIT_HASH.fullmatch(file.get("sha256", "")) for file in pack["files"])]
    return {"rows": [], "licenses": [[f"packs[{index}]", pack.get("license", "")] for index, pack in enumerate(list_pack)], "patterns": [], "hashed": list_folder}


def _read_credit_file(path: str, text: str) -> dict[str, Any]:
    return _read_source_list(path, text) if path.endswith(SOURCE_LIST_SUFFIX) else _read_credits(path, text)


CREDITED, HASHED = "credited:", "hashed:"   # 색인 요약의 토큰 머리


def _fold_credits(_: str, fact: Mapping[str, Any]) -> list[str]:
    return [CREDITED + pattern for pattern in {*fact["patterns"], *(pattern for row in fact["rows"] for pattern in row[2])}] + [HASHED + folder for folder in fact.get("hashed", ())]


def _make_license_pattern(list_name: Iterable[str]) -> re.Pattern[str]:
    """라이선스 이름의 정규식 — 이름 안의 `-` 는 빈칸으로 적어도 같다(`CC BY` · `CC-BY`)."""
    return re.compile(r"(?<![A-Za-z0-9])(?:" + "|".join(re.escape(name).replace(r"\-", "[- ]") for name in list_name) + r")(?![A-Za-z])")


def _find_license_problem(text: str, allowed: re.Pattern[str], banned: re.Pattern[str]) -> str | None:
    """라이선스 글의 문제(없으면 None). 괄호와 주소는 근거 설명이라 뺀다(`CC0 1.0(페이지의 OGA-BY · CC0 가운데 CC0)`). ` · ` 로 이은 것은 모두 허용이어야 한다."""
    stripped = re.sub(r"\([^()]*\)", "", re.sub(r"<[^<>]*>", "", text))
    if (found := banned.search(stripped)) is not None:
        return f"금지한 라이선스 '{found[0]}'"
    return None if all(allowed.search(part) for part in ([stripped] if "\n" in text else stripped.split(" · "))) else f"허용한 라이선스가 아니다('{stripped.strip()[:40]}')"


def _make_license_problem(path: str, where: int | str, message: str) -> Problem:
    """@p where 는 credits.md 의 줄 번호이거나 `*.sources.json` 의 묶음 자리(`packs[3]`)다. 자리는 줄 번호가 아니라 글에 적는다."""
    return Problem(message, path, where) if isinstance(where, int) else Problem(f"{where}: {message}", path)


def _needs_credit(path: str) -> bool:
    """출처 줄이 있어야 하는 파일인가 — 임포트 원본과 받은 그대로 읽는 파일."""
    asset_id = find_base_asset_id(path)
    parts = LAYOUT.split_asset_id(asset_id) if asset_id is not None else None
    if parts is None or "/" not in parts.relative or path.endswith((META_EXTENSION, ".json", ".xml")):
        return False   # 원본 옆의 글 파일(클립 이름 표 · 원본 목록)은 저장소가 쓴 것이다
    return parts.category == SOURCE or path.endswith(DIRECT_SOURCE_SUFFIXES)


def _list_credit_names(path: str) -> list[str]:
    """에셋 @p path 의 출처를 적는 id. 글 glTF 의 버퍼(`.bin`)는 그 `.gltf` 의 줄이 함께 말한다."""
    asset_id = (find_base_asset_id(path) or "").lower()
    return [asset_id, asset_id.removesuffix(".bin") + ".gltf"] if asset_id.endswith(".bin") else [asset_id]


class CreditsPart(BaselinePart):
    """에셋의 출처 기록 — 줄이 없는 에셋, 줄에 빠진 칸, 허용 밖의 라이선스(기준선 없이 막는다). 내용이 맞는지는 글이 말하지 못한다."""

    key = "credits"
    categories = (*MAP_CREDIT_LABEL, UNCREDITED)

    def open_credit_facts(self, scope: LintScope) -> Facts:
        list_path = [path for path in list_repo_files(self.root) if path.startswith(f"{CONTENT_FOLDER}/") and path.endswith((CREDITS_SUFFIX, SOURCE_LIST_SUFFIX))]
        set_path = set(list_path)
        return open_facts(self.root, "check-content-credits", [__file__, str(LAYOUT.table_path)], list_path, _read_credit_file, want=[path for path in scope.list_file if path in set_path], contribute=_fold_credits)

    def find_problems(self, scope: LintScope) -> dict[str, dict[str, list[Problem]]]:
        list_asset = [path for path in scope.select((CONTENT_FOLDER,)) if _needs_credit(path)]
        if not list_asset and not scope.touches((CONTENT_FOLDER,), (CREDITS_SUFFIX, SOURCE_LIST_SUFFIX)):
            return {}
        facts = self.open_credit_facts(scope)
        list_hashed = tuple(token.removeprefix(HASHED) + "/" for token in facts.summary if token.startswith(HASHED))
        # 글롭의 `*` 는 하위 폴더도 지난다 — 줄이 묶음 폴더째 말하는 꼴(`kaykit/*.glb`)이 많다
        credited = re.compile("|".join(fnmatch.translate(token.removeprefix(CREDITED)) for token in sorted(facts.summary) if token.startswith(CREDITED)) or r"(?!)")
        map_problem: dict[str, dict[str, list[Problem]]] = {
            path: {} if any(credited.match(name) for name in _list_credit_names(path)) else {UNCREDITED: [Problem("출처를 적은 credits.md 줄이 없다 — 그 도메인의 credits.md 에 파일 · 원본 · 라이선스 URL · SHA-256 · 날짜를 적는다", path)]}
            for path in list_asset}
        for path, fact in facts.map_fact.items():
            map_category = map_problem.setdefault(path, {})
            for line, asset, list_pattern, list_missing in fact["rows"]:
                is_hashed = bool(list_pattern) and all(pattern.startswith((*list_hashed, "*/")) for pattern in list_pattern)
                for category in list_missing:
                    if category != CREDIT_HASH or not is_hashed:
                        map_category.setdefault(category, []).append(Problem(f"빠진 칸 — {MAP_CREDIT_LABEL[category]}({asset})", path, line))
        return map_problem

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        list_problem = super().evaluate(scope, found)
        if not scope.touches((CONTENT_FOLDER,), (CREDITS_SUFFIX, SOURCE_LIST_SUFFIX)) and not scope.whole_repo:
            return list_problem
        table = self.read_table()
        allowed, banned = _make_license_pattern(table["_allowedLicenses"]), _make_license_pattern(table["_bannedLicenses"])
        return list_problem + [_make_license_problem(path, where, f"{problem} — 쓸 수 있는 것은 {self.rule.get_table()} 의 _allowedLicenses 뿐이다") for path, fact in self.open_credit_facts(scope).map_fact.items()
                               for where, text in fact["licenses"] if (problem := _find_license_problem(text, allowed, banned)) is not None]

    def self_check(self) -> None:
        sample_hash, source = "0a" * 32, f"{LAYOUT.source_domain}/common"
        text = (f"# 팩\n\n2026-01-01 에 <https://creativecommons.org/publicdomain/zero/1.0/> 을 확인했다. `{source}/models/noted.glb` 는 글로 적었다.\n\n| 파일 | 원본 | 라이선스 |\n|---|---|---|\n"
                f"| `{source}/models/a/*.glb` · `b.glb` · `textures/{{c,d}}.png` | A(<https://a.example/pack>), 2026-01-02, `{sample_hash}`, <https://a.example/LICENSE.txt> | CC0 1.0 |\n"
                "| `sounds/e/*.ogg` | E(<https://e.example>) | CC-BY 4.0 |\n| `f.png` | 이 저장소에서 생성 | 이 저장소 |\n| `g.png` | 손으로 받음 | MIT |\n\n"
                f"## 묶음(2026-01-03 받음)\n\n`{source}/models/h/` 다. CC0 1.0(<https://creativecommons.org/publicdomain/zero/1.0/>).\n\n| 파일 | 원본 | 원본 SHA-256 |\n| --- | --- | --- |\n"
                f"| `i.gltf` | <https://h.example/i> | `{sample_hash}` |\n| `j.gltf` | 위 묶음의 것 | - |\n\n| 이름 | 코드포인트 |\n| --- | --- |\n| `k.png` | 1 |\n")
        fact = _read_credits("Content/common/resource/credits.md", text)
        assert [row[3] for row in fact["rows"]] == [[], [CREDIT_LICENSE, CREDIT_HASH, CREDIT_DATE], [], [CREDIT_SOURCE, CREDIT_LICENSE, CREDIT_HASH, CREDIT_DATE], [], []], fact["rows"]
        assert fact["rows"][0][2] == [f"{source}/models/a/*.glb", f"{source}/models/a/b.glb", "common/textures/c.png", "*/textures/c.png", "common/textures/d.png", "*/textures/d.png"], fact["rows"][0]
        assert fact["rows"][4][2] == [f"{source}/models/h/i.gltf"] and fact["patterns"] == [f"{source}/models/noted.glb"], fact
        allowed, banned = _make_license_pattern(("CC0", "MIT", "이 저장소")), _make_license_pattern(("CC-BY", "NC"))
        assert [_find_license_problem(license_text, allowed, banned) is None for _, license_text in fact["licenses"]] == [True, False, True, True, True], fact["licenses"]
        for license_text, is_allowed in (("CC0 1.0(페이지의 OGA-BY 3.0 · CC0 가운데 CC0)", True), ("노드 CC0 1.0 · 모양 이 저장소", True), ("MIT (<https://a.example/CC-BY>, 고지는 아래)", True),
                                         ("CC0 · CC BY 4.0", False), ("CC0/CC-BY", False), ("CC0 · 알 수 없음", False), ("", False), ("SUMMIT", False)):
            assert (_find_license_problem(license_text, allowed, banned) is None) == is_allowed, license_text
        packs = {"packs": [{"folder": "sounds/e", "license": "CC0 1.0", "files": [{"sha256": sample_hash}]}, {"folder": f"{source}/x", "files": [{"name": "y"}]}]}
        source_list = _read_source_list("Content/common/resource/audio.sources.json", json.dumps(packs))
        assert source_list["hashed"] == ["common/sounds/e"] and source_list["licenses"] == [["packs[0]", "CC0 1.0"], ["packs[1]", ""]], source_list
        assert [_needs_credit(path) for path in ("Content/common/raw/models/a.glb", "Content/common/raw/models/a.glb.meta", "Content/common/resource/sounds/a.ogg", "Content/common/resource/models/a.mesh",
                                                      "Content/common/resource/credits.md", "Source/a.ogg")] == [True, False, True, False, False, False]
        assert _list_credit_names("Content/common/raw/models/a.bin") == [f"{source}/models/a.bin", f"{source}/models/a.gltf"] and len(_list_credit_names("Content/common/raw/models/a.glb")) == 1


UNCOMPRESSED = "uncompressed"
LFS_POINTER_HEAD = b"version https://git-lfs"
COMPRESS_PROBE_BYTES = 64 * 1024


class CompressedSourcePart(BaselinePart):
    """압축해 두는 확장자의 원본이 날 파일인가. 줄지 않는 내용은 `App --compress-sources` 도 그대로 두므로 앞부분을 zlib 로 줄여 보고 줄 때만 센다."""

    key = "compressedSources"
    categories = (UNCOMPRESSED,)

    def find_problems(self, scope: LintScope) -> dict[str, dict[str, list[Problem]]]:
        list_source = [path for path in scope.select((CONTENT_FOLDER,)) if (parts := LAYOUT.split_asset_id(find_asset_id(path) or "")) is not None and parts.category == SOURCE]
        if not list_source:
            return {}
        store = require_value(require_table(self.root / DEV_CONFIG_FILE), "_sourceStore", dict, self.root / DEV_CONFIG_FILE)
        list_extension = tuple(require_value(store, "_listCompressedExtension", list, self.root / DEV_CONFIG_FILE))
        map_problem: dict[str, dict[str, list[Problem]]] = {}
        for path in list_source:
            if not path.lower().endswith(list_extension):
                continue
            with (self.root / path).open("rb") as file:
                head = file.read(COMPRESS_PROBE_BYTES)
            if head.startswith(LFS_POINTER_HEAD):
                continue   # 받지 않은 LFS 파일 — 내용을 모르므로 기준선도 견주지 않는다
            is_raw = not is_compressed_source(head) and len(zlib.compress(head)) < len(head)
            map_problem[path] = {UNCOMPRESSED: [Problem("압축해 두는 확장자인데 날 파일이다 — `App --compress-sources` 로 압축해 커밋한다", path)]} if is_raw else {}
        return map_problem


class ContentRule(LintRule):
    id = "check-content"
    group = "참조"
    blocks = "콘텐츠 폴더 규칙(docs/agents/FolderLayout.md 5 절)에 어긋난 것"
    why_not_type = ("정체성은 곁 .meta 의 글이라 형식이 말하지 못하고, 글로 남는 참조(CMake · 명령 줄 · 정체성 없는 폴더 · 작업 사본)가 있는지도 형식이 말하지 못한다"
                    "(고치는 것은 `asset-ids --fix` · `move-asset`). 에셋 자리는 파일 경로이고 출처는 글이다")
    tables = ("", "Baseline")
    inputs = ("Config/Dev/AssetIdentity.json", "Config/Dev/AssetReferenceFields.json", CONTENT_FOLDERS_FILE, DEV_CONFIG_FILE)
    parts = (IdentityPart, ReferencePart, PlacementPart, SnakeCasePart, LayerPart, StructurePart, PackManifestPart, ComponentKeyPart, CreditsPart, CompressedSourcePart)
    caches_inspect = True   # inspect 하는 갈래는 팩 매니페스트와 씬 · 프리팹 글만 본다. 저장소 전체 실행이 같은 파일을 매번 다시 읽었다
    baseline_comment = ("check-content 의 기준선 — placement: ContentFolders.json 규칙 밖에 있는 옛 자리, creditSource · creditLicense · creditHash · creditDate: credits.md 줄에 빠진 칸, uncredited: 출처 줄이 없는 에셋, "
                        "uncompressed: 압축하지 않고 커밋한 원본. 고치면 `py -3 -m Scripts check-content --ratchet` 으로 줄을 지운다. 새 줄을 더하지 않는다.")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """기준선 갈래는 `inspect` 를 쓰지 않으므로 범위에서 다시 센다."""
        map_count: dict[str, dict[str, int]] = {}
        for part in self.list_part:
            if isinstance(part, BaselinePart):
                for path, counts in _count_problems(part.find_problems(scope)).items():
                    map_count.setdefault(path, {}).update(counts)
        return map_count


# ------------------------------------------------------------------------------
# 명령(`CheckContentCommand`) — 규칙 하나를 도는 길은 린트와 같다(`lint.run_rules` · `run_rule`).
# ------------------------------------------------------------------------------
class CheckContentCommand(Command):
    name = "check-content"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        mode = parser.add_mutually_exclusive_group()
        mode.add_argument("--staged", action="store_true", help="스테이지된 파일만 본다(커밋 훅). 없으면 저장소 전체")
        add_rule_modes(mode)

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        rule = find_rules(context.root)[self.name]
        if args.files or args.self_check or args.ratchet or args.accept:
            return run_rule(rule, args)
        scope = make_staged_scope(context.root) if args.staged else make_whole_scope(context.root)
        if not scope.list_file and not scope.list_removed:
            return ExitCode.PASSED
        has_errors = run_rules(context.root, scope, [rule])
        # 표와 PO 를 함께 쓰지 않는 길은 손 편집뿐이다(`rewrite-localization` 의 `--check`).
        for problem in find_localization_problems(context.root, scope):
            has_errors = True
            output.problem(problem._replace(code="localization", fix="py -3 -m Scripts rewrite-localization 으로 다시 쓰고 함께 git add 한다"
                                                                     "(PO 에 번역을 손으로 적었으면 먼저 'App --import-po' 로 들인다 — 다시 쓰기는 PO 를 표에서 만든다)"))
        return ExitCode.FAILURE if has_errors else ExitCode.PASSED
