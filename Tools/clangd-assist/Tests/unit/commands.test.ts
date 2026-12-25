import { test } from 'node:test';
import assert from 'node:assert/strict';
import { commandId, COMMANDS, cursorAt, GROUPS } from '../../src/commands';
import { DocumentSymbol, SymbolKind } from '../../src/features/host';
import { renderCommandTables, renderManifest, renderReadme } from '../../src/manifest';
import { editSignature } from '../../src/ui';
import { fakeUi } from '../fakeUi';

const symbol = (name: string, kind: number, from: number, to: number, children: DocumentSymbol[] = []): DocumentSymbol => ({
    name, kind, children,
    range: { start: { line: from, character: 0 }, end: { line: to, character: 80 } },
    selectionRange: { start: { line: from, character: 7 }, end: { line: from, character: 7 + name.length } },
});

const SYMBOLS = [
    symbol('Box', SymbolKind.Class, 1, 8, [
        symbol('Box', SymbolKind.Constructor, 3, 3), symbol('area', SymbolKind.Method, 4, 4), symbol('_width', SymbolKind.Field, 5, 5),
    ]),
    symbol('pick', SymbolKind.Function, 10, 20),
];

/** 그 자리의 전구에 뜨는 명령 id */
const lights = (line: number, text: string, selected = false): string[] => {
    const cursor = cursorAt(SYMBOLS, { line, character: 8 }, text, selected);
    return COMMANDS.filter(c => c.light?.when(cursor)).map(c => c.id);
};

test('명령 표: 이름이 겹치지 않고 README 칸이 차 있다', () => {
    assert.equal(new Set(COMMANDS.map(c => c.id)).size, COMMANDS.length);
    assert.equal(new Set(COMMANDS.map(c => c.title)).size, COMMANDS.length);
    for (const command of COMMANDS) {
        assert.match(command.id, /^[a-z][A-Za-z]+$/);
        assert.ok(command.title && command.place && command.does, command.id);
        assert.ok(GROUPS.includes(command.group), command.id);
    }
    const keys = COMMANDS.flatMap(c => (c.key ? [c.key] : []));
    assert.equal(new Set(keys).size, keys.length, '단축키가 겹칩니다');
});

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
    assert.deepEqual(lights(30, '#include "box.h"'), ['moveToFolder']);
});

test('매니페스트: 명령 · 단축키는 표에서 나오고 다른 칸은 그대로다', () => {
    const before = { name: 'x', contributes: { commands: [{ command: 'old' }], configuration: { title: 't' } } };
    const { contributes } = renderManifest(before, COMMANDS) as { contributes: { commands: { command: string; title: string }[]; keybindings: { command: string; key: string; when: string }[]; configuration: unknown } };
    assert.deepEqual(contributes.commands.map(c => c.command), COMMANDS.map(commandId));
    assert.deepEqual(contributes.configuration, { title: 't' });
    assert.deepEqual(contributes.keybindings.map(k => k.command), COMMANDS.filter(c => c.key).map(commandId));
    assert.ok(contributes.keybindings.every(k => /editorLangId/.test(k.when)));
});

test('README: 표 구간만 바꾸고 같은 설명의 이웃 명령은 한 줄로 묶는다', () => {
    const tables = renderCommandTables(COMMANDS);
    for (const command of COMMANDS) assert.ok(tables.includes(command.title), command.title);
    assert.match(tables, /\| = default 로 바꾸기 \/ = delete 로 바꾸기 \/ 순수 가상\(= 0\)으로 바꾸기 \|/);
    const readme = 'head\n<!-- 명령 표: src/commands.ts 에서 만든다(npm run compile) -->\nold\n<!-- 명령 표 끝 -->\ntail\n';
    const out = renderReadme(readme, COMMANDS);
    assert.ok(out.startsWith('head\n') && out.endsWith('<!-- 명령 표 끝 -->\ntail\n') && !out.includes('old'));
    assert.equal(renderReadme(out, COMMANDS), out);
    assert.throws(() => renderReadme('표 구간 없음', COMMANDS));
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
