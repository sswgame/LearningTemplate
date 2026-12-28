'use strict';

/**
 * @file RecentValue.js
 * @brief 항목마다 "최근에 실제로 넘긴 값" 을 몇 개 기억합니다 — 글 칸의 제안 목록과 값 고르기 목록의 앞줄이 됩니다.
 * @details 적는 때는 실행 · 디버그를 시작하는 순간입니다(글을 치는 도중의 값은 적지 않는다). 고를 것이 정해진 값(true/false · 열거자)은
 *          적지 않습니다 — 목록이 이미 전부 보입니다. 표는 `Map<키, 값 글 배열>`(앞이 최근)이고 상태 파일(`SelectionStore`)에 함께 둡니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/RecentValueTest.js`).
 */

const { ValueType, kGeneralGroup } = require('./CatalogScanner');
const { EntryType, findGlobalVariable, validateValue } = require('./LaunchArgumentUtil');

/** @brief 항목 하나가 기억하는 값의 수입니다. 넘으면 가장 오래된 것을 버립니다. */
const kMaxRecentValueCount = 8;

/** @brief 최근 값 표의 키입니다(`globalVariable:gv_x` · `argument:WIDTH`). 웹뷰도 같은 글로 찾습니다. */
function makeRecentKey(entryType, name) {
    return `${entryType}:${name}`;
}

/** @brief 값 하나를 그 항목의 맨 앞에 올립니다. @return 표가 바뀌었으면 true 입니다. */
function recordValueInternal(recentValueMap, key, value) {
    const previousList = recentValueMap.has(key) ? recentValueMap.get(key) : [];
    if (previousList[0] === value)
        return false;
    recentValueMap.set(key, [value].concat(previousList.filter((item) => item !== value)).slice(0, kMaxRecentValueCount));
    return true;
}

/** @brief 최근 값으로 적을 종류인지 묻습니다. 고를 것이 정해진 값은 적지 않습니다. */
function isRecordedTypeInternal(valueType, enumeratorList) {
    return valueType !== ValueType.Boolean && (valueType !== ValueType.Enum || enumeratorList.length === 0);
}

/**
 * @brief 지금 명령줄에 넘어가는 값(켜져 있고 그 종류로 읽히는 값)을 최근 값 표의 맨 앞에 올립니다.
 * @param options `{ cacheValueMap }` 입니다(같은 이름의 변형 가운데 지금 빌드의 변수를 고른다).
 * @return 표가 바뀌었으면 true 입니다.
 */
function recordRecentValues(recentValueMap, catalog, selection, options) {
    let bChanged = false;
    for (const [name, state] of selection.globalVariableMap) {
        const variable = findGlobalVariable(catalog, name, options.cacheValueMap);
        const valueType = variable === null ? ValueType.String : variable.valueType;
        const enumeratorList = variable === null ? [] : variable.enumeratorList;
        const checked = validateValue(valueType, state.value, enumeratorList);
        if (state.bEnabled && checked.bValid && checked.value !== '' && isRecordedTypeInternal(valueType, enumeratorList))
            bChanged = recordValueInternal(recentValueMap, makeRecentKey(EntryType.GlobalVariable, name), checked.value) || bChanged;
    }
    for (const argument of catalog.argumentList) {
        const state = selection.argumentMap.get(argument.name);
        if (argument.group !== kGeneralGroup || state === undefined || state.bEnabled === false || isRecordedTypeInternal(argument.valueType, []) === false)
            continue;
        const checked = validateValue(argument.valueType, state.value, []);
        if (checked.bValid && checked.value !== '')
            bChanged = recordValueInternal(recentValueMap, makeRecentKey(EntryType.Argument, argument.name), checked.value) || bChanged;
    }
    return bChanged;
}

/** @brief 항목의 최근 값(앞이 최근)입니다. 없으면 빈 목록입니다. */
function findRecentValues(recentValueMap, entryType, name) {
    const valueList = recentValueMap.get(makeRecentKey(entryType, name));
    return valueList === undefined ? [] : valueList.slice();
}

module.exports = {
    kMaxRecentValueCount,
    makeRecentKey,
    recordRecentValues,
    findRecentValues,
};
