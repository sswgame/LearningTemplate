/**
 * @file AssetIndexStoreTest.ts
 * @brief 작업 폴더 색인의 파일 감시 갱신 테스트입니다 — 한 번 진 읽기를 붙들지 않는가.
 */

import assert from 'node:assert/strict';
import * as fs from 'fs';
import * as path from 'path';
import { test } from 'node:test';
import type { WorkspaceFolder } from 'vscode';

import { listCreateEmitter, makeUri } from './VscodeStub';
import { AssetIndexEntry } from '../../Source/Common/AssetIndexStore';
import { kIdentityTablePath, kLayoutTablePath } from '../../Source/Common/ContentLayout';
import { readRepositoryFile } from './Repository';
import { makeTempFolder, writeFiles } from './TempFolder';
import { waitUntil } from './Wait';

const kGuid = 'a'.repeat(32);

test('a failed update is not kept: the next file event reads the whole content again', async (context) => {
    const root = makeTempFolder(context, Object.fromEntries([kLayoutTablePath, kIdentityTablePath].map((tablePath) => [tablePath, readRepositoryFile(tablePath)])));
    const listError: Error[] = [];
    const entry = new AssetIndexEntry({ uri: makeUri(root) } as unknown as WorkspaceFolder, (error) => error !== undefined && listError.push(error));
    context.after(() => entry.dispose());
    await entry.ready;
    const notifyCreated = (filePath: string): void => listCreateEmitter[0].fire(makeUri(path.join(root, filePath)));

    // `.meta` 자리에 폴더가 있으면 읽기가 EISDIR 로 진다
    const brokenPath = 'Content/engine/resource/ui/broken.ui.xml.meta';
    fs.mkdirSync(path.join(root, brokenPath), { recursive: true });
    notifyCreated(brokenPath);
    await waitUntil(() => listError.length > 0, '진 갱신의 알림', 5000);

    // 새 `.meta` 의 이벤트 없이 다른 파일의 이벤트만 와도, 진 뒤라 전체를 다시 읽어 찾는다
    writeFiles(root, { 'Content/engine/resource/ui/a.ui.xml.meta': `<AssetMeta _guid="${kGuid}" _source="a.ui.xml" />` });
    notifyCreated('Content/engine/resource/ui/other.ui.xml');
    await waitUntil(() => entry.index!.find(kGuid).length === 1, '다시 읽은 색인', 5000);
    assert.equal((await entry.ready).find(kGuid).length, 1);
});
