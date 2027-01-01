// 생성자 초기화 목록 읽기 · 다시 쓰기(순수 함수).
import { eolOf, findClose, Lines, maskCode, skipSpace } from '../../Common/CppText';
import type { OffsetEdit } from './Edits';
import { parseDeclarator, Declarator } from './Signature';

export interface Style {
    listStyle: 'leadingComma' | 'trailingComma';
    bracket: 'brace' | 'paren';
    padInside: boolean;
    indentUnit: string;
}

export const kDefaultStyle: Style = { listStyle: 'leadingComma', bracket: 'brace', padInside: true, indentUnit: '    ' };

export interface Initializer {
    /** 한정 · 템플릿 인자를 뗀 이름 */
    name: string;
    text: string;
    /** 항목 앞의 주석 줄 */
    before: string[];
    /** 같은 줄 뒤 주석 */
    after: string;
}

export interface Constructor {
    declarator: Declarator;
    /** `;` 선언만 · `= default/delete` · 본문 있음 */
    type: 'declaration' | 'defaulted' | 'definition';
    /** 선언자(noexcept 등 포함) 끝 */
    headEnd: number;
    /** 본문 `{` 또는 `try` */
    bodyStart: number;
    entries: Initializer[];
    /** 어느 항목에도 붙지 않는 본문 앞 주석. 정렬해도 목록 끝에 남는다 */
    tail: string[];
    hasPreprocessor: boolean;
}

export const simpleName = (name: string): string => name.replace(/<.*$/s, '').split('::').pop()!.trim();

export function wrapValue(name: string, value: string, style: Style): string {
    const [open, close] = style.bracket === 'brace' ? ['{', '}'] : ['(', ')'];
    const pad = style.padInside && value !== '' ? ' ' : '';
    return `${name}${open}${pad}${value}${pad}${close}`;
}

/** nameStart 는 생성자 이름(`Foo::Foo` 면 뒤의 것)의 위치. 읽을 수 없으면 undefined. */
export function parseConstructor(text: string, nameStart: number): Constructor | undefined {
    const masked = maskCode(text);
    const declarator = parseDeclarator(text, nameStart);
    if (!declarator) return undefined;
    let i = declarator.close + 1;
    let headEnd = i;
    for (;;) {
        i = skipSpace(masked, i);
        const c = masked[i];
        if (c === undefined) return undefined;
        if (c === ';' || c === '=') {
            return { declarator, type: c === ';' ? 'declaration' : 'defaulted', headEnd, bodyStart: i, entries: [], tail: [], hasPreprocessor: false };
        }
        if (c === '{' || (c === ':' && masked[i + 1] !== ':') || /^try\b/.test(masked.slice(i, i + 4))) break;
        const word = /^\w+/.exec(masked.slice(i, i + 256))?.[0];
        if (word) i += word.length;
        else if (c === '(' || c === '[') {
            const close = findClose(masked, i);
            if (close < 0) return undefined;
            i = close + 1;
        } else i++;
        headEnd = i;
    }
    if (/^try\b/.test(masked.slice(i, i + 4))) {
        const afterTry = skipSpace(masked, i + 3);
        if (masked[afterTry] === ':') return undefined;   // function-try-block 의 초기화 목록은 건드리지 않는다
    }
    const entries: Initializer[] = [];
    let tail: string[] = [];
    let hasPreprocessor = false;
    if (masked[i] === ':') {
        let start = skipSpace(masked, i + 1);
        let before = commentsIn(text.slice(headEnd, start));
        for (;;) {
            let j = start;
            while (j < masked.length && masked[j] !== '(' && masked[j] !== '{') {
                if (masked[j] === '<') {
                    const close = findClose(masked, j);
                    if (close < 0) return undefined;
                    j = close + 1;
                } else if (masked[j] === ';' || masked[j] === '}') return undefined;
                else j++;
            }
            const close = findClose(masked, j);
            if (close < 0) return undefined;
            let end = close + 1;
            const pack = skipSpace(masked, end);
            if (masked.startsWith('...', pack)) end = pack + 3;
            const name = masked.slice(start, j).trim();
            const separator = skipSpace(masked, end);
            const comma = masked[separator] === ',';
            const next = comma ? skipSpace(masked, separator + 1) : separator;
            if (!comma && masked[next] !== '{') return undefined;
            // 항목과 같은 줄의 주석은 그 항목에, 다음 줄부터는 다음 항목(마지막이면 목록 끝)에 붙는다.
            // 줄바꿈 없이 이어 쓴 `a, /* b */ b` 는 쉼표로 가른다
            const gap = text.slice(end, next);
            const newline = gap.indexOf('\n');
            const cut = newline >= 0 ? newline : comma ? separator - end : gap.length;
            entries.push({ name: simpleName(name), text: text.slice(start, end), before, after: commentsIn(gap.slice(0, cut)).join(' ') });
            before = commentsIn(gap.slice(cut));
            if (!comma) {
                i = next;
                tail = before;
                break;
            }
            start = next;
        }
        hasPreprocessor = /^[ \t]*#/m.test(masked.slice(headEnd, i));
    } else {
        tail = commentsIn(text.slice(headEnd, i));
    }
    return { declarator, type: 'definition', headEnd, bodyStart: i, entries, tail, hasPreprocessor };
}

