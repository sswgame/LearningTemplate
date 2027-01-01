/**
 * @file ShaderIndexTest.ts
 * @brief 색인과 자동 완성 조각 테스트입니다 — 이 저장소의 진짜 셰이더 전부로 include 와 이름을 풉니다.
 */

import assert from 'node:assert/strict';
import * as fs from 'fs';
import * as path from 'path';
import { test } from 'node:test';

import { ContentLayout, ContentType } from '../../Source/Common/ContentLayout';
import { blankComments } from '../../Source/Common/CppText';
import { kMessageHeaderSpec, makeMessageSnippets } from '../../Source/ShaderAssist/MessageSnippet';
import { ShaderIndex, readShaderLayout } from '../../Source/ShaderAssist/ShaderIndex';
import { parseShader } from '../../Source/ShaderAssist/ShaderText';

const kRepositoryRoot = path.resolve(__dirname, '../../../../..');

function readRepositoryFile(filePath: string): string {
    return fs.readFileSync(path.join(kRepositoryRoot, filePath), 'utf8');
}

test('include roots come from the C++ constants, and constants that cannot be read are an error', () => {
    const layout = new ContentLayout({
        _contentFolder: 'Data', _domains: [{ _domain: 'one' }, { _domain: 'two' }],
        _typeFolders: Object.values(ContentType).map((type) => ({ _type: type, _folder: type === ContentType.Authored ? 'live' : type, _domain: '' })),
    }, { _listImportedFolder: [{ _folder: 'models', _listSourceExtension: ['.fbx'], _listOutputSuffix: ['.mesh'] }] });
    const constants = 'const utf8* kA = "one";\nconst utf8* kB = "two";\nconst utf8* kArrSharedPack[] = { kA, kB };\nconst utf8* kShaderFolder = "fx";';
    assert.deepEqual(readShaderLayout(layout, constants), { contentFolder: 'Data', listIncludeRoot: ['Data/one/live/fx', 'Data/two/live/fx'] });
    assert.throws(() => readShaderLayout(layout, constants.replace('kB = ', 'kC = ')), /kArrSharedPack/);
});

test('the folder of the including file wins over the include roots', () => {
    const index = new ShaderIndex('/r', { contentFolder: 'C', listIncludeRoot: ['C/engine', 'C/common'] });
    for (const filePath of ['C/game/a.hlsl', 'C/game/x.hlsli', 'C/engine/x.hlsli', 'C/engine/y.hlsli', 'C/common/y.hlsli', 'C/common/z.hlsli'])
        index.setText(filePath, '');
    assert.deepEqual(['x.hlsli', 'y.hlsli', 'z.hlsli', '../common/z.hlsli', 'none.hlsli'].map((spec) => index.resolveInclude('C/game/a.hlsl', spec)),
        ['C/game/x.hlsli', 'C/engine/y.hlsli', 'C/common/z.hlsli', 'C/common/z.hlsli', null]);
});

test('names in included files win, and a definition hides its declaration', () => {
    const index = new ShaderIndex('/r', { contentFolder: 'C', listIncludeRoot: ['C'] });
    index.setText('C/a.hlsl', '#include "b.hlsli"\n');
    index.setText('C/b.hlsli', '#include "b.hlsli"\n#define SW_X 1\nstruct S { float f(); };\nfloat S::f() { return 0; }\n');
    index.setText('C/other.hlsl', '#define SW_X 2\n#define SW_Y 3\nfloat f() { return 1; }\n');
    const find = (name: string, qualifier = '', bMember = false): string[] => index.findSymbols('C/a.hlsl', { name, qualifier, bMember, start: 0, end: 0 }).map((symbol) => `${symbol.path}:${symbol.line}`);
    assert.deepEqual([find('SW_X'), find('SW_Y'), find('f'), find('f', 'S'), find('f', 'T'), find('f', '', true)],
        [['C/b.hlsli:1'], ['C/other.hlsl:1'], ['C/b.hlsli:3'], ['C/b.hlsli:3'], [], ['C/b.hlsli:3']]);
});

