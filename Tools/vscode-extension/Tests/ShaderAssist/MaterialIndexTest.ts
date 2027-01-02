/**
 * @file MaterialIndexTest.ts
 * @brief 매크로를 켜는 머티리얼 색인 테스트입니다 — 상속 · define 규칙, C++ 원문과의 대조, 그리고 이 저장소의 진짜 머티리얼 · 셰이더 · C++ 전부.
 */

import assert from 'node:assert/strict';
import { test } from 'node:test';

import { AssetIndex } from '../../Source/Common/AssetIndex';
import { collectFiles } from '../../Source/Common/FileScan';
import { parseXML } from '../../Source/Common/XMLText';

import { findCodeMacros, SourceType } from '../../Source/ShaderAssist/MacroSource';
import * as define from '../../Source/ShaderAssist/MaterialDefine';
import { countEntries, MaterialIndex } from '../../Source/ShaderAssist/MaterialIndex';
import { kOutsideTitle, MaterialReport, ReportRow, ReportSection } from '../../Source/ShaderAssist/MaterialReport';
import { ShaderIndex } from '../../Source/ShaderAssist/ShaderIndex';
import { kRepositoryRoot, readRepositoryFile } from '../Common/Repository';

const { NameType } = define;
const kMaterialSourceFolder = 'Source/Engine/Rendering/Graphics/Material';

/** @brief `{ 경로: XML 글 }` 로 색인을 만듭니다. `_base` 는 경로를 그대로 적습니다. */
function makeIndex(mapText: Record<string, string>): MaterialIndex {
    const listPath = Object.keys(mapText);
    return new MaterialIndex(listPath.map((filePath) => ({ path: filePath, id: filePath, domain: 'd', relative: filePath })), new Map(listPath.map((filePath) => [filePath, parseXML(mapText[filePath])])),
        (reference) => (listPath.includes(reference) ? reference : null));
}

function describeEntries(index: MaterialIndex, type: define.NameType, name: string): string[] {
    return index.find(type, name).map(({ material, define: text, bOn, bDirect, bRuntime, source }) => `${material.path} ${text} ${bOn ? 'on' : 'off'} ${bDirect ? 'direct' : 'inherited'}${bRuntime ? ' runtime' : ''} ${source === null ? 'default' : `${source.path}:${source.line}`}`);
}

test('XML keeps the line of each attribute, and a broken file is an error', () => {
    const root = parseXML('\uFEFF<?xml version="1.0"?>\n<!-- <x> -->\n<Root A="1"\n      b=\'a &amp; &#65;\'>\n\t<_List><item>x &lt; y</item></_List>\n</Root>\n');
    assert.deepEqual([root.name, root.line, root.mapAttribute.get('a'), root.mapAttribute.get('b')], ['root', 3, { value: '1', line: 3 }, { value: 'a & A', line: 4 }]);
    assert.deepEqual([root.listChild[0].listChild[0].text, root.listChild[0].listChild[0].line], ['x < y', 5]);
    for (const text of ['', '<a>', '<a></b>', '<a/><b/>', '<a b=1/>', '<a/>x'])
        assert.throws(() => parseXML(text), /XML|짝/, text);
});

