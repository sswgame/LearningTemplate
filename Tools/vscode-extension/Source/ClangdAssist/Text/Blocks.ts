// `#if` 구간과 `{ … }` 구간에서 줄을 넣을 자리(순수 함수).
import type { OffsetEdit } from './Edits';
import { eolOf, Lines, maskCode } from '../../Common/CppText';

/** 전처리 줄 하나(줄 잇기 `\` 까지) */
const kDirective = /^[ \t]*#[ \t]*(\w*)(?:[^\n]*\\\r?\n)*[^\n]*\n?/gm;

interface Conditional { start: number; end: number; bodyStart: number; bodyEnd: number; hasBranches: boolean }

/** 파일의 `#if … #endif` 구간. 코드 전체를 감싼 것(include guard · 파일 하나를 통째로 끄는 `#if`)은 조건으로 세지 않는다. */
export class Conditionals {
    private readonly spans: Conditional[] = [];
    /** 코드를 넣어도 되는 파일의 처음과 끝: include guard 가 있으면 그 안쪽 */
    readonly body: { start: number; end: number };

    constructor(text: string) {
        const masked = maskCode(text);
        const open: Conditional[] = [];
        const close = (at: number, end: number): void => {
            const span = open.pop();
            if (span) this.spans.push({ ...span, bodyEnd: at, end });
        };
        let code = '';
        let from = 0;
        for (const match of masked.matchAll(kDirective)) {
            const end = match.index + match[0].length;
            code += masked.slice(from, match.index) + match[0].replace(/[^\n]/g, ' ');
            from = end;
            if (/^if/.test(match[1])) open.push({ start: match.index, bodyStart: end, bodyEnd: end, end, hasBranches: false });
            else if (/^el/.test(match[1]) && open.length) open[open.length - 1].hasBranches = true;
            else if (match[1] === 'endif') close(match.index, end);
        }
        code += masked.slice(from);
        while (open.length) close(text.length, text.length);

        const whole = this.spans.find(s => !s.hasBranches && s.bodyEnd < s.end
            && code.slice(0, s.start).trim() === '' && code.slice(s.end).trim() === '' && code.slice(s.start, s.end).trim() !== '');
        if (!whole) {
            this.body = { start: 0, end: text.length };
            return;
        }
        // 이보다 바깥의 조건도 코드 전체를 감싼다
        this.spans = this.spans.filter(s => s.hasBranches || s.start > whole.start || s.end < whole.end);
        const guard = /^[ \t]*#[ \t]*ifndef[ \t]+(\w+)/.exec(masked.slice(whole.start))?.[1];
        const define = guard && new RegExp(`^\\s*#[ \\t]*define[ \\t]+${guard}\\b[^\\n]*\\n?`).exec(masked.slice(whole.bodyStart));
        this.body = { start: whole.bodyStart + (define ? define[0].length : 0), end: whole.bodyEnd };
    }

    /** offset 을 담는 가장 안쪽 조건의 시작. 조건 밖이면 undefined */
    at(offset: number): number | undefined {
        const inside = this.spans.filter(s => s.start <= offset && offset < s.end);
        return inside.length ? Math.max(...inside.map(s => s.start)) : undefined;
    }
}

/** lineStart 앞이 빈 줄 · 여는 중괄호 · 파일 처음이 아니면 빈 줄 하나를 둘 줄바꿈 */
export function gapBefore(text: string, lineStart: number): string {
    const previous = text.slice(text.lastIndexOf('\n', lineStart - 2) + 1, lineStart);
    return lineStart === 0 || previous.trim() === '' || /\{\s*$/.test(previous) ? '' : eolOf(text);
}

/**
 * token(닫는 중괄호 · 접근 지정자 · 선언의 처음) 앞에 줄들(줄마다 줄바꿈으로 끝난다)을 넣는다.
 * token 이 줄의 첫 글이면 그 줄 앞에, 아니면(`namespace g { struct S {}; }`) 줄을 끊고 token 바로 앞에 넣는다.
 */
export function linesBefore(text: string, token: number, lines: string, spaced = false): OffsetEdit {
    const lineStart = text.lastIndexOf('\n', token - 1) + 1;
    if (text.slice(lineStart, token).trim() === '') {
        return { start: lineStart, end: lineStart, newText: `${spaced ? gapBefore(text, lineStart) : ''}${lines}` };
    }
    let start = token;
    while (/[ \t]/.test(text[start - 1])) start--;
    return { start, end: token, newText: eolOf(text) + lines + new Lines(text).indentAt(token) };
}

/** 여는 중괄호 뒤에서 줄을 넣을 자리. 그 줄에 글이 이어지면(한 줄 namespace) 중괄호 바로 뒤이고 줄을 끊어야 한다. */
export function afterOpen(text: string, open: number): { at: number; broken: boolean } {
    const rest = /^[ \t]*(?:\/\/[^\n]*)?\n/.exec(text.slice(open + 1).replace(/\r\n/g, ' \n'));
    return rest ? { at: open + 1 + rest[0].length, broken: false } : { at: open + 1, broken: true };
}
