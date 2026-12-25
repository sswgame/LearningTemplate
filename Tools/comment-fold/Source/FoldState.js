'use strict';

/**
 * @file FoldState.js
 * @brief 문서마다 "어느 종류의 주석이 접혀 있는가" 를 다룹니다 — 종류의 순서와 토글 방향.
 * @details vscode 를 모르는 순수 모듈입니다(`Tests/FoldStateTest.js`).
 */

const { FoldKind } = require('./CommentScanner');

/** @brief 접는 종류 전부입니다(상태 표시의 순서). */
const kListFoldKind = Object.freeze([FoldKind.Header, FoldKind.Doc, FoldKind.Plain]);

/**
 * @brief 토글이 접을지(true) 펼지(false) 정합니다.
 * @details 대상 종류 가운데 하나라도 접혀 있으면 폅니다(Visual Studio "Toggle All Outlining" — 섞여 있으면 편다). 모두 펴져 있을 때만 접습니다.
 */
function shouldFoldOnToggle(listTargetKind, uniqueFoldedKind) {
    return listTargetKind.some((kind) => uniqueFoldedKind.has(kind)) === false;
}

module.exports = {
    kListFoldKind,
    shouldFoldOnToggle,
};
