/**
 * @file CatalogScanner.ts
 * @brief 프로필(`CatalogProfile`)이 가리키는 소스를 읽어 "넘길 수 있는 것" 의 목록(카탈로그)을 만듭니다.
 * @details 두 가지를 읽습니다. 무엇을 어떻게 읽을지는 전부 프로필에 있고, 이 모듈은 특정 프로젝트를 모릅니다.
 *          - 전역 변수: `global_variable.files` 의 소스에서 `global_variable.macros` 호출. 인자 위치(타입 · 이름 · 기본값 · 설명)는
 *            `argument_index` 가 정합니다. 타입이 `type_map` 에 없으면 같은 이름의 `enum class` 정의를 찾아 열거자를 읽습니다.
 *          - 인자: `argument.files` 에서 `argument.macro` 호출(이름 · 기본값 · 철자들). 서로 배타인 인자 묶음(`exclusive_groups`)은
 *            이름 목록으로 적거나, 표 매크로 자리에 JSON 표의 줄을 펼쳐 넣습니다.
 *          파일 하나의 결과를 따로 들고 있어서, 소스가 바뀌면 그 파일만 다시 읽습니다(`rescanFile`).
 *          vscode 를 모르는 순수 모듈입니다(`Tests/LaunchArgs/CatalogScannerTest.ts`).
 */

import * as fs from 'fs';
import * as path from 'path';

import * as CppText from '../Common/CppText';
import { collectGlobFiles, escapeRegExp, FolderReader, kFileConcurrency, makeGlobRegExp, runPooled, toRelativePath } from '../Common/FileScan';
import { isPlainObject } from '../Common/JSONFile';
import { findValueType, Profile, ValueType } from './CatalogProfile';
import type { ScanCache, ScanRecord } from './ScanCache';

/** @brief 소스에 정의된 전역 변수 하나입니다. */
export interface GlobalVariable {
    name: string;
    typeName: string;
    valueType: ValueType;
    defaultText: string;
    defaultLiteralType: CppText.LiteralType;
    description: string;
    tag: string;
    moduleName: string;
    variantName: string;
    variantCacheVariable: string;
    relativePath: string;
    lineNumber: number;
    listEnumerator: string[];
}

/** @brief 명령줄 인자 하나입니다. */
export interface Argument {
    name: string;
    listSpelling: string[];
    valueType: ValueType;
    defaultText: string;
    description: string;
    /** @brief 배타 묶음의 id 입니다(없으면 `kGeneralGroup`). */
    group: string;
    label: string;
    relativePath: string;
    lineNumber: number;
}

export type CatalogEntry = GlobalVariable | Argument;

interface EnumDefinition { name: string; listEnumerator: string[]; relativePath: string }

/** @brief 소스 파일 하나에서 읽은 것입니다. */
export interface FileResult { listGlobalVariable: GlobalVariable[]; listEnum: EnumDefinition[]; listProblem: string[] }

interface ArgumentResult { listArgument: Argument[]; listProblem: string[] }

export interface Catalog {
    /** @brief 이름 순입니다. */
    listGlobalVariable: GlobalVariable[];
    /** @brief 프로필 매크로 순서의 분류입니다(같은 태그는 하나, 빈 태그 = 일반). */
    listTag: { tag: string; label: string; count: number }[];
    /** @brief 파일 순입니다. */
    listArgument: Argument[];
    listExclusiveGroup: { id: string; label: string; defaultLabel: string }[];
    listProblem: string[];
}

/** @brief `fs.promises` 모양의 파일 읽기입니다. 테스트가 바꿔 끼웁니다. */
export interface SourceFileSystem extends FolderReader {
    readFile(filePath: string, encoding: 'utf8'): Promise<string>;
    stat(filePath: string): Promise<{ mtimeMs: number; size: number }>;
}

/** @brief 배타 묶음에 들지 않은 인자의 묶음 id 입니다. */
export const kGeneralGroup = '';

