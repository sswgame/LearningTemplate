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
const FileGlob = require('./FileGlob');

/** @brief 값 편집기의 종류입니다. 전역 변수 · 인자가 같이 씁니다. */
const ValueType = Object.freeze({
    Boolean: 'bool',
    Integer: 'int',
    Float: 'float',
    String: 'string',
    Enum: 'enum',
});

/** @brief 배타 묶음에 들지 않은 인자의 묶음 id 입니다. */
const kGeneralGroup = '';

const kMapLiteralToValueType = new Map([
    [CppTextUtil.LiteralType.Boolean, ValueType.Boolean],
    [CppTextUtil.LiteralType.Integer, ValueType.Integer],
    [CppTextUtil.LiteralType.Float, ValueType.Float],
    [CppTextUtil.LiteralType.String, ValueType.String],
]);
/** @brief 값을 만드는 식의 앞머리입니다: `이름{` · `이름(` — 이름은 형식(`Ns::Type`)이거나 형식의 만들기 함수(`Ns::Type::make`)입니다. */
const kConstructedValueRe = /^([A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*)\s*[({]/;

/**
 * @brief 인자 견본 값 글을 읽습니다.
 * @details 프로필 `string_types` 의 형식을 만드는 식(`형식{}` · `형식::만들기( … )`)은 빈 글이 기본값인 글 인자입니다 —
 *          견본 값은 저장 타입만 정하고 값으로 쓰이지 않습니다.
 */
function readArgumentDefaultInternal(text, stringTypes) {
    const literal = CppTextUtil.parseLiteral(text);
    const match = literal.type === CppTextUtil.LiteralType.Expression ? kConstructedValueRe.exec(literal.value) : null;
    if (match === null)
        return literal;
    const calledName = CppTextUtil.normalizeTypeName(match[1]);
    const ownerName = calledName.includes('::') ? calledName.slice(0, calledName.lastIndexOf('::')) : '';
    const bStringType = stringTypes.some((typeName) => CppTextUtil.isSameTypeName(calledName, typeName)
        || (ownerName !== '' && CppTextUtil.isSameTypeName(ownerName, typeName)));
    return bStringType ? { type: CppTextUtil.LiteralType.String, value: '' } : literal;
}

const kEnumDefinitionRe = /\benum\s+(?:class|struct)\s+([A-Za-z_]\w*)\s*(?::\s*[A-Za-z_][\w:\s]*?)?\s*\{/g;

/** @brief 정규식 특수 글자를 이스케이프합니다. */
function escapeRegExpInternal(text) {
    return text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

/** @brief 매크로 이름 목록에 맞는 호출 정규식(`g`, 긴 이름 먼저)입니다. */
function makeCallRegExpInternal(macroNames) {
    const sortedList = macroNames.filter((name) => name !== '').sort((left, right) => right.length - left.length);
    if (sortedList.length === 0)
        return null;
    return new RegExp(`\\b(${sortedList.map(escapeRegExpInternal).join('|')})\\s*\\(`, 'g');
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
    const parts = relativePath.slice(rootPrefix.length).split('/');
    if (parts.length < 2)
        return result;
    result.moduleName = parts[0];
    const variant = moduleProfile.variantFolders.find((item) => item.folder === parts[0]);
    if (variant !== undefined && parts.length > 2) {
        result.variantName = parts[1];
        result.variantCacheVariable = variant.cacheVariable;
    }
    return result;
}

/** @brief `enum class` 몸통 글에서 열거자 이름을 순서대로 뽑습니다. */
function parseEnumeratorListInternal(bodyText) {
    const enumeratorList = [];
    for (const itemText of bodyText.split(',')) {
        const match = /^\s*([A-Za-z_]\w*)/.exec(itemText);
        if (match !== null)
            enumeratorList.push(match[1]);
    }
    return enumeratorList;
}

/**
 * @brief 소스 파일 하나의 글에서 전역 변수 정의와 `enum class` 정의를 읽습니다.
 * @return `{ globalVariables, enums, problems }`
 */
function parseSourceText(relativePath, text, profile) {
    const result = { globalVariables: [], enums: [], problems: [] };
    const globalProfile = profile.globalVariable;
    const callRe = makeCallRegExpInternal(globalProfile.macroList.map((macro) => macro.name));
    const bHasCall = callRe !== null && globalProfile.macroList.some((macro) => text.includes(macro.name));
    const bHasEnum = /\benum\s+(?:class|struct)\b/.test(text);
    if (bHasCall === false && bHasEnum === false)
        return result;

    const blankedText = CppTextUtil.blankComments(text);
    const moduleInfo = classifyModuleInternal(relativePath, profile.module);
    const index = globalProfile.index;
    const requiredCount = Math.max(index.type, index.name, index.defaultValue) + 1;
    for (const call of bHasCall ? CppTextUtil.findMacroCalls(blankedText, callRe) : []) {
        if (call.argumentList.length < requiredCount) {
            result.problems.push(`${relativePath}:${call.lineNumber}: ${call.macroName} has ${call.argumentList.length} arguments, the profile reads index ${requiredCount - 1}`);
            continue;
        }
        const typeName = CppTextUtil.normalizeTypeName(call.argumentList[index.type]);
        const defaultLiteral = CppTextUtil.parseLiteral(call.argumentList[index.defaultValue]);
        const descriptionText = index.description < call.argumentList.length ? call.argumentList[index.description] : '';
        const description = CppTextUtil.parseStringLiteralSequence(descriptionText);
        const macro = globalProfile.macroList.find((item) => item.name === call.macroName);
        const mappedValueType = CatalogProfile.findValueType(globalProfile.typeMap, typeName);
        result.globalVariables.push({
            name: call.argumentList[index.name],
            typeName,
            valueType: mappedValueType === null ? ValueType.Enum : mappedValueType,
            defaultText: defaultLiteral.value,
            defaultLiteralType: defaultLiteral.type,
            description: description === null ? descriptionText : description,
            tag: macro === undefined ? '' : macro.tag,
            moduleName: moduleInfo.moduleName,
            variantName: moduleInfo.variantName,
            variantCacheVariable: moduleInfo.variantCacheVariable,
            relativePath,
            lineNumber: call.lineNumber,
            enumeratorList: [],
        });
    }

    kEnumDefinitionRe.lastIndex = 0;
    for (let match = kEnumDefinitionRe.exec(blankedText); match !== null; match = kEnumDefinitionRe.exec(blankedText)) {
        const openBraceIndex = match.index + match[0].length - 1;
        const splitResult = CppTextUtil.splitMacroArguments(blankedText, openBraceIndex);
        if (splitResult === null)
            continue;
        result.enums.push({
            name: match[1],
            enumeratorList: parseEnumeratorListInternal(blankedText.slice(openBraceIndex + 1, splitResult.closeIndex)),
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
function findArgumentCommentInternal(lineList, lineIndex, macroName, maxCommentLine) {
    const siblingRe = new RegExp(`^\\s*${escapeRegExpInternal(macroName)}\\s*\\(`);
    let index = lineIndex - 1;
    while (0 <= index && siblingRe.test(lineList[index]))
        index -= 1;
    const commentList = [];
    while (0 <= index && /^\s*\/\//.test(lineList[index])) {
        commentList.unshift(lineList[index].replace(/^\s*\/\/\s?/, '').trim());
        index -= 1;
    }
    if (commentList.length === 0 || maxCommentLine < commentList.length)
        return '';
    return commentList.join(' ');
}

/**
 * @brief 인자 파일 하나의 글에서 인자 목록을 읽습니다. 순서는 파일 순서입니다.
 * @param jsonMap 배타 묶음이 쓰는 JSON 파일(저장소 기준 경로 → 읽은 객체, 못 읽었으면 null)입니다.
 * @return `{ argumentList, problems }`
 */
function parseArgumentText(relativePath, text, profile, jsonMap) {
    const result = { argumentList: [], problems: [] };
    const argumentProfile = profile.argument;
    const tableGroups = argumentProfile.exclusiveGroups.filter((group) => group.tableMacro !== '');
    const callRe = makeCallRegExpInternal([argumentProfile.macroName].concat(tableGroups.map((group) => group.tableMacro)));
    if (callRe === null)
        return result;
    const lineList = text.split(/\r?\n/);
    const index = argumentProfile.index;
    for (const call of CppTextUtil.findMacroCalls(CppTextUtil.blankComments(text), callRe)) {
        const tableGroup = tableGroups.find((group) => group.tableMacro === call.macroName);
        if (tableGroup !== undefined) {
            const json = jsonMap.get(tableGroup.file);
            const rows = json !== undefined && json !== null && Array.isArray(json[tableGroup.rowsKey]) ? json[tableGroup.rowsKey] : null;
            if (rows === null) {
                result.problems.push(`${tableGroup.file}: "${tableGroup.rowsKey}" not found - arguments of group ${tableGroup.id} are missing`);
                continue;
            }
            for (const row of rows) {
                // 철자 칸은 문자열 하나(`command_line_name`)이거나 문자열 배열이다.
                const spellingValue = row[tableGroup.spellingsKey];
                const spellings = Array.isArray(spellingValue) ? spellingValue.filter((item) => typeof item === 'string')
                    : (typeof spellingValue === 'string' ? [spellingValue] : []);
                if (typeof row[tableGroup.nameKey] !== 'string' || spellings.length === 0) {
                    result.problems.push(`${tableGroup.file}: a "${tableGroup.rowsKey}" row lacks "${tableGroup.nameKey}" or "${tableGroup.spellingsKey}"`);
                    continue;
                }
                const label = tableGroup.labelKey !== '' && typeof row[tableGroup.labelKey] === 'string' ? row[tableGroup.labelKey] : row[tableGroup.nameKey];
                result.argumentList.push({
                    name: row[tableGroup.nameKey], spellings, valueType: ValueType.Boolean, defaultText: 'false',
                    description: '', group: tableGroup.id, label, relativePath: tableGroup.file, lineNumber: 1,
                });
            }
            continue;
        }
        const requiredCount = Math.max(index.name, index.defaultValue, index.spellingStart) + 1;
        if (call.argumentList.length < requiredCount) {
            result.problems.push(`${relativePath}:${call.lineNumber}: ${call.macroName} has ${call.argumentList.length} arguments, the profile reads index ${requiredCount - 1}`);
            continue;
        }
        const defaultLiteral = readArgumentDefaultInternal(call.argumentList[index.defaultValue], argumentProfile.stringTypes);
        const spellings = [];
        for (const spellingText of call.argumentList.slice(index.spellingStart)) {
            const spelling = CppTextUtil.parseStringLiteralSequence(spellingText);
            if (spelling !== null && spelling !== '')
                spellings.push(spelling);
        }
        if (spellings.length === 0 || kMapLiteralToValueType.has(defaultLiteral.type) === false) {
            result.problems.push(`${relativePath}:${call.lineNumber}: cannot read ${call.argumentList[index.name]} (spelling or default value)`);
            continue;
        }
        const name = call.argumentList[index.name];
        result.argumentList.push({
            name,
            spellings,
            valueType: kMapLiteralToValueType.get(defaultLiteral.type),
            defaultText: defaultLiteral.value,
            description: findArgumentCommentInternal(lineList, call.lineNumber - 1, argumentProfile.macroName, argumentProfile.maxCommentLine),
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
 * @details 파일 하나의 결과를 `_fileResultMap` 에 들고 있다가 `makeCatalog` 가 합칩니다. 그래서 저장 한 번에 그 파일만 다시 읽습니다.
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
        /** @brief 전역 변수 소스 glob 의 정규식입니다(바뀐 파일이 스캔 대상인지 가른다). */
        this._globalFileRes = profile.globalVariable.fileGlobs.map(FileGlob.makeGlobRegExp);
        /** @brief 인자 파일 glob 의 정규식입니다. */
        this._argumentFileRes = profile.argument.fileGlobs.map(FileGlob.makeGlobRegExp);
        /** @brief 프로필이 읽는 JSON 파일(저장소 기준 경로)입니다. 바뀌면 인자 · 기본값을 다시 읽습니다. */
        this._jsonFileSet = new Set();
        for (const group of profile.argument.exclusiveGroups) {
            if (group.file !== '')
                this._jsonFileSet.add(group.file);
        }
        for (const source of Object.values(profile.globalVariable.defaultValueMacroMap)) {
            if (source.file !== '')
                this._jsonFileSet.add(source.file);
        }
        /** @brief 저장소 기준 소스 경로 → 그 파일에서 읽은 `{ globalVariables, enums, problems }` 입니다. */
        this._fileResultMap = new Map();
        /** @brief 인자 파일들과 JSON 표에서 읽은 결과입니다. */
        this._argumentResult = { argumentList: [], problems: [] };
        /** @brief 저장소 기준 JSON 경로 → 읽은 객체(못 읽었으면 null)입니다. */
        this._jsonMap = new Map();
    }

    /** @brief 감시할 glob 목록입니다(소스 · 인자 파일 · JSON 표). */
    getWatchGlobList() {
        return this._profile.globalVariable.fileGlobs.concat(this._profile.argument.fileGlobs, Array.from(this._jsonFileSet));
    }

    /**
     * @brief 소스 전체와 인자 파일을 읽어 카탈로그 재료를 다시 만듭니다.
     * @param scanCache 파일마다의 결과를 두는 `ScanCache` 입니다. null 이면 모든 파일을 읽습니다.
     * @param bReuseCached false 면 캐시에 담긴 것을 버리고 모든 파일을 읽어 새로 채웁니다(사용자가 다시 읽기를 고른 때).
     * @return `{ fileCount, cachedCount, cacheProblem }` — 본 소스 파일 수, 그중 읽지 않고 캐시에서 가져온 수, 캐시를 쓰지 못한 까닭(썼으면 빈 글)입니다.
     */
    async scanAll(scanCache = null, bReuseCached = true) {
        // 파일 결과는 전역 변수 매크로 · 타입 표 · 모듈 규칙에만 달려 있다 — 그 칸이 같으면 프로필의 다른 칸이 바뀌어도 캐시를 쓴다.
        const scanRecord = scanCache === null ? null : await scanCache.open(JSON.stringify([this._profile.globalVariable, this._profile.module]), bReuseCached);
        const fileList = await FileGlob.collectGlobFiles(this._workspaceRoot, this._profile.globalVariable.fileGlobs, this._fileSystem);
        const fileResults = new Array(fileList.length).fill(null);
        let cachedCount = 0;
        await FileGlob.runPooled(fileList.map((relativePath, fileIndex) => fileIndex), FileGlob.kFileConcurrency, async (fileIndex) => {
            const scanned = await this._scanSourceFile(fileList[fileIndex], scanRecord);
            fileResults[fileIndex] = scanned.fileResult;
            if (scanned.bCached)
                cachedCount += 1;
        });
        // 끝난 순서가 아니라 경로 순으로 담는다 — 같은 소스면 실행마다 같은 카탈로그가 나온다(같은 이름이 둘일 때 "먼저 정의된 곳" 포함).
        const fileResultMap = new Map();
        for (let fileIndex = 0; fileIndex < fileList.length; fileIndex += 1) {
            if (fileResults[fileIndex] !== null)
                fileResultMap.set(fileList[fileIndex], fileResults[fileIndex]);
        }
        this._fileResultMap = fileResultMap;
        let cacheProblem = '';
        if (scanRecord !== null) {
            try {
                await scanRecord.save(fileList);
            } catch (error) {
                cacheProblem = error.message;   // 캐시가 없어도 카탈로그는 온전하다 — 다음 시작이 소스를 다시 읽을 뿐이다
            }
        }
        await this._scanArguments();
        return { fileCount: fileList.length, cachedCount, cacheProblem };
    }

    /**
     * @brief 바뀐 파일 하나를 다시 읽습니다. 프로필이 읽지 않는 파일이면 아무것도 하지 않습니다.
     * @return 카탈로그에 닿는 파일이었으면 true 입니다(부르는 쪽이 `makeCatalog` 로 새 목록을 얻습니다).
     */
    async rescanFile(absolutePath) {
        const relativePath = makeRelativePathInternal(this._workspaceRoot, absolutePath);
        const bArgumentFile = this._argumentFileRes.some((fileRe) => fileRe.test(relativePath));
        if (bArgumentFile || this._jsonFileSet.has(relativePath)) {
            await this._scanArguments();
            return true;
        }
        if (this._globalFileRes.some((fileRe) => fileRe.test(relativePath)) === false)
            return false;
        const fileResult = await this._parseSourceFile(relativePath);
        const bHadResult = this._fileResultMap.has(relativePath);
        if (fileResult === null)
            this._fileResultMap.delete(relativePath);
        else
            this._fileResultMap.set(relativePath, fileResult);
        return bHadResult || fileResult !== null;
    }

    /**
     * @brief 읽어 둔 결과를 합쳐 카탈로그를 만듭니다.
     * @return `{ globalVariables, tagList, argumentList, exclusiveGroups, problems }` — 전역 변수는 이름 순, 인자는 파일 순,
     *         `tagList` 는 프로필 매크로 순서의 `[{ tag, label, count }]`(같은 태그는 하나, 빈 태그 = 일반)입니다.
     */
    makeCatalog() {
        const globalVariables = [];
        const enumMap = new Map();
        const problems = [];
        for (const fileResult of this._fileResultMap.values()) {
            // 사본을 고친다 — 아래에서 기본값 · enum 을 풀어 적는데, 파일 결과에 적으면 다음 `makeCatalog` 가 이미 풀린 값을 다시 풀지 못한다
            // (enum 정의가 나중에 생겨도 글 칸으로 남고, JSON 표의 기본값이 바뀌어도 옛 값이 남는다).
            for (const variable of fileResult.globalVariables)
                globalVariables.push({ ...variable });
            problems.push(...fileResult.problems);
            for (const enumInfo of fileResult.enums) {
                if (enumMap.has(enumInfo.name) === false)
                    enumMap.set(enumInfo.name, []);
                enumMap.get(enumInfo.name).push(enumInfo);
            }
        }
        globalVariables.sort(compareGlobalVariableInternal);

        const seenNameMap = new Map();
        for (const variable of globalVariables) {
            const seenKey = `${variable.name}|${variable.variantName}`;
            if (seenNameMap.has(seenKey))
                problems.push(`${variable.relativePath}:${variable.lineNumber}: ${variable.name} is also defined at ${seenNameMap.get(seenKey)}`);
            else
                seenNameMap.set(seenKey, `${variable.relativePath}:${variable.lineNumber}`);
            this._resolveDefaultValue(variable);
            if (variable.valueType === ValueType.Enum)
                this._resolveEnum(variable, enumMap, problems);
        }

        const tagList = [];
        for (const macro of this._profile.globalVariable.macroList) {
            if (tagList.some((item) => item.tag === macro.tag) === false)
                tagList.push({ tag: macro.tag, label: macro.label, count: globalVariables.filter((variable) => variable.tag === macro.tag).length });
        }

        const exclusiveGroups = [];
        for (const group of this._profile.argument.exclusiveGroups) {
            const json = this._jsonMap.get(group.file);
            const defaultLabel = group.defaultKey !== '' && json !== undefined && json !== null && typeof json[group.defaultKey] === 'string' ? json[group.defaultKey] : '';
            exclusiveGroups.push({ id: group.id, label: group.label, defaultLabel });
        }
        return {
            globalVariables,
            tagList,
            argumentList: this._argumentResult.argumentList,
            exclusiveGroups,
            problems: problems.concat(this._argumentResult.problems),
        };
    }

    /**
     * @brief `scanAll` 의 파일 하나입니다. 캐시 기록(`ScanRecord`)이 있고 고친 시각 · 크기가 같으면 읽지 않습니다.
     * @return `{ fileResult, bCached }` — `fileResult` 는 담긴 것이 없거나 읽지 못하면 null 입니다.
     */
    async _scanSourceFile(relativePath, scanRecord) {
        if (scanRecord === null)
            return { fileResult: await this._parseSourceFile(relativePath), bCached: false };
        // 읽기 전에 stat 한다 — 그 사이에 파일이 바뀌면 적어 둔 시각이 낡아 다음에 다시 읽는다(낡은 결과가 새 시각으로 남지 않는다).
        let stat;
        try {
            stat = await this._fileSystem.stat(this._makeAbsolutePath(relativePath));
        } catch (error) {
            return { fileResult: null, bCached: false };
        }
        const cached = scanRecord.find(relativePath, stat.mtimeMs, stat.size);
        if (cached !== undefined)
            return { fileResult: cached.result, bCached: true };
        const text = await this._readSourceText(relativePath);
        if (text === null)
            return { fileResult: null, bCached: false };   // 읽지 못한 것(잠긴 파일)은 "담긴 것 없음" 으로 적지 않는다
        const fileResult = this._parseSourceText(relativePath, text);
        scanRecord.put(relativePath, stat.mtimeMs, stat.size, fileResult);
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
        const bEmpty = fileResult.globalVariables.length === 0 && fileResult.enums.length === 0 && fileResult.problems.length === 0;
        return bEmpty ? null : fileResult;
    }

    /** @brief 소스 파일 하나를 읽어 해석합니다. 담긴 것이 없거나 읽지 못하면 null 입니다. */
    async _parseSourceFile(relativePath) {
        const text = await this._readSourceText(relativePath);
        return text === null ? null : this._parseSourceText(relativePath, text);
    }

    /** @brief JSON 표와 인자 파일을 다시 읽습니다. */
    async _scanArguments() {
        const problems = [];
        this._jsonMap = new Map();
        for (const relativePath of this._jsonFileSet) {
            try {
                this._jsonMap.set(relativePath, JSON.parse(await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8')));
            } catch (error) {
                this._jsonMap.set(relativePath, null);
                problems.push(`${relativePath}: ${error.message}`);
            }
        }
        const argumentList = [];
        for (const relativePath of await FileGlob.collectGlobFiles(this._workspaceRoot, this._profile.argument.fileGlobs, this._fileSystem)) {
            let text;
            try {
                text = await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8');
            } catch (error) {
                problems.push(`${relativePath}: ${error.message}`);
                continue;
            }
            const fileResult = parseArgumentText(relativePath, text, this._profile, this._jsonMap);
            argumentList.push(...fileResult.argumentList);
            problems.push(...fileResult.problems);
        }
        // 이름 목록으로 적은 배타 묶음은 이미 읽은 인자에 묶음 id 를 붙인다.
        for (const group of this._profile.argument.exclusiveGroups) {
            for (const argumentName of group.argumentNames) {
                const argument = argumentList.find((item) => item.name === argumentName);
                if (argument === undefined)
                    problems.push(`exclusive group ${group.id}: argument ${argumentName} not found`);
                else if (argument.valueType !== ValueType.Boolean)
                    problems.push(`exclusive group ${group.id}: argument ${argumentName} is not a flag`);
                else
                    argument.group = group.id;
            }
        }
        this._argumentResult = { argumentList, problems };
    }

    /** @brief 기본값이 프로필 `default_value_macros` 의 매크로면 그 값으로 풉니다(`Ns::MACRO` 의 끝 토막으로 찾는다). */
    _resolveDefaultValue(variable) {
        const lastSegment = variable.defaultText.split('::').pop().trim();
        const source = this._profile.globalVariable.defaultValueMacroMap[lastSegment];
        if (source === undefined)
            return;
        if (source.file === '') {
            variable.defaultText = source.value;
            return;
        }
        const json = this._jsonMap.get(source.file);
        if (json !== undefined && json !== null && json[source.key] !== undefined)
            variable.defaultText = String(json[source.key]);
    }

    /**
     * @brief enum 전역 변수의 열거자 목록과 기본 열거자를 채웁니다.
     * @details 같은 이름의 정의가 여럿이면 열거자가 모두 같을 때만 씁니다(전방 선언은 몸통이 없어 세지 않는다).
     *          정의는 이름공간 없는 이름으로 모으므로 `Ns::Mode` 로 적은 변수도 끝 토막 `Mode` 로 찾습니다.
     */
    _resolveEnum(variable, enumMap, problems) {
        const enumName = variable.typeName.split('::').pop();
        const definitions = enumMap.has(enumName) ? enumMap.get(enumName) : [];
        const signatureSet = new Set(definitions.map((definition) => definition.enumeratorList.join(',')));
        if (definitions.length === 0 || signatureSet.size !== 1) {
            const reason = definitions.length === 0 ? 'type is not in type_map and no enum definition was found' : 'enum is defined differently in several files';
            problems.push(`${variable.relativePath}:${variable.lineNumber}: ${variable.name}: ${reason} for ${variable.typeName} - edited as text`);
            variable.valueType = ValueType.String;
            return;
        }
        variable.enumeratorList = definitions[0].enumeratorList.slice();
        // 끝 열거자 `Count` 는 개수 표식이라 고를 값이 아니다(리플렉션 파서 `CursorReader::resolveCountEnumerator` 와 같은 규칙)
        if (variable.enumeratorList[variable.enumeratorList.length - 1] === 'Count')
            variable.enumeratorList.pop();
        const lastSegment = variable.defaultText.split('::').pop().trim();
        if (variable.enumeratorList.includes(lastSegment))
            variable.defaultText = lastSegment;
    }
}

module.exports = {
    ValueType,
    kGeneralGroup,
    CatalogScanner,
    parseSourceText,
    parseArgumentText,
};
