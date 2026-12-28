'use strict';

/**
 * @file MaterialDefine.js
 * @brief `.material` 의 상속을 펼치고, 그 머티리얼이 셰이더에 켜는 define 과 그것을 정한 칸을 냅니다.
 * @details 정본은 C++ 입니다: 상속은 `MaterialXML::makeInheritanceSchema`, define 은 `Material::computeShaderDefines`. 여기 옮긴 표와 글은 테스트가 C++ 원문과 대조합니다.
 *          App 이 쓰는 컴파일 계획(`-shader-plan`)은 지은 App 이 있어야 하고 어느 파일의 칸이 정했는지 들지 않아 쓰지 않습니다.
 */

const NameType = Object.freeze({ Macro: 'macro', StaticSwitch: 'static switch', MultiCompile: 'multi compile', Property: 'property' });

/** @brief `.material` 이 적지 않은 칸의 엔진 기본값입니다(`MaterialPermutationDef` · `MaterialDef` 의 초기값). `surfaceModel` 은 필수 칸이라 없습니다. */
const kMapFieldDefault = Object.freeze({ quality: 'High', shaderlod: '300', usage: 'StaticMesh', alphamode: 'Opaque', twosidedlighting: 'false' });
/** @brief `MaterialQualityLevel` 의 차례입니다. 번호가 `MATERIAL_QUALITY` 의 값입니다. */
const kQualityLevels = Object.freeze(['Low', 'Medium', 'High', 'Epic']);
const kForwardOnlySurfaceModels = Object.freeze(['Toon', 'Hair', 'CustomLit']);
/** @brief 텍스처 종류의 이름과 별칭(`MaterialPacking::stringToType`)입니다. */
const kTextureTypes = Object.freeze(['Texture2D', 'TextureCube', 'Texture3D', 'Texture2DArray', 'Cubemap', 'Volume']);
/** @brief `shaderKeyword` 를 켜는 종류의 이름과 별칭입니다. */
const kKeywordTypes = Object.freeze(['Keyword', 'Bool', 'StaticSwitch', 'Toggle']);
const kMaxTextureCount = 16;

const kDefine = Object.freeze({
    SurfaceModelPrefix: 'MATERIAL_SURFACE_MODEL_',
    ForwardOnly: 'MATERIAL_FORWARD_ONLY',
    Quality: 'MATERIAL_QUALITY',
    QualityPrefix: 'MATERIAL_QUALITY_',
    ShaderLOD: 'SHADER_LOD',
    UsagePrefix: 'MATERIAL_USAGE_',
    TextureCount: 'MATERIAL_TEXTURE_COUNT',
    AlphaCutoff: 'MATERIAL_ALPHA_CUTOFF',
    TwoSided: 'MATERIAL_TWO_SIDED',
});

/** @brief 칸 하나의 값과 적은 자리 `{ value, path, line }` 를 이름으로 든 표를 자식의 것으로 덮습니다. */
function overlayAttributesInternal(targetMap, element, filePath) {
    for (const [name, { value, line }] of element.attributeMap) {
        if (!['_op', '_before', '_after'].includes(name))
            targetMap.set(name, { value, path: filePath, line });
    }
}

/**
 * @brief 열쇠가 있는 목록에 자식의 줄을 얹습니다. `_op="Remove"` 는 지우고 `_op="Replace"` 는 부모의 줄을 버리고 새로 씁니다.
 * @param itemMap 열쇠 → `{ attributeMap, optionList }` 입니다.
 */
function overlayItemsInternal(itemMap, list, readKey, filePath, problems) {
    for (const item of list === undefined ? [] : list.children) {
        const key = readKey(item);
        const operation = item.attributeMap.get('_op');
        if (operation !== undefined && operation.value === 'Remove') {
            if (!itemMap.delete(key))
                problems.push(`${filePath}:${item.line}: 지울 '${key}' 가 부모에 없다`);
            continue;
        }
        const inherited = operation !== undefined && operation.value === 'Replace' ? undefined : itemMap.get(key);
        const merged = inherited === undefined ? { attributeMap: new Map(), optionList: [] } : { attributeMap: new Map(inherited.attributeMap), optionList: inherited.optionList };
        merged.attributeMap.set('', { value: key, path: filePath, line: item.line });
        overlayAttributesInternal(merged.attributeMap, item, filePath);
        const options = item.children.find(({ name }) => name === '_choices');
        if (options !== undefined)
            merged.optionList = options.children.map((option) => ({ value: option.text, path: filePath, line: option.line }));
        itemMap.set(key, merged);
    }
}

