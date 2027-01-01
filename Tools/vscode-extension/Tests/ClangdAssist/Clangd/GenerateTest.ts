// 생성자 초기화 · 정의 · getter · 연산자 · 재정의 · 사용에서 선언 생성을 실제 clangd 로.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { kDefaultStyle } from '../../../Source/ClangdAssist/Text/InitializerList';
import { addMissingInitializers, sortInitializers } from '../../../Source/ClangdAssist/Refactor/Constructors';
import { generateAccessors, generateDefinitions } from '../../../Source/ClangdAssist/Refactor/Generate';
import { introduceField, introduceNamespaceAlias, introduceTypedef } from '../../../Source/ClangdAssist/Refactor/Introduce';
import { generateOperators, OperatorType } from '../../../Source/ClangdAssist/Refactor/Operators';
import { createDerivedClass, generateDocComment, generateFromUsage, generateOverrides, overridable } from '../../../Source/ClangdAssist/Refactor/Scaffold';
import { fakeUi } from '../FakeUi';
import { at, invoke, kClangdPath, kTestParams, select, withProject, write } from './ClangdProject';
import { StdioHost } from './StdioHost';
import { kWidgetHeader, kWidgetSource } from './Widget';

test('빠진 멤버 초기화를 모든 생성자에 선언 순서로 넣고 정렬한다', kTestParams, async () => {
    await withProject({ 'widget.h': kWidgetHeader, 'widget.cpp': kWidgetSource }, async ({ host, root, uri, read, check }) => {
        const added = await addMissingInitializers(host, uri('widget.h'), at(kWidgetHeader, 'class Widget', 7), kDefaultStyle);
        write(added);
        const header = read('widget.h');
        const source = read('widget.cpp');
        assert.ok(header.includes(`    Widget( int count, const int& limit )
        : Base( count )
        , _count( count )
        , _flag{}
        , _limit{ limit }
        , _values{}
    {} // 한글 주석`), header);
        assert.ok(header.includes('Widget( char ) : Widget() {}'), '위임 생성자는 그대로');
        assert.ok(!header.includes('_scale{'), '헤더 기본값이 있는 멤버는 제외');
        assert.ok(source.includes(`Widget::Widget()
    : _count{}
    , _flag{ 1 }
    , Base{ 0 }
    , _limit{ kLimit }
    , _values{}
{`), source);

        const fresh = new StdioHost(kClangdPath, root);
        try {
            await fresh.start();
            await fresh.open(fresh.uri('widget.cpp'));
            await fresh.open(fresh.uri('widget.h'));
            write(await sortInitializers(fresh, fresh.uri('widget.cpp'), at(source, 'Widget::Widget', 8), kDefaultStyle));
        } finally {
            await fresh.stop();
        }
        const sorted = read('widget.cpp');
        assert.ok(sorted.includes(`    : Base{ 0 }
    , _count{}
    , _flag{ 1 }
    , _limit{ kLimit }
    , _values{}
{`), sorted);
        await check(['widget.cpp']);
    });
});

test('헤더 기본값 있는 함수 포인터는 빼고, 비트 필드는 이동하지 않고, 인자는 철자가 달라도 맞춘다', kTestParams, async () => {
    const header = `#pragma once
#include <utility>
namespace ns { struct Tag {}; }
struct Mixed
{
    Mixed( Mixed&& other ) {}
    Mixed( unsigned count, const ns::Tag& tag ) {}
    using Byte = unsigned char;
    Byte flag : 1;
    unsigned count;
    ns::Tag tag;
    void ( *callback )( int ) = nullptr;
    union { int asInt; float asFloat; };
};
`;
    await withProject({ 'mixed.h': header, 'mixed.cpp': '#include "mixed.h"\n' }, async ({ host, uri, read, check }) => {
        const result = await addMissingInitializers(host, uri('mixed.h'), at(header, 'struct Mixed', 8), kDefaultStyle);
        write(result);
        const changed = read('mixed.h');
        assert.ok(changed.includes(': flag{ other.flag }\n        , count{ std::move( other.count ) }'), changed);
        assert.ok(changed.includes(': flag{}\n        , count{ count }\n        , tag{ tag }'), changed);
        assert.ok(!changed.includes('callback{'), changed);
        assert.ok(result.unresolved.some(u => u.reason.includes('union')), JSON.stringify(result.unresolved));
        await check(['mixed.cpp']);
    });
});

