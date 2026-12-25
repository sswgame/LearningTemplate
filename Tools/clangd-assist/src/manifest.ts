// 명령 표(commands.ts)에서 package.json 의 contributes 와 README 의 명령 표를 만든다. `npm run compile` 이 부른다.
// VS Code 는 명령 · 단축키를 정적 매니페스트에서만 읽으므로 표를 한 곳에 두려면 만들어 넣어야 한다.
// 출처: https://code.visualstudio.com/api/references/contribution-points#contributes.commands · #contributes.keybindings
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Command, commandId, COMMANDS, GROUPS } from './commands';

const CATEGORY = 'clangd Assist';
const EDITOR = 'editorTextFocus && editorLangId =~ /^(c|cpp)$/';

interface Manifest { contributes: Record<string, unknown> }

export function renderManifest(manifest: Manifest, commands: Command[]): Manifest {
    return {
        ...manifest,
        contributes: {
            ...manifest.contributes,
            commands: commands.map(c => ({ command: commandId(c), title: c.title, category: CATEGORY })),
            keybindings: commands.filter(c => c.key).map(c => ({ command: commandId(c), key: c.key, when: EDITOR })),
        },
    };
}

const cell = (text: string): string => text.replace(/\|/g, '\\|');

/** 절마다 표 하나. place · does 가 같은 이웃 명령은 한 줄로 묶는다. */
export function renderCommandTables(commands: Command[]): string {
    const sections: string[] = [];
    for (const group of GROUPS) {
        const rows: { titles: string[]; keys: string[]; place: string; does: string }[] = [];
        for (const command of commands.filter(c => c.group === group)) {
            const last = rows[rows.length - 1];
            const row = last && last.place === command.place && last.does === command.does ? last : { titles: [], keys: [], place: command.place, does: command.does };
            if (row !== last) rows.push(row);
            row.titles.push(command.title);
            if (command.key) row.keys.push(`\`${command.key}\``);
        }
        if (rows.length === 0) continue;
        const withKeys = rows.some(r => r.keys.length > 0);
        const head = withKeys ? ['명령', '단축키', '커서 자리', '하는 일'] : ['명령', '커서 자리', '하는 일'];
        const lines = rows.map(r => [r.titles.join(' / '), ...(withKeys ? [r.keys.join(' · ')] : []), r.place, r.does].map(cell).join(' | '));
        sections.push([`### ${group}`, '', `| ${head.join(' | ')} |`, `| ${head.map(() => '---').join(' | ')} |`, ...lines.map(l => `| ${l} |`)].join('\n'));
    }
    return sections.join('\n\n');
}

const BEGIN = '<!-- 명령 표: src/commands.ts 에서 만든다(npm run compile) -->';
const END = '<!-- 명령 표 끝 -->';

export function renderReadme(readme: string, commands: Command[]): string {
    const start = readme.indexOf(BEGIN);
    const end = readme.indexOf(END);
    if (start < 0 || end < start) throw new Error(`README.md 에 '${BEGIN}' … '${END}' 구간이 없습니다`);
    return `${readme.slice(0, start)}${BEGIN}\n${renderCommandTables(commands)}\n${readme.slice(end)}`;
}

function rewrite(path: string, render: (text: string) => string): void {
    const text = readFileSync(path, 'utf8');
    const next = render(text);
    if (next !== text) writeFileSync(path, next);
}

if (require.main === module) {
    // out/src/manifest.js → 확장 폴더
    const root = join(__dirname, '..', '..');
    rewrite(join(root, 'package.json'), text => `${JSON.stringify(renderManifest(JSON.parse(text) as Manifest, COMMANDS), null, 4)}\n`);
    rewrite(join(root, 'README.md'), text => renderReadme(text, COMMANDS));
}
