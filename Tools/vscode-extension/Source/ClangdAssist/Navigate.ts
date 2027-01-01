// 이동: 짝 선언 · 정의, 관련 위치 목록, 이웃 멤버, 감싸는 선언.
import { maskCode, Lines, Position, Range } from '../Common/CppText';
import {
    AstNode, contains, DocumentSymbol, emptyResult, FeatureResult, Host, isClassType, isFunctionType, Location, Session, SymbolKind, symbolPath,
} from './Host';

const revealAt = (uri: string, at: Position): FeatureResult => ({ ...emptyResult(), reveal: { uri, range: { start: at, end: at } } });

const isBefore = (a: Position, b: Position): boolean => a.line < b.line || a.line === b.line && a.character < b.character;

/** 이웃으로 삼는 심볼: 함수와 형식(선언 순서). 필드 · 변수는 건너뛴다 — 헤더에서 한 칸씩 가면 느리다. */
function* stops(symbols: DocumentSymbol[]): Generator<DocumentSymbol> {
    for (const symbol of symbols) {
        if (isFunctionType(symbol.kind) || isClassType(symbol.kind) || symbol.kind === SymbolKind.Enum) yield symbol;
        yield* stops(symbol.children ?? []);
    }
}

/** 커서 다음(direction 1) · 이전(-1) 함수 · 형식의 이름 자리. 함수 안에서 이전은 그 함수의 이름이다. */
export function neighborMember(symbols: DocumentSymbol[], position: Position, direction: 1 | -1): Position | undefined {
    const names = [...stops(symbols)].map(s => s.selectionRange);
    const found = direction > 0 ? names.find(r => isBefore(position, r.start)) : names.reverse().find(r => isBefore(r.end, position));
    return found?.start;
}

/** 커서를 감싸는 가장 안쪽 선언(함수 · 형식 · namespace)의 이름 자리. 이미 그 이름 위면 한 겹 바깥. */
export function containingDeclaration(symbols: DocumentSymbol[], position: Position): Position | undefined {
    const chain: DocumentSymbol[] = [];
    for (let list = symbols; ;) {
        const found = list.find(s => contains(s.range, position));
        if (!found) break;
        chain.push(found);
        list = found.children ?? [];
    }
    return chain.reverse().find(s => !contains(s.selectionRange, position))?.selectionRange.start;
}

type MemberMove = 'next' | 'previous' | 'containing';

export async function goToMember(host: Host, uri: string, position: Position, move: MemberMove): Promise<FeatureResult> {
    const document = await new Session(host).document(uri);
    const target = move === 'containing' ? containingDeclaration(document.symbols, position)
        : neighborMember(document.symbols, position, move === 'next' ? 1 : -1);
    if (target) return revealAt(document.uri, target);
    return emptyResult(move === 'containing' ? '감싸는 선언이 없습니다' : move === 'next' ? '다음 함수 · 형식이 없습니다' : '이전 함수 · 형식이 없습니다');
}

/** 커서를 담는 가장 안쪽 함수 */
const functionAt = (symbols: DocumentSymbol[], position: Position): DocumentSymbol | undefined =>
    symbolPath(symbols, s => isFunctionType(s.kind) && contains(s.range, position))?.pop();

/** position 의 이름에서 선언 ↔ 정의로 건너간 자리들. clangd 는 선언 위에서는 정의를, 정의 위에서는 선언을 준다. */
export async function counterparts(session: Session, uri: string, position: Position): Promise<Location[]> {
    const own = session.host.canonical(uri);
    const found: Location[] = [];
    for (const method of ['textDocument/definition', 'textDocument/declaration']) {
        for (const location of await session.locations(method, own, position)) {
            const target = session.host.canonical(location.uri);
            if (target === own && location.range.start.line === position.line) continue;
            if (!found.some(f => f.uri === target && f.range.start.line === location.range.start.line)) found.push({ uri: target, range: location.range });
        }
    }
    return found;
}

/** 함수 안 어디서든 그 함수의 선언 ↔ 정의로 간다. 짝이 없거나 함수 밖이면 짝 파일(헤더 ↔ 소스)을 연다. */
export async function goToCounterpart(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const enclosing = functionAt(document.symbols, position);
    if (enclosing) {
        const [target] = await counterparts(session, document.uri, enclosing.selectionRange.start);
        if (target) return revealAt(target.uri, target.range.start);
    }
    // 출처: https://clangd.llvm.org/extensions#switch-between-sourceheader — 없으면 "" 를 준다
    const paired = await host.request<string | null>('textDocument/switchSourceHeader', { uri: document.uri });
    if (paired) return { ...emptyResult(), reveal: { uri: host.canonical(paired) } };
    return emptyResult(enclosing ? '짝 선언 · 정의와 짝 파일을 찾지 못했습니다' : '짝 파일을 찾지 못했습니다');
}

export interface Related { label: string; description: string; location: Location }

/** 출처: https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#typeHierarchyItem */
interface TypeHierarchyItem { name: string; detail?: string; uri: string; range: Range; selectionRange: Range; data?: unknown }

const findNode = (node: AstNode | null | undefined, test: (n: AstNode) => boolean): AstNode | undefined => {
    if (!node) return undefined;
    if (test(node)) return node;
    for (const child of node.children ?? []) {
        const found = findNode(child, test);
        if (found) return found;
    }
    return undefined;
};

/**
 * 재정의한 기반 함수. clangd 는 `override` · `final` 낱말 위의 정의 이동을 기반 함수로 보낸다
 * (llvm-project clang-tools-extra/clangd/XRefs.cpp 의 "void foo() ^override: jump to the overridden method").
 * 그 낱말은 클래스 안 선언에만 있어 선언을 먼저 찾는다. 낱말 없이 재정의한 함수는 찾지 못한다.
 */
