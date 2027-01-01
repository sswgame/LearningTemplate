// 기능 표(Features.ts) · 기능마다의 명령 표(<기능>/Commands.ts) · 스니펫(Snippets/Cpp.json)에서 package.json 의 activationEvents · contributes 와 README 의 표를 만든다. `npm run compile` 이 부른다.
// VS Code 는 이것들을 정적 매니페스트에서만 읽으므로 표를 한 곳에 두려면 만들어 넣어야 한다. 설정의 칸은 package.json 이 정본이고 여기서는 `<앞말>.enabled` 만 더한다.
// 출처: https://code.visualstudio.com/api/references/contribution-points · https://code.visualstudio.com/api/references/activation-events
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import type { Command, FeatureInfo } from './Common/Feature';
import { kListFeature } from './Features';
import { kLaunchInjectKey, kViewId, LaunchInjectMode } from './LaunchArgs/Commands';

const kSnippetPath = './Snippets/Cpp.json';
/** 디버그 구성에 패널의 인자를 넣을 수 있는 디버거 */
const kListDebuggerType = ['lldb', 'cppdbg', 'cppvsdbg'];

/** 출처: https://code.visualstudio.com/docs/editing/userdefinedsnippets#_create-your-own-snippets */
export interface Snippet { prefix: string; description: string; body: string[] }

interface ConfigurationSection { title: string; properties: Record<string, unknown> }
export interface PackageManifest { activationEvents: string[]; contributes: Record<string, unknown> & { configuration: ConfigurationSection[] } }

/** 기능 표 한 줄과 그 명령 표 */
export type FeatureTable = FeatureInfo & { listCommand: readonly Command<never>[] };

export const loadFeatureTables = (): Promise<FeatureTable[]> =>
    Promise.all(kListFeature.map(async info => ({ ...info, listCommand: (await info.loadCommands()).kListCommand })));

/** 꺼진 기능의 명령 · 뷰를 숨기는 조건 */
const enablement = ({ prefix, when }: FeatureInfo): string => [`config.${prefix}.enabled`, ...(when ? [when] : [])].join(' && ');

function renderActivationEvents(features: readonly FeatureInfo[]): string[] {
    return [...new Set([
        ...features.flatMap(f => f.listRootFile.map(file => `workspaceContains:${file}`)),
        ...(features.some(f => f.bOnDebug) ? ['onDebugResolve'] : []),
        ...features.flatMap(f => f.listLanguage.map(language => `onLanguage:${language}`)),
    ])];
}

function renderMenus(features: readonly FeatureTable[]): Record<string, unknown[]> {
    const menus: Record<string, unknown[]> = {};
    for (const { prefix, listCommand } of features) {
        for (const { id, menu } of listCommand) {
            if (menu) (menus[menu.location] ??= []).push({ command: `${prefix}.${id}`, when: menu.when, group: menu.group });
        }
    }
    return menus;
}

/** 설정의 절마다 첫 칸이 `<앞말>.enabled` 다. 나머지 칸은 package.json 에 손으로 적은 것을 그대로 둔다. */
function renderConfiguration(sections: readonly ConfigurationSection[], features: readonly FeatureInfo[]): ConfigurationSection[] {
    return features.map(({ prefix, displayName, enabledText }) => {
        const key = `${prefix}.enabled`;
        const { [key]: _, ...rest } = sections.find(s => s.title === displayName)?.properties ?? {};
        return { title: displayName, properties: { [key]: { type: 'boolean', default: true, markdownDescription: enabledText }, ...rest } };
    });
}

const renderDebuggers = (): unknown[] => kListDebuggerType.map(type => ({
    type,
    configurationAttributes: {
        launch: {
            properties: {
                [kLaunchInjectKey]: {
                    enum: [LaunchInjectMode.Append, LaunchInjectMode.Replace],
                    enumDescriptions: ['이 구성의 args 뒤에 실행 인자 패널에서 고른 인자와 환경 변수를 붙입니다.', '이 구성의 args 대신 실행 인자 패널에서 고른 인자를 씁니다.'],
                    markdownDescription: 'Launch Args: 이 구성을 시작할 때 실행 인자 패널에서 고른 인자와 환경 변수를 넣습니다.',
                },
            },
        },
    },
}));

