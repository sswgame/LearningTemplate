'use strict';

/**
 * @file AssetIndexTest.js
 * @brief 색인 테스트입니다 — `.meta` 읽기, 산출물 자리, 바뀐 파일 · 폴더 따라가기, 그리고 이 저장소의 진짜 `.meta` 전부.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const test = require('node:test');

const { AssetIndex, parseMeta } = require('../../Source/Common/AssetIndex');
const { kLayoutTablePath, kIdentityTablePath } = require('../../Source/Common/ContentLayout');
const { findGuidReferences } = require('../../Source/Common/GuidReference');

const kRepositoryRoot = path.resolve(__dirname, '../../../../..');
const kGuidA = 'a'.repeat(32);
const kGuidB = 'b'.repeat(32);
const kGuidC = 'c'.repeat(32);

function makeMeta(guid, listOutput = []) {
    const rows = listOutput.map(([name, outputGuid]) => `\t\t<AssetImportOutput _name="${name}"\n\t\t                   _guid="${outputGuid}" />\n`).join('');
    return listOutput.length === 0 ? `<AssetMeta _guid="${guid}" _source="x" />` : `<AssetMeta _guid="${guid}" _source="x">\n\t<_listOutput>\n${rows}\t</_listOutput>\n</AssetMeta>`;
}

function writeFile(root, relativePath, text) {
    fs.mkdirSync(path.dirname(path.join(root, relativePath)), { recursive: true });
    fs.writeFileSync(path.join(root, relativePath), text);
}

/** @brief 저장소의 진짜 설정 표와 주어진 `.meta` 로 임시 저장소를 만들어 색인합니다. */
async function openFixture(context, mapMeta) {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'asset-guid-'));
    context.after(() => fs.rmSync(root, { recursive: true, force: true }));
    for (const tablePath of [kLayoutTablePath, kIdentityTablePath])
        writeFile(root, tablePath, fs.readFileSync(path.join(kRepositoryRoot, tablePath), 'utf8'));
    for (const [assetPath, text] of Object.entries(mapMeta))
        writeFile(root, `${assetPath}.meta`, text);
    const index = await AssetIndex.open(root);
    await index.scan();
    return index;
}

function listIds(index, guid) {
    return index.find(guid).map((target) => target.id);
}

test('findGuidReferences finds whole references only', () => {
    const text = `a="guid:${kGuidA}" b="x;guid:${kGuidB};y"`;
    assert.deepEqual(findGuidReferences(text).map((reference) => [reference.guid, text.slice(reference.start, reference.end)]), [[kGuidA, `guid:${kGuidA}`], [kGuidB, `guid:${kGuidB}`]]);
    assert.deepEqual(findGuidReferences(`guid:${kGuidA}0 guid:${kGuidA.slice(1)} guid:${kGuidA.toUpperCase()} ${kGuidA} myguid:${kGuidA}`), []);
});

test('parseMeta reads the guid and the outputs, and rejects other shapes', () => {
    assert.deepEqual(parseMeta(makeMeta(kGuidA)), { guid: kGuidA, listOutput: [] });
    assert.deepEqual(parseMeta(makeMeta(kGuidA, [['/a&amp;b.mesh', kGuidB]])), { guid: kGuidA, listOutput: [{ name: '/a&b.mesh', guid: kGuidB }] });
    for (const text of ['', '<Other _guid="x" />', makeMeta('123'), makeMeta(kGuidA, [['.mesh', 'bad']])])
        assert.equal(parseMeta(text), null, text);
});

test('domains come from the layout table', async (context) => {
    const mapCase = {
        'Content/engine/resource/ui/a.ui.xml': 'engine|ui/a.ui.xml',
        'Content/engine/dev/maps/a.scene.xml': 'dev/engine|maps/a.scene.xml',
        'Content/common/raw/textures/a.png': 'raw/common|textures/a.png',
        'Content/common/raw/dev/textures/a.png': 'raw/dev/common|textures/a.png',
        'Content/game/hub/resource/a.xml': 'game|a.xml',
        'Content/game/hub/dlc/winter/resource/a.xml': 'dlc/winter|a.xml',
    };
    const index = await openFixture(context, {});
    for (const [assetPath, expected] of Object.entries(mapCase)) {
        const asset = index.layout.findAsset(assetPath);
        assert.equal(`${asset.domain}|${asset.relative}`, expected);
    }
    for (const outside of ['Source/a.xml', 'Content/unknown/resource/a.xml', 'Content/engine/other/a.xml', 'Content/engine/resource'])
        assert.equal(index.layout.findAsset(outside), null, outside);
});

