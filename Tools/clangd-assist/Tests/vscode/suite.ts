// VS Code 확장 호스트 안에서 도는 시나리오. 명령 → 편집 적용 → 오류 진단 0 → 실행 취소 순으로 본다.
import assert from 'node:assert/strict';
import { writeFileSync } from 'node:fs';
import * as vscode from 'vscode';

const delay = (ms: number): Promise<void> => new Promise(done => setTimeout(done, ms));

async function until<T>(what: string, probe: () => T | undefined | Promise<T | undefined>, ms = 60000): Promise<T> {
    for (const end = Date.now() + ms; Date.now() < end; await delay(200)) {
        const value = await probe();
        if (value) return value;
    }
    throw new Error(`시간 초과: ${what}`);
}

const uriOf = (file: string): vscode.Uri => vscode.Uri.joinPath(vscode.workspace.workspaceFolders![0].uri, file);

async function open(file: string, needle: string): Promise<vscode.TextEditor> {
    const editor = await vscode.window.showTextDocument(await vscode.workspace.openTextDocument(uriOf(file)));
    await until(`${file} 의 문서 심볼`, async () =>
        (await vscode.commands.executeCommand<vscode.DocumentSymbol[] | undefined>('vscode.executeDocumentSymbolProvider', editor.document.uri))?.length);
    const index = editor.document.getText().indexOf(needle);
    assert.ok(index >= 0, needle);
    const position = editor.document.positionAt(index);
    editor.selection = new vscode.Selection(position, position);
    return editor;
}

const errors = (uri: vscode.Uri): string[] => vscode.languages.getDiagnostics(uri)
    .filter(d => d.severity === vscode.DiagnosticSeverity.Error).map(d => `${d.range.start.line + 1} ${d.message}`);

/** 명령을 돌려 `changed` 파일이 바뀔 때까지 기다리고, 기대한 글인지 본 뒤 되돌린다. */
async function applyAndUndo(command: string, file: string, needle: string, changed: string, expected: RegExp): Promise<void> {
    const target = await vscode.workspace.openTextDocument(uriOf(changed));
    const editor = await open(file, needle);
    const before = target.getText();
    try {
    await vscode.commands.executeCommand(`clangdAssist.${command}`);
    await until(`${command} 의 편집`, () => target.getText() !== before);
    assert.match(target.getText(), expected, target.getText());
    await delay(1500);
    assert.deepEqual(errors(target.uri), [], target.getText());
    await vscode.window.showTextDocument(target);
    await vscode.commands.executeCommand('undo');
    await until(`${command} 의 실행 취소`, () => target.getText() === before, 10000);
    } finally {
        // 앞 시나리오가 져도 다음 시나리오는 처음 글에서 시작한다
        if (target.getText() !== before) {
            await vscode.window.showTextDocument(target);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }
    assert.equal(editor.document.uri.scheme, 'file');
}

const CASES: [string, () => Promise<void>][] = [
    ['전구에 커서 자리의 명령이 뜬다', async () => {
        const editor = await open('logic.cpp', 'if (b)');
        const actions = await until('코드 액션', async () => {
            const found = await vscode.commands.executeCommand<vscode.CodeAction[]>('vscode.executeCodeActionProvider', editor.document.uri, editor.selection);
            return found.some(a => a.title === '중첩 if 합치기') ? found : undefined;
        });
        assert.ok(!actions.some(a => a.title === '== · != 생성'), '함수 안에서는 클래스 명령이 뜨지 않는다');
    }],
    ['중첩 if 합치기', () => applyAndUndo('mergeIf', 'logic.cpp', 'if (b)', 'logic.cpp', /if \(a && b\)/)],
    ['De Morgan 적용', () => applyAndUndo('deMorgan', 'logic.cpp', '&& !b', 'logic.cpp', /!\(a \|\| b\)/)],
    ['if 를 ?: 로', () => applyAndUndo('toConditional', 'logic.cpp', 'if (x > y)', 'logic.cpp', /return x > y \? x : y;/)],
    ['초기화 목록 정렬', () => applyAndUndo('sortInitializers', 'shapes.cpp', 'Box()', 'shapes.cpp', /_width\{ 2 \}[\s\S]*_height\{ 1 \}/)],
    ['== · != 생성', () => applyAndUndo('generateEquality', 'value.h', 'Value', 'value.h', /operator==/)],
];

export async function run(): Promise<void> {
    // 색인이 덜 끝난 채 다른 파일을 고치면 확인 창이 뜨고, 테스트 모드는 창을 거절한다
    await open('shapes.cpp', 'Box');
    const index = uriOf('.cache/clangd/index');
    await until('clangd 색인', async () => {
        const names = await vscode.workspace.fs.readDirectory(index).then(list => list.map(([name]) => name), () => []);
        return ['shapes.cpp', 'logic.cpp', 'value.cpp'].every(file => names.some(n => n.startsWith(`${file}.`)));
    }, 120000);
    const lines: string[] = [];
    let failed = 0;
    for (const [name, body] of CASES) {
        try {
            await body();
            lines.push(`통과 ${name}`);
        } catch (error) {
            failed += 1;
            lines.push(`실패 ${name}: ${error instanceof Error ? error.message : String(error)}`);
        }
        writeFileSync(process.env.CLANGD_ASSIST_REPORT!, lines.join('\n') + `\n통과 ${lines.length - failed} 실패 ${failed}\n`);
    }
    if (failed) throw new Error(`실패 ${failed}`);
}
