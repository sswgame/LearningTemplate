// 클래스 밖 정의를 선언 순서로 정렬한다. 사이에 다른 코드가 없는 구간 안에서만 자리를 바꾼다.
import { maskCode, Position } from '../../Common/CppText';
import { withLeadingComments } from '../Ast';
import { Edits } from './Inline';
import { Document, DocumentSymbol, emptyResult, FeatureResult, Host, isFunctionType, Session, SymbolKind } from '../Host';

interface Block { start: number; end: number; symbol: DocumentSymbol; declaration: { uri: string; offset: number } | undefined }

export async function sortDefinitions(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const session = new Session(host);
    let document = await session.document(uri);
    if (/\.(h|hh|hpp|hxx)$/i.test(document.uri)) {
        const paired = await host.request<string | null>('textDocument/switchSourceHeader', { uri: document.uri });
        if (paired) document = await session.document(paired);
    }
    const edits = new Edits();
    for (const list of siblingLists(document.symbols)) {
        const blocks: Block[] = [];
        for (const symbol of list) {
            const start = withLeadingComments(document.text, document.lines.offsetAt(symbol.range.start));
            let end = document.lines.offsetAt(symbol.range.end);
            // 같은 줄의 뒤 주석은 함께 옮긴다
            end += /^;?[ \t]*\/\/[^\r\n]*/.exec(document.text.slice(end))?.[0].length ?? 0;
            let declaration: Block['declaration'];
            if (isFunctionType(symbol.kind) && symbol.name.includes('::')) {
                const [found] = await session.locations('textDocument/declaration', document.uri, symbol.selectionRange.start);
                if (found) {
                    const owner = await session.document(found.uri);
                    const offset = owner.lines.offsetAt(found.range.start);
                    const self = owner.uri === document.uri && offset >= start && offset < end;
                    if (!self) declaration = { uri: owner.uri, offset };
                }
            }
            blocks.push({ start, end, symbol, declaration });
        }
        sortRuns(document, blocks, edits);
    }
    const result = edits.finish();
    if (result.edits.size === 0 && result.unresolved.length === 0) result.message = '정의가 이미 선언 순서입니다';
    return result;
}

/** 파일과 namespace 마다의 자식 목록 */
function* siblingLists(symbols: DocumentSymbol[]): Generator<DocumentSymbol[]> {
    yield symbols;
    for (const symbol of symbols) {
        if (symbol.kind === SymbolKind.Namespace) yield* siblingLists(symbol.children ?? []);
    }
}

/** 선언이 같은 파일에 있는 정의가 이어진 구간마다 선언 위치 순으로 다시 놓는다. */
function sortRuns(document: Document, blocks: Block[], edits: Edits): void {
    const masked = maskCode(document.text);
    const runs: Block[][] = [];
    let run: Block[] = [];
    let previous: Block | undefined;
    for (const block of blocks) {
        const gap = previous ? masked.slice(previous.end, block.start) : '';
        const joined = block.declaration && previous?.declaration?.uri === block.declaration.uri && /^[\s;]*$/.test(gap);
        if (!joined && run.length) {
            runs.push(run);
            run = [];
        }
        if (block.declaration) run.push(block);
        previous = block;
    }
    if (run.length) runs.push(run);
    const byFile = new Map<string, number>();
    for (const current of runs) byFile.set(current[0].declaration!.uri, (byFile.get(current[0].declaration!.uri) ?? 0) + 1);
    for (const current of runs) {
        const sorted = [...current].sort((a, b) => a.declaration!.offset - b.declaration!.offset);
        const changed = sorted.some((b, i) => b !== current[i]);
        // 반환 형식을 추론하는 함수는 쓰는 곳보다 앞에 정의가 있어야 한다
        const deduced = changed && current.find(b => /^\s*(template\s*<[^>]*>\s*)?(inline\s+)?(decltype\s*\(\s*)?auto\b(?![^{;]*->)/.test(
            masked.slice(document.lines.offsetAt(b.symbol.range.start), b.end)));
        if (deduced) {
            edits.report(document, deduced.start, '반환 형식을 추론(auto)하는 정의가 있는 구간은 옮기지 않았습니다');
            continue;
        }
        if (!changed) continue;
        current.forEach((block, i) => edits.replace(document, block.start, block.end, document.text.slice(sorted[i].start, sorted[i].end)));
        if (byFile.get(current[0].declaration!.uri)! > 1) {
            edits.report(document, current[0].start, '정의 사이에 다른 코드(도우미 · 매크로 · #if)가 있어 그 앞뒤를 따로 정렬했습니다');
        }
    }
}
