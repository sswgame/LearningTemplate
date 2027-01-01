/**
 * @file ScanCache.ts
 * @brief 소스 파일마다의 스캔 결과를 디스크에 두어, 고친 시각과 크기가 그대로인 파일은 다시 읽지 않게 합니다.
 * @details 카탈로그를 처음 만들 때 드는 시간은 거의 다 파일 읽기입니다(이 저장소: 6680 파일 · 69 MB). 결과가 든 파일은 그중 몇 백 개뿐이라
 *          "이 파일에는 없다" 도 함께 적어 둡니다. 다음 시작은 파일마다 `stat` 한 번으로 끝나고, 바뀐 파일만 읽습니다.
 *          캐시는 서명(프로필에서 스캔에 닿는 칸)과 판 표식(확장 판)이 같을 때만 씁니다 — 하나라도 다르면 빈 캐시로 시작합니다.
 *          파일은 VS Code 가 주는 작업 영역 저장 폴더에 둡니다(저장소 밖). 읽지 못하거나 모양이 틀리면 버리고 다시 만듭니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/LaunchArgs/ScanCacheTest.ts`).
 */

import * as fs from 'fs';

import { isPlainObject, replaceFile } from '../Common/JSONFile';
import type { FileResult } from './CatalogScanner';

/** @brief 캐시 파일 형식 판입니다. 형식을 바꾸면 올리고, 다른 판은 읽지 않습니다. */
const kFormatVersion = 0;

interface CacheEntry { mtimeMs: number; size: number; result: FileResult | null }

/** @brief `fs.promises` 모양의 파일 읽기 · 쓰기입니다. 테스트가 바꿔 끼웁니다. */
export interface CacheFileSystem {
    readFile(filePath: string, encoding: 'utf8'): Promise<string>;
    mkdir(folderPath: string, options: { recursive: true }): Promise<unknown>;
    writeFile(filePath: string, text: string, encoding: 'utf8'): Promise<void>;
    rename(from: string, to: string): Promise<void>;
}

/** @brief 캐시에서 읽은 파일 결과가 스캐너가 쓰는 모양(null, 또는 목록 셋)인지 묻습니다. */
function isFileResult(value: unknown): value is FileResult | null {
    return value === null || isPlainObject(value) && Array.isArray(value.listGlobalVariable) && Array.isArray(value.listEnum) && Array.isArray(value.listProblem);
}

/**
 * @brief 스캔 한 번이 읽고 채우는 기록입니다. `ScanCache.open` 이 스캔마다 새로 만듭니다.
 * @details 스캔끼리 기록을 나눠 갖지 않습니다 — 앞 스캔이 늦게 `put` 한 옛 프로필의 결과가 뒤 스캔의 서명으로 저장되는 일이 없습니다.
 */
export class ScanRecord {
    /** @brief 저장소 기준 경로 → `{ mtimeMs, size, result }` 입니다. */
    private _mapEntry: Map<string, CacheEntry>;
    /** @brief 디스크와 달라졌는지입니다. */
    private _bDirty: boolean;
    /** @brief 캐시 파일에 쓰는 함수입니다. */
    private _writeEntries: (mapEntry: Map<string, CacheEntry>) => Promise<void>;

    /**
     * @param mapEntry 저장소 기준 경로 → `{ mtimeMs, size, result }` 입니다(캐시 파일에서 읽은 것).
     * @param bDirty 디스크와 이미 다른지입니다(쓸 캐시가 없던 때).
     * @param writeEntries `(mapEntry) → Promise` — 이 기록을 캐시 파일에 씁니다.
     */
    constructor(mapEntry: Map<string, CacheEntry>, bDirty: boolean, writeEntries: (mapEntry: Map<string, CacheEntry>) => Promise<void>) {
        this._mapEntry = mapEntry;
        this._bDirty = bDirty;
        this._writeEntries = writeEntries;
    }

    /** @brief 고친 시각과 크기가 같은 기록입니다. 없으면 undefined 입니다. */
    find(relativePath: string, mtimeMs: number, size: number): CacheEntry | undefined {
        const entry = this._mapEntry.get(relativePath);
        return entry !== undefined && entry.mtimeMs === mtimeMs && entry.size === size ? entry : undefined;
    }

