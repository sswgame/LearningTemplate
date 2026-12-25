'use strict';

/**
 * @file PickModel.js
 * @brief 빠른 고르기(QuickPick)에 띄울 목록과, 고른 것을 선택에 옮길 의도를 만듭니다. 화면(`QuickPickPrompt`)과 흐름(`LaunchArgumentPicker`)은 이것을 모릅니다.
 * @details 목록의 원소는 QuickPick 항목 모양(`label` · `description` · `detail`)에 고른 뒤 쓸 칸을 더한 것입니다.
 *          고른 결과는 웹뷰와 같은 의도(`SelectionEdit` 의 `setGlobalVariable` · `setArgument`)로 바뀌어 한 길로 선택에 들어갑니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/PickModelTest.js`).
 */

const { ValueKind } = require('./CatalogScanner');
const { EntryKind, validateValue } = require('./LaunchArgumentUtil');

/** @brief 값 고르기 항목을 골랐을 때 하는 일입니다. */
const PickAction = Object.freeze({
    /** @brief 그 값으로 켭니다. */
    Set: 'set',
    /** @brief 명령줄에서 뺍니다(값은 기억한다). */
    Disable: 'disable',
});

const kCurrentText = '지금 값';
const kDefaultText = '기본값';
const kMissingFileText = '파일 없음';

/**
 * @brief 항목 하나의 값 고르기 목록을 만듭니다.
 * @param entry 카탈로그 항목(전역 변수 · 인자)입니다.
 * @param state 선택의 그 항목 `{ bEnabled, value }`, 아직 없으면 undefined 입니다.
 * @param listCandidate 값 출처(`ValueSource`)의 후보입니다. 없으면 빈 목록입니다.
 * @return `[{ action, value, label, description }]` — 지금 값, 후보(열거자 · true/false · 파일), 기본값 순이고 켜져 있으면 끝에 "빼기" 가 붙습니다.
 */
function makeValuePickList(entry, state, listCandidate) {
    const currentValue = state === undefined ? '' : state.value;
    let listValue = listCandidate;
    if (entry.valueKind === ValueKind.Boolean)
        listValue = ['true', 'false'];
    else if (entry.valueKind === ValueKind.Enum && entry.listEnumerator.length > 0)
        listValue = entry.listEnumerator;
    const uniqueValue = new Set();
    const listPick = [];
    const appendValue = (value) => {
        if (value === '' || uniqueValue.has(value))
            return;
        uniqueValue.add(value);
        const listMark = [];
        if (state !== undefined && value === currentValue)
            listMark.push(kCurrentText);
        if (value === entry.defaultText)
            listMark.push(kDefaultText);
        listPick.push({ action: PickAction.Set, value, label: value, description: listMark.join(' · ') });
    };
    appendValue(currentValue);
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
 * @brief 손으로 친 값이 그 항목의 값으로 읽히는지 봅니다(목록에 없는 값을 쓰려 할 때).
 * @return 문제 글, 쓸 수 있으면 빈 글입니다.
 */
function validateTypedValue(entry, text) {
    const checked = validateValue(entry.valueKind, text, entry.listEnumerator);
    return checked.bValid ? '' : checked.message;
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
    makeValuePickList,
    makeMultiValuePickList,
    canTypeValue,
    validateTypedValue,
    makeEntryEdit,
};
