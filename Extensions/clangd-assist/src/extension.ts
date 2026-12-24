// VS Code 배선: 명령 · 코드 액션 · 입력 창 · 편집 적용.
import { resolve } from 'node:path';
import * as vscode from 'vscode';
import { databaseDirectory, unindexed } from './core/indexState';
import { Lines } from './core/text';
import { Style } from './core/initializerList';
import { NewSignature } from './core/signature';
import { addMissingInitializers, sortInitializers } from './features/constructors';
import { changeSignature, readSignature } from './features/changeSignature';
import { AccessorStyle, generateAccessors, generateDefinitions } from './features/generate';
import { FeatureResult, Host } from './features/host';
import { inlineAt } from './features/inline';
import { introduceField, introduceNamespaceAlias, introduceTypedef } from './features/introduce';
import { moveToFolder } from './features/moveFile';
import { generateOperators, OperatorKind } from './features/operators';
import { rewrite, Rewrite } from './features/rewrite';
import { safeDelete } from './features/safeDelete';
import {
    createDerivedClass, generateDocComment, generateFromUsage, generateMock, generateOverrides, overridable,
} from './features/scaffold';
import { sortDefinitions } from './features/sortDefinitions';
import { addSpecifier, Specifier } from './features/specifiers';
import { syncSignature } from './features/syncSignature';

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
            return open ? open.getText() : new TextDecoder().decode(await vscode.workspace.fs.readFile(target));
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

/** 전구를 띄울지 정하는 데 쓰는 커서 자리. 커서가 움직일 때마다 보므로 요청을 더 보내지 않는다. */
interface Cursor {
    symbol: vscode.DocumentSymbol | undefined;
    onName: boolean;
    isClass: boolean;
    isFunction: boolean;
    inFunction: boolean;
    line: string;
    selected: boolean;
}

interface Action {
    command: string;
    title: string;
    kind: vscode.CodeActionKind;
    when: (cursor: Cursor) => boolean;
    run: (host: Host, editor: vscode.TextEditor) => Promise<FeatureResult | undefined>;
}

const uriOf = (editor: vscode.TextEditor): string => editor.document.uri.toString();
const at = (editor: vscode.TextEditor): vscode.Position => editor.selection.active;
const indentOf = (editor: vscode.TextEditor): string => readStyle(editor.document).indentUnit;

const ask = (title: string, value: string): Thenable<string | undefined> =>
    vscode.window.showInputBox({ title, value, ignoreFocusOut: true });

/** 이름을 물어 기능을 돌린다. 비우거나 닫으면 아무것도 하지 않는다. */
const named = (title: string, value: string, run: (name: string) => Promise<FeatureResult>): Promise<FeatureResult | undefined> =>
    Promise.resolve(ask(title, value)).then(name => (name && /^[A-Za-z_]\w*$/.test(name) ? run(name) : undefined));

const { QuickFix, Refactor, RefactorRewrite, RefactorInline, RefactorExtract } = vscode.CodeActionKind;

const specifierAction = (specifier: Specifier, command: string, title: string): Action => ({
    command, title, kind: RefactorRewrite, when: c => c.isFunction && c.onName,
    run: (host, e) => addSpecifier(host, uriOf(e), at(e), specifier),
});

const operatorAction = (kind: OperatorKind, command: string, title: string): Action => ({
    command, title, kind: RefactorRewrite, when: c => c.isClass && c.onName,
    run: (host, e) => generateOperators(host, uriOf(e), at(e), kind, indentOf(e)),
});

const rewriteAction = (kind: Rewrite, command: string, title: string, pattern: RegExp): Action => ({
    command, title, kind: RefactorRewrite, when: c => c.inFunction && pattern.test(c.line),
    run: (host, e) => rewrite(host, uriOf(e), at(e), kind, indentOf(e)),
});

