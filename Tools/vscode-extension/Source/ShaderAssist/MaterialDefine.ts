/**
 * @file MaterialDefine.ts
 * @brief `.material` 의 상속을 펼치고, 그 머티리얼이 셰이더에 켜는 define 과 그것을 정한 칸을 냅니다.
 * @details 정본은 C++ 입니다: 상속은 `MaterialXML::makeInheritanceSchema`, define 은 `Material::computeShaderDefines`. 여기 옮긴 표와 글은 테스트가 C++ 원문과 대조합니다.
 *          App 이 쓰는 컴파일 계획(`-shader-plan`)은 지은 App 이 있어야 하고 어느 파일의 칸이 정했는지 들지 않아 쓰지 않습니다.
 */

import type { XMLElement } from '../Common/XMLText';

export enum NameType { Macro = '매크로', StaticSwitch = '정적 스위치', MultiCompile = '멀티 컴파일', Property = '프로퍼티' }

/** @brief 칸의 값과 그것을 적은 자리입니다(`line` 은 1 부터). */
export interface SourceValue { value: string; path: string; line: number }
/** @brief 열쇠가 있는 목록의 줄입니다. `mapAttribute` 의 `''` 는 열쇠와 그 줄의 자리입니다. */
interface KeyedItem { mapAttribute: Map<string, SourceValue>; listOption: SourceValue[] }
/** @brief 상속 사슬의 파일 하나와 그 XML 입니다. */
export interface MaterialLayer { path: string; root: XMLElement }
export interface ResolvedMaterial {
    mapField: Map<string, SourceValue>;
    mapProperty: Map<string, KeyedItem>;
    mapAlways: Map<string, KeyedItem>;
    mapSwitch: Map<string, KeyedItem>;
    mapMultiCompile: Map<string, KeyedItem>;
}
/** @brief 머티리얼이 켜거나 선언한 이름 하나입니다. */
export interface MaterialDefine {
    type: NameType;
    name: string;
    /** @brief 셰이더에 가는 글(`NAME` · `NAME=값`)입니다. */
    define: string;
    bOn: boolean;
    /** @brief 켬 · 끔을 모두 쿠킹하는 스위치(`bShaderFeature="0"`)입니다. */
    bRuntime: boolean;
    /** @brief 정한 칸입니다. */
    field: string;
    /** @brief 그 값을 정한 자리입니다. 엔진 기본값이면 null 입니다. */
    source: SourceValue | null;
}

/** @brief `.material` 이 적지 않은 칸의 엔진 기본값입니다(`MaterialPermutationDef` · `MaterialDef` 의 초기값). `surfaceModel` 은 필수 칸이라 없습니다. */
export const kMapFieldDefault = { quality: 'High', shaderlod: '300', usage: 'StaticMesh', alphamode: 'Opaque', twosidedlighting: 'false' } as const;
/** @brief `MaterialQualityLevel` 의 차례입니다. 번호가 `MATERIAL_QUALITY` 의 값입니다. */
export const kArrQualityLevel: readonly string[] = ['Low', 'Medium', 'High', 'Epic'];
export const kArrForwardOnlySurfaceModel: readonly string[] = ['Toon', 'Hair', 'CustomLit'];
/** @brief 텍스처 종류의 이름과 별칭(`MaterialPacking::stringToType`)입니다. */
export const kArrTextureType: readonly string[] = ['Texture2D', 'TextureCube', 'Texture3D', 'Texture2DArray', 'Cubemap', 'Volume'];
/** @brief `shaderKeyword` 를 켜는 종류의 이름과 별칭입니다. */
export const kArrKeywordType: readonly string[] = ['Keyword', 'Bool', 'StaticSwitch', 'Toggle'];
export const kMaxTextureCount = 16;

