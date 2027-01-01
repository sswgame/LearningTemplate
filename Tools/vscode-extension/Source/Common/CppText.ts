// C++ · HLSL 글을 다루는 순수 함수. VS Code · clangd 를 모른다.
// 파서가 아니다: 주석 · 리터럴 · 괄호 · 쉼표만 가른다. 뜻(형식 · 참조)은 clangd 가 답한다.

/** LSP 위치. character 는 UTF-16 단위라 JS 문자열 색인과 같다. */
export interface Position { line: number; character: number }
export interface Range { start: Position; end: Position }

export class Lines {
    private readonly starts: number[] = [0];

    constructor(readonly text: string) {
        for (let i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1)) this.starts.push(i + 1);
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

const kNewLine = 10;
const kCarriageReturn = 13;
const kDoubleQuote = 34;
const kSingleQuote = 39;
const kStar = 42;
const kPlus = 43;
const kMinus = 45;
const kDot = 46;
const kSlash = 47;
const kBackslash = 92;
/** 원시 문자열 접두사(`R` 앞의 인코딩 접두사 포함) */
const kSetRawPrefix = new Set(['R', 'LR', 'uR', 'UR', 'u8R']);

const isDigitCode = (code: number): boolean => code >= 48 && code <= 57;
const isIdentifierCode = (code: number): boolean => isDigitCode(code) || (code >= 65 && code <= 90) || (code >= 97 && code <= 122) || code === 95 || code > 127;

/** 주석이나 리터럴 하나의 자리. 리터럴의 속은 [innerStart, innerEnd) 이고 주석은 전체와 같다. */
export interface CppSpan {
    type: 'lineComment' | 'blockComment' | 'literal';
    start: number;
    end: number;
    innerStart: number;
    innerEnd: number;
}

/** at 의 `\` 가 줄 잇기면 줄바꿈 뒤 자리, 아니면 -1 */
function skipLineSplice(text: string, at: number): number {
    const next = text.charCodeAt(at + 1) === kCarriageReturn ? at + 2 : at + 1;
    return text.charCodeAt(next) === kNewLine ? next + 1 : -1;
}

/** `//` 주석의 끝(줄바꿈 자리). `\` 로 이은 줄은 이어서 주석이다. */
function findLineCommentEnd(text: string, start: number): number {
    for (let from = start; ;) {
        const end = text.indexOf('\n', from);
        if (end < 0) return text.length;
        const last = text.charCodeAt(end - 1) === kCarriageReturn ? end - 2 : end - 1;
        if (last < start + 2 || text.charCodeAt(last) !== kBackslash) return end;
        from = end + 1;
    }
}

/** 따옴표 리터럴의 속이 끝나는 자리. 닫히지 않으면 그 줄 끝이라 한 줄의 오타가 파일 끝까지 삼키지 않는다. */
function findQuotedEnd(text: string, open: number, quote: number): number {
    let i = open + 1;
    while (i < text.length) {
        const code = text.charCodeAt(i);
        if (code === quote || code === kNewLine) return i;
        if (code !== kBackslash) i++;
        else {
            const spliced = skipLineSplice(text, i);
            i = spliced < 0 ? i + 2 : spliced;
        }
    }
    return text.length;
}

/** pp-number 의 끝. 자릿수 구분자 `'` 와 지수 부호(`1e+5`)까지 한 토큰이다. */
function findNumberEnd(text: string, start: number): number {
    let i = start + 1;
    for (; ;) {
        const code = text.charCodeAt(i);
        const previous = text.charCodeAt(i - 1) | 32;
        if (isIdentifierCode(code) || code === kDot) i++;
        else if (code === kSingleQuote && isIdentifierCode(text.charCodeAt(i + 1))) i += 2;
        else if ((code === kPlus || code === kMinus) && (previous === 101 || previous === 112)) i++;
        else return i;
    }
}

/**
 * 글의 주석과 문자열 · 문자 리터럴을 차례로 찾는다. 주석 가리기 · 접기 · 매크로 읽기가 모두 이것 하나로 글을 가른다.
 * `1'000` 의 `'` 는 리터럴이 아니고, 원시 문자열 구분자는 표준의 16 자까지다.
 */
export function scanSpans(text: string): CppSpan[] {
    const spans: CppSpan[] = [];
    const length = text.length;
    let i = 0;
    while (i < length) {
        const code = text.charCodeAt(i);
        const start = i;
        if (code === kSlash) {
            const next = text.charCodeAt(i + 1);
            if (next === kSlash) {
                i = findLineCommentEnd(text, start);
                spans.push({ type: 'lineComment', start, end: i, innerStart: start, innerEnd: i });
            } else if (next === kStar) {
                const close = text.indexOf('*/', i + 2);
                i = close < 0 ? length : close + 2;
                spans.push({ type: 'blockComment', start, end: i, innerStart: start, innerEnd: i });
            } else i++;
        } else if (code === kDoubleQuote || code === kSingleQuote) {
            const innerEnd = findQuotedEnd(text, i, code);
            i = text.charCodeAt(innerEnd) === code ? innerEnd + 1 : innerEnd;
            spans.push({ type: 'literal', start, end: i, innerStart: start + 1, innerEnd });
        } else if (isDigitCode(code) || (code === kDot && isDigitCode(text.charCodeAt(i + 1)))) {
            i = findNumberEnd(text, i);
        } else if (isIdentifierCode(code)) {
            do i++; while (isIdentifierCode(text.charCodeAt(i)));
            if (text.charCodeAt(i) !== kDoubleQuote || !kSetRawPrefix.has(text.slice(start, i))) continue;
            const delimiter = /^"([^\s\\()]{0,16})\(/.exec(text.slice(i, i + 18))?.[1];
            if (delimiter === undefined) continue;
            const innerStart = i + 1;
            const close = text.indexOf(`)${delimiter}"`, innerStart);
            const innerEnd = close < 0 ? length : close + delimiter.length + 1;
            i = Math.min(innerEnd + 1, length);
            spans.push({ type: 'literal', start, end: i, innerStart, innerEnd });
        } else i++;
    }
    return spans;
}

/** 이보다 짧은 글은 다시 가려도 싸서 두지 않는다(짧은 조각이 문서를 밀어내지 않게). */
const kMaskCacheMinLength = 4096;
const kMaskCacheSize = 8;
const s_maskCache = new Map<string, string>();

/**
 * 주석과 문자열 · 문자 리터럴 속을 공백으로 지운 같은 길이의 글. 괄호와 쉼표를 셀 때 쓴다.
 * 기능 하나가 같은 문서를 참조마다 · 선언마다 가리므로 최근 문서 몇 개의 결과를 둔다(91 KB 문서 한 번에 5 ms).
 */
export function maskCode(text: string): string {
    if (text.length < kMaskCacheMinLength) return blankSpans(text, scanSpans(text));
    let masked = s_maskCache.get(text);
    if (masked === undefined) {
        masked = blankSpans(text, scanSpans(text));
        if (s_maskCache.size >= kMaskCacheSize) s_maskCache.delete(s_maskCache.keys().next().value!);
    } else {
        // 다시 넣어 가장 최근으로 옮긴다(Map 은 넣은 순서로 돈다)
        s_maskCache.delete(text);
    }
    s_maskCache.set(text, masked);
    return masked;
}

/** 주석만 공백으로 지운 같은 길이의 글. 원문 조각을 한 줄로 옮겨 적을 때 쓴다(`//` 가 뒤를 삼키지 않게). */
export const blankComments = (text: string): string => blankSpans(text, scanSpans(text).filter(span => span.type !== 'literal'));

/** 줄바꿈은 남겨, 지운 글의 자리와 줄 번호가 원문과 같다. */
export const blankText = (text: string): string => text.replace(/[^\r\n]+/g, found => ' '.repeat(found.length));

function blankSpans(text: string, spans: CppSpan[]): string {
    const chunks: string[] = [];
    let from = 0;
    for (const { innerStart, innerEnd } of spans) {
        chunks.push(text.slice(from, innerStart), blankText(text.slice(innerStart, innerEnd)));
        from = innerEnd;
    }
    chunks.push(text.slice(from));
    return chunks.join('');
}

const kCloser: Record<string, string> = { '(': ')', '{': '}', '[': ']', '<': '>' };

/** masked[open] 의 짝. 없으면 -1. `<` 는 `->` · `>=` 를 닫기로 세지 않는다. */
export function findClose(masked: string, open: number): number {
    const opener = masked[open];
    const closer = kCloser[opener];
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

/** offset 을 담거나 offset 에서 끝나는 낱말의 시작. 낱말이 없으면 offset */
export function wordStart(text: string, offset: number): number {
    let start = offset;
    while (start > 0 && /\w/.test(text[start - 1])) start--;
    return start;
}

/** end 에서 끝나는 선언 · 식의 뒤 `;` 까지 넓힌 끝. `;` 가 없으면 end */
export const statementEnd = (text: string, end: number): number => end + (/^\s*;/.exec(text.slice(end))?.[0].length ?? 0);

export function identifierAt(masked: string, offset: number): string {
    return /^~?[A-Za-z_]\w*/.exec(masked.slice(offset, offset + 256))?.[0] ?? '';
}

/** offset 이 전처리 지시문(`#define` 과 그 `\` 연속 줄 포함) 안인가. 매크로 정의 몸통의 글은 호출이 아니다. */
export function isInPreprocessorDirective(text: string, offset: number): boolean {
    let start = text.lastIndexOf('\n', offset - 1) + 1;
    while (start > 0 && /\\\r?\n$/.test(text.slice(Math.max(0, start - 3), start))) start = text.lastIndexOf('\n', start - 2) + 1;
    return /^[ \t]*#/.test(text.slice(start, start + 256));
}

export interface MacroCall { macroName: string; listArgument: string[]; lineNumber: number }

/** callRe(`g`, 첫 묶음이 매크로 이름, `(` 로 끝남)에 맞는 매크로 호출과 그 인자 글(주석은 지움). 줄 번호는 1 부터다. */
export function findMacroCalls(text: string, callRe: RegExp): MacroCall[] {
    const masked = maskCode(text);
    const blanked = blankComments(text);
    const lines = new Lines(text);
    const calls: MacroCall[] = [];
    callRe.lastIndex = 0;
    for (let match = callRe.exec(masked); match !== null; match = callRe.exec(masked)) {
        const open = match.index + match[0].length - 1;
        const close = isInPreprocessorDirective(masked, match.index) ? -1 : findClose(masked, open);
        if (close < 0) continue;
        calls.push({
            macroName: match[1],
            listArgument: splitTopLevel(masked, open + 1, close).map(([start, end]) => blanked.slice(start, end)),
            lineNumber: lines.positionAt(match.index).line + 1,
        });
        callRe.lastIndex = close;
    }
    return calls;
}

/** 리터럴 한 개를 읽은 결과의 종류. 읽지 못한 글은 버리지 않고 Expression 이라 부르는 쪽이 "모른다" 를 보일 수 있다. */
export enum LiteralType { Boolean = 'bool', Integer = 'int', Float = 'float', String = 'string', Expression = 'expression' }

const kMapSimpleEscape = new Map([['n', '\n'], ['t', '\t'], ['r', '\r'], ['0', '\0'], ['a', '\x07'], ['b', '\b'], ['f', '\f'], ['v', '\v']]);

const decodeStringBody = (body: string): string =>
    body.replace(/\\(?:x([0-9A-Fa-f]{1,2})|u([0-9A-Fa-f]{4})|U([0-9A-Fa-f]{8})|([\s\S]|$))/g, (_, hex, short, long, simple) =>
        (simple === undefined ? String.fromCodePoint(parseInt(hex ?? short ?? long, 16)) : kMapSimpleEscape.get(simple) ?? simple));

/** 이어 붙은 문자열 리터럴(`"a" "b"`, 줄을 넘어도 된다)을 푼 글. 글 전체가 문자열 리터럴이 아니면 null. */
export function parseStringLiteralSequence(text: string): string | null {
    const pieces: string[] = [];
    let rest = text;
    for (let match; (match = /^\s*(?:u8|u|U|L)?"((?:\\.|[^"\\\r\n])*)"/.exec(rest)) !== null; rest = rest.slice(match[0].length)) pieces.push(decodeStringBody(match[1]));
    return pieces.length === 0 || rest.trim() !== '' ? null : pieces.join('');
}

/** 리터럴 하나. 정수 · 실수의 값은 접미사 `u` · `f` 를 뗀 글이고 문자열은 푼 글이다. */
export function parseLiteral(text: string): { type: LiteralType; value: string } {
    const trimmed = text.trim();
    if (trimmed === 'true' || trimmed === 'false') return { type: LiteralType.Boolean, value: trimmed };
    if (/^[+-]?\d+[uUlL]*$/.test(trimmed)) return { type: LiteralType.Integer, value: trimmed.replace(/[uUlL]+$/, '') };
    if (/^[+-]?(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?[fFlL]?$/.test(trimmed)) return { type: LiteralType.Float, value: trimmed.replace(/[fFlL]$/, '') };
    const value = parseStringLiteralSequence(trimmed);
    return value === null ? { type: LiteralType.Expression, value: trimmed } : { type: LiteralType.String, value };
}

/** 형식 글에서 공백과 맨 앞의 `::` 를 뗀다. */
export const normalizeTypeName = (typeText: string): string => typeText.replace(/\s+/g, '').replace(/^::/, '');

/** 적힌 형식 이름이 declaredName 을 가리키는가. 이름공간 안의 소스는 앞 이름공간을 떼고 적는다(`ns::Name` 을 `Name` 으로). */
export const isSameTypeName = (writtenName: string, declaredName: string): boolean => writtenName === declaredName || declaredName.endsWith(`::${writtenName}`);
