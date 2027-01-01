/**
 * @file ServerConfigTest.ts
 * @brief 언어 서버 설정 만들기 테스트입니다 — 형식 고르기, 전역 · 스테이지 · 변형 define 가르기, 변형 덮기, 이 저장소의 진짜 배치 표로 소스 찾기, 계획 읽기.
 */

import assert from 'node:assert/strict';
import * as fs from 'fs';
import * as path from 'path';
import { test } from 'node:test';

import { AssetIndex } from '../../Source/Common/AssetIndex';

import { CompilePlan, makeServerConfig, makeSourceMap, writeServerConfig } from '../../Source/ShaderAssist/ServerConfig';
import { readCompilePlan } from '../../Source/ShaderAssist/ShaderChecker';
import { makeTempFolder } from '../Common/TempFolder';

const kRepositoryRoot = path.resolve(__dirname, '../../../../..');
const kContentRoot = path.join(path.sep, 'tree', 'Content');
const kSourcePath = path.join(kContentRoot, 'engine', 'resource', 'shaders', 'a.hlsl');

type PlanRequest = [source: string, stage: string, defines: string[], formats?: string[], entry?: string];

/** @brief 칸은 C++ `ShaderBatchCooker::writeCompilePlan` 과 같습니다. */
function makePlan(listRequest: PlanRequest[]): CompilePlan {
    const makeArguments = (profile: string, ...listDefine: string[]): string[] => ['dxc', '-T', profile, '-Zpr', ...['DX12=1', ...listDefine].flatMap((define) => ['-D', define])];
    return {
        includeRoots: ['engine/resource/shaders'], engineDefines: ['SW_PAD=_swPad', 'SW_BARE'], pixelStage: 'ps',
        stages: { vs: { macro: 'SW_SHADER_STAGE_VERTEX', entry: 'VSMain' }, ps: { macro: 'SW_SHADER_STAGE_PIXEL', entry: 'PSMain' }, cs: { macro: 'SW_SHADER_STAGE_COMPUTE', entry: 'CSMain' } },
        formats: {
            dx11: { vs: ['fxc', '/T', 'vs_5_0', '/D', 'DX11=1'], ps: ['fxc', '/T', 'ps_5_0', '/D', 'DX11=1'], cs: ['fxc', '/T', 'cs_5_0', '/D', 'DX11=1'] },
            dx12: { vs: makeArguments('vs_6_6'), ps: makeArguments('ps_6_6'), cs: makeArguments('cs_6_6', 'SW_STAGE_COMPUTE=1') },
            vulkan: { vs: [...makeArguments('vs_6_6'), '-spirv'], ps: [...makeArguments('ps_6_6'), '-spirv'], cs: [...makeArguments('cs_6_6'), '-spirv'] },
        },
        formatDefines: { dx11: ['SW_LIMIT=128'], dx12: ['SW_LIMIT=64'], vulkan: [] },
        requests: listRequest.map(([source, stage, defines, formats = ['dx11', 'dx12', 'vulkan'], entry = '']) => ({ source, entry, stage, defines, formats })),
    };
}

test('the first DXC format gives the global, stage and variant defines', () => {
    const plan = makePlan([['Engine/Shaders/a.hlsl', 'ps', ['A=1']], ['engine/shaders/a.hlsl', 'cs', [], undefined, 'csOther']]);
    const { format, override, listVariantFile, listMissing } = makeServerConfig(plan, kContentRoot, new Map([['engine/shaders/a.hlsl', kSourcePath]]));
    assert.equal(format, 'dx12');
    assert.deepEqual(override, {
        includes: [path.join(kContentRoot, 'engine', 'resource', 'shaders')],
        defines: { SW_PAD: '_swPad', SW_BARE: '1', SW_LIMIT: '64', DX12: '1' },
        stageDefine: { vertex: { SW_SHADER_STAGE_VERTEX: '1' }, fragment: { SW_SHADER_STAGE_PIXEL: '1' }, compute: { SW_SHADER_STAGE_COMPUTE: '1', SW_STAGE_COMPUTE: '1' } },
        hlsl: { shaderModel: 'ShaderModel6_6', spirv: false },
    });
    assert.deepEqual(listVariantFile, [{ uri: kSourcePath, variants: [
        { name: 'PSMain', stage: 'fragment', defines: { A: '1' }, includes: [path.dirname(kSourcePath)] },
        { name: 'csOther', stage: 'compute', defines: {}, includes: [path.dirname(kSourcePath)] },
    ] }]);
    assert.deepEqual(listMissing, []);
});

