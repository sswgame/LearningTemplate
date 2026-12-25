'use strict';

/**
 * @file FoldStateTest.js
 * @brief `FoldState` 테스트입니다 — 토글 방향.
 */

const assert = require('node:assert/strict');
const test = require('node:test');

const { FoldKind } = require('../Source/CommentScanner');
const { kListFoldKind, shouldFoldOnToggle } = require('../Source/FoldState');

test('shouldFoldOnToggle folds only when none of the target kinds is folded', () => {
    assert.equal(shouldFoldOnToggle([FoldKind.Doc, FoldKind.Plain], new Set()), true);
    assert.equal(shouldFoldOnToggle([FoldKind.Doc, FoldKind.Plain], new Set([FoldKind.Plain])), false, 'a mix unfolds, like Toggle All Outlining');
    assert.equal(shouldFoldOnToggle([FoldKind.Doc], new Set([FoldKind.Plain, FoldKind.Header])), true, 'other kinds do not count');
    assert.deepEqual(kListFoldKind, [FoldKind.Header, FoldKind.Doc, FoldKind.Plain]);
});
