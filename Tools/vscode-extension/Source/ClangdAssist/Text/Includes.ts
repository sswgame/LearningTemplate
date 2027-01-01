// 파일을 옮길 때 #include 경로 다시 쓰기(순수 함수). 경로는 `/` 로 적은 절대 경로다.
import type { OffsetEdit } from './Edits';
import { maskCode } from '../../Common/CppText';

const directory = (path: string): string => path.slice(0, path.lastIndexOf('/'));

function normalize(path: string): string {
    const out: string[] = [];
    for (const part of path.split('/')) {
        if (part === '..' && out.length && out[out.length - 1] !== '..') out.pop();
        else if (part !== '.') out.push(part);
    }
    return out.join('/');
}

export function relativePath(from: string, to: string): string {
    const a = from.split('/');
    const b = to.split('/');
    let same = 0;
    while (same < a.length && same < b.length && a[same].toLowerCase() === b[same].toLowerCase()) same++;
    return [...a.slice(same).map(() => '..'), ...b.slice(same)].join('/');
}

const includesOf = (text: string): { start: number; end: number; path: string; quoted: boolean }[] =>
    [...text.matchAll(/^[ \t]*#[ \t]*include[ \t]*(["<])([^">\r\n]+)([">])/gm)].map(m => {
        const end = m.index + m[0].length - 1;
        return { start: end - m[2].length, end, path: m[2], quoted: m[1] === '"' };
    });

const lower = (p: string): string => p.toLowerCase();

/**
 * 작업 영역 파일 목록의 색인. 파일마다 목록 전체를 다시 소문자로 만들면 파일 수의 제곱이 든다
 * (6680 파일에서 옮기기 한 번이 37 초였다) — 한 번 만들어 모든 파일에 쓴다.
 */
export class FileIndex {
    private readonly paths = new Set<string>();
    private readonly byName = new Map<string, string[]>();

    constructor(files: string[]) {
        for (const file of files) {
            const path = lower(file);
            this.paths.add(path);
            const name = path.slice(path.lastIndexOf('/') + 1);
            const same = this.byName.get(name);
            if (same) same.push(path);
            else this.byName.set(name, [path]);
        }
    }

    has(path: string): boolean {
        return this.paths.has(lower(path));
    }

    /** 경로가 `/suffix` 로 끝나는 파일 수(suffix 는 소문자) */
    countEndingWith(suffix: string): number {
        const name = suffix.slice(suffix.lastIndexOf('/') + 1);
        return (this.byName.get(name) ?? []).filter(path => path.endsWith(`/${suffix}`)).length;
    }
}

/**
 * oldPath → newPath 로 옮길 때 file 의 편집과, 자동으로 못 고친 include 의 위치.
 * `-I` 경로를 읽지 않는다: 파일 옆 상대 경로이거나, 끝이 맞는 파일이 하나뿐인 include 만 고친다.
 */
export function includeChanges(file: string, text: string, oldPath: string, newPath: string, files: FileIndex):
    { edits: OffsetEdit[]; unresolved: number[] } {
    const edits: OffsetEdit[] = [];
    const unresolved: number[] = [];
    const moved = lower(file) === lower(oldPath);
    for (const include of includesOf(text)) {
        const beside = normalize(`${directory(file)}/${include.path}`);
        const relative = include.quoted && files.has(beside);
        if (moved) {
            // 옮기는 파일의 상대 include 는 새 자리 기준으로
            if (!relative || lower(beside) === lower(oldPath)) continue;
            const next = relativePath(directory(newPath), beside);
            if (next !== include.path) edits.push({ start: include.start, end: include.end, newText: next });
            continue;
        }
        if (relative) {
            if (lower(beside) === lower(oldPath)) {
                edits.push({ start: include.start, end: include.end, newText: relativePath(directory(file), newPath) });
            }
            continue;
        }
        const suffix = `/${lower(include.path)}`;
        if (!lower(oldPath).endsWith(suffix)) continue;
        const root = oldPath.slice(0, oldPath.length - include.path.length);
        if (files.countEndingWith(lower(include.path)) > 1 || !lower(newPath).startsWith(lower(root))) {
            unresolved.push(include.start);
            continue;
        }
        edits.push({ start: include.start, end: include.end, newText: newPath.slice(root.length) });
    }
    if (edits.length === 0 && unresolved.length === 0) return { edits, unresolved };
    // 주석 · raw string 속의 글은 include 가 아니다. 파일마다 가리면 느려 고칠 곳이 있을 때만 본다
    const masked = maskCode(text);
    const isDirective = (at: number): boolean => /#[ \t]*include\b/.test(masked.slice(masked.lastIndexOf('\n', at) + 1, at));
    return { edits: edits.filter(e => isDirective(e.start)), unresolved: unresolved.filter(isDirective) };
}
