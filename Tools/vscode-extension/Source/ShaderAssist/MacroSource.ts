/**
 * @file MacroSource.ts
 * @brief 머티리얼 밖에서 매크로를 정하는 곳(파일 · 줄)을 찾습니다: 렌더 파이프라인 XML 의 `_listPermutation`, 패스 종류 표 XML 의 `_passDefine`, C++ 의 define 글, 셰이더의 `#define`.
 * @details C++ 은 글자열만 봅니다. 버텍스 팩토리 · 백엔드 · 쿠커의 define 은 모두 글자열로 적혀 있고(`RenderPassTypeInfo.h` 의 상수, `ShaderCompiler.cpp` 의 표),
 *          번호를 붙여 만드는 이름은 앞부분(`"MATERIAL_USAGE_%#"`)이 가장 길게 맞는 글자열입니다.
 *          패스 종류마다의 define(`SW_PASS_GBUFFER=1` 류)은 코드가 아니라 패스 종류 표(`*.passtypes.xml`)의 줄이 적습니다.
 */

import { compareText } from '../Common/AssetIndex';
import { Lines, scanSpans } from '../Common/CppText';
import { collectFiles, readFiles } from '../Common/FileScan';
import { parseXML, XMLElement } from '../Common/XMLText';
import type { ShaderIndex } from './ShaderIndex';
import { SymbolType } from './ShaderText';

/** @brief define 을 조립하는 C++ 폴더입니다. 셰이더의 조건 이름이 여기서 다 풀리는지 테스트가 봅니다. */
export const kArrSourceFolder = ['Source/Engine/Rendering', 'Source/Dev/Tools/Material'] as const;
/** @brief 엔진 밖에서 셰이더를 컴파일하는 스크립트입니다. define 을 C++ 처럼 글자열로 적습니다. */
export const kArrScriptPath = ['Scripts/lint/tool_checks.py'] as const;
export enum SourceType { Pipeline = '렌더 파이프라인', PassType = '렌더 패스 종류', Code = 'C++', Script = '스크립트', Shader = '셰이더', Compiler = '셰이더 컴파일러' }

/** @brief 매크로를 정하는 자리입니다. 셰이더 컴파일러가 스스로 정하는 이름(`__` 로 시작)은 `path` 가 null 입니다. */
export interface MacroSource { type: SourceType; path: string | null; line: number }
/** @brief C++ 글자열에서 찾은 이름입니다. `bPrefix` 면 뒤에 번호나 이름을 붙이는 앞부분입니다. */
export interface CodeMacro { name: string; line: number; bPrefix: boolean }

function appendSource(mapSource: Map<string, MacroSource[]>, name: string, source: MacroSource): void {
    (mapSource.get(name) ?? mapSource.set(name, []).get(name)!).push(source);
}

/** @brief 파이프라인 XML 에서 `_listPermutation` 의 줄마다 @p handle( 이름, 줄 )을 부릅니다. `_op="Remove"` 는 켜는 것이 아닙니다. */
function readPermutations(element: XMLElement, handle: (name: string, line: number) => void): void {
    for (const child of element.listChild) {
        if (element.name === '_listpermutation' && child.text !== '' && child.mapAttribute.get('_op')?.value !== 'Remove')
            handle(child.text.split('=')[0].trim(), child.line);
        readPermutations(child, handle);
    }
}

/** @brief 패스 종류 표 XML 에서 `_passDefine` 을 적은 줄마다 @p handle( 이름, 줄 )을 부릅니다. */
function readPassDefines(element: XMLElement, handle: (name: string, line: number) => void): void {
    const define = element.mapAttribute.get('_passdefine');
    if (define !== undefined && define.value !== '')
        handle(define.value.split('=')[0].trim(), define.line);
    for (const child of element.listChild)
        readPassDefines(child, handle);
}

