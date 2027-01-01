/**
 * @file ScanCacheTest.ts
 * @brief `ScanCache` 와 그것을 쓰는 `CatalogScanner.scanAll` 테스트입니다 — 바뀌지 않은 파일을 다시 읽지 않는가, 바뀐 것은 놓치지 않는가.
 */

import assert from 'node:assert/strict';
import * as fs from 'fs';
import * as path from 'path';
import { test, TestContext } from 'node:test';

import * as CatalogProfile from '../../Source/LaunchArgs/CatalogProfile';
import { CatalogScanner, SourceFileSystem } from '../../Source/LaunchArgs/CatalogScanner';
import { ScanCache } from '../../Source/LaunchArgs/ScanCache';
import { makeTempFolder } from '../Common/TempFolder';

/** @brief 소스 둘(전역 변수 하나 · 아무것도 없음)이 든 임시 작업 폴더입니다. */
function makeWorkspace(context: TestContext): string {
    return makeTempFolder(context, { 'src/Fog.cc': 'CVAR( float, fog, 0.5, "f" );\n', 'src/deep/Empty.cc': 'int nothing;\n' });
}

function makeProfile(macroName = 'CVAR'): CatalogProfile.Profile {
    return CatalogProfile.normalizeProfile({ global_variable: { files: ['src/**/*.cc'], macros: [macroName] } });
}

/** @brief 읽은 소스 경로를 적는 파일 읽기입니다(`fs.promises` 에 `readFile` 만 덧씌운다). */
function makeCountingFileSystem(listRead: string[]): SourceFileSystem {
    return {
        ...fs.promises,
        readFile: (filePath, encoding) => {
            listRead.push(path.basename(filePath));
            return fs.promises.readFile(filePath, encoding);
        },
    };
}

/** @brief 새 스캐너로 한 번 훑고 `{ listName, listRead, scanned }` 를 돌려줍니다. */
async function scanOnce(root: string, profile: CatalogProfile.Profile, cachePath: string, bReuseCached = true, versionTag = '1.0.0') {
    const listRead: string[] = [];
    const scanner = new CatalogScanner(root, profile, makeCountingFileSystem(listRead));
    const scanned = await scanner.scanAll(new ScanCache(cachePath, versionTag), bReuseCached);
    return { listName: scanner.makeCatalog().listGlobalVariable.map((variable) => variable.name), listRead: listRead.sort(), scanned };
}

test('a second scan reads no source file and gives the same catalog', async (context) => {
    const root = makeWorkspace(context);
    const cachePath = path.join(root, 'storage', 'CatalogScan.json');
    const first = await scanOnce(root, makeProfile(), cachePath);
    assert.deepEqual(first.listRead, ['Empty.cc', 'Fog.cc']);
    assert.deepEqual(first.scanned, { fileCount: 2, cachedCount: 0, cacheProblem: '' });
    const second = await scanOnce(root, makeProfile(), cachePath);
    assert.deepEqual(second.listRead, [], 'unchanged files - also the one with nothing in it - are not read again');
    assert.deepEqual(second.scanned, { fileCount: 2, cachedCount: 2, cacheProblem: '' });
    assert.deepEqual(second.listName, first.listName);
    assert.deepEqual(second.listName, ['fog']);
});

test('a changed, added or removed file is picked up', async (context) => {
    const root = makeWorkspace(context);
    const cachePath = path.join(root, 'storage', 'CatalogScan.json');
    await scanOnce(root, makeProfile(), cachePath);
    fs.writeFileSync(path.join(root, 'src', 'deep', 'Empty.cc'), 'CVAR( int, added, 1, "a" );\n');
    fs.writeFileSync(path.join(root, 'src', 'New.cc'), 'CVAR( bool, fresh, false, "n" );\n');
    const changed = await scanOnce(root, makeProfile(), cachePath);
    assert.deepEqual(changed.listRead, ['Empty.cc', 'New.cc']);
    assert.deepEqual(changed.listName, ['added', 'fog', 'fresh']);

    fs.rmSync(path.join(root, 'src', 'Fog.cc'));
    const removed = await scanOnce(root, makeProfile(), cachePath);
    assert.deepEqual(removed.listRead, []);
    assert.deepEqual(removed.listName, ['added', 'fresh']);
    assert.equal(Object.keys(JSON.parse(fs.readFileSync(cachePath, 'utf8')).file).includes('src/Fog.cc'), false, 'the removed file leaves the cache');
});

