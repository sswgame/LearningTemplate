// 실제 clangd 에 붙어 기능을 끝까지 돌린다: 편집 → 디스크에 적용 → clangd 진단 0 오류.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { applyEdits } from '../../../Source/ClangdAssist/Text/Edits';
import { DEFAULT_STYLE } from '../../../Source/ClangdAssist/Text/InitializerList';
import { Lines, Position } from '../../../Source/Common/CppText';
import { addMissingInitializers, sortInitializers } from '../../../Source/ClangdAssist/Refactor/Constructors';
import { changeSignature, readSignature } from '../../../Source/ClangdAssist/Refactor/ChangeSignature';
import { generateAccessors, generateDefinitions } from '../../../Source/ClangdAssist/Refactor/Generate';
import { FeatureResult } from '../../../Source/ClangdAssist/Host';
import { findClangd, StdioHost } from './StdioHost';

const clangd = findClangd();
const skip = clangd ? false : 'clangd 를 찾지 못했습니다(CLANGD_PATH)';

const HEADER = `#pragma once
struct Base
{
    explicit Base( int seed ) : _seed{ seed } {}
    virtual ~Base() = default;
    virtual int get( int a, int b = 2 ) const;
    int _seed;
};

class Widget : public Base
{
public:
    Widget();
    Widget( int count, const int& limit ) : Base( count ), _count( count ) {} // 한글 주석
    Widget( char ) : Widget() {}
    int get( int a, int b ) const override;

private:
    int _count;
    float _scale = 1.0f;
    unsigned _flag : 1;
    const int& _limit;
    int _values[ 4 ];
};

int use( Widget& widget, Base* base );
`;

const SOURCE = `#include "widget.h"
#define TWICE( x ) ( ( x ) * 2 )
namespace
{
    const int kLimit = 8;
}

Widget::Widget()
    : _flag{ 1 }
    , Base{ 0 }
    , _limit{ kLimit }
{
}

int Base::get( int a, int b ) const { return a + b; }

int Widget::get( int a, int b ) const
{
    return a - b;
}

int use( Widget& widget, Base* base )
{
    int sum = widget.get( widget.get( 1, 2 ), TWICE( 3 ) );
    sum += base->get( 4 );
    auto method = &Widget::get;
    return sum + ( widget.*method )( 0, 0 );
}
`;

async function withProject(files: Record<string, string>, body: (host: StdioHost, root: string) => Promise<void>): Promise<void> {
    const root = mkdtempSync(join(tmpdir(), 'clangd-assist-'));
    for (const [name, text] of Object.entries(files)) writeFileSync(join(root, name), text);
    const sources = Object.keys(files).filter(f => f.endsWith('.cpp'));
    writeFileSync(join(root, 'compile_commands.json'),
        JSON.stringify(sources.map(file => ({ directory: root, file, arguments: ['clang++', '-std=c++17', '-c', file] }))));
    const host = new StdioHost(clangd!, root);
    try {
        await host.start();
        // 첫 파일만 연다. 나머지(짝 .cpp)는 VS Code 처럼 기능이 색인에서 찾아 필요할 때 연다
        await host.open(host.uri(Object.keys(files)[0]));
        await host.waitForIndex();
        await body(host, root);
    } finally {
        await host.stop();
        rmSync(root, { recursive: true, force: true, maxRetries: 20, retryDelay: 100 });
    }
}

const at = (text: string, needle: string, offset = 0): Position => {
    const index = text.indexOf(needle);
    assert.ok(index >= 0, needle);
    return new Lines(text).positionAt(index + offset);
};

function write(result: FeatureResult): void {
    for (const [uri, file] of result.edits) writeFileSync(fileURLToPath(uri), applyEdits(file.text, file.edits));
}

/** 새 clangd 로 다시 읽어 오류 진단이 없는지 본다(돌던 clangd 는 옛 preamble 로 먼저 답할 수 있다). */
async function assertNoErrors(root: string, files: string[], allow: (line: number) => boolean = () => false): Promise<void> {
    const host = new StdioHost(clangd!, root);
    try {
        await host.start();
        for (const file of files) {
            const errors = (await host.diagnose(host.uri(file))).filter(d => d.severity === 1 && !allow(d.range.start.line));
            assert.deepEqual(errors.map(d => `${file}:${d.range.start.line + 1} ${d.message}`), [], readFileSync(join(root, file), 'utf8'));
        }
    } finally {
        await host.stop();
    }
}