/**
 * @brief 상속 사슬을 펼칩니다.
 * @param layers 자기부터 맨 위 부모까지 `[{ path, root }]` 입니다(`root` 는 `parseXML` 의 결과).
 * @return `{ fieldMap, propertyMap, alwaysMap, switchMap, multiCompileMap }`
 */
function resolveMaterial(layers, problems) {
    const resolved = { fieldMap: new Map(), propertyMap: new Map(), alwaysMap: new Map(), switchMap: new Map(), multiCompileMap: new Map() };
    const readName = (item) => (item.attributeMap.get('name') || { value: '' }).value;
    for (const { path: filePath, root } of [...layers].reverse()) {
        const findChild = (parent, name) => (parent === undefined ? undefined : parent.children.find((child) => child.name === name));
        const permutations = findChild(root, '_permutations');
        overlayAttributesInternal(resolved.fieldMap, root, filePath);
        if (permutations !== undefined)
            overlayAttributesInternal(resolved.fieldMap, permutations, filePath);
        overlayItemsInternal(resolved.propertyMap, findChild(root, '_properties'), readName, filePath, problems);
        overlayItemsInternal(resolved.alwaysMap, findChild(permutations, '_alwaysdefines'), (item) => item.text, filePath, problems);
        overlayItemsInternal(resolved.switchMap, findChild(permutations, '_staticswitches'), readName, filePath, problems);
        overlayItemsInternal(resolved.multiCompileMap, findChild(permutations, '_multicompiles'), readName, filePath, problems);
    }
    return resolved;
}

/** @brief C++ `StringUtil::tryParseBool` 이 참으로 읽는 글입니다. */
function parseBoolInternal(text) {
    return /^\s*(?:1|true|yes|on)\s*$/i.test(text);
}

/**
 * @brief 펼친 머티리얼(`resolveMaterial`)이 켜는 define 과, 선언했지만 꺼진 define 입니다.
 * @return `[{ type, name, define, bOn, bRuntime, field, source }]` — `define` 은 셰이더에 가는 글(`NAME` · `NAME=값`), `field` 는 정한 칸, `source` 는 그 값을 정한 자리(엔진 기본값이면 null),
 *         `bRuntime` 은 켬 · 끔을 모두 쿠킹하는 스위치(`bShaderFeature="0"`)입니다. 스위치 · 멀티 컴파일 · 프로퍼티는 그 이름의 줄도 따로 냅니다.
 * @details 값을 정한 자리는 그 define 에 쓰인 칸 가운데 자식에 가장 가까운 것입니다(부모의 스위치를 자식이 켜면 자식의 줄).
 */
