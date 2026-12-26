'use strict';

/**
 * @file Extension.js
 * @brief 확장 진입점입니다 — 저장할 때 진단(`ShaderChecker`), 정의로 이동 · 호버(`ShaderIndex`), `SW_GPU_*` 자동 완성(`MessageSnippet`)을 VS Code 에 잇습니다.
 * @details 저장소(콘텐츠 배치 표가 있는 작업 폴더)마다 하나씩 만들고, 색인은 처음 물을 때 읽습니다.
 *          API: https://github.com/microsoft/vscode/blob/release/1.85/src/vscode-dts/vscode.d.ts
 */

const fs = require('fs');
const path = require('path');
const vscode = require('vscode');

const { kMessageHeaderSpec, kMessageIDHeaderSpec, makeMessageSnippets } = require('./MessageSnippet');
const { ShaderChecker } = require('./ShaderChecker');
const { kEngineConstantsPath, kLayoutTablePath, ShaderIndex } = require('./ShaderIndex');
const { findNameAt } = require('./ShaderText');

const kDocumentSelector = Object.freeze({ scheme: 'file', pattern: '**/*.{hlsl,hlsli}' });
/** @brief 호버 하나에 보이는 선언 수입니다. include 로 닿지 않는 이름은 셰이더마다 정의가 있어 수십 개가 나오기도 합니다. */
const kMaxHoverSymbols = 5;

/** @brief 작업 폴더 하나의 색인과 검사입니다. */
class ShaderProject {
    constructor(folder, onDidCheck) {
        this.folder = folder;
        this.root = folder.uri.fsPath;
        this.checker = new ShaderChecker(this.root, (state) => onDidCheck(this, state));
        this._index = null;
        const listWatcher = [`{${kLayoutTablePath},${kEngineConstantsPath}}`, '**/*.{hlsl,hlsli}'].map((glob) => vscode.workspace.createFileSystemWatcher(new vscode.RelativePattern(folder, glob)));
        for (const watcher of listWatcher) {
            for (const event of [watcher.onDidCreate, watcher.onDidChange, watcher.onDidDelete])
                event(() => { this._index = null; });
        }
        // 저장하지 않고 닫으면 덮은 글을 버리고 디스크의 글로 돌아간다.
        const closeSubscription = vscode.workspace.onDidCloseTextDocument((document) => {
            if (vscode.languages.match(kDocumentSelector, document) > 0)
                this._index = null;
        });
        this._listSubscription = [...listWatcher, closeSubscription];
    }

    async dispose() {
        this._listSubscription.forEach((subscription) => subscription.dispose());
        await this.checker.dispose();
    }

    /** @brief 색인입니다(없거나 셰이더가 바뀌었으면 다시 읽는다). 저장하지 않은 편집기의 글을 덮어 자리가 화면과 같습니다. */
    async getIndex() {
        if (this._index === null) {
            const loading = ShaderIndex.open(this.root);
            this._index = loading;
            loading.catch(() => {   // 실패를 붙들지 않는다 — 다음에 다시 읽는다
                if (this._index === loading)
                    this._index = null;
            });
        }
        const index = await this._index;
        for (const document of vscode.workspace.textDocuments) {
            const filePath = index.toRelativePath(document.uri.fsPath);
            if (document.uri.scheme === kDocumentSelector.scheme && index.getFile(filePath) !== undefined)
                index.setText(filePath, document.getText());
        }
        return index;
    }

    toUri(filePath) {
        return vscode.Uri.file(path.join(this.root, filePath));
    }
}

class ShaderAssistController {
    constructor() {
        /** @brief 작업 폴더 URI → `ShaderProject` 입니다. */
        this._mapProject = new Map();
        this._output = vscode.window.createOutputChannel('Shader Assist');
        this._diagnostics = vscode.languages.createDiagnosticCollection('shader-assist');
        this._status = vscode.window.createStatusBarItem('shaderAssist.status', vscode.StatusBarAlignment.Left);
        this._status.name = 'Shader Assist';
        this._status.command = 'shaderAssist.showOutput';
        this._lastReason = null;
    }

    async dispose() {
        const listProject = Array.from(this._mapProject.values());
        this._mapProject.clear();
        await Promise.all(listProject.map((project) => project.dispose()));
        this._diagnostics.dispose();
        this._status.dispose();
        this._output.dispose();
    }

    showOutput() {
        this._output.show(true);
    }

    /** @brief 상태 표시줄의 글입니다(통합 테스트가 읽는다). */
    getStatusText() {
        return this._status.text;
    }

