import { test } from 'node:test';
import assert from 'node:assert/strict';
import { VersionCache } from '../../Source/Common/CachedLoad';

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
