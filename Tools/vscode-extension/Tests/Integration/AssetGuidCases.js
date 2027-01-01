'use strict';

/**
 * @file AssetGuidCases.js
 * @brief 실제 VS Code 확장 호스트 안에서 도는 통합 테스트입니다(`--extensionTestsPath`).
 * @details `py -3 -m Scripts vscode-extension test --integration Tools/asset-guid` 가 빈 작업 폴더로 격리된 VS Code 를 띄워 이 파일의 `run()` 을 부릅니다.
 *          작업 폴더에 저장소의 진짜 설정 표와 작은 에셋을 써 놓고 호버 · 정의로 이동 · 줄 끝 글 · 설정 · 파일 감시 · 검색 명령을 봅니다.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const kExtensionId = 'sw-engine.asset-guid';
const kRepositoryRoot = path.resolve(__dirname, '../../../../..');
const kGuidKnown = 'a'.repeat(32);
const kGuidOutput = 'b'.repeat(32);
const kGuidLater = 'c'.repeat(32);
const kKnownPath = 'Content/engine/resource/ui/known (1).ui.xml';

function getRoot() {
    return vscode.workspace.workspaceFolders[0].uri.fsPath;
}

function writeFile(relativePath, text) {
    fs.mkdirSync(path.dirname(path.join(getRoot(), relativePath)), { recursive: true });
    fs.writeFileSync(path.join(getRoot(), relativePath), text);
}

/** @brief 조건이 참이 될 때까지 기다립니다. 시한을 넘기면 던집니다. */
async function waitUntil(predicate, description, timeoutMs = 15000) {
    const startTime = Date.now();
    while (Date.now() - startTime < timeoutMs) {
        if (await predicate())
            return;
        await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error(`기다리다 시한을 넘겼다: ${description}`);
}

async function runChecks() {
    for (const tablePath of ['Config/Build/ContentFolders.json', 'Config/Dev/AssetIdentity.json'])
        writeFile(tablePath, fs.readFileSync(path.join(kRepositoryRoot, tablePath), 'utf8'));
    writeFile(kKnownPath, '<UI />\n');
    writeFile(`${kKnownPath}.meta`, `<AssetMeta _guid="${kGuidKnown}" _source="known (1).ui.xml" />`);
    writeFile('Content/engine/raw/textures/t.png.meta', `<AssetMeta _guid="${'d'.repeat(32)}" _source="t.png">\n\t<_listOutput>\n\t\t<AssetImportOutput _name=".dds" _guid="${kGuidOutput}" />\n\t</_listOutput>\n</AssetMeta>`);
    writeFile('Use.xml', `<A ref="guid:${kGuidKnown}" />\n<B ref="guid:${kGuidOutput}" other="guid:${kGuidLater}" />\n<C />\n`);

    const extension = vscode.extensions.getExtension(kExtensionId);
    assert.ok(extension, `${kExtensionId} 가 올라왔다`);
    const controller = await extension.activate();
    assert.ok((await vscode.commands.getCommands(true)).includes('assetGuid.search'), '명령이 걸렸다');
    const document = await vscode.workspace.openTextDocument(path.join(getRoot(), 'Use.xml'));
    const editor = await vscode.window.showTextDocument(document);
    const readHover = async (line, character) => (await vscode.commands.executeCommand('vscode.executeHoverProvider', document.uri, new vscode.Position(line, character)))
        .flatMap((hover) => hover.contents.map((content) => content.value)).join('\n');
    const readLabels = () => controller.collectLineLabels(editor).map(({ line, text }) => `${line}:${text}`);

    // 1) 호버 — 도메인 · 상대 경로 · 여는 링크, 산출물의 원본, 모르는 GUID
    const knownUri = vscode.Uri.file(path.join(getRoot(), kKnownPath));
    const knownHover = await readHover(0, 15);
    assert.ok(knownHover.includes('**engine**') && knownHover.includes(`](${knownUri.toString()})`), knownHover);
    const outputHover = await readHover(1, 15);
    assert.ok(outputHover.includes('textures/t.dds') && outputHover.includes('not on disk') && outputHover.includes('Content/engine/raw/textures/t.png'), outputHover);
    assert.ok((await readHover(1, 65)).includes('Unknown GUID'));
    assert.equal(await readHover(2, 1), '');

    // 2) 정의로 이동 — 파일이 있는 에셋만. F12 명령은 OS 포커스가 없는 창에서 아무 일도 하지 않아 제공자를 묻는다.
    const readDefinition = (line, character) => vscode.commands.executeCommand('vscode.executeDefinitionProvider', document.uri, new vscode.Position(line, character));
    assert.deepEqual((await readDefinition(0, 15)).map((link) => (link.targetUri || link.uri).fsPath), [knownUri.fsPath]);
    assert.deepEqual(await readDefinition(1, 65), []);

    // 3) 줄 끝 글과 끄는 설정
    const listInitialLabel = ['0:engine/ui/known (1).ui.xml', '1:engine/textures/t.dds  |  unknown GUID'];
    await waitUntil(() => vscode.window.activeTextEditor.visibleRanges.length > 0, '편집기가 줄을 보인다');
    assert.deepEqual(readLabels(), listInitialLabel);
    await vscode.workspace.getConfiguration('assetGuid').update('showPaths', false, vscode.ConfigurationTarget.Global);
    await waitUntil(() => readLabels().length === 0, '설정이 줄 끝 글을 끈다');
    await vscode.workspace.getConfiguration('assetGuid').update('showPaths', undefined, vscode.ConfigurationTarget.Global);
    await waitUntil(() => readLabels().length === 2, '설정을 되돌리면 다시 나온다');

    // 4) 파일 감시 — 새 파일, 폴더 이름 바꾸기, 폴더 지우기
    //    창이 막 떴을 때는 VS Code 의 감시가 아직 돌지 않아 이벤트가 오지 않는다. 시작했다는 이벤트가 없으므로 받을 때까지 다시 쓴다.
    await waitUntil(() => {
        writeFile('Content/common/resource/later/x.xml.meta', `<AssetMeta _guid="${kGuidLater}" _source="x.xml" />`);
        return readLabels()[1].endsWith('common/later/x.xml');
    }, '새 .meta 가 색인에 든다');
    fs.renameSync(path.join(getRoot(), 'Content/common/resource/later'), path.join(getRoot(), 'Content/common/resource/moved'));
    await waitUntil(() => readLabels()[1].endsWith('common/moved/x.xml'), '폴더 이름을 바꾸면 따라간다');
    fs.rmSync(path.join(getRoot(), 'Content/common/resource/moved'), { recursive: true });
    await waitUntil(() => readLabels()[1].endsWith('unknown GUID'), '폴더를 지우면 모르는 GUID 가 된다');

    // 5) 검색 명령 — GUID 로 걸러 Enter 로 연다
    const picker = await vscode.commands.executeCommand('assetGuid.search');
    picker.value = `guid:${kGuidKnown}`;
    await waitUntil(() => picker.activeItems.length === 1 && picker.activeItems[0].label === 'engine/ui/known (1).ui.xml', 'GUID 로 거른다');
    await vscode.commands.executeCommand('workbench.action.acceptSelectedQuickOpenItem');
    await waitUntil(() => vscode.window.activeTextEditor && vscode.window.activeTextEditor.document.uri.fsPath === knownUri.fsPath, '검색한 에셋이 열린다');

    // 6) 설정 표가 바뀌면 색인을 다시 만든다
    const tablePath = path.join(getRoot(), 'Config/Build/ContentFolders.json');
    fs.writeFileSync(tablePath, fs.readFileSync(tablePath, 'utf8').replace('"_domain": "engine"', '"_domain": "other"'));
    await waitUntil(() => readLabels().length === 2 && readLabels()[0] === '0:unknown GUID', '바뀐 도메인 표를 따른다');
}

/** @brief 결과(PASS, 또는 FAIL 과 오류)를 작업 폴더의 integration-result.txt 에 남깁니다 — 확장 호스트의 오류는 부른 쪽 콘솔에 나오지 않아 도구가 이 파일을 출력한다. */
async function run() {
    const resultPath = path.join(getRoot(), 'integration-result.txt');
    try {
        await runChecks();
    } catch (error) {
        fs.writeFileSync(resultPath, `FAIL\n${error && error.stack ? error.stack : error}\n`);
        throw error;
    }
    fs.writeFileSync(resultPath, 'PASS\n');
}

module.exports = {
    run,
};
