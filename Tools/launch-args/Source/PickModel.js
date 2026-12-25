'use strict';

/**
 * @file PickModel.js
 * @brief 빠른 고르기(QuickPick)에 띄울 목록과, 고른 것을 선택에 옮길 의도를 만듭니다. 화면(`QuickPickPrompt`)과 흐름(`LaunchArgumentPicker`)은 이것을 모릅니다.
 * @details 목록의 원소는 QuickPick 항목 모양(`label` · `description` · `detail`)에 고른 뒤 쓸 칸을 더한 것입니다.
 *          고른 결과는 웹뷰와 같은 의도(`SelectionEdit` 의 `setGlobalVariable` · `setArgument`)로 바뀌어 한 길로 선택에 들어갑니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/PickModelTest.js`).
 */

const { ValueKind, kGeneralGroup } = require('./CatalogScanner');
const { EntryKind, validateValue, makeFlagText, computeGlobalVariableNote } = require('./LaunchArgumentUtil');

/** @brief 값 고르기 항목을 골랐을 때 하는 일입니다. */
const PickAction = Object.freeze({
    /** @brief 그 값으로 켭니다. */
    Set: 'set',
    /** @brief 명령줄에서 뺍니다(값은 기억한다). */
    Disable: 'disable',
});

const kCurrentText = '지금 값';
const kRecentText = '최근';
const kDefaultText = '기본값';
const kMissingFileText = '파일 없음';
const kSharedText = '공유';

/** @brief 항목이 처음 켜질 때 넘어갈 값을 설명 글로 적습니다(`타입 · 기본값 X`). */
function makeOffDescriptionInternal(typeText, entry) {
    return entry.defaultText === '' ? typeText : `${typeText} · ${kDefaultText} ${entry.defaultText}`;
}

/**
 * @brief 고를 수 있는 항목(배타 묶음 · 인자 · 전역 변수)의 목록을 만듭니다. 켜진 것이 먼저이고, 그 뒤는 묶음 → 인자 → 전역 변수 순입니다.
 * @param pickContext `LaunchArgumentController.getPickContext` 의 결과입니다.
 * @return `[{ entryKind, name, text, label, description, detail, bEnabled }]` — `name` 은 카탈로그 이름(묶음은 묶음 id), `text` 는 명령줄 글(묶음은 묶음 이름),
 *         `label` 은 켜진 항목에 체크 표시를 붙인 `text` 입니다.
 *         지금 빌드에 없는 변형(다른 게임 · 플러그인)의 변수는 켜져 있을 때만 넣습니다. 카탈로그에 없는 선택 항목은 넣지 않습니다(뷰에서 지운다).
 */
function makeEntryPickList(pickContext) {
    const { catalog, selection, profile, options, buildContext } = pickContext;
    const listOn = [];
    const listOff = [];
    const appendPick = (pick) => (pick.bEnabled ? listOn : listOff).push({ ...pick, text: pick.label, label: pick.bEnabled ? `$(check) ${pick.label}` : pick.label });

    for (const group of catalog.listExclusiveGroup) {
        const chosenName = selection.mapExclusiveChoice.get(group.id);
        const chosen = chosenName === undefined ? undefined : catalog.listArgument.find((argument) => argument.name === chosenName && argument.group === group.id);
        const offText = group.defaultLabel === '' ? '지정 안 함' : `지정 안 함 · ${kDefaultText} ${group.defaultLabel}`;
        appendPick({
            entryKind: EntryKind.ExclusiveGroup, name: group.id, label: group.label, bEnabled: chosen !== undefined,
            description: chosen === undefined ? offText : makeFlagText(chosen.listSpelling[0], options.commandLine), detail: '',
        });
    }
    for (const argument of catalog.listArgument) {
        if (argument.group !== kGeneralGroup)
            continue;
        const state = selection.mapArgument.get(argument.name);
        const bEnabled = state !== undefined && state.bEnabled;
        const bFlag = argument.valueKind === ValueKind.Boolean;
        let description = bFlag ? '플래그' : makeOffDescriptionInternal(argument.valueKind, argument);
        if (bEnabled)
            description = bFlag ? '' : `= ${state.value}`;
        appendPick({ entryKind: EntryKind.Argument, name: argument.name, label: makeFlagText(argument.listSpelling[0], options.commandLine), bEnabled, description, detail: argument.description });
    }
    const uniqueVariableName = new Set();
    for (const variable of catalog.listGlobalVariable) {
        const state = selection.mapGlobalVariable.get(variable.name);
        const bEnabled = state !== undefined && state.bEnabled;
        const note = computeGlobalVariableNote(variable, profile, buildContext, selection, catalog);
        if (uniqueVariableName.has(variable.name) || (note !== null && note.bHidden && bEnabled === false))
            continue;
        uniqueVariableName.add(variable.name);
        appendPick({
            entryKind: EntryKind.GlobalVariable, name: variable.name, label: makeFlagText(variable.name, options.commandLine), bEnabled,
            description: bEnabled ? `= ${state.value}` : makeOffDescriptionInternal(variable.typeName, variable),
            detail: note === null ? variable.description : `${variable.description} — ${note.text}`,
        });
    }
    return listOn.concat(listOff);
}

