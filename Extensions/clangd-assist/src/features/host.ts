// 기능 코드와 바깥(VS Code · 테스트의 stdio)의 경계. LSP 원형 그대로 주고받는다.
import { Lines, Position, Range } from '../core/text';
import type { OffsetEdit } from '../core/edits';

export interface Host {
    /** clangd 에 보내는 LSP 요청. 확장 요청 형식: https://clangd.llvm.org/extensions */
    request<T>(method: string, params: unknown): Promise<T>;
    /** 문서를 열고(clangd 에 didOpen) 지금 글을 준다. textDocument/ast 는 열린 문서에만 답한다. */
    open(uri: string): Promise<string>;
    /**
     * 같은 파일의 URI 를 한 가지 꼴로. clangd 와 VS Code 는 Windows 드라이브를 다르게 적고(`file:///C:/…` · `file:///c%3A/…`),
     * clangd 는 열린 문서를 글자 그대로 찾으므로 요청에도 이 꼴을 쓴다.
     */
    canonical(uri: string): string;
    /** clangd 가 참조를 잘라 주는 수(`--limit-references`). 0 은 상한 없음. */
    referenceLimit: number;
}

export interface Location { uri: string; range: Range }
export interface DocumentSymbol { name: string; detail?: string; kind: number; range: Range; selectionRange: Range; children?: DocumentSymbol[] }
export interface AstNode { role: string; kind: string; detail?: string; range?: Range; children?: AstNode[] }

/** https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#symbolKind */
export const SymbolKind = { Namespace: 3, Class: 5, Method: 6, Field: 8, Constructor: 9, Enum: 10, Interface: 11, Function: 12, Struct: 23 } as const;

export const isClassKind = (kind: number): boolean =>
    kind === SymbolKind.Class || kind === SymbolKind.Struct || kind === SymbolKind.Interface;

export const isFunctionKind = (kind: number): boolean =>
    kind === SymbolKind.Method || kind === SymbolKind.Constructor || kind === SymbolKind.Function || kind === 25 /* Operator */;

export interface Unresolved { uri: string; position: Position; reason: string }

export interface FeatureResult {
    /** uri → 겹치지 않는 편집(원문 오프셋) */
    edits: Map<string, { text: string; edits: OffsetEdit[] }>;
    unresolved: Unresolved[];
    /** 아무것도 하지 않은 까닭 */
    message?: string;
}

export const emptyResult = (message?: string): FeatureResult => ({ edits: new Map(), unresolved: [], message });

export interface Document { uri: string; text: string; lines: Lines; symbols: DocumentSymbol[] }

/** 한 기능 실행 동안의 문서 · 심볼 캐시. */
export class Session {
    private readonly documents = new Map<string, Promise<Document>>();

    constructor(readonly host: Host) {}

    document(uri: string): Promise<Document> {
        const key = this.host.canonical(uri);
        let found = this.documents.get(key);
        if (!found) {
            found = (async () => {
                const text = await this.host.open(key);
                const symbols = await this.host.request<DocumentSymbol[] | null>('textDocument/documentSymbol', { textDocument: { uri: key } });
                return { uri: key, text, lines: new Lines(text), symbols: symbols ?? [] };
            })();
            this.documents.set(key, found);
        }
        return found;
    }

    async locations(method: string, uri: string, position: Position, extra: object = {}): Promise<Location[]> {
        const result = await this.host.request<Location | Location[] | null>(method, { textDocument: { uri }, position, ...extra });
        return result ? ([] as Location[]).concat(result) : [];
    }
}

/** 바깥에서 안으로, 조건에 맞는 심볼과 그 조상. */
export function symbolPath(symbols: DocumentSymbol[], test: (s: DocumentSymbol) => boolean): DocumentSymbol[] | undefined {
    for (const symbol of symbols) {
        const inner = symbolPath(symbol.children ?? [], test);
        if (inner) return [symbol, ...inner];
        if (test(symbol)) return [symbol];
    }
    return undefined;
}

export function contains(range: Range, p: Position): boolean {
    const after = p.line > range.start.line || (p.line === range.start.line && p.character >= range.start.character);
    const before = p.line < range.end.line || (p.line === range.end.line && p.character <= range.end.character);
    return after && before;
}
