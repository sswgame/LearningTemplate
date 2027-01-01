/**
 * @file MaterialReport.ts
 * @brief 이름 하나를 켜는 머티리얼과 머티리얼 밖에서 정하는 곳을 사람이 읽는 목록으로 만듭니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 */

import { AssetIndex, compareText } from '../Common/AssetIndex';
import { MacroSourceIndex, SourceType } from './MacroSource';
import { NameType } from './MaterialDefine';
import { countEntries, MaterialEntry, MaterialIndex } from './MaterialIndex';
import type { ShaderIndex } from './ShaderIndex';

/** @brief 목록의 줄입니다. `line` 은 1 부터(파일만 가리키면 0)이고, 열 파일이 없으면 `path` 가 null 입니다. */
export interface ReportRow { label: string; description: string; detail: string; path: string | null; line: number }
export interface ReportSection { title: string; listRow: ReportRow[] }
/** @brief 고를 수 있는 이름입니다. `bMaterial` 은 머티리얼이 선언했는지입니다. */
export interface NameRow { type: NameType; name: string; summary: string; bMaterial: boolean }

/** @brief 플랫폼 상한(`RenderSettings`)과 비교해 낮은 쪽이 가는 칸입니다. 색인은 에셋의 값만 압니다. */
const kArrCappedField: readonly string[] = ['quality', 'shaderLOD'];

/** @brief 켠 머티리얼이 없는 이름에서, 머티리얼 밖에서 정하는 곳을 담는 목록의 제목입니다. */
export const kOutsideTitle = '머티리얼 밖에서 정하는 곳';

function summarize(listEntry: readonly MaterialEntry[]): string {
    const { total, direct, inherited, engineDefault, off } = countEntries(listEntry);
    if (total > 0) {
        const listPart = [`직접 ${direct}`, `상속 ${inherited}`, ...(engineDefault > 0 ? [`엔진 기본값 ${engineDefault}`] : [])];
        return `머티리얼 ${total} 개가 켬(${listPart.join(', ')})${off > 0 ? `, 선언했지만 꺼진 것 ${off} 개` : ''}`;
    }
    return off > 0 ? `켠 머티리얼 없음, 선언했지만 꺼진 것 ${off} 개` : '머티리얼이 정하지 않음';
}

export class MaterialReport {
    constructor(readonly materialIndex: MaterialIndex, readonly sourceIndex: MacroSourceIndex) {}

    static async open(assetIndex: AssetIndex): Promise<MaterialReport> {
        return new MaterialReport(...await Promise.all([MaterialIndex.open(assetIndex), MacroSourceIndex.open(assetIndex.root, assetIndex.layout.contentFolder)]));
    }

    /** @brief 고를 수 있는 이름입니다: 머티리얼이 선언한 이름, 그다음 셰이더의 조건에만 쓰인 이름(각각 이름순). */
    listNames(shaderIndex: ShaderIndex): NameRow[] {
        const listMaterialName = this.materialIndex.getNames();
        const uniqueMacro = new Set(listMaterialName.filter(({ type }) => type === NameType.Macro).map(({ name }) => name));
        const uniqueCondition = new Set(shaderIndex.getFiles().flatMap((filePath) => shaderIndex.getFile(filePath)!.listConditionName).filter((name) => !uniqueMacro.has(name)));
        const sortByName = (list: NameRow[]): NameRow[] => list.sort((left, right) => compareText(left.name, right.name));
        return [
            ...sortByName(listMaterialName.map(({ type, name }) => ({ type, name, summary: summarize(this.materialIndex.find(type, name)), bMaterial: true }))),
            ...sortByName(Array.from(uniqueCondition, (name) => ({ type: NameType.Macro, name, summary: summarize([]), bMaterial: false }))),
        ];
    }

    /** @brief 머티리얼이 선언했거나 셰이더의 조건에 쓰인 매크로인지 봅니다. */
    hasMacro(name: string, shaderIndex: ShaderIndex): boolean {
        return this.materialIndex.find(NameType.Macro, name).length > 0 || shaderIndex.getFiles().some((filePath) => shaderIndex.getFile(filePath)!.listConditionName.includes(name));
    }

    /** @brief 이름 하나의 목록입니다. 줄이 하나도 없는 목록은 내지 않습니다. */
    describe(type: NameType, name: string, shaderIndex: ShaderIndex): { summary: string; listSection: ReportSection[] } {
        const listEntry = this.materialIndex.find(type, name);
        const makeSection = (title: string, predicate: (entry: MaterialEntry) => boolean): ReportSection => ({ title, listRow: listEntry.filter(predicate).map(({ material, define, bRuntime, bDirect, field, source }) => {
            const listNote = [field];
            if (!bDirect)
                listNote.push(source === null ? '엔진 기본값' : `상속: ${source.path}:${source.line}`);
            if (bRuntime)
                listNote.push('런타임 스위치라 켬 · 끔을 모두 쿠킹');
            if (kArrCappedField.includes(field))
                listNote.push('플랫폼 상한이 더 낮으면 그쪽');
            return { label: material.relative, description: `${material.domain}  ${define}`.trimEnd(), detail: listNote.join(' - '), path: material.path, line: bDirect ? source!.line : 0 };
        }) });
        const listSection = [
            makeSection('직접 켬', ({ bOn, bDirect }) => bOn && bDirect),
            makeSection('상속으로 켬', ({ bOn, bDirect, source }) => bOn && !bDirect && source !== null),
            makeSection('엔진 기본값', ({ bOn, source }) => bOn && source === null),
            makeSection('선언했지만 꺼짐', ({ bOn }) => !bOn),
        ];

        if (type === NameType.Macro) {
            const bOn = listEntry.some((entry) => entry.bOn);
            // 머티리얼이 켜는 이름의 C++ 글자열은 그 값을 읽거나 옮기는 자리라 정하는 곳으로 보이지 않는다.
            const listSource = this.sourceIndex.find(name, shaderIndex).filter((source) => !bOn || source.type !== SourceType.Code);
            const listRow = listSource.map((source): ReportRow => ({
                label: source.path === null ? `${source.type}가 정함` : `${source.path}:${source.line}`, description: source.path === null ? '' : source.type, detail: '', path: source.path, line: source.line,
            }));
            if (listRow.length === 0 && listEntry.length === 0)
                listRow.push({ label: '이 저장소에는 정하는 곳이 없음', description: '', detail: '', path: null, line: 0 });
            listSection.push({ title: bOn ? '머티리얼 밖에서도 정하는 곳' : kOutsideTitle, listRow });
        }
        return { summary: summarize(listEntry), listSection: listSection.filter(({ listRow }) => listRow.length > 0) };
    }
}
