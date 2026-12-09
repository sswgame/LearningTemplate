"""
Scripts/lint/rules/assets.py

에셋(Content) 글의 결함 — 두 갈래는 같은 에셋 파일과 같은 정체성 표(`Config/Dev/AssetIdentity.json`)를 보고, 고치는 명령이 다르다.

1. 정체성(`identity`): 머리 `<?asset guid?>` 없음 · 깨짐, 짝 없는 .meta · .meta 없는 원본, GUID 겹침, HEAD 경로의 GUID 바뀜, 대문자 파일 · 폴더 이름. 판정 · 고치기는 `assets/asset_guid.py`,
   고치는 명령은 `py -3 -m Scripts asset-ids --fix`.
2. 참조(`references`): 끊어진 에셋 경로 · 옮긴 에셋의 옛 id(지우거나 옮긴 에셋을 가리키던 다른 파일도), 시나리오가 연 폴더에 없는 에셋 이름. 칸 읽기 · 풀기는 `assets/asset_reference_scan.py`,
   옮기는 명령은 `py -3 -m Scripts move-asset`.

  py -3 -m Scripts lint assets [--self-check]
"""

from __future__ import annotations

import re
from typing import Any, Mapping

from assets.asset_guid import (
    CONTENT_RAW_FOLDER, FOUND, GUID_LENGTH, INVALID, MISSING, RULES_PATH, add_identity_redirect, collect_issues, create_guid, find_asset_id, find_staged_asset_guid_problems,
    is_guid, iterate_imported_sources, list_worktree_ids, load_rules, make_meta_text, make_output_guid, make_output_id, make_source_disk_path, open_index_outputs, parse_meta, read_header,
    read_output_ids, read_worktree_texts, write_header,
)
from common.project_constants import DIR_CONFIG
from assets.asset_reference_scan import (CONFIG_PATH, CONTENT_FOLDER, GENERATED_PATH, Reference, collect_pattern_problems, collect_reference_problems, collect_undeclared_problems,
                                         extract_config_patterns, extract_references, find_undeclared_path_values, is_checked_path, is_config_referrer, is_referrer,
                                         list_pattern_files, load_config, make_asset_set, read_index_blobs, resolves)
