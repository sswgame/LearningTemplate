import assert from 'node:assert/strict';
import { test } from 'node:test';

import { SerialQueue } from '../../Source/Common/SerialQueue';

test('runs one at a time in the order queued, and a failure does not stop the next', async () => {
    const queue = new SerialQueue();
    const listStep: string[] = [];
    let releaseFirst = (): void => {};
    const first = queue.run(async () => {
        listStep.push('first begins');
        await new Promise<void>((resolve) => { releaseFirst = resolve; });
        throw new Error('first');
    });
    const second = queue.run(async () => {
        listStep.push('second begins');
        return 2;
    });
    await new Promise((resolve) => setImmediate(resolve));
    assert.deepEqual(listStep, ['first begins']);
    releaseFirst();
    await assert.rejects(first, /first/);
    assert.equal(await second, 2);
});
