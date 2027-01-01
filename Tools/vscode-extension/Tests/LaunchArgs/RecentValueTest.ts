/**
 * @file RecentValueTest.ts
 * @brief 최근 값(`RecentValue`)과 그것을 상태 파일에 두는 `SelectionStore` 테스트입니다.
 */

import assert from 'node:assert/strict';
import * as fs from 'fs';
import * as path from 'path';
import { test } from 'node:test';

import { ValueType } from '../../Source/LaunchArgs/CatalogProfile';
import { EntryType } from '../../Source/LaunchArgs/LaunchArgumentUtil';
import * as RecentValue from '../../Source/LaunchArgs/RecentValue';
import { SelectionStore, kStateRelativePath } from '../../Source/LaunchArgs/SelectionStore';
import { makeTempFolder, writeFiles } from '../Common/TempFolder';
import { kParams, makeArgument, makeCatalog, makeSelection, makeVariable } from './CatalogFixture';

const kCatalog = makeCatalog({
    listGlobalVariable: [
        makeVariable('gv_scene', ValueType.String, ''),
        makeVariable('gv_count', ValueType.Integer, '4'),
        makeVariable('gv_flag', ValueType.Boolean, 'false'),
        makeVariable('gv_mode', ValueType.Enum, 'Lit', { listEnumerator: ['Lit', 'Unlit'] }),
    ],
    listArgument: [
        makeArgument('WIDTH', ['W'], ValueType.Integer, '1280'),
        makeArgument('EDITOR', ['EnableEditor'], ValueType.Boolean, 'false'),
    ],
});

test('recordRecentValues keeps the newest first, without duplicates', () => {
    const mapRecentValue = new Map<string, string[]>();
    assert.equal(RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'a.scene' }, { WIDTH: '800' }), kParams), true);
    assert.equal(RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'a.scene' }, { WIDTH: '800' }), kParams), false, 'the same launch again changes nothing');
    RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'b.scene' }), kParams);
    RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_scene: 'a.scene' }), kParams);
    assert.deepEqual(RecentValue.findRecentValues(mapRecentValue, EntryType.GlobalVariable, 'gv_scene'), ['a.scene', 'b.scene']);
    assert.deepEqual(RecentValue.findRecentValues(mapRecentValue, EntryType.Argument, 'WIDTH'), ['800']);
    assert.deepEqual(RecentValue.findRecentValues(mapRecentValue, EntryType.Argument, 'gv_scene'), [], 'an argument and a variable of one name do not share values');
});

test('recordRecentValues leaves out what is off, invalid, empty or picked from a fixed list', () => {
    const mapRecentValue = new Map<string, string[]>();
    const selection = makeSelection({ gv_count: 'many', gv_flag: 'true', gv_mode: 'Unlit', gv_scene: '', gv_late: 'x', gv_off: 'y' }, { WIDTH: '640', EDITOR: 'true' });
    selection.mapArgument.get('WIDTH')!.bEnabled = false;
    selection.mapGlobalVariable.get('gv_off')!.bEnabled = false;
    assert.equal(RecentValue.recordRecentValues(mapRecentValue, kCatalog, selection, kParams), true);
    assert.deepEqual(Array.from(mapRecentValue.keys()), ['globalVariable:gv_late'], 'a variable the catalog does not know is remembered as text');
});

test('recordRecentValues keeps at most kMaxRecentValueCount values and stores the normalized text', () => {
    const mapRecentValue = new Map<string, string[]>();
    for (let index = 0; index < RecentValue.kMaxRecentValueCount + 3; index += 1)
        RecentValue.recordRecentValues(mapRecentValue, kCatalog, makeSelection({ gv_count: ` 0${index} ` }), kParams);
    const listValue = RecentValue.findRecentValues(mapRecentValue, EntryType.GlobalVariable, 'gv_count');
    assert.equal(listValue.length, RecentValue.kMaxRecentValueCount);
    assert.equal(listValue[0], String(RecentValue.kMaxRecentValueCount + 2), 'the integer is stored the way it is passed');
});

test('SelectionStore writes recent values, presets and the selection and reads them back', async (context) => {
    const root = makeTempFolder(context);
    const store = new SelectionStore(root);
    assert.equal(await store.load(), '', 'no file yet is not a problem');
    const selection = makeSelection({ gv_scene: 'a.scene' }, { WIDTH: '800' });
    assert.equal(store.recordRecentValues(kCatalog, selection, kParams), true);
    store.putPreset('first', selection);
    await store.save(selection);

    const reloaded = new SelectionStore(root);
    assert.equal(await reloaded.load(), '');
    assert.deepEqual(Array.from(reloaded.getRecentValueMap()), [['globalVariable:gv_scene', ['a.scene']], ['argument:WIDTH', ['800']]]);
    assert.deepEqual(reloaded.getPresetList().map((preset) => preset.name), ['first']);
    assert.deepEqual(reloaded.getSelection().mapGlobalVariable.get('gv_scene'), { bEnabled: true, value: 'a.scene' });
    reloaded.getRecentValueMap().get('argument:WIDTH')!.push('changed');
    assert.deepEqual(reloaded.getRecentValueMap().get('argument:WIDTH'), ['800'], 'the map handed out is a copy');

    await reloaded.deleteFile();
    assert.equal(reloaded.getRecentValueMap().size, 0);
    assert.equal(fs.existsSync(path.join(root, ...kStateRelativePath.split('/'))), false);
});

test('SelectionStore drops malformed recent values and moves an unreadable file aside', async (context) => {
    const root = makeTempFolder(context);
    const filePath = path.join(root, ...kStateRelativePath.split('/'));
    const listTooMany = Array.from({ length: RecentValue.kMaxRecentValueCount + 5 }, (_, index) => `v${index}`);
    writeFiles(root, { [kStateRelativePath]: JSON.stringify({ format_version: 0, selection: {}, preset: [], recent_value: { 'argument:A': ['x', 3, null, 'y'], 'argument:B': 'text', 'argument:C': listTooMany } }) });
    const store = new SelectionStore(root);
    assert.equal(await store.load(), '');
    assert.deepEqual(store.getRecentValueMap().get('argument:A'), ['x', 'y']);
    assert.equal(store.getRecentValueMap().has('argument:B'), false);
    assert.equal(store.getRecentValueMap().get('argument:C')!.length, RecentValue.kMaxRecentValueCount);

    fs.writeFileSync(filePath, '{ broken');
    const problem = await new SelectionStore(root).load();
    assert.match(problem, /읽지 못해/);
    assert.equal(fs.existsSync(filePath), false, 'the broken file is moved aside, not overwritten');
    assert.equal(fs.readdirSync(path.dirname(filePath)).some((name) => /\.bad-\d+\.json$/.test(name)), true);
});
