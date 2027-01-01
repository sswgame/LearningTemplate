// Inline · Introduce · 정의 정렬 · = default/delete/pure · 선언과 정의 맞추기 · 지우기 · 다시 쓰기 · 파일 옮기기를 실제 clangd 로.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { existsSync, mkdirSync, renameSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { inlineAt } from '../../../Source/ClangdAssist/Refactor/Inline';
import { introduceField, introduceNamespaceAlias, introduceTypedef } from '../../../Source/ClangdAssist/Refactor/Introduce';
import { moveToFolder } from '../../../Source/ClangdAssist/Refactor/MoveFile';
import { rewrite, Rewrite } from '../../../Source/ClangdAssist/Refactor/Rewrite';
import { safeDelete } from '../../../Source/ClangdAssist/Refactor/SafeDelete';
import { sortDefinitions } from '../../../Source/ClangdAssist/Refactor/SortDefinitions';
import { addSpecifier } from '../../../Source/ClangdAssist/Refactor/Specifiers';
import { syncSignature } from '../../../Source/ClangdAssist/Refactor/SyncSignature';
import { at, kTestParams, select, withProject, write } from './ClangdProject';

/** 한 파일 프로젝트에서 기능을 돌리고 결과 글을 준다. 거절이면 편집이 없어야 한다. */
const file = (name: string, text: string) => ({ [name]: text });

test('지역 · 전역 변수 인라인: 괄호 · 형식 유지 · 선언 삭제, 뜻이 바뀌면 거절', kTestParams, async () => {
    const code = `int twice( int v ) { return v * 2; }
void take( int& v ) { ++v; }
const int kStep = 3;

int use( int p )
{
    const int sum = p + 1;
    float half = 1;
    int shared = p;
    take( shared );
    int called = twice( p );
    int m = p;
    int stale = m + 2;
    m = 7;
    return sum * 2 + static_cast<int>( half / 2 ) + shared + called + stale + kStep + m;
}
`;
    await withProject(file('a.cpp', code), async ({ host, uri, read, check }) => {
        for (const needle of ['shared );', 'called =', 'stale =']) {
            const refused = await inlineAt(host, uri('a.cpp'), at(code, needle));
            assert.equal(refused.edits.size, 0, needle);
            assert.ok(refused.message, needle);
        }
        write(await inlineAt(host, uri('a.cpp'), at(code, 'sum =')));
        assert.ok(read('a.cpp').includes('return ( p + 1 ) * 2 +'), read('a.cpp'));
        assert.ok(!read('a.cpp').includes('const int sum'), read('a.cpp'));
        await check(['a.cpp']);
    });
    await withProject(file('a.cpp', code), async ({ host, uri, read, check }) => {
        write(await inlineAt(host, uri('a.cpp'), at(code, 'half / 2')));
        assert.ok(read('a.cpp').includes('static_cast<int>( static_cast<float>( 1 ) / 2 )'), read('a.cpp'));
        await check(['a.cpp']);
    });
});

test('함수 인라인: 인자 치환 · 멤버 앞에 객체 · void 문장, 함수 포인터가 있으면 선언을 남긴다', kTestParams, async () => {
    const header = `#pragma once
namespace game
{
    struct Box
    {
        int _width;
        int area( int h ) const { return _width * h; }
    };
    inline int gScale = 2;
    int scaled( int v );
    void bump( int& v );
}
`;
    const source = `#include "box.h"
namespace game
{
    int scaled( int v ) { return v * gScale; }
    void bump( int& v ) { ++v; }
}

int next();

int use( game::Box& box, game::Box* other )
{
    int total = box.area( 1 + 2 ) + other->area( 3 );
    game::bump( total );
    total += game::scaled( total ) + game::scaled( next() );
    return total - game::scaled( 4 );
}
`;
    await withProject({ 'box.h': header, 'box.cpp': source }, async ({ host, uri, read, check }) => {
        write(await inlineAt(host, uri('box.cpp'), at(source, 'area( 1')));
        assert.ok(read('box.cpp').includes('int total = ( box._width * ( 1 + 2 ) ) + ( other->_width * 3 );'), read('box.cpp'));
        assert.ok(!read('box.h').includes('area'), read('box.h'));
        await check(['box.cpp']);
    });
    await withProject({ 'box.h': header, 'box.cpp': source }, async ({ host, uri, read, check }) => {
        write(await inlineAt(host, uri('box.cpp'), at(source, 'bump( total')));
        assert.ok(read('box.cpp').includes('++total;'), read('box.cpp'));
        assert.ok(!read('box.h').includes('bump'), read('box.h'));
        await check(['box.cpp']);
    });
    await withProject({ 'box.h': header, 'box.cpp': source }, async ({ host, uri, read, check }) => {
        const result = write(await inlineAt(host, uri('box.cpp'), at(source, 'scaled( 4')));
        const changed = read('box.cpp');
        assert.ok(changed.includes('return total - ( 4 * game::gScale );'), changed);
        assert.ok(changed.includes('game::scaled( next() )'), '부작용이 있는 인자는 남긴다\n' + changed);
        assert.ok(read('box.h').includes('int scaled( int v );'), '남은 호출이 있으면 선언을 지우지 않는다');
        assert.ok(result.unresolved.length >= 1);
        await check(['box.cpp']);
    });
});

