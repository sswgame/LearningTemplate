/**
 * @file CatalogProfile.ts
 * @brief "소스의 무엇이 넘길 수 있는 것인가" 를 적은 프로필을 읽고 기본값으로 채웁니다. 확장 코드는 특정 프로젝트를 모릅니다.
 * @details 프로필은 설정 `launchArgs.catalog` 에 객체로 적거나, 작업 폴더 기준 JSON 파일 경로로 적습니다
 *          (예: `Tools/vscode-extension/Profiles/SwEngine.json`). 프로필이 없으면 카탈로그가 비고, 사용자 인자 · 환경 변수 ·
 *          프리셋 · 실행 · 디버그만 됩니다(어느 CMake 프로젝트에서나).
 *          JSON 키는 snake_case 입니다. 칸의 뜻은 `README.md` "프로필" 절과 `Profiles/SwEngine.json` 이 보여 줍니다.
 *          vscode 를 모르는 순수 모듈입니다.
 */

import * as fs from 'fs';
import * as path from 'path';

import { isSameTypeName, normalizeTypeName } from '../Common/CppText';
import { kExtensionRoot } from '../Common/ExtensionRoot';
import { isPlainObject } from '../Common/JSONFile';

/** @brief 프로필 칸의 정본입니다. 편집기(`$schema`)와 이 모듈의 검사가 같은 파일을 봅니다. */
const kProfileSchema = JSON.parse(fs.readFileSync(path.join(kExtensionRoot, 'Profiles/ProfileSchema.json'), 'utf8'));

/** @brief 값 편집기의 종류입니다. 전역 변수 · 인자가 같이 쓰고, 프로필 `type_map` 의 값이 이 중 하나입니다. */
export enum ValueType {
    Boolean = 'bool',
    Integer = 'int',
    Float = 'float',
    String = 'string',
    Enum = 'enum',
}

const kValueTypeSet = new Set<unknown>(kProfileSchema.properties.global_variable.properties.type_map.additionalProperties.enum);
/** @brief 태그가 없는 매크로(일반 변수)의 기본 표시 이름입니다. 프로필 `macros[].label` 이 덧씁니다. */
const kUntaggedLabel = '일반';
/** @brief 알림 무게입니다. */
const kRuleLevelSet = new Set<unknown>(kProfileSchema.properties.rules.items.properties.level.enum);

/** @brief 기본 타입 표입니다(C++ 흔한 타입). 프로필 `type_map` 이 덧씁니다. */
const kDefaultTypeMap: Record<string, ValueType> = {
    bool: ValueType.Boolean,
    int: ValueType.Integer,
    int32: ValueType.Integer,
    int32_t: ValueType.Integer,
    int64: ValueType.Integer,
    int64_t: ValueType.Integer,
    uint32: ValueType.Integer,
    uint32_t: ValueType.Integer,
    unsigned: ValueType.Integer,
    float: ValueType.Float,
    float32: ValueType.Float,
    double: ValueType.Float,
    float64: ValueType.Float,
    string: ValueType.String,
    'std::string': ValueType.String,
    'const char*': ValueType.String,
};

/** @brief `Profiles/ProfileSchema.json` 이 쓰는 JSON Schema 의 부분입니다. */
interface Schema {
    type?: string;
    properties?: Record<string, Schema>;
    additionalProperties?: boolean | Schema;
    required?: string[];
    items?: Schema;
    enum?: unknown[];
    anyOf?: Schema[];
    minimum?: number;
    minLength?: number;
}

/** @brief 모든 칸이 있는 프로필입니다. */
export type Profile = ReturnType<typeof normalizeProfile>;
export type RuleCondition = NonNullable<Profile['listRule'][number]['when']>;
export type ValueSource = Profile['listValueSource'][number];

/** @brief 글 배열을 읽습니다. 글 하나면 배열 하나로 받습니다. */
function readStringList(value: unknown): string[] {
    if (typeof value === 'string')
        return value === '' ? [] : [value];
    return Array.isArray(value) ? value.filter((item) => typeof item === 'string' && item !== '') : [];
}