from lint.index_cache import Facts, get_index_keys, open_facts
from lint.lint_rule import LintRule, RulePart
from lint.lint_scope import LintScope, read_staged_renames
from lint.rule_tables import Baseline, read_table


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
        with_declaration = write_header('<?xml version="1.0" encoding="utf-8"?>\n<!-- note -->\n<Root/>\n', sample)
        assert with_declaration == f'<?xml version="1.0" encoding="utf-8"?>\n<?asset guid="{sample}"?>\n<!-- note -->\n<Root/>\n', with_declaration
        assert read_header(with_declaration) == (FOUND, sample)
        assert write_header("<Root/>\r\n", sample) == f'<?asset guid="{sample}"?>\r\n<Root/>\r\n'
        other = create_guid()
        assert read_header(write_header(with_declaration, other)) == (FOUND, other) and len(write_header(with_declaration, other)) == len(with_declaration)
        assert read_header('<?xml version="1.0"?>\n<Root/>')[0] == MISSING
        assert read_header('<?asset guid="nope"?>\n<Root/>')[0] == INVALID
        assert read_header(f'<?asset guid="{sample}" extra="1"?>\n<Root/>')[0] == INVALID
        assert read_header(f'<Root/>\n<?asset guid="{sample}"?>')[0] == MISSING
        assert read_header(f'<?asset guid="{sample}"?>\n<!-- <?asset guid?> -->\n<Root/>') == (FOUND, sample)
        assert read_header('<?xml version="1.0"\n<Root/>')[0] == INVALID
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
        assert make_output_guid("d9ed600a167bad934702f36c3592934b", ".dds") == "0aca38b81bc717fbf1700db82f217064"   # 커밋한 14e2857fcdbad500.png.meta 의 줄, 같은 C++ 테스트
        # 원본 자리는 배치 규칙(`ImportedFolder.make_source_path`)으로 짓는다 — 사례가 배치를 따로 적지 않게 한다.
        models = next(imported for imported in rules.list_imported if imported.folder == "models")
        glb = models.make_source_path("common", "a.glb")
        for source_id in (glb, models.make_source_path("game/x", ""), models.make_source_path("common", "a/b.glb")):
            assert models.make_source_path(*(models.split_source_path(source_id) or ("", "x"))) == source_id, source_id
            assert find_asset_id(make_source_disk_path(source_id)) == source_id, source_id
        assert find_asset_id("Content/common/a.xml") == "common/a.xml" and find_asset_id("Source/a.cpp") is None
        assert find_asset_id(make_source_disk_path("imported/common/a.mesh")) == "imported/common/a.mesh"   # 파생 뿌리(`_roots`)도 같은 짝이다
        # 산출물은 파생 뿌리(`imported/`)의 같은 콘텐츠 경로다 — 폴더 이름은 보지 않는다(C++ `AssetDatabaseTest.ImportSourceSitsAtTheSameRelativePathInTheSourceDomain`)
        assert next(iterate_imported_sources("imported/common/models/a/b/c.mesh", rules.list_imported)) == (models.make_source_path("common", "a/b/c.glb"), ".mesh")
        assert next(iterate_imported_sources("common/models/a/b/c.mesh", rules.list_imported), None) is None   # 옛 배치의 산출물 자리
        assert make_output_id(glb, "/b/c.mesh", rules.list_imported) == "imported/common/models/a/b/c.mesh"
        assert make_output_id(models.make_source_path("common", "A.glb"), ".mesh", rules.list_imported) == "imported/common/models/a.mesh"
        assert make_output_id(glb, ".facial.xml", rules.list_imported) is None   # glb 는 표정 표를 내지 않는다
        assert make_output_id(models.make_source_path("common", "a.vrm"), "/a.facial.xml", rules.list_imported) == "imported/common/models/a/a.facial.xml"
        assert make_output_id("common/sounds/a.ogg", ".mesh", rules.list_imported) is None
        third = create_guid()
        model_meta = make_meta_text(glb, sample, outputs=((".mesh", other), ("/materials/mi_eyes.material", third)))
        list_issue, map_guid = collect_issues({glb: "", glb + ".meta": model_meta}, rules)
        assert not list_issue and map_guid == {sample: glb, other: "imported/common/models/a.mesh", third: "imported/common/models/a/materials/mi_eyes.material"}, (list_issue, map_guid)
        # 참조 검사의 산출물은 표에 오른 이름만 있다 — 원본이 있어도 표에 없는 이름은 없다(감시자 6차, C++ `AssetReferenceFieldsTest.ImportedOutputsResolveOnlyWhenTheyExist`)
        listed = make_asset_set(["Content_Raw/common/models/a.glb"], read_output_ids(glb, model_meta, rules))
        assert resolves("imported/common/models/a/materials/mi_eyes.material", listed, None) and resolves("imported/common/models/a", listed, None)
        assert not resolves("imported/common/models/a/materials/typo.material", listed, None) and not resolves("imported/common/models/a/a.skeleton.xml", listed, None)
        list_issue, _ = collect_issues({glb: "", glb + ".meta": make_meta_text(glb, sample, outputs=((".mesh", sample),))}, rules)
        assert [issue.kind for issue in list_issue] == ["duplicate"], list_issue   # 표의 줄도 정체성이다 — 원본 GUID 와 겹치면 결함
        list_issue, _ = collect_issues({"a/w.ogg": "", "a/w.ogg.meta": make_meta_text("a/w.ogg", sample, outputs=((".mesh", other),))}, rules)
        assert [issue.kind for issue in list_issue] == ["invalid-meta"], list_issue   # 임포트하지 않는 자리의 원본에 산출물 표
        table = add_identity_redirect('<?asset guid="x"?>\n<Redirects>\n</Redirects>\n', sample, other)
        assert table == f'<?asset guid="x"?>\n<Redirects>\n\t<IdentityRedirect from="{sample}" to="{other}" />\n</Redirects>\n', table
        assert add_identity_redirect(table, sample, "0" * 31 + "1").count("IdentityRedirect") == 1   # 같은 옛 GUID 의 줄은 바꾼다
        list_issue, _ = collect_issues({"a/x.prefab.xml": write_header("<P/>", sample), "a/y.prefab.xml": write_header("<P/>", sample), "a/z.ogg": "",
                                      "a/w.ogg.meta": make_meta_text("a/w.ogg", other), "a/golden/q.ppm": ""}, rules)
        # 파생 뿌리의 파일은 산출물이다(남은 머리는 보지 않고, 원본이 없으면 정체성이 없을 뿐이다). 옛 산출물 폴더 이름의 손 글은 사람이 적는 에셋이다
        derived, _ = collect_issues({"imported/game/x/models/head.facial.xml": write_header("<F/>", create_guid()), "game/x/models/head/head.mirrortable.xml": write_header("<M/>", other)}, rules)
        assert not derived, derived
        assert [(issue.kind, issue.asset_id) for issue in list_issue] == [("orphan-meta", "a/w.ogg.meta"), ("duplicate", "a/y.prefab.xml"), ("missing-meta", "a/z.ogg")], list_issue
        list_issue, map_guid = collect_issues({"a/horse.glb.meta": stored}, rules)   # 원본이 저장소 밖에 있다 — 짝 잃은 서술이 아니다
        assert not list_issue and map_guid == {sample: "a/horse.glb"}, list_issue
        list_issue, _ = collect_issues({"a/horse.glb.meta": stored, "a/horse.glb": ""}, rules)   # 곁에도 있으면 어느 쪽이 원본인지 둘이다
        assert [issue.kind for issue in list_issue] == ["invalid-meta"], list_issue
        list_issue, _ = collect_issues({"a/B/hit.ogg": "", "a/B/hit.ogg.meta": make_meta_text("a/B/hit.ogg", sample), "a/b/golden/Q.ppm": ""}, rules)   # 건너뛰는 파일도 이름 규칙은 본다
        assert [(issue.kind, issue.asset_id) for issue in list_issue] == [("uppercase-name", "a/B/hit.ogg"), ("uppercase-name", "a/B/hit.ogg.meta"), ("uppercase-name", "a/b/golden/Q.ppm")], list_issue


