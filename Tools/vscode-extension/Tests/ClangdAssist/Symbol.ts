import type { DocumentSymbol } from '../../Source/ClangdAssist/Host';

/** 줄 from ~ to 를 차지하고 이름이 from 줄 7 칸에서 시작하는 문서 심볼 */
export const symbol = (name: string, symbolType: number, from: number, to: number, children: DocumentSymbol[] = []): DocumentSymbol => ({
    name, kind: symbolType, children,
    range: { start: { line: from, character: 0 }, end: { line: to, character: 80 } },
    selectionRange: { start: { line: from, character: 7 }, end: { line: from, character: 7 + name.length } },
});
