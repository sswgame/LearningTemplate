// 커서의 심볼을 이 파일에서 쓰는 곳(읽기 · 쓰기 구분).
import type { Mark } from '../core/pins';
import type { Position, Range } from '../core/text';
import type { Host } from './host';

/** 출처: https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#documentHighlightKind — Text 1 · Read 2 · Write 3 */
const WRITE = 3;

export async function marksAt(host: Host, uri: string, position: Position): Promise<Mark[]> {
    const document = host.canonical(uri);
    // clangd 는 열린 문서에만 답한다
    await host.open(document);
    const found = await host.request<{ range: Range; kind?: number }[] | null>('textDocument/documentHighlight', { textDocument: { uri: document }, position });
    return (found ?? []).map(highlight => ({ range: highlight.range, write: highlight.kind === WRITE }));
}