test('형식 별칭 인라인: 한정 · const 포인터는 남긴다', kTestParams, async () => {
    const code = `namespace game
{
    struct Item {};
    using ItemPtr = Item*;
    typedef unsigned int Id;
}
game::Id first( game::ItemPtr item ) { return item ? 1 : 0; }
int second( const game::ItemPtr item ) { game::ItemPtr a = item, b = item; return a == b; }
`;
    await withProject(file('a.cpp', code), async ({ host, uri, read, check }) => {
        const result = write(await inlineAt(host, uri('a.cpp'), at(code, 'ItemPtr item')));
        const changed = read('a.cpp');
        assert.ok(changed.includes('first( game::Item* item )'), changed);
        assert.ok(changed.includes('const game::ItemPtr item') && changed.includes('game::ItemPtr a = item, b = item'), changed);
        assert.ok(changed.includes('using ItemPtr'), '남은 사용이 있으면 선언을 둔다');
        assert.equal(result.unresolved.length, 2, JSON.stringify(result.unresolved));
        await check(['a.cpp']);
    });
    await withProject(file('a.cpp', code), async ({ host, uri, read, check }) => {
        write(await inlineAt(host, uri('a.cpp'), at(code, 'Id first')));
        assert.ok(read('a.cpp').includes('unsigned int first(') && !read('a.cpp').includes('typedef'), read('a.cpp'));
        await check(['a.cpp']);
    });
});

test('멤버 · typedef · namespace 별칭 만들기', kTestParams, async () => {
    const header = `#pragma once
namespace engine { namespace detail { struct Node { int id; }; } }
class Player
{
public:
    void tick( int dt );
    int peek() const;

private:
    int _time = 0;
};
`;
    const source = `#include "player.h"

void Player::tick( int dt )
{
    int speed = dt * 2;
    _time += speed + ( dt * 3 );
}

int Player::peek() const { return _time * 2; }

engine::detail::Node* find( engine::detail::Node* head )
{
    engine::detail::Node* found = head;
    return found;
}
`;
    const files = { 'player.cpp': source, 'player.h': header };
    await withProject(files, async ({ host, uri, read, check }) => {
        const refused = await introduceField(host, uri('player.cpp'), select(source, '_time * 2'), '_double', '    ');
        assert.equal(refused.edits.size, 0, 'const 함수');
        write(await introduceField(host, uri('player.cpp'), select(source, 'dt * 3'), '_boost', '    '));
        assert.ok(read('player.cpp').includes('    _boost = dt * 3;\n    _time += speed + ( _boost );'), read('player.cpp'));
        assert.ok(read('player.h').includes('int _time = 0;\n    int _boost{};'), read('player.h'));
        await check(['player.cpp']);
    });
    await withProject(files, async ({ host, uri, read, check }) => {
        const position = at(source, 'speed =');
        write(await introduceField(host, uri('player.cpp'), { start: position, end: position }, '_speed', '    '));
        assert.ok(read('player.cpp').includes('    _speed = dt * 2;\n    _time += _speed +'), read('player.cpp'));
        assert.ok(read('player.h').includes('int _speed{};'), read('player.h'));
        await check(['player.cpp']);
    });
    await withProject(files, async ({ host, uri, read, check }) => {
        write(await introduceTypedef(host, uri('player.cpp'), select(source, 'engine::detail::Node*'), 'NodePtr'));
        const changed = read('player.cpp');
        assert.ok(changed.includes('using NodePtr = engine::detail::Node*;\nNodePtr find( NodePtr head )'), changed);
        assert.ok(changed.includes('NodePtr found = head;'), changed);
        await check(['player.cpp']);
    });
    await withProject(files, async ({ host, uri, read, check }) => {
        write(await introduceNamespaceAlias(host, uri('player.cpp'), at(source, 'detail::Node* find'), 'detail_ns'));
        const changed = read('player.cpp');
        assert.ok(changed.includes('namespace detail_ns = engine::detail;\ndetail_ns::Node* find( detail_ns::Node* head )'), changed);
        await check(['player.cpp']);
    });
});

