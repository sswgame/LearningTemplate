'use strict';

/**
 * @file RecentValueTest.js
 * @brief 최근 값(`RecentValue`)과 그것을 상태 파일에 두는 `SelectionStore` 테스트입니다.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const test = require('node:test');

const { ValueType, kGeneralGroup } = require('../../Source/LaunchArgs/CatalogScanner');
const LaunchArgumentUtil = require('../../Source/LaunchArgs/LaunchArgumentUtil');
const RecentValue = require('../../Source/LaunchArgs/RecentValue');
const { SelectionStore, kStateRelativePath } = require('../../Source/LaunchArgs/SelectionStore');

const { EntryType } = LaunchArgumentUtil;
const kOptions = Object.freeze({ commandLine: { prefix: '-', separator: '=' }, namePrefix: 'gv_', mapCacheValue: {} });
const kCatalog = Object.freeze({
    listGlobalVariable: [
        { name: 'gv_scene', valueType: ValueType.String, defaultText: '', variantName: '', variantCacheVariable: '', listEnumerator: [] },
        { name: 'gv_count', valueType: ValueType.Integer, defaultText: '4', variantName: '', variantCacheVariable: '', listEnumerator: [] },
        { name: 'gv_flag', valueType: ValueType.Boolean, defaultText: 'false', variantName: '', variantCacheVariable: '', listEnumerator: [] },
        { name: 'gv_mode', valueType: ValueType.Enum, defaultText: 'Lit', variantName: '', variantCacheVariable: '', listEnumerator: ['Lit', 'Unlit'] },
    ],
    listArgument: [
        { name: 'WIDTH', listSpelling: ['W'], valueType: ValueType.Integer, defaultText: '1280', group: kGeneralGroup },
        { name: 'EDITOR', listSpelling: ['EnableEditor'], valueType: ValueType.Boolean, defaultText: 'false', group: kGeneralGroup },
    ],
    listExclusiveGroup: [],
    listProblem: [],
});

/** @brief 전역 변수 · 인자를 켠 선택을 만듭니다. `mapValue` 는 `{ 이름: 값 }` 입니다. */
function makeSelection(mapVariableValue, mapArgumentValue = {}) {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    for (const [name, value] of Object.entries(mapVariableValue))
        selection.mapGlobalVariable.set(name, { bEnabled: true, value });
    for (const [name, value] of Object.entries(mapArgumentValue))
        selection.mapArgument.set(name, { bEnabled: true, value, spelling: '' });
    return selection;
}

test('recordRecentValues keeps the newest first, without duplicates', () => {
    const mapRecentValue = new Map();
    assert.equal(RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'a.scene' }, { WIDTH: '800' }), kOptions), true);
    assert.equal(RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'a.scene' }, { WIDTH: '800' }), kOptions), false, 'the same launch again changes nothing');
    RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'b.scene' }), kOptions);
    RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'a.scene' }), kOptions);
    assert.deepEqual(RecentValue.findRecentValues(mapRecentValue, EntryType.GlobalVariable, 'gv_scene'), ['a.scene', 'b.scene']);
    assert.deepEqual(RecentValue.findRecentValues(mapRecentValue, EntryType.Argument, 'WIDTH'), ['800']);
    assert.deepEqual(RecentValue.findRecentValues(mapRecentValue, EntryType.Argument, 'gv_scene'), [], 'an argument and a variable of one name do not share values');
});

test('recordRecentValues leaves out what is off, invalid, empty or picked from a fixed list', () => {
    const mapRecentValue = new Map();
    const selection = makeSelection({ gv_count: 'many', gv_flag: 'true', gv_mode: 'Unlit', gv_scene: '', gv_late: 'x', gv_off: 'y' }, { WIDTH: '640', EDITOR: 'true' });
    selection.mapArgument.get('WIDTH').bEnabled = false;
    selection.mapGlobalVariable.get('gv_off').bEnabled = false;
    assert.equal(RecentValue.recordRecentValues(mapRecentValue, kCatalog, selection, kOptions), true);
    assert.deepEqual(Array.from(mapRecentValue.keys()), ['globalVariable:gv_late'], 'a variable the catalog does not know is remembered as text');
});

test('recordRecentValues keeps at most kMaxRecentValueCount values and stores the normalized text', () => {
    const mapRecentValue = new Map();
    for (let index = 0; index < RecentValue.kMaxRecentValueCount + 3; index += 1)
        RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_count: ` 0${index} ` }), kOptions);
    const listValue = RecentValue.findRecentValues(mapRecentValue, EntryType.GlobalVariable, 'gv_count');
    assert.equal(listValue.length, RecentValue.kMaxRecentValueCount);
    assert.equal(listValue[0], String(RecentValue.kMaxRecentValueCount + 2), 'the integer is stored the way it is passed');
});

test('SelectionStore writes recent values, presets and the selection and reads them back', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-store-'));
    try {
        const store = new SelectionStore(root);
        assert.equal(await store.load(), '', 'no file yet is not a problem');
        const selection = makeSelection({ gv_scene: 'a.scene' }, { WIDTH: '800' });
        assert.equal(store.recordRecentValues(kCatalog, selection, kOptions), true);
        store.putPreset('first', selection);
        await store.save(selection);

        const reloaded = new SelectionStore(root);
        assert.equal(await reloaded.load(), '');
        assert.deepEqual(Array.from(reloaded.getRecentValueMap()), [['globalVariable:gv_scene', ['a.scene']], ['argument:WIDTH', ['800']]]);
        assert.deepEqual(reloaded.getPresetList().map((preset) => preset.name), ['first']);
        assert.deepEqual(reloaded.getSelection().mapGlobalVariable.get('gv_scene'), { bEnabled: true, value: 'a.scene' });
        reloaded.getRecentValueMap().get('argument:WIDTH').push('changed');
        assert.deepEqual(reloaded.getRecentValueMap().get('argument:WIDTH'), ['800'], 'the map handed out is a copy');

        await reloaded.deleteFile();
        assert.equal(reloaded.getRecentValueMap().size, 0);
        assert.equal(fs.existsSync(path.join(root, ...kStateRelativePath.split('/'))), false);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test('SelectionStore drops malformed recent values and moves an unreadable file aside', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-store-'));
    try {
        const filePath = path.join(root, ...kStateRelativePath.split('/'));
        fs.mkdirSync(path.dirname(filePath), { recursive: true });
        const listTooMany = Array.from({ length: RecentValue.kMaxRecentValueCount + 5 }, (unused, index) => `v${index}`);
        fs.writeFileSync(filePath, JSON.stringify({ format_version: 0, selection: {}, preset: [], recent_value: { 'argument:A': ['x', 3, null, 'y'], 'argument:B': 'text', 'argument:C': listTooMany } }));
        const store = new SelectionStore(root);
        assert.equal(await store.load(), '');
        assert.deepEqual(store.getRecentValueMap().get('argument:A'), ['x', 'y']);
        assert.equal(store.getRecentValueMap().has('argument:B'), false);
        assert.equal(store.getRecentValueMap().get('argument:C').length, RecentValue.kMaxRecentValueCount);

        fs.writeFileSync(filePath, '{ broken');
        const problem = await new SelectionStore(root).load();
        assert.match(problem, /unreadable/);
        assert.equal(fs.existsSync(filePath), false, 'the broken file is moved aside, not overwritten');
        assert.equal(fs.readdirSync(path.dirname(filePath)).some((name) => /\.bad-\d+\.json$/.test(name)), true);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});