SCENARIO_STEP = re.compile(r"<!--.*?-->|<(\w+)\b([^>]*)>", re.DOTALL)
STEP_ATTRIBUTE = re.compile(r"([\w.:-]+)\s*=\s*\"([^\"]*)\"")
CONTENT_OPEN = "content.open "
ASSET_MARK = "contentBrowser.asset."
SEARCH_MARK = "contentBrowser.search"


def find_opened_folder_references(relative_path: str, text: str) -> list[Reference]:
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
        line = text.count("\n", 0, step.start()) + 1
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


class ReferencePart(RulePart):
    key = "references"

    def self_check(self) -> None:
        text = ('<Scenario>\n<EditorClick mark="contentBrowser.asset.early.mesh"/>\n<DevCommand line="content.open game/p/Models"/>\n'
                '<EditorClick mark="contentBrowser.search"/>\n<EditorText value="zzz"/>\n<EditorKey key="Ctrl+A"/>\n<EditorText value="crate.mesh"/>\n'
                '<!-- <EditorClick mark="contentBrowser.asset.comment.mesh"/> -->\n<EditorDrag mark="contentBrowser.asset.crate.mesh" toMark="sceneView.canvas"/>\n'
                '<EditorClick mark="sceneView.canvas"/>\n<EditorText value="renamed.mesh"/>\n</Scenario>\n')
        found = [(reference.line, reference.path) for reference in find_opened_folder_references("Content/a/x.scenario.xml", text)]
        assert found == [(7, "game/p/models/crate.mesh"), (9, "game/p/models/crate.mesh")], found   # 연 폴더 앞 마크 · 점 없는 검색 글 · 주석 · 검색 칸 밖 글은 보지 않는다
        assert find_opened_folder_references("Content/a/x.xml", text) == []

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """
        인덱스 전체의 끊어진 참조 — 지우거나 옮긴 에셋을 가리키던 다른 파일(역참조)까지 잡으려고 판정은 늘 전체로 낸다.
        참조 파일마다 뽑은 경로는 블롭 id 를 키로 한 색인(`index_cache`)에 두어 바뀐 파일만 다시 읽는다. 커밋 훅은 Content · Config · CMake 참조 파일이 바뀌었을 때만 돈다
        (칸 목록이 바뀌면 `inputs` 가 저장소 전체로 돌린다).
        """
        config = load_config(self.root)
        if not scope.whole_repo and not scope.touches((CONTENT_FOLDER, CONTENT_RAW_FOLDER, DIR_CONFIG), files=config.list_cmake_file):
            return []
        map_key = get_index_keys(self.root)
        list_index = list(map_key)
        assets = make_asset_set(list_index, open_index_outputs(self.root, load_rules(self.root)).summary)   # 산출물은 원본 `.meta` 표에 오른 이름만 있다
        list_referrer = [path for path in list_index if is_referrer(path, config)]
        def open_references(**options: Any) -> Facts:
            return open_facts(self.root, "assets-references", [__file__, str(self.root / CONFIG_PATH), str(self.root / GENERATED_PATH), str(self.root / RULES_PATH)], list_referrer,
                             lambda path, text: [[reference.line, reference.field, reference.start, reference.end, reference.path]
                                                 for reference in extract_references(path, text, config) + find_opened_folder_references(path, text)],
                             map_key=map_key, read_texts=lambda list_path: read_index_blobs(self.root, list_path),
                             contribute=lambda _, list_row: [row[4] for row in list_row if row[1] not in config.list_write_target_field], **options)

        # 설정 파일 — 뽑은 패턴과 선언 밖 경로 모양 칸은 색인에 두고, 패턴 판정은 지금 있는 에셋으로 늘 다시 낸다(에셋이 바뀌어도 걸린다).
        list_config_file = sorted(set(list_pattern_files(list_index, config)) | {path for path in list_referrer if is_config_referrer(path, config)})
        map_config = open_facts(self.root, "assets-config", [__file__, str(self.root / CONFIG_PATH), str(self.root / GENERATED_PATH), extract_config_patterns.__code__.co_filename],
                                list_config_file, lambda path, text: [extract_config_patterns(path, text, config), find_undeclared_path_values(path, text, config)],
                                map_key=map_key, read_texts=lambda list_path: read_index_blobs(self.root, list_path),
                                want=list_config_file, shard_of=lambda _: "config").map_fact   # 늘 함께 묻는 몇십 파일이라 한 조각
        list_problem = (collect_pattern_problems({path: fact[0] for path, fact in map_config.items()}, assets, config)
                        + collect_undeclared_problems({path: fact[1] for path, fact in map_config.items()}))
        # 판정은 참조한 경로만으로 난다(없는 경로) — 요약(경로마다 참조 수)으로 거르고, 걸린 것이 있을 때만 사실 전체를 읽어 줄 번호를 낸다.
        list_failing = [path for path in open_references().summary if is_checked_path(path, config) and not resolves(path, assets, config)]
        if not list_failing:
            return list_problem
        map_fact = open_references(want=list_referrer).map_fact   # 걸린 때만 — 줄 번호를 내려고 모든 조각을 읽는다
        map_reference = {path: [Reference(*row) for row in list_row] for path, list_row in map_fact.items()}
        return collect_reference_problems(map_reference, assets, config) + list_problem