test('a child overrides, removes and replaces what the parent declares', () => {
    const index = makeIndex({
        parent: '<MaterialDef surfaceModel="Toon" alphaMode="Mask" blendPreset="Additive">\n<_permutations quality="Low" usage="StaticMesh|PostProcess">\n<_alwaysDefines>\n<item>KEEP=2</item>\n<item>GONE</item><item>MATERIAL_QUALITY_SWITCH</item>\n</_alwaysDefines>\n<_staticSwitches>\n'
            + '<item name="Edge" keyword="EDGE_ON" keywordOff="EDGE_OFF" bEnabled="0" bShaderFeature="0"/>\n<item name="Swap" keyword="SWAP_OLD" bEnabled="1"/>\n</_staticSwitches>\n'
            + '<_multiCompiles>\n<item name="Fog" selected="FOG_A"><_listChoice><item>FOG_A</item><item>FOG_B</item></_listChoice></item>\n</_multiCompiles>\n</_permutations>\n<_properties>\n<item name="_map" type="Texture2D"/>\n'
            + '<item name="_wet" type="Bool" shaderKeyword="WET" defaultValue="false"/>\n</_properties>\n</MaterialDef>',
        child: '<MaterialDef _base="parent" alphaMode="Opaque" blendPreset="Transparent">\n<_permutations>\n<_alwaysDefines>\n<item _op="Remove">GONE</item>\n</_alwaysDefines>\n<_staticSwitches>\n<item name="Edge" bEnabled="true"/>\n'
            + '<item name="Swap" _op="Replace" keyword="SWAP_NEW"/>\n</_staticSwitches>\n<_multiCompiles>\n<item name="Fog" selected="FOG_B"/>\n</_multiCompiles>\n</_permutations>\n<_properties>\n<item name="_wet" defaultValue="on"/>\n</_properties>\n</MaterialDef>',
    });
    assert.deepEqual(index.getProblems(), []);
    const describe = (name: string, type = NameType.Macro): string[] => describeEntries(index, type, name);
    assert.deepEqual(describe('KEEP'), ['parent KEEP=2 on direct parent:4', 'child KEEP=2 on inherited parent:4']);
    assert.deepEqual(describe('GONE'), ['parent GONE on direct parent:5']);
    assert.deepEqual(describe('EDGE_ON'), ['child EDGE_ON on direct runtime child:7', 'parent EDGE_ON off direct runtime parent:8']);
    assert.deepEqual(describe('EDGE_OFF'), ['parent EDGE_OFF on direct runtime parent:8', 'child EDGE_OFF off direct runtime child:7']);
    assert.deepEqual(describe('Edge', NameType.StaticSwitch), ['child EDGE_ON on direct runtime child:7', 'parent EDGE_OFF off direct runtime parent:8']);
    assert.deepEqual([describe('SWAP_OLD'), describe('SWAP_NEW')], [['parent SWAP_OLD on direct parent:9'], ['child SWAP_NEW off direct child:8']]);
    assert.deepEqual(describe('FOG_A'), ['parent FOG_A on direct parent:12', 'child FOG_A off inherited parent:12']);
    assert.deepEqual(describe('Fog', NameType.MultiCompile), ['parent FOG_A on direct parent:12', 'child FOG_B on direct child:11']);
    assert.deepEqual([describe('WET'), describe('_wet', NameType.Property).length], [['child WET on direct child:15', 'parent WET off direct parent:17'], 2]);
    assert.deepEqual(describe('MATERIAL_ALPHA_CUTOFF'), ['parent MATERIAL_ALPHA_CUTOFF on direct parent:1']);
    assert.deepEqual(describe('MATERIAL_BLEND_ADDITIVE'), ['parent MATERIAL_BLEND_ADDITIVE on direct parent:1']);
    assert.deepEqual(describe('MATERIAL_FORWARD_ONLY'), ['parent MATERIAL_FORWARD_ONLY on direct parent:1', 'child MATERIAL_FORWARD_ONLY on inherited parent:1']);
    assert.deepEqual(describe('MATERIAL_QUALITY')[1], 'child MATERIAL_QUALITY=0 on inherited parent:2');
    assert.deepEqual(describe('MATERIAL_USAGE_POST_PROCESS').length, 2);
    assert.deepEqual(describe('SHADER_LOD'), ['parent SHADER_LOD=300 on inherited default', 'child SHADER_LOD=300 on inherited default']);
    assert.deepEqual(describe('MATERIAL_TEXTURE_COUNT')[1], 'child MATERIAL_TEXTURE_COUNT=1 on inherited parent:16');
    assert.deepEqual(countEntries(index.find(NameType.Macro, 'EDGE_ON')), { total: 1, direct: 1, inherited: 0, engineDefault: 0, off: 1 });
});