test('빠진 멤버 초기화를 모든 생성자에 선언 순서로 넣고 정렬한다', { skip, timeout: 60000 }, async () => {
    await withProject({ 'widget.h': HEADER, 'widget.cpp': SOURCE }, async (host, root) => {
        const added = await addMissingInitializers(host, host.uri('widget.h'), at(HEADER, 'class Widget', 7), DEFAULT_STYLE);
        write(added);
        const header = readFileSync(join(root, 'widget.h'), 'utf8');
        const source = readFileSync(join(root, 'widget.cpp'), 'utf8');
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

        const fresh = new StdioHost(clangd!, root);
        try {
            await fresh.start();
            await fresh.open(fresh.uri('widget.cpp'));
            await fresh.open(fresh.uri('widget.h'));
            write(await sortInitializers(fresh, fresh.uri('widget.cpp'), at(source, 'Widget::Widget', 8), DEFAULT_STYLE));
        } finally {
            await fresh.stop();
        }
        const sorted = readFileSync(join(root, 'widget.cpp'), 'utf8');
        assert.ok(sorted.includes(`    : Base{ 0 }
    , _count{}
    , _flag{ 1 }
    , _limit{ kLimit }
    , _values{}
{`), sorted);
        await assertNoErrors(root, ['widget.cpp']);
    });
});

const FIXED = SOURCE.replace(': _flag{ 1 }\n    , Base{ 0 }', ': Base{ 0 }\n    , _flag{ 1 }');

test('시그니처 변경: 선언 · 정의 · 오버라이드 · 중첩 호출을 고치고 함수 포인터는 보고한다', { skip, timeout: 60000 }, async () => {
    await withProject({ 'widget.h': HEADER, 'widget.cpp': FIXED }, async (host, root) => {
        const found = await readSignature(host, host.uri('widget.cpp'), at(FIXED, 'widget.get', 7));
        assert.ok(found);
        const [a, b] = found.signature.params;
        const result = await changeSignature(found.target, {
            returnType: 'long',
            params: [{ ...b, name: 'base' }, { ...a, type: 'long' }, { type: 'bool', name: 'clamp', callValue: 'false' }],
        });
        write(result);
        const header = readFileSync(join(root, 'widget.h'), 'utf8');
        const source = readFileSync(join(root, 'widget.cpp'), 'utf8');
        assert.ok(header.includes('virtual long get( int base, long a, bool clamp ) const;'), '앞으로 온 기본값은 뗀다\n' + header);
        assert.ok(header.includes('long get( int base, long a, bool clamp ) const override;'), header);
        assert.ok(source.includes('long Base::get( int base, long a, bool clamp ) const { return a + base; }'), source);
        assert.ok(source.includes('long Widget::get( int base, long a, bool clamp ) const'), source);
        assert.ok(source.includes('return a - base;'), source);
        assert.ok(source.includes('widget.get( TWICE( 3 ), widget.get( 2, 1, false ), false )'), source);
        assert.ok(source.includes('base->get( 2, 4, false )'), source);
        assert.ok(result.unresolved.some(u => u.reason.includes('함수 포인터')), JSON.stringify(result.unresolved));

        // 남는 오류는 직접 고치라고 알린 함수 포인터 호출 한 줄뿐이다
        const pointerLine = new Lines(source).positionAt(source.indexOf('widget.*method')).line;
        await assertNoErrors(root, ['widget.cpp'], line => line === pointerLine);
    });
});

test('생성자 시그니처 변경: 변수 선언 · 중괄호 · new · 위임 호출과 초기화 목록의 인자 이름', { skip, timeout: 60000 }, async () => {
    const header = `#pragma once
struct Point
{
    Point( int x, int y = 0 );
    Point() : Point( 1 ) {}
    int sum;
};
`;
    const source = `#include "point.h"
#define ORIGIN() Point( 0, 0 )
#define MAKE( a, b ) Point( a, b )

Point::Point( int x, int y )
    : sum{ x + y }
{}

int use()
{
    Point a( 1, 2 );
    Point b{ 3 };
    Point* c = new Point{ 4, 5 };
    Point d = Point( 6 );
    Point e = 7;
    Point f = ORIGIN();
    Point g = MAKE( 8, 9 );
    const int total = a.sum + b.sum + c->sum + d.sum + e.sum + f.sum + g.sum;
    delete c;
    return total;
}
`;
    await withProject({ 'point.h': header, 'point.cpp': source }, async (host, root) => {
        const found = await readSignature(host, host.uri('point.h'), at(header, 'Point( int', 0));
        assert.ok(found && found.target.isConstructor);
        const [x, y] = found.signature.params;
        const result = await changeSignature(found.target, { returnType: '', params: [y, { ...x, name: 'left' }] });
        write(result);
        const changed = readFileSync(join(root, 'point.cpp'), 'utf8');
        assert.ok(readFileSync(join(root, 'point.h'), 'utf8').includes('Point( int y, int left );'), changed);
        assert.ok(changed.includes('Point::Point( int y, int left )\n    : sum{ left + y }'), changed);
        for (const call of ['Point a( 2, 1 );', 'Point b{ 0, 3 };', 'new Point{ 5, 4 };', 'Point( 0, 6 );']) {
            assert.ok(changed.includes(call), `${call}\n${changed}`);
        }
        assert.ok(changed.includes('MAKE( 8, 9 )') && changed.includes('#define MAKE( a, b ) Point( a, b )'), '매크로 인자는 건드리지 않는다\n' + changed);

        const lineOf = (needle: string): number => new Lines(changed).positionAt(changed.indexOf(needle)).line;
        const reported = new Set(result.unresolved.map(u => u.position.line));
        for (const needle of ['Point e = 7;', 'Point f = ORIGIN();', 'Point g = MAKE( 8, 9 );']) {
            assert.ok(reported.has(lineOf(needle)), `${needle} 를 알린다 ${JSON.stringify(result.unresolved)}`);
        }
        // 남는 오류는 직접 고치라고 알린 줄(과 그 매크로 정의)뿐이다
        const macroLines = [lineOf('#define ORIGIN'), lineOf('#define MAKE')];
        await assertNoErrors(root, ['point.cpp'], line => reported.has(line) || macroLines.includes(line));
    });
});