/** @brief C++ 글의 글자열에서 매크로 이름을 찾습니다. */
export function findCodeMacros(text: string): CodeMacro[] {
    const listMacro: CodeMacro[] = [];
    const lines = new Lines(text);
    for (const { type, start, innerStart, innerEnd } of scanSpans(text)) {
        if (type !== 'literal' || text[start] === "'")
            continue;
        const body = text.slice(innerStart, innerEnd);
        const name = /^([A-Z_][A-Z0-9_]{2,})(%#)?(?:=.*)?$/.exec(body);
        if (name !== null)
            listMacro.push({ name: name[1], line: lines.positionAt(start).line + 1, bPrefix: name[2] !== undefined || name[1].endsWith('_') });
        for (const define of body.matchAll(/#define\s+([A-Za-z_]\w*)/g))
            listMacro.push({ name: define[1], line: lines.positionAt(innerStart + define.index).line + 1, bPrefix: false });
    }
    return listMacro;
}

export class MacroSourceIndex {
    private readonly _mapExact = new Map<string, MacroSource[]>();
    private readonly _mapPrefix = new Map<string, MacroSource[]>();

    static async open(root: string, contentFolder: string): Promise<MacroSourceIndex> {
        const index = new MacroSourceIndex();
        const [listCodePath, listDataPath] = await Promise.all([
            Promise.all(kArrSourceFolder.map((folder) => collectFiles(root, folder, /\.(?:h|cpp|inl)$/))),
            collectFiles(root, contentFolder, /\.xml$/),
        ]);
        if (listCodePath.some((listPath) => listPath.length === 0))
            throw new Error(`C++ 폴더가 비었다: ${kArrSourceFolder.join(', ')}`);
        await readFiles(root, listDataPath, (filePath, text) => {
            if (text !== null && text.includes('<_listPermutation'))
                readPermutations(parseXML(text), (name, line) => appendSource(index._mapExact, name, { type: SourceType.Pipeline, path: filePath, line }));
            if (text !== null && text.includes('_passDefine='))
                readPassDefines(parseXML(text), (name, line) => appendSource(index._mapExact, name, { type: SourceType.PassType, path: filePath, line }));
        });
        for (const [type, listPath] of [[SourceType.Code, listCodePath.flat()], [SourceType.Script, kArrScriptPath]] as const) {
            await readFiles(root, listPath, (filePath, text) => {
                for (const { name, line, bPrefix } of text === null ? [] : findCodeMacros(text))
                    appendSource(bPrefix ? index._mapPrefix : index._mapExact, name, { type, path: filePath, line });
            });
        }
        return index;
    }

    /**
     * @brief @p name 을 정하는 곳들입니다. 저장소의 어느 곳도 정하지 않으면 빈 배열입니다.
     * @param shaderIndex 셰이더의 `#define` 을 찾습니다.
     */
    find(name: string, shaderIndex: ShaderIndex): MacroSource[] {
        const listShader: MacroSource[] = shaderIndex.getFiles().flatMap((filePath) => shaderIndex.getFile(filePath)!.listSymbol
            .filter((symbol) => symbol.type === SymbolType.Macro && symbol.name === name).map((symbol) => ({ type: SourceType.Shader, path: filePath, line: symbol.line + 1 })));
        let listOutside = this._mapExact.get(name) ?? [];
        if (listOutside.length === 0 && listShader.length === 0) {
            const prefix = Array.from(this._mapPrefix.keys()).filter((candidate) => name.startsWith(candidate)).sort((left, right) => right.length - left.length)[0];
            listOutside = this._mapPrefix.get(prefix) ?? [];
        }
        const rank = (source: MacroSource): number => Object.values(SourceType).indexOf(source.type);
        const listFound = [...listOutside, ...listShader].sort((left, right) => rank(left) - rank(right) || compareText(left.path!, right.path!) || left.line - right.line);
        return listFound.length === 0 && name.startsWith('__') ? [{ type: SourceType.Compiler, path: null, line: 0 }] : listFound;
    }
}
