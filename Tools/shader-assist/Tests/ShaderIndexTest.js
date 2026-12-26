'use strict';

/**
 * @file ShaderIndexTest.js
 * @brief 색인과 자동 완성 조각 테스트입니다 — 이 저장소의 진짜 셰이더 전부로 include 와 이름을 풉니다.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const test = require('node:test');

const { kMessageHeaderSpec, kMessageIDHeaderSpec, makeMessageSnippets } = require('../Source/MessageSnippet');
const { ShaderIndex, readShaderLayout } = require('../Source/ShaderIndex');
const { maskComments } = require('../Source/ShaderText');

const kRepositoryRoot = path.resolve(__dirname, '../../..');

function readRepositoryFile(filePath) {
    return fs.readFileSync(path.join(kRepositoryRoot, filePath), 'utf8');
}

test('include roots come from the C++ constants, and a table that cannot be read is an error', () => {
    const layout = JSON.stringify({ _contentFolder: 'Data', _kindFolders: [{ _folder: 'live', _kind: 'authored' }] });
    const constants = 'const utf8* kA = "one";\nconst utf8* kB = "two";\nconst utf8* kArrSharedPack[] = { kA, kB };\nconst utf8* kShaderFolder = "fx";';
    assert.deepEqual(readShaderLayout(layout, constants), { contentFolder: 'Data', listIncludeRoot: ['Data/one/live/fx', 'Data/two/live/fx'] });
    assert.throws(() => readShaderLayout(layout, constants.replace('kB = ', 'kC = ')), /kArrSharedPack/);
    assert.throws(() => readShaderLayout('{}', constants), /_contentFolder/);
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
    const find = (name, qualifier = '', bMember = false) => index.findSymbols('C/a.hlsl', { name, qualifier, bMember }).map((symbol) => `${symbol.path}:${symbol.line}`);
    assert.deepEqual([find('SW_X'), find('SW_Y'), find('f'), find('f', 'S'), find('f', 'T'), find('f', '', true)],
        [['C/b.hlsli:1'], ['C/other.hlsl:1'], ['C/b.hlsli:3'], ['C/b.hlsli:3'], [], ['C/b.hlsli:3']]);
});

test('every include and every Struct::function call of this repository resolves', async (context) => {
    const startTime = Date.now();
    const index = await ShaderIndex.open(kRepositoryRoot);
    const openTime = Date.now() - startTime;
    const listMissing = [];
    let includeCount = 0;
    let callCount = 0;
    for (const filePath of index.getFiles()) {
        for (const { spec } of index.getFile(filePath).listInclude) {
            includeCount += 1;
            // shader_shared.hlsli 의 C++ 갈래만 `.h` 를 include 한다(린트 shaders). 셰이더 include 뿌리의 파일이 아니다.
            if (!spec.endsWith('.h') && index.resolveInclude(filePath, spec) === null)
                listMissing.push(`${filePath}: ${spec}`);
        }
        for (const [call, qualifier, name] of maskComments(readRepositoryFile(filePath)).matchAll(/\b([A-Za-z_]\w*)::([A-Za-z_]\w*)\s*\(/g)) {
            callCount += 1;
            if (qualifier !== 'vk' && index.findSymbols(filePath, { name, qualifier, bMember: false }).length === 0)   // vk:: 는 DXC 의 속성이다
                listMissing.push(`${filePath}: ${call}`);
        }
    }
    context.diagnostic(`셰이더 ${index.getFiles().length}, include ${includeCount}, 멤버 함수 부르기 ${callCount}, 읽기 ${openTime} ms`);
    assert.ok(includeCount > 0 && callCount > 0);
    assert.deepEqual(listMissing, []);
});

test('message snippets follow the macros of the real header', async () => {
    const index = await ShaderIndex.open(kRepositoryRoot);
    const [headerPath, idHeaderPath] = [kMessageHeaderSpec, kMessageIDHeaderSpec].map((spec) => index.resolveInclude(`${index.contentFolder}/any.hlsl`, spec));
    const listSnippet = makeMessageSnippets(index.getFile(headerPath), index.getFile(idHeaderPath), readRepositoryFile(headerPath));
    const mapSnippet = new Map(listSnippet.map((snippet) => [snippet.name, snippet]));
    assert.deepEqual(Array.from(mapSnippet.keys()).sort(), ['SW_GPU_ASSERT', 'SW_GPU_ASSERT_ARGS', 'SW_GPU_CHECK', 'SW_GPU_CHECKS_BEGIN', 'SW_GPU_LOG', 'SW_GPU_MESSAGE_PIXEL', 'SW_GPU_MESSAGE_THREAD', 'SW_GPU_PRINT']);
    assert.equal(mapSnippet.get('SW_GPU_MESSAGE_THREAD').body, 'SW_GPU_MESSAGE_THREAD( ${1:message}, ${2:thread} );');
    assert.equal(mapSnippet.get('SW_GPU_CHECKS_BEGIN').body, 'SW_GPU_CHECKS_BEGIN( ${1:checks}, ${2:message} )\n\t$0\nSW_GPU_CHECKS_END( ${1:checks} )');
    assert.match(mapSnippet.get('SW_GPU_ASSERT').body, /^SW_GPU_ASSERT\( \$\{1:message\}, \$\{2:condition\}, \$\{3\|SW_GPU_ASSERT_ID_\w+(?:,SW_GPU_ASSERT_ID_\w+)+\|\}, \$\{4:value\} \);$/);
    assert.ok(listSnippet.every(({ description }) => description !== ''), '헤더의 쓰는 법에 매크로마다 설명이 있다');
});