const kMapLiteralToValueType = new Map<CppText.LiteralType, ValueType>([
    [CppText.LiteralType.Boolean, ValueType.Boolean],
    [CppText.LiteralType.Integer, ValueType.Integer],
    [CppText.LiteralType.Float, ValueType.Float],
    [CppText.LiteralType.String, ValueType.String],
]);
/** @brief 값을 만드는 식의 앞머리입니다: `이름{` · `이름(` — 이름은 형식(`Ns::Type`)이거나 형식의 만들기 함수(`Ns::Type::make`)입니다. */
const kConstructedValueRe = /^([A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*)\s*[({]/;

/**
 * @brief 인자 견본 값 글을 읽습니다.
 * @details 프로필 `string_types` 의 형식을 만드는 식(`형식{}` · `형식::만들기( … )`)은 빈 글이 기본값인 글 인자입니다 —
 *          견본 값은 저장 타입만 정하고 값으로 쓰이지 않습니다.
 */
function readArgumentDefault(text: string, listStringType: string[]): { type: CppText.LiteralType; value: string } {
    const literal = CppText.parseLiteral(text);
    const match = literal.type === CppText.LiteralType.Expression ? kConstructedValueRe.exec(literal.value) : null;
    if (match === null)
        return literal;
    const calledName = CppText.normalizeTypeName(match[1]);
    const ownerName = calledName.includes('::') ? calledName.slice(0, calledName.lastIndexOf('::')) : '';
    const bStringType = listStringType.some((typeName) => CppText.isSameTypeName(calledName, typeName)
        || (ownerName !== '' && CppText.isSameTypeName(ownerName, typeName)));
    return bStringType ? { type: CppText.LiteralType.String, value: '' } : literal;
}

const kEnumDefinitionRe = /\benum\s+(?:class|struct)\s+([A-Za-z_]\w*)\s*(?::\s*[A-Za-z_][\w:\s]*?)?\s*\{/g;

/** @brief 매크로 이름 목록에 맞는 호출 정규식(`g`, 긴 이름 먼저)입니다. */
function makeCallRegExp(listMacroName: string[]): RegExp | null {
    const listSorted = listMacroName.filter((name) => name !== '').sort((left, right) => right.length - left.length);
    if (listSorted.length === 0)
        return null;
    return new RegExp(`\\b(${listSorted.map(escapeRegExp).join('|')})\\s*\\(`, 'g');
}

/**
 * @brief 소스 경로로 모듈과 변형(활성일 때만 빌드되는 폴더 — 게임 · 플러그인)을 정합니다.
 */
function classifyModule(relativePath: string, moduleProfile: Profile['module']): Pick<GlobalVariable, 'moduleName' | 'variantName' | 'variantCacheVariable'> {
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
function parseEnumeratorList(bodyText: string): string[] {
    return bodyText.split(',').map((itemText) => /^\s*([A-Za-z_]\w*)/.exec(itemText)?.[1]).filter((name) => name !== undefined);
}

/**
 * @brief 소스 파일 하나의 글에서 전역 변수 정의와 `enum class` 정의를 읽습니다.
 */
export function parseSourceText(relativePath: string, text: string, profile: Profile): FileResult {
    const result: FileResult = { listGlobalVariable: [], listEnum: [], listProblem: [] };
    const globalProfile = profile.globalVariable;
    const callRe = makeCallRegExp(globalProfile.listMacro.map((macro) => macro.name));
    // 글 찾기로 먼저 거른다 — 소스 전체가 수십 MB 라 모든 파일을 가르면 첫 스캔이 몇 배가 된다.
    const bHasCall = globalProfile.listMacro.some((macro) => text.includes(macro.name));
    const bHasEnum = /\benum\s+(?:class|struct)\b/.test(text);
    if (bHasCall === false && bHasEnum === false)
        return result;

    const moduleInfo = classifyModule(relativePath, profile.module);
    const index = globalProfile.index;
    const requiredCount = Math.max(index.type, index.name, index.defaultValue) + 1;
    for (const call of bHasCall && callRe !== null ? CppText.findMacroCalls(text, callRe) : []) {
        if (call.listArgument.length < requiredCount) {
            result.listProblem.push(`${relativePath}:${call.lineNumber}: ${call.macroName} has ${call.listArgument.length} arguments, the profile reads index ${requiredCount - 1}`);
            continue;
        }
        const typeName = CppText.normalizeTypeName(call.listArgument[index.type]);
        const defaultLiteral = CppText.parseLiteral(call.listArgument[index.defaultValue]);
        const descriptionText = index.description < call.listArgument.length ? call.listArgument[index.description] : '';
        const description = CppText.parseStringLiteralSequence(descriptionText);
        const macro = globalProfile.listMacro.find((item) => item.name === call.macroName);
        const mappedValueType = findValueType(globalProfile.mapType, typeName);
        result.listGlobalVariable.push({
            name: call.listArgument[index.name],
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
            listEnumerator: [],
        });
    }

    const masked = bHasEnum ? CppText.maskCode(text) : '';
    for (const match of masked.matchAll(kEnumDefinitionRe)) {
        const openBrace = match.index + match[0].length - 1;
        const closeBrace = CppText.findClose(masked, openBrace);
        if (closeBrace < 0)
            continue;
        result.listEnum.push({ name: match[1], listEnumerator: parseEnumeratorList(masked.slice(openBrace + 1, closeBrace)), relativePath });
    }
    return result;
}

/**
 * @brief 인자 호출 위에 붙은 설명 주석을 찾습니다.
 * @details 바로 위의 같은 매크로 줄들(한 무리)을 건너뛰고, 그 위로 이어지는 `//` 블록을 씁니다. @p maxCommentLine 줄을 넘는
 *          블록은 개별 인자가 아니라 표 전체에 대한 설명이라 붙이지 않습니다.
 */
function findArgumentComment(listLine: string[], lineIndex: number, macroName: string, maxCommentLine: number): string {
    const siblingRe = new RegExp(`^\\s*${escapeRegExp(macroName)}\\s*\\(`);
    let index = lineIndex - 1;
    while (0 <= index && siblingRe.test(listLine[index]))
        index -= 1;
    const listComment: string[] = [];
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
 */
export function parseArgumentText(relativePath: string, text: string, profile: Profile, mapJson: Map<string, unknown>): ArgumentResult {
    const result: ArgumentResult = { listArgument: [], listProblem: [] };
    const argumentProfile = profile.argument;
    const listTableGroup = argumentProfile.listExclusiveGroup.filter((group) => group.tableMacro !== '');
    const callRe = makeCallRegExp([argumentProfile.macroName].concat(listTableGroup.map((group) => group.tableMacro)));
    if (callRe === null)
        return result;
    const listLine = text.split(/\r?\n/);
    const index = argumentProfile.index;
    for (const call of CppText.findMacroCalls(text, callRe)) {
        const tableGroup = listTableGroup.find((group) => group.tableMacro === call.macroName);
        if (tableGroup !== undefined) {
            const json = mapJson.get(tableGroup.file);
            const listRow = isPlainObject(json) ? json[tableGroup.rowsKey] : undefined;
            if (!Array.isArray(listRow)) {
                result.listProblem.push(`${tableGroup.file}: "${tableGroup.rowsKey}" not found - arguments of group ${tableGroup.id} are missing`);
                continue;
            }
            for (const row of listRow) {
                // 철자 칸은 문자열 하나(`command_line_name`)이거나 문자열 배열이다.
                const spellingValue = row[tableGroup.spellingsKey];
                const listSpelling = Array.isArray(spellingValue) ? spellingValue.filter((item) => typeof item === 'string')
                    : (typeof spellingValue === 'string' ? [spellingValue] : []);
                const name = row[tableGroup.nameKey];
                if (typeof name !== 'string' || listSpelling.length === 0) {
                    result.listProblem.push(`${tableGroup.file}: a "${tableGroup.rowsKey}" row lacks "${tableGroup.nameKey}" or "${tableGroup.spellingsKey}"`);
                    continue;
                }
                const label = tableGroup.labelKey !== '' && typeof row[tableGroup.labelKey] === 'string' ? row[tableGroup.labelKey] : name;
                result.listArgument.push({
                    name, listSpelling, valueType: ValueType.Boolean, defaultText: 'false',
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
        const defaultLiteral = readArgumentDefault(call.listArgument[index.defaultValue], argumentProfile.listStringType);
        const listSpelling: string[] = [];
        for (const spellingText of call.listArgument.slice(index.spellingStart)) {
            const spelling = CppText.parseStringLiteralSequence(spellingText);
            if (spelling !== null && spelling !== '')
                listSpelling.push(spelling);
        }
        const valueType = kMapLiteralToValueType.get(defaultLiteral.type);
        if (listSpelling.length === 0 || valueType === undefined) {
            result.listProblem.push(`${relativePath}:${call.lineNumber}: cannot read ${call.listArgument[index.name]} (spelling or default value)`);
            continue;
        }
        const name = call.listArgument[index.name];
        result.listArgument.push({
            name,
            listSpelling,
            valueType,
            defaultText: defaultLiteral.value,
            description: findArgumentComment(listLine, call.lineNumber - 1, argumentProfile.macroName, argumentProfile.maxCommentLine),
            group: kGeneralGroup,
            label: name,
            relativePath,
            lineNumber: call.lineNumber,
        });
    }
    return result;
}

/** @brief `Ns::NAME` 의 끝 토막(`NAME`)입니다. */
function getLastSegment(name: string): string {
    return name.split('::').at(-1)!.trim();
}

/** @brief 전역 변수를 화면 · 명령줄에 늘어놓는 순서로 비교합니다: 이름, 같으면 변형 이름. */
function compareGlobalVariable(left: GlobalVariable, right: GlobalVariable): number {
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
export class CatalogScanner {
    /** @brief 작업 폴더 루트 절대 경로입니다. */
    private _workspaceRoot: string;
    /** @brief 프로필입니다. */
    private _profile: Profile;
    /** @brief 파일 읽기입니다. */
    private _fileSystem: SourceFileSystem;
    /** @brief 전역 변수 소스 glob 의 정규식입니다(바뀐 파일이 스캔 대상인지 가른다). */
    private _listGlobalFileRe: RegExp[];
    /** @brief 인자 파일 glob 의 정규식입니다. */
    private _listArgumentFileRe: RegExp[];
    /** @brief 프로필이 읽는 JSON 파일(저장소 기준 경로)입니다. 바뀌면 인자 · 기본값을 다시 읽습니다. */
    private _uniqueJsonFile: Set<string> = new Set();
    /** @brief 저장소 기준 소스 경로 → 그 파일에서 읽은 것입니다. */
    private _mapFileResult: Map<string, FileResult> = new Map();
    /** @brief 인자 파일들과 JSON 표에서 읽은 결과입니다. */
    private _argumentResult: ArgumentResult = { listArgument: [], listProblem: [] };
    /** @brief 저장소 기준 JSON 경로 → 읽은 객체(못 읽었으면 null)입니다. */
    private _mapJson: Map<string, unknown> = new Map();

    /**
     * @param workspaceRoot 작업 폴더 루트(절대 경로)입니다.
     * @param profile `normalizeProfile` 의 결과입니다.
     * @param fileSystem `fs.promises` 모양의 파일 읽기(`readdir` · `readFile` · `stat`)입니다.
     */
    constructor(workspaceRoot: string, profile: Profile, fileSystem: SourceFileSystem = fs.promises) {
        this._workspaceRoot = workspaceRoot;
        this._profile = profile;
        this._fileSystem = fileSystem;
        this._listGlobalFileRe = profile.globalVariable.listFileGlob.map(makeGlobRegExp);
        this._listArgumentFileRe = profile.argument.listFileGlob.map(makeGlobRegExp);
        for (const group of profile.argument.listExclusiveGroup) {
            if (group.file !== '')
                this._uniqueJsonFile.add(group.file);
        }
        for (const source of Object.values(profile.globalVariable.mapDefaultValueMacro)) {
            if (source.file !== '')
                this._uniqueJsonFile.add(source.file);
        }
    }

    /** @brief 감시할 glob 목록입니다(소스 · 인자 파일 · JSON 표). */
    getWatchGlobList(): string[] {
        return this._profile.globalVariable.listFileGlob.concat(this._profile.argument.listFileGlob, Array.from(this._uniqueJsonFile));
    }

    /**
     * @brief 소스 전체와 인자 파일을 읽어 카탈로그 재료를 다시 만듭니다.
     * @param scanCache 파일마다의 결과를 두는 `ScanCache` 입니다. null 이면 모든 파일을 읽습니다.
     * @param bReuseCached false 면 캐시에 담긴 것을 버리고 모든 파일을 읽어 새로 채웁니다(사용자가 다시 읽기를 고른 때).
     * @return `{ fileCount, cachedCount, cacheProblem }` — 본 소스 파일 수, 그중 읽지 않고 캐시에서 가져온 수, 캐시를 쓰지 못한 까닭(썼으면 빈 글)입니다.
     */
    async scanAll(scanCache: ScanCache | null = null, bReuseCached = true): Promise<{ fileCount: number; cachedCount: number; cacheProblem: string }> {
        // 파일 결과는 전역 변수 매크로 · 타입 표 · 모듈 규칙에만 달려 있다 — 그 칸이 같으면 프로필의 다른 칸이 바뀌어도 캐시를 쓴다.
        const scanRecord = scanCache === null ? null : await scanCache.open(JSON.stringify([this._profile.globalVariable, this._profile.module]), bReuseCached);
        const listFile = await collectGlobFiles(this._workspaceRoot, this._profile.globalVariable.listFileGlob, this._fileSystem);
        const listFileResult: (FileResult | null)[] = new Array(listFile.length).fill(null);
        let cachedCount = 0;
        await runPooled(listFile, kFileConcurrency, async (relativePath, fileIndex) => {
            const scanned = await this._scanSourceFile(relativePath, scanRecord);
            listFileResult[fileIndex] = scanned.fileResult;
            if (scanned.bCached)
                cachedCount += 1;
        });
        // 끝난 순서가 아니라 경로 순으로 담는다 — 같은 소스면 실행마다 같은 카탈로그가 나온다(같은 이름이 둘일 때 "먼저 정의된 곳" 포함).
        this._mapFileResult = new Map();
        listFileResult.forEach((fileResult, fileIndex) => {
            if (fileResult !== null)
                this._mapFileResult.set(listFile[fileIndex], fileResult);
        });
        let cacheProblem = '';
        if (scanRecord !== null) {
            try {
                await scanRecord.save(listFile);
            } catch (error) {
                cacheProblem = error.message;   // 캐시가 없어도 카탈로그는 온전하다 — 다음 시작이 소스를 다시 읽을 뿐이다
            }
        }
        await this._scanArguments();
        return { fileCount: listFile.length, cachedCount, cacheProblem };
    }

    /**
     * @brief 바뀐 파일 하나를 다시 읽습니다. 프로필이 읽지 않는 파일이면 아무것도 하지 않습니다.
     * @return 카탈로그에 닿는 파일이었으면 true 입니다(부르는 쪽이 `makeCatalog` 로 새 목록을 얻습니다).
     */
    async rescanFile(absolutePath: string): Promise<boolean> {
        const relativePath = toRelativePath(this._workspaceRoot, absolutePath);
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

    /** @brief 읽어 둔 결과를 합쳐 카탈로그를 만듭니다. */
    makeCatalog(): Catalog {
        const listGlobalVariable: GlobalVariable[] = [];
        const mapEnum = new Map<string, EnumDefinition[]>();
        const listProblem: string[] = [];
        for (const fileResult of this._mapFileResult.values()) {
            // 사본을 고친다 — 아래에서 기본값 · enum 을 풀어 적는데, 파일 결과에 적으면 다음 `makeCatalog` 가 이미 풀린 값을 다시 풀지 못한다
            // (enum 정의가 나중에 생겨도 글 칸으로 남고, JSON 표의 기본값이 바뀌어도 옛 값이 남는다).
            for (const variable of fileResult.listGlobalVariable)
                listGlobalVariable.push({ ...variable });
            listProblem.push(...fileResult.listProblem);
            for (const enumInfo of fileResult.listEnum) {
                const listSame = mapEnum.get(enumInfo.name);
                if (listSame === undefined)
                    mapEnum.set(enumInfo.name, [enumInfo]);
                else
                    listSame.push(enumInfo);
            }
        }
        listGlobalVariable.sort(compareGlobalVariable);

        const mapSeenName = new Map<string, string>();
        for (const variable of listGlobalVariable) {
            const seenKey = `${variable.name}|${variable.variantName}`;
            if (mapSeenName.has(seenKey))
                listProblem.push(`${variable.relativePath}:${variable.lineNumber}: ${variable.name} is also defined at ${mapSeenName.get(seenKey)}`);
            else
                mapSeenName.set(seenKey, `${variable.relativePath}:${variable.lineNumber}`);
            this._resolveDefaultValue(variable);
            if (variable.valueType === ValueType.Enum)
                this._resolveEnum(variable, mapEnum, listProblem);
        }

        const listTag: Catalog['listTag'] = [];
        for (const macro of this._profile.globalVariable.listMacro) {
            if (listTag.some((item) => item.tag === macro.tag) === false)
                listTag.push({ tag: macro.tag, label: macro.label, count: listGlobalVariable.filter((variable) => variable.tag === macro.tag).length });
        }

        const listExclusiveGroup = [];
        for (const group of this._profile.argument.listExclusiveGroup) {
            const json = this._mapJson.get(group.file);
            const defaultLabel = group.defaultKey !== '' && isPlainObject(json) ? json[group.defaultKey] : undefined;
            listExclusiveGroup.push({ id: group.id, label: group.label, defaultLabel: typeof defaultLabel === 'string' ? defaultLabel : '' });
        }
        return {
            listGlobalVariable,
            listTag,
            listArgument: this._argumentResult.listArgument,
            listExclusiveGroup,
            listProblem: listProblem.concat(this._argumentResult.listProblem),
        };
    }

    /**
     * @brief `scanAll` 의 파일 하나입니다. 캐시 기록(`ScanRecord`)이 있고 고친 시각 · 크기가 같으면 읽지 않습니다.
     * @return `{ fileResult, bCached }` — `fileResult` 는 담긴 것이 없거나 읽지 못하면 null 입니다.
     */
    private async _scanSourceFile(relativePath: string, scanRecord: ScanRecord | null): Promise<{ fileResult: FileResult | null; bCached: boolean }> {
        if (scanRecord === null)
            return { fileResult: await this._parseSourceFile(relativePath), bCached: false };
        // 읽기 전에 stat 한다 — 그 사이에 파일이 바뀌면 적어 둔 시각이 낡아 다음에 다시 읽는다(낡은 결과가 새 시각으로 남지 않는다).
        let stat;
        try {
            stat = await this._fileSystem.stat(this._makeAbsolutePath(relativePath));
        } catch {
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
    private _makeAbsolutePath(relativePath: string): string {
        return path.join(this._workspaceRoot, ...relativePath.split('/'));
    }

    /** @brief 소스 파일 글입니다. 읽지 못하면 null 입니다. */
    private async _readSourceText(relativePath: string): Promise<string | null> {
        try {
            return await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8');
        } catch {
            return null;
        }
    }

    /** @brief 소스 글 하나를 해석합니다. 담긴 것이 없으면 null 입니다. */
    private _parseSourceText(relativePath: string, text: string): FileResult | null {
        const fileResult = parseSourceText(relativePath, text, this._profile);
        const bEmpty = fileResult.listGlobalVariable.length === 0 && fileResult.listEnum.length === 0 && fileResult.listProblem.length === 0;
        return bEmpty ? null : fileResult;
    }

    /** @brief 소스 파일 하나를 읽어 해석합니다. 담긴 것이 없거나 읽지 못하면 null 입니다. */
    private async _parseSourceFile(relativePath: string): Promise<FileResult | null> {
        const text = await this._readSourceText(relativePath);
        return text === null ? null : this._parseSourceText(relativePath, text);
    }

    /** @brief JSON 표와 인자 파일을 다시 읽습니다. */
    private async _scanArguments(): Promise<void> {
        const listProblem: string[] = [];
        this._mapJson = new Map();
        for (const relativePath of this._uniqueJsonFile) {
            try {
                this._mapJson.set(relativePath, JSON.parse(await this._fileSystem.readFile(this._makeAbsolutePath(relativePath), 'utf8')));
            } catch (error) {
                this._mapJson.set(relativePath, null);
                listProblem.push(`${relativePath}: ${error.message}`);
            }
        }
        const listArgument: Argument[] = [];
        for (const relativePath of await collectGlobFiles(this._workspaceRoot, this._profile.argument.listFileGlob, this._fileSystem)) {
            let text: string;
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
                else if (argument.valueType !== ValueType.Boolean)
                    listProblem.push(`exclusive group ${group.id}: argument ${argumentName} is not a flag`);
                else
                    argument.group = group.id;
            }
        }
        this._argumentResult = { listArgument, listProblem };
    }

    /** @brief 기본값이 프로필 `default_value_macros` 의 매크로면 그 값으로 풉니다(`Ns::MACRO` 의 끝 토막으로 찾는다). */
    private _resolveDefaultValue(variable: GlobalVariable): void {
        const lastSegment = getLastSegment(variable.defaultText);
        const source = this._profile.globalVariable.mapDefaultValueMacro[lastSegment];
        if (source === undefined)
            return;
        if (source.file === '') {
            variable.defaultText = source.value;
            return;
        }
        const json = this._mapJson.get(source.file);
        if (isPlainObject(json) && json[source.key] !== undefined)
            variable.defaultText = String(json[source.key]);
    }

    /**
     * @brief enum 전역 변수의 열거자 목록과 기본 열거자를 채웁니다.
     * @details 같은 이름의 정의가 여럿이면 열거자가 모두 같을 때만 씁니다(전방 선언은 몸통이 없어 세지 않는다).
     *          정의는 이름공간 없는 이름으로 모으므로 `Ns::Mode` 로 적은 변수도 끝 토막 `Mode` 로 찾습니다.
     */
    private _resolveEnum(variable: GlobalVariable, mapEnum: Map<string, EnumDefinition[]>, listProblem: string[]): void {
        const listDefinition = mapEnum.get(getLastSegment(variable.typeName)) ?? [];
        const uniqueSignature = new Set(listDefinition.map((definition) => definition.listEnumerator.join(',')));
        if (listDefinition.length === 0 || uniqueSignature.size !== 1) {
            const reason = listDefinition.length === 0 ? 'type is not in type_map and no enum definition was found' : 'enum is defined differently in several files';
            listProblem.push(`${variable.relativePath}:${variable.lineNumber}: ${variable.name}: ${reason} for ${variable.typeName} - edited as text`);
            variable.valueType = ValueType.String;
            return;
        }
        variable.listEnumerator = listDefinition[0].listEnumerator.slice();
        // 끝 열거자 `Count` 는 개수 표식이라 고를 값이 아니다(리플렉션 파서 `CursorReader::resolveCountEnumerator` 와 같은 규칙)
        if (variable.listEnumerator[variable.listEnumerator.length - 1] === 'Count')
            variable.listEnumerator.pop();
        const lastSegment = getLastSegment(variable.defaultText);
        if (variable.listEnumerator.includes(lastSegment))
            variable.defaultText = lastSegment;
    }
}
