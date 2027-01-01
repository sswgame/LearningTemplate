import { findClose, maskCode, Position } from '../Common/CppText';
import { findNode } from './Ast';
import { AstNode, Document, DocumentSymbol, isClassType, Session, SymbolKind, symbolsAt } from './Host';
import { simpleName } from './Text/InitializerList';

export interface Member {
    name: string;
    /** documentSymbol 의 형식 글(`const Other &`) */
    type: string;
    typeCategory: string;
    hasDefault: boolean;
    isBitField: boolean;
    /** 선언에 적힌 형식 글(한 줄에 선언자 여럿이면 앞 선언자가 섞인다) */
    writtenType: string;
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
    hasAnonymousUnion: boolean;
}

export async function classAt(session: Session, uri: string, position: Position): Promise<ClassModel | undefined> {
    let document = await session.document(uri);
    const found = symbolsAt(document.symbols, position).reverse();
    let symbol = found.find(s => isClassType(s.kind));
    if (!symbol) {
        // 클래스 밖 정의(`Foo::Foo`) — 선언이 있는 클래스로 간다
        const method = found.find(s => s.name.includes('::'));
        if (!method) return undefined;
        const [target] = await session.locations('textDocument/declaration', document.uri, method.selectionRange.start);
        if (!target) return undefined;
        document = await session.document(target.uri);
        symbol = symbolsAt(document.symbols, target.range.start).reverse().find(s => isClassType(s.kind));
        if (!symbol) return undefined;
    }
    return buildClass(session, document, symbol);
}

async function buildClass(session: Session, document: Document, symbol: DocumentSymbol): Promise<ClassModel | undefined> {
    const root = await session.host.request<AstNode | null>('textDocument/ast', { textDocument: { uri: document.uri }, range: symbol.range });
    const record = findNode(root, n => n.kind === 'CXXRecord' || n.kind === 'ClassTemplateSpecialization');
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
            typeCategory: node.children?.find(c => c.role === 'type')?.kind ?? '',
            hasDefault: hasDefaultInitializer(document.text, document.lines.offsetAt(field.selectionRange.end)),
            isBitField: /^\s*:(?!:)/.test(maskCode(document.text).slice(document.lines.offsetAt(field.selectionRange.end))),
            writtenType: document.text.slice(document.lines.offsetAt(field.range.start), document.lines.offsetAt(field.selectionRange.start))
                .replace(/\bmutable\b/, ''),
            symbol: field,
        });
    }
    const constructors = symbols.filter(s => s.kind === SymbolKind.Constructor && simpleName(s.name) === name);
    const hasAnonymousUnion = (record.children ?? []).some(c => c.kind === 'Field' && c.detail?.includes('(anonymous union'));
    return { document, symbol, name, bases, members, constructors, hasAnonymousUnion };
}

/** 멤버 이름의 줄기(`m_` · `_` 머리꼬리를 뗀 것). 인자 짝 맞추기와 getter · setter 이름이 쓴다. */
export const memberStem = (name: string): string => name.replace(/^(?:m_|_)+|_+$/g, '');

/** 클래스 안에 선언한 형식의 이름들. 클래스 밖에서는 한정해야 한다 */
export const nestedTypeNames = (symbol: DocumentSymbol | undefined): Set<string> =>
    new Set((symbol?.children ?? []).filter(s => isClassType(s.kind) || s.kind === SymbolKind.Enum).map(s => s.name));

/**
 * 멤버 이름 뒤, 그 선언자가 끝나기(`;` · `,`) 전에 `= 값` 이나 `{ 값 }` 이 있는가.
 * 배열 크기 · 비트 필드 폭 · 함수 포인터의 인자 목록(`(*_cb)( int ) = nullptr`)은 건너뛴다.
 */
export function hasDefaultInitializer(text: string, afterName: number): boolean {
    const masked = maskCode(text);
    for (let i = afterName; i < masked.length; i++) {
        const c = masked[i];
        if (c === '(' || c === '[') i = Math.max(i, findClose(masked, i));
        else if (c === '=' || c === '{') return true;
        else if (c === ';' || c === ',') return false;
    }
    return false;
}
