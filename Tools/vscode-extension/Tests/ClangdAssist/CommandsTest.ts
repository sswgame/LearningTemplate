import { test } from 'node:test';
import assert from 'node:assert/strict';
import { cursorAt, kListAssistCommand } from '../../Source/ClangdAssist/Commands';
import { SymbolKind } from '../../Source/ClangdAssist/Host';
import { editSignature } from '../../Source/ClangdAssist/Ui';
import { fakeUi } from './FakeUi';
import { symbol } from './Symbol';

const kListSymbol = [
    symbol('Box', SymbolKind.Class, 1, 8, [
        symbol('Box', SymbolKind.Constructor, 3, 3), symbol('area', SymbolKind.Method, 4, 4), symbol('_width', SymbolKind.Field, 5, 5),
    ]),
    symbol('pick', SymbolKind.Function, 10, 20),
];

/** 그 자리의 전구에 뜨는 명령 id */
const lights = (line: number, text: string, selected = false): string[] => {
    const cursor = cursorAt(kListSymbol, { line, character: 8 }, text, selected);
    return kListAssistCommand.filter(c => c.light?.when(cursor)).map(c => c.id);
};

test('전구는 커서 자리에 맞는 명령만 띄운다', () => {
    const onClass = lights(1, 'struct Box');
    assert.ok(onClass.includes('generateEquality') && onClass.includes('addMissingInitializers') && onClass.includes('generateAccessors'));
    assert.ok(!onClass.includes('mergeIf') && !onClass.includes('changeSignature'));
    const onMethod = lights(4, '    int area() const;');
    assert.ok(onMethod.includes('changeSignature') && onMethod.includes('generateDefinitions') && onMethod.includes('makeDelete'));
    assert.ok(!onMethod.includes('generateEquality'));
    assert.ok(lights(3, '    Box();').includes('sortInitializers'));
    assert.ok(lights(5, '    int _width;').includes('generateAccessors'));
    const inBody = lights(12, '    if (a && b)');
    assert.ok(inBody.includes('mergeIf') && inBody.includes('deMorgan') && inBody.includes('introduceField'));
    assert.ok(!inBody.includes('generateEquality') && !inBody.includes('toIf') && !inBody.includes('introduceTypedef'));
    assert.ok(lights(12, '    return a ? 1 : 2;', true).includes('introduceTypedef'));
    // 선언 생성은 정의 줄에만, 전방 선언은 함수 밖의 포인터 · 참조 줄에만
    assert.ok(lights(10, 'int pick(bool a, bool b)').includes('generateDeclaration') && !onMethod.includes('generateDeclaration'));
    assert.ok(lights(5, '    const Shape* _shape;').includes('addForwardDeclaration'));
    assert.ok(!inBody.includes('addForwardDeclaration') && !lights(5, '    int _width;').includes('addForwardDeclaration'));
    assert.deepEqual(lights(30, '#include "box.h"'), ['moveToFolder']);
});

test('시그니처 창: 인자를 더하고 옮기고 지워도 옛 번호를 지킨다', async () => {
    const current = { returnType: 'int', params: [{ from: 0, type: 'int', name: 'a' }, { from: 1, type: 'bool', name: 'b' }] };
    const ui = fakeUi([
        '반환 형식', 'long',
        '인자 추가', 'float', 'scale', '', '1.0f',
        '1. int a', '아래로',
        '1. bool b', '이름 바꾸기', 'flag',
        '2. int a', '삭제',
        '적용',
    ]);
    const next = await editSignature(ui, current, false);
    assert.deepEqual(next, {
        returnType: 'long',
        params: [{ from: 1, type: 'bool', name: 'flag' }, { type: 'float', name: 'scale', defaultValue: undefined, callValue: '1.0f' }],
    });
    assert.deepEqual(current.params.map(p => p.name), ['a', 'b'], '원본은 바꾸지 않는다');
    assert.equal(await editSignature(fakeUi([undefined]), current, true), undefined);
});
