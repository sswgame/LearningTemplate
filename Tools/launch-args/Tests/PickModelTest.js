'use strict';

/**
 * @file PickModelTest.js
 * @brief 빠른 고르기 목록과 고른 뒤의 의도(`PickModel`) 테스트입니다.
 */

const assert = require('node:assert/strict');
const test = require('node:test');

const { ValueKind } = require('../Source/CatalogScanner');
const { EntryKind } = require('../Source/LaunchArgumentUtil');
const PickModel = require('../Source/PickModel');

const kSceneEntry = Object.freeze({ name: 'gv_scene', valueKind: ValueKind.String, defaultText: '', listEnumerator: [] });
const kModeEntry = Object.freeze({ name: 'gv_mode', valueKind: ValueKind.Enum, defaultText: 'Lit', listEnumerator: ['Lit', 'Unlit', 'Wireframe'] });
const kCountEntry = Object.freeze({ name: 'gv_count', valueKind: ValueKind.Integer, defaultText: '4', listEnumerator: [] });
const kFlagEntry = Object.freeze({ name: 'gv_flag', valueKind: ValueKind.Boolean, defaultText: 'false', listEnumerator: [] });

/** @brief 목록을 `[label, description]` 쌍으로 줄입니다. */
function summarize(listPick) {
    return listPick.map((pick) => [pick.label, pick.description]);
}

test('makeValuePickList puts the current value first, then candidates, then the default', () => {
    const listPick = PickModel.makeValuePickList(kCountEntry, { bEnabled: false, value: '16' }, ['8', '16', '32']);
    assert.deepEqual(summarize(listPick), [['16', '지금 값'], ['8', ''], ['32', ''], ['4', '기본값']]);
    assert.ok(listPick.every((pick) => pick.action === PickModel.PickAction.Set), 'an entry that is off has nothing to remove');

    assert.deepEqual(summarize(PickModel.makeValuePickList(kCountEntry, undefined, [])), [['4', '기본값']], 'no state yet: nothing is marked current');
    assert.deepEqual(summarize(PickModel.makeValuePickList(kSceneEntry, undefined, ['a.scene', 'b.scene'])), [['a.scene', ''], ['b.scene', '']], 'an empty default is not listed');
});

test('makeValuePickList lists enumerators or true/false and ends with remove when the entry is on', () => {
    const listEnum = PickModel.makeValuePickList(kModeEntry, { bEnabled: true, value: 'Unlit' }, ['ignored.file']);
    assert.deepEqual(summarize(listEnum).slice(0, 3), [['Unlit', '지금 값'], ['Lit', '기본값'], ['Wireframe', '']]);
    assert.equal(listEnum[3].action, PickModel.PickAction.Disable);
    assert.equal(listEnum.length, 4);

    const listBool = PickModel.makeValuePickList(kFlagEntry, { bEnabled: true, value: 'true' }, []);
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

test('validateTypedValue checks typed text against the value kind', () => {
    assert.equal(PickModel.validateTypedValue(kCountEntry, '12'), '');
    assert.notEqual(PickModel.validateTypedValue(kCountEntry, 'twelve'), '');
    assert.equal(PickModel.validateTypedValue(kModeEntry, '2'), '', 'an integer is a valid enum value');
    assert.notEqual(PickModel.validateTypedValue(kModeEntry, 'Shaded'), '');
    assert.equal(PickModel.validateTypedValue(kSceneEntry, 'any text'), '');
});

test('makeEntryEdit gives the same intents the view sends', () => {
    assert.deepEqual(PickModel.makeEntryEdit(EntryKind.GlobalVariable, 'gv_count', { action: PickModel.PickAction.Set, value: '8' }),
        { type: 'setGlobalVariable', name: 'gv_count', value: '8', bEnabled: true });
    assert.deepEqual(PickModel.makeEntryEdit(EntryKind.Argument, 'SCENARIO', { action: PickModel.PickAction.Set, value: 'a,b' }),
        { type: 'setArgument', name: 'SCENARIO', value: 'a,b', bEnabled: true });
    assert.deepEqual(PickModel.makeEntryEdit(EntryKind.Argument, 'SCENARIO', { action: PickModel.PickAction.Disable, value: '' }),
        { type: 'setArgument', name: 'SCENARIO', bEnabled: false });
});