    /** @brief 파일 하나의 결과를 적습니다. `result` 는 스캐너의 파일 결과이거나 null(담긴 것 없음)입니다. */
    put(relativePath: string, mtimeMs: number, size: number, result: FileResult | null): void {
        this._mapEntry.set(relativePath, { mtimeMs, size, result });
        this._bDirty = true;
    }

    /** @brief 지금 있는 파일(@p listLivePath)의 기록만 남기고, 달라졌으면 캐시 파일에 씁니다. 쓰지 못하면 거절합니다. */
    async save(listLivePath: string[]): Promise<void> {
        const uniqueLivePath = new Set(listLivePath);
        for (const relativePath of Array.from(this._mapEntry.keys())) {
            if (uniqueLivePath.has(relativePath) === false) {
                this._mapEntry.delete(relativePath);
                this._bDirty = true;
            }
        }
        if (this._bDirty === false)
            return;
        await this._writeEntries(this._mapEntry);
        this._bDirty = false;
    }
}

/**
 * @brief 스캔 결과 캐시 파일 하나입니다. `CatalogScanner.scanAll` 이 `open` 으로 그 스캔의 기록을 받습니다.
 */
export class ScanCache {
    /** @brief 캐시 파일 절대 경로입니다. */
    private _filePath: string;
    /** @brief 스캔 논리의 판 표식입니다. */
    private _versionTag: string;
    /** @brief 파일 읽기 · 쓰기입니다. */
    private _fileSystem: CacheFileSystem;
    /** @brief 쓰기를 차례로 세우는 약속 사슬입니다(임시 파일 하나를 겹쳐 쓰지 않게). */
    private _writeChain: Promise<void> = Promise.resolve();

    /**
     * @param filePath 캐시 파일 절대 경로입니다.
     * @param versionTag 스캔 논리의 판 표식(확장 판)입니다. 다르면 캐시를 버립니다.
     * @param fileSystem `fs.promises` 모양의 파일 읽기 · 쓰기입니다.
     */
    constructor(filePath: string, versionTag: string, fileSystem: CacheFileSystem = fs.promises) {
        this._filePath = filePath;
        this._versionTag = versionTag;
        this._fileSystem = fileSystem;
    }

    /**
     * @brief 스캔 한 번의 기록을 엽니다.
     * @param signature 프로필에서 스캔에 닿는 칸의 서명입니다. 캐시 파일의 서명 · 판이 다르거나 읽지 못하면 빈 기록입니다.
     * @param bReuseCached false 면 캐시 파일을 읽지 않고 빈 기록으로 시작합니다(처음부터 다시 읽을 때).
     */
    async open(signature: string, bReuseCached = true): Promise<ScanRecord> {
        const mapEntry = bReuseCached ? await this._readEntries(signature) : null;
        return new ScanRecord(mapEntry ?? new Map(), mapEntry === null, (mapWritten) => this._writeEntries(signature, mapWritten));
    }

    /** @brief 캐시 파일의 기록을 읽습니다. 쓸 수 없으면(없음 · 깨짐 · 서명이나 판이 다름) null 입니다. */
    private async _readEntries(signature: string): Promise<Map<string, CacheEntry> | null> {
        let json: unknown;
        try {
            json = JSON.parse(await this._fileSystem.readFile(this._filePath, 'utf8'));
        } catch {
            return null;
        }
        if (!isPlainObject(json) || json.format_version !== kFormatVersion || json.version_tag !== this._versionTag
            || json.signature !== signature || !isPlainObject(json.file))
            return null;
        const mapEntry = new Map<string, CacheEntry>();
        for (const [relativePath, entry] of Object.entries(json.file)) {
            if (Array.isArray(entry) && typeof entry[0] === 'number' && typeof entry[1] === 'number' && isFileResult(entry[2]))
                mapEntry.set(relativePath, { mtimeMs: entry[0], size: entry[1], result: entry[2] });
        }
        return mapEntry;
    }

    /** @brief 기록을 캐시 파일에 씁니다. */
    private _writeEntries(signature: string, mapEntry: Map<string, CacheEntry>): Promise<void> {
        const file = Object.fromEntries(Array.from(mapEntry, ([relativePath, entry]) => [relativePath, [entry.mtimeMs, entry.size, entry.result]]));
        const text = JSON.stringify({ format_version: kFormatVersion, version_tag: this._versionTag, signature, file });
        const write = (): Promise<void> => replaceFile(this._filePath, text, this._fileSystem);
        this._writeChain = this._writeChain.then(write, write);
        return this._writeChain;
    }
}
