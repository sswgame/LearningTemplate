// VS Code 배선: clangd 연결 · 입력 창 · 편집 적용 · 전구. 명령은 commands.ts 의 표가 정한다.
import { resolve } from 'node:path';
import * as vscode from 'vscode';
import { Command, commandId, COMMANDS, cursorAt, Invocation } from './commands';
import { databaseDirectory, unindexed } from './core/indexState';
import { Style } from './core/initializerList';
import { Pin } from './core/pins';
import { hasMixedEol, Lines } from './core/text';
import { VersionCache } from './core/versionCache';
import { AccessorStyle } from './features/generate';
import { marksAt } from './features/highlight';
import { DocumentSymbol, FeatureResult, Host } from './features/host';
import { Highlights } from './highlights';
import { Ui } from './ui';

/** vscode-clangd 가 내보내는 API. https://github.com/clangd/vscode-clangd/blob/master/api/vscode-clangd.d.ts */
interface ClangdExtension {
    getApi(version: 1): { languageClient?: { sendRequest<T>(method: string, params: unknown): Promise<T> } };
}

interface ClangdHost extends Host {
    /** 다른 파일의 사용처에 기대는 요청을 보냈는가 */
    usedIndex: boolean;
}

async function clangdHost(): Promise<ClangdHost> {
    const extension = vscode.extensions.getExtension<ClangdExtension>('llvm-vs-code-extensions.vscode-clangd');
    if (!extension) throw new Error('vscode-clangd 확장이 없습니다');
    const client = (await extension.activate()).getApi(1).languageClient;
    if (!client) throw new Error('clangd 가 아직 시작되지 않았습니다(clangd.enable 확인)');
    const host: ClangdHost = {
        usedIndex: false,
        request: <T>(method: string, params: unknown) => {
            if (/^textDocument\/(references|implementation|definition)$/.test(method)) host.usedIndex = true;
            return client.sendRequest<T>(method, params);
        },
        // 문서를 열면 vscode-clangd 의 언어 클라이언트가 didOpen 을 보낸다
        open: async uri => (await vscode.workspace.openTextDocument(vscode.Uri.parse(uri))).getText(),
        read: async uri => {
            const target = vscode.Uri.parse(uri);
            const open = vscode.workspace.textDocuments.find(d => d.uri.toString() === target.toString());
            if (open) return open.getText();
            const text = new TextDecoder().decode(await vscode.workspace.fs.readFile(target));
            // VS Code 는 섞인 줄바꿈을 한 가지로 맞춰 연다. 편집 위치는 연 글을 기준으로 해야 맞는다
            return hasMixedEol(text) ? (await vscode.workspace.openTextDocument(target)).getText() : text;
        },
        canonical: uri => vscode.Uri.parse(uri).toString(),
        referenceLimit: referenceLimit(clangdArguments()),
    };
    return host;
}

const clangdArguments = (): string[] => vscode.workspace.getConfiguration('clangd').get<string[]>('arguments', []);

/** clangd 의 기본 상한은 1000 이다(`clangd --help-hidden` 의 --limit-references). */
function referenceLimit(args: string[]): number {
    const value = args.map(a => /^--?limit-references=(\d+)$/.exec(a)?.[1]).find(v => v !== undefined);
    return value === undefined ? 1000 : Number(value);
}

/** 색인이 덜 끝났으면 사용처가 빠질 수 있다고 묻는다. */
async function confirmIndex(uri: vscode.Uri): Promise<boolean> {
    const flag = clangdArguments().map(a => /^--?compile-commands-dir=(.+)$/.exec(a)?.[1]).find(v => v !== undefined);
    // getConfiguration 은 `${workspaceFolder}` 를 펼치지 않는다. 상대 경로는 작업 영역 기준
    const workspace = vscode.workspace.getWorkspaceFolder(uri)?.uri.fsPath ?? '';
    const folder = flag ? resolve(workspace, flag.replace(/\$\{workspaceFolder\}/g, workspace)) : databaseDirectory(uri.fsPath);
    const state = folder ? unindexed(folder) : undefined;
    if (state && state.missing === 0) return true;
    const detail = state
        ? `색인 파일이 없는 소스 ${state.missing} / ${state.total}. 색인 중이면 다른 파일의 사용처가 빠질 수 있습니다.`
        : 'compile_commands.json 을 찾지 못해 색인 상태를 알 수 없습니다. 다른 파일의 사용처가 빠질 수 있습니다.';
    return await vscode.window.showWarningMessage('clangd 색인이 끝나지 않았을 수 있습니다', { modal: true, detail }, '그래도 적용') !== undefined;
}

