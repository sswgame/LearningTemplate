// 성능을 위해 둔 캐시 · 색인 · 동시 실행이 결과를 바꾸지 않는지 본다.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { FileIndex } from '../../Source/ClangdAssist/Text/Includes';
import { unindexed } from '../../Source/ClangdAssist/IndexState';
import { maskCode } from '../../Source/Common/CppText';
import { VersionCache } from '../../Source/Common/CachedLoad';
import { mapLimit } from '../../Source/ClangdAssist/Refactor/MoveFile';

test('maskCode: 큰 글을 여러 개 번갈아 가려도 글마다 제 결과를 준다', () => {
    const texts = Array.from({ length: 12 }, (_, i) => `int value${i} = 0; // 주석 ${i}\n`.repeat(200) + `const char* s${i} = "문자열 ${i}";\n`);
    const expected = texts.map(t => t.replace(/\/\/ 주석 \d+/g, m => ' '.repeat(m.length)).replace(/"문자열 \d+"/, m => `"${' '.repeat(m.length - 2)}"`));
    // 캐시 크기(8)를 넘겨 밀려난 글과 남은 글을 모두 다시 본다
    for (const round of [0, 1, 2]) {
        for (const [i, text] of texts.entries()) assert.equal(maskCode(text), expected[i], `${round} 회 ${i}`);
        assert.equal(maskCode(texts[0]), expected[0]);
    }
});

test('색인 상태: DB 나 색인 폴더가 바뀌면 다시 읽는다', () => {
    const root = mkdtempSync(join(tmpdir(), 'clangd-assist-cache-'));
    try {
        const database = join(root, 'compile_commands.json');
        const index = join(root, '.cache/clangd/index');
        mkdirSync(index, { recursive: true });
        writeFileSync(database, JSON.stringify([{ file: 'a.cpp' }]));
        assert.deepEqual(unindexed(root), { missing: 1, total: 1 });
        assert.deepEqual(unindexed(root), { missing: 1, total: 1 });
        writeFileSync(join(index, 'a.cpp.0123456789ABCDEF.idx'), '');
        assert.deepEqual(unindexed(root), { missing: 0, total: 1 });
        writeFileSync(database, JSON.stringify([{ file: 'a.cpp' }, { file: 'b.cpp' }, { file: 'app.rc' }]));
        assert.deepEqual(unindexed(root), { missing: 1, total: 2 });
    } finally {
        rmSync(root, { recursive: true, force: true });
    }
});

test('파일 색인: 대소문자를 가리지 않고, 끝이 맞는 파일 수는 폴더 경계에서만 센다', () => {
    const index = new FileIndex(['/p/Src/a/W.h', '/p/src/b/w.h', '/p/src/b/vw.h', '/p/src/use.cpp']);
    assert.ok(index.has('/P/SRC/A/w.h') && !index.has('/p/src/a/x.h'));
    assert.equal(index.countEndingWith('w.h'), 2);
    assert.equal(index.countEndingWith('a/w.h'), 1);
    assert.equal(index.countEndingWith('missing.h'), 0);
});

test('판 캐시: 같은 판은 한 번만 계산하고 실패는 남기지 않는다', async () => {
    const cache = new VersionCache<number>();
    let calls = 0;
    const compute = async (): Promise<number> => ++calls;
    assert.deepEqual(await Promise.all([cache.get('a', 1, compute), cache.get('a', 1, compute)]), [1, 1]);
    assert.equal(await cache.get('a', 2, compute), 2);
    assert.equal(await cache.get('b', 2, compute), 3);
    await assert.rejects(cache.get('c', 1, async () => { throw new Error('clangd 없음'); }));
    assert.equal(await cache.get('c', 1, compute), 4);
    cache.delete('a');
    assert.equal(await cache.get('a', 2, compute), 5);
});

test('mapLimit: 넣은 순서로 돌려주고 한 번에 limit 개만 돈다', async () => {
    let running = 0;
    let peak = 0;
    const out = await mapLimit([5, 1, 4, 2, 3, 0], 2, async n => {
        peak = Math.max(peak, ++running);
        await new Promise(done => setTimeout(done, n));
        running--;
        return n * 10;
    });
    assert.deepEqual(out, [50, 10, 40, 20, 30, 0]);
    assert.equal(peak, 2);
    assert.deepEqual(await mapLimit([], 4, async (n: number) => n), []);
});
