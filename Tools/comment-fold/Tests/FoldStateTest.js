'use strict';

/**
 * @file FoldStateTest.js
 * @brief `FoldState` 테스트입니다 — 토글 방향, 보이는 줄로 기억 바로잡기, 파일별 기억(순서 · 상한 · 틀린 모양).
 */

const assert = require('node:assert/strict');
const test = require('node:test');

const { FoldKind } = require('../Source/CommentScanner');
const { kListFoldKind, kMaxRememberedFileCount, reconcileFoldedKinds, shouldFoldOnToggle, FoldMemory } = require('../Source/FoldState');

/** @brief 문서 주석 둘(줄 2~4, 20~22)과 보통 주석 하나(줄 10~12)가 든 범위 목록입니다. */
const kListRange = Object.freeze([
    { start: 2, end: 4, kind: FoldKind.Doc },
    { start: 10, end: 12, kind: FoldKind.Plain },
    { start: 20, end: 22, kind: FoldKind.Doc },
]);

/** @brief 바로잡은 결과를 정해진 순서의 배열로 줄입니다. */
function reconcile(listFoldedKind, listVisibleRange) {
    const uniqueResult = reconcileFoldedKinds(kListRange, new Set(listFoldedKind), listVisibleRange);
    return kListFoldKind.filter((kind) => uniqueResult.has(kind));
}

test('shouldFoldOnToggle folds only when none of the target kinds is folded', () => {
    assert.equal(shouldFoldOnToggle([FoldKind.Doc, FoldKind.Plain], new Set()), true);
    assert.equal(shouldFoldOnToggle([FoldKind.Doc, FoldKind.Plain], new Set([FoldKind.Plain])), false, 'a mix unfolds, like Toggle All Outlining');
    assert.equal(shouldFoldOnToggle([FoldKind.Doc], new Set([FoldKind.Plain, FoldKind.Header])), true, 'other kinds do not count');
});

test('reconcileFoldedKinds keeps what is remembered when the view agrees or shows nothing of that kind', () => {
    assert.deepEqual(reconcile([FoldKind.Doc], [{ start: 0, end: 2 }, { start: 5, end: 15 }]), [FoldKind.Doc], 'doc is folded in view, plain is expanded');
    assert.deepEqual(reconcile([FoldKind.Doc, FoldKind.Plain], [{ start: 30, end: 60 }]), [FoldKind.Doc, FoldKind.Plain], 'no comment in view');
    assert.deepEqual(reconcile([FoldKind.Doc], []), [FoldKind.Doc], 'an editor that reports no visible range');
});

test('reconcileFoldedKinds corrects a kind when every range of it in view says otherwise', () => {
    assert.deepEqual(reconcile([FoldKind.Doc, FoldKind.Plain], [{ start: 0, end: 30 }]), [], 'everything in view is expanded - the user unfolded it');
    assert.deepEqual(reconcile([], [{ start: 0, end: 2 }, { start: 5, end: 10 }, { start: 13, end: 20 }, { start: 23, end: 30 }]), [FoldKind.Doc, FoldKind.Plain], 'everything in view is folded - VS Code restored the folds');
    assert.deepEqual(reconcile([], [{ start: 0, end: 2 }, { start: 5, end: 30 }]), [], 'doc is folded at line 2 but expanded at line 20: a mix keeps the memory');
    assert.deepEqual(reconcile([FoldKind.Doc], [{ start: 0, end: 2 }, { start: 5, end: 30 }]), [FoldKind.Doc]);
});

test('reconcileFoldedKinds does not judge a range whose next line is below the view or whose first line is hidden', () => {
    assert.deepEqual(reconcile([], [{ start: 0, end: 2 }]), [], 'line 3 is below the view, not folded');
    assert.deepEqual(reconcile([FoldKind.Plain], [{ start: 0, end: 5 }, { start: 15, end: 19 }]), [FoldKind.Plain], 'line 10 itself is hidden inside a folded code block');
    assert.deepEqual(reconcile([FoldKind.Doc], [{ start: 5, end: 9 }]), [FoldKind.Doc], 'the range starts above the view');
});

test('FoldMemory remembers per file, also an explicit "all expanded", and survives its JSON', () => {
    const memory = new FoldMemory(undefined);
    assert.equal(memory.find('file:///a.cpp'), undefined);
    memory.remember('file:///a.cpp', new Set([FoldKind.Plain, FoldKind.Header]));
    memory.remember('file:///b.cpp', new Set());
    const reloaded = new FoldMemory(JSON.parse(JSON.stringify(memory.toJson())));
    assert.deepEqual(Array.from(reloaded.find('file:///a.cpp')), [FoldKind.Header, FoldKind.Plain], 'kinds come back in the fixed order');
    assert.deepEqual(Array.from(reloaded.find('file:///b.cpp')), [], 'unfolded on purpose is not the same as never toggled');
    assert.equal(reloaded.find('file:///c.cpp'), undefined);
    reloaded.find('file:///a.cpp').add(FoldKind.Doc);
    assert.equal(reloaded.find('file:///a.cpp').has(FoldKind.Doc), false, 'the set handed out is a copy');
});

test('FoldMemory forgets the file that was toggled longest ago once it is full', () => {
    const memory = new FoldMemory([]);
    for (let index = 0; index < kMaxRememberedFileCount; index += 1)
        memory.remember(`file:///${index}.cpp`, new Set([FoldKind.Doc]));
    memory.remember('file:///0.cpp', new Set([FoldKind.Plain]));
    memory.remember('file:///new.cpp', new Set([FoldKind.Doc]));
    assert.equal(memory.toJson().length, kMaxRememberedFileCount);
    assert.equal(memory.find('file:///1.cpp'), undefined, 'the oldest entry is dropped');
    assert.deepEqual(Array.from(memory.find('file:///0.cpp')), [FoldKind.Plain], 'toggling a file again makes it the newest');
});

test('FoldMemory drops malformed stored values', () => {
    const memory = new FoldMemory([['file:///a.cpp', ['doc', 'bogus', 3]], ['file:///b.cpp', 'doc'], [7, ['doc']], 'text', null, ['file:///c.cpp']]);
    assert.deepEqual(memory.toJson(), [['file:///a.cpp', [FoldKind.Doc]]]);
    assert.deepEqual(new FoldMemory({ not: 'an array' }).toJson(), []);
});
