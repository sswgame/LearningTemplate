'use strict';

/**
 * @file FileScanTest.js
 * @brief `FileGlob` 테스트입니다 — glob 정규식, 고정 폴더, 폴더 걷기(걷지 않는 폴더 · 정렬 · 여러 glob).
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const test = require('node:test');

const FileGlob = require('../../Source/Common/FileGlob');

test('makeGlobRegExp handles **, * and braces', () => {
    const globRe = FileGlob.makeGlobRegExp('Source/**/*.{cpp,h}');
    assert.equal(globRe.test('Source/a.cpp'), true);
    assert.equal(globRe.test('Source/x/y/a.h'), true);
    assert.equal(globRe.test('Source/x/a.inl'), false);
    assert.equal(globRe.test('Other/a.cpp'), false);
    assert.equal(FileGlob.makeGlobRegExp('a/?.txt').test('a/b.txt'), true);
    assert.equal(FileGlob.makeGlobRegExp('a/?.txt').test('a/bc.txt'), false);
    assert.equal(FileGlob.getGlobBaseFolder('Source/**/*.cpp'), 'Source');
    assert.equal(FileGlob.getGlobBaseFolder('Config/Build/CookContract.json'), 'Config/Build');
    assert.equal(FileGlob.getGlobBaseFolder('*.json'), '');
});

test('collectGlobFiles walks nested folders, skips build output and sorts', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-args-glob-'));
    try {
        for (const relativePath of ['maps/b.map', 'maps/a.map', 'maps/deep/er/c.map', 'maps/readme.txt', 'maps/build/skipped.map', 'maps/node_modules/x/skipped.map', 'other/d.map', 'top.map']) {
            fs.mkdirSync(path.dirname(path.join(root, relativePath)), { recursive: true });
            fs.writeFileSync(path.join(root, relativePath), '');
        }
        assert.deepEqual(await FileGlob.collectGlobFiles(root, ['maps/**/*.map']), ['maps/a.map', 'maps/b.map', 'maps/deep/er/c.map']);
        assert.deepEqual(await FileGlob.collectGlobFiles(root, ['maps/*.map', 'other/*.map', 'maps/a.map']), ['maps/a.map', 'maps/b.map', 'other/d.map'], 'several globs, each file once');
        assert.deepEqual(await FileGlob.collectGlobFiles(root, ['*.map']), ['top.map']);
        assert.deepEqual(await FileGlob.collectGlobFiles(root, ['missing/**/*.map']), [], 'a folder that does not exist yields nothing');
        assert.deepEqual(await FileGlob.collectGlobFiles(root, []), []);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test('runPooled keeps at most the given number of works running and takes work added on the way', async () => {
    const listWork = [3, 2, 1];
    const listDone = [];
    let activeCount = 0;
    let maxActiveCount = 0;
    await FileGlob.runPooled(listWork, 2, async (work) => {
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
    await FileGlob.runPooled([], 4, () => Promise.reject(new Error('never called')));
    await assert.rejects(FileGlob.runPooled([1], 4, () => Promise.reject(new Error('boom'))), /boom/);
});
