/**
 * @file AssetIndex.ts
 * @brief 콘텐츠의 `.meta` 를 읽어 GUID → 에셋을 푸는 색인과, 글에서 `guid:<32자>` 참조를 찾는 함수입니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details GUID 의 출처는 둘입니다: 곁 `<파일>.meta` 의 `_guid`, 임포트 원본 `.meta` 의 `_listOutput` 줄(산출물마다 결정적 id).
 *          산출물 자리에 자기 `.meta` 가 있으면 그 파일이 이기고 줄은 오르지 않습니다(`Scripts/assets/asset_guid.py` 의 `evaluate_identities` 와 같다).
 */

import * as fs from 'fs';
import * as path from 'path';

import { Asset, ContentLayout } from './ContentLayout';
import { collectFiles, ignoreMissing, readFiles } from './FileScan';
import { parseXML, XMLElement } from './XMLText';

/** @brief 참조의 머리입니다. 머리와 철자(소문자 16진 32 자)는 C++ `AssetIndex::kReferencePrefix` · `AssetGUID` 와 같습니다. */
export const kReferencePrefix = 'guid:';
const kMetaExtension = '.meta';

export interface GuidReference { guid: string; start: number; end: number }

interface AssetMeta { guid: string; listOutput: { name: string; guid: string }[] }

/** @brief GUID 하나가 가리키는 에셋입니다. `sourcePath` 는 임포트 산출물의 원본이고 나머지는 null 입니다. */
export interface AssetTarget { guid: string; domain: string; relative: string; id: string; path: string; sourcePath: string | null }

interface ResolvedIndex { mapTarget: Map<string, AssetTarget[]>; listTarget: AssetTarget[]; listProblem: string[] }

/** @brief 글 한 줄의 참조입니다(`start` · `end` 는 `guid:` 머리를 포함한 글자 자리). */
export function findGuidReferences(text: string): GuidReference[] {
    return Array.from(text.matchAll(/(?<!\w)guid:([0-9a-f]{32})(?!\w)/g), (match) => ({ guid: match[1], start: match.index, end: match.index + match[0].length }));
}

function isGuid(text: string | undefined): text is string {
    return text !== undefined && /^[0-9a-f]{32}$/.test(text);
}

/** @brief `.meta` 글에서 GUID 와 산출물 표를 읽습니다. 꼴이 틀리면 null 입니다. */
export function parseMeta(text: string): AssetMeta | null {
    let root: XMLElement;
    try {
        root = parseXML(text);
    } catch {
        return null;
    }
    const guid = root.mapAttribute.get('_guid')?.value;
    if (root.name !== 'assetmeta' || !isGuid(guid))
        return null;
    const listOutput: AssetMeta['listOutput'] = [];
    for (const output of root.listChild.find((child) => child.name === '_listoutput')?.listChild ?? []) {
        const name = output.mapAttribute.get('_name')?.value;
        const outputGuid = output.mapAttribute.get('_guid')?.value;
        if (!name || !isGuid(outputGuid))
            return null;
        listOutput.push({ name, guid: outputGuid });
    }
    return { guid, listOutput };
}

export class AssetIndex {
    /** @brief `.meta` 의 저장소 경로 → `parseMeta` 의 결과(읽지 못했으면 null)입니다. */
    private readonly _mapMeta = new Map<string, AssetMeta | null>();
    /** @brief `_mapMeta` 에서 낸 것입니다. 바뀌면 null 로 두고 물을 때 다시 냅니다. */
    private _resolved: ResolvedIndex | null = null;

    /** @param root 저장소 루트의 절대 경로입니다. */
    constructor(readonly root: string, readonly layout: ContentLayout) {}

    /** @brief 두 설정 표를 읽어 빈 색인을 만듭니다. 표가 없거나 틀리면 던집니다. */
    static async open(root: string): Promise<AssetIndex> {
        return new AssetIndex(root, await ContentLayout.open(root));
    }

    /** @brief 콘텐츠 폴더 전체를 읽습니다. */
    async scan(): Promise<void> {
        await this.update([this.layout.contentFolder]);
    }

    /**
     * @brief 바뀐 저장소 경로들을 다시 읽습니다. 폴더면 그 아래 전부이고, 없어졌으면 그 아래의 기록을 지웁니다.
     * @details 폴더를 지우거나 옮기면 파일 감시가 폴더 하나만 알리기도 하므로 폴더도 받습니다.
     */
    async update(listPath: readonly string[]): Promise<void> {
        const uniqueMetaPath = new Set<string>();
        for (const changedPath of listPath) {
            if (changedPath.endsWith(kMetaExtension)) {
                uniqueMetaPath.add(changedPath);
                continue;
            }
            const stat = await ignoreMissing(fs.promises.stat(path.join(this.root, changedPath)));
            if (stat !== null && !stat.isDirectory())
                continue;
            for (const metaPath of this._mapMeta.keys()) {
                if (metaPath.startsWith(`${changedPath}/`))
                    uniqueMetaPath.add(metaPath);
            }
            if (stat !== null)
                (await collectFiles(this.root, changedPath, /\.meta$/)).forEach((metaPath) => uniqueMetaPath.add(metaPath));
        }
        await readFiles(this.root, Array.from(uniqueMetaPath), (metaPath, text) => {
            if (text === null)
                this._mapMeta.delete(metaPath);
            else
                this._mapMeta.set(metaPath, parseMeta(text));
        });
        this._resolved = null;
    }

    /** @brief GUID 의 에셋들입니다. 모르면 빈 배열, GUID 가 겹치면 둘 이상입니다. */
    find(guid: string): AssetTarget[] {
        return this._resolve().mapTarget.get(guid) ?? [];
    }

    /** @brief 모든 에셋입니다(id 순). */
    getTargets(): AssetTarget[] {
        return this._resolve().listTarget;
    }

    /** @brief 색인하지 못한 `.meta` 와 까닭입니다. */
    getProblems(): string[] {
        return this._resolve().listProblem;
    }

    /** @brief 색인한 GUID 수와, 둘 이상의 에셋이 쓰는 GUID 수입니다. */
    getCounts(): { guidCount: number; duplicateCount: number } {
        const { mapTarget } = this._resolve();
        return { guidCount: mapTarget.size, duplicateCount: Array.from(mapTarget.values()).filter((listTarget) => listTarget.length > 1).length };
    }

    private _resolve(): ResolvedIndex {
        if (this._resolved !== null)
            return this._resolved;
        const listTarget: AssetTarget[] = [];
        const listProblem: string[] = [];
        const listOutputTarget: AssetTarget[] = [];
        const makeTarget = (guid: string, asset: Asset, sourcePath: string | null): AssetTarget =>
            ({ guid, domain: asset.domain, relative: asset.relative, id: `${asset.domain}/${asset.relative}`, path: asset.path, sourcePath });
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
        listTarget.sort((left, right) => compareText(left.id, right.id));
        const mapTarget = new Map<string, AssetTarget[]>();
        for (const target of listTarget) {
            const listSame = mapTarget.get(target.guid);
            if (listSame === undefined)
                mapTarget.set(target.guid, [target]);
            else
                listSame.push(target);
        }
        this._resolved = { mapTarget, listTarget, listProblem };
        return this._resolved;
    }
}

/** @brief 글자 차례로 비교합니다. `localeCompare` 는 기계의 언어에 따라 차례가 달라 쓰지 않습니다. */
export function compareText(left: string, right: string): number {
    return left < right ? -1 : Number(left > right);
}
