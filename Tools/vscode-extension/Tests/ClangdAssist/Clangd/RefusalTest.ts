// 조용히 뜻이 바뀌거나 코드가 사라질 수 있는 곳: 거절하거나 글이 정확해야 한다.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { FeatureResult } from '../../../Source/ClangdAssist/Host';
import { generateOperators } from '../../../Source/ClangdAssist/Refactor/Operators';
import { inlineAt } from '../../../Source/ClangdAssist/Refactor/Inline';
import { introduceField } from '../../../Source/ClangdAssist/Refactor/Introduce';
import { rewrite } from '../../../Source/ClangdAssist/Refactor/Rewrite';
import { safeDelete } from '../../../Source/ClangdAssist/Refactor/SafeDelete';
import { sortDefinitions } from '../../../Source/ClangdAssist/Refactor/SortDefinitions';
import { addSpecifier } from '../../../Source/ClangdAssist/Refactor/Specifiers';
import { at, kTestParams, select, withProject, write } from './ClangdProject';

const refused = (result: FeatureResult, what: string): void => {
    assert.equal(result.edits.size, 0, what);
    assert.ok(result.message || result.unresolved.length, what);
};

test('지울 때 앞의 코드 줄은 주석으로 보지 않고, 블록 주석은 통째로 가져간다', kTestParams, async () => {
    const code = `void run( int* out )
{
    *out = 1;
    int unused = 0;
}
/* 둘째 줄에 별표가 없는
   블록 주석

   빈 줄까지 */
void gone() {}
/* n */ int kept;
void gone2() {}
`;
    await withProject({ 'a.cpp': code }, async ({ host, uri, read, check }) => {
        write(await safeDelete(host, uri('a.cpp'), at(code, 'unused')));
        assert.ok(read('a.cpp').includes('    *out = 1;\n}'), read('a.cpp'));
        await check(['a.cpp']);
    });
    await withProject({ 'a.cpp': code }, async ({ host, uri, read, check }) => {
        write(await safeDelete(host, uri('a.cpp'), at(code, 'gone()')));
        assert.ok(!read('a.cpp').includes('블록 주석') && !read('a.cpp').includes('/* 둘째'), read('a.cpp'));
        await check(['a.cpp']);
    });
    await withProject({ 'a.cpp': code }, async ({ host, uri, read }) => {
        write(await safeDelete(host, uri('a.cpp'), at(code, 'gone2')));
        assert.ok(read('a.cpp').includes('/* n */ int kept;'), read('a.cpp'));
    });
});

test('평가 조건 · 횟수 · 이름이 바뀌는 곳은 고치지 않는다', kTestParams, async () => {
    const code = `struct Lock { Lock( int ); };
int next();
bool both( bool a, bool b ) { return a && b; }
void idle() {}
using Spare = int;
struct S
{
    int* p;
    void use( int v );
    void tick()
    {
        if( p )
            use( *p + 1 );
        for( int i = 0; i < 3; ++i )
            use( i );
        if( const int x = 4 )
            use( x );
        bool ok = both( p != nullptr, next() > 0 );
        int k = *p + 1;
        {
            int* p = nullptr;
            use( k );
        }
        Lock guard( 1 );
    }
};
`;
    await withProject({ 'a.cpp': code }, async ({ host, uri, read }) => {
        refused(await introduceField(host, uri('a.cpp'), select(code, '*p + 1'), '_f', '    '), '중괄호 없는 if 가지');
        refused(await rewrite(host, uri('a.cpp'), at(code, 'i = 0'), 'splitDeclaration', '    '), 'for 초기화');
        refused(await inlineAt(host, uri('a.cpp'), at(code, 'x = 4')), 'if 안의 선언');
        refused(await inlineAt(host, uri('a.cpp'), at(code, 'both( p')), '단락 평가 뒤의 부작용 인자');
        refused(await inlineAt(host, uri('a.cpp'), at(code, 'k = *p')), '이름 가림');
        refused(await inlineAt(host, uri('a.cpp'), at(code, 'idle')), '호출 없는 함수');
        refused(await inlineAt(host, uri('a.cpp'), at(code, 'Spare')), '사용 없는 별칭');
        refused(await safeDelete(host, uri('a.cpp'), at(code, 'guard')), '효과가 있는 초기값');
        assert.equal(read('a.cpp'), code);
    });
});

test('순수 가상 소멸자 거절, 뒤 주석은 정의와 함께, include 는 앞 묶음 뒤', kTestParams, async () => {
    const header = `#pragma once
#include <cstddef>
#if 0
#include <vector>
#endif
struct Point
{
    virtual ~Point() {}
    void a();
    void b();
    int x = 0;
};
`;
    const source = `#include "point.h"
void Point::b() {} // 둘
void Point::a() {} // 하나
`;
    await withProject({ 'point.cpp': source, 'point.h': header }, async ({ host, uri, read, check }) => {
        refused(await addSpecifier(host, uri('point.h'), at(header, '~Point', 1), 'pure'), '순수 가상 소멸자');
        write(await sortDefinitions(host, uri('point.cpp'), at(source, 'Point::b')));
        assert.ok(read('point.cpp').includes('void Point::a() {} // 하나\nvoid Point::b() {} // 둘\n'), read('point.cpp'));
        write(await generateOperators(host, uri('point.h'), at(header, 'struct Point', 8), 'stream', '    '));
        assert.ok(read('point.h').startsWith('#pragma once\n#include <cstddef>\n#include <ostream>\n#if 0'), read('point.h'));
        await check(['point.cpp']);
    });
});