test('정의를 선언 순서로 정렬: 주석은 따라가고 사이의 다른 코드는 넘지 않는다', kTestParams, async () => {
    const header = `#pragma once
struct Order
{
    Order();
    void first();
    void second();
    void third();
    void fourth();
};
`;
    const source = `#include "order.h"

// 셋째
void Order::third() {}

Order::Order() {}

void Order::first() { third(); }

static int gHelper = 0;

void Order::fourth() { ++gHelper; }

void Order::second() {}
`;
    await withProject({ 'order.cpp': source, 'order.h': header }, async ({ host, uri, read, check }) => {
        const result = write(await sortDefinitions(host, uri('order.h'), at(header, 'struct Order')));
        assert.equal(read('order.cpp'), `#include "order.h"

Order::Order() {}

void Order::first() { third(); }

// 셋째
void Order::third() {}

static int gHelper = 0;

void Order::second() {}

void Order::fourth() { ++gHelper; }
`);
        assert.ok(result.unresolved.length > 0, '구간이 갈렸다고 알린다');
        await check(['order.cpp']);
    });
});

test('= default · = delete · = 0: 클래스 밖 정의를 함께 고치고 본문이 있으면 거절', kTestParams, async () => {
    const header = `#pragma once
struct Shape
{
    Shape();
    Shape( const Shape& other );
    virtual ~Shape() {}
    virtual int area() const;
    int sides() const;
    int _count = 0;
};
`;
    const source = `#include "shape.h"

Shape::Shape() {}

Shape::Shape( const Shape& other ) : _count{ other._count } {}

int Shape::area() const { return 0; }

int Shape::sides() const { return _count; }

int use( Shape& a ) { return a.sides(); }
`;
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        assert.equal((await addSpecifier(host, uri('shape.h'), at(header, 'Shape( const', 1), 'default')).edits.size, 0, '초기화 목록이 있다');
        assert.equal((await addSpecifier(host, uri('shape.h'), at(header, 'sides', 1), 'pure')).edits.size, 0, '가상이 아니다');
        assert.equal((await addSpecifier(host, uri('shape.h'), at(header, 'area', 1), 'default')).edits.size, 0, '특수 멤버가 아니다');
        write(await addSpecifier(host, uri('shape.h'), at(header, 'Shape();', 1), 'default'));
        assert.ok(read('shape.cpp').includes('Shape::Shape() = default;'), read('shape.cpp'));
        await check(['shape.cpp']);
    });
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        write(await addSpecifier(host, uri('shape.h'), at(header, '~Shape', 1), 'default'));
        assert.ok(read('shape.h').includes('virtual ~Shape() = default;'), read('shape.h'));
        const deleted = write(await addSpecifier(host, uri('shape.cpp'), at(source, 'sides() const {', 1), 'delete'));
        assert.ok(read('shape.h').includes('int sides() const = delete;'), read('shape.h'));
        assert.ok(!read('shape.cpp').includes('Shape::sides'), read('shape.cpp'));
        assert.ok(deleted.unresolved.length === 1, JSON.stringify(deleted.unresolved));
        const changed = read('shape.cpp');
        await check(['shape.cpp'], line => changed.split('\n')[line].startsWith('int use'));
    });
    await withProject({ 'shape.h': header, 'shape.cpp': source }, async ({ host, uri, read, check }) => {
        write(await addSpecifier(host, uri('shape.h'), at(header, 'area', 1), 'pure'));
        assert.ok(read('shape.h').includes('virtual int area() const = 0;'), read('shape.h'));
        await check(['shape.cpp']);
    });
});

test('손으로 고친 정의에 선언을 맞추고 반대 방향도 맞춘다', kTestParams, async () => {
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

test('safe delete: 쓰는 곳이 있으면 알리고 없으면 선언과 정의를 지운다', kTestParams, async () => {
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

test('식 · 문장 다시 쓰기', kTestParams, async () => {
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

test('파일을 옮기면 include 를 함께 고친다', kTestParams, async () => {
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
