// 선언 · 정의 맞추기, safe delete, 연산자 생성, 식 다시 쓰기, 뼈대 생성, 파일 옮기기를 실제 clangd 로.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { existsSync, mkdirSync, renameSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { generateAccessors } from '../../../Source/ClangdAssist/Refactor/Generate';
import { introduceField, introduceNamespaceAlias, introduceTypedef } from '../../../Source/ClangdAssist/Refactor/Introduce';
import { moveToFolder } from '../../../Source/ClangdAssist/Refactor/MoveFile';
import { generateOperators, OperatorType } from '../../../Source/ClangdAssist/Refactor/Operators';
import { rewrite, Rewrite } from '../../../Source/ClangdAssist/Refactor/Rewrite';
import { safeDelete } from '../../../Source/ClangdAssist/Refactor/SafeDelete';
import {
    createDerivedClass, generateDocComment, generateFromUsage, generateMock, generateOverrides, overridable,
} from '../../../Source/ClangdAssist/Refactor/Scaffold';
import { syncSignature } from '../../../Source/ClangdAssist/Refactor/SyncSignature';
import { at, options, select, withProject, write } from './ClangdProject';

test('손으로 고친 정의에 선언을 맞추고 반대 방향도 맞춘다', options, async () => {
    const header = `#pragma once
struct Meter
{
    int read( int unit = 1 ) const;
    void reset( int value );
};
`;
    const source = `#include "meter.h"

long Meter::read( long unit, bool raw ) noexcept { return raw ? unit : 0; }

void Meter::reset( int start ) { (void)start; }
`;
    await withProject({ 'meter.cpp': source, 'meter.h': header }, async ({ host, uri, read, check }) => {
        write(await syncSignature(host, uri('meter.cpp'), at(source, 'read(')));
        assert.ok(read('meter.h').includes('long read( long unit = 1, bool raw ) const') === false, read('meter.h'));
        assert.ok(read('meter.h').includes('long read( long unit, bool raw ) noexcept;'), read('meter.h'));
        await check(['meter.cpp']);
    });
    await withProject({ 'meter.cpp': source.replace('long Meter::read( long unit, bool raw ) noexcept { return raw ? unit : 0; }', 'int Meter::read( int unit ) const { return unit; }'), 'meter.h': header },
        async ({ host, uri, read, check }) => {
            write(await syncSignature(host, uri('meter.h'), at(header, 'reset')));
            assert.ok(read('meter.cpp').includes('void Meter::reset( int value ) { (void)value; }'), read('meter.cpp'));
            await check(['meter.cpp']);
        });
});

test('safe delete: 쓰는 곳이 있으면 알리고 없으면 선언과 정의를 지운다', options, async () => {
    const header = `#pragma once
struct Tool
{
    /// 안 쓰는 것
    void unused();
    void used();
};
`;
    const source = `#include "tool.h"

void Tool::unused() {}

void Tool::used() {}

void run( Tool& tool ) { tool.used(); }
`;
    await withProject({ 'tool.cpp': source, 'tool.h': header }, async ({ host, uri, read, check }) => {
        const refused = await safeDelete(host, uri('tool.cpp'), at(source, 'used(); }'));
        assert.equal(refused.edits.size, 0);
        assert.ok(refused.unresolved.length > 0, refused.message);
        write(await safeDelete(host, uri('tool.h'), at(header, 'unused')));
        assert.ok(!read('tool.h').includes('unused') && !read('tool.h').includes('안 쓰는'), read('tool.h'));
        assert.ok(!read('tool.cpp').includes('unused'), read('tool.cpp'));
        await check(['tool.cpp']);
    });
});

// 프로젝트 다섯 개가 표준 헤더를 색인한다. 빌드가 함께 돌면 몇 분이 걸린다
test('비교 · 스트림 · 해시 · swap 생성', { ...options, timeout: 600000 }, async () => {
    const header = `#pragma once
#include <string>
namespace game
{
    class Score
    {
    public:
        int value = 0;

    private:
        std::string _name;
        unsigned _flag : 1;
    };
}
`;
    const source = `#include "score.h"
`;
    const use: Record<OperatorType, string> = {
        equality: 'bool f( game::Score a ) { return a == a && !( a != a ); }',
        relational: 'bool f( game::Score a ) { return a < a || a >= a; }',
        stream: 'void f( std::ostream& out, game::Score a ) { out << a; }',
        hash: 'size_t f( game::Score a ) { return std::hash<game::Score>{}( a ); }',
        swap: 'void f( game::Score a, game::Score b ) { swap( a, b ); }',
    };
    for (const operatorType of Object.keys(use) as OperatorType[]) {
        await withProject({ 'score.h': header, 'score.cpp': source + use[operatorType] + '\n' }, async ({ host, uri, read, check }) => {
            write(await generateOperators(host, uri('score.h'), at(header, 'class Score', 7), operatorType, '    '));
            assert.notEqual(read('score.h'), header, operatorType);
            await check(['score.cpp']);
        });
    }
});

