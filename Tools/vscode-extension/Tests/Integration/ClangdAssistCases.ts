// clangd Assist 의 통합 테스트. 진짜 vscode-clangd 를 함께 띄워 명령 → 편집 적용 → 오류 진단 0 → 실행 취소 순으로 본다.
import assert from 'node:assert/strict';
import { readdirSync } from 'node:fs';
import { join } from 'node:path';
import * as vscode from 'vscode';
import type { ClangdAssist } from '../../Source/ClangdAssist/ClangdAssist';
import { hasMixedEol } from '../../Source/Common/CppText';
import { findClangd } from '../ClangdAssist/Clangd/StdioHost';
import { writeFiles } from '../Common/TempFolder';
import { waitUntil } from '../Common/Wait';
import { activateFeature, getRoot, makeRun } from './Case';

const kFiles: Record<string, string> = {
    'shapes.h': `#pragma once
struct Box
{
    Box();
    int area() const;
    int _width;
    int _height;
};
`,
    'shapes.cpp': `#include "shapes.h"
Box::Box()
    : _height{ 1 }
    , _width{ 2 }
{
}
int Box::area() const
{
    return _width * _height;
}
`,
    'logic.cpp': `int pick(bool a, bool b)
{
    if (a)
    {
        if (b)
        {
            return 1;
        }
    }
    return 0;
}
bool neither(bool a, bool b)
{
    return !a && !b;
}
int larger(int x, int y)
{
    if (x > y)
        return x;
    else
        return y;
}
`,
    'value.h': `#pragma once
struct Value
{
    int _number;
};
`,
    // 줄바꿈이 섞인 파일
    'mixed.h': '#pragma once\r\nstruct Mixed;\nstruct Other;\r\n',
    'value.cpp': `#include "value.h"
int read(const Value& value) { return value._number; }
`,
};

const delay = (ms: number): Promise<void> => new Promise(done => setTimeout(done, ms));

const uriOf = (file: string): vscode.Uri => vscode.Uri.file(join(getRoot(), file));

async function open(file: string, needle: string): Promise<vscode.TextEditor> {
    const editor = await vscode.window.showTextDocument(await vscode.workspace.openTextDocument(uriOf(file)));
    await waitUntil(async () =>
        (await vscode.commands.executeCommand<vscode.DocumentSymbol[] | undefined>('vscode.executeDocumentSymbolProvider', editor.document.uri))?.length, `${file} 의 문서 심볼`, 60000);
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
        await waitUntil(() => target.getText() !== before, `${command} 의 편집`);
        assert.match(target.getText(), expected, target.getText());
        await delay(1500);
        assert.deepEqual(errors(target.uri), [], target.getText());
        await vscode.window.showTextDocument(target);
        if (!vscode.window.state.focused) return ' (창에 포커스가 없어 실행 취소 확인은 건너뜀)';
        await vscode.commands.executeCommand('undo');
        await waitUntil(() => target.getText() === before, `${command} 의 실행 취소`);
        return '';
    } finally {
        // 앞 시나리오가 져도 다음 시나리오는 처음 글에서 시작한다
        if (target.getText() !== before) {
            await vscode.window.showTextDocument(target);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }
}

let s_feature: ClangdAssist;

const readPinnedLines = (editor: vscode.TextEditor): string =>
    s_feature.pins(editor.document.uri.toString()).flatMap(pin => pin.marks.map(mark => mark.range.start.line)).join(',');

