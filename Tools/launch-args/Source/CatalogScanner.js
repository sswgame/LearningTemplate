'use strict';

/**
 * @file CatalogScanner.js
 * @brief 프로필(`CatalogProfile`)이 가리키는 소스를 읽어 "넘길 수 있는 것" 의 목록(카탈로그)을 만듭니다.
 * @details 두 가지를 읽습니다. 무엇을 어떻게 읽을지는 전부 프로필에 있고, 이 모듈은 특정 프로젝트를 모릅니다.
 *          - 전역 변수: `global_variable.files` 의 소스에서 `global_variable.macros` 호출. 인자 위치(타입 · 이름 · 기본값 · 설명)는
 *            `argument_index` 가 정합니다. 타입이 `type_map` 에 없으면 같은 이름의 `enum class` 정의를 찾아 열거자를 읽습니다.
 *          - 인자: `argument.files` 에서 `argument.macro` 호출(이름 · 기본값 · 철자들). 서로 배타인 인자 묶음(`exclusive_groups`)은
 *            이름 목록으로 적거나, 표 매크로 자리에 JSON 표의 줄을 펼쳐 넣습니다.
 *          파일 하나의 결과를 따로 들고 있어서, 소스가 바뀌면 그 파일만 다시 읽습니다(`rescanFile`).
 *          vscode 를 모르는 순수 모듈입니다(`Tests/CatalogScannerTest.js`).
 */

const fs = require('fs');
const path = require('path');

const CatalogProfile = require('./CatalogProfile');
const CppTextUtil = require('./CppTextUtil');

/** @brief 값 편집기의 종류입니다. 전역 변수 · 인자가 같이 씁니다. */
const ValueKind = Object.freeze({
    Boolean: 'bool',
    Integer: 'int',
    Float: 'float',
    String: 'string',
    Enum: 'enum',
});

/** @brief 배타 묶음에 들지 않은 인자의 묶음 id 입니다. */
const kGeneralGroup = '';