export const kDefine = {
    SurfaceModelPrefix: 'MATERIAL_SURFACE_MODEL_',
    ForwardOnly: 'MATERIAL_FORWARD_ONLY',
    Quality: 'MATERIAL_QUALITY',
    QualitySwitch: 'MATERIAL_QUALITY_SWITCH',
    QualityPrefix: 'MATERIAL_QUALITY_',
    ShaderLOD: 'SHADER_LOD',
    UsagePrefix: 'MATERIAL_USAGE_',
    TextureCount: 'MATERIAL_TEXTURE_COUNT',
    AlphaCutoff: 'MATERIAL_ALPHA_CUTOFF',
    TwoSided: 'MATERIAL_TWO_SIDED',
    BlendAdditive: 'MATERIAL_BLEND_ADDITIVE',
    BlendMultiply: 'MATERIAL_BLEND_MULTIPLY',
    BlendPremultiplied: 'MATERIAL_BLEND_PREMULTIPLIED',
} as const;

/**
 * @brief 블렌드 프리셋(`blendPreset`)이 내는 define 입니다. 여기 없는 프리셋은 내지 않습니다.
 *        shortcut: `_listBlendTarget` 에 계수를 바로 적은 머티리얼은 보지 않는다, 그런 머티리얼이 생기면 계수로 판정한다.
 */
export const kMapBlendPresetDefine: ReadonlyMap<string, string> = new Map([['Additive', kDefine.BlendAdditive], ['Multiply', kDefine.BlendMultiply], ['Premultiplied', kDefine.BlendPremultiplied]]);

/** @brief 이름으로 든 칸 표를 자식의 것으로 덮습니다. */
function overlayAttributes(mapTarget: Map<string, SourceValue>, element: XMLElement, filePath: string): void {
    for (const [name, { value, line }] of element.mapAttribute) {
        if (!['_op', '_before', '_after'].includes(name))
            mapTarget.set(name, { value, path: filePath, line });
    }
}

/** @brief 열쇠가 있는 목록에 자식의 줄을 얹습니다. `_op="Remove"` 는 지우고 `_op="Replace"` 는 부모의 줄을 버리고 새로 씁니다. */
function overlayItems(mapItem: Map<string, KeyedItem>, list: XMLElement | undefined, readKey: (item: XMLElement) => string, filePath: string, listProblem: string[]): void {
    for (const item of list?.listChild ?? []) {
        const key = readKey(item);
        const operation = item.mapAttribute.get('_op')?.value;
        if (operation === 'Remove') {
            if (!mapItem.delete(key))
                listProblem.push(`${filePath}:${item.line}: 지울 '${key}' 가 부모에 없다`);
            continue;
        }
        const inherited = operation === 'Replace' ? undefined : mapItem.get(key);
        const merged: KeyedItem = { mapAttribute: new Map(inherited?.mapAttribute), listOption: inherited?.listOption ?? [] };
        merged.mapAttribute.set('', { value: key, path: filePath, line: item.line });
        overlayAttributes(merged.mapAttribute, item, filePath);
        const choices = item.listChild.find(({ name }) => name === '_listchoice');
        if (choices !== undefined)
            merged.listOption = choices.listChild.map((option) => ({ value: option.text, path: filePath, line: option.line }));
        mapItem.set(key, merged);
    }
}

/**
 * @brief 상속 사슬을 펼칩니다.
 * @param listLayer 자기부터 맨 위 부모까지입니다.
 */
