// 기능 코드와 바깥(VS Code · 테스트의 stdio)의 경계. LSP 원형 그대로 주고받는다.
import { Lines, Position, Range } from '../Common/CppText';
import { composeEdits, NestedEdit, OffsetEdit } from './Text/Edits';
import { findReturnType, FunctionText, readFunction } from './Text/Signature';

export interface Host {
    /** clangd 에 보내는 LSP 요청. 확장 요청 형식: https://clangd.llvm.org/extensions */
    request<T>(method: string, params: unknown): Promise<T>;
    /** 문서를 열고(clangd 에 didOpen) 지금 글을 준다. textDocument/ast 는 열린 문서에만 답한다. */
    open(uri: string): Promise<string>;
    /** clangd 에 열지 않고 글만 읽는다(작업 영역 전체를 훑을 때). */
    read(uri: string): Promise<string>;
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
export interface AstNode { role: string; kind: string; detail?: string; arcana?: string; range?: Range; children?: AstNode[] }
/** 출처: https://clangd.llvm.org/extensions#symbol-info-request — containerName 은 전역이면 null 이고 inline namespace 를 뺀다 */
export interface SymbolInfo { name: string; containerName: string | null; usr?: string; declarationRange?: Location; definitionRange?: Location }

/** https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#symbolKind */
export const SymbolKind = { Namespace: 3, Class: 5, Method: 6, Field: 8, Constructor: 9, Enum: 10, Interface: 11, Function: 12, Struct: 23 } as const;

export const isHeader = (uri: string): boolean => /\.(h|hh|hpp|hxx|inl)$/i.test(uri);

export const isClassType = (symbolType: number): boolean =>
    symbolType === SymbolKind.Class || symbolType === SymbolKind.Struct || symbolType === SymbolKind.Interface;

export const isFunctionType = (symbolType: number): boolean =>
    symbolType === SymbolKind.Method || symbolType === SymbolKind.Constructor || symbolType === SymbolKind.Function || symbolType === 25 /* Operator */;

export interface Unresolved { uri: string; position: Position; reason: string }

export interface FeatureResult {
    /** uri → 겹치지 않는 편집(원문 오프셋) */
    edits: Map<string, { text: string; edits: OffsetEdit[] }>;
    unresolved: Unresolved[];
    /** 편집을 적용한 뒤 옮길 파일(URI) */
    rename?: { from: string; to: string };
    /** 편집을 적용한 뒤 커서를 옮길 곳(이동 명령). range 가 없으면 파일만 연다 */
    reveal?: { uri: string; range?: Range };
    /** 아무것도 하지 않은 까닭 */
    message?: string;
}

export const emptyResult = (message?: string): FeatureResult => ({ edits: new Map(), unresolved: [], message });

/** 여러 파일의 편집 · 알림을 모은다. */
export class Edits {
    private readonly files = new Map<string, { document: Document; edits: NestedEdit[] }>();
    readonly result: FeatureResult = emptyResult();

    replace(document: Document, start: number, end: number, newText: string): void {
        this.add(document, { start, end, build: () => newText });
    }

    insert(document: Document, edit: OffsetEdit): void {
        this.replace(document, edit.start, edit.end, edit.newText);
    }

    add(document: Document, edit: NestedEdit): void {
        const file = this.files.get(document.uri) ?? { document, edits: [] };
        file.edits.push(edit);
        this.files.set(document.uri, file);
    }

    report(document: Document, offset: number, reason: string): void {
        this.result.unresolved.push({ uri: document.uri, position: document.lines.positionAt(offset), reason });
    }

    /** nothing 은 고칠 것도 알릴 것도 없을 때의 말 */
    finish(nothing?: string): FeatureResult {
        for (const [uri, file] of this.files) {
            this.result.edits.set(uri, { text: file.document.text, edits: composeEdits(file.document.text, file.edits) });
        }
        if (this.result.edits.size === 0 && this.result.unresolved.length === 0) this.result.message ??= nothing;
        return this.result;
    }
}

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

