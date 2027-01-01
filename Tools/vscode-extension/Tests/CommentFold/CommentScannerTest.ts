/**
 * @file CommentScannerTest.ts
 * @brief `CommentScanner` 의 토크나이저(문자열 · 원시 문자열 · 줄 잇기 · 자릿수 구분자 · CRLF)와 접을 범위 고르기 테스트입니다.
 */

import assert from 'node:assert/strict';
import { test } from 'node:test';

import { FoldType, scanComments, collectFoldRanges } from '../../Source/CommentFold/CommentScanner';

/** @brief 글의 접을 범위를 `[start, end]` 쌍으로 돌려줍니다. */
function foldRanges(listLine: string[], minimumLineCount = 2, newLine = '\n'): number[][] {
    return collectFoldRanges(scanComments(listLine.join(newLine)), minimumLineCount).map((range) => [range.start, range.end]);
}

/** @brief 글의 접을 범위를 `[start, end, type]` 로 돌려줍니다. */
function foldTypes(listLine: string[]): [number, number, FoldType][] {
    return collectFoldRanges(scanComments(listLine.join('\n')), 2).map((range) => [range.start, range.end, range.type]);
}

test('comment markers inside string and character literals are not comments', () => {
    const { listComment } = scanComments('const char* a = "// x /* y"; char b = \'/\'; const char* c = "\\" // still string"; // real');
    assert.equal(listComment.length, 1);
    assert.equal(listComment[0].text, '// real');
    assert.equal(listComment[0].bOwnLine, false);
});

test('raw strings hide comment markers, also across lines and with a delimiter', () => {
    const text = [
        'auto a = R"(// not )" /* nor */ ")";',
        'auto b = u8R"xy(line',
        '/* still raw',
        ')" // still raw )xy";',
        '// comment on line 4',
    ].join('\n');
    const { listComment } = scanComments(text);
    assert.deepEqual(listComment.map((comment) => [comment.startLine, comment.text]), [[0, '/* nor */'], [4, '// comment on line 4']]);
});

test('digit separators are not character literals', () => {
    const { listComment } = scanComments("int a = 1'000'000; // one\nint b = 0x1'F; float c = 1.5e+3f; // two\n");
    assert.deepEqual(listComment.map((comment) => comment.text), ['// one', '// two']);
});

test('a backslash at the end of a // comment continues it onto the next line', () => {
    const { listComment } = scanComments('// first \\\n   second\nint x;\n');
    assert.equal(listComment.length, 1);
    assert.equal(listComment[0].startLine, 0);
    assert.equal(listComment[0].endLine, 1);
});

test('a backslash continues a string onto the next line', () => {
    const { listComment } = scanComments('const char* s = "a \\\n// inside";\n// outside\n');
    assert.deepEqual(listComment.map((comment) => [comment.startLine, comment.text]), [[2, '// outside']]);
});

test('block comments do not nest: /* /* */ ends at the first */', () => {
    const { listComment } = scanComments('/* /* */ int x; */\n');
    assert.equal(listComment.length, 1);
    assert.equal(listComment[0].text, '/* /* */');
    assert.equal(listComment[0].bCodeAfter, true);
});

test('an unterminated block comment runs to the end of the text', () => {
    const { listComment } = scanComments('int x;\n/* open\nnever closed');
    assert.equal(listComment.length, 1);
    assert.equal(listComment[0].endLine, 2);
});

test('doc comment markers follow Doxygen', () => {
    const { listComment } = scanComments('/// a\n//! b\n//// c\n// d\n/** e */\n/*! f */\n/**/\n/* g */\n');
    assert.deepEqual(listComment.map((comment) => comment.bDoc), [true, true, false, false, true, true, false, false]);
});

test('a run of // lines folds as one range; a blank line or code ends the run', () => {
    assert.deepEqual(foldRanges([
        '// a',     // 0
        '// b',     // 1
        '',         // 2
        '// c',     // 3
        '// d',     // 4
        'int x;',   // 5
        '// e',     // 6
        '// f',     // 7
        '// g',     // 8
    ]), [[0, 1], [3, 4], [6, 8]]);
});

test('a doc run and a plain run next to each other fold separately', () => {
    assert.deepEqual(foldRanges(['/// a', '/// b', '// c', '// d', '//! e', '/// f']), [[0, 1], [2, 3], [4, 5]]);
});

