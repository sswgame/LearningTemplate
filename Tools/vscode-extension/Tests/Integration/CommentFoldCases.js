'use strict';

/**
 * @file CommentFoldCases.js
 * @brief 실제 VS Code 확장 호스트 안에서 도는 통합 테스트입니다(`--extensionTestsPath`).
 * @details `py -3 -m Scripts vscode-extension test --integration Tools/comment-fold` 가 빈 작업 폴더로 격리된 VS Code 를 띄워
 *          이 파일의 `run()` 을 부릅니다. 보는 것:
 *          - package.json 의 명령이 모두 걸리는가.
 *          - `Toggle Comments` 가 주석만 접고(숨은 줄 = 주석 안쪽 줄) 코드 블록 · 문자열 안 `//` 는 그대로 두는가, 다시 누르면 다 펼치는가.
 *          - 종류별 토글과 설정 `commentFold.types` 가 그 종류만 접는가.
 *          - 손으로 편 것을 화면에서 알아채는가(다음 토글이 헛돌지 않는다).
 *          - `commentFold.foldOnOpen` 을 켜면 새로 연 파일의 주석이 접혀 열리는가, 토글한 파일은 닫았다 열어도 그대로인가(`rememberState`).
 *          - 기본 단축키가 다른 기본 단축키와 겹치지 않는가.
 *          실패하면 던져서 VS Code 가 0 이 아닌 코드로 끝나게 합니다. 접힘은 편집기의 `visibleRanges`(접힌 줄은 빠진다)로 봅니다.
 */

const assert = require('node:assert/strict');
const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const kExtensionId = 'sw-engine.comment-fold';
const kListSampleLine = [
    '/** @file Sample.cpp',                     // 0  header
    ' *  license text */',                      // 1
    '#include <cstdio>',                        // 2
    '// one',                                   // 3  plain
    '// two',                                   // 4
    'int f() {',                                // 5
    '    const char* s = "// not /* a comment";', // 6
    '    /* block',                             // 7  plain
    '       lines */',                          // 8
    '    return 1; // trailing',                // 9
    '}',                                        // 10
    '/// doc a',                                // 11 doc
    '/// doc b',                                // 12
    '// plain',                                 // 13
    'int g();',                                 // 14
];

