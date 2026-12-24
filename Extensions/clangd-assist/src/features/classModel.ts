import { findClose, maskCode, Position, skipSpace } from '../core/text';
import { simpleName } from '../core/initializerList';
import { AstNode, contains, Document, DocumentSymbol, isClassKind, Session, SymbolKind, symbolPath } from './host';

export interface Member {
    name: string;
    /** documentSymbol 의 형식 글(`const Other &`) */
    type: string;
    typeKind: string;
    hasDefault: boolean;
    symbol: DocumentSymbol;
}

export interface ClassModel {
    document: Document;
    symbol: DocumentSymbol;
    name: string;
    bases: string[];
    /** 비정적 멤버(선언 순서). 익명 union 의 것은 뺀다 — 하나만 초기화할 수 있어 사람이 고른다 */
    members: Member[];
    constructors: DocumentSymbol[];
}

export async function classAt(session: Session, uri: string, position: Position): Promise<ClassModel | undefined> {
    let document = await session.document(uri);
    const found = symbolPath(document.symbols, s => contains(s.range, position))?.reverse() ?? [];
    let symbol = found.find(s => isClassKind(s.kind));
    if (!symbol) {
        // 클래스 밖 정의(`Foo::Foo`) — 선언이 있는 클래스로 간다
        const method = found.find(s => s.name.includes('::'));
        if (!method) return undefined;
        const [target] = await session.locations('textDocument/declaration', document.uri, method.selectionRange.start);
        if (!target) return undefined;
        document = await session.document(target.uri);
        symbol = symbolPath(document.symbols, s => contains(s.range, target.range.start))?.reverse().find(s => isClassKind(s.kind));
        if (!symbol) return undefined;
    }
    return buildClass(session, document, symbol);
}

async function buildClass(session: Session, document: Document, symbol: DocumentSymbol): Promise<ClassModel | undefined> {
    const root = await session.host.request<AstNode | null>('textDocument/ast', { textDocument: { uri: document.uri }, range: symbol.range });
    const record = findRecord(root);
    if (!record) return undefined;
    const name = simpleName(symbol.name);
    const symbols = symbol.children ?? [];
    const textOf = (node: AstNode): string =>
        document.text.slice(document.lines.offsetAt(node.range!.start), document.lines.offsetAt(node.range!.end));
    const bases = (record.children ?? []).filter(c => c.role === 'base' && c.children?.[0]?.range)
        .map(c => simpleName(textOf(c.children![0])));
    const members: Member[] = [];
    for (const node of record.children ?? []) {
        if (node.kind !== 'Field' || !node.detail || node.detail.includes('(anonymous')) continue;
        const field = symbols.find(s => s.kind === SymbolKind.Field && s.name === node.detail);
        if (!field) continue;
        members.push({
            name: field.name,
            type: field.detail ?? '',
            typeKind: node.children?.find(c => c.role === 'type')?.kind ?? '',
            hasDefault: hasDefaultInitializer(document.text, document.lines.offsetAt(field.selectionRange.end)),
            symbol: field,
        });
    }
    const constructors = symbols.filter(s => s.kind === SymbolKind.Constructor && simpleName(s.name) === name);
    return { document, symbol, name, bases, members, constructors };
}

function findRecord(node: AstNode | null | undefined): AstNode | undefined {
    if (!node) return undefined;
    if (node.kind === 'CXXRecord' || node.kind === 'ClassTemplateSpecialization') return node;
    for (const child of node.children ?? []) {
        const found = findRecord(child);
        if (found) return found;
    }
    return undefined;
}

/** 멤버 이름 뒤에 `= 값` 이나 `{ 값 }` 이 있는가. 배열 크기와 비트 필드 폭은 건너뛴다. */
export function hasDefaultInitializer(text: string, afterName: number): boolean {
    const masked = maskCode(text);
    let i = skipSpace(masked, afterName);
    while (masked[i] === '[') i = skipSpace(masked, findClose(masked, i) + 1);
    if (masked[i] === ':') {
        i++;
        while (i < masked.length && !'={;,'.includes(masked[i])) i = masked[i] === '(' ? findClose(masked, i) + 1 : i + 1;
    }
    return masked[i] === '=' || masked[i] === '{';
}