/** @brief 0 이상의 정수 칸을 읽습니다. 없거나 틀리면 @p fallback 입니다. */
function readIndex(value: unknown, fallback: number): number {
    return typeof value === 'number' && Number.isInteger(value) && 0 <= value ? value : fallback;
}

/** @brief 글 칸을 읽습니다. */
function readString(value: unknown, fallback: string): string {
    return typeof value === 'string' ? value : fallback;
}

/** @brief 빈 프로필입니다 — 카탈로그 없이 사용자 인자만 씁니다. */
export function makeEmptyProfile(): Profile {
    return normalizeProfile({});
}

/** @brief 값이 스키마 `type` 하나에 맞는지 묻습니다. */
function isSchemaType(value: unknown, typeName: string): boolean {
    if (typeName === 'object')
        return isPlainObject(value);
    if (typeName === 'array')
        return Array.isArray(value);
    if (typeName === 'integer')
        return Number.isInteger(value);
    return typeof value === typeName;
}

/**
 * @brief 값을 스키마(`Profiles/ProfileSchema.json` 이 쓰는 JSON Schema 의 부분)에 견줘 어긋난 곳을 @p listProblem 에 적습니다.
 * @details 다루는 낱말: `type` · `properties` · `additionalProperties` · `required` · `items` · `enum` · `anyOf` · `minimum` · `minLength`.
 *          스키마에 없는 키(오타 · 스키마에 올리지 않은 새 칸)도 문제입니다 — 프로필의 칸을 적는 곳이 스키마 하나가 되게 합니다.
 * @param pathText 문제 글에 적을 자리(`argument.exclusive_groups[0]`)입니다. 뿌리는 빈 글입니다.
 */
function collectSchemaProblems(value: unknown, schema: Schema, pathText: string, listProblem: string[]): void {
    const where = pathText === '' ? 'profile' : pathText;
    if (schema.anyOf !== undefined) {
        const bNoOptionFits = schema.anyOf.every((option) => {
            const listOptionProblem: string[] = [];
            collectSchemaProblems(value, option, pathText, listOptionProblem);
            return listOptionProblem.length > 0;
        });
        if (bNoOptionFits)
            listProblem.push(`${where}: 받는 꼴 가운데 어느 것에도 맞지 않습니다`);
    }
    if (schema.type !== undefined && isSchemaType(value, schema.type) === false) {
        listProblem.push(`${where}: ${schema.type} 여야 합니다`);
        return;
    }
    if (schema.enum !== undefined && schema.enum.includes(value) === false)
        listProblem.push(`${where}: ${schema.enum.join(', ')} 가운데 하나여야 합니다`);
    if (schema.minimum !== undefined && typeof value === 'number' && value < schema.minimum)
        listProblem.push(`${where}: ${schema.minimum} 이상이어야 합니다`);
    if (schema.minLength !== undefined && typeof value === 'string' && value.length < schema.minLength)
        listProblem.push(`${where}: 비어 있으면 안 됩니다`);
    if (Array.isArray(value) && schema.items !== undefined) {
        for (let index = 0; index < value.length; index += 1)
            collectSchemaProblems(value[index], schema.items, `${pathText}[${index}]`, listProblem);
    }
    if (isPlainObject(value) === false)
        return;
    for (const key of schema.required ?? []) {
        if ((key in value) === false)
            listProblem.push(`${where}: "${key}" 칸이 필요합니다`);
    }
    const mapProperty = schema.properties ?? {};
    for (const [key, item] of Object.entries(value)) {
        const itemPath = pathText === '' ? key : `${pathText}.${key}`;
        if (Object.prototype.hasOwnProperty.call(mapProperty, key))
            collectSchemaProblems(item, mapProperty[key], itemPath, listProblem);
        else if (schema.additionalProperties === false)
            listProblem.push(`${itemPath}: 모르는 키입니다`);
        else if (typeof schema.additionalProperties === 'object')
            collectSchemaProblems(item, schema.additionalProperties, itemPath, listProblem);
    }
}

