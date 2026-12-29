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
const kArrQualityLevel = Object.freeze(['Low', 'Medium', 'High', 'Epic']);
const kArrForwardOnlySurfaceModel = Object.freeze(['Toon', 'Hair', 'CustomLit']);
/** @brief 텍스처 종류의 이름과 별칭(`MaterialPacking::stringToType`)입니다. */
const kArrTextureType = Object.freeze(['Texture2D', 'TextureCube', 'Texture3D', 'Texture2DArray', 'Cubemap', 'Volume']);
/** @brief `shaderKeyword` 를 켜는 종류의 이름과 별칭입니다. */
const kArrKeywordType = Object.freeze(['Keyword', 'Bool', 'StaticSwitch', 'Toggle']);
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
function overlayAttributesInternal(mapTarget, element, filePath) {
    for (const [name, { value, line }] of element.mapAttribute) {
        if (!['_op', '_before', '_after'].includes(name))
            mapTarget.set(name, { value, path: filePath, line });
    }
}

/**
 * @brief 열쇠가 있는 목록에 자식의 줄을 얹습니다. `_op="Remove"` 는 지우고 `_op="Replace"` 는 부모의 줄을 버리고 새로 씁니다.
 * @param mapItem 열쇠 → `{ mapAttribute, listOption }` 입니다.
 */
function overlayItemsInternal(mapItem, list, readKey, filePath, listProblem) {
    for (const item of list === undefined ? [] : list.listChild) {
        const key = readKey(item);
        const operation = item.mapAttribute.get('_op');
        if (operation !== undefined && operation.value === 'Remove') {
            if (!mapItem.delete(key))
                listProblem.push(`${filePath}:${item.line}: 지울 '${key}' 가 부모에 없다`);
            continue;
        }
        const inherited = operation !== undefined && operation.value === 'Replace' ? undefined : mapItem.get(key);
        const merged = inherited === undefined ? { mapAttribute: new Map(), listOption: [] } : { mapAttribute: new Map(inherited.mapAttribute), listOption: inherited.listOption };
        merged.mapAttribute.set('', { value: key, path: filePath, line: item.line });
        overlayAttributesInternal(merged.mapAttribute, item, filePath);
        const options = item.listChild.find(({ name }) => name === '_listchoice');
        if (options !== undefined)
            merged.listOption = options.listChild.map((option) => ({ value: option.text, path: filePath, line: option.line }));
        mapItem.set(key, merged);
    }
}

/**
 * @brief 상속 사슬을 펼칩니다.
 * @param listLayer 자기부터 맨 위 부모까지 `[{ path, root }]` 입니다(`root` 는 `parseXML` 의 결과).
 * @return `{ mapField, mapProperty, mapAlways, mapSwitch, mapMultiCompile }`
 */
