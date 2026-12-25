'use strict';

/**
 * @file SelectionEdit.js
 * @brief 웹뷰가 보내는 "선택을 고치는 의도" 를 한 표에 둡니다. 의도 하나가 함수 하나이고, 의도를 더하는 곳은 이 표뿐입니다.
 * @details 함수는 `(selection, message, catalog, options) → 바뀌었는가` 모양입니다. 선택을 그 자리에서 고치고, 화면 갱신 · 디스크 쓰기는
 *          부른 쪽(`LaunchArgumentController.handleMessage`)이 합니다. `options` 는 `LaunchArgumentUtil` 이 받는 것과 같습니다
 *          (`{ commandLine, namePrefix, mapCacheValue }`). 메시지는 웹뷰에서 오므로 칸마다 형식을 확인하고 씁니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/SelectionEditTest.js`).
 */

const { ValueKind, kGeneralGroup } = require('./CatalogScanner');
const LaunchArgumentUtil = require('./LaunchArgumentUtil');

/** @brief 값 · 켜짐 칸을 상태에 옮깁니다. 값을 바꾸면 켭니다(고친다는 것은 넘기고 싶다는 뜻) — 켜짐을 함께 보냈으면 그것을 따릅니다. */
function applyValueAndEnabledInternal(state, message) {
    if (typeof message.value === 'string') {
        state.value = message.value;
        if (typeof message.bEnabled !== 'boolean')
            state.bEnabled = true;
    }
    if (typeof message.bEnabled === 'boolean')
        state.bEnabled = message.bEnabled;
}

/** @brief 목록의 @p index 번째 항목입니다. 정수가 아니거나 범위 밖이면 undefined 입니다. */
function findListItemInternal(list, index) {
    return Number.isInteger(index) ? list[index] : undefined;
}

