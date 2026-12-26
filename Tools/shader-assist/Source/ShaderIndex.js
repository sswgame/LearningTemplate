'use strict';

/**
 * @file ShaderIndex.js
 * @brief 콘텐츠의 셰이더 전부를 읽어 `#include` 와 이름을 푸는 색인입니다. VS Code 를 모르므로 테스트가 그대로 부릅니다.
 * @details include 를 찾는 차례는 포함하는 파일의 폴더, 그다음 공용 팩의 `shaders` 폴더입니다(C++ `ShaderSourceResolver::make` 와 DXC 의 상대 찾기).
 *          팩 목록과 폴더 이름은 `EngineConstants.h`, 콘텐츠 폴더는 `ContentFolders.json` 에서 읽습니다. 못 읽으면 던집니다(폴백 없음).
 */

const fs = require('fs');
const path = require('path');

const { parseShader } = require('./ShaderText');

const kLayoutTablePath = 'Config/Build/ContentFolders.json';
const kEngineConstantsPath = 'Source/Engine/Base/EngineConstants.h';
const kShaderExtensionPattern = /\.hlsli?$/i;

/** @brief 두 표의 글에서 콘텐츠 폴더와 include 뿌리(저장소 경로, 찾는 차례)를 냅니다. */
function readShaderLayout(layoutText, constantsText) {
    const layout = JSON.parse(layoutText);
    const authored = (layout._kindFolders || []).find((row) => row._kind === 'authored');
    if (typeof layout._contentFolder !== 'string' || authored === undefined)
        throw new Error(`${kLayoutTablePath}: '_contentFolder' 나 '_kindFolders' 의 authored 줄이 없다`);
    const mapConstant = new Map(Array.from(constantsText.matchAll(/\bconst utf8\*\s*(k\w+)\s*=\s*"([^"]*)"/g), (match) => [match[1], match[2]]));
    const packMatch = /\bkArrSharedPack\[\]\s*=\s*\{([^}]*)\}/.exec(constantsText);
    const listPack = packMatch === null ? [] : packMatch[1].split(',').map((name) => mapConstant.get(name.trim()));
    if (listPack.length === 0 || listPack.includes(undefined) || !mapConstant.has('kShaderFolder'))
        throw new Error(`${kEngineConstantsPath}: kArrSharedPack · kShaderFolder 를 읽지 못했다`);
    return { contentFolder: layout._contentFolder, listIncludeRoot: listPack.map((pack) => `${layout._contentFolder}/${pack}/${authored._folder}/${mapConstant.get('kShaderFolder')}`) };
}

class ShaderIndex {
    constructor(root, { contentFolder, listIncludeRoot }) {
        this.root = root;
        this.contentFolder = contentFolder;
        this.listIncludeRoot = listIncludeRoot;
        /** @brief 셰이더의 저장소 경로(`/` 구분) → `parseShader` 의 결과입니다. */
        this._mapFile = new Map();
    }

    /** @brief 표를 읽고 콘텐츠 폴더의 셰이더를 모두 읽습니다. */
    static async open(root) {
        const listText = await Promise.all([kLayoutTablePath, kEngineConstantsPath].map((tablePath) => fs.promises.readFile(path.join(root, tablePath), 'utf8')));
        const index = new ShaderIndex(root, readShaderLayout(...listText));
        await index._readFolder(index.contentFolder);
        return index;
    }

    async _readFolder(folderPath) {   // readdir 의 recursive 는 VS Code 1.85 의 Node(18.15)에 없다
        const listEntry = await fs.promises.readdir(path.join(this.root, folderPath), { withFileTypes: true });
        await Promise.all(listEntry.map(async (entry) => {
            const entryPath = `${folderPath}/${entry.name}`;
            if (entry.isDirectory())
                await this._readFolder(entryPath);
            else if (kShaderExtensionPattern.test(entry.name))
                this.setText(entryPath, await fs.promises.readFile(path.join(this.root, entryPath), 'utf8'));
        }));
    }

    /** @brief 절대 경로를 색인의 열쇠(저장소 경로)로 바꿉니다. */
    toRelativePath(filePath) {
        return path.relative(this.root, filePath).split(path.sep).join('/');
    }

    /** @brief 파일의 글을 바꿉니다. 저장하지 않은 편집기의 글도 이 길로 듭니다. */
    setText(filePath, text) {
        this._mapFile.set(filePath, parseShader(text));
    }

    getFiles() {
        return Array.from(this._mapFile.keys());
    }

    getFile(filePath) {
        return this._mapFile.get(filePath);
    }

    /** @brief @p filePath 가 적은 include 경로의 파일입니다. 없으면 null 입니다. */
    resolveInclude(filePath, spec) {
        const listFolder = [path.posix.dirname(filePath), ...this.listIncludeRoot];
        return listFolder.map((folder) => path.posix.join(folder, spec)).find((candidate) => this._mapFile.has(candidate)) || null;
    }

    /** @brief @p filePath 와 그것이 거쳐서라도 include 하는 파일들입니다. */
    collectReachable(filePath) {
        const uniquePath = new Set([filePath]);
        for (const current of uniquePath) {   // 도는 동안 더한 항목도 이어서 돈다
            const file = this._mapFile.get(current);
            for (const { spec } of file === undefined ? [] : file.listInclude) {
                const included = this.resolveInclude(current, spec);
                if (included !== null)
                    uniquePath.add(included);
            }
        }
        return uniquePath;
    }

    /**
     * @brief @p filePath 에서 쓴 이름(`findNameAt` 의 결과)의 선언들 `[{ path, …parseShader 의 심볼 }]` 입니다.
     * @details include 로 닿는 파일의 것이 있으면 그것만, 없으면 전부에서 찾습니다(`.hlsli` 는 자기를 부른 셰이더가 먼저 include 한 이름을 쓰기도 한다). 정의가 있으면 선언은 뺍니다.
     */
    findSymbols(filePath, { name, qualifier, bMember }) {
        const collect = (listPath) => listPath.flatMap((candidatePath) => {
            const file = this._mapFile.get(candidatePath);
            return (file === undefined ? [] : file.listSymbol)
                .filter((symbol) => symbol.name === name && (qualifier === '' || symbol.qualifier === qualifier) && (!bMember || symbol.qualifier !== ''))
                .map((symbol) => ({ path: candidatePath, ...symbol }));
        });
        const listReachable = collect(Array.from(this.collectReachable(filePath)));
        const listFound = listReachable.length > 0 ? listReachable : collect(this.getFiles());
        const listDefinition = listFound.filter((symbol) => symbol.bDefinition);
        return listDefinition.length > 0 ? listDefinition : listFound;
    }
}

module.exports = {
    kLayoutTablePath,
    kEngineConstantsPath,
    readShaderLayout,
    ShaderIndex,
};
