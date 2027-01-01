import { test } from 'node:test';
import assert from 'node:assert/strict';
import { DocumentSymbol, SymbolKind } from '../../Source/ClangdAssist/Host';
import { containingDeclaration, neighborMember } from '../../Source/ClangdAssist/Navigate';

const symbol = (name: string, symbolType: number, from: number, to: number, children: DocumentSymbol[] = []): DocumentSymbol => ({
    name, kind: symbolType, children,
    range: { start: { line: from, character: 0 }, end: { line: to, character: 80 } },
    selectionRange: { start: { line: from, character: 8 }, end: { line: from, character: 8 + name.length } },
});

// namespace geo { struct Box { Box(); int area(); int _width; enum Type {}; }; int pick() {...} }
const SYMBOLS = [
    symbol('geo', SymbolKind.Namespace, 0, 30, [
        symbol('Box', SymbolKind.Struct, 2, 10, [
            symbol('Box', SymbolKind.Constructor, 4, 4), symbol('area', SymbolKind.Method, 5, 5), symbol('_width', SymbolKind.Field, 6, 6),
            symbol('Type', SymbolKind.Enum, 7, 8),
        ]),
        symbol('pick', SymbolKind.Function, 12, 20),
    ]),
];
const at = (line: number, character = 20): { line: number; character: number } => ({ line, character });

test('이웃 멤버: 함수 · 형식만 서고 필드 · namespace 는 건너뛴다', () => {
    const next = (line: number, character?: number): number | undefined => neighborMember(SYMBOLS, at(line, character), 1)?.line;
    const previous = (line: number, character?: number): number | undefined => neighborMember(SYMBOLS, at(line, character), -1)?.line;
    assert.deepEqual([next(0), next(2), next(4), next(5), next(8), next(15)], [2, 4, 5, 7, 12, undefined]);
    assert.deepEqual([previous(15), previous(12), previous(7), previous(6), previous(2, 9), previous(1)], [12, 12, 7, 5, undefined, undefined]);
    // 이름 위에서는 제자리에 머물지 않는다
    assert.equal(previous(5, 9), 4);
    assert.equal(next(5, 9), 7);
});

test('감싸는 선언: 안쪽부터, 이름 위에서는 한 겹 바깥', () => {
    const containing = (line: number, character?: number): number | undefined => containingDeclaration(SYMBOLS, at(line, character))?.line;
    assert.equal(containing(15), 12);
    assert.equal(containing(12, 9), 0);
    assert.equal(containing(6), 6, '필드 줄에서는 필드 이름으로');
    assert.equal(containing(6, 9), 2);
    assert.equal(containing(0, 9), undefined);
    assert.equal(containing(40), undefined);
});
