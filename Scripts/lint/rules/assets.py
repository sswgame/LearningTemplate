"""
Scripts/lint/rules/assets.py

에셋(Content) 글의 결함 — 두 갈래는 같은 에셋 파일과 같은 정체성 표(`Config/Dev/AssetIdentity.json`)를 보고, 고치는 명령이 다르다.

1. 정체성(`identity`): 머리 `<?asset guid?>` 없음 · 깨짐, 짝 없는 .meta · .meta 없는 원본, GUID 겹침, HEAD 경로의 GUID 바뀜, 대문자 파일 · 폴더 이름. 판정 · 고치기는 `assets/asset_guid.py`,
   고치는 명령은 `py -3 -m Scripts asset-ids --fix`.
2. 참조(`references`): 끊어진 에셋 경로 · 옮긴 에셋의 옛 id(지우거나 옮긴 에셋을 가리키던 다른 파일도). 칸 읽기 · 풀기는 `assets/asset_reference_scan.py`,
   옮기는 명령은 `py -3 -m Scripts move-asset`.

  py -3 -m Scripts lint assets [--self-check]
"""

from __future__ import annotations

from typing import Any, Mapping

from assets.asset_guid import (
    FOUND, GUID_LENGTH, INVALID, MISSING, RULES_PATH, add_identity_redirect, collect_issues, create_guid, find_staged_asset_guid_problems, is_guid,
    iterate_imported_sources, list_worktree_ids, load_rules, make_meta_text, make_output_guid, make_output_id, parse_meta, read_header, read_worktree_texts,
    write_header,
)
from assets.asset_reference_scan import AssetSet, CONFIG_PATH, CONTENT_FOLDER, GENERATED_PATH, Reference, collect_reference_problems, extract_references, is_checked_path, is_referrer, load_config, read_index_blobs, resolves
from lint.index_cache import Facts, get_index_keys, open_facts
from lint.lint_rule import LintRule, RulePart
from lint.lint_scope import LintScope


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
        assert parse_meta(make_meta_text("a/b/hit.ogg", sample)) == (sample, "hit.ogg", (), ())
        overrides = (("animationCodec", "raw"), ("generateMips", "false"))
        assert parse_meta(make_meta_text("a/horse.glb", sample, overrides)) == (sample, "horse.glb", overrides, ())
        outputs = ((".mesh", other), ("/materials/mi_eyes.material", sample))
        with_outputs = make_meta_text("a/horse.glb", sample, overrides, outputs=outputs)
        assert with_outputs.endswith(f'\t<_listOutput>\n\t\t<AssetImportOutput _name=".mesh" _guid="{other}" />\n'
                                     f'\t\t<AssetImportOutput _name="/materials/mi_eyes.material" _guid="{sample}" />\n\t</_listOutput>\n</AssetMeta>'), with_outputs   # C++ `AssetMeta::toXML` 의 꼴
        assert parse_meta(with_outputs) == (sample, "horse.glb", overrides, outputs)
        assert parse_meta(make_meta_text("a/horse.glb", sample, outputs=outputs)) == (sample, "horse.glb", (), outputs)
        assert parse_meta(with_outputs.replace(f'_guid="{other}" />', '_guid="nope" />')) is None
        assert parse_meta(make_meta_text("a/horse.glb", sample, outputs=((".mesh", other), (".MESH", sample)))) is None   # 겹친 이름
        swapped = f'<AssetMeta _guid="{sample}" _source="horse.glb">\n\t<_listOutput>\n\t\t<AssetImportOutput _name=".mesh" _guid="{other}" />\n\t</_listOutput>\n\t<_listImportOverride />\n</AssetMeta>'
        assert parse_meta(swapped) is None   # 칸 순서도 리플렉션 직렬화와 같아야 한다
        assert parse_meta(make_meta_text("a/horse.glb", sample, overrides).replace('_value="raw"', '_value="raw" _note="x"')) is None
        assert parse_meta(f'<AssetMeta _guid="{sample}" _source="hit.ogg"><Other /></AssetMeta>') is None
        assert parse_meta(f'<AssetMeta _guid="{sample}" _source="hit.ogg" _extra="1" />') is None
        stored_source = f"store:{'0a' * 32}/horse.glb"   # 저장소 밖 원본 — C++ AssetMetaTest.StoredSourceAddressIsOneOfTwoForms 와 같은 사례
        stored = make_meta_text("a/horse.glb", sample, overrides, stored_source)
        assert parse_meta(stored) == (sample, stored_source, overrides, ())
        assert parse_meta(make_meta_text("b/pony.glb", sample, overrides, stored_source)) == (sample, f"store:{'0a' * 32}/pony.glb", overrides, ())
        for wrong in (f"store:{'0A' * 32}/horse.glb", "store:0a/horse.glb", f"store:{'0a' * 32}/", f"store:{'0a' * 32}/a/horse.glb", "a/horse.glb", "..", "C:horse.glb", ""):
            assert parse_meta(f'<AssetMeta _guid="{sample}" _source="{wrong}" />') is None, wrong

        rules = load_rules(self.root)
        assert make_output_guid("0123456789abcdef0011223344556677", ".MESH") == "28016f06802dfbf1a257d90c3347b2fb"   # C++ AssetGUIDTest.OutputIdentityComesFromSourceAndOutputName 과 같은 글
        assert make_output_guid("d9ed600a167bad934702f36c3592934b", ".dds") == "0aca38b81bc717fbf1700db82f217064"   # 커밋한 14e2857fcdbad500.png.meta 의 줄, 같은 C++ 테스트
        assert next(iterate_imported_sources("common/models/a/b/c.mesh", rules.list_imported)) == ("common/models_raw/a/b/c.glb", ".mesh")
        assert make_output_id("common/models_raw/a.glb", "/b/c.mesh", rules.list_imported) == "common/models/a/b/c.mesh"
        assert make_output_id("common/models_raw/A.glb", ".mesh", rules.list_imported) == "common/models/a.mesh"
        assert make_output_id("common/models_raw/a.glb", ".facial.xml", rules.list_imported) is None   # glb 는 표정 표를 내지 않는다 — C++ `AssetReferenceFieldsTest.ImportedOutputsResolveFromTheirSource` 와 같은 사례
        assert make_output_id("common/models_raw/a.vrm", "/a.facial.xml", rules.list_imported) == "common/models/a/a.facial.xml"
        assert make_output_id("common/sounds/a.ogg", ".mesh", rules.list_imported) is None
        third = create_guid()
        model_meta = make_meta_text("common/models_raw/a.glb", sample, outputs=((".mesh", other), ("/materials/mi_eyes.material", third)))
        list_issue, map_guid = collect_issues({"common/models_raw/a.glb": "", "common/models_raw/a.glb.meta": model_meta}, rules)
        assert not list_issue and map_guid == {sample: "common/models_raw/a.glb", other: "common/models/a.mesh", third: "common/models/a/materials/mi_eyes.material"}, (list_issue, map_guid)
        list_issue, _ = collect_issues({"common/models_raw/a.glb": "", "common/models_raw/a.glb.meta": make_meta_text("common/models_raw/a.glb", sample, outputs=((".mesh", sample),))}, rules)
        assert [issue.kind for issue in list_issue] == ["duplicate"], list_issue   # 표의 줄도 정체성이다 — 원본 GUID 와 겹치면 결함
        list_issue, _ = collect_issues({"a/w.ogg": "", "a/w.ogg.meta": make_meta_text("a/w.ogg", sample, outputs=((".mesh", other),))}, rules)
        assert [issue.kind for issue in list_issue] == ["invalid-meta"], list_issue   # 임포트하지 않는 자리의 원본에 산출물 표
        table = add_identity_redirect('<?asset guid="x"?>\n<Redirects>\n</Redirects>\n', sample, other)
        assert table == f'<?asset guid="x"?>\n<Redirects>\n\t<IdentityRedirect from="{sample}" to="{other}" />\n</Redirects>\n', table
        assert add_identity_redirect(table, sample, "0" * 31 + "1").count("IdentityRedirect") == 1   # 같은 옛 GUID 의 줄은 바꾼다
        list_issue, _ = collect_issues({"a/x.prefab.xml": write_header("<P/>", sample), "a/y.prefab.xml": write_header("<P/>", sample), "a/z.ogg": "",
                                      "a/w.ogg.meta": make_meta_text("a/w.ogg", other), "a/golden/q.ppm": ""}, rules)
        misplaced = write_header("<F/>", create_guid())
        kept, _ = collect_issues({"game/x/models/head.facial.xml": misplaced, "game/x/data/head.facial.xml": write_header("<F/>", sample),
                                 "game/x/models/head/head.mirrortable.xml": write_header("<M/>", other), "game/x/models_raw/head.facial.xml": write_header("<F/>", create_guid())}, rules)
        assert [(issue.kind, issue.asset_id) for issue in kept] == [("kept-in-derived", "game/x/models/head.facial.xml")], kept
        assert [(issue.kind, issue.asset_id) for issue in list_issue] == [("orphan-meta", "a/w.ogg.meta"), ("duplicate", "a/y.prefab.xml"), ("missing-meta", "a/z.ogg")], list_issue
        list_issue, map_guid = collect_issues({"a/horse.glb.meta": stored}, rules)   # 원본이 저장소 밖에 있다 — 짝 잃은 서술이 아니다
        assert not list_issue and map_guid == {sample: "a/horse.glb"}, list_issue
        list_issue, _ = collect_issues({"a/horse.glb.meta": stored, "a/horse.glb": ""}, rules)   # 곁에도 있으면 어느 쪽이 원본인지 둘이다
        assert [issue.kind for issue in list_issue] == ["invalid-meta"], list_issue
        list_issue, _ = collect_issues({"a/B/hit.ogg": "", "a/B/hit.ogg.meta": make_meta_text("a/B/hit.ogg", sample), "a/b/golden/Q.ppm": ""}, rules)   # 건너뛰는 파일도 이름 규칙은 본다
        assert [(issue.kind, issue.asset_id) for issue in list_issue] == [("uppercase-name", "a/B/hit.ogg"), ("uppercase-name", "a/B/hit.ogg.meta"), ("uppercase-name", "a/b/golden/Q.ppm")], list_issue