export function resolveMaterial(listLayer: readonly MaterialLayer[], listProblem: string[]): ResolvedMaterial {
    const resolved: ResolvedMaterial = { mapField: new Map(), mapProperty: new Map(), mapAlways: new Map(), mapSwitch: new Map(), mapMultiCompile: new Map() };
    const readName = (item: XMLElement): string => item.mapAttribute.get('name')?.value ?? '';
    const findChild = (parent: XMLElement | undefined, name: string): XMLElement | undefined => parent?.listChild.find((child) => child.name === name);
    for (const { path: filePath, root } of [...listLayer].reverse()) {
        const permutations = findChild(root, '_permutations');
        overlayAttributes(resolved.mapField, root, filePath);
        if (permutations !== undefined)
            overlayAttributes(resolved.mapField, permutations, filePath);
        overlayItems(resolved.mapProperty, findChild(root, '_properties'), readName, filePath, listProblem);
        overlayItems(resolved.mapAlways, findChild(permutations, '_alwaysdefines'), (item) => item.text, filePath, listProblem);
        overlayItems(resolved.mapSwitch, findChild(permutations, '_staticswitches'), readName, filePath, listProblem);
        overlayItems(resolved.mapMultiCompile, findChild(permutations, '_multicompiles'), readName, filePath, listProblem);
    }
    return resolved;
}

/** @brief C++ `StringUtil::tryParseBool` 이 참으로 읽는 글입니다. */
function parseBool(text: string): boolean {
    return /^\s*(?:1|true|yes|on)\s*$/i.test(text);
}

/**
 * @brief 펼친 머티리얼(`resolveMaterial`)이 켜는 define 과, 선언했지만 꺼진 define 입니다.
 *        스위치 · 멀티 컴파일 · 프로퍼티는 그 이름의 줄도 따로 냅니다.
 * @details 값을 정한 자리는 그 define 에 쓰인 칸 가운데 자식에 가장 가까운 것입니다(부모의 스위치를 자식이 켜면 자식의 줄).
 */
