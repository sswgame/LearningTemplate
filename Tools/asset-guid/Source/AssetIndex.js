'use strict';

/**
 * @file AssetIndex.js
 * @brief 콘텐츠의 `.meta` 를 읽어 GUID → 에셋을 푸는 색인입니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details GUID 의 출처는 둘입니다: 곁 `<파일>.meta` 의 `_guid`, 임포트 원본 `.meta` 의 `_listOutput` 줄(산출물마다 결정적 id).
 *          산출물 자리에 자기 `.meta` 가 있으면 그 파일이 이기고 줄은 오르지 않습니다(`Scripts/assets/asset_guid.py` 의 `evaluate_identities` 와 같다).
 */

const fs = require('fs');
const path = require('path');

const { kLayoutTablePath, kIdentityTablePath, ContentLayout } = require('./ContentLayout');

const kMetaExtension = '.meta';
/** @brief 한 번에 여는 `.meta` 수입니다. 모두 한꺼번에 열면 파일 핸들 상한에 닿습니다. */
const kReadBatchSize = 64;
const kMapXmlEntity = Object.freeze({ amp: '&', lt: '<', gt: '>', quot: '"', apos: '\'' });

/** @brief 여는 태그의 속성 글을 `{ 이름: 값 }` 으로 바꿉니다. */
function readAttributesInternal(text) {
    const attributes = {};
    for (const match of text.matchAll(/([\w:]+)\s*=\s*"([^"]*)"/g))
        attributes[match[1]] = match[2].replace(/&(amp|lt|gt|quot|apos);/g, (whole, name) => kMapXmlEntity[name]);
    return attributes;
}

/**
 * @brief `.meta` 글에서 GUID 와 산출물 표를 읽습니다. 꼴이 틀리면 null 입니다.
 * @details `.meta` 는 도구(C++ `AssetMeta::toXML` · `asset-ids`)만 쓰므로 그 꼴만 읽습니다(긴 줄은 속성 사이에서 줄이 바뀐다).
 * @return `{ guid, listOutput: [{ name, guid }] }`
 */
