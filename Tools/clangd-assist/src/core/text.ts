// C++ 글을 다루는 순수 함수. VS Code · clangd 를 모른다.
// 파서가 아니다: 선언 · 인자 · 초기화 목록의 괄호와 쉼표만 센다. 뜻(형식 · 참조)은 clangd 가 답한다.

/** LSP 위치. character 는 UTF-16 단위라 JS 문자열 색인과 같다. */
export interface Position { line: number; character: number }
export interface Range { start: Position; end: Position }

export class Lines {
    private readonly starts: number[] = [0];

    constructor(readonly text: string) {
        for (let i = 0; i < text.length; i++) {
            if (text[i] === '\n') this.starts.push(i + 1);
        }
    }

    offsetAt(p: Position): number {
        if (p.line >= this.starts.length) return this.text.length;
        return Math.min(this.starts[p.line] + p.character, this.text.length);
    }

    positionAt(offset: number): Position {
        let low = 0;
        let high = this.starts.length - 1;
        while (low < high) {
            const mid = (low + high + 1) >> 1;
            if (this.starts[mid] <= offset) low = mid;
            else high = mid - 1;
        }
        return { line: low, character: offset - this.starts[low] };
    }

    rangeOf(start: number, end: number): Range {
        return { start: this.positionAt(start), end: this.positionAt(end) };
    }

    indentAt(offset: number): string {
        const start = this.starts[this.positionAt(offset).line];
        return /^[ \t]*/.exec(this.text.slice(start))![0];
    }
}

export const eolOf = (text: string): string => (text.includes('\r\n') ? '\r\n' : '\n');

export const hasMixedEol = (text: string): boolean => text.includes('\r\n') && /(?<!\r)\n/.test(text);

/** 이보다 짧은 글은 다시 가려도 싸서 두지 않는다(짧은 조각이 문서를 밀어내지 않게). */
const MASK_CACHE_MIN_LENGTH = 4096;
const MASK_CACHE_SIZE = 8;
const maskCache = new Map<string, string>();

/**
 * 주석과 문자열 · 문자 리터럴 속을 공백으로 지운 같은 길이의 글. 괄호와 쉼표를 셀 때 쓴다.
 * 기능 하나가 같은 문서를 참조마다 · 선언마다 가리므로 최근 문서 몇 개의 결과를 둔다(91 KB 문서 한 번에 5 ms).
 */
export function maskCode(text: string): string {
    if (text.length < MASK_CACHE_MIN_LENGTH) return maskUncached(text);
    let masked = maskCache.get(text);
    if (masked === undefined) {
        masked = maskUncached(text);
        if (maskCache.size >= MASK_CACHE_SIZE) maskCache.delete(maskCache.keys().next().value!);
    } else {
        // 다시 넣어 가장 최근으로 옮긴다(Map 은 넣은 순서로 돈다)
        maskCache.delete(text);
    }
    maskCache.set(text, masked);
    return masked;
}

/** 주석만 공백으로 지운 같은 길이의 글. 원문 조각을 한 줄로 옮겨 적을 때 쓴다(`//` 가 뒤를 삼키지 않게). */
export const blankComments = (text: string): string => maskUncached(text, true);

function maskUncached(text: string, keepLiterals = false): string {
    const out = text.split('');
    const blank = (from: number, to: number): void => {
        for (let i = from; i < to && i < out.length; i++) {
            if (out[i] !== '\n' && out[i] !== '\r') out[i] = ' ';
        }
    };
    let i = 0;
    while (i < text.length) {
        const c = text[i];
        const next = text[i + 1];
        if (c === '/' && next === '/') {
            let end = text.indexOf('\n', i);
            if (end < 0) end = text.length;
            blank(i, end);
            i = end;
        } else if (c === '/' && next === '*') {
            let end = text.indexOf('*/', i + 2);
            end = end < 0 ? text.length : end + 2;
            blank(i, end);
            i = end;
        } else if (c === '"' && /(?:^|[^\w])(?:u8|[uUL])?R$/.test(text.slice(Math.max(0, i - 4), i))) {
            const open = text.indexOf('(', i);
            const close = text.indexOf(`)${text.slice(i + 1, open)}"`, open);
            const end = close < 0 ? text.length : close + open - i + 1;
            if (!keepLiterals) blank(i + 1, end - 1);
            i = end;
        } else if (c === '"' || (c === '\'' && !isDigitSeparator(text, i))) {
            let end = i + 1;
            while (end < text.length && text[end] !== c && text[end] !== '\n') end += text[end] === '\\' ? 2 : 1;
            if (!keepLiterals) blank(i + 1, end);
            i = end + 1;
        } else {
            i++;
        }
    }
    return out.join('');
}