function computeDefines({ fieldMap, propertyMap, alwaysMap, switchMap, multiCompileMap }, layers) {
    const entryList = [];
    const depthMap = new Map(layers.map((layer, depth) => [layer.path, depth]));
    const findNearest = (sourceList) => sourceList.filter((source) => source !== undefined)
        .reduce((nearest, source) => (nearest === null || depthMap.get(source.path) < depthMap.get(nearest.path) ? source : nearest), null);
    const add = (type, name, define, bOn, field, sourceList, bRuntime = false) => {
        if (name !== '')
            entryList.push({ type, name, define, bOn, bRuntime, field, source: findNearest(sourceList) });
    };
    const addMacro = (define, bOn, field, sourceList, bRuntime = false) => add(NameType.Macro, define.split('=')[0].trim(), define, bOn, field, sourceList, bRuntime);
    const readField = (name) => fieldMap.get(name) || { value: kMapFieldDefault[name] };
    const addField = (define, field) => addMacro(define, true, field, [fieldMap.get(field.toLowerCase())]);
    const readValue = (item, name) => (item.attributeMap.get(name) || { value: '' }).value;

    for (const [define, item] of alwaysMap)
        addMacro(define, true, '_alwaysDefines', [item.attributeMap.get('')]);

    const surfaceModel = fieldMap.get('surfacemodel');
    if (surfaceModel !== undefined) {
        addField(kDefine.SurfaceModelPrefix + surfaceModel.value.toUpperCase(), 'surfaceModel');
        if (kForwardOnlySurfaceModels.includes(surfaceModel.value))
            addField(kDefine.ForwardOnly, 'surfaceModel');
    }
    const quality = readField('quality').value;
    addField(`${kDefine.Quality}=${kQualityLevels.indexOf(quality)}`, 'quality');
    addField(kDefine.QualityPrefix + quality.toUpperCase(), 'quality');
    addField(`${kDefine.ShaderLOD}=${readField('shaderlod').value}`, 'shaderLOD');
    for (const usage of readField('usage').value.split(/[|,]/).map((name) => name.trim()).filter((name) => name !== '' && name !== 'None'))
        addField(kDefine.UsagePrefix + usage.replace(/([a-z0-9])([A-Z])/g, '$1_$2').toUpperCase(), 'usage');

    const textures = Array.from(propertyMap.values()).filter((item) => kTextureTypes.includes(readValue(item, 'type')));
    addMacro(`${kDefine.TextureCount}=${Math.min(textures.length, kMaxTextureCount)}`, true, '_properties (texture count)', textures.map((item) => item.attributeMap.get('type')));
    if (readField('alphamode').value === 'Mask')
        addField(kDefine.AlphaCutoff, 'alphaMode');
    if (parseBoolInternal(readField('twosidedlighting').value))
        addField(kDefine.TwoSided, 'twoSidedLighting');

    for (const [name, item] of switchMap) {
        const bEnabled = parseBoolInternal(readValue(item, 'benabled'));
        const bRuntime = item.attributeMap.has('bshaderfeature') && !parseBoolInternal(readValue(item, 'bshaderfeature'));
        const field = `_staticSwitches ${name}`;
        const sourceList = (keywordName) => [item.attributeMap.get(keywordName), item.attributeMap.get('benabled')];
        const [keyword, keywordOff] = [readValue(item, 'keyword'), readValue(item, 'keywordoff')];
        addMacro(keyword, bEnabled, field, sourceList('keyword'), bRuntime);
        addMacro(keywordOff, !bEnabled, field, sourceList('keywordoff'), bRuntime);
        add(NameType.StaticSwitch, name, bEnabled ? keyword : keywordOff, bEnabled, field, bEnabled ? sourceList('keyword') : sourceList('keywordoff'), bRuntime);
    }
    for (const [name, item] of multiCompileMap) {
        const selected = item.attributeMap.get('selected') || { value: '' };
        const field = `_multiCompiles ${name}`;
        addMacro(selected.value, true, field, [item.attributeMap.get('selected')]);
        for (const option of item.optionList.filter(({ value }) => value !== selected.value))
            addMacro(option.value, false, field, [option]);
        add(NameType.MultiCompile, name, selected.value, selected.value !== '', field, [item.attributeMap.get('selected') || item.attributeMap.get('')]);
    }
    for (const [name, item] of propertyMap) {
        const keyword = readValue(item, 'shaderkeyword');
        if (keyword === '' || !kKeywordTypes.includes(readValue(item, 'type')))
            continue;
        const valueName = readValue(item, 'value') === '' ? 'defaultvalue' : 'value';
        const bOn = parseBoolInternal(readValue(item, valueName));
        const sourceList = [item.attributeMap.get('shaderkeyword'), item.attributeMap.get(valueName)];
        addMacro(keyword, bOn, `_properties ${name}`, sourceList);
        add(NameType.Property, name, bOn ? keyword : '', bOn, `_properties ${name}`, sourceList);
    }

    // 엔진은 같은 글을 한 번만 넣는다. 켠 곳이 하나라도 있으면 꺼진 선언은 뜻이 없다.
    const onSet = new Set(entryList.filter(({ bOn }) => bOn).map(({ type, name }) => `${type}:${name}`));
    const textSet = new Set();
    return entryList.filter(({ type, name, define, bOn }) => {
        const text = `${type}:${name}:${define}`;
        if ((!bOn && onSet.has(`${type}:${name}`)) || textSet.has(text))
            return false;
        textSet.add(text);
        return true;
    });
}

module.exports = {
    NameType,
    kMapFieldDefault,
    kQualityLevels,
    kForwardOnlySurfaceModels,
    kTextureTypes,
    kKeywordTypes,
    kMaxTextureCount,
    kDefine,
    resolveMaterial,
    computeDefines,
};
