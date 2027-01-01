'use strict';

/**
 * @file ValueSourceTest.js
 * @brief 값 출처(프로필 `value_sources`) 테스트입니다 — 항목 찾기, 파일 경로 → 값, 여러 값 나누기 · 잇기.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const test = require('node:test');

const CatalogProfile = require('../../Source/LaunchArgs/CatalogProfile');
const { EntryType } = require('../../Source/LaunchArgs/LaunchArgumentUtil');
const ValueSource = require('../../Source/LaunchArgs/ValueSource');

function makeProfile() {
    return CatalogProfile.normalizeProfile({
        value_sources: [
            { label: 'Scenario', arguments: ['SCENARIO'], separator: ',', files: [{ glob: 'dev_content/auto/**/*.scn', strip_prefix: 'dev_content/', prefix: 'dev/' }] },
            { label: 'Map', global_variables: ['first_map', 'editor_map'], files: [{ glob: 'content/**/*.map', strip_prefix: 'content/' }, { glob: 'dev_content/**/*.map', strip_prefix: 'dev_content/', prefix: 'dev/' }] },
        ],
    });
}

test('normalizeProfile reads value sources and reports one without files or targets', () => {
    const profile = makeProfile();
    assert.deepEqual(profile.listProblem, []);
    assert.deepEqual(profile.listValueSource[0], {
        label: 'Scenario', listGlobalVariable: [], listArgument: ['SCENARIO'], separator: ',',
        listFile: [{ glob: 'dev_content/auto/**/*.scn', stripPrefix: 'dev_content/', prefix: 'dev/' }],
    });
    const broken = CatalogProfile.normalizeProfile({ value_sources: [{ arguments: ['A'] }, { files: [{ glob: 'a/*' }] }, 'text'] });
    assert.equal(broken.listValueSource.length, 0);
    assert.equal(broken.listProblem.length, 3);
});

test('findValueSource looks an entry up by type and name', () => {
    const profile = makeProfile();
    assert.equal(ValueSource.findValueSource(profile, EntryType.Argument, 'SCENARIO').label, 'Scenario');
    assert.equal(ValueSource.findValueSource(profile, EntryType.GlobalVariable, 'editor_map').label, 'Map');
    assert.equal(ValueSource.findValueSource(profile, EntryType.GlobalVariable, 'SCENARIO'), null, 'a variable does not match an argument name');
    assert.equal(ValueSource.findValueSource(profile, EntryType.Argument, 'other'), null);
});

test('collectValueCandidates turns file paths into values, sorted and unique', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-value-'));
    try {
        for (const relativePath of ['content/game/b.map', 'content/a.map', 'dev_content/maps/test.map', 'dev_content/auto/x/one.scn', 'dev_content/auto/two.scn', 'dev_content/auto/note.txt']) {
            fs.mkdirSync(path.dirname(path.join(root, relativePath)), { recursive: true });
            fs.writeFileSync(path.join(root, relativePath), '');
        }
        const profile = makeProfile();
        assert.deepEqual(await ValueSource.collectValueCandidates(root, profile.listValueSource[0]), ['dev/auto/two.scn', 'dev/auto/x/one.scn']);
        assert.deepEqual(await ValueSource.collectValueCandidates(root, profile.listValueSource[1]), ['a.map', 'dev/maps/test.map', 'game/b.map']);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test('splitValueText and joinValueList follow the separator', () => {
    const profile = makeProfile();
    const scenarioSource = profile.listValueSource[0];
    const mapSource = profile.listValueSource[1];
    assert.deepEqual(ValueSource.splitValueText(scenarioSource, 'a.scn, b.scn,,c.scn'), ['a.scn', 'b.scn', 'c.scn']);
    assert.deepEqual(ValueSource.splitValueText(scenarioSource, ''), []);
    assert.equal(ValueSource.joinValueList(scenarioSource, ['a.scn', 'b.scn']), 'a.scn,b.scn');
    assert.deepEqual(ValueSource.splitValueText(mapSource, 'a,b.map'), ['a,b.map'], 'without a separator the text is one value');
});
