'use strict';

/**
 * @file ScanCache.js
 * @brief 소스 파일마다의 스캔 결과를 디스크에 두어, 고친 시각과 크기가 그대로인 파일은 다시 읽지 않게 합니다.
 * @details 카탈로그를 처음 만들 때 드는 시간은 거의 다 파일 읽기입니다(이 저장소: 6680 파일 · 69 MB). 결과가 든 파일은 그중 몇 백 개뿐이라
 *          "이 파일에는 없다" 도 함께 적어 둡니다. 다음 시작은 파일마다 `stat` 한 번으로 끝나고, 바뀐 파일만 읽습니다.
 *          캐시는 서명(프로필에서 스캔에 닿는 칸)과 판 표식(확장 판)이 같을 때만 씁니다 — 하나라도 다르면 빈 캐시로 시작합니다.
 *          파일은 VS Code 가 주는 작업 영역 저장 폴더에 둡니다(저장소 밖). 읽지 못하거나 모양이 틀리면 버리고 다시 만듭니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/ScanCacheTest.js`).
 */

const fs = require('fs');
const path = require('path');

/** @brief 캐시 파일 형식 판입니다. 형식을 바꾸면 올리고, 다른 판은 읽지 않습니다. */
const kFormatVersion = 0;

/** @brief 객체인지(배열 · null 제외) 묻습니다. */
function isPlainObjectInternal(value) {
    return value !== null && typeof value === 'object' && Array.isArray(value) === false;
}

/** @brief 캐시에서 읽은 파일 결과가 스캐너가 쓰는 모양(null, 또는 목록 셋)인지 묻습니다. */
function isFileResultInternal(value) {
    if (value === null)
        return true;
    return isPlainObjectInternal(value) && Array.isArray(value.listGlobalVariable) && Array.isArray(value.listEnum) && Array.isArray(value.listProblem);
}

/**
 * @brief 스캔 한 번이 읽고 채우는 기록입니다. `ScanCache.open` 이 스캔마다 새로 만듭니다.
 * @details 스캔끼리 기록을 나눠 갖지 않습니다 — 앞 스캔이 늦게 `put` 한 옛 프로필의 결과가 뒤 스캔의 서명으로 저장되는 일이 없습니다.
 */
class ScanRecord {
    /**
     * @param mapEntry 저장소 기준 경로 → `{ mtimeMs, size, result }` 입니다(캐시 파일에서 읽은 것).
     * @param bDirty 디스크와 이미 다른지입니다(쓸 캐시가 없던 때).
     * @param writeEntries `(mapEntry) → Promise` — 이 기록을 캐시 파일에 씁니다.
     */
    constructor(mapEntry, bDirty, writeEntries) {
        /** @brief 저장소 기준 경로 → `{ mtimeMs, size, result }` 입니다. */
        this._mapEntry = mapEntry;
        /** @brief 디스크와 달라졌는지입니다. */
        this._bDirty = bDirty;
        /** @brief 캐시 파일에 쓰는 함수입니다. */
        this._writeEntries = writeEntries;
    }

    /** @brief 고친 시각과 크기가 같은 기록입니다. 없으면 undefined 입니다. */
    find(relativePath, mtimeMs, size) {
        const entry = this._mapEntry.get(relativePath);
        return entry !== undefined && entry.mtimeMs === mtimeMs && entry.size === size ? entry : undefined;
    }

    /** @brief 파일 하나의 결과를 적습니다. `result` 는 스캐너의 파일 결과이거나 null(담긴 것 없음)입니다. */
    put(relativePath, mtimeMs, size, result) {
        this._mapEntry.set(relativePath, { mtimeMs, size, result });
        this._bDirty = true;
    }

    /** @brief 지금 있는 파일(@p listLivePath)의 기록만 남기고, 달라졌으면 캐시 파일에 씁니다. 쓰지 못하면 거절합니다. */
    async save(listLivePath) {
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
class ScanCache {
    /**
     * @param filePath 캐시 파일 절대 경로입니다.
     * @param versionTag 스캔 논리의 판 표식(확장 판)입니다. 다르면 캐시를 버립니다.
     * @param fileSystem `fs.promises` 모양의 파일 읽기 · 쓰기입니다.
     */
    constructor(filePath, versionTag, fileSystem = fs.promises) {
        /** @brief 캐시 파일 절대 경로입니다. */
        this._filePath = filePath;
        /** @brief 스캔 논리의 판 표식입니다. */
        this._versionTag = versionTag;
        /** @brief 파일 읽기 · 쓰기입니다. */
        this._fileSystem = fileSystem;
        /** @brief 쓰기를 차례로 세우는 약속 사슬입니다(임시 파일 하나를 겹쳐 쓰지 않게). */
        this._writeChain = Promise.resolve();
    }

    /**
     * @brief 스캔 한 번의 기록을 엽니다.
     * @param signature 프로필에서 스캔에 닿는 칸의 서명입니다. 캐시 파일의 서명 · 판이 다르거나 읽지 못하면 빈 기록입니다.
     * @param bReuseCached false 면 캐시 파일을 읽지 않고 빈 기록으로 시작합니다(처음부터 다시 읽을 때).
     */
    async open(signature, bReuseCached = true) {
        const mapEntry = bReuseCached ? await this._readEntries(signature) : null;
        return new ScanRecord(mapEntry === null ? new Map() : mapEntry, mapEntry === null, (mapWritten) => this._writeEntries(signature, mapWritten));
    }

    /** @brief 캐시 파일의 기록을 읽습니다. 쓸 수 없으면(없음 · 깨짐 · 서명이나 판이 다름) null 입니다. */
    async _readEntries(signature) {
        let json;
        try {
            json = JSON.parse(await this._fileSystem.readFile(this._filePath, 'utf8'));
        } catch (error) {
            return null;
        }
        const bUsable = isPlainObjectInternal(json) && json.format_version === kFormatVersion && json.version_tag === this._versionTag
            && json.signature === signature && isPlainObjectInternal(json.file);
        if (bUsable === false)
            return null;
        const mapEntry = new Map();
        for (const [relativePath, entry] of Object.entries(json.file)) {
            if (Array.isArray(entry) && typeof entry[0] === 'number' && typeof entry[1] === 'number' && isFileResultInternal(entry[2]))
                mapEntry.set(relativePath, { mtimeMs: entry[0], size: entry[1], result: entry[2] });
        }
        return mapEntry;
    }

    /** @brief 기록을 캐시 파일에 씁니다(임시 파일에 쓰고 바꿔 넣는다). */
    _writeEntries(signature, mapEntry) {
        const file = {};
        for (const [relativePath, entry] of mapEntry)
            file[relativePath] = [entry.mtimeMs, entry.size, entry.result];
        const text = JSON.stringify({ format_version: kFormatVersion, version_tag: this._versionTag, signature, file });
        const write = async () => {
            await this._fileSystem.mkdir(path.dirname(this._filePath), { recursive: true });
            const temporaryPath = `${this._filePath}.tmp`;
            await this._fileSystem.writeFile(temporaryPath, text, 'utf8');
            await this._fileSystem.rename(temporaryPath, this._filePath);
        };
        this._writeChain = this._writeChain.then(write, write);
        return this._writeChain;
    }
}

module.exports = {
    ScanCache,
};