test('import outputs resolve to where the importer puts them', async (context) => {
    const index = await openFixture(context, {});
    const mapCase = [
        ['Content/common/raw/models/a/b.glb', '.mesh', 'Content/common/resource/models/a/b.mesh'],
        ['Content/common/raw/models/a/b.glb', '/materials/x.material', 'Content/common/resource/materials/a/b/x.material'],
        ['Content/game/hub/raw/dev/models/b.glb', '/animation/run.animclip', 'Content/game/hub/dev/animation/b/run.animclip'],
        ['Content/engine/raw/textures/a.png', '.dds', 'Content/engine/resource/textures/a.dds'],
        ['Content/game/hub/resource/voice/a.ogg', '.visemes.xml', 'Content/game/hub/resource/voice/a.visemes.xml'],
    ];
    for (const [sourcePath, name, expected] of mapCase)
        assert.equal(index.layout.findOutput(index.layout.findAsset(sourcePath), name).path, expected);
    assert.equal(index.layout.findOutput(index.layout.findAsset('Content/engine/raw/textures/a.png'), '.mesh'), null, 'a texture does not produce a mesh');
});

test('unknown guids stay unknown, duplicates list every asset, and an own .meta wins over an output row', async (context) => {
    const index = await openFixture(context, {
        'Content/engine/resource/a.xml': makeMeta(kGuidA),
        'Content/engine/resource/b.xml': makeMeta(kGuidA),
        'Content/engine/raw/textures/t.png': makeMeta(kGuidB, [['.dds', kGuidC]]),
        'Content/engine/resource/textures/t.dds': makeMeta('d'.repeat(32)),
        'Content/engine/resource/broken.xml': '<AssetMeta',
    });
    assert.deepEqual(listIds(index, kGuidA), ['engine/a.xml', 'engine/b.xml']);
    assert.deepEqual(listIds(index, kGuidC), []);
    assert.deepEqual(index.getCounts(), { guidCount: 3, duplicateCount: 1 });
    assert.equal(index.getProblems().length, 1);
});

test('update follows changed files and whole folders', async (context) => {
    const index = await openFixture(context, { 'Content/engine/resource/old/a.xml': makeMeta(kGuidA) });
    writeFile(index.root, 'Content/engine/resource/old/a.xml.meta', makeMeta(kGuidB));
    await index.update(['Content/engine/resource/old/a.xml.meta']);
    assert.deepEqual([listIds(index, kGuidA), listIds(index, kGuidB)], [[], ['engine/old/a.xml']]);
    fs.renameSync(path.join(index.root, 'Content/engine/resource/old'), path.join(index.root, 'Content/engine/resource/new'));
    await index.update(['Content/engine/resource/old', 'Content/engine/resource/new']);
    assert.deepEqual(listIds(index, kGuidB), ['engine/new/a.xml']);
    fs.rmSync(path.join(index.root, 'Content/engine/resource/new/a.xml.meta'));
    await index.update(['Content/engine/resource/new/a.xml.meta']);
    assert.deepEqual(listIds(index, kGuidB), []);
});

test('a missing table is an error', async () => {
    await assert.rejects(AssetIndex.open(path.join(os.tmpdir(), 'asset-guid-no-such-folder')), /ENOENT/);
});

test('every .meta of this repository is indexed', async (context) => {
    const index = await AssetIndex.open(kRepositoryRoot);
    const startTime = Date.now();
    await index.scan();
    const { guidCount, duplicateCount } = index.getCounts();
    context.diagnostic(`GUID ${guidCount}, 중복 ${duplicateCount}, ${Date.now() - startTime} ms`);
    assert.deepEqual(index.getProblems(), []);
    const listTarget = index.getTargets();
    assert.ok(listTarget.some((target) => target.sourcePath === null) && listTarget.some((target) => target.sourcePath !== null), '곁 .meta 와 산출물 줄이 모두 있다');
    // 곁 .meta 의 원본과 커밋된 산출물은 디스크에 있다 — 풀어 낸 자리가 틀리면 여기서 진다.
    const listMissing = listTarget.filter((target) => !fs.existsSync(path.join(kRepositoryRoot, target.path))).map((target) => target.path);
    assert.deepEqual(listMissing, []);
});