function readStyle(document: vscode.TextDocument): Style & AccessorStyle {
    const config = vscode.workspace.getConfiguration('clangdAssist', document.uri);
    const editor = vscode.workspace.getConfiguration('editor', document);
    const tabSize = Number(editor.get('tabSize', 4));
    return {
        listStyle: config.get('initializerList.style', 'leadingComma'),
        bracket: config.get('initializerList.bracket', 'brace'),
        padInside: config.get('initializerList.padInside', true),
        indentUnit: editor.get('insertSpaces', true) ? ' '.repeat(tabSize) : '\t',
        getterPrefix: config.get('accessor.getterPrefix', 'get'),
        setterPrefix: config.get('accessor.setterPrefix', 'set'),
    };
}

const highlights = new Highlights(async (uri, position) => marksAt(await clangdHost(), uri, position));

const ui: Ui = {
    input: async (title, value) => vscode.window.showInputBox({ title, value, ignoreFocusOut: true }),
    pick: async (title, items) => vscode.window.showQuickPick(items, { title, ignoreFocusOut: true, matchOnDescription: true }),
    pickMany: async (title, labels) => vscode.window.showQuickPick(labels, { title, canPickMany: true, ignoreFocusOut: true }),
    folder: async (label, near) => {
        const [folder] = await vscode.window.showOpenDialog({
            canSelectFiles: false, canSelectFolders: true, canSelectMany: false, openLabel: label,
            defaultUri: vscode.Uri.joinPath(vscode.Uri.parse(near), '..'),
        }) ?? [];
        return folder?.fsPath;
    },
    sourceFiles: async () => (await vscode.workspace.findFiles('**/*.{c,cc,cpp,cxx,h,hh,hpp,hxx,inl}', '**/{node_modules,build,.cache,out}/**'))
        .map(file => file.toString()),
    pins: uri => highlights.board(uri),
    showPins: uri => highlights.show(uri),
};

const output = vscode.window.createOutputChannel('clangd Assist');

async function apply(result: FeatureResult): Promise<void> {
    const workspaceEdit = new vscode.WorkspaceEdit();
    for (const [uri, file] of result.edits) {
        const target = vscode.Uri.parse(uri);
        // 계산하는 사이에 글이 바뀌었으면 위치가 어긋난다
        if ((await vscode.workspace.openTextDocument(target)).getText() !== file.text) {
            throw new Error(`${target.fsPath} 가 그 사이에 바뀌었습니다. 다시 실행하세요.`);
        }
        const lines = new Lines(file.text);
        for (const edit of file.edits) {
            const { start, end } = lines.rangeOf(edit.start, edit.end);
            workspaceEdit.replace(target, new vscode.Range(start.line, start.character, end.line, end.character), edit.newText);
        }
    }
    if (result.rename) workspaceEdit.renameFile(vscode.Uri.parse(result.rename.from), vscode.Uri.parse(result.rename.to));
    if ((result.edits.size || result.rename) && !await vscode.workspace.applyEdit(workspaceEdit)) throw new Error('편집을 적용하지 못했습니다');
    if (result.reveal) {
        const { uri, range } = result.reveal;
        const selection = range && new vscode.Range(range.start.line, range.start.character, range.end.line, range.end.character);
        await vscode.window.showTextDocument(vscode.Uri.parse(uri), selection ? { selection } : {});
    }
    if (result.message) void vscode.window.showInformationMessage(result.message);
    if (result.unresolved.length === 0) return;
    // 옮긴 파일의 항목은 새 자리를 가리킨다
    const items = result.unresolved.map(item => (item.uri === result.rename?.from ? { ...item, uri: result.rename.to } : item));
    output.appendLine(`직접 확인할 곳 ${items.length}`);
    for (const item of items) {
        output.appendLine(`  ${vscode.Uri.parse(item.uri).fsPath}:${item.position.line + 1}:${item.position.character + 1}  ${item.reason}`);
    }
    const choice = await vscode.window.showWarningMessage(`직접 확인할 곳 ${items.length} 곳`, '목록 보기');
    if (!choice) return;
    output.show(true);
    const picked = await vscode.window.showQuickPick(items.map(item => ({
        label: item.reason,
        description: `${vscode.workspace.asRelativePath(vscode.Uri.parse(item.uri))}:${item.position.line + 1}`,
        item,
    })), { placeHolder: '이동할 곳' });
    if (picked) {
        const position = new vscode.Position(picked.item.position.line, picked.item.position.character);
        await vscode.window.showTextDocument(vscode.Uri.parse(picked.item.uri), { selection: new vscode.Range(position, position) });
    }
}