const kListCase: [string, () => Promise<string | void>][] = [
    ['전구에 커서 자리의 명령이 뜬다', async () => {
        const editor = await open('logic.cpp', 'if (b)');
        const actions = await waitUntil(async () => {
            const found = await vscode.commands.executeCommand<vscode.CodeAction[]>('vscode.executeCodeActionProvider', editor.document.uri, editor.selection);
            return found.some(a => a.title === '중첩 if 합치기') ? found : undefined;
        }, '코드 액션');
        assert.ok(!actions.some(a => a.title === '== · != 생성'), '함수 안에서는 클래스 명령이 뜨지 않는다');
    }],
    ['중첩 if 합치기', () => applyAndUndo('mergeIf', 'logic.cpp', 'if (b)', 'logic.cpp', /if \(a && b\)/)],
    ['De Morgan 적용', () => applyAndUndo('deMorgan', 'logic.cpp', '&& !b', 'logic.cpp', /!\(a \|\| b\)/)],
    ['if 를 ?: 로', () => applyAndUndo('toConditional', 'logic.cpp', 'if (x > y)', 'logic.cpp', /return x > y \? x : y;/)],
    ['초기화 목록 정렬', () => applyAndUndo('sortInitializers', 'shapes.cpp', 'Box()', 'shapes.cpp', /_width\{ 2 \}[\s\S]*_height\{ 1 \}/)],
    ['== · != 생성', () => applyAndUndo('generateEquality', 'value.h', 'Value', 'value.h', /operator==/)],
    ['사용처 강조 고정: 편집을 따라 옮기고 다시 부르면 풀린다', async () => {
        const editor = await open('shapes.cpp', '_width * _height');
        const lines = (): string => readPinnedLines(editor);
        await vscode.commands.executeCommand('clangdAssist.pinHighlight');
        await waitUntil(() => lines() === '3,8', '초기화 목록과 area() 의 _width 고정');
        try {
            await editor.edit(builder => builder.insert(new vscode.Position(0, 0), '// 주석\n'));
            assert.equal(lines(), '4,9', '편집 사건에서 바로 옮긴다');
            await delay(1500);
            assert.equal(lines(), '4,9', 'clangd 에 다시 물은 뒤에도 같다');
            await open('shapes.cpp', '_width * _height');
            await vscode.commands.executeCommand('clangdAssist.pinHighlight');
            await waitUntil(() => lines() === '', '고정 해제');
        } finally {
            await vscode.window.showTextDocument(editor.document);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }],
    ['고정한 줄을 지우면 남은 사용처로 다시 묻는다', async () => {
        const editor = await open('shapes.cpp', '_width * _height');
        const lines = (): string => readPinnedLines(editor);
        await vscode.commands.executeCommand('clangdAssist.pinHighlight');
        await waitUntil(() => lines() === '3,8', '초기화 목록과 area() 의 _width 고정');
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
            await waitUntil(() => /class Name\r?\n\{\r?\npublic:\r?\n {4}Name\(\);\r?\n\r?\nprivate:\r?\n {4}\r?\n\};/.test(editor.document.getText()), '클래스 스니펫');
        } finally {
            await vscode.window.showTextDocument(editor.document);
            await vscode.commands.executeCommand('workbench.action.files.revert');
        }
    }],
    ['짝 선언 · 정의로 이동', async () => {
        await open('shapes.cpp', 'return _width');
        await vscode.commands.executeCommand('clangdAssist.goToCounterpart');
        await waitUntil(() => {
            const editor = vscode.window.activeTextEditor;
            return editor?.document.uri.path.endsWith('/shapes.h') && editor.document.lineAt(editor.selection.active.line).text.includes('int area() const;');
        }, '함수 몸통에서 선언으로');
    }],
];

/** 작업 폴더에 소스 · 컴파일 DB 를 쓰고, vscode-clangd 가 뜨기 전에 clangd 의 자리를 작업 폴더 설정에 적는다. */
async function prepare(): Promise<void> {
    writeFiles(getRoot(), {
        ...kFiles,
        'compile_commands.json': JSON.stringify(Object.keys(kFiles).filter(file => file.endsWith('.cpp')).map(file => ({ directory: getRoot(), file, arguments: ['clang++', '-std=c++17', '-c', file] }))),
    });
    const clangd = vscode.workspace.getConfiguration('clangd');
    await clangd.update('path', findClangd(), vscode.ConfigurationTarget.Workspace);
    await clangd.update('checkUpdates', false, vscode.ConfigurationTarget.Workspace);
    await clangd.update('arguments', ['--background-index'], vscode.ConfigurationTarget.Workspace);
    // 색인이 덜 끝난 채 다른 파일을 고치면 확인 창이 뜨고, 테스트 모드는 창을 거절한다
    await open('shapes.cpp', 'Box');
    await waitUntil(() => {
        try {
            const names = readdirSync(join(getRoot(), '.cache/clangd/index'));
            return ['shapes.cpp', 'logic.cpp', 'value.cpp'].every(file => names.some(name => name.startsWith(`${file}.`)));
        } catch {
            return false;   // 아직 폴더가 없다
        }
    }, 'clangd 색인', 60000);
}

export const run = makeRun(async () => {
    await prepare();
    s_feature = await activateFeature<ClangdAssist>('clangdAssist');
    const notes: string[] = [];
    const failures: string[] = [];
    for (const [name, body] of kListCase) {
        try {
            const note = await body();
            if (note) notes.push(`${name}${note}\n`);
        } catch (error) {
            failures.push(`${name}: ${error.message}`);
        }
    }
    if (failures.length > 0) throw new Error(`${failures.length} / ${kListCase.length} 가 졌다\n${failures.join('\n')}`);
    return notes.join('');
});
