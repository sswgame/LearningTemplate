'use strict';

/**
 * @file CatalogProfile.js
 * @brief "소스의 무엇이 넘길 수 있는 것인가" 를 적은 프로필을 읽고 기본값으로 채웁니다. 확장 코드는 특정 프로젝트를 모릅니다.
 * @details 프로필은 설정 `launchArgs.catalog` 에 객체로 적거나, 작업 폴더 기준 JSON 파일 경로로 적습니다
 *          (예: `Tools/vscode-extension/Profiles/SwEngine.json`). 프로필이 없으면 카탈로그가 비고, 사용자 인자 · 환경 변수 ·
 *          프리셋 · 실행 · 디버그만 됩니다(어느 CMake 프로젝트에서나).
 *          JSON 키는 snake_case 입니다. 칸의 뜻은 `README.md` "프로필" 절과 `Profiles/SwEngine.json` 이 보여 줍니다.
 *          vscode 를 모르는 순수 모듈입니다.
 */

const fs = require('fs');
const path = require('path');

const CppTextUtil = require('../Common/CppTextUtil');
/** @brief 프로필 칸의 정본입니다. 편집기(`$schema`)와 이 모듈의 검사가 같은 파일을 봅니다. */
const kProfileSchema = JSON.parse(fs.readFileSync(path.join(__dirname, '../../../Profiles/ProfileSchema.json'), 'utf8'));

/** @brief 값 종류 이름입니다. 프로필 `type_map` 의 값이 이 중 하나입니다. */
const kValueTypeSet = new Set(kProfileSchema.properties.global_variable.properties.type_map.additionalProperties.enum);
/** @brief 태그가 없는 매크로(일반 변수)의 기본 표시 이름입니다. 프로필 `macros[].label` 이 덧씁니다. */
const kUntaggedLabel = '일반';
/** @brief 알림 무게입니다. */
const kRuleLevelSet = new Set(kProfileSchema.properties.rules.items.properties.level.enum);

/** @brief 기본 타입 표입니다(C++ 흔한 타입). 프로필 `type_map` 이 덧씁니다. */
const kDefaultTypeMap = Object.freeze({
    bool: 'bool',
    int: 'int',
    int32: 'int',
    int32_t: 'int',
    int64: 'int',
    int64_t: 'int',
    uint32: 'int',
    uint32_t: 'int',
    unsigned: 'int',
    float: 'float',
    float32: 'float',
    double: 'float',
    float64: 'float',
    string: 'string',
    'std::string': 'string',
    'const char*': 'string',
});

/** @brief 객체인지(배열 · null 제외) 묻습니다. */
function isPlainObjectInternal(value) {
    return value !== null && typeof value === 'object' && Array.isArray(value) === false;
}

/** @brief 글 배열을 읽습니다. 글 하나면 배열 하나로 받습니다. */
function readStringListInternal(value) {
    if (typeof value === 'string')
        return value === '' ? [] : [value];
    if (Array.isArray(value) === false)
        return [];
    return value.filter((item) => typeof item === 'string' && item !== '');
}

/** @brief 0 이상의 정수 칸을 읽습니다. 없거나 틀리면 @p fallback 입니다. */
function readIndexInternal(value, fallback) {
    return Number.isInteger(value) && 0 <= value ? value : fallback;
}

/** @brief 글 칸을 읽습니다. */
function readStringInternal(value, fallback) {
    return typeof value === 'string' ? value : fallback;
}

/** @brief 빈 프로필입니다 — 카탈로그 없이 사용자 인자만 씁니다. */
function makeEmptyProfile() {
    return normalizeProfile({});
}