test('a material whose parent cannot be resolved is a problem, not a half answer', () => {
    const index = makeIndex({ lost: '<MaterialDef _base="none"/>', loopA: '<MaterialDef _base="loopB"/>', loopB: '<MaterialDef _base="loopA"/>', stray: '<MaterialDef><_permutations><_alwaysDefines><item _op="Remove">X</item></_alwaysDefines></_permutations></MaterialDef>' });
    assert.equal(index.getProblems().length, 4);
    assert.deepEqual(index.find(NameType.Macro, 'SHADER_LOD').map(({ material }) => material.path), ['stray']);
});

test('the define rules written here are the ones in the C++ source', () => {
    const [definitionText, permutationHeader, permutationText, packingText, materialText, schemaText] = ['MaterialDef.h', 'MaterialPermutation.h', 'MaterialPermutation.cpp', 'MaterialPacking.cpp', 'Material.cpp', 'MaterialXML.cpp']
        .map((name) => readRepositoryFile(`${kMaterialSourceFolder}/${name}`));
    const readBody = (text: string, head: string): string => {
        const start = text.indexOf(head);
        assert.ok(start >= 0, head);
        return text.slice(start, text.indexOf('\n    }', start));
    };
    const readConstant = (name: string): string | undefined => new RegExp(`\\b${name}\\s*=\\s*"([^"]*)"`).exec(permutationHeader)?.[1];

    // define 을 내는 차례와 종류가 늘면 여기가 먼저 진다
    assert.deepEqual(Array.from(readBody(materialText, 'void Material::computeShaderDefines(').matchAll(/MaterialPermutation::(append\w+)\(/g), (match) => match[1]),
        ['appendUniqueDefine', 'appendSurfaceModelDefines', 'appendQualityDefines', 'appendShaderLODDefine', 'appendUsageDefines', ...Array(9).fill('appendUniqueDefine')]);
    assert.deepEqual(['kMaterialForwardOnlyDefine', 'kMaterialAlphaCutoffDefine', 'kMaterialTwoSidedDefine', 'kMaterialTextureCountDefine', 'kMaterialQualitySwitchDefine', 'kMaterialBlendAdditiveDefine', 'kMaterialBlendMultiplyDefine', 'kMaterialBlendPremultipliedDefine'].map(readConstant),
        [define.kDefine.ForwardOnly, define.kDefine.AlphaCutoff, define.kDefine.TwoSided, define.kDefine.TextureCount, define.kDefine.QualitySwitch, define.kDefine.BlendAdditive, define.kDefine.BlendMultiply, define.kDefine.BlendPremultiplied]);

    // 블렌드 프리셋 표의 계수를 `computeShaderDefines` 의 식으로 판정한 것과 이름으로 고른 것이 같다
    const readBlendDefine = (preset: ReturnType<typeof parseXML>): string | undefined => {
        const [source, destination] = ['_sourcecolor', '_destinationcolor'].map((name) => preset.mapAttribute.get(name)?.value);
        if (preset.mapAttribute.get('_benableblend')?.value !== 'true')
            return undefined;
        if (destination === 'One')
            return define.kDefine.BlendAdditive;
        if (source === 'DstColor' && destination === 'Zero')
            return define.kDefine.BlendMultiply;
        return source === 'One' && destination === 'InvSourceAlpha' ? define.kDefine.BlendPremultiplied : undefined;
    };
    const listPreset = parseXML(readRepositoryFile('Content/engine/resource/render/blend_presets/default.blendpresets.xml')).listChild[0].listChild;
    assert.ok(listPreset.length > 0);
    for (const preset of listPreset) {
        const name = preset.mapAttribute.get('_name')!.value;
        assert.equal(define.kMapBlendPresetDefine.get(name), readBlendDefine(preset), name);
    }
    for (const format of [`${define.kDefine.SurfaceModelPrefix}%#`, `${define.kDefine.Quality}=%#`, `${define.kDefine.QualityPrefix}%#`, `${define.kDefine.ShaderLOD}=%#`, `${define.kDefine.UsagePrefix}%#`])
        assert.ok(permutationText.includes(`"${format}"`), format);
    assert.deepEqual(Array.from(readBody(permutationText, 'bool MaterialPermutation::isForwardOnlySurfaceModel(').matchAll(/MaterialSurfaceModel::(\w+)/g), (match) => match[1]), define.kArrForwardOnlySurfaceModel);

    // 종류 이름과 별칭
    // 텍스처 종류는 `MaterialPropertyType` 에서 쓰기 방식이 `MaterialPackType::Texture` 인 열거자다(`MaterialPacking::isTextureType` 이 그 값을 본다)
    const listTextureType = Array.from(definitionText.matchAll(/^\s*(\w+)\s+ENUMERATOR\( Data = \{[^}]*MaterialPackType::Texture\s*\}/gm), (match) => match[1]);
    assert.ok(readBody(packingText, 'bool MaterialPacking::isTextureType(').includes('MaterialPackType::Texture'));
    const listAlias = Array.from(/kArrPropertyTypeAlias\[\] = \{([\s\S]*?)\};/.exec(packingText)![1].matchAll(/"(\w+)",\s*MaterialPropertyType::(\w+)/g));
    const listAliasOf = (listType: string[]): string[] => listAlias.filter((match) => listType.includes(match[2])).map((match) => match[1]);
    assert.deepEqual([...listTextureType, ...listAliasOf(listTextureType)].sort(), [...define.kArrTextureType].sort());
    assert.deepEqual(['Keyword', 'Bool', ...listAliasOf(['Keyword', 'Bool'])].sort(), [...define.kArrKeywordType].sort());

    // 기본값
    const { quality, shaderlod, usage, alphamode } = define.kMapFieldDefault;
    for (const [pattern, expected] of [[/_quality\{ MaterialQualityLevel::(\w+) \}/, quality], [/_shaderLOD\{ (\d+) \}/, shaderlod], [/_usage\{ MaterialUsageFlags::(\w+) \}/, usage], [/_alphaMode\{ MaterialAlphaMode::(\w+) \}/, alphamode], [/_bTwoSidedLighting\{ SW_(\w+) \}/, 'FALSE']] as const)
        assert.equal(pattern.exec(definitionText)?.[1], expected);
    assert.equal(/#define SW_MATERIAL_TEXTURE_SLOT_COUNT\s+(\d+)/.exec(readRepositoryFile('Content/engine/resource/shaders/shared/binding/binding_slots.h'))?.[1], String(define.kMaxTextureCount));

    // 상속: 열쇠가 있는 목록 셋
    assert.deepEqual(Array.from(readBody(schemaText, 'DataInheritanceSchema MaterialXML::makeInheritanceSchema()').matchAll(/makeKeyedList\( XMLFields::getFieldAttributeName\( permutationShape, permutationShape\.(\w+)/g), (match) => match[1]),
        ['_listAlwaysDefine', '_listStaticSwitch', '_listMultiCompile']);
});

test('C++ macro names come from string literals, not from comments', () => {
    assert.deepEqual(findCodeMacros('// "SW_COMMENT"\nx( "SW_A=%#", "SW_B" );\ny = "SW_C_%#";\nz = "text SW_NO";\nw = "#define SW_D 1\\n";\nv = "SW_E_";\n'), [
        { name: 'SW_A', line: 2, bPrefix: false }, { name: 'SW_B', line: 2, bPrefix: false }, { name: 'SW_C_', line: 3, bPrefix: true }, { name: 'SW_D', line: 5, bPrefix: false }, { name: 'SW_E_', line: 6, bPrefix: true },
    ]);
    // 글자 리터럴의 따옴표는 글자열을 열지 않고, 여러 줄 원시 글자열의 `#define` 은 그 줄이다
    assert.deepEqual(findCodeMacros('c == \'"\'; u = "SW_F";\nr = R"(\n#define SW_G 1\n)";\n'), [
        { name: 'SW_F', line: 1, bPrefix: false }, { name: 'SW_G', line: 3, bPrefix: false },
    ]);
});

test('every material and every shader condition of this repository gets an answer', async (context) => {
    const shaderIndex = await ShaderIndex.open(kRepositoryRoot);
    const startTime = Date.now();
    const assetIndex = await AssetIndex.open(kRepositoryRoot);
    await assetIndex.scan();
    const report = await MaterialReport.open(assetIndex);
    const openTime = Date.now() - startTime;
    const { materialIndex } = report;
    assert.deepEqual(materialIndex.getProblems(), []);
    assert.equal(materialIndex.getMaterials().length, (await collectFiles(kRepositoryRoot, shaderIndex.contentFolder, /\.material$/)).length);
    const describe = (name: string, type = NameType.Macro): ReturnType<MaterialReport['describe']> => report.describe(type, name, shaderIndex);
    const findRows = ({ listSection }: { listSection: ReportSection[] }, title: string): ReportRow[] => listSection.find((section) => section.title === title)?.listRow ?? [];
    const readLine = (filePath: string, line: number): string => readRepositoryFile(filePath).split('\n')[line - 1];

    // 머티리얼이 켜는 이름 — 정적 스위치를 자기 파일에서 켠 것과 부모가 켠 것. 목록의 줄은 실제로 그 칸이 적힌 줄이다
    const outline = describe('MATERIAL_TAG_OUTLINE');
    assert.match(outline.summary, /^머티리얼 \d+ 개가 켬\(직접 \d+, 상속 \d+\), 선언했지만 꺼진 것 \d+ 개$/);
    for (const { path: filePath, line } of findRows(outline, '직접 켬'))
        assert.match(readLine(filePath!, line), /bEnabled="1"|keyword="MATERIAL_TAG_OUTLINE"/, `${filePath}:${line}`);
    assert.ok(findRows(outline, '직접 켬').length > 0 && findRows(outline, '선언했지만 꺼짐').some(({ path: filePath }) => filePath!.endsWith('/toon.material')));
    assert.deepEqual(findRows(describe('Outline', NameType.StaticSwitch), '직접 켬').map(({ path: filePath }) => filePath), findRows(outline, '직접 켬').map(({ path: filePath }) => filePath));

    // 상속 — 자기 파일에는 그 글이 없고, 까닭에 적은 부모의 줄에는 있다
    const listInherited = findRows(describe('MATERIAL_VERTEX_DEFORM'), '상속으로 켬');
    assert.ok(listInherited.length > 0);
    for (const { path: filePath, detail } of listInherited) {
        const [, parentPath, line] = /상속: (\S+):(\d+)/.exec(detail)!;
        assert.ok(!readRepositoryFile(filePath!).includes('MATERIAL_VERTEX_DEFORM</item>') && readLine(parentPath, Number(line)).includes('MATERIAL_VERTEX_DEFORM'), `${filePath}: ${detail}`);
    }

    // 머티리얼이 정하지 않는 이름 — 패스 종류 표 XML 의 줄과 파이프라인 XML 의 줄
    for (const [name, type] of [['SW_PASS_GBUFFER', SourceType.PassType], ['SW_POST_TONEMAP', SourceType.Pipeline]] as const) {
        const { summary, listSection: [outside, ...listOther] } = describe(name);
        assert.deepEqual([summary, outside.title, listOther], ['머티리얼이 정하지 않음', kOutsideTitle, []]);
        assert.equal(outside.listRow[0].description, type);
        for (const { path: filePath, line } of outside.listRow)
            assert.ok(readLine(filePath!, line).includes(name), `${filePath}:${line}`);
    }

    // 셰이더가 조건으로 묻는 이름은 모두 켜는 머티리얼이나 정하는 곳이 있다. 비면 정하는 폴더가 kArrSourceFolder 밖에 생긴 것이다
    const listName = report.listNames(shaderIndex);
    assert.deepEqual(listName.filter(({ type, name }) => {
        const { listSection } = describe(name, type);
        return listSection.length === 0 || listSection.some(({ listRow }) => listRow.some(({ label }) => label === '이 저장소에는 정하는 곳이 없음'));
    }).map(({ name }) => name), []);
    context.diagnostic(`머티리얼 ${materialIndex.getMaterials().length}, 머티리얼이 선언한 이름 ${listName.filter(({ bMaterial }) => bMaterial).length}, 머티리얼이 정하지 않는 조건 이름 ${listName.filter(({ bMaterial }) => !bMaterial).length}, 읽기 ${openTime} ms`);
});
