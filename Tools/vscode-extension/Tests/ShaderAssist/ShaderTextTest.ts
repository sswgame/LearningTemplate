/**
 * @file ShaderTextTest.ts
 * @brief HLSL 글 읽기 테스트입니다 — include · 매크로 · 함수 선언과 커서 자리의 이름.
 */

import assert from 'node:assert/strict';
import { test } from 'node:test';

import { SymbolType, parseShader, findNameAt } from '../../Source/ShaderAssist/ShaderText';

function listNames(text: string): string[] {
    return parseShader(text).listSymbol.map(({ type, qualifier, name, bDefinition, line }) => `${type === SymbolType.Macro ? '#' : ''}${qualifier === '' ? '' : `${qualifier}::`}${name}${bDefinition ? '' : ';'}@${line}`);
}

test('includes keep the position of the path, and commented ones are not includes', () => {
    const text = '// #include "a.hlsli"\r\n    #include "b/c.hlsli" // why\r\n/*\r\n#include "d.hlsli"\r\n*/\r\n#include <e.hlsli>\r\n';
    const { listInclude } = parseShader(text);
    assert.deepEqual(listInclude.map(({ spec, line, start, end }) => [spec, line, text.split('\r\n')[line].slice(start, end)]), [['b/c.hlsli', 1, 'b/c.hlsli'], ['e.hlsli', 5, 'e.hlsli']]);
});

test('macros keep their parameters, continued lines and the comment above', () => {
    const { listSymbol } = parseShader('/** @brief Adds. */\n#define SW_ADD( a, b ) \\\n    ( a + b )\n\n// far\n\n#define SW_ONE 1 // one\n');
    assert.deepEqual(listSymbol.map(({ name, listParameter, source, comment }) => ({ name, listParameter, source, comment })), [
        { name: 'SW_ADD', listParameter: ['a', 'b'], source: '#define SW_ADD( a, b ) \\\n    ( a + b )', comment: 'Adds.' },
        { name: 'SW_ONE', listParameter: null, source: '#define SW_ONE 1 // one', comment: '' },
    ]);
});

test('condition names leave out the include guard and other words', () => {
    const { listConditionName } = parseShader('// top\n#ifndef A_HLSLI\n#define A_HLSLI\n#if defined( SW_A ) && ( SW_B >= 2u ) // SW_COMMENT\n#elif !SW_C\n#endif\n#ifndef SW_D\n#define SW_D 1\n#endif\n#endif\n');
    assert.deepEqual(listConditionName, ['SW_A', 'SW_B', 'SW_C', 'SW_D']);
});

test('functions are declarations at the top level or in a struct, not calls', () => {
    assert.deepEqual(listNames([
        'struct Bloom : Base',                                   // 0
        '{',
        '    float _x;',
        '    static float3 apply( float2 uv );',                 // 3
        '};',
        'static float3 Bloom::apply( float2 uv )',               // 5
        '{',
        '    if ( isOn( uv ) ) { return load( uv ); }',
        '    return float3( 1, 2, 3 );',
        '}',
        'cbuffer PassCB : register( b0 ) { float4 g_Value; }',
        'Texture2D g_Texture : register( t0 );',
        'static const float kValue = max( 1, 2 );',
        'SW_DECLARE_BUFFER( uint, g_Buffer, 3 )',
        'SW_NUMTHREADS( 8, 8, 1 )',
        'void CSMain( uint3 id : SV_DispatchThreadID )',         // 15
        '{',
        '}',
        'float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target ) { return 0; }',   // 18
    ].join('\n')), ['Bloom::apply;@3', 'Bloom::apply@5', 'CSMain@15', 'PSMain@18']);
});

test('each #if branch starts from the same brace depth', () => {
    assert.deepEqual(listNames('#if A\nfloat f( int a )\n{\n#else\nfloat f( float a )\n{\n#endif\n    return g( a );\n}\nfloat h() { return 0; }\n'), ['f@1', 'f@4', 'h@9']);
});

test('findNameAt tells a qualified name and a member from a plain name', () => {
    const line = '    x = Bloom::apply( surface.load( uv ), 1.0f );';
    const describe = (needle: string): unknown[] => {
        const { name, qualifier, bMember } = findNameAt(line, line.indexOf(needle) + 1)!;
        return [name, qualifier, bMember];
    };
    assert.deepEqual([describe('apply'), describe('load'), describe('uv')], [['apply', 'Bloom', false], ['load', '', true], ['uv', '', false]]);
    assert.equal(findNameAt(line, 1), null);
});