/**
 * @brief 프로필 JSON 을 읽어 모든 칸이 있는 객체로 만듭니다. 틀린 칸은 버립니다.
 * @details 무엇이 틀렸는지는 스키마(`Profiles/ProfileSchema.json`)에 견줘 `listProblem` 에 남깁니다 — 여기서는 틀린 모양을 조용히 건너뛰기만 합니다.
 *          그래서 새 칸을 읽게 하면 스키마에도 올려야 합니다(올리지 않으면 그 칸을 쓴 프로필이 "모르는 키" 로 걸린다).
 */
export function normalizeProfile(raw: unknown) {
    const json = isPlainObject(raw) ? raw : {};
    const listProblem: string[] = [];
    collectSchemaProblems(json, kProfileSchema, '', listProblem);

    const globalJson = isPlainObject(json.global_variable) ? json.global_variable : {};
    const globalIndexJson = isPlainObject(globalJson.argument_index) ? globalJson.argument_index : {};
    const listGlobalMacro = [];
    for (const item of Array.isArray(globalJson.macros) ? globalJson.macros : []) {
        if (typeof item === 'string') {
            listGlobalMacro.push({ name: item, tag: '', label: kUntaggedLabel });
        } else if (isPlainObject(item) && typeof item.name === 'string') {
            const tag = readString(item.tag, '');
            listGlobalMacro.push({ name: item.name, tag, label: readString(item.label, tag === '' ? kUntaggedLabel : tag) });
        }
    }
    const mapType: Record<string, ValueType> = {};
    for (const [typeName, valueType] of Object.entries(kDefaultTypeMap))
        mapType[typeName.replace(/\s+/g, '')] = valueType;
    if (isPlainObject(globalJson.type_map)) {
        for (const [typeName, valueType] of Object.entries(globalJson.type_map)) {
            if (kValueTypeSet.has(valueType))
                mapType[typeName.replace(/\s+/g, '')] = valueType as ValueType;
        }
    }
    const mapDefaultValueMacro: Record<string, { value: string; file: string; key: string }> = {};
    if (isPlainObject(globalJson.default_value_macros)) {
        for (const [macroName, source] of Object.entries(globalJson.default_value_macros)) {
            if (typeof source === 'string')
                mapDefaultValueMacro[macroName] = { value: source, file: '', key: '' };
            else if (isPlainObject(source) && typeof source.file === 'string' && typeof source.key === 'string')
                mapDefaultValueMacro[macroName] = { value: '', file: source.file, key: source.key };
        }
    }

    const argumentJson = isPlainObject(json.argument) ? json.argument : {};
    const argumentIndexJson = isPlainObject(argumentJson.argument_index) ? argumentJson.argument_index : {};
    const listExclusiveGroup = [];
    for (const item of Array.isArray(argumentJson.exclusive_groups) ? argumentJson.exclusive_groups : []) {
        if (isPlainObject(item) === false || typeof item.id !== 'string' || item.id === '')
            continue;
        listExclusiveGroup.push({
            id: item.id,
            label: readString(item.label, item.id),
            listArgumentName: readStringList(item.arguments),
            tableMacro: readString(item.table_macro, ''),
            file: readString(item.file, ''),
            rowsKey: readString(item.rows_key, ''),
            nameKey: readString(item.name_key, 'name'),
            labelKey: readString(item.label_key, ''),
            spellingsKey: readString(item.spellings_key, 'spellings'),
            defaultKey: readString(item.default_key, ''),
        });
    }

    const commandLineJson = isPlainObject(json.command_line) ? json.command_line : {};
    const moduleJson = isPlainObject(json.module) ? json.module : {};
    const listVariantFolder = [];
    for (const item of Array.isArray(moduleJson.variant_folders) ? moduleJson.variant_folders : []) {
        if (isPlainObject(item) && typeof item.folder === 'string' && typeof item.cache_variable === 'string')
            listVariantFolder.push({ folder: item.folder, cacheVariable: item.cache_variable, label: readString(item.label, item.folder) });
    }

    const listRule = [];
    for (const item of Array.isArray(json.rules) ? json.rules : []) {
        if (isPlainObject(item) === false || kRuleLevelSet.has(item.level) === false || typeof item.message !== 'string')
            continue;
        const whenJson = isPlainObject(item.when) ? item.when : null;
        const matchJson = isPlainObject(item.match) ? item.match : {};
        listRule.push({
            when: whenJson === null ? null : { cacheVariable: readString(whenJson.cache_variable, ''), bTrue: whenJson.is_true !== false, equals: typeof whenJson.equals === 'string' ? whenJson.equals : null },
            match: { tag: readString(matchJson.tag, ''), module: readString(matchJson.module, '') },
            unlessArgument: readString(item.unless_argument, ''),
            level: item.level as string,
            message: item.message,
        });
    }

    const listStatus = [];
    for (const item of Array.isArray(json.status) ? json.status : []) {
        if (isPlainObject(item) && typeof item.cache_variable === 'string')
            listStatus.push({ cacheVariable: item.cache_variable, label: readString(item.label, ''), whenTrue: readString(item.when_true, ''), whenFalse: readString(item.when_false, '') });
    }

    const listValueSource = [];
    for (const [sourceIndex, item] of (Array.isArray(json.value_sources) ? json.value_sources : []).entries()) {
        const listFile = [];
        for (const fileItem of isPlainObject(item) && Array.isArray(item.files) ? item.files : []) {
            if (isPlainObject(fileItem) && typeof fileItem.glob === 'string' && fileItem.glob !== '')
                listFile.push({ glob: fileItem.glob, stripPrefix: readString(fileItem.strip_prefix, ''), prefix: readString(fileItem.prefix, '') });
        }
        const listGlobalVariable = isPlainObject(item) ? readStringList(item.global_variables) : [];
        const listArgument = isPlainObject(item) ? readStringList(item.arguments) : [];
        if (listFile.length === 0)
            continue;
        if (listGlobalVariable.length === 0 && listArgument.length === 0) {
            // 두 칸 가운데 하나는 있어야 한다는 것은 스키마의 칸 하나로 적을 수 없어 여기서 알린다.
            listProblem.push(`value_sources[${sourceIndex}]: "global_variables" 나 "arguments" 가 필요합니다`);
            continue;
        }
        listValueSource.push({ label: readString(item.label, ''), listGlobalVariable, listArgument, separator: readString(item.separator, ''), listFile });
    }

    const listPreset = [];
    for (const item of Array.isArray(json.presets) ? json.presets : []) {
        if (isPlainObject(item) === false || typeof item.name !== 'string' || item.name.trim() === '' || Array.isArray(item.arguments) === false)
            continue;
        const listEnvironment = [];
        for (const environmentItem of Array.isArray(item.environment) ? item.environment : []) {
            if (isPlainObject(environmentItem) && typeof environmentItem.name === 'string')
                listEnvironment.push({ name: environmentItem.name, value: readString(environmentItem.value, '') });
        }
        listPreset.push({ name: item.name.trim(), description: readString(item.description, ''), listArgument: readStringList(item.arguments), listEnvironment });
    }

    return {
        name: readString(json.name, ''),
        globalVariable: {
            listFileGlob: readStringList(globalJson.files),
            listMacro: listGlobalMacro,
            index: {
                type: readIndex(globalIndexJson.type, 0),
                name: readIndex(globalIndexJson.name, 1),
                defaultValue: readIndex(globalIndexJson.default_value, 2),
                description: readIndex(globalIndexJson.description, 3),
            },
            namePrefix: readString(globalJson.name_prefix, ''),
            mapType,
            mapDefaultValueMacro,
        },
        argument: {
            listFileGlob: readStringList(argumentJson.files),
            macroName: readString(argumentJson.macro, ''),
            index: {
                name: readIndex(argumentIndexJson.name, 0),
                defaultValue: readIndex(argumentIndexJson.default_value, 1),
                spellingStart: readIndex(argumentIndexJson.spelling_start, 2),
            },
            maxCommentLine: readIndex(argumentJson.max_comment_lines, 3),
            // 견본 값이 이 형식을 만드는 식(`형식{}` · `형식::만들기( … )`)이면 글 인자다(`CommandLineDiskPath{}` · `CommandLineDiskPath::makeOutput( "Cooked" )`).
            listStringType: readStringList(argumentJson.string_types).map(normalizeTypeName),
            listExclusiveGroup,
        },
        commandLine: {
            prefix: readString(commandLineJson.prefix, '-'),
            separator: readString(commandLineJson.separator, '='),
        },
        module: {
            root: readString(moduleJson.root, '').replace(/\/+$/, ''),
            mapLabel: (isPlainObject(moduleJson.labels) ? { ...moduleJson.labels } : {}) as Record<string, string>,
            listVariantFolder,
        },
        listRule,
        listStatus,
        // 값을 파일에서 고르는 항목: `[{ label, listGlobalVariable, listArgument, separator, listFile: [{ glob, stripPrefix, prefix }] }]`(`ValueSource`).
        listValueSource,
        // 저장소와 함께 가는 공유 프리셋(읽기 전용): `[{ name, description, listArgument, listEnvironment }]`.
        listPreset,
        listProblem,
    };
}

