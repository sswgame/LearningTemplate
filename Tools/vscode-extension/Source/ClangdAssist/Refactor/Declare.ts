// 정의에서 선언 만들기 · 전방 선언 추가 · #include 추가.
// 틀린 자리 · 틀린 헤더도 컴파일되는 일이 많다. 확신할 수 없는 입력이면 고치지 않고 까닭을 알린다.
import { afterOpen, Conditionals, gapBefore, linesBefore } from '../Text/Blocks';
import { blankComments, eolOf, findClose, maskCode, Position, Range, splitTopLevel, squash } from '../../Common/CppText';
import { declarationHead, findReturnType, parseDeclarator, qualifierStart, templateHeads, TRAILING_QUALIFIERS } from '../Text/Signature';
import { afterIncludes } from '../Ast';
import { ClassModel, classAt } from '../ClassModel';
import { publicEdit } from './Generate';
import { Edits } from './Inline';
import { deepestBlock, isInlineNamespace, namespaceBlocks } from './Namespaces';
import { counterparts } from '../Navigate';
import {
    contains, Document, DocumentSymbol, emptyResult, FeatureResult, Host, isClassType, isFunctionType, isHeader, Session, SymbolKind, symbolPath,
} from '../Host';

const ANONYMOUS = '(anonymous namespace)';

const partsOf = (container: string): string[] => container.split('::').filter(Boolean);

/** 템플릿 인자 목록의 이름들(`typename T, int N = 3` → T, N) */
const templateNames = (masked: string, [start, end]: [number, number]): string =>
    splitTopLevel(masked, start, end).map(([s, e]) => /(\w*)\s*$/.exec(masked.slice(s, e).split('=')[0])![1]).join();

/**
 * 정의를 그대로 옮겨 적은 선언. 옮기면 뜻이 달라지거나 컴파일되지 않는 꼴이면 까닭을 던진다.
 * 기본값은 선언에만 둘 수 있어 정의에서 지울 구간(defaults)을 함께 준다.
 */
interface Written {
    /** 이름 앞(특성 · `constexpr` · 내보내기 매크로 · 반환 형식), 이름부터 cv · ref · noexcept · 후행 반환 형식까지 */
    text: string;
    defaults: [number, number][];
    /** 형식 이름이 나올 수 있는 구간 */
    spans: [number, number][];
}