const kMapLiteralToValueKind = new Map([
    [CppTextUtil.LiteralKind.Boolean, ValueKind.Boolean],
    [CppTextUtil.LiteralKind.Integer, ValueKind.Integer],
    [CppTextUtil.LiteralKind.Float, ValueKind.Float],
    [CppTextUtil.LiteralKind.String, ValueKind.String],
]);
/** @brief 값을 만드는 식의 앞머리입니다: `이름{` · `이름(` — 이름은 형식(`Ns::Type`)이거나 형식의 만들기 함수(`Ns::Type::make`)입니다. */
const kConstructedValueRe = /^([A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*)\s*[({]/;

/**
 * @brief 인자 견본 값 글을 읽습니다.
 * @details 프로필 `string_types` 의 형식을 만드는 식(`형식{}` · `형식::만들기( … )`)은 빈 글이 기본값인 글 인자입니다 —
 *          견본 값은 저장 타입만 정하고 값으로 쓰이지 않습니다.
 */
function readArgumentDefaultInternal(text, listStringType) {
    const literal = CppTextUtil.parseLiteral(text);
    const match = literal.kind === CppTextUtil.LiteralKind.Expression ? kConstructedValueRe.exec(literal.value) : null;
    if (match === null)
        return literal;
    const calledName = CppTextUtil.normalizeTypeName(match[1]);
    const ownerName = calledName.includes('::') ? calledName.slice(0, calledName.lastIndexOf('::')) : '';
    const bStringType = listStringType.some((typeName) => CppTextUtil.isSameTypeName(calledName, typeName)
        || (ownerName !== '' && CppTextUtil.isSameTypeName(ownerName, typeName)));
    return bStringType ? { kind: CppTextUtil.LiteralKind.String, value: '' } : literal;
}

const kEnumDefinitionRe = /\benum\s+(?:class|struct)\s+([A-Za-z_]\w*)\s*(?::\s*[A-Za-z_][\w:\s]*?)?\s*\{/g;
/**
 * @brief 함께 여는 파일 · 폴더 수입니다.
 * @details 하나씩 기다리면 호출마다 스레드 풀을 한 번 오가는 시간이 쌓입니다 — 이 저장소(폴더 961 · 파일 6680)에서 폴더를 하나씩 걸으면 7 ~ 8 초,
 *          32 개씩 걸으면 0.1 ~ 1.7 초였습니다(같은 기계, 다른 작업이 도는 중).
 */
const kFileConcurrency = 32;
/** @brief 걷지 않는 폴더 이름입니다(빌드 산출물 · 내려받은 것). */
const kSkippedFolderNameSet = new Set(['.git', 'node_modules', 'build', 'out', '.vs', '.vscode']);

/**
 * @brief 일감 목록을 @p concurrency 개씩 함께 처리합니다. 처리 함수가 목록 끝에 일감을 더해도 됩니다(폴더 걷기).
 * @param processWork `(일감) → Promise` 입니다. 거절하면 이 함수도 거절합니다.
 */
function runPooledInternal(listWork, concurrency, processWork) {
    let nextIndex = 0;
    let activeCount = 0;
    return new Promise((resolve, reject) => {
        const startNext = () => {
            if (listWork.length <= nextIndex && activeCount === 0) {
                resolve();
                return;
            }
            while (activeCount < concurrency && nextIndex < listWork.length) {
                const work = listWork[nextIndex];
                nextIndex += 1;
                activeCount += 1;
                processWork(work).then(() => {
                    activeCount -= 1;
                    startNext();
                }, reject);
            }
        };
        startNext();
    });
}

/** @brief 정규식 특수 글자를 이스케이프합니다. */
function escapeRegExpInternal(text) {
    return text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

/** @brief 매크로 이름 목록에 맞는 호출 정규식(`g`, 긴 이름 먼저)입니다. */
function makeCallRegExpInternal(listMacroName) {
    const listSorted = listMacroName.filter((name) => name !== '').sort((left, right) => right.length - left.length);
    if (listSorted.length === 0)
        return null;
    return new RegExp(`\\b(${listSorted.map(escapeRegExpInternal).join('|')})\\s*\\(`, 'g');
}

/** @brief 경로를 저장소 루트 기준 `/` 구분 글로 바꿉니다. */
function makeRelativePathInternal(workspaceRoot, absolutePath) {
    return path.relative(workspaceRoot, absolutePath).split(path.sep).join('/');
}

/**
 * @brief 소스 경로로 모듈과 변형(활성일 때만 빌드되는 폴더 — 게임 · 플러그인)을 정합니다.
 * @return `{ moduleName, variantName, variantCacheVariable }`
 */
function classifyModuleInternal(relativePath, moduleProfile) {
    const result = { moduleName: '', variantName: '', variantCacheVariable: '' };
    const rootPrefix = moduleProfile.root === '' ? '' : `${moduleProfile.root}/`;
    if (relativePath.startsWith(rootPrefix) === false)
        return result;
    const listPart = relativePath.slice(rootPrefix.length).split('/');
    if (listPart.length < 2)
        return result;
    result.moduleName = listPart[0];
    const variant = moduleProfile.listVariantFolder.find((item) => item.folder === listPart[0]);
    if (variant !== undefined && listPart.length > 2) {
        result.variantName = listPart[1];
        result.variantCacheVariable = variant.cacheVariable;
    }
    return result;
}

/** @brief `enum class` 몸통 글에서 열거자 이름을 순서대로 뽑습니다. */
function parseEnumeratorListInternal(bodyText) {
    const listEnumerator = [];
    for (const itemText of bodyText.split(',')) {
        const match = /^\s*([A-Za-z_]\w*)/.exec(itemText);
        if (match !== null)
            listEnumerator.push(match[1]);
    }
    return listEnumerator;
}

/**
 * @brief 소스 파일 하나의 글에서 전역 변수 정의와 `enum class` 정의를 읽습니다.
 * @return `{ listGlobalVariable, listEnum, listProblem }`
 */
function parseSourceText(relativePath, text, profile) {
    const result = { listGlobalVariable: [], listEnum: [], listProblem: [] };
    const globalProfile = profile.globalVariable;
    const callRe = makeCallRegExpInternal(globalProfile.listMacro.map((macro) => macro.name));
    const bHasCall = callRe !== null && globalProfile.listMacro.some((macro) => text.includes(macro.name));
    const bHasEnum = /\benum\s+(?:class|struct)\b/.test(text);
    if (bHasCall === false && bHasEnum === false)
        return result;

    const blankedText = CppTextUtil.blankComments(text);
    const moduleInfo = classifyModuleInternal(relativePath, profile.module);
    const index = globalProfile.index;
    const requiredCount = Math.max(index.type, index.name, index.defaultValue) + 1;
    for (const call of bHasCall ? CppTextUtil.findMacroCalls(blankedText, callRe) : []) {
        if (call.listArgument.length < requiredCount) {
            result.listProblem.push(`${relativePath}:${call.lineNumber}: ${call.macroName} has ${call.listArgument.length} arguments, the profile reads index ${requiredCount - 1}`);
            continue;
        }
        const typeName = CppTextUtil.normalizeTypeName(call.listArgument[index.type]);
        const defaultLiteral = CppTextUtil.parseLiteral(call.listArgument[index.defaultValue]);
        const descriptionText = index.description < call.listArgument.length ? call.listArgument[index.description] : '';
        const description = CppTextUtil.parseStringLiteralSequence(descriptionText);
        const macro = globalProfile.listMacro.find((item) => item.name === call.macroName);
        const mappedValueKind = CatalogProfile.findValueKind(globalProfile.mapType, typeName);
        result.listGlobalVariable.push({
            name: call.listArgument[index.name],
            typeName,
            valueKind: mappedValueKind === null ? ValueKind.Enum : mappedValueKind,
            defaultText: defaultLiteral.value,
            defaultLiteralKind: defaultLiteral.kind,
            description: description === null ? descriptionText : description,
            tag: macro === undefined ? '' : macro.tag,
            moduleName: moduleInfo.moduleName,
            variantName: moduleInfo.variantName,
            variantCacheVariable: moduleInfo.variantCacheVariable,
            relativePath,
            lineNumber: call.lineNumber,
            listEnumerator: [],
        });
    }

    kEnumDefinitionRe.lastIndex = 0;
    for (let match = kEnumDefinitionRe.exec(blankedText); match !== null; match = kEnumDefinitionRe.exec(blankedText)) {
        const openBraceIndex = match.index + match[0].length - 1;
        const splitResult = CppTextUtil.splitMacroArguments(blankedText, openBraceIndex);
        if (splitResult === null)
            continue;
        result.listEnum.push({
            name: match[1],
            listEnumerator: parseEnumeratorListInternal(blankedText.slice(openBraceIndex + 1, splitResult.closeIndex)),
            relativePath,
        });
    }
    return result;
}

/**
 * @brief 인자 호출 위에 붙은 설명 주석을 찾습니다.
 * @details 바로 위의 같은 매크로 줄들(한 무리)을 건너뛰고, 그 위로 이어지는 `//` 블록을 씁니다. @p maxCommentLine 줄을 넘는
 *          블록은 개별 인자가 아니라 표 전체에 대한 설명이라 붙이지 않습니다.
 */
function findArgumentCommentInternal(listLine, lineIndex, macroName, maxCommentLine) {
    const siblingRe = new RegExp(`^\\s*${escapeRegExpInternal(macroName)}\\s*\\(`);
    let index = lineIndex - 1;
    while (0 <= index && siblingRe.test(listLine[index]))
        index -= 1;
    const listComment = [];
    while (0 <= index && /^\s*\/\//.test(listLine[index])) {
        listComment.unshift(listLine[index].replace(/^\s*\/\/\s?/, '').trim());
        index -= 1;
    }
    if (listComment.length === 0 || maxCommentLine < listComment.length)
        return '';
    return listComment.join(' ');
}

/**
 * @brief 인자 파일 하나의 글에서 인자 목록을 읽습니다. 순서는 파일 순서입니다.
 * @param mapJson 배타 묶음이 쓰는 JSON 파일(저장소 기준 경로 → 읽은 객체, 못 읽었으면 null)입니다.
 * @return `{ listArgument, listProblem }`
 */
function parseArgumentText(relativePath, text, profile, mapJson) {
    const result = { listArgument: [], listProblem: [] };
    const argumentProfile = profile.argument;
    const listTableGroup = argumentProfile.listExclusiveGroup.filter((group) => group.tableMacro !== '');
    const callRe = makeCallRegExpInternal([argumentProfile.macroName].concat(listTableGroup.map((group) => group.tableMacro)));
    if (callRe === null)
        return result;
    const listLine = text.split(/\r?\n/);
    const index = argumentProfile.index;
    for (const call of CppTextUtil.findMacroCalls(CppTextUtil.blankComments(text), callRe)) {
        const tableGroup = listTableGroup.find((group) => group.tableMacro === call.macroName);
        if (tableGroup !== undefined) {
            const json = mapJson.get(tableGroup.file);
            const listRow = json !== undefined && json !== null && Array.isArray(json[tableGroup.rowsKey]) ? json[tableGroup.rowsKey] : null;
            if (listRow === null) {
                result.listProblem.push(`${tableGroup.file}: "${tableGroup.rowsKey}" not found - arguments of group ${tableGroup.id} are missing`);
                continue;
            }
            for (const row of listRow) {
                // 철자 칸은 문자열 하나(`command_line_name`)이거나 문자열 배열이다.
                const spellingValue = row[tableGroup.spellingsKey];
                const listSpelling = Array.isArray(spellingValue) ? spellingValue.filter((item) => typeof item === 'string')
                    : (typeof spellingValue === 'string' ? [spellingValue] : []);
                if (typeof row[tableGroup.nameKey] !== 'string' || listSpelling.length === 0) {
                    result.listProblem.push(`${tableGroup.file}: a "${tableGroup.rowsKey}" row lacks "${tableGroup.nameKey}" or "${tableGroup.spellingsKey}"`);
                    continue;
                }
                const label = tableGroup.labelKey !== '' && typeof row[tableGroup.labelKey] === 'string' ? row[tableGroup.labelKey] : row[tableGroup.nameKey];
                result.listArgument.push({
                    name: row[tableGroup.nameKey], listSpelling, valueKind: ValueKind.Boolean, defaultText: 'false',
                    description: '', group: tableGroup.id, label, relativePath: tableGroup.file, lineNumber: 1,
                });
            }
            continue;
        }
        const requiredCount = Math.max(index.name, index.defaultValue, index.spellingStart) + 1;
        if (call.listArgument.length < requiredCount) {
            result.listProblem.push(`${relativePath}:${call.lineNumber}: ${call.macroName} has ${call.listArgument.length} arguments, the profile reads index ${requiredCount - 1}`);
            continue;
        }
        const defaultLiteral = readArgumentDefaultInternal(call.listArgument[index.defaultValue], argumentProfile.listStringType);
        const listSpelling = [];
        for (const spellingText of call.listArgument.slice(index.spellingStart)) {
            const spelling = CppTextUtil.parseStringLiteralSequence(spellingText);
            if (spelling !== null && spelling !== '')
                listSpelling.push(spelling);
        }
        if (listSpelling.length === 0 || kMapLiteralToValueKind.has(defaultLiteral.kind) === false) {
            result.listProblem.push(`${relativePath}:${call.lineNumber}: cannot read ${call.listArgument[index.name]} (spelling or default value)`);
            continue;
        }
        const name = call.listArgument[index.name];
        result.listArgument.push({
            name,
            listSpelling,
            valueKind: kMapLiteralToValueKind.get(defaultLiteral.kind),
            defaultText: defaultLiteral.value,
            description: findArgumentCommentInternal(listLine, call.lineNumber - 1, argumentProfile.macroName, argumentProfile.maxCommentLine),
            group: kGeneralGroup,
            label: name,
            relativePath,
            lineNumber: call.lineNumber,
        });
    }
    return result;
}

/** @brief 전역 변수를 화면 · 명령줄에 늘어놓는 순서로 비교합니다: 이름, 같으면 변형 이름. */
function compareGlobalVariableInternal(left, right) {
    if (left.name !== right.name)
        return left.name < right.name ? -1 : 1;
    if (left.variantName !== right.variantName)
        return left.variantName < right.variantName ? -1 : 1;
    return 0;
}

/**
 * @brief 작업 폴더 하나의 카탈로그를 만들고 소스가 바뀌면 고칩니다.
 * @details 파일 하나의 결과를 `_mapFileResult` 에 들고 있다가 `makeCatalog` 가 합칩니다. 그래서 저장 한 번에 그 파일만 다시 읽습니다.
 */
class CatalogScanner {
    /**
     * @param workspaceRoot 작업 폴더 루트(절대 경로)입니다.
     * @param profile `CatalogProfile.normalizeProfile` 의 결과입니다.
     * @param fileSystem `fs.promises` 모양의 파일 읽기(`readdir` · `readFile` · `stat`)입니다.
     */
    constructor(workspaceRoot, profile, fileSystem = fs.promises) {
        /** @brief 작업 폴더 루트 절대 경로입니다. */
        this._workspaceRoot = workspaceRoot;
        /** @brief 프로필입니다. */
        this._profile = profile;
        /** @brief 파일 읽기입니다. */
        this._fileSystem = fileSystem;
        /** @brief 전역 변수 소스 glob 의 정규식입니다. */
        this._listGlobalFileRe = profile.globalVariable.listFileGlob.map(CatalogProfile.makeGlobRegExp);
        /** @brief 인자 파일 glob 의 정규식입니다. */
        this._listArgumentFileRe = profile.argument.listFileGlob.map(CatalogProfile.makeGlobRegExp);
        /** @brief 프로필이 읽는 JSON 파일(저장소 기준 경로)입니다. 바뀌면 인자 · 기본값을 다시 읽습니다. */
        this._uniqueJsonFile = new Set();
        for (const group of profile.argument.listExclusiveGroup) {
            if (group.file !== '')
                this._uniqueJsonFile.add(group.file);
        }
        for (const source of Object.values(profile.globalVariable.mapDefaultValueMacro)) {
            if (source.file !== '')
                this._uniqueJsonFile.add(source.file);
        }
        /** @brief 저장소 기준 소스 경로 → 그 파일에서 읽은 `{ listGlobalVariable, listEnum, listProblem }` 입니다. */
        this._mapFileResult = new Map();
        /** @brief 인자 파일들과 JSON 표에서 읽은 결과입니다. */
        this._argumentResult = { listArgument: [], listProblem: [] };
        /** @brief 저장소 기준 JSON 경로 → 읽은 객체(못 읽었으면 null)입니다. */
        this._mapJson = new Map();
    }

    /** @brief 감시할 glob 목록입니다(소스 · 인자 파일 · JSON 표). */
    getWatchGlobList() {
        return this._profile.globalVariable.listFileGlob.concat(this._profile.argument.listFileGlob, Array.from(this._uniqueJsonFile));
    }

    /**
     * @brief 소스 전체와 인자 파일을 읽어 카탈로그 재료를 다시 만듭니다.
     * @param scanCache 파일마다의 결과를 두는 `ScanCache` 입니다. null 이면 모든 파일을 읽습니다.
     * @param bReuseCached false 면 캐시에 담긴 것을 버리고 모든 파일을 읽어 새로 채웁니다(사용자가 다시 읽기를 고른 때).
     * @return `{ fileCount, cachedCount }` — 본 소스 파일 수와 그중 읽지 않고 캐시에서 가져온 수입니다.
     */
    async scanAll(scanCache = null, bReuseCached = true) {
        if (scanCache !== null) {
            // 파일 결과는 전역 변수 매크로 · 타입 표 · 모듈 규칙에만 달려 있다 — 그 칸이 같으면 프로필의 다른 칸이 바뀌어도 캐시를 쓴다.
            const signature = JSON.stringify([this._profile.globalVariable, this._profile.module]);
            if (bReuseCached)
                await scanCache.load(signature);
            else
                scanCache.reset(signature);
        }
        const listFile = await this._collectFiles(this._profile.globalVariable.listFileGlob, this._listGlobalFileRe);
        const listFileResult = new Array(listFile.length).fill(null);
        let cachedCount = 0;
        await runPooledInternal(listFile.map((relativePath, fileIndex) => fileIndex), kFileConcurrency, async (fileIndex) => {
            const scanned = await this._scanSourceFile(listFile[fileIndex], scanCache);
            listFileResult[fileIndex] = scanned.fileResult;
            if (scanned.bCached)
                cachedCount += 1;
        });
        // 끝난 순서가 아니라 경로 순으로 담는다 — 같은 소스면 실행마다 같은 카탈로그가 나온다(같은 이름이 둘일 때 "먼저 정의된 곳" 포함).
        const mapFileResult = new Map();
        for (let fileIndex = 0; fileIndex < listFile.length; fileIndex += 1) {
            if (listFileResult[fileIndex] !== null)
                mapFileResult.set(listFile[fileIndex], listFileResult[fileIndex]);
        }
        this._mapFileResult = mapFileResult;
        if (scanCache !== null)
            await scanCache.save(listFile);
        await this._scanArguments();
        return { fileCount: listFile.length, cachedCount };
    }

    /**
     * @brief 바뀐 파일 하나를 다시 읽습니다. 프로필이 읽지 않는 파일이면 아무것도 하지 않습니다.
     * @return 카탈로그에 닿는 파일이었으면 true 입니다(부르는 쪽이 `makeCatalog` 로 새 목록을 얻습니다).
     */
    async rescanFile(absolutePath) {
        const relativePath = makeRelativePathInternal(this._workspaceRoot, absolutePath);
        const bArgumentFile = this._listArgumentFileRe.some((fileRe) => fileRe.test(relativePath));
        if (bArgumentFile || this._uniqueJsonFile.has(relativePath)) {
            await this._scanArguments();
            return true;
        }
        if (this._listGlobalFileRe.some((fileRe) => fileRe.test(relativePath)) === false)
            return false;
        const fileResult = await this._parseSourceFile(relativePath);
        const bHadResult = this._mapFileResult.has(relativePath);
        if (fileResult === null)
            this._mapFileResult.delete(relativePath);
        else
            this._mapFileResult.set(relativePath, fileResult);
        return bHadResult || fileResult !== null;
    }

    /**
     * @brief 읽어 둔 결과를 합쳐 카탈로그를 만듭니다.
     * @return `{ listGlobalVariable, listTag, listArgument, listExclusiveGroup, listProblem }` — 전역 변수는 이름 순, 인자는 파일 순,
     *         `listTag` 는 프로필 매크로 순서의 `[{ tag, label, count }]`(같은 태그는 하나, 빈 태그 = 일반)입니다.
     */
    makeCatalog() {
        const listGlobalVariable = [];
        const mapEnum = new Map();
        const listProblem = [];
        for (const fileResult of this._mapFileResult.values()) {
            // 사본을 고친다 — 아래에서 기본값 · enum 을 풀어 적는데, 파일 결과에 적으면 다음 `makeCatalog` 가 이미 풀린 값을 다시 풀지 못한다
            // (enum 정의가 나중에 생겨도 글 칸으로 남고, JSON 표의 기본값이 바뀌어도 옛 값이 남는다).
            for (const variable of fileResult.listGlobalVariable)
                listGlobalVariable.push({ ...variable });
            listProblem.push(...fileResult.listProblem);
            for (const enumInfo of fileResult.listEnum) {
                if (mapEnum.has(enumInfo.name) === false)
                    mapEnum.set(enumInfo.name, []);
                mapEnum.get(enumInfo.name).push(enumInfo);
            }
        }
        listGlobalVariable.sort(compareGlobalVariableInternal);

        const mapSeenName = new Map();
        for (const variable of listGlobalVariable) {
            const seenKey = `${variable.name}|${variable.variantName}`;
            if (mapSeenName.has(seenKey))
                listProblem.push(`${variable.relativePath}:${variable.lineNumber}: ${variable.name} is also defined at ${mapSeenName.get(seenKey)}`);
            else
                mapSeenName.set(seenKey, `${variable.relativePath}:${variable.lineNumber}`);
            this._resolveDefaultValue(variable);
            if (variable.valueKind === ValueKind.Enum)
                this._resolveEnum(variable, mapEnum, listProblem);
        }

        const listTag = [];
        for (const macro of this._profile.globalVariable.listMacro) {
            if (listTag.some((item) => item.tag === macro.tag) === false)
                listTag.push({ tag: macro.tag, label: macro.label, count: listGlobalVariable.filter((variable) => variable.tag === macro.tag).length });
        }

        const listExclusiveGroup = [];
        for (const group of this._profile.argument.listExclusiveGroup) {
            const json = this._mapJson.get(group.file);
            const defaultLabel = group.defaultKey !== '' && json !== undefined && json !== null && typeof json[group.defaultKey] === 'string' ? json[group.defaultKey] : '';
            listExclusiveGroup.push({ id: group.id, label: group.label, defaultLabel });
        }
        return {
            listGlobalVariable,
            listTag,
            listArgument: this._argumentResult.listArgument,
            listExclusiveGroup,
            listProblem: listProblem.concat(this._argumentResult.listProblem),
        };
    }

    /** @brief glob 목록에 맞는 파일(저장소 기준 경로)을 경로 순으로 모읍니다. glob 의 고정 폴더 아래만, 폴더 여럿을 함께 걷습니다. */
    async _collectFiles(listGlob, listFileRe) {
        const uniqueBase = new Set(listGlob.map(CatalogProfile.getGlobBaseFolder));
        const uniqueFile = new Set();
        const listDirectory = Array.from(uniqueBase, (baseFolder) => path.join(this._workspaceRoot, ...baseFolder.split('/').filter((part) => part !== '')));
        await runPooledInternal(listDirectory, kFileConcurrency, async (directoryPath) => {
            let listDirent;
            try {
                listDirent = await this._fileSystem.readdir(directoryPath, { withFileTypes: true });
            } catch (error) {
                return;
            }
            for (const dirent of listDirent) {
                const entryPath = path.join(directoryPath, dirent.name);
                if (dirent.isDirectory()) {
                    if (kSkippedFolderNameSet.has(dirent.name) === false)
                        listDirectory.push(entryPath);
                    continue;
                }
                const relativePath = makeRelativePathInternal(this._workspaceRoot, entryPath);
                if (dirent.isFile() && listFileRe.some((fileRe) => fileRe.test(relativePath)))
                    uniqueFile.add(relativePath);
            }
        });
        return Array.from(uniqueFile).sort();
    }

    /**
     * @brief `scanAll` 의 파일 하나입니다. 캐시가 있고 고친 시각 · 크기가 같으면 읽지 않습니다.
     * @return `{ fileResult, bCached }` — `fileResult` 는 담긴 것이 없거나 읽지 못하면 null 입니다.
     */
    async _scanSourceFile(relativePath, scanCache) {
        if (scanCache === null)
            return { fileResult: await this._parseSourceFile(relativePath), bCached: false };
        // 읽기 전에 stat 한다 — 그 사이에 파일이 바뀌면 적어 둔 시각이 낡아 다음에 다시 읽는다(낡은 결과가 새 시각으로 남지 않는다).
        let stat;
        try {
            stat = await this._fileSystem.stat(this._makeAbsolutePath(relativePath));
        } catch (error) {
            return { fileResult: null, bCached: false };
        }
        const cached = scanCache.find(relativePath, stat.mtimeMs, stat.size);
        if (cached !== undefined)
            return { fileResult: cached.result, bCached: true };
        const text = await this._readSourceText(relativePath);
        if (text === null)
            return { fileResult: null, bCached: false };   // 읽지 못한 것(잠긴 파일)은 "담긴 것 없음" 으로 적지 않는다
        const fileResult = this._parseSourceText(relativePath, text);
        scanCache.put(relativePath, stat.mtimeMs, stat.size, fileResult);
        return { fileResult, bCached: false };
    }

    /** @brief 저장소 기준 경로의 절대 경로입니다. */
    _makeAbsolutePath(relativePath) {
        return path.join(this._workspaceRoot, ...relativePath.split('/'));
    }

    /** @brief 소스 파일 글입니다. 읽지 못하면 null 입니다. */
    async _readSourceText(relativePath) {
        try {
            return await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8');
        } catch (error) {
            return null;
        }
    }

    /** @brief 소스 글 하나를 해석합니다. 담긴 것이 없으면 null 입니다. */
    _parseSourceText(relativePath, text) {
        const fileResult = parseSourceText(relativePath, text, this._profile);
        const bEmpty = fileResult.listGlobalVariable.length === 0 && fileResult.listEnum.length === 0 && fileResult.listProblem.length === 0;
        return bEmpty ? null : fileResult;
    }

    /** @brief 소스 파일 하나를 읽어 해석합니다. 담긴 것이 없거나 읽지 못하면 null 입니다. */
    async _parseSourceFile(relativePath) {
        const text = await this._readSourceText(relativePath);
        return text === null ? null : this._parseSourceText(relativePath, text);
    }

    /** @brief JSON 표와 인자 파일을 다시 읽습니다. */
    async _scanArguments() {
        const listProblem = [];
        this._mapJson = new Map();
        for (const relativePath of this._uniqueJsonFile) {
            try {
                this._mapJson.set(relativePath, JSON.parse(await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8')));
            } catch (error) {
                this._mapJson.set(relativePath, null);
                listProblem.push(`${relativePath}: ${error.message}`);
            }
        }
        const listArgument = [];
        for (const relativePath of await this._collectFiles(this._profile.argument.listFileGlob, this._listArgumentFileRe)) {
            let text;
            try {
                text = await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8');
            } catch (error) {
                listProblem.push(`${relativePath}: ${error.message}`);
                continue;
            }
            const fileResult = parseArgumentText(relativePath, text, this._profile, this._mapJson);
            listArgument.push(...fileResult.listArgument);
            listProblem.push(...fileResult.listProblem);
        }
        // 이름 목록으로 적은 배타 묶음은 이미 읽은 인자에 묶음 id 를 붙인다.
        for (const group of this._profile.argument.listExclusiveGroup) {
            for (const argumentName of group.listArgumentName) {
                const argument = listArgument.find((item) => item.name === argumentName);
                if (argument === undefined)
                    listProblem.push(`exclusive group ${group.id}: argument ${argumentName} not found`);
                else if (argument.valueKind !== ValueKind.Boolean)
                    listProblem.push(`exclusive group ${group.id}: argument ${argumentName} is not a flag`);
                else
                    argument.group = group.id;
            }
        }
        this._argumentResult = { listArgument, listProblem };
    }

    /** @brief 기본값이 프로필 `default_value_macros` 의 매크로면 그 값으로 풉니다(`Ns::MACRO` 의 끝 토막으로 찾는다). */
    _resolveDefaultValue(variable) {
        const lastSegment = variable.defaultText.split('::').pop().trim();
        const source = this._profile.globalVariable.mapDefaultValueMacro[lastSegment];
        if (source === undefined)
            return;
        if (source.file === '') {
            variable.defaultText = source.value;
            return;
        }
        const json = this._mapJson.get(source.file);
        if (json !== undefined && json !== null && json[source.key] !== undefined)
            variable.defaultText = String(json[source.key]);
    }

    /**
     * @brief enum 전역 변수의 열거자 목록과 기본 열거자를 채웁니다.
     * @details 같은 이름의 정의가 여럿이면 열거자가 모두 같을 때만 씁니다(전방 선언은 몸통이 없어 세지 않는다).
     *          정의는 이름공간 없는 이름으로 모으므로 `Ns::Mode` 로 적은 변수도 끝 토막 `Mode` 로 찾습니다.
     */
    _resolveEnum(variable, mapEnum, listProblem) {
        const enumName = variable.typeName.split('::').pop();
        const listDefinition = mapEnum.has(enumName) ? mapEnum.get(enumName) : [];
        const uniqueSignature = new Set(listDefinition.map((definition) => definition.listEnumerator.join(',')));
        if (listDefinition.length === 0 || uniqueSignature.size !== 1) {
            const reason = listDefinition.length === 0 ? 'type is not in type_map and no enum definition was found' : 'enum is defined differently in several files';
            listProblem.push(`${variable.relativePath}:${variable.lineNumber}: ${variable.name}: ${reason} for ${variable.typeName} - edited as text`);
            variable.valueKind = ValueKind.String;
            return;
        }
        variable.listEnumerator = listDefinition[0].listEnumerator.slice();
        // 끝 열거자 `Count` 는 개수 표식이라 고를 값이 아니다(리플렉션 파서 `CursorReader::resolveCountEnumerator` 와 같은 규칙)
        if (variable.listEnumerator[variable.listEnumerator.length - 1] === 'Count')
            variable.listEnumerator.pop();
        const lastSegment = variable.defaultText.split('::').pop().trim();
        if (variable.listEnumerator.includes(lastSegment))
            variable.defaultText = lastSegment;
    }
}

module.exports = {
    ValueKind,
    kGeneralGroup,
    CatalogScanner,
    parseSourceText,
    parseArgumentText,
};
