import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { applyEdits, composeEdits, NestedEdit } from '../../Source/ClangdAssist/Text/Edits';
import { FileIndex, includeChanges } from '../../Source/ClangdAssist/Text/Includes';
import { Host } from '../../Source/ClangdAssist/Host';
import { moveToFolder } from '../../Source/ClangdAssist/Refactor/MoveFile';
import { databaseDirectory, unindexed } from '../../Source/ClangdAssist/IndexState';

const edit = (start: number, end: number, text: string): NestedEdit => ({ start, end, build: () => text });

test('같은 자리의 삽입은 교체에 묻히지 않고 적은 순서를 지킨다', () => {
    const out = applyEdits('abc', composeEdits('abc', [edit(0, 2, 'X'), edit(0, 0, '1'), edit(0, 0, '2'), edit(3, 3, '!')]));
    assert.equal(out, '12Xc!');
});

test('include: 루트 기준은 끝이 하나뿐일 때만 고치고, 같은 이름이 둘이면 알린다', () => {
    const files = new FileIndex(['/p/src/a/w.h', '/p/src/b/use.cpp', '/p/src/c/x.h', '/p/src/d/x.h']);
    const text = '#include "a/w.h"\n#include <a/w.h>\n#include "x.h"\n';
    const moved = includeChanges('/p/src/b/use.cpp', text, '/p/src/a/w.h', '/p/src/e/w.h', files);
    assert.equal(applyEdits(text, moved.edits), '#include "e/w.h"\n#include <e/w.h>\n#include "x.h"\n');
    assert.equal(includeChanges('/p/src/b/use.cpp', text, '/p/src/c/x.h', '/p/src/e/x.h', files).unresolved.length, 1);
    assert.equal(includeChanges('/p/src/b/use.cpp', text, '/p/src/a/w.h', '/q/w.h', files).unresolved.length, 2);
    // 새 자리가 같은 루트여도 끝이 맞는 파일이 둘이면 어느 것인지 모른다
    const twins = new FileIndex(['/p/src/k/x.h', '/p/lib/k/x.h', '/p/src/b/use.cpp']);
    const ambiguous = includeChanges('/p/src/b/use.cpp', '#include "k/x.h"\n', '/p/src/k/x.h', '/p/src/n/x.h', twins);
    assert.deepEqual([ambiguous.edits.length, ambiguous.unresolved.length], [0, 1]);
});

test('include: raw string 과 주석 속의 글은 고치지 않는다', () => {
    const files = new FileIndex(['/p/src/a/w.h', '/p/src/b/use.cpp']);
    const text = 'const char* s = R"(\n#include "a/w.h"\n)";\n/*\n#include "a/w.h"\n*/\n#include "a/w.h" // 진짜\n';
    const moved = includeChanges('/p/src/b/use.cpp', text, '/p/src/a/w.h', '/p/src/e/w.h', files);
    assert.equal(applyEdits(text, moved.edits), text.replace('"a/w.h" //', '"e/w.h" //'));
});

test('목록에 없는 파일은 옮기지 않는다', async () => {
    const host = { canonical: (uri: string) => uri } as Host;
    const result = await moveToFolder(host, 'file:///C:/p/gen/a/w.h', 'C:/p/gen/b', ['file:///C:/p/src/a/w.h']);
    assert.match(result.message ?? '', /목록에 없는/);
    assert.equal(result.rename, undefined);
});

test('색인 파일이 없는 소스를 센다', () => {
    const root = mkdtempSync(join(tmpdir(), 'clangd-assist-index-'));
    try {
        mkdirSync(join(root, 'build'));
        mkdirSync(join(root, 'src'));
        writeFileSync(join(root, 'build/compile_commands.json'), JSON.stringify([{ file: 'src/A.cpp' }, { file: 'src/b.cpp' }]));
        assert.equal(databaseDirectory(join(root, 'src/A.cpp')), join(root, 'build'));
        assert.deepEqual(unindexed(join(root, 'build')), { missing: 2, total: 2 });
        mkdirSync(join(root, '.cache/clangd/index'), { recursive: true });
        writeFileSync(join(root, '.cache/clangd/index/A.cpp.0123456789ABCDEF.idx'), '');
        assert.deepEqual(unindexed(join(root, 'build')), { missing: 1, total: 2 });
    } finally {
        rmSync(root, { recursive: true, force: true });
    }
});
