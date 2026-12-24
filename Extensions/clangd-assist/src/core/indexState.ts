// 백그라운드 색인이 덜 됐는지 본다. vscode-clangd 의 진행 알림은 다른 확장이 받을 수 없어 색인 파일을 센다.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { basename, dirname, join } from 'node:path';

/**
 * compile_commands.json 의 소스 가운데 색인 파일(`.cache/clangd/index/<이름>.<해시>.idx`)이 없는 수.
 * shortcut: 이름만 견주고 바뀐 파일의 재색인은 알아채지 못한다. 걸리면 clangd 가 색인 상태를 주는 요청을 낼 때 바꾼다.
 */
export function unindexed(databaseDirectory: string): { missing: number; total: number } | undefined {
    const database = join(databaseDirectory, 'compile_commands.json');
    if (!existsSync(database)) return undefined;
    const sources = new Set((JSON.parse(readFileSync(database, 'utf8')) as { file: string }[]).map(e => basename(e.file).toLowerCase()));
    const indexed = new Set<string>();
    for (const root of [databaseDirectory, dirname(databaseDirectory)]) {
        const folder = join(root, '.cache', 'clangd', 'index');
        if (!existsSync(folder)) continue;
        for (const shard of readdirSync(folder)) indexed.add(shard.replace(/\.[0-9A-Fa-f]{16}\.idx$/, '').toLowerCase());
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
