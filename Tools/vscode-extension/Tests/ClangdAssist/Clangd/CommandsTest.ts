// 명령 표의 명령을 실제 clangd 로 돌린다: 묻는 창(Ui) → 기능 → 편집까지.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { fakeUi } from '../FakeUi';
import { at, invoke, options, withProject, write } from './ClangdProject';

test('명령 표: 가상 함수 재정의는 고른 것만 넣고, 닫으면 아무것도 하지 않는다', options, async () => {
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

test('명령 표: 시그니처 변경은 창에서 고른 대로 선언 · 정의 · 호출을 고친다', options, async () => {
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
