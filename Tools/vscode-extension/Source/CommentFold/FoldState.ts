/**
 * @file FoldState.ts
 * @brief 문서마다 "어느 종류의 주석이 접혀 있는가" 를 다룹니다 — 토글 방향, 화면에서 본 것으로 기억 바로잡기, 세션을 넘는 파일별 기억.
 * @details VS Code 에는 "이 범위가 접혀 있는가" 를 묻는 API 가 없습니다. 그래서 확장이 접고 편 것을 기억하되, 편집기가 주는 보이는 줄
 *          (`visibleRanges` — 접힌 줄은 빠진다)로 그 기억을 바로잡습니다(사용자가 손으로 펴거나 VS Code 가 접힘을 되살린 경우).
 *          vscode 를 모르는 순수 모듈입니다(`Tests/CommentFold/FoldStateTest.ts`).
 */

import { FoldRange, FoldType, LineRange } from './CommentScanner';

/** @brief 접는 종류 전부입니다(상태 표시 · 기억의 순서). */
export const kListFoldType = [FoldType.Header, FoldType.Doc, FoldType.Plain] as const;
/** @brief 기억하는 파일 수입니다. 넘으면 가장 오래 건드리지 않은 파일부터 잊습니다. */
export const kMaxRememberedFileCount = 500;

/** @brief 줄이 보이는 범위 가운데 하나에 드는지 묻습니다. */
function isLineVisible(listVisibleRange: readonly LineRange[], line: number): boolean {
    return listVisibleRange.some((visibleRange) => visibleRange.start <= line && line <= visibleRange.end);
}

/**
 * @brief 기억한 접힘 상태를 편집기에 보이는 줄로 바로잡습니다.
 * @details 화면 안에 있는 범위만 판정합니다: 시작 줄이 보이는데 그다음 줄이 안 보이면 접힌 것, 둘 다 보이면 펴진 것입니다.
 *          한 종류에서 화면에 있는 범위가 모두 접혀 있으면 "접힘" 으로, 모두 펴져 있으면 "펴짐" 으로 고칩니다.
 *          섞여 있거나 화면에 그 종류가 없으면 기억대로 둡니다.
 * @param uniqueFoldedType 기억한 접힌 종류입니다. 바꾸지 않습니다.
 * @param listVisibleRange 보이는 줄 범위(위에서 아래 순)입니다.
 * @return 바로잡은 접힌 종류(새 집합)입니다.
 */
export function reconcileFoldedTypes(listRange: readonly FoldRange[], uniqueFoldedType: ReadonlySet<FoldType>, listVisibleRange: readonly LineRange[]): Set<FoldType> {
    const uniqueResult = new Set(uniqueFoldedType);
    if (listVisibleRange.length === 0)
        return uniqueResult;
    const viewTop = listVisibleRange[0].start;
    const viewBottom = listVisibleRange[listVisibleRange.length - 1].end;
    for (const type of kListFoldType) {
        let foldedCount = 0;
        let expandedCount = 0;
        for (const range of listRange) {
            // 다음 줄이 화면 아래로 벗어난 범위는 "안 보임" 이 접힘인지 알 수 없어 세지 않는다. 시작 줄이 숨은 범위(접힌 코드 블록 안)도 같다.
            if (range.type !== type || range.start < viewTop || viewBottom < range.start + 1 || isLineVisible(listVisibleRange, range.start) === false)
                continue;
            if (isLineVisible(listVisibleRange, range.start + 1))
                expandedCount += 1;
            else
                foldedCount += 1;
        }
        if (foldedCount > 0 && expandedCount === 0)
            uniqueResult.add(type);
        else if (expandedCount > 0 && foldedCount === 0)
            uniqueResult.delete(type);
    }
    return uniqueResult;
}

/**
 * @brief 토글이 접을지(true) 펼지(false) 정합니다.
 * @details 대상 종류 가운데 하나라도 접혀 있으면 폅니다(Visual Studio "Toggle All Outlining" — 섞여 있으면 편다). 모두 펴져 있을 때만 접습니다.
 */
export function shouldFoldOnToggle(listTargetType: readonly FoldType[], uniqueFoldedType: ReadonlySet<FoldType>): boolean {
    return listTargetType.some((type) => uniqueFoldedType.has(type)) === false;
}

/**
 * @brief 사용자가 토글한 파일마다 접힌 종류를 기억합니다(작업 영역 저장소에 두어 창을 다시 열어도 남는다).
 * @details "모두 폈다" 도 기억입니다 — `foldOnOpen` 으로 접혀 열린 파일을 편 뒤 다시 열면 펴진 채로 열려야 합니다.
 */
export class FoldMemory {
    /** @brief 문서 URI 글 → 접힌 종류 배열(비어 있으면 모두 펴짐)입니다. 넣은 순서가 곧 오래된 순서입니다. */
    private _mapFile: Map<string, FoldType[]> = new Map();

    /** @param json `toJson` 이 준 값(저장소에서 읽은 것)입니다. 모양이 틀린 원소는 버립니다. */
    constructor(json: unknown) {
        for (const item of Array.isArray(json) ? json : []) {
            if (Array.isArray(item) && typeof item[0] === 'string' && Array.isArray(item[1]))
                this._mapFile.set(item[0], kListFoldType.filter((type) => item[1].includes(type)));
        }
    }

    /** @brief 그 파일의 접힌 종류(비어 있으면 모두 펴짐)입니다. 기억이 없으면 undefined 입니다. */
    find(uriText: string): Set<FoldType> | undefined {
        const listType = this._mapFile.get(uriText);
        return listType === undefined ? undefined : new Set(listType);
    }

    /** @brief 그 파일의 접힌 종류를 적습니다. 가장 최근에 적은 파일이 맨 뒤로 가고, 상한을 넘으면 맨 앞(가장 오래된 것)을 잊습니다. */
    remember(uriText: string, uniqueFoldedType: ReadonlySet<FoldType>): void {
        this._mapFile.delete(uriText);
        this._mapFile.set(uriText, kListFoldType.filter((type) => uniqueFoldedType.has(type)));
        while (kMaxRememberedFileCount < this._mapFile.size)
            this._mapFile.delete(this._mapFile.keys().next().value!);
    }

    /** @brief 저장소에 둘 값(`[[URI, [종류]]]`, 오래된 순)입니다. */
    toJson(): [string, FoldType[]][] {
        return Array.from(this._mapFile);
    }
}