    /** @brief 문서가 든 저장소입니다. 이 엔진의 저장소가 아니면 null 입니다. */
    getProject(uri) {
        const folder = vscode.workspace.getWorkspaceFolder(uri);
        if (folder === undefined || !fs.existsSync(path.join(folder.uri.fsPath, kLayoutTablePath)))
            return null;
        const key = folder.uri.toString();
        if (!this._mapProject.has(key))
            this._mapProject.set(key, new ShaderProject(folder, (project, state) => this._handleCheck(project, state)));
        return this._mapProject.get(key);
    }

    async dropFolder(folder) {
        const project = this._mapProject.get(folder.uri.toString());
        this._mapProject.delete(folder.uri.toString());
        if (project !== undefined)
            await project.dispose();
        this._publishDiagnostics();
    }

    handleSave(document) {
        if (vscode.languages.match(kDocumentSelector, document) === 0)
            return;
        const project = this.getProject(document.uri);
        if (project !== null)
            project.checker.request(document.uri.fsPath);
    }

    /**
     * @brief 커서 자리의 include 나 이름을 풉니다. 풀 것이 없으면 null 입니다.
     * @return `{ project, index, range, listSymbol, includePath, spec }` — include 줄이면 `listSymbol` 이 비고 `spec` 이 그 글입니다(파일이 없으면 `includePath` 가 null).
     */
    async resolveAt(document, position) {
        const project = this.getProject(document.uri);
        if (project === null)
            return null;
        const index = await project.getIndex();
        const filePath = index.toRelativePath(document.uri.fsPath);
        const file = index.getFile(filePath);
        const include = file === undefined ? undefined : file.listInclude.find(({ line, start, end }) => line === position.line && start <= position.character && position.character <= end);
        if (include !== undefined)
            return { project, index, range: new vscode.Range(include.line, include.start, include.line, include.end), listSymbol: [], includePath: index.resolveInclude(filePath, include.spec), spec: include.spec };
        const name = findNameAt(document.lineAt(position.line).text, position.character);
        const listSymbol = name === null ? [] : index.findSymbols(filePath, name);
        return listSymbol.length === 0 ? null : { project, index, range: new vscode.Range(position.line, name.start, position.line, name.end), listSymbol, includePath: null, spec: null };
    }

    async provideDefinition(document, position) {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        const { project, range, listSymbol, includePath } = resolved;
        const makeLink = (filePath, line, start, end) => ({ originSelectionRange: range, targetUri: project.toUri(filePath), targetRange: new vscode.Range(line, start, line, end) });
        if (includePath !== null)
            return [makeLink(includePath, 0, 0, 0)];
        return listSymbol.map((symbol) => makeLink(symbol.path, symbol.line, symbol.character, symbol.character + symbol.name.length));
    }

    async provideHover(document, position) {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        const { project, index, range, listSymbol, includePath, spec } = resolved;
        const appendLink = (markdown, filePath, line) => markdown.appendMarkdown('[').appendText(line === 0 ? filePath : `${filePath}:${line}`)
            .appendMarkdown(`](${project.toUri(filePath).with({ fragment: line === 0 ? '' : `L${line}` }).toString()})`);
        if (spec !== null) {
            if (includePath !== null)
                return new vscode.Hover(appendLink(new vscode.MarkdownString(), includePath, 0), range);
            return new vscode.Hover(new vscode.MarkdownString('**Include not found** - looked in the folder of this file, then ').appendText(index.listIncludeRoot.join(', ')), range);
        }
        const listContent = listSymbol.slice(0, kMaxHoverSymbols).map((symbol) => {
            const markdown = new vscode.MarkdownString().appendCodeblock(symbol.source, 'hlsl');
            if (symbol.comment !== '')
                markdown.appendText(symbol.comment).appendMarkdown('\n\n');
            return appendLink(markdown, symbol.path, symbol.line + 1);
        });
        if (listSymbol.length > kMaxHoverSymbols)
            listContent.push(new vscode.MarkdownString(`${listSymbol.length - kMaxHoverSymbols} more - use Go to Definition to list them.`));
        return new vscode.Hover(listContent, range);
    }

    async provideCompletionItems(document) {
        const project = this.getProject(document.uri);
        if (project === null)
            return [];
        const index = await project.getIndex();
        const filePath = index.toRelativePath(document.uri.fsPath);
        const [headerPath, idHeaderPath] = [kMessageHeaderSpec, kMessageIDHeaderSpec].map((spec) => index.resolveInclude(filePath, spec));
        if (headerPath === null || idHeaderPath === null)
            throw new Error(`${kMessageHeaderSpec} · ${kMessageIDHeaderSpec} 가 include 뿌리에 없다`);
        const headerText = await fs.promises.readFile(path.join(project.root, headerPath), 'utf8');
        return makeMessageSnippets(index.getFile(headerPath), index.getFile(idHeaderPath), headerText).map(({ name, body, description }) => {
            const item = new vscode.CompletionItem(name, vscode.CompletionItemKind.Snippet);
            item.insertText = new vscode.SnippetString(body);
            item.detail = `#include "${kMessageHeaderSpec}"`;
            item.documentation = description;
            return item;
        });
    }