/**
 * @brief 설정값(객체 · 파일 경로 · 없음)에서 프로필을 읽습니다.
 * @return `{ profile, sourceText, problem }` — `sourceText` 는 화면에 보일 출처, `problem` 은 읽지 못한 이유입니다.
 */
export function loadProfile(settingValue: unknown, workspaceRoot: string): { profile: Profile; sourceText: string; problem: string } {
    if (settingValue === undefined || settingValue === null || settingValue === '')
        return { profile: makeEmptyProfile(), sourceText: '', problem: '' };
    if (isPlainObject(settingValue))
        return { profile: normalizeProfile(settingValue), sourceText: '설정', problem: '' };
    if (typeof settingValue !== 'string')
        return { profile: makeEmptyProfile(), sourceText: '', problem: 'launchArgs.catalog 는 객체나 JSON 파일 경로여야 합니다' };
    const profilePath = path.isAbsolute(settingValue) ? settingValue : path.join(workspaceRoot, settingValue);
    try {
        return { profile: normalizeProfile(JSON.parse(fs.readFileSync(profilePath, 'utf8'))), sourceText: settingValue, problem: '' };
    } catch (error) {
        return { profile: makeEmptyProfile(), sourceText: settingValue, problem: `프로필 ${settingValue} 을(를) 읽지 못했습니다: ${error.message}` };
    }
}

