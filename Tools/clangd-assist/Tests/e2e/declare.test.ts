// 정의에서 선언 만들기 · 전방 선언 추가 · #include 추가를 실제 clangd 로.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { addForwardDeclaration, addInclude, generateDeclaration } from '../../src/features/declare';
import { fakeUi } from '../fakeUi';
import { at, invoke, options, withProject, write } from '../project';

test('선언 생성: 클래스 밖 정의는 클래스에, 자유 함수는 짝 헤더의 namespace 에', { ...options, timeout: 600000 }, async () => {
    const header = `#pragma once
namespace gauge
{
    struct Meter
    {
        enum class Unit { Raw, Scaled };
        int read() const;
        int _value{ 0 };
    };
}
`;
    const source = `#include "meter.h"

namespace gauge
{
    int Meter::read() const { return _value; }

    Meter::Unit Meter::unit( int scale ) const noexcept
    {
        return scale > 1 ? Unit::Scaled : Unit::Raw;
    }

    int average( const Meter& a, const Meter& b )
    {
        return ( a._value + b._value ) / 2;
    }
}

static int local() { return 1; }
`;
    const files = { 'meter.cpp': source, 'meter.h': header };
    await withProject(files, async ({ host, uri, read }) => {
        write(await generateDeclaration(host, uri('meter.cpp'), at(source, 'scale > 1'), '    '));
        assert.ok(read('meter.h').includes('        int _value{ 0 };\n        Unit unit( int scale ) const noexcept;\n    };'), read('meter.h'));
    });
    await withProject(files, async ({ host, uri, read }) => {
        write(await generateDeclaration(host, uri('meter.cpp'), at(source, 'average'), '    '));
        assert.ok(read('meter.h').includes('    };\n\n    int average( const Meter& a, const Meter& b );\n}\n'), read('meter.h'));
    });
    await withProject(files, async ({ host, uri }) => {
        const declared = await generateDeclaration(host, uri('meter.cpp'), at(source, 'read() const {'), '    ');
        assert.match(declared.message ?? '', /이미 선언이 있습니다/);
        const internal = await generateDeclaration(host, uri('meter.cpp'), at(source, 'local'), '    ');
        assert.match(internal.message ?? '', /static/);
        assert.equal(declared.edits.size + internal.edits.size, 0);
    });
    // 두 선언을 모두 넣은 헤더로 정의가 컴파일된다
    const complete = header.replace('        int _value{ 0 };\n', '        int _value{ 0 };\n        Unit unit( int scale ) const noexcept;\n')
        .replace('    };\n}', '    };\n\n    int average( const Meter& a, const Meter& b );\n}');
    await withProject({ 'meter.cpp': source, 'meter.h': complete }, async ({ check }) => check(['meter.cpp']));
});

test('전방 선언: 열린 namespace 의 묶음에 이름 순으로, 없으면 include 뒤에', { ...options, timeout: 600000 }, async () => {
    const shape = `#pragma once
namespace geo
{
    struct Shape
    {
        int _id{ 0 };
    };
    enum class Kind : unsigned char { Round };
    enum Loose { First };
    template <typename T> struct Box { T _value; };
}
`;
    const view = `#pragma once
#include "shape.h"
namespace geo
{
    class Brush;

    struct View
    {
        const Shape* _shape{ nullptr };
        Kind _kind{};
        Loose _loose{};
        Box<int>* _box{ nullptr };
    };
}
`;
    const tool = `#pragma once
#include "shape.h"
struct Tool
{
    const geo::Shape* _shape{ nullptr };
};
`;
    const files = { 'use.cpp': '#include "view.h"\n#include "tool.h"\n', 'shape.h': shape, 'view.h': view, 'tool.h': tool };
    await withProject(files, async ({ host, uri, read, check }) => {
        const result = write(await addForwardDeclaration(host, uri('view.h'), at(view, 'Shape* _shape'), '    '));
        assert.ok(read('view.h').includes('{\n    class Brush;\n    struct Shape;\n\n    struct View'), read('view.h'));
        assert.equal(result.unresolved.length, 1, '직접 include 한 줄을 알린다');
        assert.equal(result.unresolved[0].position.line, 1);
        write(await addForwardDeclaration(host, uri('tool.h'), at(tool, 'Shape* _shape'), '    '));
        assert.ok(read('tool.h').includes('#include "shape.h"\n\nnamespace geo\n{\n    struct Shape;\n}\n\nstruct Tool'), read('tool.h'));
        await check(['use.cpp']);
    });
    await withProject(files, async ({ host, uri, read }) => {
        write(await addForwardDeclaration(host, uri('view.h'), at(view, 'Kind _kind'), '    '));
        assert.ok(read('view.h').includes('    class Brush;\n    enum class Kind : unsigned char;\n\n    struct View'), read('view.h'));
    });
    await withProject(files, async ({ host, uri }) => {
        const refused = async (needle: string): Promise<string> => {
            const result = await addForwardDeclaration(host, uri('view.h'), at(view, needle), '    ');
            assert.equal(result.edits.size, 0, needle);
            return result.message ?? '';
        };
        assert.match(await refused('Box<int>'), /템플릿/);
        assert.match(await refused('Loose _loose'), /바탕 형식/);
        assert.match(await refused('Brush;'), /이미 선언돼/);
        assert.match(await refused('View'), /이미 선언돼/);
    });
});

test('#include 추가: 간접으로만 보이는 이름의 헤더를 clangd 가 정한 경로로 넣는다', options, async () => {
    const main = '#include "b.h"\n\nint read( const Alpha& alpha, const Beta& beta ) { return alpha._value + beta._alpha._value; }\n';
    const files = {
        'main.cpp': main,
        'a.h': '#pragma once\nstruct Alpha { int _value{ 0 }; };\n',
        'b.h': '#pragma once\n#include "a.h"\nstruct Beta { Alpha _alpha; };\n',
    };
    await withProject(files, async ({ host, uri, read, check }) => {
        const direct = await addInclude(host, uri('main.cpp'), at(main, 'Beta&'), async () => undefined);
        assert.equal(direct?.edits.size, 0);
        assert.match(direct?.message ?? '', /이미 포함/);
        const ui = fakeUi([]);
        write((await invoke('addInclude', host, uri('main.cpp'), at(main, 'Alpha&', 2), ui))!);
        assert.deepEqual(ui.asked, [], '후보가 하나면 묻지 않는다');
        assert.ok(read('main.cpp').startsWith('#include "a.h"\n#include "b.h"\n') || read('main.cpp').startsWith('#include "b.h"\n#include "a.h"\n'), read('main.cpp'));
        await check(['main.cpp']);
    });
});