/**
 * @brief 배타 묶음 하나의 고르기 목록입니다. 첫 줄은 "지정 안 함"(프로그램 기본값)입니다.
 * @return `[{ name, label, description }]` — `name` 은 인자 이름이고 "지정 안 함" 은 빈 글입니다.
 */
function makeExclusiveChoicePickList(pickContext, groupId) {
    const { catalog, selection, options } = pickContext;
    const group = catalog.listExclusiveGroup.find((item) => item.id === groupId);
    const chosenName = selection.mapExclusiveChoice.get(groupId);
    const listPick = [{ name: '', label: '(지정 안 함)', description: group === undefined || group.defaultLabel === '' ? '' : `${kDefaultText} ${group.defaultLabel}` }];
    for (const argument of catalog.listArgument) {
        if (argument.group === groupId)
            listPick.push({ name: argument.name, label: argument.label, description: [makeFlagText(argument.listSpelling[0], options.commandLine)].concat(argument.name === chosenName ? [kCurrentText] : []).join(' · ') });
    }
    return listPick;
}

/**
 * @brief 항목 하나의 값 고르기 목록을 만듭니다.
 * @param entry 카탈로그 항목(전역 변수 · 인자)입니다.
 * @param state 선택의 그 항목 `{ bEnabled, value }`, 아직 없으면 undefined 입니다.
 * @param listRecentValue 그 항목의 최근 값(`RecentValue`, 앞이 최근)입니다.
 * @param listCandidate 값 출처(`ValueSource`)의 후보입니다. 없으면 빈 목록입니다.
 * @return `[{ action, value, label, description }]` — 지금 값, 최근 값, 후보(열거자 · true/false · 파일), 기본값 순이고 켜져 있으면 끝에 "빼기" 가 붙습니다.
 */
function makeValuePickList(entry, state, listRecentValue, listCandidate) {
    const currentValue = state === undefined ? '' : state.value;
    let listValue = listCandidate;
    if (entry.valueKind === ValueKind.Boolean)
        listValue = ['true', 'false'];
    else if (entry.valueKind === ValueKind.Enum && entry.listEnumerator.length > 0)
        listValue = entry.listEnumerator;
    const uniqueValue = new Set();
    const uniqueRecentValue = new Set(listRecentValue);
    const listPick = [];
    const appendValue = (value) => {
        if (value === '' || uniqueValue.has(value))
            return;
        uniqueValue.add(value);
        const listMark = [];
        if (state !== undefined && value === currentValue)
            listMark.push(kCurrentText);
        if (uniqueRecentValue.has(value))
            listMark.push(kRecentText);
        if (value === entry.defaultText)
            listMark.push(kDefaultText);
        listPick.push({ action: PickAction.Set, value, label: value, description: listMark.join(' · ') });
    };
    appendValue(currentValue);
    for (const value of listRecentValue)
        appendValue(value);
    for (const value of listValue)
        appendValue(value);
    appendValue(entry.defaultText);
    if (state !== undefined && state.bEnabled)
        listPick.push({ action: PickAction.Disable, value: '', label: '$(close) 명령줄에서 빼기', description: '값은 기억합니다' });
    return listPick;
}

