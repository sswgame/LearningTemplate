'use strict';

/**
 * @file SelectionEditTest.js
 * @brief 웹뷰 의도가 선택을 고치는 규칙(`SelectionEdit`) 테스트입니다 — 값을 고치면 켜지는가, 틀린 메시지를 버리는가.
 */

const assert = require('node:assert/strict');
const test = require('node:test');

const { ValueType, kGeneralGroup } = require('../../Source/LaunchArgs/CatalogScanner');
const LaunchArgumentUtil = require('../../Source/LaunchArgs/LaunchArgumentUtil');
const { findSelectionEdit } = require('../../Source/LaunchArgs/SelectionEdit');

const kOptions = Object.freeze({ commandLine: { prefix: '-', separator: '=' }, namePrefix: 'gv_', mapCacheValue: {} });
const kCatalog = Object.freeze({
    listGlobalVariable: [
        { name: 'gv_flag', valueType: ValueType.Boolean, defaultText: 'false', variantName: '', variantCacheVariable: '', listEnumerator: [] },
        { name: 'gv_mode', valueType: ValueType.Integer, defaultText: '3', variantName: '', variantCacheVariable: '', listEnumerator: [] },
    ],
    listArgument: [
        { name: 'WIDTH', listSpelling: ['W', 'width'], valueType: ValueType.Integer, defaultText: '1280', group: kGeneralGroup },
        { name: 'EDITOR', listSpelling: ['EnableEditor'], valueType: ValueType.Boolean, defaultText: 'false', group: kGeneralGroup },
        { name: 'DX12', listSpelling: ['dx12'], valueType: ValueType.Boolean, defaultText: 'false', group: 'rhi' },
    ],
    listExclusiveGroup: [{ id: 'rhi', label: 'RHI', defaultLabel: '' }],
    listProblem: [],
});

/** @brief 의도 하나를 선택에 적용하고 "바뀌었는가" 를 돌려줍니다. */
function applyEdit(selection, message) {
    const edit = findSelectionEdit(message.type);
    assert.notEqual(edit, null, `${message.type} is a selection edit`);
    return edit(selection, message, kCatalog, kOptions);
}

test('only selection edits are found - object members are not', () => {
    assert.equal(findSelectionEdit('openLocation'), null);
    assert.equal(findSelectionEdit('toString'), null);
    assert.equal(findSelectionEdit('constructor'), null);
    assert.equal(typeof findSelectionEdit('setGlobalVariable'), 'function');
});

test('setGlobalVariable: a new value turns the entry on, an explicit flag wins, the first check uses the flipped default', () => {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    assert.equal(applyEdit(selection, { type: 'setGlobalVariable', name: 'gv_flag', bEnabled: true }), true);
    assert.deepEqual(selection.mapGlobalVariable.get('gv_flag'), { bEnabled: true, value: 'true' }, 'checking a bool passes the opposite of its default');
    applyEdit(selection, { type: 'setGlobalVariable', name: 'gv_mode', value: '7' });
    assert.deepEqual(selection.mapGlobalVariable.get('gv_mode'), { bEnabled: true, value: '7' });
    applyEdit(selection, { type: 'setGlobalVariable', name: 'gv_mode', value: '8', bEnabled: false });
    assert.deepEqual(selection.mapGlobalVariable.get('gv_mode'), { bEnabled: false, value: '8' });

    assert.equal(applyEdit(selection, { type: 'resetGlobalVariable', name: 'gv_mode' }), true);
    assert.equal(selection.mapGlobalVariable.get('gv_mode').value, '3');
    assert.equal(applyEdit(selection, { type: 'resetGlobalVariable', name: 'gv_unknown' }), false);
    assert.equal(applyEdit(selection, { type: 'removeGlobalVariable', name: 'gv_mode' }), true);
    assert.equal(applyEdit(selection, { type: 'removeGlobalVariable', name: 'gv_mode' }), false, 'nothing left to remove');
});

test('setArgument keeps the first catalog spelling and a flag always carries true', () => {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    selection.mapArgument.set('WIDTH', { bEnabled: false, value: '640', spelling: 'width' });
    applyEdit(selection, { type: 'setArgument', name: 'WIDTH', value: '800' });
    assert.deepEqual(selection.mapArgument.get('WIDTH'), { bEnabled: true, value: '800', spelling: 'W' });
    applyEdit(selection, { type: 'setArgument', name: 'EDITOR', bEnabled: true });
    assert.deepEqual(selection.mapArgument.get('EDITOR'), { bEnabled: true, value: 'true', spelling: 'EnableEditor' });
    applyEdit(selection, { type: 'resetArgument', name: 'WIDTH' });
    assert.equal(selection.mapArgument.get('WIDTH').value, '1280');
});