test('variants cover every define once, and skip other formats and sources that are not on disk', () => {
    const plan = makePlan([
        ['engine/shaders/a.hlsl', 'ps', ['A=1']], ['engine/shaders/a.hlsl', 'ps', ['A=1', 'B=1']], ['engine/shaders/a.hlsl', 'ps', ['B=1']], ['engine/shaders/a.hlsl', 'vs', ['A=1']],
        ['engine/shaders/a.hlsl', 'ps', ['C=1'], ['dx11']], ['dev/engine/shaders/material_graph/generated.hlsl', 'ps', []],
    ]);
    const { listVariantFile, listMissing } = makeServerConfig(plan, kContentRoot, new Map([['engine/shaders/a.hlsl', kSourcePath]]));
    assert.deepEqual(listVariantFile[0].variants.map(({ name, defines }) => [name, Object.keys(defines)]), [['PSMain', ['A']], ['PSMain', ['A', 'B']], ['VSMain', ['A']]]);
    assert.deepEqual(listMissing, ['dev/engine/shaders/material_graph/generated.hlsl']);
});

test('a plan the server cannot follow is an error', () => {
    const plan = makePlan([]);
    assert.throws(() => makeServerConfig({ ...plan, formats: { dx11: plan.formats.dx11 } }, kContentRoot, new Map()), /dxc 형식이 없다/);
    assert.throws(() => makeServerConfig({ ...plan, formats: { dx12: { ...plan.formats.dx12, ps: ['dxc', '-Zpr'] } } }, kContentRoot, new Map()), /프로파일/);
    assert.throws(() => makeServerConfig({ ...plan, formats: { dx12: { ...plan.formats.dx12, ps: ['dxc', '-T', 'ms_6_6'] } } }, kContentRoot, new Map()), /프로파일/);
});

test('plan sources are found through the content table of this repository', async () => {
    const { layout } = await AssetIndex.open(kRepositoryRoot);
    const mapSourcePath = makeSourceMap(kRepositoryRoot, ['Content/engine/resource/shaders/post/post_bloom.hlsl', 'Content/engine/dev/shaders/custom/fullscreen_trail.hlsl', 'Outside/a.hlsl'], layout);
    assert.deepEqual(Array.from(mapSourcePath), [
        ['engine/shaders/post/post_bloom.hlsl', path.join(kRepositoryRoot, 'Content/engine/resource/shaders/post/post_bloom.hlsl')],
        ['dev/engine/shaders/custom/fullscreen_trail.hlsl', path.join(kRepositoryRoot, 'Content/engine/dev/shaders/custom/fullscreen_trail.hlsl')],
    ]);
});

test('the two files are written side by side, and a plan that was not written says why', async (context) => {
    const folder = makeTempFolder(context);
    const config = { ...makeServerConfig(makePlan([]), kContentRoot, new Map()), listVariantFile: [{ uri: 'a.hlsl', variants: [] }] };
    const overridePath = path.join(folder, 'made', 'config.json');
    const variantPath = await writeServerConfig(overridePath, config);
    assert.equal(variantPath, path.join(folder, 'made', 'variants.json'));
    assert.deepEqual([overridePath, variantPath].map((filePath) => JSON.parse(fs.readFileSync(filePath, 'utf8'))), [config.override, config.listVariantFile]);

    const scriptPath = path.join(folder, 'fake.js');
    fs.writeFileSync(scriptPath, `const list = process.argv.slice(2);
if (list.includes('fail')) { console.log('[shader-syntax-check] App 이 없다'); process.exit(2); }
require('fs').writeFileSync(list[list.indexOf('--write-plan') + 1], JSON.stringify({ requests: [] }));`);
    assert.deepEqual(await readCompilePlan(folder, [process.execPath, scriptPath]), { requests: [] });
    await assert.rejects(readCompilePlan(folder, [process.execPath, scriptPath, 'fail']), /^Error: \[shader-syntax-check\] App 이 없다$/);
    await assert.rejects(readCompilePlan(folder, ['no-such-command-sw']), /no-such-command-sw/);
});