/**
 * @brief 값 여럿을 한 인자로 넘기는 항목의 고르기 목록입니다(여러 개 고르기).
 * @param listCurrentValue 지금 값의 낱값들입니다. 후보에 없는 것(지워진 파일 · 손으로 적은 경로)도 골라진 채로 남깁니다.
 * @return `[{ value, label, description, bPicked }]` — 골라진 것이 먼저입니다.
 */
function makeMultiValuePickList(listCandidate, listCurrentValue) {
    const uniqueCandidate = new Set(listCandidate);
    const uniqueCurrent = new Set(listCurrentValue);
    const listPicked = listCurrentValue.map((value) => ({ value, label: value, description: uniqueCandidate.has(value) ? '' : kMissingFileText, bPicked: true }));
    const listRest = listCandidate.filter((value) => uniqueCurrent.has(value) === false).map((value) => ({ value, label: value, description: '', bPicked: false }));
    return listPicked.concat(listRest);
}

/** @brief 목록에 없는 값을 손으로 쳐서 쓸 수 있는 항목인지 묻습니다. bool 은 둘 중에서만 고릅니다. */
function canTypeValue(entry) {
    return entry.valueKind !== ValueKind.Boolean;
}

/**
 * @brief 값 고르기에서 친 글을 후보보다 먼저 둘지 묻습니다(Enter 가 첫 줄을 고른다).
 * @details 파일 · 열거자는 글을 쳐서 목록을 거르는 것이고, 그 밖의 값(숫자 · 글)은 목록이 최근 값 · 기본값뿐이라 친 것이 곧 값입니다.
 * @param bHasValueSource 값 출처(프로필 `value_sources`)가 있는 항목인지입니다.
 */
function isTypedValueFirst(entry, bHasValueSource) {
    return bHasValueSource === false && entry.valueKind !== ValueKind.Enum;
}

/**
 * @brief 손으로 친 값이 그 항목의 값으로 읽히는지 봅니다(목록에 없는 값을 쓰려 할 때).
 * @return 문제 글, 쓸 수 있으면 빈 글입니다.
 */
function validateTypedValue(entry, text) {
    const checked = validateValue(entry.valueKind, text, entry.listEnumerator);
    return checked.bValid ? '' : checked.message;
}

/**
 * @brief 프리셋 고르기 목록입니다.
 * @param listPreset `LaunchArgumentController.getPresetList` 의 결과입니다.
 * @return `[{ name, bShared, label, description, detail }]` — 둘째 줄은 불러오면 넘어갈 명령줄입니다.
 */
function makePresetPickList(listPreset) {
    return listPreset.map((preset) => ({
        name: preset.name,
        bShared: preset.bShared,
        label: preset.name,
        description: [preset.bShared ? kSharedText : '', preset.description].filter((text) => text !== '').join(' · '),
        detail: preset.shellText === '' ? '(인자 없음)' : preset.shellText,
    }));
}

/**
 * @brief 고른 것을 선택에 옮길 의도(`SelectionEdit`)로 바꿉니다.
 * @param pick `{ action, value }` 입니다.
 */
function makeEntryEdit(entryKind, name, pick) {
    const type = entryKind === EntryKind.GlobalVariable ? 'setGlobalVariable' : 'setArgument';
    return pick.action === PickAction.Disable ? { type, name, bEnabled: false } : { type, name, value: pick.value, bEnabled: true };
}

module.exports = {
    PickAction,
    makeEntryPickList,
    makeExclusiveChoicePickList,
    makeValuePickList,
    makeMultiValuePickList,
    canTypeValue,
    isTypedValueFirst,
    validateTypedValue,
    makePresetPickList,
    makeEntryEdit,
};