const ACTIONS: Action[] = [
    {
        command: 'clangdAssist.addMissingInitializers', title: '빠진 멤버 초기화 추가', kind: QuickFix,
        when: c => c.symbol?.kind === vscode.SymbolKind.Constructor || c.isClass && c.onName,
        run: (host, e) => addMissingInitializers(host, uriOf(e), at(e), readStyle(e.document)),
    },
    {
        command: 'clangdAssist.sortInitializers', title: '초기화 목록을 선언 순서로 정렬', kind: RefactorRewrite,
        when: c => c.symbol?.kind === vscode.SymbolKind.Constructor || c.isClass && c.onName,
        run: (host, e) => sortInitializers(host, uriOf(e), at(e), readStyle(e.document)),
    },
    {
        command: 'clangdAssist.changeSignature', title: '함수 시그니처 변경…', kind: Refactor, when: c => c.isFunction && c.onName,
        run: async (host, e) => {
            const found = await readSignature(host, uriOf(e), at(e));
            if (!found) throw new Error('커서 위치에서 함수를 찾지 못했습니다');
            const next = await editSignature(found.signature, found.target.isConstructor);
            return next && changeSignature(found.target, next);
        },
    },
    {
        command: 'clangdAssist.syncSignature', title: '선언 · 정의를 이 시그니처에 맞추기', kind: QuickFix, when: c => c.isFunction && c.onName,
        run: (host, e) => syncSignature(host, uriOf(e), at(e)),
    },
    {
        command: 'clangdAssist.generateDefinitions', title: '정의 생성', kind: RefactorRewrite, when: c => (c.isFunction || c.isClass) && c.onName,
        run: (host, e) => generateDefinitions(host, uriOf(e), at(e)),
    },
    {
        command: 'clangdAssist.generateAccessors', title: 'getter · setter 생성', kind: RefactorRewrite,
        when: c => c.isClass && c.onName || c.symbol?.kind === vscode.SymbolKind.Field,
        run: (host, e) => generateAccessors(host, uriOf(e), at(e), readStyle(e.document)),
    },
    {
        command: 'clangdAssist.inline', title: '인라인(변수 · 함수 · 형식 별칭)', kind: RefactorInline,
        when: c => c.isFunction && c.onName || c.inFunction || /\b(using|typedef|const|constexpr)\b/.test(c.line),
        run: (host, e) => inlineAt(host, uriOf(e), at(e)),
    },
    {
        command: 'clangdAssist.introduceField', title: '멤버 만들기…', kind: RefactorExtract, when: c => c.inFunction,
        run: (host, e) => named('새 멤버 이름', '_', name => introduceField(host, uriOf(e), e.selection, name, indentOf(e))),
    },
    {
        command: 'clangdAssist.introduceTypedef', title: '형식 별칭 만들기…', kind: RefactorExtract, when: c => c.selected,
        run: (host, e) => named('새 별칭 이름', '', name => introduceTypedef(host, uriOf(e), e.selection, name)),
    },
    {
        command: 'clangdAssist.introduceNamespaceAlias', title: 'namespace 별칭 만들기…', kind: RefactorExtract, when: c => c.line.includes('::'),
        run: (host, e) => named('새 별칭 이름', '', name => introduceNamespaceAlias(host, uriOf(e), at(e), name)),
    },
    {
        command: 'clangdAssist.safeDelete', title: '안전 삭제', kind: Refactor, when: c => c.onName,
        run: (host, e) => safeDelete(host, uriOf(e), at(e)),
    },
    {
        command: 'clangdAssist.sortDefinitions', title: '정의를 선언 순서로 정렬', kind: RefactorRewrite,
        when: c => c.isClass && c.onName || !!c.symbol?.name.includes('::') && c.onName,
        run: (host, e) => sortDefinitions(host, uriOf(e), at(e)),
    },
    specifierAction('default', 'clangdAssist.makeDefault', '= default 로 바꾸기'),
    specifierAction('delete', 'clangdAssist.makeDelete', '= delete 로 바꾸기'),
    specifierAction('pure', 'clangdAssist.makePure', '순수 가상(= 0)으로 바꾸기'),
    operatorAction('equality', 'clangdAssist.generateEquality', '== · != 생성'),
    operatorAction('relational', 'clangdAssist.generateRelational', '< · > · <= · >= 생성'),
    operatorAction('stream', 'clangdAssist.generateStream', '스트림 출력 << 생성'),
    operatorAction('hash', 'clangdAssist.generateHash', 'std::hash 생성'),
    operatorAction('swap', 'clangdAssist.generateSwap', 'swap 생성'),
    {
        command: 'clangdAssist.generateOverrides', title: '가상 함수 재정의…', kind: RefactorRewrite, when: c => c.isClass && c.onName,
        run: async (host, e) => {
            const choices = await overridable(host, uriOf(e), at(e));
            if (choices.length === 0) throw new Error('재정의할 가상 함수가 없습니다');
            const chosen = await vscode.window.showQuickPick(choices, { canPickMany: true, title: '재정의할 함수', ignoreFocusOut: true });
            return chosen && generateOverrides(host, uriOf(e), at(e), chosen, indentOf(e));
        },
    },
    {
        command: 'clangdAssist.createDerivedClass', title: '파생 클래스 만들기…', kind: Refactor, when: c => c.isClass && c.onName,
        run: (host, e) => named('파생 클래스 이름', '', name => createDerivedClass(host, uriOf(e), at(e), name, indentOf(e))),
    },
    {
        command: 'clangdAssist.generateMock', title: 'Google Mock 클래스 생성', kind: RefactorRewrite, when: c => c.isClass && c.onName,
        run: (host, e) => generateMock(host, uriOf(e), at(e), indentOf(e)),
    },
    {
        command: 'clangdAssist.generateDocComment', title: '문서 주석 생성', kind: RefactorRewrite, when: c => c.isFunction && c.onName,
        run: (host, e) => generateDocComment(host, uriOf(e), at(e)),
    },
    {
        command: 'clangdAssist.generateFromUsage', title: '사용에서 선언 생성', kind: QuickFix, when: c => c.inFunction && /[\w\]]\s*\(|\.|->/.test(c.line),
        run: (host, e) => generateFromUsage(host, uriOf(e), at(e), indentOf(e)),
    },
    rewriteAction('toIf', 'clangdAssist.toIf', '?: 를 if 로', /\?/),
    rewriteAction('toConditional', 'clangdAssist.toConditional', 'if 를 ?: 로', /\bif\b/),
    rewriteAction('mergeIf', 'clangdAssist.mergeIf', '중첩 if 합치기', /\bif\b/),
    rewriteAction('invertIf', 'clangdAssist.invertIf', '조건을 부정하고 가지 바꾸기', /\bif\b/),
    rewriteAction('deMorgan', 'clangdAssist.deMorgan', 'De Morgan 적용', /&&|\|\|/),
    rewriteAction('splitDeclaration', 'clangdAssist.splitDeclaration', '선언과 대입 나누기', /[^=!<>]=[^=]/),
    rewriteAction('joinDeclaration', 'clangdAssist.joinDeclaration', '선언과 대입 합치기', /^\s*[\w:<>*& ]+\s+\w+;/),
    {
        command: 'clangdAssist.moveToFolder', title: '파일을 다른 폴더로 옮기기(#include 갱신)…', kind: Refactor,
        when: c => /^\s*#\s*(include|pragma once)/.test(c.line),
        run: async (host, e) => {
            const [folder] = await vscode.window.showOpenDialog({
                canSelectFiles: false, canSelectFolders: true, canSelectMany: false, openLabel: '여기로 옮기기',
                defaultUri: vscode.Uri.joinPath(e.document.uri, '..'),
            }) ?? [];
            if (!folder) return undefined;
            const files = await vscode.workspace.findFiles('**/*.{c,cc,cpp,cxx,h,hh,hpp,hxx,inl}', '**/{node_modules,build,.cache,out}/**');
            return moveToFolder(host, uriOf(e), folder.fsPath, files.map(f => f.toString()));
        },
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
                const host = await clangdHost();
                // 입력 창을 띄우는 기능이 있어 진행 표시는 창 아래에만 둔다
                const result = await vscode.window.withProgress(
                    { location: vscode.ProgressLocation.Window, title: `clangd Assist: ${action.title}` },
                    async () => action.run(host, editor));
                if (!result) return;
                const changes = result.edits.size > 0 || result.rename !== undefined;
                if (changes && host.usedIndex && !await confirmIndex(editor.document.uri)) return;
                await apply(result);
            } catch (error) {
                void vscode.window.showErrorMessage(`clangd Assist: ${error instanceof Error ? error.message : String(error)}`);
            }
        }));
    }
    const kinds = [...new Set(ACTIONS.map(a => a.kind))];
    context.subscriptions.push(vscode.languages.registerCodeActionsProvider(['cpp', 'c'], {
        provideCodeActions: async (document, range) => {
            const symbols = await vscode.commands.executeCommand<vscode.DocumentSymbol[] | undefined>(
                'vscode.executeDocumentSymbolProvider', document.uri);
            const cursor = cursorAt(symbols ?? [], document, range);
            return ACTIONS.filter(a => a.when(cursor)).map(action => {
                const item = new vscode.CodeAction(action.title, action.kind);
                item.command = { command: action.command, title: action.title };
                return item;
            });
        },
    }, { providedCodeActionKinds: kinds }));
}

/** 전구는 커서 자리에 맞는 것만 띄운다. 나머지는 명령 팔레트에서 한다. */
function cursorAt(symbols: vscode.DocumentSymbol[], document: vscode.TextDocument, range: vscode.Range): Cursor {
    const chain: vscode.DocumentSymbol[] = [];
    for (let list = symbols; ;) {
        const found = list.find(s => s.range.contains(range.start));
        if (!found) break;
        chain.push(found);
        list = found.children;
    }
    const symbol = chain[chain.length - 1];
    const { Class, Struct, Constructor, Method, Function, Operator } = vscode.SymbolKind;
    const isFunctionKind = (kind: vscode.SymbolKind): boolean => [Constructor, Method, Function, Operator].includes(kind);
    const onName = !!symbol && symbol.selectionRange.start.line === range.start.line;
    return {
        symbol,
        onName,
        isClass: symbol?.kind === Class || symbol?.kind === Struct,
        isFunction: !!symbol && isFunctionKind(symbol.kind),
        inFunction: chain.some(s => isFunctionKind(s.kind)),
        line: document.lineAt(range.start.line).text,
        selected: !range.isEmpty,
    };
}