    /** 참조. clangd 가 상한에서 잘랐을 수 있으면 던진다 — 잘린 목록으로는 아무것도 바꾸지 않는다. */
    async references(uri: string, position: Position, includeDeclaration: boolean): Promise<Location[]> {
        const found = await this.locations('textDocument/references', uri, position, { context: { includeDeclaration } });
        const limit = this.host.referenceLimit;
        if (limit > 0 && found.length >= limit) {
            throw new Error(`참조가 ${limit} 곳 이상이라 목록이 잘렸을 수 있습니다. clangd.arguments 에 --limit-references=0 을 넣고 clangd 를 다시 시작하세요.`);
        }
        // clangd 는 같은 자리를 두 번 주기도 한다(별칭 · 지운 함수)
        return [...new Map(found.map(l => [`${this.host.canonical(l.uri)}:${l.range.start.line}:${l.range.start.character}`, l])).values()];
    }

    async symbolInfos(uri: string, position: Position): Promise<SymbolInfo[]> {
        return await this.host.request<SymbolInfo[] | null>('textDocument/symbolInfo', { textDocument: { uri }, position }) ?? [];
    }

    async symbolInfo(uri: string, position: Position): Promise<SymbolInfo | undefined> {
        return (await this.symbolInfos(uri, position))[0];
    }

    /** 짝 파일(헤더 ↔ 소스). 출처: https://clangd.llvm.org/extensions#switch-between-sourceheader — 없으면 "" 를 준다 */
    async pairedFile(uri: string): Promise<string | undefined> {
        const paired = await this.host.request<string | null>('textDocument/switchSourceHeader', { uri });
        return paired ? this.host.canonical(paired) : undefined;
    }

    /** `#include` 줄과 그것이 가리키는 파일. 출처: https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#textDocument_documentLink */
    async includes(uri: string): Promise<Location[]> {
        const links = await this.host.request<{ range: Range; target?: string }[] | null>('textDocument/documentLink', { textDocument: { uri } });
        return (links ?? []).flatMap(({ range, target }) => (target ? [{ uri: this.host.canonical(target), range }] : []));
    }

    private readonly asts = new Map<string, Promise<AstNode | null>>();

    /** 파일 전체의 AST(그 파일의 선언만) */
    ast(uri: string): Promise<AstNode | null> {
        let found = this.asts.get(uri);
        if (!found) {
            found = this.host.request<AstNode | null>('textDocument/ast', { textDocument: { uri } });
            this.asts.set(uri, found);
        }
        return found;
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

/** position 을 담는 심볼들(바깥에서 안으로) */
export const symbolsAt = (symbols: DocumentSymbol[], position: Position): DocumentSymbol[] => symbolPath(symbols, s => contains(s.range, position)) ?? [];

/** position 을 담는 가장 안쪽 함수. by 가 selectionRange 면 그 이름 위일 때만 */
export const functionAt = (symbols: DocumentSymbol[], position: Position, by: 'range' | 'selectionRange' = 'range'): DocumentSymbol | undefined =>
    symbolPath(symbols, s => isFunctionType(s.kind) && contains(s[by], position))?.pop();

/** 선언 하나나 정의 하나의 자리 */
export interface FunctionSite extends FunctionText { document: Document; symbol: DocumentSymbol }

/** 클래스 밖 정의의 selectionRange 는 `Foo::` 뒤 이름을 가리킨다 */
export function functionSite(document: Document, symbol: DocumentSymbol): FunctionSite | undefined {
    const read = readFunction(document.text, document.lines.offsetAt(symbol.selectionRange.start));
    return read && { document, symbol, ...read };
}

/** 반환 형식 원문의 [시작, 끝) */
export const returnTypeSpan = ({ document, symbol, declarator }: FunctionSite): [number, number] | undefined =>
    findReturnType(document.text, document.lines.offsetAt(symbol.range.start), declarator);

/** 화면에 보일 짧은 경로: 끝의 segmentCount 마디 */
export const shortPath = (uri: string, segmentCount = 2): string => decodeURIComponent(uri).split('/').slice(-segmentCount).join('/');

export function contains(range: Range, p: Position): boolean {
    const after = p.line > range.start.line || (p.line === range.start.line && p.character >= range.start.character);
    const before = p.line < range.end.line || (p.line === range.end.line && p.character <= range.end.character);
    return after && before;
}
