// VS Code 배선: 명령 · 코드 액션 · 시그니처 편집 창 · 편집 적용.
import * as vscode from 'vscode';
import { Lines } from './core/text';
import { Style } from './core/initializerList';
import { NewSignature } from './core/signature';
import { addMissingInitializers, sortInitializers } from './features/constructors';
import { changeSignature, readSignature } from './features/changeSignature';
import { AccessorStyle, generateAccessors, generateDefinitions } from './features/generate';
import { FeatureResult, Host } from './features/host';

/** vscode-clangd 가 내보내는 API. https://github.com/clangd/vscode-clangd/blob/master/api/vscode-clangd.d.ts */
interface ClangdExtension {
    getApi(version: 1): { languageClient?: { sendRequest<T>(method: string, params: unknown): Promise<T> } };
}

async function clangdHost(): Promise<Host> {
    const extension = vscode.extensions.getExtension<ClangdExtension>('llvm-vs-code-extensions.vscode-clangd');
    if (!extension) throw new Error('vscode-clangd 확장이 없습니다');
    const client = (await extension.activate()).getApi(1).languageClient;
    if (!client) throw new Error('clangd 가 아직 시작되지 않았습니다(clangd.enable 확인)');
    return {
        request: <T>(method: string, params: unknown) => client.sendRequest<T>(method, params),
        // 문서를 열면 vscode-clangd 의 언어 클라이언트가 didOpen 을 보낸다
        open: async uri => (await vscode.workspace.openTextDocument(vscode.Uri.parse(uri))).getText(),
        canonical: uri => vscode.Uri.parse(uri).toString(),
        referenceLimit: referenceLimit(vscode.workspace.getConfiguration('clangd').get<string[]>('arguments', [])),
    };
}

/** clangd 의 기본 상한은 1000 이다(`clangd --help-hidden` 의 --limit-references). */
function referenceLimit(args: string[]): number {
    const value = args.map(a => /^--?limit-references=(\d+)$/.exec(a)?.[1]).find(v => v !== undefined);
    return value === undefined ? 1000 : Number(value);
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
    if (result.edits.size && !await vscode.workspace.applyEdit(workspaceEdit)) throw new Error('편집을 적용하지 못했습니다');
    if (result.message) void vscode.window.showInformationMessage(result.message);
    if (result.unresolved.length === 0) return;
    output.appendLine(`직접 확인할 곳 ${result.unresolved.length}`);
    for (const item of result.unresolved) {
        output.appendLine(`  ${vscode.Uri.parse(item.uri).fsPath}:${item.position.line + 1}:${item.position.character + 1}  ${item.reason}`);
    }
    const choice = await vscode.window.showWarningMessage(`직접 확인할 곳 ${result.unresolved.length} 곳`, '목록 보기');
    if (!choice) return;
    output.show(true);
    const picked = await vscode.window.showQuickPick(result.unresolved.map(item => ({
        label: item.reason,
        description: `${vscode.workspace.asRelativePath(vscode.Uri.parse(item.uri))}:${item.position.line + 1}`,
        item,
    })), { placeHolder: '이동할 곳' });
    if (picked) {
        const position = new vscode.Position(picked.item.position.line, picked.item.position.character);
        await vscode.window.showTextDocument(vscode.Uri.parse(picked.item.uri), { selection: new vscode.Range(position, position) });
    }
}

type Action = (host: Host, editor: vscode.TextEditor) => Promise<FeatureResult | undefined>;

const uriOf = (editor: vscode.TextEditor): string => editor.document.uri.toString();

const ACTIONS: { command: string; title: string; kind: vscode.CodeActionKind; run: Action }[] = [
    {
        command: 'clangdAssist.addMissingInitializers', title: '빠진 멤버 초기화 추가', kind: vscode.CodeActionKind.QuickFix,
        run: (host, e) => addMissingInitializers(host, uriOf(e), e.selection.active, readStyle(e.document)),
    },
    {
        command: 'clangdAssist.sortInitializers', title: '초기화 목록을 선언 순서로 정렬', kind: vscode.CodeActionKind.RefactorRewrite,
        run: (host, e) => sortInitializers(host, uriOf(e), e.selection.active, readStyle(e.document)),
    },
    {
        command: 'clangdAssist.changeSignature', title: '함수 시그니처 변경…', kind: vscode.CodeActionKind.Refactor,
        run: async (host, e) => {
            const found = await readSignature(host, uriOf(e), e.selection.active);
            if (!found) throw new Error('커서 위치에서 함수를 찾지 못했습니다');
            const next = await editSignature(found.signature, found.target.isConstructor);
            return next && changeSignature(found.target, next);
        },
    },
    {
        command: 'clangdAssist.generateDefinitions', title: '정의 생성', kind: vscode.CodeActionKind.RefactorRewrite,
        run: (host, e) => generateDefinitions(host, uriOf(e), e.selection.active),
    },
    {
        command: 'clangdAssist.generateAccessors', title: 'getter · setter 생성', kind: vscode.CodeActionKind.RefactorRewrite,
        run: (host, e) => generateAccessors(host, uriOf(e), e.selection.active, readStyle(e.document)),
    },
];