test('헤더 기본값 있는 함수 포인터는 빼고, 비트 필드는 이동하지 않고, 인자는 철자가 달라도 맞춘다', { skip, timeout: 60000 }, async () => {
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
    await withProject({ 'mixed.h': header, 'mixed.cpp': '#include "mixed.h"\n' }, async (host, root) => {
        const result = await addMissingInitializers(host, host.uri('mixed.h'), at(header, 'struct Mixed', 8), DEFAULT_STYLE);
        write(result);
        const changed = readFileSync(join(root, 'mixed.h'), 'utf8');
        assert.ok(changed.includes(': flag{ other.flag }\n        , count{ std::move( other.count ) }'), changed);
        assert.ok(changed.includes(': flag{}\n        , count{ count }\n        , tag{ tag }'), changed);
        assert.ok(!changed.includes('callback{'), changed);
        assert.ok(result.unresolved.some(u => u.reason.includes('union')), JSON.stringify(result.unresolved));
        await assertNoErrors(root, ['mixed.cpp']);
    });
});

test('복사 · 이동 생성자는 원본의 멤버로 초기화한다', { skip, timeout: 60000 }, async () => {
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
    await withProject({ 'item.h': header, 'item.cpp': '#include "item.h"\n' }, async (host, root) => {
        write(await addMissingInitializers(host, host.uri('item.h'), at(header, 'struct Item', 8), DEFAULT_STYLE));
        const changed = readFileSync(join(root, 'item.h'), 'utf8');
        assert.ok(changed.includes('        , count{ other.count }\n        , data{ other.data }'), changed);
        assert.ok(changed.includes('        , count{ std::move( other.count ) }'), changed);
        assert.ok(changed.includes('        , count{ count }\n        , data{}'), changed);
        await assertNoErrors(root, ['item.cpp']);
    });
});

test('인자 목록의 주석은 지우지 않는다: 선언이면 통째로 멈추고 호출이면 그 호출만 알린다', { skip, timeout: 60000 }, async () => {
    const source = `void commented( int a /* 왼쪽 */, int b );
void plain( int a, int b ) {}
void use()
{
    plain( 1 /* 첫 */, 2 );
    plain( 3, 4 );
}
`;
    await withProject({ 'note.cpp': source }, async host => {
        const swap = async (needle: string) => {
            const found = await readSignature(host, host.uri('note.cpp'), at(source, needle));
            assert.ok(found);
            const [a, b] = found.signature.params;
            return changeSignature(found.target, { returnType: 'void', params: [b, a] });
        };
        const refused = await swap('commented(');
        assert.equal(refused.edits.size, 0);
        assert.ok(refused.unresolved.some(u => u.reason.includes('주석')), JSON.stringify(refused));

        const partial = await swap('plain(');
        const [file] = [...partial.edits.values()];
        const changed = applyEdits(file.text, file.edits);
        assert.ok(changed.includes('void plain( int b, int a ) {}') && changed.includes('plain( 4, 3 );'), changed);
        assert.ok(changed.includes('plain( 1 /* 첫 */, 2 );'), changed);
        assert.ok(partial.unresolved.some(u => u.position.line === 4), JSON.stringify(partial.unresolved));
    });
});

test('정의 생성과 getter · setter', { skip, timeout: 60000 }, async () => {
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
    await withProject({ 'actor.h': header, 'actor.cpp': source }, async (host, root) => {
        write(await generateDefinitions(host, host.uri('actor.h'), at(header, 'class Actor', 7)));
        const generated = readFileSync(join(root, 'actor.cpp'), 'utf8');
        assert.ok(generated.includes('Actor::Actor( int hp )\n{}'), generated);
        assert.ok(generated.includes('Actor::State Actor::getState() const noexcept\n{'), generated);
        assert.ok(generated.includes('void Actor::reset()\n{'), generated);

        write(await generateAccessors(host, host.uri('actor.h'), at(header, 'int _hp', 5), { getterPrefix: 'get', setterPrefix: 'set', indentUnit: '    ' }));
        const withAccessors = readFileSync(join(root, 'actor.h'), 'utf8');
        assert.ok(withAccessors.includes('int getHp() const'), withAccessors);
        assert.ok(withAccessors.indexOf('setHp') < withAccessors.indexOf('private:'), withAccessors);
        await assertNoErrors(root, ['actor.h', 'actor.cpp']);
    });
});