function writtenDeclaration(document: Document, declStart: number, nameStart: number): Written {
    const { text } = document;
    const masked = maskCode(text);
    // 주석을 지운 글에서 읽는다: 한 줄로 합칠 때 `//` 가 뒤를 삼키지 않는다
    const code = blankComments(text);
    const declarator = parseDeclarator(code, nameStart)!;
    const nameFrom = qualifierStart(masked, nameStart);
    const span = findReturnType(code, declStart, declarator);
    const trailing = span !== undefined && span[0] > declarator.close;
    const tail = masked.slice(declarator.close + 1);
    const brace = declarator.close + 1 + tail.indexOf('{');
    // 후행 반환 형식은 본문 앞까지, 아니면 cv · ref · noexcept 까지(생성자의 초기화 목록은 뺀다)
    const suffixEnd = trailing ? brace : declarator.close + 1 + TRAILING_QUALIFIERS.exec(tail)![0].length;
    const suffix = masked.slice(declarator.close + 1, suffixEnd);
    if (/^[ \t]*#/m.test(masked.slice(declStart, brace))) throw new Error('시그니처 안에 #if 같은 전처리 줄이 있어 선언을 만들지 않습니다');
    const rest = masked.slice(suffixEnd, brace).trim();
    if (rest !== '' && !/^(try\b\s*)?(:|$)/.test(rest) || /\btry\b/.test(suffix) || suffix.split('(').length !== suffix.split(')').length) {
        throw new Error('인자 목록 뒤의 글을 읽지 못해 선언을 만들지 않습니다');
    }

    // clangd 의 범위는 앞의 특성을 뺀다. `extern "C"` 와 inline 은 부르는 쪽이 다룬다
    const templateEnd = (templateHeads(masked, nameStart).pop()?.[1] ?? -1) + 1;
    const from = Math.max(declStart, templateEnd);
    const head = Math.max(declarationHead(masked, nameStart), templateEnd);
    const attributes = /(?:(?:\[\[[^\]]*\]\]|\b[A-Z][A-Z0-9_]+)\s*)*$/.exec(masked.slice(head, from))![0];
    const returnsAt = span && !trailing ? span[0] : nameFrom;
    const specifiers = code.slice(from, returnsAt)
        .replace(/\bextern\s*"[^"]*"/g, '').replace(/\b(?:inline|__forceinline|FORCEINLINE)\b/g, '');
    const returns = code.slice(returnsAt, nameFrom);

    const defaults: [number, number][] = [];
    const params = declarator.params.map(p => {
        if (p.defaultValue === undefined) return p.declarator;
        const equals = p.start + p.declarator.length;
        if (text.slice(equals, p.end) !== code.slice(equals, p.end)) throw new Error(`인자 '${p.name}' 의 기본값에 주석이 있어 선언으로 옮기지 않습니다`);
        defaults.push([equals, p.end]);
        return `${p.declarator} = ${p.defaultValue}`;
    });
    const pad = params.length && /\s/.test(text[declarator.open + 1]) ? ' ' : '';
    // 이름은 공백 없이 인자 목록에 붙는다
    const name = `${declarator.name.trim()}(${pad}${params.join(', ')}${pad})`;
    return {
        text: squash(`${attributes} ${specifiers} ${returns} ${name}${code.slice(declarator.close + 1, suffixEnd)}`) + ';',
        defaults,
        spans: [[returnsAt, nameFrom], [declarator.open + 1, suffixEnd]],
    };
}

/**
 * 선언에 적힌 이름 가운데 target 의 at 앞에서 보이지 않는 것이 있으면 까닭(refused): 이 파일의 using 에 기댄 이름, 이 파일 · at 뒤에만 선언한 이름.
 * source 만 직접 포함한 헤더의 이름은 target 이 간접으로 포함했을 수 있어 알리기만 한다(doubtful).
 * shortcut: 직접 include 만 견줘, 내부 헤더에 선언된 표준 라이브러리 형식은 알리지 못한다. 자주 걸리면 간접 include 까지 따라간다.
 */
