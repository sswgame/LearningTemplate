'use strict';

/**
 * @file FileGlob.js
 * @brief glob(`**` · `*` · `?` · `{a,b}`)을 정규식으로 바꾸고, glob 에 맞는 파일을 작업 폴더에서 모읍니다.
 * @details 프로필이 "어느 파일을 읽는가" 를 glob 으로 적습니다(전역 변수 소스 · 인자 표 · 값 후보 파일). 경로는 모두 작업 폴더 기준 `/` 구분입니다.
 *          vscode 를 모르는 순수 모듈입니다(`Tests/FileGlobTest.js`).
 */

const fs = require('fs');
const path = require('path');

/**
 * @brief 함께 여는 파일 · 폴더 수입니다.
 * @details 하나씩 기다리면 호출마다 스레드 풀을 한 번 오가는 시간이 쌓입니다 — 이 저장소(폴더 961 · 파일 6680)에서 폴더를 하나씩 걸으면 7 ~ 8 초,
 *          32 개씩 걸으면 0.1 ~ 1.7 초였습니다(같은 기계, 다른 작업이 도는 중).
 */
const kFileConcurrency = 32;
/** @brief 걷지 않는 폴더 이름입니다(빌드 산출물 · 내려받은 것). */
const kSkippedFolderNameSet = new Set(['.git', 'node_modules', 'build', 'out', '.vs', '.vscode']);

/** @brief 정규식 특수 글자를 이스케이프합니다(glob 글자 `*` · `?` · `{` · `}` · `,` 는 부르는 쪽이 먼저 다룬다). */
function escapeRegExpInternal(text) {
    return text.replace(/[.+^$()|[\]\\]/g, '\\$&');
}

/** @brief glob 을 작업 폴더 기준 `/` 경로에 맞추는 정규식으로 바꿉니다. */
function makeGlobRegExp(glob) {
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
            pattern += escapeRegExpInternal(character);
        }
    }
    return new RegExp(`^${pattern}$`);
}

/** @brief glob 의 와일드카드 앞 고정 폴더입니다(`Source/**\/*.cpp` → `Source`). 그 아래만 걷습니다. */
function getGlobBaseFolder(glob) {
    const listSegment = glob.split('/');
    const listBase = [];
    for (const segment of listSegment.slice(0, -1)) {
        if (/[*?{]/.test(segment))
            break;
        listBase.push(segment);
    }
    return listBase.join('/');
}

/**
 * @brief 일감 목록을 @p concurrency 개씩 함께 처리합니다. 처리 함수가 목록 끝에 일감을 더해도 됩니다(폴더 걷기).
 * @param processWork `(일감) → Promise` 입니다. 거절하면 이 함수도 거절합니다.
 */
function runPooled(listWork, concurrency, processWork) {
    let nextIndex = 0;
    let activeCount = 0;
    return new Promise((resolve, reject) => {
        const startNext = () => {
            if (listWork.length <= nextIndex && activeCount === 0) {
                resolve();
                return;
            }
            while (activeCount < concurrency && nextIndex < listWork.length) {
                const work = listWork[nextIndex];
                nextIndex += 1;
                activeCount += 1;
                processWork(work).then(() => {
                    activeCount -= 1;
                    startNext();
                }, reject);
            }
        };
        startNext();
    });
}

/**
 * @brief glob 목록에 맞는 파일(작업 폴더 기준 경로)을 경로 순으로 모읍니다. glob 의 고정 폴더 아래만, 폴더 여럿을 함께 걷습니다.
 * @param fileSystem `fs.promises` 모양의 `readdir` 입니다. 읽지 못하는 폴더는 건너뜁니다.
 */
async function collectGlobFiles(workspaceRoot, listGlob, fileSystem = fs.promises) {
    const listFileRe = listGlob.map(makeGlobRegExp);
    const uniqueBase = new Set(listGlob.map(getGlobBaseFolder));
    const uniqueFile = new Set();
    const listDirectory = Array.from(uniqueBase, (baseFolder) => path.join(workspaceRoot, ...baseFolder.split('/').filter((part) => part !== '')));
    await runPooled(listDirectory, kFileConcurrency, async (directoryPath) => {
        let listDirent;
        try {
            listDirent = await fileSystem.readdir(directoryPath, { withFileTypes: true });
        } catch (error) {
            return;
        }
        for (const dirent of listDirent) {
            const entryPath = path.join(directoryPath, dirent.name);
            if (dirent.isDirectory()) {
                if (kSkippedFolderNameSet.has(dirent.name) === false)
                    listDirectory.push(entryPath);
                continue;
            }
            const relativePath = path.relative(workspaceRoot, entryPath).split(path.sep).join('/');
            if (dirent.isFile() && listFileRe.some((fileRe) => fileRe.test(relativePath)))
                uniqueFile.add(relativePath);
        }
    });
    return Array.from(uniqueFile).sort();
}

module.exports = {
    kFileConcurrency,
    makeGlobRegExp,
    getGlobBaseFolder,
    runPooled,
    collectGlobFiles,
};
