/**
 * @file AssetIndexStore.ts
 * @brief 작업 폴더마다 하나인 `AssetIndex` 와 그 파일 감시입니다. 에셋 GUID 기능과 셰이더 기능이 같은 색인을 씁니다(`.meta` 수천 개를 두 번 읽지 않는다).
 */

import * as vscode from 'vscode';

import { AssetIndex } from './AssetIndex';
import { kIdentityTablePath, kLayoutTablePath } from './ContentLayout';
import { hasRootFile } from './Feature';
import { toRelativePath } from './FileScan';
import { watchFiles } from './FileWatch';

/** @brief 파일 이벤트를 모으는 시간입니다. 체크아웃 · 임포트는 이벤트를 수천 개 냅니다. */
const kUpdateDelayMs = 200;

/** @brief 색인이 준비되거나 바뀌었다는 알림입니다. 표가 바뀌어 버린 색인은 `entry` 가 null, 읽지 못했으면 `error` 가 있습니다. */
export interface AssetIndexUpdate { folder: vscode.WorkspaceFolder; entry: AssetIndexEntry | null; error?: Error }

/** @brief 작업 폴더 하나의 색인입니다. */
export class AssetIndexEntry {
    /** @brief 다 읽은 색인입니다. 읽는 중이거나 실패했으면 null 입니다. */
    index: AssetIndex | null = null;
    /** @brief 색인 작업의 사슬입니다. 기다리면 색인을 주고, 마지막 읽기가 실패했으면 던집니다. 다음 파일 이벤트가 다시 읽습니다. */
    ready: Promise<AssetIndex>;
    private _watcher: vscode.FileSystemWatcher | null = null;
    private _timer: NodeJS.Timeout | null = null;
    private readonly _uniqueChangedPath = new Set<string>();
    private _bDisposed = false;

    /** @param _onDidUpdate 색인이 준비되거나 바뀔 때마다 부릅니다. */
    constructor(readonly folder: vscode.WorkspaceFolder, private readonly _onDidUpdate: (error?: Error) => void) {
        this.ready = this._load();
        this._notifyWhenReady();
    }

    dispose(): void {
        this._bDisposed = true;
        if (this._timer !== null)
            clearTimeout(this._timer);
        this._watcher?.dispose();
    }

    private _notifyWhenReady(): void {
        this.ready.then(() => this._notify(), (error: Error) => this._notify(error));
    }

    private _notify(error?: Error): void {
        if (!this._bDisposed)
            this._onDidUpdate(error);
    }

    private async _load(): Promise<AssetIndex> {
        const index = await AssetIndex.open(this.folder.uri.fsPath);
        if (!this._bDisposed)
            this._watch(index);   // 읽기보다 먼저 건다 — 읽는 동안 바뀐 파일을 놓치지 않는다
        return this._update(index, [index.layout.contentFolder]);
    }

    private async _update(index: AssetIndex, listPath: readonly string[]): Promise<AssetIndex> {
        await index.update(listPath);
        this.index = index;
        return index;
    }

    private _watch(index: AssetIndex): void {
        // 폴더를 지우거나 옮기면 폴더 하나만 알리기도 해 `*.meta` 만 보지 않는다.
        this._watcher = vscode.workspace.createFileSystemWatcher(new vscode.RelativePattern(this.folder, `${index.layout.contentFolder}/**`));
        const enqueue = (uri: vscode.Uri): void => {
            this._uniqueChangedPath.add(toRelativePath(index.root, uri.fsPath));
            if (this._timer === null)   // 이벤트마다 미루면 긴 임포트가 끝날 때까지 갱신되지 않는다
                this._timer = setTimeout(() => this._flush(index), kUpdateDelayMs);
        };
        this._watcher.onDidCreate(enqueue);
        this._watcher.onDidDelete(enqueue);
        this._watcher.onDidChange((uri) => {
            if (uri.path.endsWith('.meta'))
                enqueue(uri);
        });
    }

    private _flush(index: AssetIndex): void {
        this._timer = null;
        const listPath = Array.from(this._uniqueChangedPath);
        this._uniqueChangedPath.clear();
        // 앞 읽기가 졌으면 무엇을 놓쳤는지 모르므로 콘텐츠 전체를 다시 읽는다(실패를 붙들지 않는다)
        this.ready = this.ready.then(() => this._update(index, listPath), () => this._update(index, [index.layout.contentFolder]));
        this._notifyWhenReady();
    }
}

export class AssetIndexStore {
    /** @brief 작업 폴더 URI → 색인입니다. */
    private readonly _mapEntry = new Map<string, AssetIndexEntry>();
    private readonly _updateEmitter = new vscode.EventEmitter<AssetIndexUpdate>();
    readonly onDidUpdate = this._updateEmitter.event;
    /** @brief 표가 바뀌면 색인을 버립니다(없거나 틀려서 실패한 색인도 이 길로 되살아난다). */
    private readonly _tableWatcher = watchFiles(`**/{${kLayoutTablePath},${kIdentityTablePath}}`, (uri) => this._dropEntry(vscode.workspace.getWorkspaceFolder(uri)));

    dispose(): void {
        this._mapEntry.forEach((entry) => entry.dispose());
        this._mapEntry.clear();
        this._tableWatcher.dispose();
        this._updateEmitter.dispose();
    }

    /** @brief 작업 폴더의 색인입니다(없으면 만들기 시작한다). 콘텐츠 배치 표가 없는 폴더 · 작업 폴더 밖이면 null 입니다. */
    getEntry(folder: vscode.WorkspaceFolder | undefined): AssetIndexEntry | null {
        if (folder === undefined)
            return null;
        const key = folder.uri.toString();
        let entry = this._mapEntry.get(key);
        if (entry === undefined) {
            if (!hasRootFile(folder, [kLayoutTablePath]))
                return null;
            const created = new AssetIndexEntry(folder, (error) => this._updateEmitter.fire({ folder, entry: created, error }));
            entry = created;
            this._mapEntry.set(key, entry);
        }
        return entry;
    }

    private _dropEntry(folder: vscode.WorkspaceFolder | undefined): void {
        if (folder === undefined)
            return;
        const key = folder.uri.toString();
        this._mapEntry.get(key)?.dispose();
        this._mapEntry.delete(key);
        this._updateEmitter.fire({ folder, entry: null });
    }
}

let s_store: AssetIndexStore | null = null;

/** @brief 확장 하나에 하나인 표입니다. 처음 부를 때 만들고 확장이 꺼질 때 버립니다. */
export function getAssetIndexStore(context: vscode.ExtensionContext): AssetIndexStore {
    if (s_store === null) {
        s_store = new AssetIndexStore();
        context.subscriptions.push(s_store, { dispose: () => { s_store = null; } });
    }
    return s_store;
}
