'use strict';

/**
 * @file PickModelTest.js
 * @brief 빠른 고르기 목록과 고른 뒤의 의도(`PickModel`) 테스트입니다.
 */

const assert = require('node:assert/strict');
const test = require('node:test');

const CatalogProfile = require('../../Source/LaunchArgs/CatalogProfile');
const { ValueType, kGeneralGroup } = require('../../Source/LaunchArgs/CatalogScanner');
const LaunchArgumentUtil = require('../../Source/LaunchArgs/LaunchArgumentUtil');
const PickModel = require('../../Source/LaunchArgs/PickModel');

const { EntryType } = LaunchArgumentUtil;

const kSceneEntry = Object.freeze({ name: 'gv_scene', valueType: ValueType.String, defaultText: '', listEnumerator: [] });
const kModeEntry = Object.freeze({ name: 'gv_mode', valueType: ValueType.Enum, defaultText: 'Lit', listEnumerator: ['Lit', 'Unlit', 'Wireframe'] });
const kCountEntry = Object.freeze({ name: 'gv_count', valueType: ValueType.Integer, defaultText: '4', listEnumerator: [] });
const kFlagEntry = Object.freeze({ name: 'gv_flag', valueType: ValueType.Boolean, defaultText: 'false', listEnumerator: [] });

/** @brief 목록을 `[label, description]` 쌍으로 줄입니다. */
function summarize(listPick) {
    return listPick.map((pick) => [pick.label, pick.description]);
}

/** @brief 묶음 하나 · 인자 둘 · 전역 변수 셋(하나는 다른 게임의 변형)이 든 고르기 문맥입니다. */
function makePickContext() {
    const makeVariable = (name, typeName, valueType, defaultText, description, extra) => ({
        name, typeName, valueType, defaultText, description, tag: '', moduleName: 'Engine', variantName: '', variantCacheVariable: '', listEnumerator: [], ...extra,
    });
    const makeArgument = (name, spelling, valueType, defaultText, description, group, label) => ({ name, listSpelling: [spelling], valueType, defaultText, description, group, label });
    const selection = LaunchArgumentUtil.makeEmptySelection();
    selection.mapGlobalVariable.set('gv_scene', { bEnabled: true, value: 'a.scene' });
    selection.mapArgument.set('WIDTH', { bEnabled: false, value: '800', spelling: 'W' });
    return {
        catalog: {
            listGlobalVariable: [
                makeVariable('gv_count', 'int32', ValueType.Integer, '4', 'How many'),
                makeVariable('gv_game', 'int32', ValueType.Integer, '0', 'Other game only', { variantName: 'Other', variantCacheVariable: 'GAME' }),
                makeVariable('gv_scene', 'sw::GlobalString', ValueType.String, '', 'First scene'),
            ],
            listArgument: [
                makeArgument('WIDTH', 'W', ValueType.Integer, '1280', 'Window width', kGeneralGroup, 'WIDTH'),
                makeArgument('EDITOR', 'EnableEditor', ValueType.Boolean, 'false', 'Loads the editor', kGeneralGroup, 'EDITOR'),
                makeArgument('DX11', 'dx11', ValueType.Boolean, 'false', '', 'rhi', 'DirectX11'),
                makeArgument('DX12', 'dx12', ValueType.Boolean, 'false', '', 'rhi', 'DirectX12'),
            ],
            listExclusiveGroup: [{ id: 'rhi', label: 'RHI', defaultLabel: 'DirectX12' }],
            listProblem: [],
        },
        selection,
        profile: CatalogProfile.makeEmptyProfile(),
        options: { commandLine: { prefix: '-', separator: '=' }, namePrefix: 'gv_', mapCacheValue: { GAME: 'Hub' } },
        buildContext: { bKnown: true, mapCacheValue: { GAME: 'Hub' } },
        workspaceRoot: '',
    };
}

test('makeEntryPickList lists what is on first, then groups, arguments and variables of this build', () => {
    const pickContext = makePickContext();
    assert.deepEqual(PickModel.makeEntryPickList(pickContext).map((pick) => [pick.entryType, pick.name, pick.label, pick.description, pick.detail]), [
        [EntryType.GlobalVariable, 'gv_scene', '$(check) -gv_scene', '= a.scene', 'First scene'],
        [EntryType.ExclusiveGroup, 'rhi', 'RHI', '지정 안 함 · 기본값 DirectX12', ''],
        [EntryType.Argument, 'WIDTH', '-W', 'int · 기본값 1280', 'Window width'],
        [EntryType.Argument, 'EDITOR', '-EnableEditor', '플래그', 'Loads the editor'],
        [EntryType.GlobalVariable, 'gv_count', '-gv_count', 'int32 · 기본값 4', 'How many'],
    ], 'gv_game belongs to another game and is left out');

    pickContext.selection.mapExclusiveChoice.set('rhi', 'DX11');
    pickContext.selection.mapArgument.set('EDITOR', { bEnabled: true, value: 'true', spelling: 'EnableEditor' });
    pickContext.selection.mapGlobalVariable.set('gv_game', { bEnabled: true, value: '2' });
    const listOn = PickModel.makeEntryPickList(pickContext).filter((pick) => pick.bEnabled);
    assert.deepEqual(listOn.map((pick) => [pick.text, pick.description]), [['RHI', '-dx11'], ['-EnableEditor', ''], ['-gv_game', '= 2'], ['-gv_scene', '= a.scene']]);
    assert.ok(listOn.find((pick) => pick.name === 'gv_game').detail.includes('Other'), 'a variable that is on but not in this build says so');
});