function parseMeta(text) {
    const root = /^\uFEFF?\s*(?:<\?xml[^>]*\?>\s*)?<AssetMeta((?:\s+[\w:]+\s*=\s*"[^"]*")*)\s*\/?>/.exec(text);
    const guid = root === null ? undefined : readAttributesInternal(root[1])._guid;
    if (!isGuidInternal(guid))
        return null;
    const block = /<_listOutput>([\s\S]*?)<\/_listOutput>/.exec(text);
    const listOutput = Array.from(block === null ? [] : block[1].matchAll(/<AssetImportOutput((?:\s+[\w:]+\s*=\s*"[^"]*")*)\s*\/>/g), (match) => {
        const attributes = readAttributesInternal(match[1]);
        return { name: attributes._name, guid: attributes._guid };
    });
    return listOutput.every((output) => output.name && isGuidInternal(output.guid)) ? { guid, listOutput } : null;
}

function isGuidInternal(text) {
    return typeof text === 'string' && /^[0-9a-f]{32}$/.test(text);
}

class AssetIndex {
    /** @param root 저장소 루트의 절대 경로입니다. @param layout 콘텐츠 배치입니다. */
    constructor(root, layout) {
        this.root = root;
        this.layout = layout;
        /** @brief `.meta` 의 저장소 경로 → `parseMeta` 의 결과(읽지 못했으면 null)입니다. */
        this._mapMeta = new Map();
        /** @brief `_mapMeta` 에서 낸 `{ mapTarget, listTarget, listProblem }`. 바뀌면 null 로 두고 물을 때 다시 냅니다. */
        this._resolved = null;
    }

    /** @brief 두 설정 표를 읽어 빈 색인을 만듭니다. 표가 없거나 틀리면 던집니다. */
    static async open(root) {
        const [layoutTable, identityTable] = await Promise.all([kLayoutTablePath, kIdentityTablePath].map(async (tablePath) => {
            const text = await fs.promises.readFile(path.join(root, tablePath), 'utf8');
            try {
                return JSON.parse(text);
            } catch (error) {
                throw new Error(`${tablePath}: ${error.message}`);
            }
        }));
        return new AssetIndex(root, new ContentLayout(layoutTable, identityTable));
    }

    /** @brief 콘텐츠 폴더 전체를 읽습니다. */
    async scan() {
        await this.update([this.layout.contentFolder]);
    }

    /**
     * @brief 바뀐 저장소 경로들을 다시 읽습니다. 폴더면 그 아래 전부이고, 없어졌으면 그 아래의 기록을 지웁니다.
     * @details 폴더를 지우거나 옮기면 파일 감시가 폴더 하나만 알리기도 하므로 폴더도 받습니다.
     */
    async update(listPath) {
        const uniqueMetaPath = new Set();
        for (const changedPath of listPath) {
            if (changedPath.endsWith(kMetaExtension)) {
                uniqueMetaPath.add(changedPath);
                continue;
            }
            const stat = await ignoreMissingInternal(fs.promises.stat(path.join(this.root, changedPath)));
            if (stat !== null && !stat.isDirectory())
                continue;
            for (const metaPath of this._mapMeta.keys()) {
                if (metaPath.startsWith(`${changedPath}/`))
                    uniqueMetaPath.add(metaPath);
            }
            if (stat !== null)
                await this._collectMetaPaths(changedPath, uniqueMetaPath);
        }
        const listMetaPath = Array.from(uniqueMetaPath);
        for (let begin = 0; begin < listMetaPath.length; begin += kReadBatchSize) {
            await Promise.all(listMetaPath.slice(begin, begin + kReadBatchSize).map(async (metaPath) => {
                const text = await ignoreMissingInternal(fs.promises.readFile(path.join(this.root, metaPath), 'utf8'));
                if (text === null)
                    this._mapMeta.delete(metaPath);
                else
                    this._mapMeta.set(metaPath, parseMeta(text));
            }));
        }
        this._resolved = null;
    }

    /** @brief GUID 의 에셋들입니다. 모르면 빈 배열, GUID 가 겹치면 둘 이상입니다. */
    find(guid) {
        return this._resolve().mapTarget.get(guid) || [];
    }

    /** @brief 모든 에셋 `[{ guid, domain, relative, id, path, sourcePath }]` 입니다(id 순). `sourcePath` 는 임포트 산출물의 원본이고 나머지는 null 입니다. */
    getTargets() {
        return this._resolve().listTarget;
    }

    /** @brief 색인하지 못한 `.meta` 와 까닭입니다. */
    getProblems() {
        return this._resolve().listProblem;
    }

    /** @brief 색인한 GUID 수와, 둘 이상의 에셋이 쓰는 GUID 수입니다. */
    getCounts() {
        const { mapTarget } = this._resolve();
        return { guidCount: mapTarget.size, duplicateCount: Array.from(mapTarget.values()).filter((listTarget) => listTarget.length > 1).length };
    }

    async _collectMetaPaths(folderPath, uniqueMetaPath) {
        const listEntry = await ignoreMissingInternal(fs.promises.readdir(path.join(this.root, folderPath), { withFileTypes: true }));
        await Promise.all((listEntry || []).map((entry) => {
            const entryPath = `${folderPath}/${entry.name}`;
            if (entry.isDirectory())
                return this._collectMetaPaths(entryPath, uniqueMetaPath);
            if (entry.name.endsWith(kMetaExtension))
                uniqueMetaPath.add(entryPath);
            return undefined;
        }));
    }

    _resolve() {
        if (this._resolved !== null)
            return this._resolved;
        const listTarget = [];
        const listProblem = [];
        const listOutputTarget = [];
        const makeTarget = (guid, asset, sourcePath) => ({ guid, domain: asset.domain, relative: asset.relative, id: `${asset.domain}/${asset.relative}`, path: asset.path, sourcePath });
        for (const [metaPath, meta] of this._mapMeta) {
            const asset = this.layout.findAsset(metaPath.slice(0, -kMetaExtension.length));
            if (meta === null || asset === null) {
                listProblem.push(`${metaPath}: ${meta === null ? '.meta 를 읽지 못했다' : '콘텐츠의 종류 폴더 밖이다'}`);
                continue;
            }
            listTarget.push(makeTarget(meta.guid, asset, null));
            for (const output of meta.listOutput) {
                const outputAsset = this.layout.findOutput(asset, output.name);
                if (outputAsset === null)
                    listProblem.push(`${metaPath}: 이 원본에서 나올 수 없는 산출물이다: ${output.name}`);
                else
                    listOutputTarget.push(makeTarget(output.guid, outputAsset, asset.path));
            }
        }
        const uniqueOwnPath = new Set(listTarget.map((target) => target.path));
        listTarget.push(...listOutputTarget.filter((target) => !uniqueOwnPath.has(target.path)));
        listTarget.sort((left, right) => (left.id < right.id ? -1 : Number(left.id > right.id)));
        const mapTarget = new Map();
        for (const target of listTarget) {
            if (mapTarget.has(target.guid))
                mapTarget.get(target.guid).push(target);
            else
                mapTarget.set(target.guid, [target]);
        }
        this._resolved = { mapTarget, listTarget, listProblem };
        return this._resolved;
    }
}

/** @brief 파일이 없으면 null, 다른 오류는 그대로 던집니다. */
async function ignoreMissingInternal(promise) {
    try {
        return await promise;
    } catch (error) {
        if (error.code === 'ENOENT' || error.code === 'ENOTDIR')
            return null;
        throw error;
    }
}

module.exports = {
    parseMeta,
    AssetIndex,
};