test('end-of-line comments never fold and break a run', () => {
    assert.deepEqual(foldRanges([
        'int a; // x',  // 0
        'int b; // y',  // 1
        '// c',         // 2
        'int d; // z',  // 3
        '// e',         // 4
    ]), []);
    assert.deepEqual(foldRanges(['void f() { /* a', '   b */', '}']), [], 'a block comment after code on its first line does not fold');
});

test('a single-line comment does not fold; minimumLineCount raises the bar', () => {
    assert.deepEqual(foldRanges(['// a', 'int x;', '/* b */']), []);
    assert.deepEqual(foldRanges(['/* a', ' b */', '// c', '// d', '// e'], 3), [[2, 4]]);
    assert.deepEqual(foldRanges(['// a', '// b'], 0), [[0, 1]], 'a count below two still needs two lines');
});

test('code after */ on the last line keeps that line visible', () => {
    assert.deepEqual(foldRanges(['/* a', ' b', ' c */ int x;']), [[0, 1]]);
    assert.deepEqual(foldRanges(['/* a', ' b */ int x;']), [], 'only one comment line would be left');
});

test('CRLF text gives the same ranges as LF', () => {
    const listLine = ['/**', ' * doc', ' */', 'int x; // t', '// a', '// b \\', '   c', 'const char* s = "// q";'];
    assert.deepEqual(foldRanges(listLine, 2, '\r\n'), foldRanges(listLine));
    assert.deepEqual(foldRanges(listLine), [[0, 2], [4, 6]]);
});

test('leading comments and @file blocks are the file header; #pragma once does not end it', () => {
    const listLine = [
        '// Copyright line 1',      // 0
        '// Copyright line 2',      // 1
        '#pragma once',             // 2
        '/**',                      // 3
        ' * @file Sample.h',        // 4
        ' */',                      // 5
        '#include <a>',             // 6
        '/** class doc',            // 7
        ' */',                      // 8
        'class A {};',              // 9
        '/* \\file also a header */', // 10
    ];
    assert.deepEqual(foldTypes(listLine), [[0, 1, FoldType.Header], [3, 5, FoldType.Header], [7, 8, FoldType.Doc]]);
});

test('each fold range carries its type: header, doc or plain', () => {
    assert.deepEqual(foldTypes([
        '#include <a>',         // 0
        '/// doc run',          // 1
        '/// second line',      // 2
        '// plain run',         // 3
        '// second line',       // 4
        '/*! doc block',        // 5
        ' */',                  // 6
        '/* plain block',       // 7
        ' */',                  // 8
        '/** late header',      // 9
        ' *  \\file Late.h */', // 10
    ]), [[1, 2, FoldType.Doc], [3, 4, FoldType.Plain], [5, 6, FoldType.Doc], [7, 8, FoldType.Plain], [9, 10, FoldType.Header]]);
    assert.deepEqual(foldTypes(['/// only', '/// comments', '', '// in this', '// file']), [[0, 1, FoldType.Header], [3, 4, FoldType.Header]], 'without any code every comment is the header');
    assert.deepEqual(foldTypes(['// license', '// text', 'int x;', '// after', '// code']), [[0, 1, FoldType.Header], [3, 4, FoldType.Plain]]);
    assert.deepEqual(foldTypes(['int x;', '// @file Late.h', '// text']), [[1, 2, FoldType.Header]], 'one tagged line makes the whole run the header');
});

test('collectFoldRanges requires an integer line count', () => {
    assert.throws(() => collectFoldRanges(scanComments(''), undefined as never), /정수/);
    assert.throws(() => collectFoldRanges(scanComments(''), { minimumLineCount: 2 } as never), /정수/);
});

test('a large file scans quickly', () => {
    const listLine: string[] = [];
    for (let index = 0; index < 20000; ++index)
        listLine.push(index % 5 === 0 ? '' : index % 2 === 0 ? `// comment ${index} "quoted"` : `int value${index} = ${index}'000; /* note */ const char* s = "/* x */";`);
    const startTime = process.hrtime.bigint();
    const listRange = foldRanges(listLine);
    const elapsedMs = Number(process.hrtime.bigint() - startTime) / 1e6;
    assert.equal(listRange.length, 0, 'comment lines alternate with code, so no run reaches two lines');
    assert.ok(elapsedMs < 500, `20 000 lines took ${elapsedMs} ms`);
});