CONTENT_FOLDERS_PATH = "Config/Rules/Lint/ContentFolders.json"
PLACEMENT = "placement"
CHECKED_DOUBLE_EXTENSIONS = (".xml", ".json")   # 이중 접미사(`.x.xml`)가 형식을 말하는 끝 확장자 — 그 밖(`foo.v2.png`)은 이름의 점일 수 있다


def find_placement_problem(path: str, table: Mapping[str, Any]) -> str | None:
    """
    `Content/` 아래 파일 하나의 자리 문제(없으면 None) — `Content/<도메인>/[<소유자>/]<형식 폴더>/…`. 소유자는 `_ownerDomains` 에서만, 형식 폴더는 표의 이름,
    접미사가 표에 있으면 그 폴더, 이중 접미사가 표에 없으면 표에 줄을 더하라고 막는다. 게임 팩 뿌리(소유자 없음)에는 `_packRoot` 에 적은 것만 둔다.
    """
    segments = path.split("/")
    if segments[0] not in (CONTENT_FOLDER, CONTENT_RAW_FOLDER) or path.endswith(".meta") or len(segments) < 3:
        return None
    is_raw = segments[0] == CONTENT_RAW_FOLDER   # 원본 트리는 같은 상대 경로의 임포트 종류 폴더(`_rawFolders`)에만 둔다
    owner_domain = segments[1] in table["_ownerDomains"]
    domain_length = 3 if owner_domain else 2
    rest = segments[domain_length:]
    asset_id = "/".join(segments[1:])
    if len(rest) < 2 or (not is_raw and any(asset_id.startswith(prefix) for prefix in table["_exemptPaths"])):
        return None   # 도메인 뿌리 파일(credits.md · *.sources.json)은 형식 폴더 밖이다
    map_format: Mapping[str, str] = table["_formatFolders"]
    set_folder = set(table["_rawFolders"]) if is_raw else {*map_format.values(), *table["_folders"], *table["_importFolders"], *table["_exemptFolders"]}
    domain = "/".join(segments[1:domain_length])
    owner = ""
    if rest[0] not in set_folder:
        if not owner_domain:
            return f"{path}: '{rest[0]}' 는 형식 폴더가 아니다 — {domain} 에는 소유자 층이 없다({CONTENT_FOLDERS_PATH} 의 형식 폴더 아래로)"
        owner, rest = rest[0], rest[1:]
        if len(rest) < 2 or rest[0] not in set_folder:
            return f"{path}: 소유자 '{owner}' 아래 '{rest[0] if len(rest) > 1 else rest[-1]}' 는 형식 폴더가 아니다({CONTENT_FOLDERS_PATH})"
    folder = rest[0]
    if is_raw or folder in table["_exemptFolders"]:
        return None
    if owner_domain and not owner:
        pack_relative = "/".join(rest)
        allowed = [key for key in table["_packRoot"] if pack_relative == key or (key.endswith("/") and pack_relative.startswith(key))]
        if not allowed:
            return f"{path}: 게임 팩 뿌리에는 {CONTENT_FOLDERS_PATH} 의 _packRoot 만 둔다 — 소유자 폴더(<미니게임> · hub · testbed) 아래로"
        if not allowed[0].endswith("/"):
            return None   # 경로로 읽는 파일이라 자리가 코드에 박혀 있다
    if folder in table["_importFolders"]:
        return None   # 임포트 원본 · 산출물의 곁 파일 접미사는 형식 폴더를 말하지 않는다
    name = segments[-1].lower()
    suffix = max((key for key in map_format if name.endswith(key)), key=len, default="")
    if suffix:
        return None if map_format[suffix] == folder else f"{path}: '{suffix}' 는 {map_format[suffix]}/ 에 둔다(지금 {folder}/)"
    parts = name.split(".")
    if len(parts) >= 3 and name.endswith(CHECKED_DOUBLE_EXTENSIONS):
        return f"{path}: 접미사 '.{'.'.join(parts[-2:])}' 가 {CONTENT_FOLDERS_PATH} 의 _formatFolders 에 없다 — 형식 폴더와 함께 한 줄 더한다"
    return None