test('복사 · 이동 생성자는 원본의 멤버로 초기화한다', kTestParams, async () => {
    const header = `#pragma once
#include <utility>
template <typename T>
struct Holder {};
struct Item : Holder<int>
{
    Item( const Item& other ) : Holder<int>{} {}
    Item( Item&& other ) noexcept : Holder<int>{} {}
    Item( int count ) : Holder<int>{} {}
    int count;
    int* data;
};
`;
    await withProject({ 'item.h': header, 'item.cpp': '#include "item.h"\n' }, async ({ host, uri, read, check }) => {
        write(await addMissingInitializers(host, uri('item.h'), at(header, 'struct Item', 8), kDefaultStyle));
        const changed = read('item.h');
        assert.ok(changed.includes('        , count{ other.count }\n        , data{ other.data }'), changed);
        assert.ok(changed.includes('        , count{ std::move( other.count ) }'), changed);
        assert.ok(changed.includes('        , count{ count }\n        , data{}'), changed);
        await check(['item.cpp']);
    });
});

test('정의 생성과 getter · setter', kTestParams, async () => {
    const header = `#pragma once
namespace game
{
class Actor
{
public:
    enum class State { Idle };
    Actor( int hp = 3 );
    State getState() const noexcept;
    static void reset();

private:
    int _hp;
    const char* _name;
};
}
`;
    const source = `#include "actor.h"

namespace game
{
}
`;
    await withProject({ 'actor.h': header, 'actor.cpp': source }, async ({ host, uri, read, check }) => {
        write(await generateDefinitions(host, uri('actor.h'), at(header, 'class Actor', 7)));
        const generated = read('actor.cpp');
        assert.ok(generated.includes('Actor::Actor( int hp )\n{}'), generated);
        assert.ok(generated.includes('Actor::State Actor::getState() const noexcept\n{'), generated);
        assert.ok(generated.includes('void Actor::reset()\n{'), generated);

        write(await generateAccessors(host, uri('actor.h'), at(header, 'int _hp', 5), { getterPrefix: 'get', setterPrefix: 'set', indentUnit: '    ' }));
        const withAccessors = read('actor.h');
        assert.ok(withAccessors.includes('int getHp() const'), withAccessors);
        assert.ok(withAccessors.indexOf('setHp') < withAccessors.indexOf('private:'), withAccessors);
        await check(['actor.h', 'actor.cpp']);
    });
});

// 프로젝트 다섯 개가 표준 헤더를 색인한다. 빌드가 함께 돌면 몇 분이 걸린다
test('비교 · 스트림 · 해시 · swap 생성', { ...kTestParams, timeout: 600000 }, async () => {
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

test('재정의 · 파생 클래스 · 문서 주석', kTestParams, async () => {
    const header = `#pragma once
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
        write(await generateDocComment(host, uri('shape.h'), at(header, 'area')));
        assert.ok(read('shape.h').includes('    /**\n     * @brief\n     * @param scale\n     * @return\n     */\n    virtual int area'), read('shape.h'));
        await check(['shape.cpp']);
    });
});

test('명령 표: 가상 함수 재정의는 고른 것만 넣고, 닫으면 아무것도 하지 않는다', kTestParams, async () => {
    const header = `#pragma once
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
    await withProject({ 'shape.h': header, 'shape.cpp': '#include "shape.h"\n' }, async ({ host, uri, read, check }) => {
        const position = at(header, 'struct Square', 8);
        const closed = fakeUi([undefined]);
        assert.equal(await invoke('generateOverrides', host, uri('shape.h'), position, closed), undefined);
        assert.deepEqual(closed.asked, ['재정의할 함수']);
        const ui = fakeUi([labels => labels.filter(l => l.includes('draw'))]);
        write((await invoke('generateOverrides', host, uri('shape.h'), position, ui))!);
        assert.ok(/void draw\(\s*\) const override;/.test(read('shape.h')) && !/area\([^)]*\) const override/.test(read('shape.h')), read('shape.h'));
        await check(['shape.cpp']);
    });
});

test('사용에서 함수 · 멤버 선언 생성', kTestParams, async () => {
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

test('한 줄 namespace · 템플릿에서도 문서 주석 · 사용에서 선언 · 비교 · getter 를 맞는 자리에 넣는다', kTestParams, async () => {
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