async function unseenName(session: Session, source: Document, written: Written, nameStart: number, target: Document, at: number,
    container: string): Promise<{ refused?: string; doubtful: string[] }> {
    const masked = maskCode(source.text);
    const before = maskCode(target.text).slice(0, at);
    const usings = [...masked.slice(0, nameStart).matchAll(/\busing\s+(namespace\s+)?(?:::)?((?:\w+::)*\w+)\s*;/g)]
        .filter(m => source !== target && !before.includes(m[0]))
        .map(m => (m[1] ? { scope: `${m[2]}::`, name: undefined } : { scope: m[2].replace(/\w+$/, ''), name: m[2].split('::').pop() }));
    const own = new Set([
        ...parseDeclarator(source.text, nameStart)!.params.map(p => p.name),
        ...templateHeads(masked, nameStart).flatMap(head => templateNames(masked, head).split(',')),
    ]);
    const seen = new Set<string>();
    const included = async ({ uri }: Document): Promise<Set<string>> =>
        new Set((await session.host.request<{ target?: string }[] | null>('textDocument/documentLink', { textDocument: { uri } }) ?? [])
            .flatMap(link => (link.target ? [session.host.canonical(link.target)] : [])));
    const [bySource, byTarget] = [await included(source), await included(target)];
    const doubtful: string[] = [];
    for (const [start, end] of written.spans) {
        for (const match of masked.slice(start, end).matchAll(/(?<!\w)[A-Za-z_]\w*/g)) {
            const word = match[0];
            const offset = start + match.index;
            if (own.has(word) || seen.has(word)) continue;
            seen.add(word);
            const isQualified = /::\s*$/.test(masked.slice(0, offset));
            for (const info of await session.symbolInfos(source.uri, source.lines.positionAt(offset))) {
                if (info.name !== word) continue;
                const scope = info.containerName ?? '';
                if (!isQualified && !container.startsWith(scope)
                    && usings.some(u => (u.name === undefined || u.name === word) && (scope === u.scope || scope.endsWith(`::${u.scope}`)))) {
                    return { refused: `'${word}' 은 이 파일의 using 으로만 보입니다. '${scope}${word}' 로 한정한 뒤 다시 하세요`, doubtful };
                }
                const declared = info.declarationRange && { ...info.declarationRange, uri: session.host.canonical(info.declarationRange.uri) };
                if (!declared || declared.uri === target.uri && target.lines.offsetAt(declared.range.start) < at) continue;
                // 정의가 뒤에 있어도 앞에 전방 선언이 있으면 보인다
                if (new RegExp(`\\b(?:class|struct|union|enum|using|typedef)\\b[^;{}()]*\\b${word}\\b`).test(before)) continue;
                if (declared.uri === source.uri || declared.uri === target.uri) {
                    return { refused: `'${word}' 이 선언을 넣을 자리보다 뒤(또는 이 파일)에 선언돼 있어 만들지 않습니다`, doubtful };
                }
                if (source !== target && bySource.has(declared.uri) && !byTarget.has(declared.uri)) {
                    doubtful.push(`'${word}' 을 선언한 ${decodeURIComponent(declared.uri).split('/').pop()} 를 이 파일이 직접 포함하지 않습니다. 새 선언에서 보이는지 확인하세요`);
                }
            }
        }
    }
    return { doubtful };
}

/** 클래스 밖 멤버 정의의 template 머리 · 한정자의 꺾쇠가 클래스 템플릿의 것과 같은가(멤버 템플릿 · 특수화는 다르다) */
function matchesClassTemplate(masked: string, nameStart: number, qualifier: string, model: ClassModel): boolean {
    const heads = templateHeads(masked, nameStart);
    const { document, symbol } = model;
    const classMasked = maskCode(document.text);
    const classHeads = templateHeads(classMasked, document.lines.offsetAt(symbol.selectionRange.start));
    const open = qualifier.indexOf('<');
    if (heads.length !== classHeads.length || heads.length > 1) return false;
    if (heads.length === 0) return open < 0;
    const close = findClose(qualifier, open);
    if (open < 0 || close < 0 || qualifier.indexOf('<', close) >= 0) return false;
    const args = splitTopLevel(qualifier, open + 1, close).map(([s, e]) => qualifier.slice(s, e).replace(/\s*\.\.\.$/, '')).join();
    return args !== '' && args === templateNames(masked, heads[0]) && args === templateNames(classMasked, classHeads[0]);
}

/**
 * 클래스 밖 멤버 정의는 그 클래스의 public 구역에, 소스 파일의 자유 함수 정의는 짝 헤더의 같은 namespace 끝에 선언을 만든다.
 * `static` · `virtual` 은 정의에 적을 수 없어 넣지 못한다. 기본값은 선언으로 옮긴다(둘 다 적으면 컴파일되지 않는다).
 */