function commentsIn(gap: string): string[] {
    return gap.match(/\/\/[^\r\n]*|\/\*[\s\S]*?\*\//g) ?? [];
}

/** 생성자의 초기화 목록을 entries 로 다시 쓰는 편집. */
export function renderInitializerList(text: string, ctor: Constructor, entries: Initializer[], style: Style): OffsetEdit {
    const eol = eolOf(text);
    const indent = new Lines(text).indentAt(ctor.declarator.nameStart);
    const inner = indent + style.indentUnit;
    const lines: string[] = [];
    entries.forEach((entry, index) => {
        for (const comment of entry.before) lines.push(`${inner}${comment}`);
        const after = entry.after ? ` ${entry.after}` : '';
        if (style.listStyle === 'leadingComma') {
            lines.push(`${inner}${index === 0 ? ':' : ','} ${entry.text}${after}`);
        } else {
            const comma = index + 1 < entries.length ? ',' : '';
            lines.push(`${index === 0 ? inner : inner + '  '}${index === 0 ? ': ' : ''}${entry.text}${comma}${after}`);
        }
    });
    for (const comment of ctor.tail) lines.push(`${inner}${comment}`);
    return { start: ctor.headEnd, end: ctor.bodyStart, newText: `${eol}${lines.join(eol)}${eol}${indent}` };
}

export type ListResult = { entries: Initializer[] } | { refused: string };

/**
 * order(기반 클래스 → 멤버 선언 순서)로 정렬한다. 모르는 항목이 있으면 거절한다.
 * 이미 순서가 맞으면 undefined.
 */
export function sortEntries(entries: Initializer[], order: string[]): ListResult | undefined {
    const unknown = entries.find(e => !order.includes(e.name));
    if (unknown) return { refused: `초기화 항목 '${unknown.name}' 이 기반 클래스 · 멤버 목록에 없습니다` };
    const sorted = [...entries].sort((a, b) => order.indexOf(a.name) - order.indexOf(b.name));
    return sorted.every((e, i) => e === entries[i]) ? undefined : { entries: sorted };
}

/** 빠진 항목을 선언 순서 자리에 끼운다. 있던 항목의 순서는 바꾸지 않는다. */
export function insertEntries(entries: Initializer[], added: Initializer[], order: string[]): Initializer[] {
    const result = [...entries];
    for (const entry of added) {
        const rank = order.indexOf(entry.name);
        const at = result.findIndex(e => order.indexOf(e.name) > rank);
        result.splice(at < 0 ? result.length : at, 0, entry);
    }
    return result;
}