test('식 · 문장 다시 쓰기', options, async () => {
    const code = `int pick( int a, int b, float f )
{
    int big = a > b ? a : b;
    if( a > 0 )
    {
        if( b > 0 || a > 1 )
        {
            big += 1;
        }
    }
    if( f < 1.0f && !( a == b ) )
        big = 1;
    else
        big = 2;
    int later;
    later = big + 1;
    int now = later * 2;
    if( now > 3 )
        return a;
    else
        return b;
}
`;
    const cases: [Rewrite, string, string][] = [
        ['toIf', '? a', 'int big;\n    if( a > b )\n    {\n        big = a;\n    }\n    else\n    {\n        big = b;\n    }'],
        ['mergeIf', 'if( a > 0 )', 'if( a > 0 && ( b > 0 || a > 1 ) )\n    {\n        big += 1;\n    }'],
        ['invertIf', 'if( f', 'if( !( f < 1.0f ) || a == b )\n        big = 2;\n    else\n        big = 1;'],
        ['toConditional', 'if( now', 'return now > 3 ? a : b;'],
        ['toConditional', 'if( f', 'big = f < 1.0f && !( a == b ) ? 1 : 2;'],
        ['deMorgan', '&& !', 'if( !( !( f < 1.0f ) || a == b ) )'],
        ['joinDeclaration', 'int later;', 'int later = big + 1;\n    int now'],
        ['splitDeclaration', 'now =', 'int now;\n    now = later * 2;'],
    ];
    for (const [rewriteType, needle, expected] of cases) {
        await withProject({ 'a.cpp': code }, async ({ host, uri, read, check }) => {
            const result = write(await rewrite(host, uri('a.cpp'), at(code, needle), rewriteType, '    '));
            assert.ok(read('a.cpp').includes(expected), `${rewriteType} ${result.message}\n${read('a.cpp')}`);
            await check(['a.cpp']);
        });
    }
});

test('재정의 · 파생 클래스 · mock · 문서 주석', options, async () => {
    const header = `#pragma once
#define MOCK_METHOD( ret, name, args, specs ) ret name args const override
struct Shape
{
    virtual ~Shape() = default;
    virtual int area( int scale ) const;
    virtual void draw() const = 0;
};
struct Square : Shape
{
};
`;
    const source = '#include "shape.h"\n';
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        const position = at(header, 'struct Square', 8);
        const choices = await overridable(host, uri('shape.h'), position);
        assert.equal(choices.length, 2, JSON.stringify(choices));
        write(await generateOverrides(host, uri('shape.h'), position, choices, '    '));
        assert.ok(read('shape.h').includes('int area( int scale ) const override;'), read('shape.h'));
        await check(['shape.cpp']);
    });
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        write(await createDerivedClass(host, uri('shape.h'), at(header, 'struct Shape', 8), 'Circle', '    '));
        assert.ok(read('shape.h').includes('class Circle : public Shape'), read('shape.h'));
        await check(['shape.cpp']);
    });
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        write(await generateMock(host, uri('shape.h'), at(header, 'struct Shape', 8), '    '));
        assert.ok(read('shape.h').includes('MOCK_METHOD( int, area, ( int ), ( const, override ) );'), read('shape.h'));
        await check(['shape.cpp']);
    });
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        write(await generateDocComment(host, uri('shape.h'), at(header, 'area')));
        assert.ok(read('shape.h').includes('    /**\n     * @brief\n     * @param scale\n     * @return\n     */\n    virtual int area'), read('shape.h'));
        await check(['shape.cpp']);
    });
});

test('사용에서 함수 · 멤버 선언 생성', options, async () => {
    const code = `struct Bag
{
    int size = 0;
};

int use( int count, Bag bag )
{
    int total = measure( count, 2.5f );
    bag.label( "x" );
    bag.weight = 3;
    return total;
}
`;
    for (const [needle, expected] of [
        ['measure', 'int measure( int count, float arg2 );'],
        ['label', 'void label( const char* arg1 );'],
        ['weight', 'int weight{};'],
    ]) {
        await withProject({ 'a.cpp': code }, async ({ host, uri, read, check }) => {
            const result = write(await generateFromUsage(host, uri('a.cpp'), at(code, needle, 1), '    '));
            const changed = read('a.cpp');
            assert.ok(changed.includes(expected), `${needle} ${result.message}\n${changed}`);
            // 아직 선언하지 않은 다른 두 줄의 오류만 남는다
            const others = ['measure( count', 'bag.label', 'bag.weight'].filter(n => !n.includes(needle));
            await check(['a.cpp'], line => others.some(n => changed.split('\n')[line].includes(n)));
        });
    }
});

