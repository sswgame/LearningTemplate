import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { kExtensionRoot } from '../Source/Common/ExtensionRoot';
import { loadFeatureTables, PackageManifest, renderCommandTables, renderExtensionFiles, renderManifest, renderReadme } from '../Source/Manifest';

interface Contributions { commands: { command: string; title: string; category: string }[]; keybindings: { key: string; when: string }[] }

test('저장소의 package.json 과 README 는 표에서 만든 것 그대로다', async () => {
    for (const { path, text } of await renderExtensionFiles(kExtensionRoot)) {
        assert.equal(readFileSync(path, 'utf8').replace(/\r\n/g, '\n'), text, `${path}: npm run compile 로 다시 만듭니다`);
    }
});

test('매니페스트: 명령 · 단축키는 겹치지 않고, 손으로 적은 칸은 그대로 두며 enabled 를 절의 첫 칸에 넣는다', async () => {
    const features = await loadFeatureTables();
    const before: PackageManifest & { name: string } = {
        name: 'x', activationEvents: ['old'],
        contributes: { commands: [{ command: 'old' }], viewsContainers: 'kept', configuration: [{ title: 'Comment Fold', properties: { 'commentFold.types': { type: 'array' } } }] },
    };
    const { name, activationEvents, contributes } = renderManifest(before, features);
    const { commands, keybindings } = contributes as unknown as Contributions;
    assert.equal(name, 'x');
    assert.equal(contributes.viewsContainers, 'kept');
    assert.ok(!activationEvents.includes('old') && activationEvents.includes('onDebugResolve'));
    assert.equal(commands.length, features.flatMap(f => f.listCommand).length);
    assert.equal(new Set(commands.map(c => c.command)).size, commands.length, '명령 이름이 겹칩니다');
    assert.equal(new Set(commands.map(c => `${c.category}: ${c.title}`)).size, commands.length, '팔레트의 글이 겹칩니다');
    assert.ok(keybindings.every(k => k.when.startsWith('editorTextFocus')));
    assert.equal(new Set(keybindings.map(k => k.key)).size, keybindings.length, '단축키가 겹칩니다');
    assert.deepEqual(contributes.configuration.map(section => Object.keys(section.properties)),
        features.map(f => [`${f.prefix}.enabled`, ...(f.prefix === 'commentFold' ? ['commentFold.types'] : [])]));
    assert.deepEqual(renderManifest({ ...before, contributes }, features).contributes, contributes, '두 번 만들어도 같다');
});

test('README: 표 구간만 바꾸고, 같은 설명의 이웃 명령은 한 줄로 묶고, 빈 칸뿐인 열은 뺀다', async () => {
    const features = await loadFeatureTables();
    const tables = renderCommandTables(features.find(f => f.prefix === 'clangdAssist')!.listCommand);
    assert.match(tables, /^#### 이동\n/);
    assert.match(tables, /\| = default 로 바꾸기 \/ = delete 로 바꾸기 \/ 순수 가상\(= 0\)으로 바꾸기 \|/);
    assert.ok(renderCommandTables(features.find(f => f.prefix === 'assetGuid')!.listCommand).startsWith('| 명령 | 하는 일 |\n'));

    const snippets = { 이름: { prefix: 'pre', description: '설명', body: ['x'] } };
    const region = (regionName: string): string => `<!-- ${regionName}: 만든다 -->\nold\n<!-- ${regionName} 끝 -->\n`;
    const readme = `head\n${features.map(f => region(`${f.displayName} 명령 표`)).join('middle\n')}${region('스니펫 표')}tail\n`;
    const out = renderReadme(readme, features, snippets);
    assert.ok(out.startsWith('head\n<!-- Asset GUID 명령 표: 만든다 -->\n| 명령') && out.includes(' 끝 -->\nmiddle\n') && !out.includes('\nold\n'), out.slice(0, 200));
    assert.ok(out.endsWith('| `pre` | 이름 | 설명 |\n<!-- 스니펫 표 끝 -->\ntail\n'), out.slice(-200));
    assert.equal(renderReadme(out, features, snippets), out);
    assert.throws(() => renderReadme('표 구간 없음', features, snippets), /구간이 없습니다/);
});
