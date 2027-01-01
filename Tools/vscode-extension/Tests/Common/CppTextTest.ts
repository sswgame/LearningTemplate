/**
 * @file CppTextTest.ts
 * @brief `CppText` 의 주석 · 리터럴 가리기, 매크로 호출 찾기, 리터럴 읽기, 괄호 안 공백 테스트입니다.
 */

import assert from 'node:assert/strict';
import { test } from 'node:test';

import * as CppText from '../../Source/Common/CppText';

test('blankComments keeps strings, positions and line numbers', () => {
    const text = 'a // x "y"\nb /* c\n d */ "e // f" \'/\' R"(g // h)" 1\'000 // i\n';
    const blanked = CppText.blankComments(text);
    assert.equal(blanked.length, text.length);
    assert.equal(blanked.split('\n').length, text.split('\n').length);
    assert.ok(blanked.includes('"e // f"'));
    assert.ok(blanked.includes('R"(g // h)"'));
    assert.ok(blanked.includes('\'/\''));
    assert.ok(blanked.includes('1\'000'));
    assert.equal(blanked.includes('x "y"'), false);
    assert.equal(blanked.includes('d */'), false);
    assert.equal(blanked.includes('// i'), false);
});

test('blankComments does not treat a URL inside a string as a comment', () => {
    const text = 'SW_GLOBAL_VARIABLE( sw::string, gv_url, "https://example.com", "d" );';
    assert.equal(CppText.blankComments(text), text);
});

test('findMacroCalls splits arguments on top-level commas only and skips an unclosed call', () => {
    const text = 'M( int32, gv_x, foo( 1, 2 ), "a, (b)", { 3, 4 } )';
    const findArguments = (code: string): string[][] => CppText.findMacroCalls(code, /\b(M)\s*\(/g).map((call) => call.listArgument);
    assert.deepEqual(findArguments(text), [['int32', 'gv_x', 'foo( 1, 2 )', '"a, (b)"', '{ 3, 4 }']]);
    assert.deepEqual(findArguments('M( a, b'), []);
});

test('findMacroCalls skips preprocessor directives and their continuation lines', () => {
    const text = [
        '#define SW_GLOBAL_VARIABLE( type, name, defaultValue, desc ) \\',
        '    SW_GLOBAL_VARIABLE( type, name, defaultValue, desc )',
        '// SW_GLOBAL_VARIABLE( int32, gv_comment, 0, "c" );',
        'SW_GLOBAL_VARIABLE( bool, gv_multi, false,',
        '                    "first "',
        '                    "second" );',
    ].join('\r\n');
    const listCall = CppText.findMacroCalls(CppText.blankComments(text), /\b(SW_GLOBAL_VARIABLE)\s*\(/g);
    assert.equal(listCall.length, 1);
    assert.equal(listCall[0].lineNumber, 4);
    assert.equal(listCall[0].listArgument[1], 'gv_multi');
    assert.equal(CppText.parseStringLiteralSequence(listCall[0].listArgument[3]), 'first second');
});

test('parseLiteral reads each literal type and keeps expressions verbatim', () => {
    assert.deepEqual(CppText.parseLiteral('true'), { type: 'bool', value: 'true' });
    assert.deepEqual(CppText.parseLiteral(' -12u '), { type: 'int', value: '-12' });
    assert.deepEqual(CppText.parseLiteral('0.5f'), { type: 'float', value: '0.5' });
    assert.deepEqual(CppText.parseLiteral('1e3'), { type: 'float', value: '1e3' });
    assert.deepEqual(CppText.parseLiteral('u8"a\\"b\\n"'), { type: 'string', value: 'a"b\n' });
    assert.deepEqual(CppText.parseLiteral('RHIBackend::DirectX12'), { type: 'expression', value: 'RHIBackend::DirectX12' });
});

test('parseStringLiteralSequence rejects anything that is not only literals', () => {
    assert.equal(CppText.parseStringLiteralSequence('"a" + b'), null);
    assert.equal(CppText.parseStringLiteralSequence('kName'), null);
    assert.equal(CppText.parseStringLiteralSequence('"\\x41\\u00e9"'), 'Aé');
});

test('normalizeTypeName drops spaces and a leading ::, but keeps namespaces', () => {
    assert.equal(CppText.normalizeTypeName(' sw::string '), 'sw::string');
    assert.equal(CppText.normalizeTypeName('::std:: string'), 'std::string');
    assert.equal(CppText.normalizeTypeName('RHIBackend'), 'RHIBackend');
});

test('maskCode: 큰 글을 여러 개 번갈아 가려도 글마다 제 결과를 준다', () => {
    const texts = Array.from({ length: 12 }, (_, i) => `int value${i} = 0; // 주석 ${i}\n`.repeat(200) + `const char* s${i} = "문자열 ${i}";\n`);
    const expected = texts.map(t => t.replace(/\/\/ 주석 \d+/g, m => ' '.repeat(m.length)).replace(/"문자열 \d+"/, m => `"${' '.repeat(m.length - 2)}"`));
    // 캐시 크기(8)를 넘겨 밀려난 글과 남은 글을 모두 다시 본다
    for (const round of [0, 1, 2]) {
        for (const [i, text] of texts.entries()) assert.equal(CppText.maskCode(text), expected[i], `${round} 회 ${i}`);
        assert.equal(CppText.maskCode(texts[0]), expected[0]);
    }
});

test('괄호 안쪽 공백: 빈 괄호와 문자열 속 괄호는 그대로', () => {
    assert.equal(CppText.padParens('int area(int scale) const override'), 'int area( int scale ) const override');
    assert.equal(CppText.padParens('void draw() const'), 'void draw() const');
    assert.equal(CppText.padParens('void run(void (*callback)(int), const char* text = "(")'), 'void run( void ( *callback )( int ), const char* text = "(" )');
    assert.equal(CppText.padParens('f( a,  b )'), 'f( a,  b )');
    assert.equal(CppText.padParens('g(  )'), 'g()');
});
