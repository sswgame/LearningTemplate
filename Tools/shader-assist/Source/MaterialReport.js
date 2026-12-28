'use strict';

/**
 * @file MaterialReport.js
 * @brief 이름 하나를 켜는 머티리얼과 머티리얼 밖에서 정하는 곳을 사람이 읽는 목록으로 만듭니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 */

const { MacroSourceIndex, SourceType } = require('./MacroSource');
const { NameType } = require('./MaterialDefine');
const { countEntries, MaterialIndex } = require('./MaterialIndex');

/** @brief 플랫폼 상한(`RenderSettings`)과 비교해 낮은 쪽이 가는 칸입니다. 색인은 에셋의 값만 압니다. */
const kCappedFields = Object.freeze(['quality', 'shaderLOD']);

/** @brief 켠 머티리얼이 없는 이름에서, 머티리얼 밖에서 정하는 곳을 담는 목록의 제목입니다. */
const kOutsideTitle = 'Set outside materials';

function countTextInternal(count) {
    return `${count} ${count === 1 ? 'material' : 'materials'}`;
}

function summarizeInternal(entryList) {
    const { total, direct, inherited, engineDefault, off } = countEntries(entryList);
    if (total > 0) {
        const parts = [`${direct} direct`, `${inherited} inherited`, ...(engineDefault > 0 ? [`${engineDefault} engine default`] : [])];
        return `Set by ${countTextInternal(total)} (${parts.join(', ')})${off > 0 ? `, declared but off in ${off}` : ''}`;
    }
    if (off > 0)
        return `No material turns it on, declared but off in ${countTextInternal(off)}`;
    return 'Not set by a material';
}

class MaterialReport {
    constructor(materialIndex, sourceIndex) {
        this.materialIndex = materialIndex;
        this.sourceIndex = sourceIndex;
    }

    static async open(root, contentFolder) {
        return new MaterialReport(...await Promise.all([MaterialIndex.open(root), MacroSourceIndex.open(root, contentFolder)]));
    }

    /** @brief 고를 수 있는 이름 `[{ type, name, summary, bMaterial }]` 입니다: 머티리얼이 선언한 이름, 그다음 셰이더의 조건에만 쓰인 이름(각각 이름순). */
    listNames(shaderIndex) {
        const materialNames = this.materialIndex.getNames();
        const macroSet = new Set(materialNames.filter(({ type }) => type === NameType.Macro).map(({ name }) => name));
        const conditionSet = new Set(shaderIndex.getFiles().flatMap((filePath) => shaderIndex.getFile(filePath).conditionNames).filter((name) => !macroSet.has(name)));
        const sortByName = (list) => list.sort((left, right) => (left.name < right.name ? -1 : Number(left.name > right.name)));
        return [
            ...sortByName(materialNames.map(({ type, name }) => ({ type, name, summary: summarizeInternal(this.materialIndex.find(type, name)), bMaterial: true }))),
            ...sortByName(Array.from(conditionSet, (name) => ({ type: NameType.Macro, name, summary: summarizeInternal([]), bMaterial: false }))),
        ];
    }

    /** @brief 머티리얼이 선언했거나 셰이더의 조건에 쓰인 매크로인지 봅니다. */
    hasMacro(name, shaderIndex) {
        return this.materialIndex.find(NameType.Macro, name).length > 0 || shaderIndex.getFiles().some((filePath) => shaderIndex.getFile(filePath).conditionNames.includes(name));
    }

    /**
     * @brief 이름 하나의 목록입니다. 줄이 하나도 없는 목록은 내지 않습니다.
     * @return `{ summary, sections: [{ title, rows: [{ label, description, detail, path, line }] }] }` — `line` 은 1 부터(파일만 가리키면 0), 열 파일이 없는 줄은 `path` 가 null 입니다.
     */
    describe(type, name, shaderIndex) {
        const entryList = this.materialIndex.find(type, name);
        const makeMaterialRow = ({ material, define, bRuntime, bDirect, field, source }) => {
            const notes = [field];
            if (!bDirect)
                notes.push(source === null ? 'engine default' : `inherited from ${source.path}:${source.line}`);
            if (bRuntime)
                notes.push('runtime switch, on and off are both cooked');
            if (kCappedFields.includes(field))
                notes.push('a lower platform limit wins');
            return { label: material.relative, description: `${material.domain}  ${define}`.trimEnd(), detail: notes.join(' - '), path: material.path, line: bDirect ? source.line : 0 };
        };
        const sections = [
            ['Direct', ({ bOn, bDirect }) => bOn && bDirect],
            ['Inherited', ({ bOn, bDirect, source }) => bOn && !bDirect && source !== null],
            ['Engine default', ({ bOn, source }) => bOn && source === null],
            ['Declared but off', ({ bOn }) => !bOn],
        ].map(([title, predicate]) => ({ title, rows: entryList.filter(predicate).map(makeMaterialRow) }));

        if (type === NameType.Macro) {
            const bOn = entryList.some((entry) => entry.bOn);
            // 머티리얼이 켜는 이름의 C++ 글자열은 그 값을 읽거나 옮기는 자리라 정하는 곳으로 보이지 않는다.
            const sourceList = this.sourceIndex.find(name, shaderIndex).filter((source) => !bOn || source.type !== SourceType.Code);
            const rows = sourceList.map((source) => ({
                label: source.path === null ? `Set by the ${source.type}` : `${source.path}:${source.line}`, description: source.path === null ? '' : source.type, detail: '', path: source.path, line: source.line,
            }));
            if (rows.length === 0 && entryList.length === 0)
                rows.push({ label: 'Nothing in this repository sets it', description: '', detail: '', path: null, line: 0 });
            sections.push({ title: bOn ? 'Also set outside materials' : kOutsideTitle, rows });
        }
        return { summary: summarizeInternal(entryList), sections: sections.filter(({ rows }) => rows.length > 0) };
    }
}

module.exports = {
    kOutsideTitle,
    MaterialReport,
};