async function baseFunctions(session: Session, uri: string, name: Position): Promise<Location[]> {
    const sites = [{ uri: session.host.canonical(uri), range: { start: name, end: name } }, ...await counterparts(session, uri, name)];
    for (const site of sites) {
        const document = await session.document(site.uri);
        const symbol = symbolPath(document.symbols, s => isFunctionType(s.kind) && contains(s.selectionRange, site.range.start))?.pop();
        if (!symbol) continue;
        const node = await session.host.request<AstNode | null>('textDocument/ast', { textDocument: { uri: document.uri }, range: symbol.range });
        const keyword = findNode(node, n => n.role === 'attribute' && (n.kind === 'Override' || n.kind === 'Final') && !!n.range);
        if (keyword) return session.locations('textDocument/definition', document.uri, keyword.range!.start);
    }
    return [];
}

/** 이름 뒤에 `;` 보다 `{` 가 먼저 오면 정의다 */
const typeOf = (text: string, lines: Lines, at: Position): string =>
    (/^[^;{]*\{/.test(maskCode(text).slice(lines.offsetAt(at))) ? '정의' : '선언');

const shortPath = (uri: string): string => decodeURIComponent(uri).split('/').slice(-2).join('/');

/** 커서의 심볼(이름 위가 아니면 감싸는 함수 · 클래스)과 이 파일에서 갈 수 있는 곳을 한 목록으로. */
export async function relatedPlaces(host: Host, uri: string, position: Position): Promise<Related[]> {
    const session = new Session(host);
    const document = await session.document(uri);
    const chain = symbolPath(document.symbols, s => contains(s.range, position)) ?? [];
    const enclosingClass = [...chain].reverse().find(s => isClassType(s.kind));
    const onSymbol = await session.symbolInfo(document.uri, position) !== undefined;
    const anchor = onSymbol ? position : (functionAt(document.symbols, position) ?? enclosingClass)?.selectionRange.start;

    const places: Related[] = [];
    const add = async (label: string | undefined, location: Location): Promise<void> => {
        const target = host.canonical(location.uri);
        const { start } = location.range;
        if (target === document.uri && anchor && start.line === anchor.line) return;
        if (places.some(p => p.location.uri === target && p.location.range.start.line === start.line)) return;
        let named = label;
        if (!named) {
            const text = await host.read(target);
            named = typeOf(text, new Lines(text), start);
        }
        places.push({ label: named, description: `${shortPath(target)}:${start.line + 1}`, location: { uri: target, range: { start, end: start } } });
    };
    const hierarchy = async (): Promise<[TypeHierarchyItem[], TypeHierarchyItem[]]> => {
        const prepare = (at: Position): Promise<TypeHierarchyItem[] | null> =>
            host.request('textDocument/prepareTypeHierarchy', { textDocument: { uri: document.uri }, position: at });
        let items = anchor ? await prepare(anchor) ?? [] : [];
        // clangd 는 형식 이름 · 그 형식의 변수 위에서만 답한다. 클래스 몸통 안이면 그 클래스로 묻는다
        if (items.length === 0 && enclosingClass) items = await prepare(enclosingClass.selectionRange.start) ?? [];
        const related = (method: string): Promise<TypeHierarchyItem[]> =>
            Promise.all(items.map(item => host.request<TypeHierarchyItem[] | null>(method, { item }))).then(found => found.flatMap(f => f ?? []));
        return Promise.all([related('typeHierarchy/supertypes'), related('typeHierarchy/subtypes')]);
    };
    const [swapped, types, bases, overrides, [supertypes, subtypes], paired, links] = await Promise.all([
        anchor ? counterparts(session, document.uri, anchor) : [],
        onSymbol ? session.locations('textDocument/typeDefinition', document.uri, position) : [],
        anchor ? baseFunctions(session, document.uri, anchor) : [],
        anchor ? session.locations('textDocument/implementation', document.uri, anchor) : [],
        hierarchy(),
        host.request<string | null>('textDocument/switchSourceHeader', { uri: document.uri }),
        host.request<{ range: Range; target?: string }[] | null>('textDocument/documentLink', { textDocument: { uri: document.uri } }),
    ]);
    for (const location of swapped) await add(undefined, location);
    for (const location of types) await add('형식 정의', location);
    for (const location of bases) await add('기반 함수', location);
    for (const item of supertypes) await add(`기반 형식 ${item.detail ?? item.name}`, { uri: item.uri, range: item.selectionRange });
    for (const item of subtypes) await add(`파생 형식 ${item.detail ?? item.name}`, { uri: item.uri, range: item.selectionRange });
    // 클래스 위의 implementation 은 파생 형식을 준다 — 위에서 이미 넣었으므로 함수의 재정의만 남는다
    for (const location of overrides) await add('재정의', location);
    const top: Range = { start: { line: 0, character: 0 }, end: { line: 0, character: 0 } };
    if (paired) places.push({ label: '짝 파일', description: shortPath(host.canonical(paired)), location: { uri: host.canonical(paired), range: top } });
    for (const link of links ?? []) {
        if (!link.target) continue;
        const written = document.text.slice(document.lines.offsetAt(link.range.start), document.lines.offsetAt(link.range.end));
        places.push({ label: `#include ${written}`, description: shortPath(host.canonical(link.target)), location: { uri: host.canonical(link.target), range: top } });
    }
    return places;
}
