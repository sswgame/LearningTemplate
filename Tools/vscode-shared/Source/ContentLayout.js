'use strict';

/**
 * @file ContentLayout.js
 * @brief 저장소 경로를 도메인 · 상대 경로로 가르고, 임포트 산출물이 놓이는 자리를 냅니다.
 * @details 도메인 · 콘텐츠 뿌리는 `Config/Build/ContentFolders.json`, 임포트 종류는 `Config/Dev/AssetIdentity.json` 에서 읽습니다.
 *          규칙의 정본은 `Scripts/common/content_layout.py`(`find_asset_id`)와 `Scripts/assets/asset_guid.py`(`make_output_id` · `place_output`)입니다.
 *          게임마다 나뉘는 도메인의 폴더 이름(`game/<게임>`)은 id 에 없으므로 이름을 묻지 않고 한 마디로 받습니다.
 */

const kLayoutTablePath = 'Config/Build/ContentFolders.json';
const kIdentityTablePath = 'Config/Dev/AssetIdentity.json';

const ContentKind = Object.freeze({ Authored: 'authored', Source: 'source', Development: 'development' });

/** @brief 표의 목록 칸입니다. 없으면 던집니다(폴백 없음). */
function requireList(table, key, tablePath) {
    if (!Array.isArray(table[key]) || table[key].length === 0)
        throw new Error(`${tablePath}: 목록 '${key}' 가 없다`);
    return table[key];
}

class ContentLayout {
    /**
     * @param layoutTable `ContentFolders.json` 의 내용입니다.
     * @param identityTable `AssetIdentity.json` 의 내용입니다.
     */
    constructor(layoutTable, identityTable) {
        if (typeof layoutTable._contentFolder !== 'string' || layoutTable._contentFolder === '')
            throw new Error(`${kLayoutTablePath}: '_contentFolder' 가 없다`);
        /** @brief 콘텐츠 뿌리 폴더 이름(`Content`)입니다. */
        this.contentFolder = layoutTable._contentFolder;
        this._listDomain = requireList(layoutTable, '_domains', kLayoutTablePath);
        this._listImported = requireList(identityTable, '_listImportedFolder', kIdentityTablePath);
        /** @brief 종류 → `_kindFolders` 줄입니다. */
        this._mapKind = new Map(requireList(layoutTable, '_kindFolders', kLayoutTablePath).map((row) => [row._kind, row]));
        for (const kind of Object.values(ContentKind)) {
            if (!this._mapKind.has(kind))
                throw new Error(`${kLayoutTablePath}: _kindFolders 에 '${kind}' 줄이 없다`);
        }
    }

    /**
     * @brief 저장소 기준 경로(`/` 구분)를 가릅니다. 콘텐츠의 종류 폴더 밖이면 null 입니다.
     * @return `{ path, domain, relative, layer, layerFolder, kind, bDevelopment }` — `domain` 은 종류 마디까지 붙은 앞부분(`raw/dev/engine`), `layer` 는 그 끝의 도메인 이름,
     *         `layerFolder` 는 종류 폴더의 부모입니다.
     */
    findAsset(assetPath) {
        const listSegment = assetPath.split('/');
        const domainRow = this._listDomain.find((row) => row._domain === listSegment[1]);
        if (listSegment[0] !== this.contentFolder || domainRow === undefined)
            return null;
        let position = domainRow._bPerGame ? 3 : 2;
        let layer = domainRow._domain;
        if (domainRow._bPerGame && listSegment[position] === domainRow._dlcFolder) {
            layer = `${domainRow._dlcFolder}/${listSegment[position + 1]}`;
            position += 2;
        }
        const layerFolder = listSegment.slice(0, position).join('/');
        const kindRow = Array.from(this._mapKind.values()).find((row) => row._folder === listSegment[position]);
        if (kindRow === undefined)
            return null;
        position += 1;
        const developmentMark = this._mapKind.get(ContentKind.Development)._domain;
        const listMark = kindRow._domain === '' ? [] : [kindRow._domain];
        if (kindRow._kind === ContentKind.Source && listSegment[position] === developmentMark) {
            listMark.push(developmentMark);
            position += 1;
        }
        if (position >= listSegment.length)
            return null;
        return {
            path: assetPath,
            domain: [...listMark, layer].join('/'),
            relative: listSegment.slice(position).join('/'),
            layer,
            layerFolder,
            kind: kindRow._kind,
            bDevelopment: listMark.includes(developmentMark),
        };
    }

    /** @brief 원본(`findAsset` 의 결과)과 산출물 표의 이름이 가리키는 산출물입니다. 그 원본에서 나올 수 없는 이름이면 null 입니다. */
    findOutput(source, outputName) {
        const lowerRelative = source.relative.toLowerCase();
        const lowerName = outputName.toLowerCase();
        for (const imported of this._listImported) {
            const bPackedSource = imported._bPackedSource === true;
            const extension = imported._listSourceExtension.find((suffix) => lowerRelative.endsWith(suffix));
            if (bPackedSource === (source.kind === ContentKind.Source) || extension === undefined || !imported._listOutputSuffix.some((suffix) => lowerName.endsWith(suffix)))
                continue;
            if (bPackedSource && !`/${lowerRelative}`.includes(`/${imported._folder}/`))
                continue;
            const kindRow = this._mapKind.get(source.bDevelopment ? ContentKind.Development : ContentKind.Authored);
            const relative = placeOutputInternal(imported, lowerRelative.slice(0, -extension.length) + lowerName);
            return this.findAsset(`${source.layerFolder}/${kindRow._folder}/${relative}`);
        }
        return null;
    }
}

/** @brief 형식 폴더로 나누는 산출물을 그 폴더로 옮깁니다: `models/a/b/materials/x.material` → `materials/a/b/x.material`(`AssetImportedFolder::placeOutput`). */
function placeOutputInternal(imported, relative) {
    const format = (imported._listFormatFolder || []).find((row) => relative.endsWith(row._suffix));
    if (format === undefined)
        return relative;
    const nameStart = relative.lastIndexOf('/') + 1;
    const sideFolder = `/${relative.slice(0, nameStart)}`;
    const formatTail = `/${format._folder}/`;
    const sourceStart = sideFolder.indexOf(`/${imported._folder}/`);
    if (!sideFolder.endsWith(formatTail) || sourceStart < 0)
        return relative;
    const sideTail = sideFolder.slice(sourceStart + imported._folder.length + 2, -formatTail.length + 1);
    return `${sideFolder.slice(1, sourceStart + 1)}${format._folder}/${sideTail}${relative.slice(nameStart)}`;
}

module.exports = {
    kLayoutTablePath,
    kIdentityTablePath,
    ContentLayout,
};
