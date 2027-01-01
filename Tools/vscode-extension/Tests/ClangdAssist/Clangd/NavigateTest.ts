// 이동 명령과 사용처 강조를 실제 clangd 로: 짝 선언 · 정의, 관련 위치, 읽기 · 쓰기 구분, 명령 표의 고정 · 해제.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Position } from '../../../Source/Common/CppText';
import { FeatureResult } from '../../../Source/ClangdAssist/Host';
import { goToCounterpart, marksAt, relatedPlaces } from '../../../Source/ClangdAssist/Navigate';
import { fakeUi } from '../FakeUi';
import { at, invoke, kTestParams, withProject } from './ClangdProject';

const shape = `#pragma once
namespace geo
{
    struct Shape
    {
        virtual ~Shape() = default;
        virtual int area( int scale ) const;
        int _id{ 0 };
    };
}
`;
const circle = `#pragma once
#include "shape.h"
namespace geo
{
    struct Circle : Shape
    {
        int area( int scale ) const override;
        int _radius{ 1 };
    };
}
`;
const source = `#include "circle.h"

namespace geo
{
    int Shape::area( int scale ) const { return scale; }
    int Circle::area( int scale ) const
    {
        return _radius * scale;
    }
}

static int total( geo::Shape& shape )
{
    return shape.area( 1 );
}
`;
const kFiles = { 'circle.cpp': source, 'shape.h': shape, 'circle.h': circle };

/** 이동 결과가 가리키는 `파일:줄`(0 부터) */
const target = (result: FeatureResult | undefined): string =>
    `${result?.reveal?.uri.split('/').pop()}:${result?.reveal?.range?.start.line ?? '-'}`;
const lineOf = (text: string, needle: string): number => at(text, needle).line;

test('짝 선언 · 정의: 함수 몸통 안에서 선언으로, 선언에서 정의로, 짝이 없으면 짝 파일로', kTestParams, async () => {
    await withProject(kFiles, async ({ host, uri }) => {
        const go = (file: string, position: Position): Promise<string> => goToCounterpart(host, uri(file), position).then(target);
        assert.equal(await go('circle.cpp', at(source, '_radius * scale')), `circle.h:${lineOf(circle, 'int area')}`);
        assert.equal(await go('circle.h', at(circle, 'int area', 4)), `circle.cpp:${lineOf(source, 'int Circle::area')}`);
        assert.equal(await go('circle.cpp', at(source, 'return shape.area')), 'circle.h:-', '선언이 없는 함수는 짝 파일');
        assert.equal(await go('circle.h', at(circle, '_radius')), 'circle.cpp:-', '함수 밖은 짝 파일');
    });
});

test('관련 위치: 선언 · 기반 함수 · 재정의 · 기반 형식 · 파생 형식 · include 를 한 목록으로', kTestParams, async () => {
    await withProject(kFiles, async ({ host, uri }) => {
        const labels = async (file: string, position: Position): Promise<string[]> =>
            (await relatedPlaces(host, uri(file), position)).map(p => `${p.label} → ${p.description.split('/').pop()}`);

        // 정의의 몸통 안(이름 위가 아님): 감싸는 함수를 기준으로
        const inBody = await labels('circle.cpp', at(source, 'return _radius'));
        assert.ok(inBody.includes(`선언 → circle.h:${lineOf(circle, 'int area') + 1}`), inBody.join('\n'));
        // 기반 함수는 정의가 보이면 정의로 간다
        assert.ok(inBody.includes(`기반 함수 → circle.cpp:${lineOf(source, 'int Shape::area') + 1}`), inBody.join('\n'));
        assert.ok(inBody.includes('기반 형식 geo::Shape → shape.h:4'), inBody.join('\n'));
        assert.ok(inBody.includes('#include "circle.h" → circle.h'), inBody.join('\n'));

        const onBase = await labels('shape.h', at(shape, 'area( int scale )'));
        assert.ok(onBase.includes(`정의 → circle.cpp:${lineOf(source, 'int Shape::area') + 1}`), onBase.join('\n'));
        assert.ok(onBase.includes(`재정의 → circle.cpp:${lineOf(source, 'int Circle::area') + 1}`), onBase.join('\n'));

        const onClass = await labels('shape.h', at(shape, 'Shape'));
        assert.ok(onClass.includes('파생 형식 geo::Circle → circle.h:5'), onClass.join('\n'));
        assert.ok(!onClass.some(l => l.startsWith('선언') || l.startsWith('정의')), '제자리는 목록에 넣지 않는다');

        const picked = await invoke('goToRelated', host, uri('circle.cpp'), at(source, 'return _radius'), fakeUi(['기반 함수']));
        assert.equal(target(picked), `circle.cpp:${lineOf(source, 'int Shape::area')}`);
    });
});

test('사용처 강조: 쓰는 곳과 읽는 곳을 나누고, 같은 심볼 위에서 다시 부르면 풀린다', kTestParams, async () => {
    const source = `int total( int count )
{
    int sum = 0;
    sum = count;
    sum += 2;
    return sum + count;
}
`;
    await withProject({ 'sum.cpp': source }, async ({ host, uri }) => {
        const marks = await marksAt(host, uri('sum.cpp'), at(source, 'sum = 0'));
        assert.deepEqual(marks.map(m => `${m.range.start.line}${m.write ? 'w' : 'r'}`), ['2r', '3w', '4w', '5r']);
        assert.deepEqual(await marksAt(host, uri('sum.cpp'), at(source, '2;')), []);

        const ui = fakeUi([]);
        const board = ui.pins(uri('sum.cpp'));
        assert.equal(await invoke('pinHighlight', host, uri('sum.cpp'), at(source, 'sum = 0'), ui), undefined);
        assert.equal(await invoke('pinHighlight', host, uri('sum.cpp'), at(source, 'count )'), ui), undefined);
        assert.deepEqual(board.all.map(p => [p.color, p.marks.length]), [[0, 4], [1, 3]]);
        // 고정한 심볼의 다른 사용처에서 부르면 그 고정만 풀린다
        await invoke('pinHighlight', host, uri('sum.cpp'), at(source, 'sum + count'), ui);
        assert.deepEqual(board.all.map(p => p.color), [1]);
        const nothing = await invoke('pinHighlight', host, uri('sum.cpp'), at(source, '2;'), ui);
        assert.match(nothing?.message ?? '', /강조할 심볼이 없습니다/);
        await invoke('clearHighlights', host, uri('sum.cpp'), at(source, 'return'), ui);
        assert.equal(board.all.length, 0);
    });
});
