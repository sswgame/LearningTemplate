'use strict';

/**
 * @file MacroSource.js
 * @brief 머티리얼 밖에서 매크로를 정하는 곳(파일 · 줄)을 찾습니다: 렌더 파이프라인 XML 의 `_listPermutation`, 패스 종류 표 XML 의 `_passDefine`, C++ 의 define 글, 셰이더의 `#define`.
 * @details C++ 은 글자열만 봅니다. 버텍스 팩토리 · 백엔드 · 쿠커의 define 은 모두 글자열로 적혀 있고(`RenderPassKindInfo.h` 의 상수, `ShaderCompiler.cpp` 의 표),
 *          번호를 붙여 만드는 이름은 앞부분(`"SW_ENGINE_BUFFER_INDEX_"` · `"MATERIAL_USAGE_%#"`)이 가장 길게 맞는 글자열입니다.
 *          패스 종류마다의 define(`SW_PASS_GBUFFER=1` 류)은 코드가 아니라 패스 종류 표(`*.passkinds.xml`)의 줄이 적습니다.
 */

const { collectFiles, readFiles } = require('vscode-shared/Source/FileScan');
const { parseXML } = require('vscode-shared/Source/XMLText');

const { maskComments, SymbolKind } = require('./ShaderText');

/** @brief define 을 조립하는 C++ 폴더입니다. 셰이더의 조건 이름이 여기서 다 풀리는지 테스트가 봅니다. */
const kArrSourceFolder = Object.freeze(['Source/Engine/Rendering', 'Source/Dev/Tools/Material']);
const SourceKind = Object.freeze({ Pipeline: 'render pipeline', PassKind: 'render pass kind', Code: 'C++', Shader: 'shader', Compiler: 'shader compiler' });

function appendRowInternal(mapRow, name, row) {
    if (mapRow.has(name))
        mapRow.get(name).push(row);
    else
        mapRow.set(name, [row]);
}

/** @brief 파이프라인 XML 에서 `_listPermutation` 의 줄마다 @p handle( 이름, 줄 )을 부릅니다. `_op="Remove"` 는 켜는 것이 아닙니다. */
function readPermutationsInternal(element, handle) {
    for (const child of element.listChild) {
        if (element.name === '_listpermutation' && child.text !== '' && (child.mapAttribute.get('_op') || {}).value !== 'Remove')
            handle(child.text.split('=')[0].trim(), child.line);
        readPermutationsInternal(child, handle);
    }
}

/** @brief 패스 종류 표 XML 에서 `_passDefine` 을 적은 줄마다 @p handle( 이름, 줄 )을 부릅니다. */
function readPassDefinesInternal(element, handle) {
    const define = element.mapAttribute.get('_passdefine');
    if (define !== undefined && define.value !== '')
        handle(define.value.split('=')[0].trim(), define.line);
    for (const child of element.listChild)
        readPassDefinesInternal(child, handle);
}

/**
 * @brief C++ 글의 글자열에서 매크로 이름을 찾습니다.
 * @return `[{ name, line, bPrefix }]` — `bPrefix` 면 뒤에 번호나 이름을 붙이는 앞부분입니다.
 */
function findCodeMacros(text) {
    const listMacro = [];
    let line = 1;
    let lineOffset = 0;
    for (const match of maskComments(text).matchAll(/"((?:[^"\\\r\n]|\\.)*)"/g)) {
        for (; lineOffset < match.index; ++lineOffset) {
            if (text[lineOffset] === '\n')
                line += 1;
        }
        const name = /^([A-Z_][A-Z0-9_]{2,})(%#)?(?:=.*)?$/.exec(match[1]);
        if (name !== null)
            listMacro.push({ name: name[1], line, bPrefix: name[2] !== undefined || name[1].endsWith('_') });
        for (const define of match[1].matchAll(/#define\s+([A-Za-z_]\w*)/g))
            listMacro.push({ name: define[1], line, bPrefix: false });
    }
    return listMacro;
}

class MacroSourceIndex {
    constructor() {
        /** @brief 이름 → `[{ kind, path, line }]` 입니다. */
        this._mapExact = new Map();
        this._mapPrefix = new Map();
    }

    static async open(root, contentFolder) {
        const index = new MacroSourceIndex();
        const [listCodePath, listDataPath] = await Promise.all([
            Promise.all(kArrSourceFolder.map((folder) => collectFiles(root, folder, /\.(?:h|cpp|inl)$/))),
            collectFiles(root, contentFolder, /\.xml$/),
        ]);
        if (listCodePath.some((listPath) => listPath.length === 0))
            throw new Error(`C++ 폴더가 비었다: ${kArrSourceFolder.join(', ')}`);
        await readFiles(root, listDataPath, (filePath, text) => {
            if (text !== null && text.includes('<_listPermutation'))
                readPermutationsInternal(parseXML(text), (name, line) => appendRowInternal(index._mapExact, name, { kind: SourceKind.Pipeline, path: filePath, line }));
            if (text !== null && text.includes('_passDefine='))
                readPassDefinesInternal(parseXML(text), (name, line) => appendRowInternal(index._mapExact, name, { kind: SourceKind.PassKind, path: filePath, line }));
        });
        await readFiles(root, listCodePath.flat(), (filePath, text) => {
            for (const { name, line, bPrefix } of text === null ? [] : findCodeMacros(text))
                appendRowInternal(bPrefix ? index._mapPrefix : index._mapExact, name, { kind: SourceKind.Code, path: filePath, line });
        });
        return index;
    }

    /**
     * @brief @p name 을 정하는 곳들입니다. 저장소의 어느 곳도 정하지 않으면 빈 배열입니다.
     * @param shaderIndex 셰이더의 `#define` 을 찾는 `ShaderIndex` 입니다.
     * @return `[{ kind, path, line }]` — 셰이더 컴파일러가 스스로 정하는 이름(`__` 로 시작)은 `path` 가 null 입니다.
     */
    find(name, shaderIndex) {
        const listShader = shaderIndex.getFiles().flatMap((filePath) => shaderIndex.getFile(filePath).listSymbol
            .filter((symbol) => symbol.kind === SymbolKind.Macro && symbol.name === name).map((symbol) => ({ kind: SourceKind.Shader, path: filePath, line: symbol.line + 1 })));
        let listOutside = this._mapExact.get(name) || [];
        if (listOutside.length === 0 && listShader.length === 0) {
            const prefix = Array.from(this._mapPrefix.keys()).filter((candidate) => name.startsWith(candidate)).sort((left, right) => right.length - left.length)[0];
            listOutside = prefix === undefined ? [] : this._mapPrefix.get(prefix);
        }
        const rank = (row) => Object.values(SourceKind).indexOf(row.kind);
        const listFound = [...listOutside, ...listShader].sort((left, right) => rank(left) - rank(right) || (left.path < right.path ? -1 : Number(left.path > right.path)) || left.line - right.line);
        return listFound.length === 0 && name.startsWith('__') ? [{ kind: SourceKind.Compiler, path: null, line: 0 }] : listFound;
    }
}

module.exports = {
    kArrSourceFolder,
    SourceKind,
    findCodeMacros,
    MacroSourceIndex,
};