/** 인자 목록을 고르고 고치는 창. 옛 인자 번호(from)를 들고 다녀 이름 · 순서를 함께 바꿔도 대응이 분명하다. */
async function editSignature(current: NewSignature, isConstructor: boolean): Promise<NewSignature | undefined> {
    const next: NewSignature = { returnType: current.returnType, params: current.params.map(p => ({ ...p })) };
    for (;;) {
        type Item = vscode.QuickPickItem & { index?: number; run?: 'return' | 'add' | 'apply' };
        const items: Item[] = [{ label: '$(check) 적용', run: 'apply' }];
        if (!isConstructor) items.push({ label: `반환 형식: ${next.returnType}`, run: 'return' });
        next.params.forEach((p, index) => items.push({ label: `${index + 1}. ${p.type} ${p.name}`, description: p.defaultValue && `= ${p.defaultValue}`, index }));
        items.push({ label: '$(add) 인자 추가', run: 'add' });
        const picked = await vscode.window.showQuickPick(items, { title: '함수 시그니처 변경', ignoreFocusOut: true });
        if (!picked) return undefined;
        if (picked.run === 'apply') return next;
        if (picked.run === 'return') {
            next.returnType = await ask('반환 형식', next.returnType) || next.returnType;
        } else if (picked.run === 'add') {
            const type = await ask('새 인자의 형식', '');
            if (!type) continue;
            const name = await ask('새 인자의 이름', '') ?? '';
            const defaultValue = await ask('선언의 기본값(없으면 비움)', '') || undefined;
            const callValue = await ask('기존 호출부에 넣을 값(비우면 기본값에 맡김)', '') || undefined;
            next.params.push({ type, name, defaultValue, callValue });
        } else {
            await editParameter(next, picked.index!);
        }
    }
}

const ask = (title: string, value: string): Thenable<string | undefined> =>
    vscode.window.showInputBox({ title, value, ignoreFocusOut: true });

async function editParameter(signature: NewSignature, index: number): Promise<void> {
    const { params } = signature;
    const param = params[index];
    const choice = await vscode.window.showQuickPick(['형식 바꾸기', '이름 바꾸기', '위로', '아래로', '삭제'],
        { title: `${param.type} ${param.name}`, ignoreFocusOut: true });
    if (choice === '형식 바꾸기') param.type = await ask('형식', param.type) || param.type;
    else if (choice === '이름 바꾸기') param.name = await ask('이름', param.name) || param.name;
    else if (choice === '삭제') params.splice(index, 1);
    else if (choice) {
        const to = index + (choice === '위로' ? -1 : 1);
        if (to >= 0 && to < params.length) [params[index], params[to]] = [params[to], params[index]];
    }
}

export function activate(context: vscode.ExtensionContext): void {
    context.subscriptions.push(output);
    for (const action of ACTIONS) {
        context.subscriptions.push(vscode.commands.registerTextEditorCommand(action.command, async editor => {
            try {
                const result = await vscode.window.withProgress(
                    { location: vscode.ProgressLocation.Window, title: `clangd Assist: ${action.title}` },
                    async () => action.run(await clangdHost(), editor));
                if (result) await apply(result);
            } catch (error) {
                void vscode.window.showErrorMessage(`clangd Assist: ${error instanceof Error ? error.message : String(error)}`);
            }
        }));
    }
    context.subscriptions.push(vscode.languages.registerCodeActionsProvider(['cpp', 'c'], {
        provideCodeActions: async (document, range) => {
            const symbols = await vscode.commands.executeCommand<vscode.DocumentSymbol[] | undefined>(
                'vscode.executeDocumentSymbolProvider', document.uri);
            const wanted = relevantActions(symbols ?? [], range.start);
            return ACTIONS.filter(a => wanted.has(a.command)).map(action => {
                const item = new vscode.CodeAction(action.title, action.kind);
                item.command = { command: action.command, title: action.title };
                return item;
            });
        },
    }, { providedCodeActionKinds: [vscode.CodeActionKind.QuickFix, vscode.CodeActionKind.Refactor, vscode.CodeActionKind.RefactorRewrite] }));
}

/** 전구는 커서 자리의 심볼에 맞는 것만 띄운다. 호출부의 시그니처 변경은 명령 팔레트에서 한다. */
function relevantActions(symbols: vscode.DocumentSymbol[], position: vscode.Position): Set<string> {
    const chain: vscode.DocumentSymbol[] = [];
    for (let list = symbols; ;) {
        const found = list.find(s => s.range.contains(position));
        if (!found) break;
        chain.push(found);
        list = found.children;
    }
    const symbol = chain[chain.length - 1];
    const wanted = new Set<string>();
    if (!symbol) return wanted;
    const { Class, Struct, Constructor, Method, Function, Field } = vscode.SymbolKind;
    const onName = symbol.selectionRange.start.line === position.line;
    const isClass = symbol.kind === Class || symbol.kind === Struct;
    const isConstructor = symbol.kind === Constructor;
    if (isConstructor || (isClass && onName)) {
        wanted.add('clangdAssist.addMissingInitializers').add('clangdAssist.sortInitializers');
    }
    if (onName && (isConstructor || symbol.kind === Method || symbol.kind === Function)) {
        wanted.add('clangdAssist.changeSignature').add('clangdAssist.generateDefinitions');
    }
    if (onName && isClass) wanted.add('clangdAssist.generateDefinitions').add('clangdAssist.generateAccessors');
    if (symbol.kind === Field) wanted.add('clangdAssist.generateAccessors');
    return wanted;
}