test('a different profile, extension version or a forced rescan ignores what is cached', async (context) => {
    const root = makeWorkspace(context);
    const cachePath = path.join(root, 'storage', 'CatalogScan.json');
    await scanOnce(root, makeProfile(), cachePath);
    const otherMacro = await scanOnce(root, makeProfile('OTHER'), cachePath);
    assert.deepEqual(otherMacro.listRead, ['Empty.cc', 'Fog.cc'], 'the macro list changed what a file yields');
    assert.deepEqual(otherMacro.listName, []);

    await scanOnce(root, makeProfile(), cachePath);
    assert.deepEqual((await scanOnce(root, makeProfile(), cachePath, true, '2.0.0')).listRead, ['Empty.cc', 'Fog.cc'], 'another extension version may parse differently');
    assert.deepEqual((await scanOnce(root, makeProfile(), cachePath, false, '2.0.0')).listRead, ['Empty.cc', 'Fog.cc'], 'a forced rescan reads everything');
    assert.deepEqual((await scanOnce(root, makeProfile(), cachePath, true, '2.0.0')).listRead, [], '... and leaves a fresh cache behind');
});

test('an unreadable or malformed cache file starts empty', async (context) => {
    const root = makeWorkspace(context);
    const cachePath = path.join(root, 'storage', 'CatalogScan.json');
    const first = await scanOnce(root, makeProfile(), cachePath);
    fs.writeFileSync(cachePath, '{ not json');
    assert.deepEqual((await scanOnce(root, makeProfile(), cachePath)).listRead, ['Empty.cc', 'Fog.cc']);

    const json = JSON.parse(fs.readFileSync(cachePath, 'utf8'));
    json.file['src/Fog.cc'][2] = { listGlobalVariable: 'oops' };
    fs.writeFileSync(cachePath, JSON.stringify(json));
    const repaired = await scanOnce(root, makeProfile(), cachePath);
    assert.deepEqual(repaired.listRead, ['Fog.cc'], 'an entry with the wrong shape is dropped, the rest is kept');
    assert.deepEqual(repaired.listName, first.listName);
});

test('a cache that cannot be saved still gives the catalog and names the problem', async (context) => {
    const root = makeWorkspace(context);
    const fileSystem = { ...fs.promises, rename: () => Promise.reject(new Error('EPERM')) };
    const scanner = new CatalogScanner(root, makeProfile());
    const scanned = await scanner.scanAll(new ScanCache(path.join(root, 'storage', 'CatalogScan.json'), '1.0.0', fileSystem));
    assert.equal(scanned.cacheProblem, 'EPERM');
    assert.deepEqual(scanner.makeCatalog().listGlobalVariable.map((variable) => variable.name), ['fog']);
});

test('overlapping scans of two profiles do not leave results of one under the signature of the other', async (context) => {
    const root = makeWorkspace(context);
    const cachePath = path.join(root, 'storage', 'CatalogScan.json');
    const cache = new ScanCache(cachePath, '1.0.0');
    // 앞 스캔(OTHER)의 읽기를 뒤 스캔(CVAR)이 캐시를 연 뒤까지 붙잡고, 뒤 스캔은 앞 스캔이 끝난 뒤에 캐시를 찾는다.
    let releaseRead!: () => void;
    const readGate = new Promise<void>((resolve) => {
        releaseRead = resolve;
    });
    const slowFileSystem: SourceFileSystem = { ...fs.promises, readFile: async (filePath, encoding) => {
        await readGate;
        return fs.promises.readFile(filePath, encoding);
    } };
    const slowScan = new CatalogScanner(root, makeProfile('OTHER'), slowFileSystem).scanAll(cache);
    const lateFileSystem: SourceFileSystem = { ...fs.promises, stat: async (filePath) => {
        releaseRead();
        await slowScan;
        return fs.promises.stat(filePath);
    } };
    await new CatalogScanner(root, makeProfile(), lateFileSystem).scanAll(cache);
    assert.deepEqual((await scanOnce(root, makeProfile(), cachePath)).listName, ['fog']);
});

test('a file that cannot be read is not remembered as empty', async (context) => {
    const root = makeWorkspace(context);
    const cache = new ScanCache(path.join(root, 'storage', 'CatalogScan.json'), '1.0.0');
    let bLocked = true;
    const fileSystem: SourceFileSystem = {
        ...fs.promises,
        readFile: (filePath, encoding) => (bLocked && filePath.endsWith('Fog.cc') ? Promise.reject(new Error('EBUSY')) : fs.promises.readFile(filePath, encoding)),
    };
    const scanner = new CatalogScanner(root, makeProfile(), fileSystem);
    await scanner.scanAll(cache);
    assert.deepEqual(scanner.makeCatalog().listGlobalVariable, []);
    bLocked = false;
    await scanner.scanAll(cache);
    assert.deepEqual(scanner.makeCatalog().listGlobalVariable.map((variable) => variable.name), ['fog']);
});