export async function generateDeclaration(host: Host, uri: string, position: Position, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const chain = symbolPath(document.symbols, s => contains(s.range, position)) ?? [];
    const symbol = [...chain].reverse().find(s => isFunctionType(s.kind));
    const masked = maskCode(document.text);
    const declarator = symbol && parseDeclarator(document.text, document.lines.offsetAt(symbol.selectionRange.start));
    if (!symbol || !declarator || !/^[^;{]*\{/.test(masked.slice(declarator.close + 1))) return emptyResult('함수 정의에 커서를 두세요');
    if (chain.some(s => isClassType(s.kind))) return emptyResult('클래스 안에 정의한 함수는 선언이 따로 필요 없습니다');
    if ((await counterparts(session, document.uri, symbol.selectionRange.start)).length > 0) {
        return emptyResult('이미 선언이 있습니다. 시그니처가 다르면 "선언 · 정의를 이 시그니처에 맞추기" 를 쓰세요');
    }

    const { nameStart } = declarator;
    const declStart = document.lines.offsetAt(symbol.range.start);
    const qualifierFrom = qualifierStart(masked, nameStart);
    const qualifier = masked.slice(qualifierFrom, nameStart);
    const container = (await session.symbolInfo(document.uri, symbol.selectionRange.start))?.containerName ?? '';
    let written: Written;
    try {
        written = writtenDeclaration(document, declStart, nameStart);
    } catch (error) {
        return emptyResult((error as Error).message);
    }
    const edits = new Edits();
    const finish = (): FeatureResult => {
        for (const [start, end] of written.defaults) edits.replace(document, start, end, '');
        if (new Conditionals(document.text).at(nameStart) !== undefined) edits.report(document, nameStart, '정의가 #if 안에 있습니다. 선언도 같은 #if 로 감쌀지 확인하세요');
        return edits.finish();
    };

    const owner = /([A-Za-z_]\w*)\s*(?:<[^<>]*>\s*)?::\s*$/.exec(qualifier);
    if (owner) {
        for (const found of await session.locations('textDocument/definition', document.uri, document.lines.positionAt(qualifierFrom + owner.index))) {
            const model = await classAt(session, found.uri, found.range.start);
            if (!model || model.name !== owner[1]) continue;
            if (!matchesClassTemplate(masked, nameStart, qualifier, model)) return emptyResult('멤버 템플릿 · 템플릿 특수화의 선언은 만들지 않습니다');
            // 정의의 반환 형식에 적은 `Foo::Type` 는 클래스 안에서 `Type` 다
            const outer = partsOf(container).slice(0, -1).reduce((pattern, name) => `(?:${pattern}${name}::)?`, '');
            const line = written.text.replace(new RegExp(`(?<![\\w:])(?:::)?${outer}${owner[1]}::(?=\\w)`, 'g'), '');
            const target = model.document;
            const edit = publicEdit(model, `${target.lines.indentAt(target.lines.offsetAt(model.symbol.range.start))}${indentUnit}${line}${eolOf(target.text)}`);
            const unseen = await unseenName(session, document, written, nameStart, target, edit.start, container);
            if (unseen.refused) return emptyResult(unseen.refused);
            for (const reason of unseen.doubtful) edits.report(target, edit.start, reason);
            edits.insert(target, edit);
            const same = (model.symbol.children ?? []).find(s => isFunctionType(s.kind) && s.name === declarator.name);
            if (same) {
                edits.report(target, target.lines.offsetAt(same.selectionRange.start),
                    '같은 이름의 선언이 있습니다. 오버로드가 아니라 시그니처를 고친 것이면 새 선언을 지우고 "선언 · 정의를 이 시그니처에 맞추기" 를 쓰세요');
            }
            return finish();
        }
    }
    if (symbol.kind === SymbolKind.Method || symbol.kind === SymbolKind.Constructor) return emptyResult('이 멤버의 클래스를 찾지 못했습니다');

    if (isHeader(document.uri)) return emptyResult('헤더에 정의한 함수는 선언이 따로 필요 없습니다');
    if (/\bstatic\b/.test(masked.slice(declStart, nameStart)) || chain.some(s => s.name === ANONYMOUS)) {
        return emptyResult('static · 익명 namespace 의 함수는 이 파일 안에서만 씁니다');
    }
    if (templateHeads(masked, nameStart).length) return emptyResult('템플릿 함수는 정의까지 헤더에 있어야 합니다');
    if (/\b(?:inline|__forceinline|FORCEINLINE|constexpr)\b/.test(masked.slice(declStart, nameStart))) {
        return emptyResult('inline · constexpr 함수는 정의까지 헤더에 있어야 합니다');
    }
    // clangd 의 containerName 은 inline namespace 를 빼서, 그대로 쓰면 바깥 namespace 에 다른 함수를 선언한다
    if (chain.some(s => isInlineNamespace(document, s))) return emptyResult('inline namespace 의 함수는 직접 선언하세요');
    const paired = await host.request<string | null>('textDocument/switchSourceHeader', { uri: document.uri });
    if (!paired) return emptyResult('짝 헤더를 찾지 못했습니다');
    const header = await session.document(paired);
    const wanted = partsOf(container);
    const block = deepestBlock(header, wanted);
    if (block?.conditional) return emptyResult(`짝 헤더의 namespace ${block.path.join('::')} 가 #if 안에 있어 넣을 자리를 정할 수 없습니다`);
    const eol = eolOf(header.text);
    const at = block ? block.close : new Conditionals(header.text).body.end;
    const unseen = await unseenName(session, document, written, nameStart, header, at, container);
    if (unseen.refused) return emptyResult(unseen.refused);
    for (const reason of unseen.doubtful) edits.report(header, at, reason);

    const line = `${isExternC(document, declStart) ? 'extern "C" ' : ''}${written.text}`;
    const indent = block ? header.lines.indentAt(header.lines.offsetAt(block.symbol.range.start)) + indentUnit : '';
    const missing = wanted.slice(block?.path.length ?? 0);
    const body = missing.length ? [`namespace ${missing.join('::')}`, '{', `${indentUnit}${line}`, '}'] : [line];
    const lines = body.map(l => indent + l + eol).join('');
    if (block) {
        edits.insert(header, linesBefore(header.text, at, lines, true));
    } else {
        const lead = at > 0 && header.text[at - 1] !== '\n' ? eol : '';
        edits.replace(header, at, at, `${lead}${gapBefore(header.text, at)}${lines}`);
    }
    return finish();
}

/** `extern "C"` 를 앞에 적었거나 `extern "C" { … }` 안인가. clangd 의 심볼 범위는 이것을 뺀다. */
function isExternC(document: Document, declStart: number): boolean {
    const masked = maskCode(document.text);
    const code = blankComments(document.text);
    return [...code.matchAll(/\bextern\s*"C"\s*(\{)?/g)].some(m => {
        const end = m.index + m[0].length;
        if (masked[m.index] !== 'e') return false;
        // 앞에 바로 적은 것은 이 선언의 머리 안에 있다
        return m[1] ? end <= declStart && findClose(masked, end - 1) > declStart : m.index >= declarationHead(masked, declStart) && m.index <= declStart;
    });
}

/** 형식의 전방 선언 글(`class Foo` · `enum class Type : uint8`). 만들 수 없으면 까닭을 던진다. */
function forwardText(owner: Document, target: DocumentSymbol): string {
    const masked = maskCode(owner.text);
    const start = owner.lines.offsetAt(target.range.start);
    const nameEnd = owner.lines.offsetAt(target.selectionRange.end);
    const head = masked.slice(start, owner.lines.offsetAt(target.selectionRange.start));
    if (target.name.includes('<') || templateHeads(masked, owner.lines.offsetAt(target.selectionRange.start)).length) {
        throw new Error('템플릿은 인자 목록까지 적어야 해서 직접 선언하세요');
    }
    if (target.kind !== SymbolKind.Enum) {
        // clangd 는 형식 별칭도 클래스 종류로 준다
        const key = /^\s*(class|struct|union)\b/.exec(head)?.[1];
        if (!key) throw new Error(`${target.name} 은 형식 별칭이거나 매크로로 선언해 전방 선언할 수 없습니다`);
        return `${key} ${target.name}`;
    }
    const base = /^\s*:\s*([^{;]+?)\s*[{;]/.exec(masked.slice(nameEnd))?.[1];
    const scoped = /\benum\s+(class|struct)\b/.exec(head)?.[1];
    if (!scoped && !base) throw new Error('바탕 형식을 적지 않은 enum 은 전방 선언할 수 없습니다');
    return `enum ${scoped ? `${scoped} ` : ''}${target.name}${base ? ` : ${base}` : ''}`;
}

/** masked[start, end) 에서 안쪽 `{ … }` 를 지운 같은 길이의 글 */
function outermost(masked: string, start: number, end: number): string {
    let depth = 0;
    return masked.slice(start, end).replace(/[^\n]/g, c => {
        if (c === '}') depth--;
        const shown = depth <= 0;
        if (c === '{') depth++;
        return shown ? c : ' ';
    });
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
        const path = symbolPath(owner.symbols, s => (isClassType(s.kind) || s.kind === SymbolKind.Enum) && contains(s.selectionRange, location.range.start));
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
        const names = outer.map(s => s.name);
        const masked = maskCode(document.text);
        const cursor = document.lines.offsetAt(position);
        const conditionals = new Conditionals(document.text);
        // 뒤에 열리거나 `#if` 안인 namespace 의 선언은 커서 자리에서 보인다고 할 수 없다
        const blocks = namespaceBlocks(document).filter(b => b.path.join('::') === names.join('::') && b.open < cursor && !b.conditional);
        const existing = new RegExp(`\\b(?:class|struct|union|enum)\\s+(?:[A-Z][A-Z0-9_]*\\s+)?${target.name}\\s*(?::[^;{}]*)?;`, 'g');
        const areas = names.length ? blocks.map(b => ({ start: b.open + 1, end: b.close })) : [{ start: 0, end: masked.length }];
        const isDeclared = areas.some(({ start, end }) => [...outermost(masked, start, end).matchAll(existing)]
            .some(m => start + m.index < cursor && conditionals.at(start + m.index) === undefined));
        if (isDeclared) return emptyResult(`${target.name} 의 전방 선언이 이미 있습니다`);

        const eol = eolOf(document.text);
        const edits = new Edits();
        const [scope] = blocks;
        if (scope) {
            const indent = document.lines.indentAt(document.lines.offsetAt(scope.symbol.range.start)) + indentUnit;
            let { at, broken } = afterOpen(document.text, scope.open);
            if (broken) {
                const spaces = /^[ \t]*/.exec(document.text.slice(at))![0].length;
                edits.replace(document, at, at + spaces, `${eol}${indent}${declaration};${eol}${at + spaces === scope.close ? '' : indent}`);
            } else {
                // 여는 중괄호 바로 뒤에 이어진 전방 선언 줄들 사이, 이름 순 자리
                let inBlock = false;
                for (;;) {
                    const end = document.text.indexOf('\n', at) + 1 || document.text.length;
                    const sibling = /^\s*(?:class|struct|union)\s+(\w+)\s*;\s*$/.exec(masked.slice(at, end));
                    if (!sibling || sibling[1] > target.name) break;
                    inBlock = true;
                    at = end;
                }
                inBlock ||= /^\s*(?:class|struct|union)\s+\w+\s*;/.test(masked.slice(at));
                const blank = inBlock || /^[ \t]*\r?\n/.test(document.text.slice(at)) ? '' : eol;
                edits.replace(document, at, at, `${indent}${declaration};${eol}${blank}`);
            }
        } else {
            if (outer.some(s => isInlineNamespace(owner, s))) return emptyResult('inline namespace 의 형식은 직접 선언하세요');
            const at = afterIncludes(document.text);
            const body = names.length ? [`namespace ${names.join('::')}`, '{', `${indentUnit}${declaration};`, '}'] : [`${declaration};`];
            const after = /^[ \t]*(\r?\n|$)/.test(document.text.slice(at)) ? '' : eol;
            const lead = at === 0 ? '' : document.text[at - 1] === '\n' ? eol : eol + eol;
            edits.replace(document, at, at, `${lead}${body.map(l => l + eol).join('')}${after}`);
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

/** 완성 항목이 이름 앞에 붙이는 한정자(`other::Beta` 의 `other::`). 지금 자리에서 그대로 쓸 수 있는 이름이면 빈 글 */
const qualifierOf = (item: CompletionItem, name: string): string => {
    const inserted = (item.insertText ?? item.label).replace(/^[^\w:]+/, '');
    return inserted.slice(0, Math.max(0, inserted.indexOf(name)));
};

/** `#include` 줄의 경로가 file(URI)을 가리킬 수 있는가 */
const pointsTo = (include: string, file: string): boolean => {
    const path = /["<]([^">]+)[">]/.exec(include)?.[1].replace(/^(?:\.\.?\/)+/, '');
    return path !== undefined && decodeURIComponent(file).toLowerCase().endsWith(`/${path.toLowerCase()}`);
};

/**
 * 커서의 이름을 선언한 헤더를 include 한다. 경로는 clangd 가 정한다: 코드 완성 항목에 붙여 주는 include 편집을 그대로 쓴다
 * (https://clangd.llvm.org/features#namespace-and-include-insertion).
 * 완성은 이름만 같은 다른 심볼도 준다. 커서의 심볼이 선언된 헤더와 맞는 후보 하나일 때만 바로 넣고, 아니면 choose 로 고른다
 * (선언이 보이지 않는 이름, 선언이 내부 헤더에 있는 표준 라이브러리).
 * clangd 를 `--header-insertion=never` 로 띄웠으면 편집이 오지 않는다.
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

    const infos = (await session.symbolInfos(document.uri, document.lines.positionAt(start))).filter(info => info.name === name);
    // 헤더에 정의가 있으면 그 헤더, 아니면 선언이 있는 헤더
    const defined = infos.length ? (await session.locations('textDocument/definition', document.uri, document.lines.positionAt(start))).map(l => host.canonical(l.uri)) : [];
    const declared = infos.flatMap(info => (info.declarationRange ? [host.canonical(info.declarationRange.uri)] : []));
    const outside = defined.filter(home => home !== document.uri && isHeader(home));
    const headers = new Set(outside.length ? outside : declared.filter(home => home !== document.uri));
    if (headers.size === 0 && [...defined, ...declared].includes(document.uri)) return emptyResult(`${name} 은 이 파일에 선언돼 있습니다`);
    const links = await host.request<{ target?: string }[] | null>('textDocument/documentLink', { textDocument: { uri: document.uri } });
    if ((links ?? []).some(link => link.target && headers.has(host.canonical(link.target)))) return emptyResult(`${name} 의 헤더는 이미 포함했습니다`);

    const completion = await host.request<CompletionItem[] | { items: CompletionItem[] } | null>('textDocument/completion', {
        textDocument: { uri: document.uri }, position: document.lines.positionAt(start + name.length), context: { triggerKind: 1 },
    });
    const items = Array.isArray(completion) ? completion : completion?.items ?? [];
    const candidates = new Map<string, { range: Range; newText: string }>();
    for (const item of items) {
        if ((item.filterText ?? item.insertText ?? item.label).trim() !== name) continue;
        // 커서의 심볼은 한정 없이 보인다. 한정해야 하는 항목은 다른 namespace 의 동명 심볼이다
        const qualifier = qualifierOf(item, name);
        if (infos.length && qualifier && !infos.some(info => info.containerName === qualifier)) continue;
        for (const edit of item.additionalTextEdits ?? []) {
            if (/^\s*#\s*include\b/.test(edit.newText)) candidates.set(edit.newText.trim(), edit);
        }
    }
    if (candidates.size === 0) return emptyResult(`${name} 의 헤더는 이미 포함했거나 clangd 색인에 없습니다`);
    const all = [...candidates.keys()];
    const matching = all.filter(include => [...headers].some(header => pointsTo(include, header)));
    const chosen = matching.length === 1 ? matching[0] : await choose(matching.length ? matching : all);
    const edit = chosen === undefined ? undefined : candidates.get(chosen);
    if (!edit) return undefined;
    const edits = new Edits();
    edits.replace(document, document.lines.offsetAt(edit.range.start), document.lines.offsetAt(edit.range.end), edit.newText);
    return edits.finish();
}