    _handleCheck(project, { bRunning, reason, listUnreached, output }) {
        this._status.show();
        this._status.backgroundColor = undefined;
        if (bRunning) {
            this._status.text = '$(sync~spin) Shader';
            this._status.tooltip = 'Compiling the saved shader';
            return;
        }
        this._output.appendLine(output.trimEnd());
        if (reason !== null) {
            this._status.text = '$(warning) Shader: not checked';
            this._status.tooltip = reason;
            this._status.backgroundColor = new vscode.ThemeColor('statusBarItem.warningBackground');
            if (reason !== this._lastReason)   // 저장마다 같은 알림을 띄우지 않는다. 상태 표시줄에는 늘 남는다
                void vscode.window.showWarningMessage(`Shader Assist: the shader was not checked - ${reason}`, 'Show Output').then((choice) => choice !== undefined && this.showOutput());
            this._lastReason = reason;
            return;
        }
        this._lastReason = null;
        const problemCount = this._publishDiagnostics();
        if (problemCount > 0) {
            this._status.text = `$(error) Shader: ${problemCount}`;
            this._status.tooltip = 'Problems in the shaders checked so far';
        } else if (listUnreached.length > 0) {
            this._status.text = '$(warning) Shader: not cooked';
            this._status.tooltip = `No cook request includes these files, so they were not compiled:\n${listUnreached.map((filePath) => path.relative(project.root, filePath)).join('\n')}`;
        } else {
            this._status.text = '$(check) Shader';
            this._status.tooltip = 'The saved shader compiles';
        }
    }

    /** @brief 모든 저장소의 진단을 문제 창에 올리고 그 수를 돌려줍니다. */
    _publishDiagnostics() {
        const mapFile = new Map();
        const listAll = Array.from(this._mapProject.values()).flatMap((project) => project.checker.getDiagnostics());
        for (const { path: filePath, line, column, severity, message, listSource, listVariant } of listAll) {
            // 빈 범위는 VS Code 가 그 자리의 낱말에 밑줄을 긋는다
            const position = new vscode.Position(line - 1, column - 1);
            const otherCount = listVariant.length - 1;
            const from = listSource.includes(filePath) ? '' : ` in ${path.basename(listSource[0])}`;
            const diagnostic = new vscode.Diagnostic(new vscode.Range(position, position), `${message}\n${listVariant[0]}${from}${otherCount > 0 ? ` and ${otherCount} more` : ''}`,
                severity === 'error' ? vscode.DiagnosticSeverity.Error : vscode.DiagnosticSeverity.Warning);
            diagnostic.source = 'shader-syntax-check';
            mapFile.set(filePath, [...(mapFile.get(filePath) || []), diagnostic]);
        }
        this._diagnostics.clear();
        this._diagnostics.set(Array.from(mapFile, ([filePath, listDiagnostic]) => [vscode.Uri.file(filePath), listDiagnostic]));
        return listAll.length;
    }
}

let s_controller = null;

/**
 * @brief VS Code 가 확장을 켤 때 부릅니다.
 * @return 통합 테스트가 쓰는 손잡이(컨트롤러)입니다.
 */
function activate(context) {
    const controller = new ShaderAssistController();
    s_controller = controller;
    context.subscriptions.push(
        vscode.commands.registerCommand('shaderAssist.showOutput', () => controller.showOutput()),
        vscode.languages.registerDefinitionProvider(kDocumentSelector, controller),
        vscode.languages.registerHoverProvider(kDocumentSelector, controller),
        vscode.languages.registerCompletionItemProvider(kDocumentSelector, controller),
        vscode.workspace.onDidSaveTextDocument((document) => controller.handleSave(document)),
        vscode.workspace.onDidChangeWorkspaceFolders(({ removed }) => removed.forEach((folder) => void controller.dropFolder(folder))),
    );
    return controller;
}

/** @brief 도는 검사를 끊고 그 작업 폴더를 지울 때까지 VS Code 를 기다리게 합니다. */
async function deactivate() {
    if (s_controller !== null)
        await s_controller.dispose();
    s_controller = null;
}

module.exports = {
    activate,
    deactivate,
};
