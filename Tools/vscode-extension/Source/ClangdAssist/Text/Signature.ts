// 함수 선언자 읽기 · 다시 쓰기와 호출 인자 다시 배열(순수 함수).
import { findClose, identifierAt, maskCode, skipSpace, splitTopLevel, trimSpan, wordStart } from '../../Common/CppText';

export interface Parameter {
    start: number;
    end: number;
    /** 기본값을 뺀 원문 */
    declarator: string;
    /** 이름을 뺀 형식 글 */
    type: string;
    name: string;
    /** declarator 안에서 이름의 위치(이름이 없으면 -1) */
    nameAt: number;
    /** 원문 전체에서 이름의 위치 */
    nameStart: number;
    defaultValue?: string;
}

export interface Declarator {
    nameStart: number;
    name: string;
    open: number;
    close: number;
    params: Parameter[];
}

/** 사용자가 정한 새 시그니처. from 은 옛 인자 번호(없으면 새 인자) — 이름 대조로 짐작하지 않는다. */
export interface NewParameter {
    from?: number;
    type: string;
    name: string;
    defaultValue?: string;
    /** 새 인자를 호출부에 넣을 값 */
    callValue?: string;
}

export interface NewSignature { returnType: string; params: NewParameter[] }

const kSetTypeWord = new Set(['void', 'bool', 'char', 'wchar_t', 'char8_t', 'char16_t', 'char32_t', 'short', 'int', 'long', 'float',
    'double', 'signed', 'unsigned', 'auto', 'const', 'volatile', 'struct', 'class', 'enum', 'union', 'typename']);

export const normalizeType = (type: string): string =>
    type.replace(/\s+/g, ' ').replace(/ ?([*&<>,:()[\]]) ?/g, '$1').trim();