test('makeExclusiveChoicePickList starts with no choice and marks the chosen flag', () => {
    const pickContext = makePickContext();
    pickContext.selection.mapExclusiveChoice.set('rhi', 'DX12');
    assert.deepEqual(PickModel.makeExclusiveChoicePickList(pickContext, 'rhi').map((pick) => [pick.name, pick.label, pick.description]), [
        ['', '(지정 안 함)', '기본값 DirectX12'],
        ['DX11', 'DirectX11', '-dx11'],
        ['DX12', 'DirectX12', '-dx12 · 지금 값'],
    ]);
});

test('makeValuePickList puts the current value first, then recent values, candidates and the default', () => {
    const listPick = PickModel.makeValuePickList(kCountEntry, { bEnabled: false, value: '16' }, ['64', '16', '4'], ['8', '16', '32']);
    assert.deepEqual(summarize(listPick), [['16', '지금 값 · 최근'], ['64', '최근'], ['4', '최근 · 기본값'], ['8', ''], ['32', '']]);
    assert.ok(listPick.every((pick) => pick.action === PickModel.PickAction.Set), 'an entry that is off has nothing to remove');

    assert.deepEqual(summarize(PickModel.makeValuePickList(kCountEntry, undefined, [], [])), [['4', '기본값']], 'no state yet: nothing is marked current');
    assert.deepEqual(summarize(PickModel.makeValuePickList(kSceneEntry, undefined, [], ['a.scene', 'b.scene'])), [['a.scene', ''], ['b.scene', '']], 'an empty default is not listed');
});

test('makeValuePickList lists enumerators or true/false and ends with remove when the entry is on', () => {
    const listEnum = PickModel.makeValuePickList(kModeEntry, { bEnabled: true, value: 'Unlit' }, [], ['ignored.file']);
    assert.deepEqual(summarize(listEnum).slice(0, 3), [['Unlit', '지금 값'], ['Lit', '기본값'], ['Wireframe', '']]);
    assert.equal(listEnum[3].action, PickModel.PickAction.Disable);
    assert.equal(listEnum.length, 4);

    const listBool = PickModel.makeValuePickList(kFlagEntry, { bEnabled: true, value: 'true' }, [], []);
    assert.deepEqual(summarize(listBool).slice(0, 2), [['true', '지금 값'], ['false', '기본값']]);
    assert.equal(PickModel.canTypeValue(kFlagEntry), false);
    assert.equal(PickModel.canTypeValue(kModeEntry), true, 'an enum also takes an integer');
});

test('makeMultiValuePickList keeps what is picked first, also values with no file', () => {
    const listPick = PickModel.makeMultiValuePickList(['a', 'b', 'c'], ['c', 'gone']);
    assert.deepEqual(listPick.map((pick) => [pick.value, pick.bPicked, pick.description]), [
        ['c', true, ''],
        ['gone', true, '파일 없음'],
        ['a', false, ''],
        ['b', false, ''],
    ]);
    assert.deepEqual(PickModel.makeMultiValuePickList([], []), []);
});

test('validateTypedValue checks typed text against the value type', () => {
    assert.equal(PickModel.validateTypedValue(kCountEntry, '12'), '');
    assert.notEqual(PickModel.validateTypedValue(kCountEntry, 'twelve'), '');
    assert.equal(PickModel.validateTypedValue(kModeEntry, '2'), '', 'an integer is a valid enum value');
    assert.notEqual(PickModel.validateTypedValue(kModeEntry, 'Shaded'), '');
    assert.equal(PickModel.validateTypedValue(kSceneEntry, 'any text'), '');
});

test('isTypedValueFirst: files and enumerators are searched, other values are typed', () => {
    assert.equal(PickModel.isTypedValueFirst(kCountEntry, false), true);
    assert.equal(PickModel.isTypedValueFirst(kSceneEntry, false), true);
    assert.equal(PickModel.isTypedValueFirst(kSceneEntry, true), false);
    assert.equal(PickModel.isTypedValueFirst(kModeEntry, false), false);
});

test('makePresetPickList shows what loading passes and marks shared presets', () => {
    const listPick = PickModel.makePresetPickList([
        { name: 'mine', bShared: false, description: '', createdAt: '2026-12-25T00:00:00.000Z', argumentCount: 1, shellText: '-dx12' },
        { name: 'empty', bShared: false, description: '', createdAt: '', argumentCount: 0, shellText: '' },
        { name: 'editor', bShared: true, description: 'Loads the editor', createdAt: '', argumentCount: 1, shellText: '-EnableEditor' },
    ]);
    assert.deepEqual(listPick.map((pick) => [pick.name, pick.bShared, pick.label, pick.description, pick.detail]), [
        ['mine', false, 'mine', '', '-dx12'],
        ['empty', false, 'empty', '', '(인자 없음)'],
        ['editor', true, 'editor', '공유 · Loads the editor', '-EnableEditor'],
    ]);
});

test('makeEntryEdit gives the same intents the view sends', () => {
    assert.deepEqual(PickModel.makeEntryEdit(EntryType.GlobalVariable, 'gv_count', { action: PickModel.PickAction.Set, value: '8' }),
        { type: 'setGlobalVariable', name: 'gv_count', value: '8', bEnabled: true });
    assert.deepEqual(PickModel.makeEntryEdit(EntryType.Argument, 'SCENARIO', { action: PickModel.PickAction.Set, value: 'a,b' }),
        { type: 'setArgument', name: 'SCENARIO', value: 'a,b', bEnabled: true });
    assert.deepEqual(PickModel.makeEntryEdit(EntryType.Argument, 'SCENARIO', { action: PickModel.PickAction.Disable, value: '' }),
        { type: 'setArgument', name: 'SCENARIO', bEnabled: false });
});