export function renderManifest<T extends PackageManifest>(manifest: T, features: readonly FeatureTable[]): T {
    const { contributes } = manifest;
    return {
        ...manifest,
        activationEvents: renderActivationEvents(features),
        contributes: {
            ...contributes,
            commands: features.flatMap(f => f.listCommand.map(({ id, title, icon }) => ({
                command: `${f.prefix}.${id}`, title, category: f.displayName, ...(icon && { icon }), enablement: enablement(f),
            }))),
            keybindings: features.flatMap(f => f.listCommand.filter(c => c.key).map(({ id, key, mac }) => ({
                command: `${f.prefix}.${id}`, key, ...(mac && { mac }), when: f.keyWhen,
            }))),
            menus: renderMenus(features),
            configuration: renderConfiguration(contributes.configuration, features),
            views: { launchArgsContainer: [{ id: kViewId, name: '인자', type: 'webview', when: enablement(features.find(f => f.prefix === 'launchArgs')!) }] },
            debuggers: renderDebuggers(),
            snippets: [{ language: 'cpp', path: kSnippetPath }],
        },
    };
}

const cell = (text: string): string => text.replace(/\|/g, '\\|');

/** 절마다 표 하나. place · does 가 같은 이웃 명령은 한 줄로 묶고, 어느 줄에도 없는 칸은 뺀다. */
export function renderCommandTables(commands: readonly Command<never>[]): string {
    return [...new Set(commands.map(c => c.group))].map(group => {
        const rows: { titles: string[]; keys: string[]; place: string; does: string }[] = [];
        for (const { title, key, place = '', does } of commands.filter(c => c.group === group)) {
            const last = rows[rows.length - 1];
            const row = last && last.place === place && last.does === does ? last : { titles: [], keys: [], place, does };
            if (row !== last) rows.push(row);
            row.titles.push(title);
            if (key) row.keys.push(`\`${key}\``);
        }
        const columns = [
            { head: '명령', texts: rows.map(r => r.titles.join(' / ')) },
            { head: '단축키', texts: rows.map(r => r.keys.join(' · ')) },
            { head: '커서 자리', texts: rows.map(r => r.place) },
            { head: '하는 일', texts: rows.map(r => r.does) },
        ].filter(c => c.texts.some(text => text !== ''));
        const line = (texts: string[]): string => `| ${texts.join(' | ')} |`;
        const table = [line(columns.map(c => c.head)), line(columns.map(() => '---')), ...rows.map((_, i) => line(columns.map(c => cell(c.texts[i]))))];
        return [...(group ? [`#### ${group}`, ''] : []), ...table].join('\n');
    }).join('\n\n');
}

export function renderSnippetTable(snippets: Record<string, Snippet>): string {
    const rows = Object.entries(snippets).map(([name, snippet]) => `| \`${snippet.prefix}\` | ${cell(name)} | ${cell(snippet.description)} |`);
    return ['| 앞말 | 이름 | 넣는 것 |', '| --- | --- | --- |', ...rows].join('\n');
}

/** README 의 `<!-- name: … -->` 과 `<!-- name 끝 -->` 사이를 body 로 바꾼다 */
function replaceRegion(readme: string, name: string, body: string): string {
    const begin = readme.indexOf(`<!-- ${name}:`);
    const head = readme.indexOf('-->', begin) + 3;
    const end = readme.indexOf(`<!-- ${name} 끝 -->`);
    if (begin < 0 || end < head) throw new Error(`README.md 에 '<!-- ${name}: … -->' … '<!-- ${name} 끝 -->' 구간이 없습니다`);
    return `${readme.slice(0, head)}\n${body}\n${readme.slice(end)}`;
}

export function renderReadme(readme: string, features: readonly FeatureTable[], snippets: Record<string, Snippet>): string {
    const withCommands = features.reduce((text, f) => replaceRegion(text, `${f.displayName} 명령 표`, renderCommandTables(f.listCommand)), readme);
    return replaceRegion(withCommands, '스니펫 표', renderSnippetTable(snippets));
}

/** 확장 폴더의 package.json 과 README.md 를 표에서 다시 만든 글 */
export async function renderExtensionFiles(root: string): Promise<{ path: string; text: string }[]> {
    const features = await loadFeatureTables();
    const read = (name: string): string => readFileSync(join(root, name), 'utf8').replace(/\r\n/g, '\n');
    return [
        { path: join(root, 'package.json'), text: `${JSON.stringify(renderManifest(JSON.parse(read('package.json')) as PackageManifest, features), null, 4)}\n` },
        { path: join(root, 'README.md'), text: renderReadme(read('README.md'), features, JSON.parse(read(kSnippetPath)) as Record<string, Snippet>) },
    ];
}

if (require.main === module) {
    // out/Source/Manifest.js → 확장 폴더
    void renderExtensionFiles(join(__dirname, '..', '..')).then(files => {
        for (const { path, text } of files) {
            if (readFileSync(path, 'utf8') !== text) writeFileSync(path, text);
        }
    });
}
