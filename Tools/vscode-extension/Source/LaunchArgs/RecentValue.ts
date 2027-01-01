/**
 * @file RecentValue.ts
 * @brief 항목마다 "최근에 실제로 넘긴 값" 을 몇 개 기억합니다 — 글 칸의 제안 목록과 값 고르기 목록의 앞줄이 됩니다.
 * @details 적는 때는 실행 · 디버그를 시작하는 순간입니다(글을 치는 도중의 값은 적지 않는다). 고를 것이 정해진 값(true/false · 열거자)은
 *          적지 않습니다 — 목록이 이미 전부 보입니다. 표는 `Map<키, 값 글 배열>`(앞이 최근)이고 상태 파일(`SelectionStore`)에 함께 둡니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/LaunchArgs/RecentValueTest.ts`).
 */

import { ValueType } from './CatalogProfile';
import { Catalog, kGeneralGroup } from './CatalogScanner';
import { CommandLineParams, EntryType, findGlobalVariable, Selection, validateValue } from './LaunchArgumentUtil';

export type RecentValueMap = Map<string, string[]>;

/** @brief 항목 하나가 기억하는 값의 수입니다. 넘으면 가장 오래된 것을 버립니다. */
export const kMaxRecentValueCount = 8;

/** @brief 최근 값 표의 키입니다(`globalVariable:gv_x` · `argument:WIDTH`). 웹뷰에는 항목마다 실어 보냅니다. */
export function makeRecentKey(entryType: EntryType, name: string): string {
    return `${entryType}:${name}`;
}

/** @brief 값 하나를 그 항목의 맨 앞에 올립니다. @return 표가 바뀌었으면 true 입니다. */
function recordValue(mapRecentValue: RecentValueMap, key: string, value: string): boolean {
    const listPrevious = mapRecentValue.get(key) ?? [];
    if (listPrevious[0] === value)
        return false;
    mapRecentValue.set(key, [value].concat(listPrevious.filter((item) => item !== value)).slice(0, kMaxRecentValueCount));
    return true;
}

/** @brief 최근 값으로 적을 종류인지 묻습니다. 고를 것이 정해진 값은 적지 않습니다. */
function isRecordedType(valueType: ValueType, listEnumerator: string[]): boolean {
    return valueType !== ValueType.Boolean && (valueType !== ValueType.Enum || listEnumerator.length === 0);
}

/**
 * @brief 지금 명령줄에 넘어가는 값(켜져 있고 그 종류로 읽히는 값)을 최근 값 표의 맨 앞에 올립니다.
 * @param params `{ mapCacheValue }` 입니다(같은 이름의 변형 가운데 지금 빌드의 변수를 고른다).
 * @return 표가 바뀌었으면 true 입니다.
 */
export function recordRecentValues(mapRecentValue: RecentValueMap, catalog: Catalog, selection: Selection, params: Pick<CommandLineParams, 'mapCacheValue'>): boolean {
    let bChanged = false;
    for (const [name, state] of selection.mapGlobalVariable) {
        const variable = findGlobalVariable(catalog, name, params.mapCacheValue);
        const valueType = variable === null ? ValueType.String : variable.valueType;
        const listEnumerator = variable === null ? [] : variable.listEnumerator;
        const checked = validateValue(valueType, state.value, listEnumerator);
        if (state.bEnabled && checked.bValid && checked.value !== '' && isRecordedType(valueType, listEnumerator))
            bChanged = recordValue(mapRecentValue, makeRecentKey(EntryType.GlobalVariable, name), checked.value) || bChanged;
    }
    for (const argument of catalog.listArgument) {
        const state = selection.mapArgument.get(argument.name);
        if (argument.group !== kGeneralGroup || state === undefined || state.bEnabled === false || isRecordedType(argument.valueType, []) === false)
            continue;
        const checked = validateValue(argument.valueType, state.value, []);
        if (checked.bValid && checked.value !== '')
            bChanged = recordValue(mapRecentValue, makeRecentKey(EntryType.Argument, argument.name), checked.value) || bChanged;
    }
    return bChanged;
}

/** @brief 항목의 최근 값(앞이 최근)입니다. 없으면 빈 목록입니다. */
export function findRecentValues(mapRecentValue: RecentValueMap, entryType: EntryType, name: string): string[] {
    return mapRecentValue.get(makeRecentKey(entryType, name))?.slice() ?? [];
}
