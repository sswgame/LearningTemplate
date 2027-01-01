import { test } from 'node:test';
import assert from 'node:assert/strict';
import { afterOpen, Conditionals, linesBefore } from '../../Source/ClangdAssist/Text/Blocks';
import { applyEdits } from '../../Source/ClangdAssist/Text/Edits';
import { blankComments, hasMixedEol, squash } from '../../Source/Common/CppText';

test('#if 구간: include guard 와 파일 전체를 감싼 #if 는 조건이 아니다', () => {
    const guard = '// 머리\n#ifndef A_H\n#define A_H\n#if X\nint a;\n#else\nint b;\n#endif\nint c;\n#endif\n';
    const inGuard = new Conditionals(guard);
    assert.equal(inGuard.at(guard.indexOf('int c')), undefined);
    assert.equal(inGuard.at(guard.indexOf('int b')), guard.indexOf('#if X'));
    assert.equal(guard.slice(inGuard.body.start, inGuard.body.end), '#if X\nint a;\n#else\nint b;\n#endif\nint c;\n');
    const platform = '#include "a.h"\n#if WIN\n#define M( x ) \\\n    x\nint a;\n#endif\n';
    assert.equal(new Conditionals(platform).at(platform.indexOf('int a')), undefined);
    const part = '#if WIN\nint a;\n#endif\nint b;\n';
    assert.equal(new Conditionals(part).at(part.indexOf('int a')), 0);
    assert.deepEqual(new Conditionals(part).body, { start: 0, end: part.length });
});

test('줄 넣기: 줄의 첫 글 앞이면 그 줄 앞, 아니면 줄을 끊는다', () => {
    const before = (text: string): string => applyEdits(text, [linesBefore(text, text.lastIndexOf('}'), '    x;\n')]);
    assert.equal(before('{\n    a;\n}\n'), '{\n    a;\n    x;\n}\n');
    assert.equal(before('n { a; }'), 'n { a;\n    x;\n}');
    assert.equal(before('n {\n/* 여러\n줄 */ }'), 'n {\n/* 여러\n줄 */\n    x;\n}');
    assert.deepEqual(afterOpen('{ // 주석\r\na', 0), { at: 9, broken: false });
    assert.deepEqual(afterOpen('{ /* 주석\n*/ a', 0), { at: 1, broken: true });
});

test('주석만 지우고 한 줄로 합친다: 리터럴 속은 그대로', () => {
    assert.equal(squash(blankComments('int a, // x\n  char b = \' \', /* y */ S c = "p  // q"')), 'int a, char b = \' \', S c = "p  // q"');
    assert.deepEqual(['a\r\nb\n', 'a\r\nb\r\n', 'a\n'].map(hasMixedEol), [true, false, false]);
});
