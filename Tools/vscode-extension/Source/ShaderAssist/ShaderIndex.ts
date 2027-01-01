/**
 * @file ShaderIndex.ts
 * @brief 콘텐츠의 셰이더 전부를 읽어 `#include` 와 이름을 푸는 색인입니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details include 를 찾는 차례는 포함하는 파일의 폴더, 그다음 공용 팩의 `shaders` 폴더입니다(C++ `ShaderSourceResolver::make` 와 DXC 의 상대 찾기).
 *          팩 목록과 폴더 이름은 `EngineConstants.h`, 콘텐츠 폴더는 `ContentFolders.json` 에서 읽습니다. 못 읽으면 던집니다(폴백 없음).
 */

import * as fs from 'fs';
import * as path from 'path';

import { ContentLayout, ContentType } from '../Common/ContentLayout';
import { collectFiles, readFiles, toRelativePath } from '../Common/FileScan';
import { NameUse, parseShader, ShaderFile, ShaderSymbol } from './ShaderText';

export const kEngineConstantsPath = 'Source/Engine/Base/EngineConstants.h';
/** @brief 콘텐츠 폴더와 include 뿌리(저장소 경로, 찾는 차례)입니다. */
export interface ShaderLayout { contentFolder: string; listIncludeRoot: string[] }
/** @brief 이름의 선언과 그것이 있는 파일입니다. */
export interface FoundSymbol extends ShaderSymbol { path: string }

const kShaderExtensionPattern = /\.(?:hlsli?|h)$/i;   // 콘텐츠의 `.h` 는 C++ 와 함께 여는 공유 헤더(`shaders/shared/`)뿐이다

/** @brief 콘텐츠 배치와 `EngineConstants.h` 의 글에서 셰이더를 찾는 자리를 냅니다. */
export function readShaderLayout(layout: ContentLayout, constantsText: string): ShaderLayout {
    const { contentFolder } = layout;
    const authoredFolder = layout.getTypeRow(ContentType.Authored)._folder;
    const mapConstant = new Map(Array.from(constantsText.matchAll(/\bconst utf8\*\s*(k\w+)\s*=\s*"([^"]*)"/g), (match) => [match[1], match[2]]));
    const packText = /\bkArrSharedPack\[\]\s*=\s*\{([^}]*)\}/.exec(constantsText)?.[1];
    const listPack = (packText ?? '').split(',').map((name) => mapConstant.get(name.trim()));
    if (listPack.includes(undefined) || !mapConstant.has('kShaderFolder'))
        throw new Error(`${kEngineConstantsPath}: kArrSharedPack · kShaderFolder 를 읽지 못했다`);
    return { contentFolder, listIncludeRoot: listPack.map((pack) => `${contentFolder}/${pack}/${authoredFolder}/${mapConstant.get('kShaderFolder')}`) };
}

export class ShaderIndex {
    readonly contentFolder: string;
    readonly listIncludeRoot: readonly string[];
    /** @brief 셰이더의 저장소 경로(`/` 구분) → `parseShader` 의 결과입니다. */
    private readonly _mapFile = new Map<string, ShaderFile>();

    constructor(readonly root: string, { contentFolder, listIncludeRoot }: ShaderLayout) {
        this.contentFolder = contentFolder;
        this.listIncludeRoot = listIncludeRoot;
    }

    /** @brief 표를 읽고 콘텐츠 폴더의 셰이더를 모두 읽습니다. */
    static async open(root: string): Promise<ShaderIndex> {
        const [layout, constantsText] = await Promise.all([ContentLayout.open(root), fs.promises.readFile(path.join(root, kEngineConstantsPath), 'utf8')]);
        const index = new ShaderIndex(root, readShaderLayout(layout, constantsText));
        await readFiles(root, await collectFiles(root, index.contentFolder, kShaderExtensionPattern), (filePath, text) => {
            if (text !== null)
                index.setText(filePath, text);
        });
        return index;
    }

    /** @brief 절대 경로를 색인의 열쇠(저장소 경로)로 바꿉니다. */
    toRelativePath(filePath: string): string {
        return toRelativePath(this.root, filePath);
    }

    /** @brief 파일의 글을 바꿉니다. 저장하지 않은 편집기의 글도 이 길로 듭니다. */
    setText(filePath: string, text: string): void {
        this._mapFile.set(filePath, parseShader(text));
    }

    getFiles(): string[] {
        return Array.from(this._mapFile.keys());
    }

    getFile(filePath: string): ShaderFile | undefined {
        return this._mapFile.get(filePath);
    }

    /** @brief @p filePath 가 적은 include 경로의 파일입니다. 없으면 null 입니다. */
    resolveInclude(filePath: string, spec: string): string | null {
        const listFolder = [path.posix.dirname(filePath), ...this.listIncludeRoot];
        return listFolder.map((folder) => path.posix.join(folder, spec)).find((candidate) => this._mapFile.has(candidate)) ?? null;
    }

    /** @brief @p filePath 와 그것이 거쳐서라도 include 하는 파일들입니다. */
    collectReachable(filePath: string): Set<string> {
        const uniquePath = new Set([filePath]);
        for (const current of uniquePath) {   // 도는 동안 더한 항목도 이어서 돈다
            for (const { spec } of this._mapFile.get(current)?.listInclude ?? []) {
                const included = this.resolveInclude(current, spec);
                if (included !== null)
                    uniquePath.add(included);
            }
        }
        return uniquePath;
    }

    /**
     * @brief @p filePath 에서 쓴 이름(`findNameAt` 의 결과)의 선언들입니다.
     * @details include 로 닿는 파일의 것이 있으면 그것만, 없으면 전부에서 찾습니다(`.hlsli` 는 자기를 부른 셰이더가 먼저 include 한 이름을 쓰기도 한다). 정의가 있으면 선언은 뺍니다.
     */
    findSymbols(filePath: string, { name, qualifier, bMember }: NameUse): FoundSymbol[] {
        const collect = (listPath: string[]): FoundSymbol[] => listPath.flatMap((candidatePath) =>
            (this._mapFile.get(candidatePath)?.listSymbol ?? []).filter((symbol) => symbol.name === name && (qualifier === '' || symbol.qualifier === qualifier) && (!bMember || symbol.qualifier !== ''))
                .map((symbol) => ({ path: candidatePath, ...symbol })));
        const listReachable = collect(Array.from(this.collectReachable(filePath)));
        const listFound = listReachable.length > 0 ? listReachable : collect(this.getFiles());
        const listDefinition = listFound.filter((symbol) => symbol.bDefinition);
        return listDefinition.length > 0 ? listDefinition : listFound;
    }
}