function isDigitSeparator(text: string, i: number): boolean {
    return /(?:^|[^\w.'])\.?\d[\w.']*$/.test(text.slice(Math.max(0, i - 40), i));
}

const CLOSER: Record<string, string> = { '(': ')', '{': '}', '[': ']', '<': '>' };

/** masked[open] 의 짝. 없으면 -1. `<` 는 `->` · `>=` 를 닫기로 세지 않는다. */
export function findClose(masked: string, open: number): number {
    const opener = masked[open];
    const closer = CLOSER[opener];
    let depth = 0;
    let paren = 0;
    for (let i = open; i < masked.length; i++) {
        const c = masked[i];
        if (opener === '<') {
            if (c === '(' || c === '{' || c === '[') paren++;
            else if (c === ')' || c === '}' || c === ']') {
                if (paren === 0) return -1;
                paren--;
            } else if (c === ';') return -1;
            if (paren > 0) continue;
            if (c === '>' && masked[i - 1] === '-') continue;
        }
        if (c === opener) depth++;
        else if (c === closer && --depth === 0) return i;
    }
    return -1;
}

export function skipSpace(masked: string, i: number): number {
    while (i < masked.length && /\s/.test(masked[i])) i++;
    return i;
}

export function trimSpan(masked: string, start: number, end: number): [number, number] {
    while (start < end && /\s/.test(masked[start])) start++;
    while (end > start && /\s/.test(masked[end - 1])) end--;
    return [start, end];
}

/**
 * masked[start, end) 를 가장 바깥 쉼표로 나눈 조각(앞뒤 공백 제외).
 * `<` 는 식별자에 붙어 있고 짝 `>` 안에 형식처럼 생긴 글만 있을 때 템플릿 인자로 본다.
 * shortcut: `a<b, c>d` 처럼 붙여 쓴 비교 둘은 템플릿으로 읽는다. 걸리면 AST 로 인자 범위를 받는다.
 */
export function splitTopLevel(masked: string, start: number, end: number): [number, number][] {
    const parts: [number, number][] = [];
    let from = start;
    for (let i = start; i < end; i++) {
        const c = masked[i];
        if (c === '(' || c === '{' || c === '[' || (c === '<' && /\w/.test(masked[i - 1] ?? ''))) {
            const close = findClose(masked, i);
            if (close > 0 && close < end && (c !== '<' || /^[\w\s:,*&.<>()[\]]*$/.test(masked.slice(i + 1, close)))) i = close;
        } else if (c === ',') {
            parts.push(trimSpan(masked, from, i));
            from = i + 1;
        }
    }
    const last = trimSpan(masked, from, end);
    if (last[0] < last[1] || parts.length > 0) parts.push(last);
    return parts;
}

/**
 * 목록 괄호 [open, close] 안에서 항목(spans) 밖에 주석이 있는가. 목록을 다시 쓰면 그 주석이 사라진다.
 * shortcut: 주석을 항목에 붙여 옮기지 않고 거절한다. 인자에 주석 다는 코드에서 자주 걸리면 붙여 옮긴다.
 */
export function hasLooseComment(text: string, open: number, close: number, spans: { start: number; end: number }[]): boolean {
    let from = open + 1;
    for (const { start, end } of [...spans, { start: close, end: close }]) {
        if (/\/[/*]/.test(text.slice(from, start))) return true;
        from = end;
    }
    return false;
}

/**
 * 괄호 안쪽에 공백을 둔다(`f(int a)` → `f( int a )`). 빈 괄호는 그대로. clangd 가 준 선언 글을 이 저장소 서식(SpacesInParentheses)으로 맞출 때 쓴다.
 */
export function padParens(text: string): string {
    const masked = maskCode(text);
    let out = '';
    for (let i = 0; i < text.length; i++) {
        if (masked[i] === '(') {
            const inner = skipSpace(masked, i + 1);
            out += masked[inner] === ')' ? '(' : '( ';
            i = inner - 1;
        } else if (masked[i] === ')' && !out.endsWith('(')) {
            out = `${out.trimEnd()} )`;
        } else {
            out += text[i];
        }
    }
    return out;
}

/** 줄바꿈과 잇단 공백을 공백 하나로. 문자열 · 문자 리터럴 속은 그대로 둔다. */
export const squash = (code: string): string =>
    code.replace(/R"([^(\s]*)\([\s\S]*?\)\1"|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\\s])*'|\s+/g, found => (/^\s/.test(found) ? ' ' : found)).trim();

export function identifierAt(masked: string, offset: number): string {
    return /^~?[A-Za-z_]\w*/.exec(masked.slice(offset, offset + 256))?.[0] ?? '';
}
