// VS Code 확장 호스트 안에서 도는 시나리오. 명령 → 편집 적용 → 오류 진단 0 → 실행 취소 순으로 본다.
import assert from 'node:assert/strict';
import { writeFileSync } from 'node:fs';
import * as vscode from 'vscode';
import { hasMixedEol } from '../../Source/Common/CppText';

const delay = (ms: number): Promise<void> => new Promise(done => setTimeout(done, ms));

/** detail 은 시간 초과 때 덧붙일 그때의 상태(무엇이 남았는지 보고서만 보고 알게) */
async function until<T>(what: string, probe: () => T | undefined | Promise<T | undefined>, ms = 60000, detail: () => string = () => ''): Promise<T> {
    for (const end = Date.now() + ms; Date.now() < end; await delay(200)) {
        const value = await probe();
        if (value) return value;
    }
    throw new Error(`시간 초과: ${what} ${detail()}`.trimEnd());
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

/**
 * 명령을 돌려 `changed` 파일이 바뀔 때까지 기다리고, 기대한 글인지 본 뒤 되돌린다. 돌려주는 글은 보고서에 덧붙일 알림.
 * `undo` 명령은 포커스가 있는 편집기로 간다. VS Code 창이 OS 포커스를 못 받으면 편집기 대신 숨은 입력 칸의 실행 취소가 돌아
 * 문서가 그대로다(2026-12-25: 같은 코드로 한 번 지고 두 번 통과했다. 창 포커스가 원인이라는 것은 재현하지 못한 가설이다).
 * 그런 실행은 실행 취소 확인을 건너뛰고 보고서에 적는다.
 */
async function applyAndUndo(command: string, file: string, needle: string, changed: string, expected: RegExp): Promise<string> {
    const target = await vscode.workspace.openTextDocument(uriOf(changed));
    await open(file, needle);
    const before = target.getText();
    try {
        await vscode.commands.executeCommand(`clangdAssist.${command}`);
        await until(`${command} 의 편집`, () => target.getText() !== before);
        assert.match(target.getText(), expected, target.getText());
        await delay(1500);
        assert.deepEqual(errors(target.uri), [], target.getText());
        await vscode.window.showTextDocument(target);
        if (!vscode.window.state.focused) return ' (창에 포커스가 없어 실행 취소 확인은 건너뜀)';
        await vscode.commands.executeCommand('undo');
        await until(`${command} 의 실행 취소`, () => target.getText() === before, 10000,
            () => `창 포커스 ${vscode.window.state.focused} 활성 편집기 ${vscode.window.activeTextEditor?.document.uri.fsPath} 글 ${JSON.stringify(target.getText())}`);
        return '';
    } finally {
        // 앞 시나리오가 져도 다음 시나리오는 처음 글에서 시작한다
        if (target.getText() !== before) {
            await vscode.window.showTextDocument(target);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }
}

const CASES: [string, () => Promise<string | void>][] = [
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
    ['사용처 강조 고정: 편집을 따라 옮기고 다시 부르면 풀린다', async () => {
        const editor = await open('shapes.cpp', '_width * _height');
        const api = vscode.extensions.getExtension('sw.clangd-assist')!.exports as { pins(uri: string): readonly { marks: { range: { start: { line: number } } }[] }[] };
        const lines = (): string => api.pins(editor.document.uri.toString()).flatMap(pin => pin.marks.map(mark => mark.range.start.line)).join(',');
        await vscode.commands.executeCommand('clangdAssist.pinHighlight');
        await until('초기화 목록과 area() 의 _width 고정', () => lines() === '3,8', 20000, lines);
        try {
            await editor.edit(builder => builder.insert(new vscode.Position(0, 0), '// 주석\n'));
            assert.equal(lines(), '4,9', '편집 사건에서 바로 옮긴다');
            await delay(1500);
            assert.equal(lines(), '4,9', 'clangd 에 다시 물은 뒤에도 같다');
            await open('shapes.cpp', '_width * _height');
            await vscode.commands.executeCommand('clangdAssist.pinHighlight');
            await until('고정 해제', () => lines() === '', 20000, lines);
        } finally {
            await vscode.window.showTextDocument(editor.document);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }],
    ['고정한 줄을 지우면 남은 사용처로 다시 묻는다', async () => {
        const editor = await open('shapes.cpp', '_width * _height');
        const api = vscode.extensions.getExtension('sw.clangd-assist')!.exports as { pins(uri: string): readonly { marks: { range: { start: { line: number } } }[] }[] };
        const lines = (): string => api.pins(editor.document.uri.toString()).flatMap(pin => pin.marks.map(mark => mark.range.start.line)).join(',');
        await vscode.commands.executeCommand('clangdAssist.pinHighlight');
        await until('초기화 목록과 area() 의 _width 고정', () => lines() === '3,8', 20000, lines);
        try {
            await editor.edit(builder => builder.delete(editor.document.lineAt(8).rangeIncludingLineBreak));
            await delay(1500);
            assert.equal(lines(), '3');
            await vscode.commands.executeCommand('clangdAssist.clearHighlights');
        } finally {
            await vscode.window.showTextDocument(editor.document);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }],
    ['VS Code 는 섞인 줄바꿈을 맞춰 연다(닫힌 파일도 연 글로 견주는 까닭)', async () => {
        const raw = new TextDecoder().decode(await vscode.workspace.fs.readFile(uriOf('mixed.h')));
        assert.ok(hasMixedEol(raw));
        assert.ok(!hasMixedEol((await vscode.workspace.openTextDocument(uriOf('mixed.h'))).getText()));
    }],
    ['스니펫이 편집기 들여쓰기로 들어간다', async () => {
        const editor = await open('shapes.cpp', '#include');
        const end = editor.document.lineAt(editor.document.lineCount - 1).range.end;
        editor.selection = new vscode.Selection(end, end);
        try {
            await vscode.commands.executeCommand('editor.action.insertSnippet', { langId: 'cpp', name: '클래스' });
            await until('클래스 스니펫', () => /class Name\r?\n\{\r?\npublic:\r?\n {4}Name\(\);\r?\n\r?\nprivate:\r?\n {4}\r?\n\};/.test(editor.document.getText()),
                10000, () => JSON.stringify(editor.document.getText().slice(-120)));
        } finally {
            await vscode.window.showTextDocument(editor.document);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }],
    ['짝 선언 · 정의로 이동', async () => {
        await open('shapes.cpp', 'return _width');
        await vscode.commands.executeCommand('clangdAssist.goToCounterpart');
        await until('함수 몸통에서 선언으로', () => {
            const editor = vscode.window.activeTextEditor;
            return editor?.document.uri.path.endsWith('/shapes.h') && editor.document.lineAt(editor.selection.active.line).text.includes('int area() const;');
        }, 20000, () => `활성 편집기 ${vscode.window.activeTextEditor?.document.uri.fsPath}:${vscode.window.activeTextEditor?.selection.active.line}`);
    }],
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
            lines.push(`통과 ${name}${await body() ?? ''}`);
        } catch (error) {
            failed += 1;
            lines.push(`실패 ${name}: ${error instanceof Error ? error.message : String(error)}`);
        }
        writeFileSync(process.env.CLANGD_ASSIST_REPORT!, lines.join('\n') + `\n통과 ${lines.length - failed} 실패 ${failed}\n`);
    }
    if (failed) throw new Error(`실패 ${failed}`);
}