class PlacementPart(RulePart):
    """Content 배치 — 경로만 보므로 파일을 읽지 않고 `evaluate` 에서 판정한다. 이전 중인 옛 자리는 기준선(`AssetsBaseline.json`)이 들고, 옮길 때마다 `--ratchet` 으로 줄인다."""

    key = PLACEMENT

    def find_problems(self, list_path: list[str]) -> dict[str, str]:
        table = read_table(self.root, CONTENT_FOLDERS_PATH)
        return {path: problem for path in list_path if (problem := find_placement_problem(path, table))}

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        list_path = scope.select((CONTENT_FOLDER, CONTENT_RAW_FOLDER))
        map_problem = self.find_problems(list_path)
        baseline = Baseline.load(self.root, self.id)
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_change = baseline.find_changes({path: {PLACEMENT: 1} for path in map_problem}, list_path, map_old, (PLACEMENT,))
        # 기준선 밖의 새 자리는 자리 문제를, 옮겨서 규칙 안에 든 옛 자리는 기준선 낮추기를 낸다.
        list_problem = [map_problem[path] if count > limit else Baseline.describe_lowered(path, kind, limit, count, f"py -3 -m Scripts lint {self.id} --ratchet")
                        for path, kind, limit, count in list_change]
        if scope.whole_repo:
            list_problem += baseline.list_missing(set(scope.list_file))
            table = read_table(self.root, CONTENT_FOLDERS_PATH)
            set_pack_relative = {"/".join(path.split("/")[3:]) for path in list_path if path.split("/")[0] == CONTENT_FOLDER and path.split("/")[1] in table["_ownerDomains"]}
            list_problem += [f"{CONTENT_FOLDERS_PATH}: 낡은 _packRoot '{key}' — 팩 뿌리에 맞는 파일이 없다, 줄을 지운다" for key in table["_packRoot"]
                             if not any(relative == key or (key.endswith("/") and relative.startswith(key)) for relative in set_pack_relative)]
        return list_problem

    def self_check(self) -> None:
        table = {"_ownerDomains": ["game", "dlc"], "_formatFolders": {".input.xml": "input", ".scene.xml": "maps", ".settings.xml": "settings"},
                 "_folders": {"data": "", "sounds": ""}, "_importFolders": {"models": ""}, "_exemptFolders": {"automation": ""}, "_exemptPaths": {"engine/textures/test/": ""},
                 "_packRoot": {"minigames/": "", "data/game.settings.xml": "", "input/": ""}, "_rawFolders": {"textures": "", "models": ""}}
        list_pass = ["Content_Raw/game/p/textures/a.png", "Content_Raw/game/p/arena/models/a.glb", "Content_Raw/common/textures/ui/a.png", "Content/engine/input/a.input.xml", "Content/common/credits.md", "Content/game/p/arena/maps/a.scene.xml", "Content/game/p/arena/data/a.xml",
                     "Content/game/p/arena/models/a.mirrortable.xml", "Content/game/p/automation/x/a.scene.xml", "Content/engine/textures/test/a.sprite.xml",
                     "Content/game/p/data/game.settings.xml", "Content/game/p/input/a.input.xml", "Content/common/sounds/a.ogg", "Content/game/p/arena/maps/a.scene.xml.meta"]
        assert [path for path in list_pass if find_placement_problem(path, table)] == [], [find_placement_problem(path, table) for path in list_pass]
        list_fail = ["Content/common/data/a.input.xml", "Content/engine/character/a.xml", "Content/game/p/maps/a.scene.xml", "Content/game/p/data/other.xml",
                     "Content/game/p/arena/stuff/a.xml", "Content/common/data/a.unknown.xml", "Content/game/p/input/a.scene.xml", "Content/dlc/w/arena/data/a.input.xml",
                     "Content_Raw/common/data/a.png", "Content_Raw/game/p/arena/maps/a.png", "Content/game/p/arena/textures_raw/a.png"]
        assert all(find_placement_problem(path, table) for path in list_fail), [(path, find_placement_problem(path, table)) for path in list_fail]