class ReferencePart(RulePart):
    key = "references"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """
        인덱스 전체의 끊어진 참조 — 지우거나 옮긴 에셋을 가리키던 다른 파일(역참조)까지 잡으려고 판정은 늘 전체로 낸다.
        참조 파일마다 뽑은 경로는 블롭 id 를 키로 한 색인(`index_cache`)에 두어 바뀐 파일만 다시 읽는다. 커밋 훅은 Content · CMake 참조 파일이 바뀌었을 때만 돈다
        (칸 목록이 바뀌면 `inputs` 가 저장소 전체로 돌린다).
        """
        config = load_config(self.root)
        if not scope.whole_repo and not scope.touches((CONTENT_FOLDER,), files=config.list_cmake_file):
            return []
        map_key = get_index_keys(self.root)
        list_index = list(map_key)
        prefix = CONTENT_FOLDER + "/"
        assets = AssetSet(path[len(prefix):] for path in list_index if path.startswith(prefix))
        list_referrer = [path for path in list_index if is_referrer(path, config)]
        def open_references(**options: Any) -> Facts:
            return open_facts(self.root, "assets-references", [__file__, str(self.root / CONFIG_PATH), str(self.root / GENERATED_PATH), str(self.root / RULES_PATH)], list_referrer,
                             lambda path, text: [[reference.line, reference.field, reference.start, reference.end, reference.path] for reference in extract_references(path, text, config)],
                             map_key=map_key, read_texts=lambda list_path: read_index_blobs(self.root, list_path), contribute=lambda _, list_row: [row[4] for row in list_row], **options)

        # 판정은 참조한 경로만으로 난다(없는 경로) — 요약(경로마다 참조 수)으로 거르고, 걸린 것이 있을 때만 사실 전체를 읽어 줄 번호를 낸다.
        list_failing = [path for path in open_references().summary if is_checked_path(path, config) and not resolves(path, assets, config)]
        if not list_failing:
            return []
        map_fact = open_references(want=list_referrer).map_fact   # 걸린 때만 — 줄 번호를 내려고 모든 조각을 읽는다
        map_reference = {path: [Reference(*row) for row in list_row] for path, list_row in map_fact.items()}
        return collect_reference_problems(map_reference, assets, config)


class AssetsRule(LintRule):
    id = "assets"
    group = "참조"
    blocks = "에셋 정체성 결함(머리 GUID · 곁 .meta · GUID 겹침 · HEAD 경로의 GUID 바뀜 · 대문자 이름) · 끊어진 에셋 경로 · 옮긴 에셋의 옛 id"
    why_not_type = ("정체성은 파일 글(머리 · 곁 .meta)이라 형식이 말하지 못하고, 글로 남는 참조(CMake · 명령 줄 · 정체성 없는 폴더 · 작업 사본)가 있는지도 형식이 말하지 못한다"
                    "(고치는 것은 `asset-ids --fix` · `move-asset`)")
    inputs = ("Config/Dev/AssetIdentity.json", "Config/Dev/AssetReferenceFields.json", "Config/Dev/AssetReferenceFields.generated.json")
    parts = (IdentityPart, ReferencePart)