export function parseDeclarator(text: string, nameStart: number): Declarator | undefined {
    const masked = maskCode(text);
    let name = identifierAt(masked, nameStart);
    let i = nameStart + name.length;
    if (name === 'operator') {
        const symbol = /^\s*(\(\s*\)|\[\s*\]|[^\s(]+|\s*[\w:<>]+[\s*&]*)/.exec(masked.slice(i, i + 64))?.[0] ?? '';
        name += symbol;
        i += symbol.length;
    }
    i = skipSpace(masked, i);
    if (masked[i] === '<') i = skipSpace(masked, findClose(masked, i) + 1);
    if (masked[i] !== '(') return undefined;
    const close = findClose(masked, i);
    if (close < 0) return undefined;
    let spans = splitTopLevel(masked, i + 1, close);
    if (spans.length === 1 && masked.slice(...spans[0]) === 'void') spans = [];
    return { nameStart, name, open: i, close, params: spans.map(([s, e]) => parseParameter(text, masked, s, e)) };
}

function parseParameter(text: string, masked: string, start: number, end: number): Parameter {
    let equals = -1;
    for (let i = start; i < end; i++) {
        if ('([{<'.includes(masked[i])) {
            const close = findClose(masked, i);
            if (close > 0 && close < end) i = close;
        } else if (masked[i] === '=') {
            equals = i;
            break;
        }
    }
    const [, declEnd] = trimSpan(masked, start, equals < 0 ? end : equals);
    const declarator = text.slice(start, declEnd);
    const code = masked.slice(start, declEnd);
    const nameAt = findParameterName(code);
    const name = nameAt < 0 ? '' : identifierAt(code, nameAt);
    const type = nameAt < 0 ? declarator : (declarator.slice(0, nameAt).trimEnd() + declarator.slice(nameAt + name.length)).trim();
    return {
        start, end, declarator, type, name, nameAt, nameStart: nameAt < 0 ? -1 : start + nameAt,
        defaultValue: equals < 0 ? undefined : text.slice(skipSpace(text, equals + 1), end),
    };
}

function findParameterName(code: string): number {
    const pointer = /\(\s*(?:\w+::)*[*&]+\s*([A-Za-z_]\w*)/.exec(code);
    if (pointer) return pointer.index + pointer[0].length - pointer[1].length;
    const trimmed = code.replace(/(\s*\[[^\]]*\])+$/, '');
    const last = /[A-Za-z_]\w*$/.exec(trimmed);
    if (!last || kSetTypeWord.has(last[0])) return -1;
    const before = trimmed.slice(0, last.index).trimEnd();
    if (before === '' || before.endsWith('::')) return -1;
    return before.split(/\s+/).every(w => ['const', 'volatile', 'struct', 'class', 'enum', 'union', 'typename'].includes(w)) ? -1 : last.index;
}

/** 정의가 `Foo::bar` 처럼 한정돼 있으면 한정자 시작, 아니면 nameStart. */
export function qualifierStart(masked: string, nameStart: number): number {
    let i = nameStart;
    for (;;) {
        let j = i;
        while (j > 0 && /\s/.test(masked[j - 1])) j--;
        if (masked.slice(j - 2, j) !== '::') return i;
        j -= 2;
        while (j > 0 && /\s/.test(masked[j - 1])) j--;
        if (masked[j - 1] === '>') {
            let depth = 0;
            while (j > 0) {
                j--;
                if (masked[j] === '>') depth++;
                else if (masked[j] === '<' && --depth === 0) break;
            }
        }
        i = wordStart(masked, j);
    }
}

/** nameStart 의 이름을 담은 선언의 처음: 앞 선언(`;` · `{` · `}`)과 전처리 줄 뒤. clangd 의 심볼 범위는 `template <…>` · 특성을 뺀다. */
export function declarationHead(masked: string, nameStart: number): number {
    let start = Math.max(...[';', '{', '}'].map(c => masked.lastIndexOf(c, nameStart - 1))) + 1;
    const directives = [...masked.slice(start, nameStart).matchAll(/^[ \t]*#(?:[^\n]*\\\r?\n)*[^\n]*\n/gm)];
    const last = directives.pop();
    if (last) start += last.index + last[0].length;
    return skipSpace(masked, start);
}

/** nameStart 의 이름을 담은 선언의 `template <…>` 마다 꺾쇠 안쪽 [시작, 끝) */
export function templateHeads(masked: string, nameStart: number): [number, number][] {
    const heads: [number, number][] = [];
    const pattern = /\btemplate\s*</g;
    pattern.lastIndex = declarationHead(masked, nameStart);
    for (let m = pattern.exec(masked); m && m.index < nameStart; m = pattern.exec(masked)) {
        const open = pattern.lastIndex - 1;
        const close = findClose(masked, open);
        if (close < 0 || close > nameStart) break;
        heads.push([open + 1, close]);
        pattern.lastIndex = close;
    }
    return heads;
}

/** 인자 목록 `)` 뒤의 cv · ref · noexcept */
export const kTrailingQualifiers = /^(\s*(const\b|volatile\b|&&|&|noexcept\b(\s*\((?:[^()]|\([^()]*\))*\))?))*/;

/** 선언자와 그 뒤 */
export interface FunctionText {
    declarator: Declarator;
    /** `)` 뒤 cv · ref · noexcept 구간 */
    qualifiers: [number, number];
    hasBody: boolean;
}

/** nameStart 의 함수 선언 · 정의. 읽을 수 없으면 undefined */
export function readFunction(text: string, nameStart: number): FunctionText | undefined {
    const declarator = parseDeclarator(text, nameStart);
    if (!declarator) return undefined;
    const from = declarator.close + 1;
    const tail = maskCode(text).slice(from);
    return { declarator, qualifiers: [from, from + kTrailingQualifiers.exec(tail)![0].length], hasBody: /^[^;{]*\{/.test(tail) };
}

const kSpecifier = /^(?:virtual|static|inline|constexpr|consteval|explicit|friend|extern(?:\s*"[^"]*")?|__forceinline|FORCEINLINE)\b\s*/;

/** 반환 형식 원문의 [시작, 끝). 생성자처럼 없으면 undefined. 후행 반환 형식(`auto f() -> T`)은 `->` 뒤다. */
export function findReturnType(text: string, declStart: number, declarator: Declarator): [number, number] | undefined {
    const masked = maskCode(text);
    let [start, end] = trimSpan(masked, declStart, qualifierStart(masked, declarator.nameStart));
    for (;;) {
        const rest = masked.slice(start, end);
        let skip = kSpecifier.exec(rest)?.[0].length ?? 0;
        if (!skip && rest.startsWith('[[')) skip = rest.indexOf(']]') + 2;
        if (!skip && rest.startsWith('template')) skip = findClose(masked, start + rest.indexOf('<')) - start + 1;
        if (!skip) {
            // 내보내기 매크로(`MY_API int f()`): 대문자 낱말 뒤에 형식이 남을 때만 뗀다(`HRESULT f()` 는 형식이다)
            const macro = /^[A-Z][A-Z0-9_]+(?:\s*\([^()]*\))?\s+(?=[\w:])/.exec(rest);
            skip = macro?.[0].length ?? 0;
        }
        if (!skip) break;
        start = skipSpace(masked, start + skip);
    }
    if (start >= end) return undefined;
    if (masked.slice(start, end) !== 'auto') return [start, end];
    const tail = /^[^;{=]*?->\s*/.exec(masked.slice(declarator.close + 1));
    if (!tail) return [start, end];
    const from = declarator.close + 1 + tail[0].length;
    const stop = /\boverride\b|\bfinal\b|\brequires\b|[;{=]/.exec(masked.slice(from));
    return trimSpan(masked, from, stop ? from + stop.index : masked.length);
}

/** nested 에 있는 이름으로 시작하는 형식은 클래스 밖에서 한정해야 한다. */
export function qualifyNested(type: string, qualifier: string, nested: ReadonlySet<string>): string {
    return type.replace(/(?<![\w:])[A-Za-z_]\w*/g, word => (nested.has(word) ? `${qualifier}${word}` : word));
}

export interface RenderedParameter { declarator: string; defaultValue?: string }

export function renderParameter(old: Parameter | undefined, next: NewParameter, primary: Parameter | undefined,
    withNewDefault: boolean): RenderedParameter {
    if (!old || !primary) {
        const declarator = next.name ? `${next.type} ${next.name}` : next.type;
        return { declarator, defaultValue: withNewDefault ? next.defaultValue : undefined };
    }
    const typeChanged = normalizeType(next.type) !== normalizeType(primary.type);
    const nameChanged = next.name !== primary.name;
    const name = nameChanged ? next.name : old.name;
    let declarator = old.declarator;
    if (typeChanged) declarator = name ? `${next.type} ${name}` : next.type;
    else if (nameChanged && old.nameAt >= 0) declarator = (old.declarator.slice(0, old.nameAt) + name + old.declarator.slice(old.nameAt + old.name.length)).trim();
    else if (nameChanged) declarator = `${old.declarator} ${name}`;
    return { declarator, defaultValue: old.defaultValue };
}

/** 기본값은 뒤쪽 인자가 모두 기본값을 가질 때만 남길 수 있다(순서를 바꾸면 앞으로 온 기본값은 뗀다. 호출부는 planCall 이 값을 채운다). */
export function joinDefaults(params: RenderedParameter[]): string[] {
    let trailing = true;
    const items: string[] = [];
    for (let i = params.length - 1; i >= 0; i--) {
        const { declarator, defaultValue } = params[i];
        trailing &&= defaultValue !== undefined;
        items[i] = trailing ? `${declarator} = ${defaultValue}` : declarator;
    }
    return items;
}

/** 원래 목록의 괄호 안 공백 · 줄바꿈 모양을 지킨다. */
export function renderList(text: string, open: number, close: number, items: string[], spans: { start: number; end: number }[]): string {
    if (items.length === 0) return `${text[open]}${text[close]}`;
    const lead = spans.length ? text.slice(open + 1, spans[0].start) : (/^\s/.test(text[open + 1]) ? ' ' : '');
    const tail = spans.length ? text.slice(spans[spans.length - 1].end, close) : lead;
    const gap = spans.length > 1 ? text.slice(spans[0].end, spans[1].start) : ', ';
    return `${text[open]}${lead}${items.join(gap.includes('\n') ? gap : ', ')}${tail}${text[close]}`;
}

export type CallPlan = { args: (number | string)[] } | { unresolved: string };

/**
 * 호출 하나의 새 인자 목록. 숫자는 옛 인자 번호, 문자열은 새로 넣을 글.
 * oldDefaults 는 선언의 기본값, count 는 이 호출이 넘긴 인자 수.
 */
export function planCall(count: number, oldDefaults: (string | undefined)[], params: NewParameter[]): CallPlan {
    const items: ({ value: number | string; optional: boolean } | { fill: string | undefined; name: string })[] = params.map(p => {
        if (p.from !== undefined && p.from < count) return { value: p.from, optional: false };
        const fill = p.from !== undefined ? oldDefaults[p.from] : p.defaultValue;
        if (p.from === undefined && p.callValue) return { value: p.callValue, optional: false };
        return { fill, name: p.name || p.type };
    });
    let last = items.length - 1;
    while (last >= 0 && 'fill' in items[last] && (items[last] as { fill?: string }).fill !== undefined) last--;
    const args: (number | string)[] = [];
    for (let i = 0; i <= last; i++) {
        const item = items[i];
        if ('value' in item) args.push(item.value);
        else if (item.fill !== undefined) args.push(item.fill);
        else return { unresolved: `인자 '${item.name}' 에 넣을 값이 없습니다` };
    }
    return { args };
}
