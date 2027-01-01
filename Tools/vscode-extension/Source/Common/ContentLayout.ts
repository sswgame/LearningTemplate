/**
 * @file ContentLayout.ts
 * @brief 저장소 경로를 도메인 · 상대 경로로 가르고, 임포트 산출물이 놓이는 자리를 냅니다.
 * @details 도메인 · 콘텐츠 뿌리는 `Config/Build/ContentFolders.json`, 임포트 종류는 `Config/Dev/AssetIdentity.json` 에서 읽습니다.
 *          규칙의 정본은 `Scripts/common/content_layout.py`(`find_asset_id`)와 `Scripts/assets/asset_guid.py`(`make_output_id` · `place_output`)입니다.
 *          게임마다 나뉘는 도메인의 폴더 이름(`game/<게임>`)은 id 에 없으므로 이름을 묻지 않고 한 마디로 받습니다.
 */

import * as fs from 'fs';
import * as path from 'path';

export const kLayoutTablePath = 'Config/Build/ContentFolders.json';
export const kIdentityTablePath = 'Config/Dev/AssetIdentity.json';

export enum ContentType { Authored = 'authored', Source = 'source', Development = 'development' }

interface DomainRow { _domain: string; _bPerGame?: boolean; _dlcFolder?: string }
interface TypeRow { _type: ContentType; _folder: string; _domain: string }
interface ImportedFolder {
    _folder: string;
    _bPackedSource?: boolean;
    _listSourceExtension: string[];
    _listOutputSuffix: string[];
    _listFormatFolder?: { _suffix: string; _folder: string }[];
}
export interface LayoutTable { _contentFolder: string; _domains: DomainRow[]; _typeFolders: TypeRow[] }
export interface IdentityTable { _listImportedFolder: ImportedFolder[] }

/** @brief 콘텐츠의 에셋 하나입니다. */
export interface Asset {
    /** @brief 저장소 기준 경로입니다. */
    path: string;
    /** @brief 종류 마디까지 붙은 앞부분(`raw/dev/engine`)입니다. */
    domain: string;
    relative: string;
    /** @brief `domain` 끝의 도메인 이름입니다. */
    layer: string;
    /** @brief 종류 폴더의 부모입니다. */
    layerFolder: string;
    type: ContentType;
    bDevelopment: boolean;
}

/** @brief 표의 목록 칸입니다. 없으면 던집니다(폴백 없음). */
function requireList<T>(list: T[] | undefined, key: string, tablePath: string): T[] {
    if (!Array.isArray(list) || list.length === 0)
        throw new Error(`${tablePath}: 목록 '${key}' 가 없다`);
    return list;
}

async function readTable<T>(root: string, tablePath: string): Promise<T> {
    const text = await fs.promises.readFile(path.join(root, tablePath), 'utf8');
    try {
        return JSON.parse(text) as T;
    } catch (error) {
        throw new Error(`${tablePath}: ${(error as Error).message}`);
    }
}

/** @brief 형식 폴더로 나누는 산출물을 그 폴더로 옮깁니다: `models/a/b/materials/x.material` → `materials/a/b/x.material`(`AssetImportedFolder::placeOutput`). */
function placeOutput(imported: ImportedFolder, relative: string): string {
    const format = (imported._listFormatFolder ?? []).find((row) => relative.endsWith(row._suffix));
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

export class ContentLayout {
    /** @brief 콘텐츠 뿌리 폴더 이름(`Content`)입니다. */
    readonly contentFolder: string;
    private readonly _listDomain: DomainRow[];
    private readonly _listImported: ImportedFolder[];
    /** @brief 종류 → `_typeFolders` 줄입니다. */
    private readonly _mapType: Map<ContentType, TypeRow>;

    constructor(layoutTable: LayoutTable, identityTable: IdentityTable) {
        if (typeof layoutTable._contentFolder !== 'string' || layoutTable._contentFolder === '')
            throw new Error(`${kLayoutTablePath}: '_contentFolder' 가 없다`);
        this.contentFolder = layoutTable._contentFolder;
        this._listDomain = requireList(layoutTable._domains, '_domains', kLayoutTablePath);
        this._listImported = requireList(identityTable._listImportedFolder, '_listImportedFolder', kIdentityTablePath);
        this._mapType = new Map(requireList(layoutTable._typeFolders, '_typeFolders', kLayoutTablePath).map((row) => [row._type, row]));
        for (const type of Object.values(ContentType))
            this.getTypeRow(type);
    }

    /** @brief 저장소의 두 설정 표를 읽습니다. 표가 없거나 틀리면 던집니다. */
    static async open(root: string): Promise<ContentLayout> {
        const [layoutTable, identityTable] = await Promise.all([readTable<LayoutTable>(root, kLayoutTablePath), readTable<IdentityTable>(root, kIdentityTablePath)]);
        return new ContentLayout(layoutTable, identityTable);
    }

    /** @brief 종류의 `_typeFolders` 줄입니다. 표에 없으면 던집니다. */
    getTypeRow(type: ContentType): TypeRow {
        const row = this._mapType.get(type);
        if (row === undefined)
            throw new Error(`${kLayoutTablePath}: _typeFolders 에 '${type}' 줄이 없다`);
        return row;
    }

    /** @brief 저장소 기준 경로(`/` 구분)를 가릅니다. 콘텐츠의 종류 폴더 밖이면 null 입니다. */
    findAsset(assetPath: string): Asset | null {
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
        const typeRow = Array.from(this._mapType.values()).find((row) => row._folder === listSegment[position]);
        if (typeRow === undefined)
            return null;
        position += 1;
        const developmentMark = this.getTypeRow(ContentType.Development)._domain;
        const listMark = typeRow._domain === '' ? [] : [typeRow._domain];
        if (typeRow._type === ContentType.Source && listSegment[position] === developmentMark) {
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
            type: typeRow._type,
            bDevelopment: listMark.includes(developmentMark),
        };
    }

    /** @brief 원본(`findAsset` 의 결과)과 산출물 표의 이름이 가리키는 산출물입니다. 그 원본에서 나올 수 없는 이름이면 null 입니다. */
    findOutput(source: Asset, outputName: string): Asset | null {
        const lowerRelative = source.relative.toLowerCase();
        const lowerName = outputName.toLowerCase();
        for (const imported of this._listImported) {
            const bPackedSource = imported._bPackedSource === true;
            const extension = imported._listSourceExtension.find((suffix) => lowerRelative.endsWith(suffix));
            if (bPackedSource === (source.type === ContentType.Source) || extension === undefined || !imported._listOutputSuffix.some((suffix) => lowerName.endsWith(suffix)))
                continue;
            if (bPackedSource && !`/${lowerRelative}`.includes(`/${imported._folder}/`))
                continue;
            const typeRow = this.getTypeRow(source.bDevelopment ? ContentType.Development : ContentType.Authored);
            const relative = placeOutput(imported, lowerRelative.slice(0, -extension.length) + lowerName);
            return this.findAsset(`${source.layerFolder}/${typeRow._folder}/${relative}`);
        }
        return null;
    }
}
