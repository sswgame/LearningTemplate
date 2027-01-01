/**
 * @file FileScan.ts
 * @brief 폴더를 훑고 파일 여럿을 읽습니다. 경로는 모두 뿌리(저장소 · 작업 폴더) 기준 `/` 구분입니다. VS Code 를 모릅니다.
 */

import * as fs from 'fs';
import * as path from 'path';

/**
 * @brief 함께 여는 파일 · 폴더 수입니다.
 * @details 하나씩 기다리면 호출마다 스레드 풀을 한 번 오가는 시간이 쌓입니다 — 이 저장소(폴더 961 · 파일 6680)에서 폴더를 하나씩 걸으면 7 ~ 8 초,
 *          32 개씩 걸으면 0.1 ~ 1.7 초였습니다(같은 기계, 다른 작업이 도는 중).
 */
export const kFileConcurrency = 32;
/** @brief glob 으로 걸을 때 들어가지 않는 폴더 이름입니다(빌드 산출물 · 내려받은 것). */
const kSetSkippedFolderName = new Set(['.git', 'node_modules', 'build', 'out', '.vs', '.vscode']);

/** @brief `fs.promises` 모양의 폴더 읽기입니다. 테스트가 바꿔 끼웁니다. */
export interface FolderReader {
    readdir(folderPath: string, options: { withFileTypes: true }): Promise<fs.Dirent[]>;
}

export function toRelativePath(root: string, filePath: string): string {
    return path.relative(root, filePath).split(path.sep).join('/');
}

export function escapeRegExp(text: string): string {
    return text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

/** @brief 파일이 없으면 null, 다른 오류는 그대로 던집니다. */
export async function ignoreMissing<T>(promise: Promise<T>): Promise<T | null> {
    try {
        return await promise;
    } catch (error) {
        const { code } = error as NodeJS.ErrnoException;
        if (code === 'ENOENT' || code === 'ENOTDIR')
            return null;
        throw error;
    }
}

/** @brief 일감 목록을 @p concurrency 개씩 함께 처리합니다. 처리 함수가 목록 끝에 일감을 더해도 됩니다(폴더 걷기). 하나가 거절하면 이 함수도 거절합니다. */
export function runPooled<T>(listWork: readonly T[], concurrency: number, processWork: (work: T, index: number) => Promise<unknown>): Promise<void> {
    let nextIndex = 0;
    let activeCount = 0;
    return new Promise((resolve, reject) => {
        const startNext = (): void => {
            if (listWork.length <= nextIndex && activeCount === 0) {
                resolve();
                return;
            }
            while (activeCount < concurrency && nextIndex < listWork.length) {
                const index = nextIndex;
                nextIndex += 1;
                activeCount += 1;
                processWork(listWork[index], index).then(() => {
                    activeCount -= 1;
                    startNext();
                }, reject);
            }
        };
        startNext();
    });
}

/** @brief 폴더들(@p listFolder, 뿌리 기준) 아래에서 @p isWanted 인 파일을 경로 순으로 모읍니다. @p readFolder 가 null 을 주면 빈 폴더로 봅니다. */
async function walkFiles(root: string, listFolder: string[], isWanted: (filePath: string) => boolean, readFolder: (folderPath: string) => Promise<fs.Dirent[] | null>): Promise<string[]> {
    const listPending = listFolder.slice();
    const uniqueFile = new Set<string>();
    await runPooled(listPending, kFileConcurrency, async (folder) => {
        for (const entry of await readFolder(path.join(root, folder)) ?? []) {
            const entryPath = folder === '' ? entry.name : `${folder}/${entry.name}`;
            if (entry.isDirectory())
                listPending.push(entryPath);
            else if (entry.isFile() && isWanted(entryPath))
                uniqueFile.add(entryPath);
        }
    });
    return Array.from(uniqueFile).sort();
}

/** @brief @p folderPath 아래에서 경로가 @p pathPattern 에 맞는 파일들입니다. 훑는 사이 없어진 폴더는 비었다고 봅니다. */
export function collectFiles(root: string, folderPath: string, pathPattern: RegExp): Promise<string[]> {
    return walkFiles(root, [folderPath], (filePath) => pathPattern.test(filePath), (folder) => ignoreMissing(fs.promises.readdir(folder, { withFileTypes: true })));
}

/** @brief 파일마다 @p handle( 경로, 글 )을 부릅니다. 없는 파일의 글은 null 입니다. */
export function readFiles(root: string, listPath: readonly string[], handle: (filePath: string, text: string | null) => void): Promise<void> {
    return runPooled(listPath, kFileConcurrency, async (filePath) => handle(filePath, await ignoreMissing(fs.promises.readFile(path.join(root, filePath), 'utf8'))));
}

/** @brief glob(`**` · `*` · `?` · `{a,b}`)을 뿌리 기준 `/` 경로에 맞추는 정규식으로 바꿉니다. */
export function makeGlobRegExp(glob: string): RegExp {
    let pattern = '';
    let braceDepth = 0;
    for (let index = 0; index < glob.length; index += 1) {
        const character = glob[index];
        if (character === '*' && glob[index + 1] === '*') {
            const bFollowedBySlash = glob[index + 2] === '/';
            pattern += bFollowedBySlash ? '(?:.*/)?' : '.*';
            index += bFollowedBySlash ? 2 : 1;
        } else if (character === '*') {
            pattern += '[^/]*';
        } else if (character === '?') {
            pattern += '[^/]';
        } else if (character === '{') {
            braceDepth += 1;
            pattern += '(?:';
        } else if (character === '}' && 0 < braceDepth) {
            braceDepth -= 1;
            pattern += ')';
        } else if (character === ',' && 0 < braceDepth) {
            pattern += '|';
        } else {
            pattern += escapeRegExp(character);
        }
    }
    return new RegExp(`^${pattern}$`);
}

/** @brief glob 의 와일드카드 앞 고정 폴더입니다(`Source/**\/*.cpp` → `Source`). 그 아래만 걷습니다. */
export function getGlobBaseFolder(glob: string): string {
    const listFolder = glob.split('/').slice(0, -1);
    const wildcardIndex = listFolder.findIndex((segment) => /[*?{]/.test(segment));
    return (wildcardIndex < 0 ? listFolder : listFolder.slice(0, wildcardIndex)).join('/');
}

/** @brief glob 목록에 맞는 파일을 경로 순으로 모읍니다. glob 의 고정 폴더 아래만 걷고, 읽지 못하는 폴더와 산출물 폴더는 건너뜁니다. */
export function collectGlobFiles(root: string, listGlob: readonly string[], fileSystem: FolderReader = fs.promises): Promise<string[]> {
    const listFileRe = listGlob.map(makeGlobRegExp);
    return walkFiles(root, Array.from(new Set(listGlob.map(getGlobBaseFolder))), (filePath) => listFileRe.some((fileRe) => fileRe.test(filePath)), async (folder) => {
        try {
            return (await fileSystem.readdir(folder, { withFileTypes: true })).filter((entry) => !entry.isDirectory() || !kSetSkippedFolderName.has(entry.name));
        } catch {
            return null;
        }
    });
}