test('every include and every Struct::function call of this repository resolves', async (context) => {
    const startTime = Date.now();
    const index = await ShaderIndex.open(kRepositoryRoot);
    const openTime = Date.now() - startTime;
    const listMissing: string[] = [];
    let includeCount = 0;
    let callCount = 0;
    for (const filePath of index.getFiles()) {
        for (const { spec } of index.getFile(filePath)!.listInclude) {
            includeCount += 1;
            // shader_shared.h 의 C++ 갈래만 shared 밖의 `.h` 를 include 한다(린트 shaders). 셰이더 include 뿌리의 파일이 아니다.
            if ((spec.startsWith('shared/') || !spec.endsWith('.h')) && index.resolveInclude(filePath, spec) === null)
                listMissing.push(`${filePath}: ${spec}`);
        }
        for (const [call, qualifier, name] of blankComments(readRepositoryFile(filePath)).matchAll(/\b([A-Za-z_]\w*)::([A-Za-z_]\w*)\s*\(/g)) {
            callCount += 1;
            if (qualifier !== 'vk' && index.findSymbols(filePath, { name, qualifier, bMember: false, start: 0, end: 0 }).length === 0)   // vk:: 는 DXC 의 속성이다
                listMissing.push(`${filePath}: ${call}`);
        }
    }
    context.diagnostic(`셰이더 ${index.getFiles().length}, include ${includeCount}, 멤버 함수 부르기 ${callCount}, 읽기 ${openTime} ms`);
    assert.ok(includeCount > 0 && callCount > 0);
    assert.deepEqual(listMissing, []);
});

test('message snippets are the macros at the head of a usage line, and BEGIN comes with its END', () => {
    const headerText = '/**\n *   SW_GPU_ONE( message, value );                  // one value\n *   SW_GPU_ONE( message, SW_GPU_ARGS( a, b ) );    // two values\n *   SW_GPU_PAIR_BEGIN( checks, message )           // opens\n'
        + ' *   SW_GPU_PAIR_END( checks )                      // closes\n */\n#define SW_GPU_ARGS( a, b ) a, b\n#define SW_GPU_ONE( message, value ) value\n#define SW_GPU_PAIR_BEGIN( checks, message ) checks\n#define SW_GPU_PAIR_END( checks ) checks\n';
    assert.deepEqual(makeMessageSnippets(parseShader(headerText), headerText), [
        { name: 'SW_GPU_ONE', body: 'SW_GPU_ONE( ${1:message}, ${2:value} );', description: 'two values' },
        { name: 'SW_GPU_PAIR_BEGIN', body: 'SW_GPU_PAIR_BEGIN( ${1:checks}, ${2:message} )\n\t$0\nSW_GPU_PAIR_END( ${1:checks} )', description: 'opens' },
    ]);
});

test('every usage macro of the real header gets a snippet', async () => {
    const index = await ShaderIndex.open(kRepositoryRoot);
    const headerPath = index.resolveInclude(`${index.contentFolder}/any.hlsl`, kMessageHeaderSpec)!;
    const headerText = readRepositoryFile(headerPath);
    const listSnippet = makeMessageSnippets(index.getFile(headerPath)!, headerText);
    // 매크로 이름을 여기 다시 적지 않는다 — 적어 두면 헤더에 매크로를 더할 때마다 이 테스트가 진다.
    const uniqueUsage = new Set(Array.from(headerText.matchAll(/^ \*\s+(SW_GPU_\w+)\(/gm), ([, name]) => name).filter((name) => !name.endsWith('_END')));
    assert.ok(uniqueUsage.size > 0, '헤더의 쓰는 법에 매크로가 있다');
    assert.deepEqual(listSnippet.map(({ name }) => name).sort(), Array.from(uniqueUsage).sort());
    assert.ok(listSnippet.every(({ name, body, description }) => body.startsWith(`${name}(`) && description !== ''), '헤더의 쓰는 법에 매크로마다 설명이 있다');
});
