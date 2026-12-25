// 백그라운드 색인이 덜 됐는지 본다. 진행 알림(backgroundIndexProgress)의 처리기는 토큰마다 하나라 vscode-clangd 것 위에
// 더 걸면 `already registered` 로 던진다. 그래서 색인 파일을 센다.
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { basename, dirname, join } from 'node:path';

/** 파일 · 폴더가 바뀌기 전에는 다시 읽지 않는다(DB 20 MB 를 명령마다 읽으면 편집기가 0.2 초씩 멈춘다). */
function cached<T>(cache: Map<string, { stamp: number; value: T }>, path: string, read: () => T): T {
    const stamp = statSync(path).mtimeMs;
    const found = cache.get(path);
    if (found?.stamp === stamp) return found.value;
    const value = read();
    cache.set(path, { stamp, value });
    return value;
}

const databases = new Map<string, { stamp: number; value: Set<string> }>();
const shardFolders = new Map<string, { stamp: number; value: string[] }>();

/** DB 의 소스 이름. 색인하지 않는 항목(`.rc`)은 뺀다 */
const sourcesOf = (database: string): Set<string> => cached(databases, database, () =>
    new Set((JSON.parse(readFileSync(database, 'utf8')) as { file: string }[]).map(e => basename(e.file).toLowerCase())
        .filter(f => /\.(c|cc|cpp|cxx|c\+\+|cppm|ixx|m|mm)$/.test(f))));

/** 색인 파일이 가리키는 소스 이름. 폴더의 수정 시각은 파일이 생기거나 지워질 때 바뀐다 */
const shardsOf = (folder: string): string[] => cached(shardFolders, folder, () =>
    readdirSync(folder).map(shard => shard.replace(/\.[0-9A-Fa-f]{16}\.idx$/, '').toLowerCase()));

/**
 * compile_commands.json 의 소스 가운데 색인 파일(`.cache/clangd/index/<이름>.<해시>.idx`)이 없는 수.
 * shortcut: 이름만 견주고 바뀐 파일의 재색인은 알아채지 못한다. 걸리면 clangd 가 색인 상태를 주는 요청을 낼 때 바꾼다.
 */
export function unindexed(databaseDirectory: string): { missing: number; total: number } | undefined {
    const database = join(databaseDirectory, 'compile_commands.json');
    if (!existsSync(database)) return undefined;
    const sources = sourcesOf(database);
    const indexed = new Set<string>();
    for (const root of [databaseDirectory, dirname(databaseDirectory)]) {
        const folder = join(root, '.cache', 'clangd', 'index');
        if (!existsSync(folder)) continue;
        for (const name of shardsOf(folder)) indexed.add(name);
    }
    return { missing: [...sources].filter(s => !indexed.has(s)).length, total: sources.size };
}

/** clangd 처럼 파일에서 위로 올라가며 compile_commands.json 이 있는 폴더(또는 그 `build/`)를 찾는다. */
export function databaseDirectory(file: string): string | undefined {
    for (let folder = dirname(file); ; folder = dirname(folder)) {
        for (const candidate of [folder, join(folder, 'build')]) {
            if (existsSync(join(candidate, 'compile_commands.json'))) return candidate;
        }
        if (dirname(folder) === folder) return undefined;
    }
}
