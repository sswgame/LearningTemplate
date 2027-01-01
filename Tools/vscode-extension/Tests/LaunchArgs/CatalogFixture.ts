/**
 * @file CatalogFixture.ts
 * @brief 카탈로그를 쓰는 테스트가 함께 쓰는 견본입니다.
 */

import { ValueType } from '../../Source/LaunchArgs/CatalogProfile';
import { Argument, Catalog, GlobalVariable, kGeneralGroup } from '../../Source/LaunchArgs/CatalogScanner';
import { CommandLineParams, ItemState, makeEmptySelection, Selection } from '../../Source/LaunchArgs/LaunchArgumentUtil';
import { LiteralType } from '../../Source/Common/CppText';

export const kParams: CommandLineParams = { commandLine: { prefix: '-', separator: '=' }, namePrefix: 'gv_', mapCacheValue: {} };

export function makeVariable(name: string, valueType: ValueType, defaultText: string, extra: Partial<GlobalVariable> = {}): GlobalVariable {
    return {
        name, typeName: valueType, valueType, defaultText, defaultLiteralType: LiteralType.Expression, description: '', tag: '', moduleName: 'Engine', variantName: '', variantCacheVariable: '',
        relativePath: 'Source/Engine/A.cpp', lineNumber: 1, listEnumerator: [], ...extra,
    };
}

export function makeArgument(name: string, listSpelling: string[], valueType: ValueType, defaultText: string, extra: Partial<Argument> = {}): Argument {
    return { name, listSpelling, valueType, defaultText, description: '', group: kGeneralGroup, label: name, relativePath: 'args.xxx', lineNumber: 1, ...extra };
}

export function makeCatalog(extra: Partial<Catalog>): Catalog {
    return { listGlobalVariable: [], listTag: [], listArgument: [], listExclusiveGroup: [], listProblem: [], ...extra };
}

/** @brief 전역 변수 · 인자를 켠 선택을 만듭니다(`{ 이름: 값 }`). */
export function makeSelection(mapVariableValue: Record<string, string>, mapArgumentValue: Record<string, string> = {}): Selection {
    const makeStates = (mapValue: Record<string, string>): Map<string, ItemState> => new Map(Object.entries(mapValue).map(([name, value]) => [name, { bEnabled: true, value }]));
    return { ...makeEmptySelection(), mapGlobalVariable: makeStates(mapVariableValue), mapArgument: makeStates(mapArgumentValue) };
}
