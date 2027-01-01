/**
 * @file FileScanTest.ts
 * @brief `FileScan` 테스트입니다 — glob 정규식, 고정 폴더, 폴더 걷기(걷지 않는 폴더 · 정렬 · 여러 glob).
 */

import assert from 'node:assert/strict';
import { test } from 'node:test';

import * as FileScan from '../../Source/Common/FileScan';
import { makeTempFolder } from './TempFolder';

test('makeGlobRegExp handles **, * and braces', () => {
    const globRe = FileScan.makeGlobRegExp('Source/**/*.{cpp,h}');
    assert.equal(globRe.test('Source/a.cpp'), true);
    assert.equal(globRe.test('Source/x/y/a.h'), true);
    assert.equal(globRe.test('Source/x/a.inl'), false);
    assert.equal(globRe.test('Other/a.cpp'), false);
    assert.equal(FileScan.makeGlobRegExp('a/?.txt').test('a/b.txt'), true);
    assert.equal(FileScan.makeGlobRegExp('a/?.txt').test('a/bc.txt'), false);
    assert.equal(FileScan.getGlobBaseFolder('Source/**/*.cpp'), 'Source');
    assert.equal(FileScan.getGlobBaseFolder('Config/Build/CookContract.json'), 'Config/Build');
    assert.equal(FileScan.getGlobBaseFolder('*.json'), '');
});

test('collectGlobFiles walks nested folders, skips build output and sorts', async (context) => {
    const listPath = ['maps/b.map', 'maps/a.map', 'maps/deep/er/c.map', 'maps/readme.txt', 'maps/build/skipped.map', 'maps/node_modules/x/skipped.map', 'other/d.map', 'top.map'];
    const root = makeTempFolder(context, Object.fromEntries(listPath.map((relativePath) => [relativePath, ''])));
    assert.deepEqual(await FileScan.collectGlobFiles(root, ['maps/**/*.map']), ['maps/a.map', 'maps/b.map', 'maps/deep/er/c.map']);
    assert.deepEqual(await FileScan.collectGlobFiles(root, ['maps/*.map', 'other/*.map', 'maps/a.map']), ['maps/a.map', 'maps/b.map', 'other/d.map'], 'several globs, each file once');
    assert.deepEqual(await FileScan.collectGlobFiles(root, ['*.map']), ['top.map']);
    assert.deepEqual(await FileScan.collectGlobFiles(root, ['missing/**/*.map']), [], 'a folder that does not exist yields nothing');
    assert.deepEqual(await FileScan.collectGlobFiles(root, []), []);
});

test('runPooled keeps at most the given number of works running and takes work added on the way', async () => {
    const listWork = [3, 2, 1];
    const listDone: number[] = [];
    let activeCount = 0;
    let maxActiveCount = 0;
    await FileScan.runPooled(listWork, 2, async (work) => {
        activeCount += 1;
        maxActiveCount = Math.max(maxActiveCount, activeCount);
        await new Promise((resolve) => setTimeout(resolve, 1));
        if (work === 1)
            listWork.push(0);
        listDone.push(work);
        activeCount -= 1;
    });
    assert.deepEqual(listDone.slice().sort(), [0, 1, 2, 3]);
    assert.equal(maxActiveCount, 2);
    await FileScan.runPooled([], 4, () => Promise.reject(new Error('never called')));
    await assert.rejects(FileScan.runPooled([1], 4, () => Promise.reject(new Error('boom'))), /boom/);
});
