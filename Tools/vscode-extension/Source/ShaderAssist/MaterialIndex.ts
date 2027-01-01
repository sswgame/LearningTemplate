/**
 * @file MaterialIndex.ts
 * @brief 콘텐츠의 `.material` 전부를 읽어 매크로 · 정적 스위치 · 멀티 컴파일 이름 → 그것을 켜는 머티리얼을 푸는 색인입니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 */

import { AssetIndex, compareText, findGuidReferences } from '../Common/AssetIndex';
import { collectFiles, readFiles } from '../Common/FileScan';
import { parseXML, XMLElement } from '../Common/XMLText';
import { computeDefines, MaterialDefine, MaterialLayer, NameType, resolveMaterial } from './MaterialDefine';

export interface Material { path: string; id: string; domain: string; relative: string }
/** @brief 이름을 선언한 줄에 그 머티리얼과, 부모가 아닌 그 파일이 직접 정했는지를 더한 것입니다. */
export interface MaterialEntry extends MaterialDefine { material: Material; bDirect: boolean }
/** @brief 이름 하나를 선언한 머티리얼의 수입니다. `total` 은 켠 것이고 `off` 는 선언했지만 꺼진 것입니다. */
export interface EntryCount { total: number; direct: number; inherited: number; engineDefault: number; off: number }
type FindBasePath = (reference: string) => string | null;

export class MaterialIndex {
    private readonly _listProblem: string[] = [];
    /** @brief 이름의 종류 → 이름 → 그 이름을 선언한 줄들입니다. */
    private readonly _mapType = new Map<NameType, Map<string, MaterialEntry[]>>();

    /** @param mapRoot 저장소 경로 → XML 입니다. @param findBasePath `_base` 의 글 → 저장소 경로(모르면 null)입니다. */
    constructor(private readonly _listMaterial: readonly Material[], mapRoot: ReadonlyMap<string, XMLElement>, findBasePath: FindBasePath) {
        for (const material of _listMaterial) {
            const listLayer = this._collectLayers(material.path, mapRoot, findBasePath);
            if (listLayer === null)
                continue;
            for (const entry of computeDefines(resolveMaterial(listLayer, this._listProblem), listLayer)) {
                const mapName = this._mapType.get(entry.type) ?? this._mapType.set(entry.type, new Map()).get(entry.type)!;
                const listEntry = mapName.get(entry.name) ?? mapName.set(entry.name, []).get(entry.name)!;
                listEntry.push({ ...entry, material, bDirect: entry.source !== null && entry.source.path === material.path });
            }
        }
    }

    /** @brief 저장소의 `.material` 을 모두 읽습니다. @param assetIndex 다 읽은 색인입니다(`_base` 의 GUID 를 푼다). */
    static async open(assetIndex: AssetIndex): Promise<MaterialIndex> {
        const { root, layout } = assetIndex;
        const listMaterial: Material[] = [];
        const mapRoot = new Map<string, XMLElement>();
        const listProblem: string[] = [];
        const listPath = await collectFiles(root, layout.contentFolder, /\.material$/);
        await readFiles(root, listPath, (filePath, text) => {
            const asset = layout.findAsset(filePath);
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
        listMaterial.sort((left, right) => compareText(left.id, right.id));
        const mapID = new Map(listMaterial.map((material) => [material.id, material.path]));
        const index = new MaterialIndex(listMaterial, mapRoot, (reference) => {
            const [guidReference] = findGuidReferences(reference);
            if (guidReference === undefined)
                return mapID.get(reference) ?? null;
            return assetIndex.find(guidReference.guid)[0]?.path ?? null;
        });
        index._listProblem.push(...listProblem);
        return index;
    }

    getMaterials(): readonly Material[] {
        return this._listMaterial;
    }

    /** @brief 읽지 못했거나 부모를 찾지 못한 머티리얼과 까닭입니다. 이것들은 목록에 없습니다. */
    getProblems(): string[] {
        return Array.from(new Set(this._listProblem));
    }

    /** @brief 머티리얼이 켜거나 선언한 이름들입니다. */
    getNames(): { type: NameType; name: string }[] {
        return Array.from(this._mapType).flatMap(([type, mapName]) => Array.from(mapName.keys(), (name) => ({ type, name })));
    }

    /** @brief 이름을 선언한 머티리얼들입니다(켠 것 먼저, id 순). */
    find(type: NameType, name: string): MaterialEntry[] {
        const listEntry = this._mapType.get(type)?.get(name) ?? [];
        return [...listEntry.filter(({ bOn }) => bOn), ...listEntry.filter(({ bOn }) => !bOn)];
    }

    /** @brief 자기부터 맨 위 부모까지입니다. 부모를 못 찾거나 돌면 문제로 적고 null 입니다(반만 펼친 값은 틀린 값이다). */
    private _collectLayers(materialPath: string, mapRoot: ReadonlyMap<string, XMLElement>, findBasePath: FindBasePath): MaterialLayer[] | null {
        const listLayer: MaterialLayer[] = [];
        for (let filePath = materialPath; ;) {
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
    }
}

/** @brief `MaterialIndex.find` 의 줄을 머티리얼 수로 셉니다. */
export function countEntries(listEntry: readonly MaterialEntry[]): EntryCount {
    const countMaterials = (predicate: (entry: MaterialEntry) => boolean): number => new Set(listEntry.filter(predicate).map(({ material }) => material.path)).size;
    return {
        total: countMaterials(({ bOn }) => bOn),
        direct: countMaterials(({ bOn, bDirect }) => bOn && bDirect),
        inherited: countMaterials(({ bOn, bDirect, source }) => bOn && !bDirect && source !== null),
        engineDefault: countMaterials(({ bOn, source }) => bOn && source === null),
        off: countMaterials(({ bOn }) => !bOn),
    };
}