/** @brief 조건이 참이 될 때까지 기다립니다. 시한을 넘기면 던집니다. */
async function waitUntil(predicate, description, timeoutMs = 10000) {
    const startTime = Date.now();
    while (Date.now() - startTime < timeoutMs) {
        if (await predicate())
            return;
        await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error(`timed out waiting for: ${description}`);
}

/** @brief 편집기에서 접혀 숨은 줄 번호입니다. */
function collectHiddenLines(editor) {
    const listHidden = [];
    for (let line = 0; line < editor.document.lineCount; ++line) {
        if (!editor.visibleRanges.some((range) => range.start.line <= line && line <= range.end.line))
            listHidden.push(line);
    }
    return listHidden;
}

/** @brief 숨은 줄이 @p listExpected 가 될 때까지 기다립니다. */
async function waitForHiddenLines(editor, listExpected, description) {
    await waitUntil(() => JSON.stringify(collectHiddenLines(editor)) === JSON.stringify(listExpected), `${description} (hidden ${JSON.stringify(collectHiddenLines(editor))}, expected ${JSON.stringify(listExpected)})`);
}

/** @brief 예시 글로 제목 없는 C++ 문서를 열어 보입니다. */
async function openSampleEditor() {
    const document = await vscode.workspace.openTextDocument({ language: 'cpp', content: kListSampleLine.join('\n') });
    return vscode.window.showTextDocument(document);
}

/**
 * @brief 편집기의 접기 모델이 이 확장의 범위를 받을 때까지 기다립니다. 첫 계산은 비동기이고 끝났다는 이벤트가 없어, 첫 줄의 주석이 실제로 접히는지로 봅니다.
 */
async function waitForFoldingModel(editor) {
    try {
        await waitUntil(async () => {
            await vscode.commands.executeCommand('workbench.action.focusActiveEditorGroup');   // 시작할 때 다른 입력 칸이 포커스를 가져가면 editor.fold 가 그리로 간다
            await vscode.commands.executeCommand('editor.fold', { levels: 1, direction: 'down', selectionLines: [0] });
            await new Promise((resolve) => setTimeout(resolve, 100));
            return collectHiddenLines(editor).length > 0;
        }, 'the folding model has the ranges of this extension', 30000);
    } catch (error) {
        // 범위를 못 받은 것인지, 편집기가 활성이 아니라 명령이 다른 곳에 간 것인지 가린다.
        const listProvided = await vscode.commands.executeCommand('vscode.executeFoldingRangeProvider', editor.document.uri);
        throw new Error(`${error.message} (provided ${JSON.stringify(listProvided)}, editor active ${vscode.window.activeTextEditor === editor}, window focused ${vscode.window.state.focused})`);
    }
    await vscode.commands.executeCommand('editor.unfoldAll');
    await waitForHiddenLines(editor, [], 'unfolded after the wait');
}

/** @brief 컨트롤러가 아는 접힌 종류를 정렬한 배열로 줄입니다. */
function listFoldedTypes(controller, document) {
    return Array.from(controller.getFoldedTypes(document)).sort();
}

async function runChecks() {
    const extension = vscode.extensions.getExtension(kExtensionId);
    assert.ok(extension, `${kExtensionId} is loaded`);

    const editor = await openSampleEditor();
    const controller = await extension.activate();
    const listRegisteredCommand = await vscode.commands.getCommands(true);
    for (const contribution of extension.packageJSON.contributes.commands)
        assert.ok(listRegisteredCommand.includes(contribution.command), `${contribution.command} is registered`);
    assert.deepEqual(controller.getFoldRanges(editor.document).map((range) => [range.start, range.end, range.type]), [[0, 1, 'header'], [3, 4, 'plain'], [7, 8, 'plain'], [11, 12, 'doc']]);
    assert.deepEqual(controller.getSettings(editor.document), { types: ['header', 'doc', 'plain'], foldOnOpen: false, rememberState: true, minimumLineCount: 2 }, 'settings are read by their package.json names');
    await waitForFoldingModel(editor);

    // 1) 토글: 주석만 접고, 다시 누르면 다 편다
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [1, 4, 8, 12], 'only comment lines hide; the function body and the string stay visible');
    assert.deepEqual(listFoldedTypes(controller, editor.document), ['doc', 'header', 'plain']);
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [], 'comments unfold');
    assert.deepEqual(listFoldedTypes(controller, editor.document), []);

    // 2) 코드 블록을 사용자가 접어 둔 채로 토글해도 코드 블록은 그대로다
    await vscode.commands.executeCommand('editor.fold', { levels: 1, direction: 'down', selectionLines: [5] });
    await waitUntil(() => collectHiddenLines(editor).length > 0, 'function body folds');
    const listHiddenBody = collectHiddenLines(editor);
    await vscode.commands.executeCommand('commentFold.toggle');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, listHiddenBody, 'toggling twice leaves the folded function body folded');
    await vscode.commands.executeCommand('editor.unfold', { levels: 1, direction: 'down', selectionLines: [5] });
    await waitForHiddenLines(editor, [], 'function body unfolds');

    // 3) 종류별 토글: 그 종류만 접는다. 섞여 있을 때의 전체 토글은 편다(Toggle All Outlining 과 같다)
    await vscode.commands.executeCommand('commentFold.toggleDoc');
    await waitForHiddenLines(editor, [12], 'only the documentation comment folds');
    assert.deepEqual(listFoldedTypes(controller, editor.document), ['doc']);
    await vscode.commands.executeCommand('commentFold.toggleHeader');
    await waitForHiddenLines(editor, [1, 12], 'the file header folds too');
    await vscode.commands.executeCommand('commentFold.togglePlain');
    await waitForHiddenLines(editor, [1, 4, 8, 12], 'plain comments fold too');
    await vscode.commands.executeCommand('commentFold.toggleDoc');
    await waitForHiddenLines(editor, [1, 4, 8], 'the documentation comment unfolds alone');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [], 'a mixed state unfolds');

    // 4) 손으로 편 것을 화면에서 알아챈다 — 다음 토글이 "이미 접혀 있다" 고 헛돌지 않는다
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [1, 4, 8, 12], 'folded again');
    await vscode.commands.executeCommand('editor.unfoldAll');
    await waitForHiddenLines(editor, [], 'unfolded behind the back of the extension');
    await waitUntil(() => listFoldedTypes(controller, editor.document).length === 0, 'the known state follows what the editor shows');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [1, 4, 8, 12], 'the next toggle folds instead of unfolding nothing');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [], 'and unfolds');

    //    다른 입력 칸(디버그 콘솔 · 채팅도 코드 편집기다)에 포커스가 있어도 활성 편집기의 주석을 접는다 — 상태 표시줄 단추를 누를 때 흔하다
    await vscode.commands.executeCommand('workbench.debug.action.focusRepl');
    await new Promise((resolve) => setTimeout(resolve, 500));
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [1, 4, 8, 12], 'the toggle reaches the text editor while another input has the focus');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [], 'and unfolds');

    // 5) 설정 types: 전체 토글이 고른 종류만 접는다(파일 머리를 열어 둔다)
    await vscode.workspace.getConfiguration('commentFold').update('types', ['doc', 'plain'], vscode.ConfigurationTarget.Global);
    await waitUntil(() => controller.getSettings(editor.document).types.length === 2, 'the types setting is read again');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [4, 8, 12], 'the file header stays open');
    await vscode.commands.executeCommand('commentFold.toggle');
    await waitForHiddenLines(editor, [], 'unfolds');
    await vscode.workspace.getConfiguration('commentFold').update('types', undefined, vscode.ConfigurationTarget.Global);

    // 6) foldOnOpen: 새로 연 파일이 접혀 열린다
    await vscode.workspace.getConfiguration('commentFold').update('foldOnOpen', true, vscode.ConfigurationTarget.Global);
    const openedEditor = await openSampleEditor();
    await waitForHiddenLines(openedEditor, [1, 4, 8, 12], 'foldOnOpen folds a newly opened file');
    await vscode.workspace.getConfiguration('commentFold').update('foldOnOpen', undefined, vscode.ConfigurationTarget.Global);

    // 7) rememberState: 토글한 파일은 다시 열면 그 종류가 접혀 열린다. 손으로 편 파일은 foldOnOpen 이어도 펴진 채로 열린다.
    //    VS Code 는 탭을 닫은 문서를 얼마 뒤에야 닫으므로(기다릴 수 없다) 닫힐 때 · 다시 보일 때 하는 일을 직접 부른다.
    const filePath = path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, 'Remembered.cpp');
    fs.writeFileSync(filePath, kListSampleLine.join('\n'));
    const fileEditor = await vscode.window.showTextDocument(await vscode.workspace.openTextDocument(filePath));
    const reopen = async () => {
        controller.forgetDocument(fileEditor.document);
        await controller.handleActiveEditor(fileEditor);
    };
    await waitForFoldingModel(fileEditor);
    await vscode.commands.executeCommand('commentFold.toggleDoc');
    await waitForHiddenLines(fileEditor, [12], 'the documentation comment folds in the file');
    await vscode.commands.executeCommand('editor.unfoldAll');
    await waitForHiddenLines(fileEditor, [], 'the folds are gone, as when VS Code does not restore them');
    await reopen();
    await waitForHiddenLines(fileEditor, [12], 'the file reopens with the documentation comment folded');
    assert.deepEqual(listFoldedTypes(controller, fileEditor.document), ['doc']);
    await vscode.commands.executeCommand('commentFold.toggleDoc');
    await waitForHiddenLines(fileEditor, [], 'unfolded on purpose');
    await vscode.workspace.getConfiguration('commentFold').update('foldOnOpen', true, vscode.ConfigurationTarget.Global);
    await waitUntil(() => controller.getSettings(fileEditor.document).foldOnOpen === true, 'the foldOnOpen setting is read again');
    await reopen();
    assert.deepEqual(collectHiddenLines(fileEditor), [], 'a file unfolded on purpose stays unfolded although foldOnOpen is on');
    await vscode.workspace.getConfiguration('commentFold').update('rememberState', false, vscode.ConfigurationTarget.Global);
    await waitUntil(() => controller.getSettings(fileEditor.document).rememberState === false, 'the rememberState setting is read again');
    await reopen();
    await waitForHiddenLines(fileEditor, [1, 4, 8, 12], 'without rememberState foldOnOpen decides');
    await vscode.workspace.getConfiguration('commentFold').update('rememberState', undefined, vscode.ConfigurationTarget.Global);

    //    foldOnOpen 이 저절로 접은 것은 기억이 아니다 — 열기만 한 파일은 바뀐 types · foldOnOpen 을 따른다
    const untouchedPath = path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, 'Untouched.cpp');
    fs.writeFileSync(untouchedPath, kListSampleLine.join('\n'));
    const untouchedEditor = await vscode.window.showTextDocument(await vscode.workspace.openTextDocument(untouchedPath));
    await waitForHiddenLines(untouchedEditor, [1, 4, 8, 12], 'foldOnOpen folds the file');
    const reopenUntouched = async () => {
        await vscode.commands.executeCommand('editor.unfoldAll');
        await waitForHiddenLines(untouchedEditor, [], 'unfolded before the reopen');
        controller.forgetDocument(untouchedEditor.document);
        await controller.handleActiveEditor(untouchedEditor);
    };
    await vscode.workspace.getConfiguration('commentFold').update('types', ['doc', 'plain'], vscode.ConfigurationTarget.Global);
    await waitUntil(() => controller.getSettings(untouchedEditor.document).types.length === 2, 'the types setting is read again');
    await reopenUntouched();
    await waitForHiddenLines(untouchedEditor, [4, 8, 12], 'a file that was only opened follows the new types');
    await vscode.workspace.getConfiguration('commentFold').update('foldOnOpen', false, vscode.ConfigurationTarget.Global);
    await waitUntil(() => controller.getSettings(untouchedEditor.document).foldOnOpen === false, 'the foldOnOpen setting is read again');
    await reopenUntouched();
    assert.deepEqual(listFoldedTypes(controller, untouchedEditor.document), [], 'and the new foldOnOpen');
    await vscode.workspace.getConfiguration('commentFold').update('types', undefined, vscode.ConfigurationTarget.Global);
    await vscode.workspace.getConfiguration('commentFold').update('foldOnOpen', undefined, vscode.ConfigurationTarget.Global);

    // 8) 기본 단축키가 다른 기본 단축키와 겹치지 않는다
    await vscode.commands.executeCommand('workbench.action.openDefaultKeybindingsFile');
    await waitUntil(() => vscode.window.activeTextEditor !== undefined && vscode.window.activeTextEditor.document.getText().includes('commentFold.toggle'), 'default keybindings open');
    // 키 이름은 자판 배치를 따른다(`/` 가 한국어 · 미국 배치에서 `oem_2`) — 이 확장 줄에서 읽어 같은 키를 쓰는 줄을 모두 본다.
    const listDefaultLine = vscode.window.activeTextEditor.document.getText().split('\n');
    const ownLine = listDefaultLine.find((line) => line.includes('"commentFold.toggle"'));
    const keyMatch = /"key":\s*("[^"]+")/.exec(ownLine);
    assert.ok(keyMatch, `the default key is listed: ${ownLine}`);
    const listKeyLine = listDefaultLine.filter((line) => line.includes(`"key": ${keyMatch[1]}`) || line.includes(`"key":${keyMatch[1]}`));
    assert.ok(listKeyLine.every((line) => line.includes('commentFold.toggle')), `the default key is not taken by another command:\n${listKeyLine.join('\n')}`);
}

/** @brief 결과(PASS, 또는 FAIL 과 오류)를 작업 폴더의 integration-result.txt 에 남깁니다 — 확장 호스트의 오류는 부른 쪽 콘솔에 나오지 않아 도구가 이 파일을 출력한다. */
async function run() {
    const resultPath = path.join(vscode.workspace.workspaceFolders[0].uri.fsPath, 'integration-result.txt');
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
