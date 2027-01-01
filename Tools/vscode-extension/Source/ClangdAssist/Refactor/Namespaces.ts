// 문서에 열린 namespace 블록.
import { Conditionals } from '../Text/Blocks';
import { maskCode, skipSpace } from '../../Common/CppText';
import { Document, DocumentSymbol, SymbolKind } from '../Host';

export interface NamespaceBlock {
    /** 바깥에서 안으로 이름들 */
    path: string[];
    symbol: DocumentSymbol;
    /** 여는 · 닫는 중괄호의 오프셋 */
    open: number;
    close: number;
    /** `#if` 안에서 열리거나 닫힌다 */
    conditional: boolean;
}

/**
 * clangd 는 `namespace a::b {` 를 `a` 안의 `b` 로 주고 둘의 닫는 중괄호가 같다.
 * 이름 바로 뒤가 여는 중괄호인 것만 그 namespace 의 블록이다(`a` 는 블록이 없다).
 */
export function namespaceBlocks(document: Document): NamespaceBlock[] {
    const masked = maskCode(document.text);
    const conditionals = new Conditionals(document.text);
    const blocks: NamespaceBlock[] = [];
    const visit = (symbols: DocumentSymbol[], outer: string[]): void => {
        for (const symbol of symbols) {
            if (symbol.kind !== SymbolKind.Namespace) continue;
            const path = [...outer, symbol.name];
            const open = skipSpace(masked, document.lines.offsetAt(symbol.selectionRange.end));
            const close = document.lines.offsetAt(symbol.range.end) - 1;
            if (masked[open] === '{' && masked[close] === '}') {
                blocks.push({ path, symbol, open, close, conditional: conditionals.at(open) !== undefined || conditionals.at(close) !== undefined });
            }
            visit(symbol.children ?? [], path);
        }
    };
    visit(document.symbols, []);
    return blocks;
}

const isPrefix = (path: string[], of: string[]): boolean => path.length <= of.length && path.every((name, i) => name === of[i]);

/** wanted 를 가장 깊이 담는 블록. 같은 깊이면 `#if` 밖의 것, 그중 마지막. */
export function deepestBlock(document: Document, wanted: string[]): NamespaceBlock | undefined {
    const found = namespaceBlocks(document).filter(b => isPrefix(b.path, wanted));
    const depth = Math.max(0, ...found.map(b => b.path.length));
    const deepest = found.filter(b => b.path.length === depth).reverse();
    return deepest.find(b => !b.conditional) ?? deepest[0];
}

export const isInlineNamespace = (document: Document, symbol: DocumentSymbol): boolean => symbol.kind === SymbolKind.Namespace
    && /\binline\s+(?:namespace\s+)?$/.test(maskCode(document.text).slice(0, document.lines.offsetAt(symbol.selectionRange.start)));
