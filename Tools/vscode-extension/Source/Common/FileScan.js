'use strict';

/**
 * @file FileScan.js
 * @brief 저장소 폴더를 훑고 파일 여럿을 읽습니다. 경로는 모두 저장소 기준(`/` 구분)입니다.
 */

const fs = require('fs');
const path = require('path');

/** @brief 한 번에 여는 파일 수입니다. 모두 한꺼번에 열면 파일 핸들 상한에 닿습니다. */
const kReadBatchSize = 64;

/** @brief 파일이 없으면 null, 다른 오류는 그대로 던집니다. */
async function ignoreMissing(promise) {
    try {
        return await promise;
    } catch (error) {
        if (error.code === 'ENOENT' || error.code === 'ENOTDIR')
            return null;
        throw error;
    }
}

/** @brief @p folderPath 아래에서 이름이 @p namePattern 에 맞는 파일들입니다. 훑는 사이 없어진 폴더는 비었다고 봅니다. */
async function collectFiles(root, folderPath, namePattern) {   // readdir 의 recursive 는 VS Code 1.85 의 Node(18.15)에 없다
    const listEntry = await ignoreMissing(fs.promises.readdir(path.join(root, folderPath), { withFileTypes: true })) || [];
    const listNested = await Promise.all(listEntry.map((entry) => {
        const entryPath = `${folderPath}/${entry.name}`;
        if (entry.isDirectory())
            return collectFiles(root, entryPath, namePattern);
        return namePattern.test(entry.name) ? [entryPath] : [];
    }));
    return listNested.flat();
}

/** @brief 파일마다 @p handle( 경로, 글 )을 부릅니다. 없는 파일의 글은 null 입니다. */
async function readFiles(root, listPath, handle) {
    for (let begin = 0; begin < listPath.length; begin += kReadBatchSize) {
        await Promise.all(listPath.slice(begin, begin + kReadBatchSize).map(async (filePath) => {
            handle(filePath, await ignoreMissing(fs.promises.readFile(path.join(root, filePath), 'utf8')));
        }));
    }
}

module.exports = {
    ignoreMissing,
    collectFiles,
    readFiles,
};
