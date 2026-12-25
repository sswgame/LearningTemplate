// 정의에서 선언 만들기 · 전방 선언 추가 · #include 추가.
import { eolOf, maskCode, Position, Range } from '../core/text';
import { findReturnType, parseDeclarator, qualifierStart, TRAILING_QUALIFIERS } from '../core/signature';
import { afterIncludes } from './ast';
import { classAt } from './classModel';
import { enclosingNamespaces } from './generate';
import { Edits } from './inline';
import { counterparts } from './navigate';
import { insertPublic } from './scaffold';
import {
    contains, Document, DocumentSymbol, emptyResult, FeatureResult, Host, isClassKind, isFunctionKind, Session, SymbolKind, symbolPath,
} from './host';

const isHeader = (uri: string): boolean => /\.(h|hh|hpp|hxx|inl)$/i.test(uri);
const ANONYMOUS = '(anonymous namespace)';

/** offset 줄 앞이 빈 줄이 아니면 빈 줄 하나를 둘 줄바꿈 */
const gapBefore = (text: string, lineStart: number, eol: string): string =>
    (lineStart === 0 || /(^|\n)[ \t]*\r?\n$/.test(text.slice(0, lineStart)) || /\{[ \t]*\r?\n$/.test(text.slice(0, lineStart)) ? '' : eol);

/**
 * 클래스 밖 멤버 정의는 그 클래스의 public 구역에, 소스 파일의 자유 함수 정의는 짝 헤더의 같은 namespace 끝에 선언을 만든다.
 * `static` · `virtual` · 기본값은 정의에 적혀 있지 않아 넣지 못한다.
 */
export async function generateDeclaration(host: Host, uri: string, position: Position, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const chain = symbolPath(document.symbols, s => contains(s.range, position)) ?? [];
    const symbol = [...chain].reverse().find(s => isFunctionKind(s.kind));
    const masked = maskCode(document.text);
    const declarator = symbol && parseDeclarator(document.text, document.lines.offsetAt(symbol.selectionRange.start));
    if (!symbol || !declarator || !/^[^;{]*\{/.test(masked.slice(declarator.close + 1))) return emptyResult('함수 정의에 커서를 두세요');
    if (chain.some(s => isClassKind(s.kind))) return emptyResult('클래스 안에 정의한 함수는 선언이 따로 필요 없습니다');
    if ((await counterparts(session, document.uri, symbol.selectionRange.start)).length > 0) {
        return emptyResult('이미 선언이 있습니다. 시그니처가 다르면 "선언 · 정의를 이 시그니처에 맞추기" 를 쓰세요');
    }

    const { text } = document;
    const declStart = document.lines.offsetAt(symbol.range.start);
    const qualifierFrom = qualifierStart(masked, declarator.nameStart);
    const tail = masked.slice(declarator.close + 1);
    const span = findReturnType(text, declStart, declarator);
    const trailing = span !== undefined && span[0] > declarator.close;
    // 후행 반환 형식은 본문 앞까지, 아니면 cv · ref · noexcept 까지(생성자의 초기화 목록은 뺀다)
    const suffixEnd = declarator.close + 1 + (trailing ? tail.indexOf('{') : TRAILING_QUALIFIERS.exec(tail)![0].length);
    const suffix = text.slice(declarator.close + 1, suffixEnd).trimEnd();
    const params = text.slice(declarator.open, declarator.close + 1).replace(/\s*\r?\n\s*/g, ' ');
    const returns = trailing ? 'auto ' : span ? `${text.slice(...span)} ` : '';
    const line = (qualifier: RegExp | undefined): string => {
        const plain = `${returns}${declarator.name}${params}${suffix};`;
        return qualifier ? plain.replace(qualifier, '') : plain;
    };
    const edits = new Edits();

    const owner = /([A-Za-z_]\w*)\s*(?:<[^<>]*>\s*)?::\s*$/.exec(masked.slice(qualifierFrom, declarator.nameStart));
    if (owner) {
        for (const found of await session.locations('textDocument/definition', document.uri, document.lines.positionAt(qualifierFrom + owner.index))) {
            const model = await classAt(session, found.uri, found.range.start);
            if (!model || model.name !== owner[1]) continue;
            // 정의의 반환 형식에 적은 `Foo::Kind` 는 클래스 안에서 `Kind` 다
            insertPublic(edits, model, [line(new RegExp(`(?<![\\w:])(?:\\w+::)*${owner[1]}::(?=\\w)`, 'g'))], indentUnit);
            const same = (model.symbol.children ?? []).find(s => isFunctionKind(s.kind) && s.name === declarator.name);
            if (same) {
                edits.report(model.document, model.document.lines.offsetAt(same.selectionRange.start),
                    '같은 이름의 선언이 있습니다. 오버로드가 아니라 시그니처를 고친 것이면 새 선언을 지우고 "선언 · 정의를 이 시그니처에 맞추기" 를 쓰세요');
            }
            return edits.finish();
        }
    }

    if (isHeader(document.uri)) return emptyResult('헤더에 정의한 함수는 선언이 따로 필요 없습니다');
    if (/\bstatic\b/.test(masked.slice(declStart, declarator.nameStart)) || chain.some(s => s.name === ANONYMOUS)) {
        return emptyResult('static · 익명 namespace 의 함수는 이 파일 안에서만 씁니다');
    }
    const paired = await host.request<string | null>('textDocument/switchSourceHeader', { uri: document.uri });
    if (!paired) return emptyResult('짝 헤더를 찾지 못했습니다');
    const header = await session.document(paired);
    const container = (await session.symbolInfo(document.uri, symbol.selectionRange.start))?.containerName ?? '';
    const wanted = container.split('::').filter(Boolean);
    const inside = enclosingNamespaces(header, container);
    const eol = eolOf(header.text);
    const open = inside.names.length > 0 && inside.insertAt < header.text.length;
    const at = open ? header.text.lastIndexOf('\n', inside.insertAt - 1) + 1 : header.text.length;
    const indent = open ? header.lines.indentAt(inside.insertAt) + indentUnit : '';
    const missing = open ? wanted.slice(inside.names.length) : wanted;
    const body = missing.length
        ? [`namespace ${missing.join('::')}`, '{', `${indentUnit}${line(undefined)}`, '}']
        : [line(undefined)];
    const lead = at === header.text.length && !header.text.endsWith('\n') ? eol : '';
    edits.replace(header, at, at, `${lead}${gapBefore(header.text, at, eol)}${body.map(l => indent + l + eol).join('')}`);
    return edits.finish();
}

/** 형식의 전방 선언 글(`class Foo` · `enum class Kind : uint8`). 만들 수 없으면 까닭을 던진다. */
function forwardText(owner: Document, target: DocumentSymbol): string {
    const masked = maskCode(owner.text);
    const start = owner.lines.offsetAt(target.range.start);
    const nameEnd = owner.lines.offsetAt(target.selectionRange.end);
    const head = masked.slice(start, owner.lines.offsetAt(target.selectionRange.start));
    if (target.name.includes('<') || /\btemplate\b/.test(head) || /\btemplate\s*<[^;{}]*>\s*$/.test(masked.slice(0, start))) {
        throw new Error('템플릿은 인자 목록까지 적어야 해서 직접 선언하세요');
    }
    if (target.kind !== SymbolKind.Enum) return `${/\b(class|struct|union)\b/.exec(head)?.[1] ?? 'class'} ${target.name}`;
    const base = /^\s*:\s*([^{;]+?)\s*[{;]/.exec(masked.slice(nameEnd))?.[1];
    const scoped = /\benum\s+(class|struct)\b/.exec(head)?.[1];
    if (!scoped && !base) throw new Error('바탕 형식을 적지 않은 enum 은 전방 선언할 수 없습니다');
    return `enum ${scoped ? `${scoped} ` : ''}${target.name}${base ? ` : ${base}` : ''}`;
}

/**
 * 커서의 형식(변수 위면 그 변수의 형식)의 전방 선언을 이 파일에 넣는다.
 * 그 namespace 가 이 파일에 열려 있으면 그 맨 앞의 전방 선언 묶음에 이름 순으로, 아니면 include 묶음 뒤에 namespace 와 함께.
 */
export async function addForwardDeclaration(host: Host, uri: string, position: Position, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const found = [
        ...await session.locations('textDocument/definition', document.uri, position),
        ...await session.locations('textDocument/typeDefinition', document.uri, position),
    ];
    for (const location of found) {
        const owner = await session.document(location.uri);
        const path = symbolPath(owner.symbols, s => (isClassKind(s.kind) || s.kind === SymbolKind.Enum) && contains(s.selectionRange, location.range.start));
        if (!path) continue;
        const target = path[path.length - 1];
        const outer = path.slice(0, -1);
        if (owner.uri === document.uri) return emptyResult(`${target.name} 은 이 파일에 이미 선언돼 있습니다`);
        if (outer.some(s => s.kind !== SymbolKind.Namespace)) return emptyResult('클래스 안에 선언한 형식은 전방 선언할 수 없습니다');
        if (outer.some(s => s.name === ANONYMOUS)) return emptyResult('익명 namespace 의 형식은 다른 파일에서 쓸 수 없습니다');
        let declaration: string;
        try {
            declaration = forwardText(owner, target);
        } catch (error) {
            return emptyResult((error as Error).message);
        }
        const masked = maskCode(document.text);
        if (new RegExp(`\\b(class|struct|union|enum)\\b[^;{}()]*\\b${target.name}\\s*(:[^;{}]*)?;`).test(masked)) {
            return emptyResult(`${target.name} 의 전방 선언이 이미 있습니다`);
        }

        const eol = eolOf(document.text);
        const edits = new Edits();
        // 이 파일에 같은 namespace 가 열려 있는가(처음 것)
        let scope: DocumentSymbol | undefined;
        let symbols = document.symbols;
        for (const namespace of outer) {
            scope = symbols.find(s => s.kind === SymbolKind.Namespace && s.name === namespace.name);
            if (!scope) break;
            symbols = scope.children ?? [];
        }
        if (scope) {
            const indent = document.lines.indentAt(document.lines.offsetAt(scope.range.start)) + indentUnit;
            const brace = masked.indexOf('{', document.lines.offsetAt(scope.selectionRange.end));
            let at = document.text.indexOf('\n', brace) + 1;
            // 여는 중괄호 바로 뒤에 이어진 전방 선언 줄들 사이, 이름 순 자리
            let inBlock = false;
            for (;;) {
                const end = document.text.indexOf('\n', at) + 1 || document.text.length;
                const existing = /^\s*(?:class|struct|union)\s+(\w+)\s*;\s*$/.exec(masked.slice(at, end));
                if (!existing || existing[1] > target.name) break;
                inBlock = true;
                at = end;
            }
            inBlock ||= /^\s*(?:class|struct|union)\s+\w+\s*;/.test(masked.slice(at));
            const blank = inBlock || /^[ \t]*\r?\n/.test(document.text.slice(at)) ? '' : eol;
            edits.replace(document, at, at, `${indent}${declaration};${eol}${blank}`);
        } else {
            const at = afterIncludes(document.text);
            const names = outer.map(s => s.name);
            const body = names.length ? [`namespace ${names.join('::')}`, '{', `${indentUnit}${declaration};`, '}'] : [`${declaration};`];
            const after = /^[ \t]*(\r?\n|$)/.test(document.text.slice(at)) ? '' : eol;
            edits.replace(document, at, at, `${at > 0 ? eol : ''}${body.map(l => l + eol).join('')}${after}`);
        }
        // 출처: https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#textDocument_documentLink
        const links = await host.request<{ range: Range; target?: string }[] | null>('textDocument/documentLink', { textDocument: { uri: document.uri } });
        const include = (links ?? []).find(link => link.target && host.canonical(link.target) === owner.uri);
        if (include) {
            edits.report(document, document.lines.offsetAt(include.range.start),
                `전방 선언으로 충분하면(포인터 · 참조 · 함수 선언의 인자 · 반환으로만 쓰면) 이 include 를 소스 파일로 옮기세요`);
        }
        return edits.finish();
    }
    return emptyResult('클래스 · 구조체 · enum 이름(또는 그 형식의 변수)에 커서를 두세요');
}

/** 출처: https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#completionItem */
interface CompletionItem { label: string; filterText?: string; insertText?: string; additionalTextEdits?: { range: Range; newText: string }[] }

/**
 * 커서의 이름을 선언한 헤더를 include 한다. 경로는 clangd 가 정한다: 코드 완성 항목에 붙여 주는 include 편집을 그대로 쓴다
 * (https://clangd.llvm.org/features#namespace-and-include-insertion). 후보 헤더가 여럿이면 choose 로 고른다.
 * 이미 직접 포함했거나 clangd 를 `--header-insertion=never` 로 띄웠으면 편집이 오지 않는다.
 */
export async function addInclude(host: Host, uri: string, position: Position,
    choose: (includes: string[]) => Promise<string | undefined>): Promise<FeatureResult | undefined> {
    const session = new Session(host);
    const document = await session.document(uri);
    const masked = maskCode(document.text);
    let start = document.lines.offsetAt(position);
    while (start > 0 && /\w/.test(masked[start - 1])) start--;
    const name = /^[A-Za-z_]\w*/.exec(masked.slice(start, start + 256))?.[0];
    if (!name) return emptyResult('이름에 커서를 두세요');
    const completion = await host.request<CompletionItem[] | { items: CompletionItem[] } | null>('textDocument/completion', {
        textDocument: { uri: document.uri }, position: document.lines.positionAt(start + name.length), context: { triggerKind: 1 },
    });
    const items = Array.isArray(completion) ? completion : completion?.items ?? [];
    const candidates = new Map<string, { range: Range; newText: string }>();
    for (const item of items) {
        if ((item.filterText ?? item.insertText ?? item.label).trim() !== name) continue;
        for (const edit of item.additionalTextEdits ?? []) {
            if (/^\s*#\s*include\b/.test(edit.newText)) candidates.set(edit.newText.trim(), edit);
        }
    }
    if (candidates.size === 0) return emptyResult(`${name} 의 헤더는 이미 포함했거나 clangd 색인에 없습니다`);
    const chosen = candidates.size === 1 ? [...candidates.keys()][0] : await choose([...candidates.keys()]);
    const edit = chosen === undefined ? undefined : candidates.get(chosen);
    if (!edit) return undefined;
    const edits = new Edits();
    edits.replace(document, document.lines.offsetAt(edit.range.start), document.lines.offsetAt(edit.range.end), edit.newText);
    return edits.finish();
}