export function computeDefines({ mapField, mapProperty, mapAlways, mapSwitch, mapMultiCompile }: ResolvedMaterial, listLayer: readonly MaterialLayer[]): MaterialDefine[] {
    const listEntry: MaterialDefine[] = [];
    const mapDepth = new Map(listLayer.map((layer, depth) => [layer.path, depth]));
    const findNearest = (listSource: readonly (SourceValue | undefined)[]): SourceValue | null => listSource.filter((source) => source !== undefined)
        .reduce<SourceValue | null>((nearest, source) => (nearest === null || mapDepth.get(source.path)! < mapDepth.get(nearest.path)! ? source : nearest), null);
    const add = (type: NameType, name: string, define: string, bOn: boolean, field: string, listSource: readonly (SourceValue | undefined)[], bRuntime = false): void => {
        if (name !== '')
            listEntry.push({ type, name, define, bOn, bRuntime, field, source: findNearest(listSource) });
    };
    const addMacro = (define: string, bOn: boolean, field: string, listSource: readonly (SourceValue | undefined)[], bRuntime = false): void =>
        add(NameType.Macro, define.split('=')[0].trim(), define, bOn, field, listSource, bRuntime);
    const readField = (name: keyof typeof kMapFieldDefault): string => mapField.get(name)?.value ?? kMapFieldDefault[name];
    const addField = (define: string, field: string): void => addMacro(define, true, field, [mapField.get(field.toLowerCase())]);
    const readValue = (item: KeyedItem, name: string): string => item.mapAttribute.get(name)?.value ?? '';

    for (const [define, item] of mapAlways)
        addMacro(define, true, '_alwaysDefines', [item.mapAttribute.get('')]);

    const surfaceModel = mapField.get('surfacemodel');
    if (surfaceModel !== undefined) {
        addField(kDefine.SurfaceModelPrefix + surfaceModel.value.toUpperCase(), 'surfaceModel');
        if (kArrForwardOnlySurfaceModel.includes(surfaceModel.value))
            addField(kDefine.ForwardOnly, 'surfaceModel');
    }
    if (Array.from(mapAlways.keys()).some((define) => define.split('=')[0].trim() === kDefine.QualitySwitch)) { // 품질을 읽는 셰이더의 머티리얼만 단계마다 변형을 가른다
        const quality = readField('quality');
        addField(`${kDefine.Quality}=${kArrQualityLevel.indexOf(quality)}`, 'quality');
        addField(kDefine.QualityPrefix + quality.toUpperCase(), 'quality');
    }
    addField(`${kDefine.ShaderLOD}=${readField('shaderlod')}`, 'shaderLOD');
    for (const usage of readField('usage').split(/[|,]/).map((name) => name.trim()).filter((name) => name !== '' && name !== 'None'))
        addField(kDefine.UsagePrefix + usage.replace(/([a-z0-9])([A-Z])/g, '$1_$2').toUpperCase(), 'usage');

    const listTexture = Array.from(mapProperty.values()).filter((item) => kArrTextureType.includes(readValue(item, 'type')));
    addMacro(`${kDefine.TextureCount}=${Math.min(listTexture.length, kMaxTextureCount)}`, true, '_properties (텍스처 수)', listTexture.map((item) => item.mapAttribute.get('type')));
    if (readField('alphamode') === 'Mask')
        addField(kDefine.AlphaCutoff, 'alphaMode');
    if (parseBool(readField('twosidedlighting')))
        addField(kDefine.TwoSided, 'twoSidedLighting');
    const blendDefine = kMapBlendPresetDefine.get(mapField.get('blendpreset')?.value ?? '');
    if (blendDefine !== undefined)
        addField(blendDefine, 'blendPreset');

    for (const [name, item] of mapSwitch) {
        const bEnabled = parseBool(readValue(item, 'benabled'));
        const bRuntime = item.mapAttribute.has('bshaderfeature') && !parseBool(readValue(item, 'bshaderfeature'));
        const field = `_staticSwitches ${name}`;
        const listSource = (keywordName: string): (SourceValue | undefined)[] => [item.mapAttribute.get(keywordName), item.mapAttribute.get('benabled')];
        const [keyword, keywordOff] = [readValue(item, 'keyword'), readValue(item, 'keywordoff')];
        addMacro(keyword, bEnabled, field, listSource('keyword'), bRuntime);
        addMacro(keywordOff, !bEnabled, field, listSource('keywordoff'), bRuntime);
        add(NameType.StaticSwitch, name, bEnabled ? keyword : keywordOff, bEnabled, field, bEnabled ? listSource('keyword') : listSource('keywordoff'), bRuntime);
    }
    for (const [name, item] of mapMultiCompile) {
        const selected = readValue(item, 'selected');
        const field = `_multiCompiles ${name}`;
        addMacro(selected, true, field, [item.mapAttribute.get('selected')]);
        for (const option of item.listOption.filter(({ value }) => value !== selected))
            addMacro(option.value, false, field, [option]);
        add(NameType.MultiCompile, name, selected, selected !== '', field, [item.mapAttribute.get('selected') ?? item.mapAttribute.get('')]);
    }
    for (const [name, item] of mapProperty) {
        const keyword = readValue(item, 'shaderkeyword');
        if (keyword === '' || !kArrKeywordType.includes(readValue(item, 'type')))
            continue;
        const valueName = readValue(item, 'value') === '' ? 'defaultvalue' : 'value';
        const bOn = parseBool(readValue(item, valueName));
        const listSource = [item.mapAttribute.get('shaderkeyword'), item.mapAttribute.get(valueName)];
        addMacro(keyword, bOn, `_properties ${name}`, listSource);
        add(NameType.Property, name, bOn ? keyword : '', bOn, `_properties ${name}`, listSource);
    }

    // 엔진은 같은 글을 한 번만 넣는다. 켠 곳이 하나라도 있으면 꺼진 선언은 뜻이 없다.
    const uniqueOn = new Set(listEntry.filter(({ bOn }) => bOn).map(({ type, name }) => `${type}:${name}`));
    const uniqueText = new Set<string>();
    return listEntry.filter(({ type, name, define, bOn }) => {
        const text = `${type}:${name}:${define}`;
        if ((!bOn && uniqueOn.has(`${type}:${name}`)) || uniqueText.has(text))
            return false;
        uniqueText.add(text);
        return true;
    });
}