async function runCommand(command: Command, editor: vscode.TextEditor): Promise<void> {
    try {
        const host = await clangdHost();
        const invocation: Invocation = {
            host, ui, uri: editor.document.uri.toString(), position: editor.selection.active, selection: editor.selection,
            style: readStyle(editor.document),
        };
        // 입력 창을 띄우는 기능이 있어 진행 표시는 창 아래에만 둔다
        const result = await vscode.window.withProgress(
            { location: vscode.ProgressLocation.Window, title: `clangd Assist: ${command.title}` },
            async () => command.run(invocation));
        if (!result) return;
        const changes = result.edits.size > 0 || result.rename !== undefined;
        if (changes && host.usedIndex && !await confirmIndex(editor.document.uri)) return;
        await apply(result);
    } catch (error) {
        void vscode.window.showErrorMessage(`clangd Assist: ${error instanceof Error ? error.message : String(error)}`);
    }
}

/** 테스트가 읽는 창구: 그 문서에 고정한 강조 */
export interface Api { pins(uri: string): readonly Pin[] }

export function activate(context: vscode.ExtensionContext): Api {
    context.subscriptions.push(output, highlights);
    for (const command of COMMANDS) {
        context.subscriptions.push(vscode.commands.registerTextEditorCommand(commandId(command), editor => runCommand(command, editor)));
    }
    // 전구는 커서 자리에 맞는 것만 띄운다. 나머지는 명령 팔레트에서 한다
    const symbolCache = new VersionCache<DocumentSymbol[] | null>();
    context.subscriptions.push(vscode.workspace.onDidCloseTextDocument(document => symbolCache.delete(document.uri.toString())));
    const lights = COMMANDS.flatMap(command => (command.light ? [{ command, ...command.light }] : []));
    const actionTypes = [...new Set(lights.map(l => l.actionType))].map(actionType => vscode.CodeActionKind.Empty.append(actionType));
    context.subscriptions.push(vscode.languages.registerCodeActionsProvider(['cpp', 'c'], {
        provideCodeActions: async (document, range) => {
            const uri = document.uri.toString();
            // clangd 가 아직 뜨지 않았으면 전구를 띄우지 않는다
            const symbols = await symbolCache.get(uri, document.version, async () => (await clangdHost())
                .request<DocumentSymbol[] | null>('textDocument/documentSymbol', { textDocument: { uri } })).catch(() => null);
            const cursor = cursorAt(symbols ?? [], range.start, document.lineAt(range.start.line).text, !range.isEmpty);
            return lights.filter(l => l.when(cursor)).map(({ command, actionType }) => {
                const item = new vscode.CodeAction(command.title, vscode.CodeActionKind.Empty.append(actionType));
                item.command = { command: commandId(command), title: command.title };
                return item;
            });
        },
    }, { providedCodeActionKinds: actionTypes }));
    return { pins: uri => highlights.board(uri).all };
}
