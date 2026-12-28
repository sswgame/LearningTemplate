'use strict';

/**
 * @file MaterialIndex.js
 * @brief 콘텐츠의 `.material` 전부를 읽어 매크로 · 정적 스위치 · 멀티 컴파일 이름 → 그것을 켜는 머티리얼을 푸는 색인입니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 */

const { AssetIndex } = require('vscode-shared/Source/AssetIndex');
const { collectFiles, readFiles } = require('vscode-shared/Source/FileScan');
const { findGuidReferences } = require('vscode-shared/Source/GuidReference');
const { parseXML } = require('vscode-shared/Source/XMLText');

const { computeDefines, resolveMaterial } = require('./MaterialDefine');

class MaterialIndex {
    /** @param listMaterial `[{ path, id, domain, relative }]` @param mapRoot 저장소 경로 → `parseXML` 의 결과 @param findBasePath `_base` 의 글 → 저장소 경로(모르면 null) */
    constructor(listMaterial, mapRoot, findBasePath) {
        this._listMaterial = listMaterial;
        this._listProblem = [];
        /** @brief 이름의 종류 → 이름 → 그 이름을 선언한 줄들입니다. */
        this._mapType = new Map();
        for (const material of listMaterial) {
            const listLayer = this._collectLayers(material.path, mapRoot, findBasePath);
            if (listLayer === null)
                continue;
            for (const entry of computeDefines(resolveMaterial(listLayer, this._listProblem), listLayer)) {
                if (!this._mapType.has(entry.type))
                    this._mapType.set(entry.type, new Map());
                const mapName = this._mapType.get(entry.type);
                if (!mapName.has(entry.name))
                    mapName.set(entry.name, []);
                mapName.get(entry.name).push({ ...entry, material, bDirect: entry.source !== null && entry.source.path === material.path });
            }
        }
    }

    /** @brief 저장소의 `.material` 을 모두 읽습니다. */
    static async open(root) {
        const assetIndex = await AssetIndex.open(root);
        const listMaterial = [];
        const mapRoot = new Map();
        const listProblem = [];
        const [, listPath] = await Promise.all([assetIndex.scan(), collectFiles(root, assetIndex.layout.contentFolder, /\.material$/)]);
        await readFiles(root, listPath, (filePath, text) => {
            const asset = assetIndex.layout.findAsset(filePath);
            if (text === null)
                return;
            if (asset === null) {
                listProblem.push(`${filePath}: 콘텐츠의 종류 폴더 밖이다`);
                return;
            }
            try {
                mapRoot.set(filePath, parseXML(text));
            } catch (error) {
                listProblem.push(`${filePath}: ${error.message}`);
                return;
            }
            listMaterial.push({ path: filePath, id: `${asset.domain}/${asset.relative}`, domain: asset.domain, relative: asset.relative });
        });
        listMaterial.sort((left, right) => (left.id < right.id ? -1 : Number(left.id > right.id)));
        const mapID = new Map(listMaterial.map((material) => [material.id, material.path]));
        const index = new MaterialIndex(listMaterial, mapRoot, (reference) => {
            const [guidReference] = findGuidReferences(reference);
            if (guidReference === undefined)
                return mapID.get(reference) || null;
            const [target] = assetIndex.find(guidReference.guid);
            return target === undefined ? null : target.path;
        });
        index._listProblem.push(...listProblem);
        return index;
    }

    getMaterials() {
        return this._listMaterial;
    }

    /** @brief 읽지 못했거나 부모를 찾지 못한 머티리얼과 까닭입니다. 이것들은 목록에 없습니다. */
    getProblems() {
        return Array.from(new Set(this._listProblem));
    }

    /** @brief 머티리얼이 켜거나 선언한 이름 `[{ type, name }]` 입니다. */
    getNames() {
        return Array.from(this._mapType).flatMap(([type, mapName]) => Array.from(mapName.keys(), (name) => ({ type, name })));
    }

    /**
     * @brief 이름을 선언한 머티리얼들입니다(켠 것 먼저, id 순).
     * @return `[{ material, define, bOn, bRuntime, bDirect, field, source, … }]` — `computeDefines` 의 줄에 머티리얼과 직접 적었는지(`bDirect`)를 더한 것입니다.
     */
    find(type, name) {
        const listEntry = (this._mapType.get(type) || new Map()).get(name) || [];
        return [...listEntry.filter(({ bOn }) => bOn), ...listEntry.filter(({ bOn }) => !bOn)];
    }

    /** @brief 자기부터 맨 위 부모까지입니다. 부모를 못 찾거나 돌면 문제로 적고 null 입니다(반만 펼친 값은 틀린 값이다). */
    _collectLayers(materialPath, mapRoot, findBasePath) {
        const listLayer = [];
        for (let filePath = materialPath; filePath !== null;) {
            const root = mapRoot.get(filePath);
            if (root === undefined || listLayer.some((layer) => layer.path === filePath)) {
                this._listProblem.push(`${materialPath}: 부모 ${filePath} ${root === undefined ? '를 읽지 못했다' : '가 자기를 다시 부른다'}`);
                return null;
            }
            listLayer.push({ path: filePath, root });
            const base = root.mapAttribute.get('_base');
            if (base === undefined || base.value === '')
                return listLayer;
            const basePath = findBasePath(base.value);
            if (basePath === null) {
                this._listProblem.push(`${filePath}:${base.line}: _base 를 찾지 못했다: ${base.value}`);
                return null;
            }
            filePath = basePath;
        }
        return listLayer;
    }
}

/** @brief `MaterialIndex.find` 의 줄을 센 것 `{ total, direct, inherited, engineDefault, off }` 입니다. `off` 를 뺀 수는 켠 머티리얼입니다. */
function countEntries(listEntry) {
    const countMaterials = (predicate) => new Set(listEntry.filter(predicate).map(({ material }) => material.path)).size;
    return {
        total: countMaterials(({ bOn }) => bOn),
        direct: countMaterials(({ bOn, bDirect }) => bOn && bDirect),
        inherited: countMaterials(({ bOn, bDirect, source }) => bOn && !bDirect && source !== null),
        engineDefault: countMaterials(({ bOn, source }) => bOn && source === null),
        off: countMaterials(({ bOn }) => !bOn),
    };
}

module.exports = {
    MaterialIndex,
    countEntries,
};