/** @brief 값이 스키마 `type` 하나에 맞는지 묻습니다. */
function isSchemaTypeInternal(value, typeName) {
    if (typeName === 'object')
        return isPlainObjectInternal(value);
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
function collectSchemaProblemsInternal(value, schema, pathText, listProblem) {
    const where = pathText === '' ? 'profile' : pathText;
    if (Array.isArray(schema.anyOf)) {
        const bNoOptionFits = schema.anyOf.every((option) => {
            const listOptionProblem = [];
            collectSchemaProblemsInternal(value, option, pathText, listOptionProblem);
            return listOptionProblem.length > 0;
        });
        if (bNoOptionFits)
            listProblem.push(`${where}: does not match any allowed form`);
    }
    if (schema.type !== undefined && isSchemaTypeInternal(value, schema.type) === false) {
        listProblem.push(`${where}: must be ${schema.type === 'object' || schema.type === 'array' || schema.type === 'integer' ? 'an' : 'a'} ${schema.type}`);
        return;
    }
    if (Array.isArray(schema.enum) && schema.enum.includes(value) === false)
        listProblem.push(`${where}: must be one of ${schema.enum.join(', ')}`);
    if (typeof schema.minimum === 'number' && typeof value === 'number' && value < schema.minimum)
        listProblem.push(`${where}: must be at least ${schema.minimum}`);
    if (typeof schema.minLength === 'number' && typeof value === 'string' && value.length < schema.minLength)
        listProblem.push(`${where}: must not be empty`);
    if (Array.isArray(value) && schema.items !== undefined) {
        for (let index = 0; index < value.length; index += 1)
            collectSchemaProblemsInternal(value[index], schema.items, `${pathText}[${index}]`, listProblem);
    }
    if (isPlainObjectInternal(value) === false)
        return;
    for (const key of Array.isArray(schema.required) ? schema.required : []) {
        if ((key in value) === false)
            listProblem.push(`${where}: "${key}" is required`);
    }
    const mapProperty = isPlainObjectInternal(schema.properties) ? schema.properties : {};
    for (const [key, item] of Object.entries(value)) {
        const itemPath = pathText === '' ? key : `${pathText}.${key}`;
        if (Object.prototype.hasOwnProperty.call(mapProperty, key))
            collectSchemaProblemsInternal(item, mapProperty[key], itemPath, listProblem);
        else if (schema.additionalProperties === false)
            listProblem.push(`${itemPath}: unknown key`);
        else if (isPlainObjectInternal(schema.additionalProperties))
            collectSchemaProblemsInternal(item, schema.additionalProperties, itemPath, listProblem);
    }
}

/**
 * @brief 프로필 JSON 을 읽어 모든 칸이 있는 객체로 만듭니다. 틀린 칸은 버립니다.
 * @details 무엇이 틀렸는지는 스키마(`Profiles/ProfileSchema.json`)에 견줘 `listProblem` 에 남깁니다 — 여기서는 틀린 모양을 조용히 건너뛰기만 합니다.
 *          그래서 새 칸을 읽게 하면 스키마에도 올려야 합니다(올리지 않으면 그 칸을 쓴 프로필이 "unknown key" 로 걸린다).
 */
function normalizeProfile(raw) {
    const json = isPlainObjectInternal(raw) ? raw : {};
    const listProblem = [];
    collectSchemaProblemsInternal(json, kProfileSchema, '', listProblem);

    const globalJson = isPlainObjectInternal(json.global_variable) ? json.global_variable : {};
    const globalIndexJson = isPlainObjectInternal(globalJson.argument_index) ? globalJson.argument_index : {};
    const listGlobalMacro = [];
    for (const item of Array.isArray(globalJson.macros) ? globalJson.macros : []) {
        if (typeof item === 'string') {
            listGlobalMacro.push({ name: item, tag: '', label: kUntaggedLabel });
        } else if (isPlainObjectInternal(item) && typeof item.name === 'string') {
            const tag = readStringInternal(item.tag, '');
            listGlobalMacro.push({ name: item.name, tag, label: readStringInternal(item.label, tag === '' ? kUntaggedLabel : tag) });
        }
    }
    const mapType = {};
    for (const [typeName, valueType] of Object.entries(kDefaultTypeMap))
        mapType[typeName.replace(/\s+/g, '')] = valueType;
    if (isPlainObjectInternal(globalJson.type_map)) {
        for (const [typeName, valueType] of Object.entries(globalJson.type_map)) {
            if (kValueTypeSet.has(valueType))
                mapType[typeName.replace(/\s+/g, '')] = valueType;
        }
    }
    const mapDefaultValueMacro = {};
    if (isPlainObjectInternal(globalJson.default_value_macros)) {
        for (const [macroName, source] of Object.entries(globalJson.default_value_macros)) {
            if (typeof source === 'string')
                mapDefaultValueMacro[macroName] = { value: source, file: '', key: '' };
            else if (isPlainObjectInternal(source) && typeof source.file === 'string' && typeof source.key === 'string')
                mapDefaultValueMacro[macroName] = { value: '', file: source.file, key: source.key };
        }
    }

    const argumentJson = isPlainObjectInternal(json.argument) ? json.argument : {};
    const argumentIndexJson = isPlainObjectInternal(argumentJson.argument_index) ? argumentJson.argument_index : {};
    const listExclusiveGroup = [];
    for (const item of Array.isArray(argumentJson.exclusive_groups) ? argumentJson.exclusive_groups : []) {
        if (isPlainObjectInternal(item) === false || typeof item.id !== 'string' || item.id === '')
            continue;
        listExclusiveGroup.push({
            id: item.id,
            label: readStringInternal(item.label, item.id),
            listArgumentName: readStringListInternal(item.arguments),
            tableMacro: readStringInternal(item.table_macro, ''),
            file: readStringInternal(item.file, ''),
            rowsKey: readStringInternal(item.rows_key, ''),
            nameKey: readStringInternal(item.name_key, 'name'),
            labelKey: readStringInternal(item.label_key, ''),
            spellingsKey: readStringInternal(item.spellings_key, 'spellings'),
            defaultKey: readStringInternal(item.default_key, ''),
        });
    }

    const commandLineJson = isPlainObjectInternal(json.command_line) ? json.command_line : {};
    const moduleJson = isPlainObjectInternal(json.module) ? json.module : {};
    const listVariantFolder = [];
    for (const item of Array.isArray(moduleJson.variant_folders) ? moduleJson.variant_folders : []) {
        if (isPlainObjectInternal(item) && typeof item.folder === 'string' && typeof item.cache_variable === 'string')
            listVariantFolder.push({ folder: item.folder, cacheVariable: item.cache_variable, label: readStringInternal(item.label, item.folder) });
    }

    const listRule = [];
    for (const item of Array.isArray(json.rules) ? json.rules : []) {
        if (isPlainObjectInternal(item) === false || kRuleLevelSet.has(item.level) === false || typeof item.message !== 'string')
            continue;
        const whenJson = isPlainObjectInternal(item.when) ? item.when : null;
        const matchJson = isPlainObjectInternal(item.match) ? item.match : {};
        listRule.push({
            when: whenJson === null ? null : { cacheVariable: readStringInternal(whenJson.cache_variable, ''), bTrue: whenJson.is_true !== false, equals: typeof whenJson.equals === 'string' ? whenJson.equals : null },
            match: { tag: readStringInternal(matchJson.tag, ''), module: readStringInternal(matchJson.module, '') },
            unlessArgument: readStringInternal(item.unless_argument, ''),
            level: item.level,
            message: item.message,
        });
    }

    const listStatus = [];
    for (const item of Array.isArray(json.status) ? json.status : []) {
        if (isPlainObjectInternal(item) && typeof item.cache_variable === 'string')
            listStatus.push({ cacheVariable: item.cache_variable, label: readStringInternal(item.label, ''), whenTrue: readStringInternal(item.when_true, ''), whenFalse: readStringInternal(item.when_false, '') });
    }

    const listValueSource = [];
    for (const [sourceIndex, item] of (Array.isArray(json.value_sources) ? json.value_sources : []).entries()) {
        const listFile = [];
        for (const fileItem of isPlainObjectInternal(item) && Array.isArray(item.files) ? item.files : []) {
            if (isPlainObjectInternal(fileItem) && typeof fileItem.glob === 'string' && fileItem.glob !== '')
                listFile.push({ glob: fileItem.glob, stripPrefix: readStringInternal(fileItem.strip_prefix, ''), prefix: readStringInternal(fileItem.prefix, '') });
        }
        const listGlobalVariable = isPlainObjectInternal(item) ? readStringListInternal(item.global_variables) : [];
        const listArgument = isPlainObjectInternal(item) ? readStringListInternal(item.arguments) : [];
        if (listFile.length === 0)
            continue;
        if (listGlobalVariable.length === 0 && listArgument.length === 0) {
            // 두 칸 가운데 하나는 있어야 한다는 것은 스키마의 칸 하나로 적을 수 없어 여기서 알린다.
            listProblem.push(`value_sources[${sourceIndex}]: needs "global_variables" or "arguments"`);
            continue;
        }
        listValueSource.push({ label: readStringInternal(item.label, ''), listGlobalVariable, listArgument, separator: readStringInternal(item.separator, ''), listFile });
    }

    const listPreset = [];
    for (const item of Array.isArray(json.presets) ? json.presets : []) {
        if (isPlainObjectInternal(item) === false || typeof item.name !== 'string' || item.name.trim() === '' || Array.isArray(item.arguments) === false)
            continue;
        const listEnvironment = [];
        for (const environmentItem of Array.isArray(item.environment) ? item.environment : []) {
            if (isPlainObjectInternal(environmentItem) && typeof environmentItem.name === 'string')
                listEnvironment.push({ name: environmentItem.name, value: readStringInternal(environmentItem.value, '') });
        }
        listPreset.push({ name: item.name.trim(), description: readStringInternal(item.description, ''), listArgument: readStringListInternal(item.arguments), listEnvironment });
    }

    return {
        name: readStringInternal(json.name, ''),
        globalVariable: {
            listFileGlob: readStringListInternal(globalJson.files),
            listMacro: listGlobalMacro,
            index: {
                type: readIndexInternal(globalIndexJson.type, 0),
                name: readIndexInternal(globalIndexJson.name, 1),
                defaultValue: readIndexInternal(globalIndexJson.default_value, 2),
                description: readIndexInternal(globalIndexJson.description, 3),
            },
            namePrefix: readStringInternal(globalJson.name_prefix, ''),
            mapType,
            mapDefaultValueMacro,
        },
        argument: {
            listFileGlob: readStringListInternal(argumentJson.files),
            macroName: readStringInternal(argumentJson.macro, ''),
            index: {
                name: readIndexInternal(argumentIndexJson.name, 0),
                defaultValue: readIndexInternal(argumentIndexJson.default_value, 1),
                spellingStart: readIndexInternal(argumentIndexJson.spelling_start, 2),
            },
            maxCommentLine: readIndexInternal(argumentJson.max_comment_lines, 3),
            // 견본 값이 이 형식을 만드는 식(`형식{}` · `형식::만들기( … )`)이면 글 인자다(`CommandLineDiskPath{}` · `CommandLineDiskPath::makeOutput( "Cooked" )`).
            listStringType: readStringListInternal(argumentJson.string_types).map(CppTextUtil.normalizeTypeName),
            listExclusiveGroup,
        },
        commandLine: {
            prefix: readStringInternal(commandLineJson.prefix, '-'),
            separator: readStringInternal(commandLineJson.separator, '='),
        },
        module: {
            root: readStringInternal(moduleJson.root, '').replace(/\/+$/, ''),
            mapLabel: isPlainObjectInternal(moduleJson.labels) ? { ...moduleJson.labels } : {},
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
function loadProfile(settingValue, workspaceRoot) {
    if (settingValue === undefined || settingValue === null || settingValue === '')
        return { profile: makeEmptyProfile(), sourceText: '', problem: '' };
    if (isPlainObjectInternal(settingValue))
        return { profile: normalizeProfile(settingValue), sourceText: 'settings', problem: '' };
    if (typeof settingValue !== 'string')
        return { profile: makeEmptyProfile(), sourceText: '', problem: 'launchArgs.catalog must be an object or a JSON file path' };
    const profilePath = path.isAbsolute(settingValue) ? settingValue : path.join(workspaceRoot, settingValue);
    try {
        return { profile: normalizeProfile(JSON.parse(fs.readFileSync(profilePath, 'utf8'))), sourceText: settingValue, problem: '' };
    } catch (error) {
        return { profile: makeEmptyProfile(), sourceText: settingValue, problem: `cannot read profile ${settingValue}: ${error.message}` };
    }
}

/**
 * @brief 소스에 적힌 타입의 값 종류를 프로필 `type_map` 에서 찾습니다.
 * @details 같은 글이 없으면 앞 이름공간을 떼고 적은 이름으로 찾습니다(`CppTextUtil.isSameTypeName`). 그렇게 맞는 타입들의 종류가 갈리면 고르지 않습니다.
 * @return 값 종류, 표에 없으면 null 입니다(부르는 쪽이 `enum class` 정의를 찾는다).
 */
function findValueType(mapType, typeName) {
    if (Object.prototype.hasOwnProperty.call(mapType, typeName))
        return mapType[typeName];
    const uniqueType = new Set();
    for (const [declaredName, valueType] of Object.entries(mapType)) {
        if (CppTextUtil.isSameTypeName(typeName, declaredName))
            uniqueType.add(valueType);
    }
    return uniqueType.size === 1 ? Array.from(uniqueType)[0] : null;
}

/** @brief 프로필이 카탈로그를 만들 것이 있는지 묻습니다. */
function hasCatalogSource(profile) {
    const bGlobal = profile.globalVariable.listFileGlob.length > 0 && profile.globalVariable.listMacro.length > 0;
    const bArgument = profile.argument.listFileGlob.length > 0 && profile.argument.macroName !== '';
    return bGlobal || bArgument;
}

/** @brief 프로필이 읽는 CMake 캐시 변수 이름 전부입니다(빌드 문맥이 이것만 읽어 온다). */
function collectCacheVariableNames(profile) {
    const uniqueName = new Set();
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

module.exports = {
    makeEmptyProfile,
    normalizeProfile,
    loadProfile,
    findValueType,
    hasCatalogSource,
    collectCacheVariableNames,
};