function resolveMaterial(listLayer, listProblem) {
    const resolved = { mapField: new Map(), mapProperty: new Map(), mapAlways: new Map(), mapSwitch: new Map(), mapMultiCompile: new Map() };
    const readName = (item) => (item.mapAttribute.get('name') || { value: '' }).value;
    for (const { path: filePath, root } of [...listLayer].reverse()) {
        const findChild = (parent, name) => (parent === undefined ? undefined : parent.listChild.find((child) => child.name === name));
        const permutations = findChild(root, '_permutations');
        overlayAttributesInternal(resolved.mapField, root, filePath);
        if (permutations !== undefined)
            overlayAttributesInternal(resolved.mapField, permutations, filePath);
        overlayItemsInternal(resolved.mapProperty, findChild(root, '_properties'), readName, filePath, listProblem);
        overlayItemsInternal(resolved.mapAlways, findChild(permutations, '_alwaysdefines'), (item) => item.text, filePath, listProblem);
        overlayItemsInternal(resolved.mapSwitch, findChild(permutations, '_staticswitches'), readName, filePath, listProblem);
        overlayItemsInternal(resolved.mapMultiCompile, findChild(permutations, '_multicompiles'), readName, filePath, listProblem);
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
function computeDefines({ mapField, mapProperty, mapAlways, mapSwitch, mapMultiCompile }, listLayer) {
    const listEntry = [];
    const mapDepth = new Map(listLayer.map((layer, depth) => [layer.path, depth]));
    const findNearest = (listSource) => listSource.filter((source) => source !== undefined)
        .reduce((nearest, source) => (nearest === null || mapDepth.get(source.path) < mapDepth.get(nearest.path) ? source : nearest), null);
    const add = (type, name, define, bOn, field, listSource, bRuntime = false) => {
        if (name !== '')
            listEntry.push({ type, name, define, bOn, bRuntime, field, source: findNearest(listSource) });
    };
    const addMacro = (define, bOn, field, listSource, bRuntime = false) => add(NameType.Macro, define.split('=')[0].trim(), define, bOn, field, listSource, bRuntime);
    const readField = (name) => mapField.get(name) || { value: kMapFieldDefault[name] };
    const addField = (define, field) => addMacro(define, true, field, [mapField.get(field.toLowerCase())]);
    const readValue = (item, name) => (item.mapAttribute.get(name) || { value: '' }).value;

    for (const [define, item] of mapAlways)
        addMacro(define, true, '_alwaysDefines', [item.mapAttribute.get('')]);

    const surfaceModel = mapField.get('surfacemodel');
    if (surfaceModel !== undefined) {
        addField(kDefine.SurfaceModelPrefix + surfaceModel.value.toUpperCase(), 'surfaceModel');
        if (kArrForwardOnlySurfaceModel.includes(surfaceModel.value))
            addField(kDefine.ForwardOnly, 'surfaceModel');
    }
    const quality = readField('quality').value;
    addField(`${kDefine.Quality}=${kArrQualityLevel.indexOf(quality)}`, 'quality');
    addField(kDefine.QualityPrefix + quality.toUpperCase(), 'quality');
    addField(`${kDefine.ShaderLOD}=${readField('shaderlod').value}`, 'shaderLOD');
    for (const usage of readField('usage').value.split(/[|,]/).map((name) => name.trim()).filter((name) => name !== '' && name !== 'None'))
        addField(kDefine.UsagePrefix + usage.replace(/([a-z0-9])([A-Z])/g, '$1_$2').toUpperCase(), 'usage');

    const listTexture = Array.from(mapProperty.values()).filter((item) => kArrTextureType.includes(readValue(item, 'type')));
    addMacro(`${kDefine.TextureCount}=${Math.min(listTexture.length, kMaxTextureCount)}`, true, '_properties (texture count)', listTexture.map((item) => item.mapAttribute.get('type')));
    if (readField('alphamode').value === 'Mask')
        addField(kDefine.AlphaCutoff, 'alphaMode');
    if (parseBoolInternal(readField('twosidedlighting').value))
        addField(kDefine.TwoSided, 'twoSidedLighting');

    for (const [name, item] of mapSwitch) {
        const bEnabled = parseBoolInternal(readValue(item, 'benabled'));
        const bRuntime = item.mapAttribute.has('bshaderfeature') && !parseBoolInternal(readValue(item, 'bshaderfeature'));
        const field = `_staticSwitches ${name}`;
        const listSource = (keywordName) => [item.mapAttribute.get(keywordName), item.mapAttribute.get('benabled')];
        const [keyword, keywordOff] = [readValue(item, 'keyword'), readValue(item, 'keywordoff')];
        addMacro(keyword, bEnabled, field, listSource('keyword'), bRuntime);
        addMacro(keywordOff, !bEnabled, field, listSource('keywordoff'), bRuntime);
        add(NameType.StaticSwitch, name, bEnabled ? keyword : keywordOff, bEnabled, field, bEnabled ? listSource('keyword') : listSource('keywordoff'), bRuntime);
    }
    for (const [name, item] of mapMultiCompile) {
        const selected = item.mapAttribute.get('selected') || { value: '' };
        const field = `_multiCompiles ${name}`;
        addMacro(selected.value, true, field, [item.mapAttribute.get('selected')]);
        for (const option of item.listOption.filter(({ value }) => value !== selected.value))
            addMacro(option.value, false, field, [option]);
        add(NameType.MultiCompile, name, selected.value, selected.value !== '', field, [item.mapAttribute.get('selected') || item.mapAttribute.get('')]);
    }
    for (const [name, item] of mapProperty) {
        const keyword = readValue(item, 'shaderkeyword');
        if (keyword === '' || !kArrKeywordType.includes(readValue(item, 'type')))
            continue;
        const valueName = readValue(item, 'value') === '' ? 'defaultvalue' : 'value';
        const bOn = parseBoolInternal(readValue(item, valueName));
        const listSource = [item.mapAttribute.get('shaderkeyword'), item.mapAttribute.get(valueName)];
        addMacro(keyword, bOn, `_properties ${name}`, listSource);
        add(NameType.Property, name, bOn ? keyword : '', bOn, `_properties ${name}`, listSource);
    }

    // 엔진은 같은 글을 한 번만 넣는다. 켠 곳이 하나라도 있으면 꺼진 선언은 뜻이 없다.
    const uniqueOn = new Set(listEntry.filter(({ bOn }) => bOn).map(({ type, name }) => `${type}:${name}`));
    const uniqueText = new Set();
    return listEntry.filter(({ type, name, define, bOn }) => {
        const text = `${type}:${name}:${define}`;
        if ((!bOn && uniqueOn.has(`${type}:${name}`)) || uniqueText.has(text))
            return false;
        uniqueText.add(text);
        return true;
    });
}

module.exports = {
    NameType,
    kMapFieldDefault,
    kArrQualityLevel,
    kArrForwardOnlySurfaceModel,
    kArrTextureType,
    kArrKeywordType,
    kMaxTextureCount,
    kDefine,
    resolveMaterial,
    computeDefines,
};
