/**
 * @file ValueSource.ts
 * @brief 값을 작업 폴더의 파일에서 고르는 항목(프로필 `value_sources`)의 후보 값을 만듭니다 — 시나리오 · 씬처럼 값이 파일 경로인 인자.
 * @details 프로필이 "이 인자의 값은 이 glob 의 파일" 이라고 적고, 파일 경로를 넘길 값으로 바꾸는 규칙(앞머리 떼기 · 붙이기)도 적습니다
 *          (`Content/engine/dev/automation/a.scenario.xml` → `dev/engine/automation/a.scenario.xml`). 값 여럿을 한 인자로 넘기는 항목은 구분 글(`separator`)을 적습니다.
 *          파일은 고를 때 걷습니다(켤 때 걷지 않는다). vscode 를 모르는 순수 모듈입니다(`Tests/LaunchArgs/ValueSourceTest.ts`).
 */

import * as fs from 'fs';

import { collectGlobFiles, FolderReader } from '../Common/FileScan';
import type { Profile, ValueSource } from './CatalogProfile';
import { EntryType } from './LaunchArgumentUtil';

/** @brief 항목(종류 · 이름)의 값 출처입니다. 프로필에 없으면 null 입니다. */
export function findValueSource(profile: Profile, entryType: EntryType, name: string): ValueSource | null {
    for (const valueSource of profile.listValueSource) {
        const listName = entryType === EntryType.GlobalVariable ? valueSource.listGlobalVariable : valueSource.listArgument;
        if (listName.includes(name))
            return valueSource;
    }
    return null;
}

/**
 * @brief 출처의 파일을 걸어 넘길 수 있는 값 목록(글자 순 · 중복 없음)을 만듭니다.
 * @param fileSystem `fs.promises` 모양의 `readdir` 입니다.
 */
export async function collectValueCandidates(workspaceRoot: string, valueSource: ValueSource, fileSystem: FolderReader = fs.promises): Promise<string[]> {
    const uniqueValue = new Set<string>();
    for (const file of valueSource.listFile) {
        for (const relativePath of await collectGlobFiles(workspaceRoot, [file.glob], fileSystem)) {
            const bodyPath = relativePath.startsWith(file.stripPrefix) ? relativePath.slice(file.stripPrefix.length) : relativePath;
            uniqueValue.add(`${file.prefix}${bodyPath}`);
        }
    }
    return Array.from(uniqueValue).sort();
}

/** @brief 값 글을 낱값으로 나눕니다. 구분 글이 없는 출처는 값 하나입니다. 빈 낱값은 버립니다. */
export function splitValueText(valueSource: ValueSource, valueText: string): string[] {
    const listPart = valueSource.separator === '' ? [valueText] : valueText.split(valueSource.separator);
    return listPart.map((part) => part.trim()).filter((part) => part !== '');
}

/** @brief 낱값들을 값 글 하나로 잇습니다. */
export function joinValueList(valueSource: ValueSource, listValue: string[]): string {
    return listValue.join(valueSource.separator);
}