test('exclusive choice, custom arguments and environment follow their intents', () => {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    applyEdit(selection, { type: 'setExclusiveChoice', groupId: 'rhi', name: 'DX12' });
    assert.equal(selection.mapExclusiveChoice.get('rhi'), 'DX12');
    applyEdit(selection, { type: 'setExclusiveChoice', groupId: 'rhi', name: '' });
    assert.equal(selection.mapExclusiveChoice.has('rhi'), false);

    assert.equal(applyEdit(selection, { type: 'addCustomArgument', text: '   ' }), false);
    applyEdit(selection, { type: 'addCustomArgument', text: '-dx12 -gv_mode=5 -free "-path=a b"' });
    assert.equal(selection.mapExclusiveChoice.get('rhi'), 'DX12', 'pasted known text goes to its own slot');
    assert.deepEqual(selection.mapGlobalVariable.get('gv_mode'), { bEnabled: true, value: '5' });
    assert.deepEqual(selection.listCustomArgument, [{ text: '-free', bEnabled: true }, { text: '-path=a b', bEnabled: true }]);
    applyEdit(selection, { type: 'setCustomArgument', index: 0, text: '-gv_flag', bEnabled: false });
    assert.deepEqual(selection.listCustomArgument[0], { text: '-gv_flag', bEnabled: false }, 'text being edited stays a custom argument');
    assert.equal(applyEdit(selection, { type: 'removeCustomArgument', index: 1 }), true);
    assert.equal(selection.listCustomArgument.length, 1);

    applyEdit(selection, { type: 'addEnvironment', name: ' LOG ', value: '1' });
    applyEdit(selection, { type: 'addEnvironment', name: 'LOG', value: '2' });
    assert.deepEqual(selection.listEnvironment, [{ name: 'LOG', value: '2', bEnabled: true }], 'the same name is updated, not added twice');
    applyEdit(selection, { type: 'setEnvironment', index: 0, bEnabled: false });
    assert.equal(selection.listEnvironment[0].bEnabled, false);
    assert.equal(applyEdit(selection, { type: 'removeEnvironment', index: 0 }), true);
});

test('a list index that is not a valid position changes nothing', () => {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    selection.listCustomArgument.push({ text: '-a', bEnabled: true });
    selection.listEnvironment.push({ name: 'A', value: '1', bEnabled: true });
    for (const index of [1, -1, 0.5, '0', 'length', undefined, null]) {
        assert.equal(applyEdit(selection, { type: 'setCustomArgument', index, text: 'x' }), false, `custom index ${index}`);
        assert.equal(applyEdit(selection, { type: 'removeCustomArgument', index }), false);
        assert.equal(applyEdit(selection, { type: 'setEnvironment', index, value: 'x' }), false);
        assert.equal(applyEdit(selection, { type: 'removeEnvironment', index }), false);
    }
    assert.deepEqual(selection.listCustomArgument, [{ text: '-a', bEnabled: true }]);
    assert.deepEqual(selection.listEnvironment, [{ name: 'A', value: '1', bEnabled: true }]);
});

test('disableAll turns everything off and keeps the values', () => {
    const selection = LaunchArgumentUtil.makeEmptySelection();
    selection.mapGlobalVariable.set('gv_mode', { bEnabled: true, value: '9' });
    selection.mapArgument.set('WIDTH', { bEnabled: true, value: '800', spelling: 'W' });
    selection.mapExclusiveChoice.set('rhi', 'DX12');
    selection.listCustomArgument.push({ text: '-x', bEnabled: true });
    selection.listEnvironment.push({ name: 'A', value: '1', bEnabled: true });
    applyEdit(selection, { type: 'disableAll' });
    assert.deepEqual(LaunchArgumentUtil.composeCommandLine(kCatalog, selection, kOptions).listArgument, []);
    assert.deepEqual(LaunchArgumentUtil.composeEnvironment(selection), []);
    assert.equal(selection.mapGlobalVariable.get('gv_mode').value, '9');
    assert.equal(selection.listCustomArgument[0].text, '-x');
});