test('파일을 옮기면 include 를 함께 고친다', options, async () => {
    const files = {
        'main.cpp': '#include "part/widget.h"\nWidget w;\n',
        'part/widget.h': '#pragma once\n#include "base.h"\nstruct Widget : Base {};\n',
        'part/base.h': '#pragma once\nstruct Base {};\n',
    };
    await withProject(files, async ({ host, root, uri, read, check }) => {
        const result = write(await moveToFolder(host, uri('part/widget.h'), join(root, 'ui'), Object.keys(files).map(uri)));
        assert.ok(result.rename);
        mkdirSync(join(root, 'ui'));
        renameSync(fileURLToPath(result.rename.from), fileURLToPath(result.rename.to));
        assert.ok(existsSync(join(root, 'ui/widget.h')));
        assert.ok(read('main.cpp').includes('#include "ui/widget.h"'), read('main.cpp'));
        assert.ok(read('ui/widget.h').includes('#include "../part/base.h"'), read('ui/widget.h'));
        await check(['main.cpp']);
    });
});

test('한 줄 namespace · 템플릿에서도 문서 주석 · 사용에서 선언 · 비교 · getter 를 맞는 자리에 넣는다', options, async () => {
    const files = {
        'line.cpp': 'namespace g { void run() { helper( 1 ); } }\n',
        'tpl.h': '#pragma once\ntemplate <typename T>\nT twice( T v ) { return v + v; }\n',
        'one.h': '#pragma once\nstruct One { int v; };\n',
        'two.h': '#pragma once\nclass Two { int _v; };\n',
        'member.h': '#pragma once\nstruct Holder\n{\npublic:\n    template <typename T>\n    T twice( T v ) { return v + v; }\n};\n',
        'type.cpp': 'namespace a::b { struct S {}; }\nnamespace g { a::b::S* p; }\n',
        'alias.cpp': 'namespace a::b { struct S {}; }\nnamespace g { a::b::S* p; }\n',
        'field.cpp': 'struct Empty { int run(); };\nint Empty::run() { int n = 3; return n; }\n',
        'use.cpp': '#include "member.h"\n#include "tpl.h"\n#include "one.h"\n#include "two.h"\n',
    };
    await withProject(files, async ({ host, uri, read, check }) => {
        write(await generateFromUsage(host, uri('line.cpp'), at(files['line.cpp'], 'helper'), '    '));
        assert.equal(read('line.cpp'), 'namespace g {\nvoid helper( int arg1 );\n\nvoid run() { helper( 1 ); } }\n');
        write(await generateDocComment(host, uri('tpl.h'), at(files['tpl.h'], 'twice')));
        assert.match(read('tpl.h'), /once\n\/\*\*\n[\s\S]*\*\/\ntemplate <typename T>\nT twice/);
        write(await generateOperators(host, uri('one.h'), at(files['one.h'], 'One'), 'equality', '    '));
        assert.match(read('one.h'), /^#pragma once\nstruct One \{ int v;\n\n    friend bool operator==[\s\S]*\n\};\n$/);
        write(await generateAccessors(host, uri('two.h'), at(files['two.h'], '_v'), { getterPrefix: 'get', setterPrefix: 'set', indentUnit: '    ' }));
        assert.match(read('two.h'), /^#pragma once\nclass Two \{ int _v;\npublic:\n    int getV\(\) const\n[\s\S]*\n\};\n$/);
        write(await generateDocComment(host, uri('member.h'), at(files['member.h'], 'twice')));
        assert.match(read('member.h'), /public:\n    \/\*\*\n[\s\S]*\*\/\n    template <typename T>/);
        const type = files['type.cpp'];
        write(await introduceTypedef(host, uri('type.cpp'), select(type, 'a::b::S*'), 'Ptr'));
        assert.equal(read('type.cpp'), 'namespace a::b { struct S {}; }\nnamespace g {\nusing Ptr = a::b::S*;\nPtr p; }\n');
        write(await introduceNamespaceAlias(host, uri('alias.cpp'), at(type, 'b::S*'), 'ab'));
        assert.equal(read('alias.cpp'), 'namespace a::b { struct S {}; }\nnamespace g {\nnamespace ab = a::b;\nab::S* p; }\n');
        write(await introduceField(host, uri('field.cpp'), select(files['field.cpp'], '3'), '_n', '    '));
        assert.match(read('field.cpp'), /^struct Empty \{ int run\(\);\n\nprivate:\n    int _n\{\};\n\};\n/);
        await check(['line.cpp', 'use.cpp', 'type.cpp', 'alias.cpp', 'field.cpp']);
    });
});