/**
 * @brief 소스에 적힌 타입의 값 종류를 프로필 `type_map` 에서 찾습니다.
 * @details 같은 글이 없으면 앞 이름공간을 떼고 적은 이름으로 찾습니다(`isSameTypeName`). 그렇게 맞는 타입들의 종류가 갈리면 고르지 않습니다.
 * @return 값 종류, 표에 없으면 null 입니다(부르는 쪽이 `enum class` 정의를 찾는다).
 */
export function findValueType(mapType: Record<string, ValueType>, typeName: string): ValueType | null {
    if (Object.prototype.hasOwnProperty.call(mapType, typeName))
        return mapType[typeName];
    const uniqueType = new Set<ValueType>();
    for (const [declaredName, valueType] of Object.entries(mapType)) {
        if (isSameTypeName(typeName, declaredName))
            uniqueType.add(valueType);
    }
    return uniqueType.size === 1 ? Array.from(uniqueType)[0] : null;
}

/** @brief 프로필이 카탈로그를 만들 것이 있는지 묻습니다. */
export function hasCatalogSource(profile: Profile): boolean {
    const bGlobal = profile.globalVariable.listFileGlob.length > 0 && profile.globalVariable.listMacro.length > 0;
    const bArgument = profile.argument.listFileGlob.length > 0 && profile.argument.macroName !== '';
    return bGlobal || bArgument;
}

/** @brief 프로필이 읽는 CMake 캐시 변수 이름 전부입니다(빌드 문맥이 이것만 읽어 온다). */
export function collectCacheVariableNames(profile: Profile): string[] {
    const uniqueName = new Set<string>();
    for (const variant of profile.module.listVariantFolder)
        uniqueName.add(variant.cacheVariable);
    for (const rule of profile.listRule) {
        if (rule.when !== null && rule.when.cacheVariable !== '')
            uniqueName.add(rule.when.cacheVariable);
    }
    for (const status of profile.listStatus)
        uniqueName.add(status.cacheVariable);
    return Array.from(uniqueName).sort();
}