/** @brief 웹뷰 의도 이름 → 선택을 고치는 함수입니다. */
const kSelectionEdit = Object.freeze({
    /** @brief 전역 변수 칸을 켜고 끄거나 값을 바꿉니다. */
    setGlobalVariable(selection, message, catalog, options) {
        const name = String(message.name);
        const variable = LaunchArgumentUtil.findGlobalVariable(catalog, name, options.mapCacheValue);
        const previous = selection.mapGlobalVariable.get(name);
        const state = previous === undefined ? { bEnabled: false, value: variable === null ? '' : LaunchArgumentUtil.makeInitialValue(variable) } : { ...previous };
        applyValueAndEnabledInternal(state, message);
        selection.mapGlobalVariable.set(name, state);
        return true;
    },

    /** @brief 전역 변수 값을 기본값으로 되돌립니다(켜짐 상태는 그대로). */
    resetGlobalVariable(selection, message, catalog, options) {
        const name = String(message.name);
        const variable = LaunchArgumentUtil.findGlobalVariable(catalog, name, options.mapCacheValue);
        const state = selection.mapGlobalVariable.get(name);
        if (variable === null || state === undefined)
            return false;
        state.value = variable.defaultText;
        return true;
    },

    /** @brief 카탈로그에 없는(소스에서 사라진) 전역 변수 칸을 선택에서 지웁니다. */
    removeGlobalVariable(selection, message) {
        return selection.mapGlobalVariable.delete(String(message.name));
    },

    /** @brief 인자 칸을 켜고 끄거나 값을 바꿉니다. 철자는 카탈로그의 첫 철자로 맞추고, 플래그의 값은 늘 `true` 입니다. */
    setArgument(selection, message, catalog) {
        const name = String(message.name);
        const argument = catalog.listArgument.find((item) => item.name === name && item.group === kGeneralGroup);
        const previous = selection.mapArgument.get(name);
        let state;
        if (previous !== undefined)
            state = { ...previous };
        else if (argument !== undefined)
            state = { bEnabled: false, value: LaunchArgumentUtil.makeInitialValue(argument), spelling: argument.listSpelling[0] };
        else
            state = { bEnabled: false, value: '', spelling: '' };
        if (argument !== undefined)
            state.spelling = argument.listSpelling[0];
        if (argument !== undefined && argument.valueKind === ValueKind.Boolean)
            state.value = 'true';
        applyValueAndEnabledInternal(state, message);
        selection.mapArgument.set(name, state);
        return true;
    },

    /** @brief 인자 값을 기본값으로 되돌립니다. */
    resetArgument(selection, message, catalog) {
        const name = String(message.name);
        const argument = catalog.listArgument.find((item) => item.name === name);
        const state = selection.mapArgument.get(name);
        if (argument === undefined || state === undefined)
            return false;
        state.value = argument.defaultText;
        return true;
    },

    /** @brief 카탈로그에 없는 인자 칸을 선택에서 지웁니다. */
    removeArgument(selection, message) {
        return selection.mapArgument.delete(String(message.name));
    },

    /** @brief 배타 묶음(예: 그래픽 백엔드)에서 인자 하나를 고릅니다. 빈 글이면 고르지 않습니다(프로그램 기본값). */
    setExclusiveChoice(selection, message) {
        const groupId = String(message.groupId);
        const name = typeof message.name === 'string' ? message.name : '';
        if (name === '')
            selection.mapExclusiveChoice.delete(groupId);
        else
            selection.mapExclusiveChoice.set(groupId, name);
        return true;
    },

    /** @brief 사용자 인자를 더합니다. 여러 개를 한 줄로 붙여 넣어도 되고, 카탈로그가 아는 것은 제 칸(전역 변수 · 인자)으로 갑니다. */
    addCustomArgument(selection, message, catalog, options) {
        const listText = LaunchArgumentUtil.splitCommandLineText(String(message.text));
        if (listText.length === 0)
            return false;
        for (const text of listText)
            selection.listCustomArgument.push({ text, bEnabled: true });
        LaunchArgumentUtil.adoptKnownCustomArguments(selection, catalog, options);
        return true;
    },

    /** @brief 사용자 인자 한 줄의 글 · 켜짐을 바꿉니다. 고치는 중인 글은 제 칸으로 옮기지 않습니다(치는 도중에 사라지지 않게). */
    setCustomArgument(selection, message) {
        const item = findListItemInternal(selection.listCustomArgument, message.index);
        if (item === undefined)
            return false;
        if (typeof message.text === 'string')
            item.text = message.text;
        if (typeof message.bEnabled === 'boolean')
            item.bEnabled = message.bEnabled;
        return true;
    },

    /** @brief 사용자 인자 한 줄을 지웁니다. */
    removeCustomArgument(selection, message) {
        if (findListItemInternal(selection.listCustomArgument, message.index) === undefined)
            return false;
        selection.listCustomArgument.splice(message.index, 1);
        return true;
    },

    /** @brief 환경 변수를 더합니다. 같은 이름이 있으면 그 값을 바꾸고 켭니다. */
    addEnvironment(selection, message) {
        const name = String(message.name).trim();
        if (name === '')
            return false;
        const value = typeof message.value === 'string' ? message.value : '';
        const existing = selection.listEnvironment.find((item) => item.name === name);
        if (existing !== undefined) {
            existing.value = value;
            existing.bEnabled = true;
        } else {
            selection.listEnvironment.push({ name, value, bEnabled: true });
        }
        return true;
    },

    /** @brief 환경 변수 한 줄의 이름 · 값 · 켜짐을 바꿉니다. */
    setEnvironment(selection, message) {
        const item = findListItemInternal(selection.listEnvironment, message.index);
        if (item === undefined)
            return false;
        if (typeof message.name === 'string')
            item.name = message.name;
        if (typeof message.value === 'string')
            item.value = message.value;
        if (typeof message.bEnabled === 'boolean')
            item.bEnabled = message.bEnabled;
        return true;
    },

    /** @brief 환경 변수 한 줄을 지웁니다. */
    removeEnvironment(selection, message) {
        if (findListItemInternal(selection.listEnvironment, message.index) === undefined)
            return false;
        selection.listEnvironment.splice(message.index, 1);
        return true;
    },

    /** @brief 모든 항목을 끕니다. 값은 기억합니다. */
    disableAll(selection) {
        for (const state of selection.mapGlobalVariable.values())
            state.bEnabled = false;
        for (const state of selection.mapArgument.values())
            state.bEnabled = false;
        selection.mapExclusiveChoice.clear();
        for (const item of selection.listCustomArgument)
            item.bEnabled = false;
        for (const item of selection.listEnvironment)
            item.bEnabled = false;
        return true;
    },
});

/** @brief 의도 이름의 고치는 함수입니다. 선택을 고치는 의도가 아니면 null 입니다. */
function findSelectionEdit(type) {
    return Object.prototype.hasOwnProperty.call(kSelectionEdit, type) ? kSelectionEdit[type] : null;
}

module.exports = {
    findSelectionEdit,
};
