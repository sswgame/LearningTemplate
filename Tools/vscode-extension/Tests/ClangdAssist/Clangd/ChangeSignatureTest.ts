// 시그니처 변경을 실제 clangd 로: 편집 → 디스크에 적용 → clangd 진단 0 오류.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { applyEdits } from '../../../Source/ClangdAssist/Text/Edits';
import { Lines } from '../../../Source/Common/CppText';
import { changeSignature, readSignature } from '../../../Source/ClangdAssist/Refactor/ChangeSignature';
import { fakeUi } from '../FakeUi';
import { at, invoke, kTestParams, withProject, write } from './ClangdProject';
import { kWidgetHeader, kWidgetSource } from './Widget';

const kSortedSource = kWidgetSource.replace(': _flag{ 1 }\n    , Base{ 0 }', ': Base{ 0 }\n    , _flag{ 1 }');

test('시그니처 변경: 선언 · 정의 · 오버라이드 · 중첩 호출을 고치고 함수 포인터는 보고한다', kTestParams, async () => {
    await withProject({ 'widget.h': kWidgetHeader, 'widget.cpp': kSortedSource }, async ({ host, uri, read, check }) => {
        const found = await readSignature(host, uri('widget.cpp'), at(kSortedSource, 'widget.get', 7));
        assert.ok(found);
        const [a, b] = found.signature.params;
        const result = await changeSignature(found.target, {
            returnType: 'long',
            params: [{ ...b, name: 'base' }, { ...a, type: 'long' }, { type: 'bool', name: 'clamp', callValue: 'false' }],
        });
        write(result);
        const header = read('widget.h');
        const source = read('widget.cpp');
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
        await check(['widget.cpp'], line => line === pointerLine);
    });
});

test('생성자 시그니처 변경: 변수 선언 · 중괄호 · new · 위임 호출과 초기화 목록의 인자 이름', kTestParams, async () => {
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
    await withProject({ 'point.h': header, 'point.cpp': source }, async ({ host, uri, read, check }) => {
        const found = await readSignature(host, uri('point.h'), at(header, 'Point( int', 0));
        assert.ok(found && found.target.isConstructor);
        const [x, y] = found.signature.params;
        const result = await changeSignature(found.target, { returnType: '', params: [y, { ...x, name: 'left' }] });
        write(result);
        const changed = read('point.cpp');
        assert.ok(read('point.h').includes('Point( int y, int left );'), changed);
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
        await check(['point.cpp'], line => reported.has(line) || macroLines.includes(line));
    });
});

test('인자 목록의 주석은 지우지 않는다: 선언이면 통째로 멈추고 호출이면 그 호출만 알린다', kTestParams, async () => {
    const source = `void commented( int a /* 왼쪽 */, int b );
void plain( int a, int b ) {}
void use()
{
    plain( 1 /* 첫 */, 2 );
    plain( 3, 4 );
}
`;
    await withProject({ 'note.cpp': source }, async ({ host, uri }) => {
        const swap = async (needle: string) => {
            const found = await readSignature(host, uri('note.cpp'), at(source, needle));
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

test('명령 표: 시그니처 변경은 창에서 고른 대로 선언 · 정의 · 호출을 고친다', kTestParams, async () => {
    const header = '#pragma once\nint scale( int value, int factor = 2 );\n';
    const source = '#include "math.h"\n\nint scale( int value, int factor ) { return value * factor; }\n\nint twice() { return scale( 3 ); }\n';
    await withProject({ 'math.cpp': source, 'math.h': header }, async ({ host, uri, read, check }) => {
        const ui = fakeUi(['1. int value', '아래로', '적용']);
        write((await invoke('changeSignature', host, uri('math.cpp'), at(source, 'scale( 3 )'), ui))!);
        assert.ok(read('math.h').includes('int scale( int factor, int value );'), read('math.h'));
        assert.ok(read('math.cpp').includes('return scale( 2, 3 );'), read('math.cpp'));
        await check(['math.cpp']);
    });
});