class AssetsRule(LintRule):
    id = "assets"
    group = "참조"
    blocks = "에셋 정체성 결함(머리 GUID · 곁 .meta · GUID 겹침 · HEAD 경로의 GUID 바뀜 · 대문자 이름) · 끊어진 에셋 경로 · 옮긴 에셋의 옛 id · 형식 폴더 · 소유자 층 밖의 Content 자리"
    why_not_type = ("정체성은 파일 글(머리 · 곁 .meta)이라 형식이 말하지 못하고, 글로 남는 참조(CMake · 명령 줄 · 정체성 없는 폴더 · 작업 사본)가 있는지도 형식이 말하지 못한다"
                    "(고치는 것은 `asset-ids --fix` · `move-asset`). 에셋 자리는 파일 경로라 형식이 말하지 못한다")
    tables = ("Baseline",)
    inputs = ("Config/Dev/AssetIdentity.json", "Config/Dev/AssetReferenceFields.json", "Config/Dev/AssetReferenceFields.generated.json", CONTENT_FOLDERS_PATH)
    parts = (IdentityPart, ReferencePart, PlacementPart)
    baseline_comment = ("Content 배치 이전 기준선(assets 의 placement) — ContentFolders.json 규칙 밖에 있는 옛 자리. 옮기면 `py -3 -m Scripts lint assets --ratchet` 으로 줄을 지운다. "
                        "새 줄을 더하지 않는다(새 파일은 규칙 자리에 둔다).")

    def count_baseline(self, scope: LintScope, found: Mapping[str, Any]) -> Mapping[str, Any]:
        """배치는 경로만 보므로 `inspect` 결과가 아니라 범위의 경로로 센다."""
        part = next(part for part in self.list_part if isinstance(part, PlacementPart))
        return {path: {PLACEMENT: 1} for path in part.find_problems(scope.select((CONTENT_FOLDER, CONTENT_RAW_FOLDER)))}
