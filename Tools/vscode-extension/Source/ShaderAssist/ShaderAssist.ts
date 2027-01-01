/**
 * @file ShaderAssist.ts
 * @brief 저장할 때 진단(`ShaderChecker`), 정의로 이동 · 호버(`ShaderIndex`), 매크로를 켜는 머티리얼 목록(`MaterialReport`), `SW_GPU_*` 자동 완성(`MessageSnippet`),
 *        HLSL 언어 서버의 설정 쓰기(`ServerConfig`)를 VS Code 에 잇습니다.
 * @details 저장소(콘텐츠 배치 표가 있는 작업 폴더)마다 하나씩 만들고, 색인은 처음 물을 때 읽습니다.
 *          API: https://github.com/microsoft/vscode/blob/release/1.85/src/vscode-dts/vscode.d.ts
 */

import * as fs from 'fs';
import * as path from 'path';
import * as vscode from 'vscode';

import type { AssetIndex } from '../Common/AssetIndex';
import { AssetIndexStore, getAssetIndexStore } from '../Common/AssetIndexStore';
import { CachedLoad } from '../Common/CachedLoad';
import { ContentLayout, kLayoutTablePath } from '../Common/ContentLayout';
import type { Feature, FeatureInfo } from '../Common/Feature';
import { kArrScriptPath, kArrSourceFolder } from './MacroSource';
import { NameType } from './MaterialDefine';
import { kOutsideTitle, MaterialReport } from './MaterialReport';
import { kMessageHeaderSpec, makeMessageSnippets } from './MessageSnippet';
import { makeServerConfig, makeSourceMap, writeServerConfig } from './ServerConfig';
import { CheckState, readCompilePlan, ShaderChecker } from './ShaderChecker';
import { FoundSymbol, kEngineConstantsPath, ShaderIndex } from './ShaderIndex';
import { findNameAt } from './ShaderText';

const kShaderGlob = '**/{*.hlsl,*.hlsli,shaders/shared/**/*.h}';
const kDocumentSelector = { scheme: 'file', pattern: kShaderGlob } as const;
/** @brief 호버 하나에 보이는 선언 수입니다. include 로 닿지 않는 이름은 셰이더마다 정의가 있어 수십 개가 나오기도 합니다. */
const kMaxHoverSymbols = 5;
/** @brief 정의로 이동 · 호버를 켜는 설정입니다. shader-validator 도 같은 것을 내어 결과가 두 번 보일 수 있어 끌 수 있습니다. */
const kSymbolProvidersSetting = 'symbolProviders';
/**
 * @brief HLSL 언어 서버 확장 shader-validator 의 id · 설정 · 명령입니다. 덮어쓰기 파일의 자리는 작업 폴더 설정(`.vscode/settings.json`)의 `configOverride` 하나가 정합니다.
 * @details 변형 목록은 작업 폴더에서 저절로 읽히지 않아 명령으로 올립니다. 올린 파일은 그 확장이 지켜보고(v2.1.1 `shaderVariantTreeView.ts` 의 `loadDatabase`),
 *          다음 창에서도 읽는 것은 변형을 체크하거나 그 창에서 목록을 고친 뒤입니다(`loadDatabase` 는 `save` 를 부르지 않는다). 다시 올리면 켜 둔 변형은 꺼집니다.
 *          덮어쓰기 파일은 서버가 뜰 때와 설정이 바뀔 때만 읽으므로(`ServerSerializedConfig::compute_engine_config`) 쓴 뒤 서버를 다시 띄웁니다.
 */
const kServerExtensionId = 'antaalt.shader-validator';
const kServerSection = 'shader-validator';
const kServerOverrideSetting = 'configOverride';
const kServerLoadVariantsCommand = 'shader-validator.loadVariantDatabaseFromUri';
const kServerRestartCommand = 'shader-validator.restartServer';

/** @brief 호버의 링크가 명령에 주는 이름입니다. `folder` 는 작업 폴더의 URI 글입니다. */
export interface MaterialQuery { folder?: string; type: NameType; name: string }
/** @brief 커서 자리를 푼 결과입니다. include 줄이면 `listSymbol` 이 비고 `spec` 이 그 글입니다(파일이 없으면 `includePath` 가 null). */
interface ResolvedName { project: ShaderProject; index: ShaderIndex; range: vscode.Range; listSymbol: FoundSymbol[]; includePath: string | null; spec: string | null }

/** @brief 작업 폴더 하나의 색인과 검사입니다. */
class ShaderProject {
    readonly root: string;
    readonly checker: ShaderChecker;
    private readonly _index: CachedLoad<ShaderIndex>;
    private readonly _materialReport: CachedLoad<MaterialReport>;
    /** @brief 아직 시작하지 않은 서버 설정 쓰기입니다(`ShaderAssist::updateServerConfig`). 없으면 null 입니다. */
    pendingServerConfig: Promise<void> | null = null;
    private readonly _listSubscription: vscode.Disposable[];

    constructor(readonly folder: vscode.WorkspaceFolder, private readonly _store: AssetIndexStore, onDidCheck: (project: ShaderProject, state: CheckState) => void) {
        this.root = folder.uri.fsPath;
        this.checker = new ShaderChecker(this.root, (state) => onDidCheck(this, state));
        this._index = new CachedLoad(() => ShaderIndex.open(this.root));
        this._materialReport = new CachedLoad(async () => MaterialReport.open(await this._loadAssetIndex()));
        const watch = (glob: string, listCache: readonly { reset(): void }[]): vscode.Disposable => {
            const watcher = vscode.workspace.createFileSystemWatcher(new vscode.RelativePattern(folder, glob));
            for (const event of [watcher.onDidCreate, watcher.onDidChange, watcher.onDidDelete])
                event(() => listCache.forEach((cache) => cache.reset()));
            return watcher;
        };
        this._listSubscription = [
            watch(`{${kLayoutTablePath},${kEngineConstantsPath}}`, [this._index, this._materialReport]),
            watch(kShaderGlob, [this._index]),
            ...['**/*.{material,xml}', ...kArrScriptPath, ...kArrSourceFolder.map((sourceFolder) => `${sourceFolder}/**/*.{h,cpp,inl}`)].map((glob) => watch(glob, [this._materialReport])),
            _store.onDidUpdate((update) => {
                if (update.folder.uri.toString() === folder.uri.toString())
                    this._materialReport.reset();
            }),
            // 저장하지 않고 닫으면 덮은 글을 버리고 디스크의 글로 돌아간다.
            vscode.workspace.onDidCloseTextDocument((document) => {
                if (vscode.languages.match(kDocumentSelector, document) > 0)
                    this._index.reset();
            }),
        ];
    }

    async dispose(): Promise<void> {
        this._listSubscription.forEach((subscription) => subscription.dispose());
        await this.checker.dispose();
    }

    /** @brief 색인입니다(없거나 셰이더가 바뀌었으면 다시 읽는다). 저장하지 않은 편집기의 글을 덮어 자리가 화면과 같습니다. */
    async getIndex(): Promise<ShaderIndex> {
        const index = await this._index.get();
        for (const document of vscode.workspace.textDocuments) {
            const filePath = index.toRelativePath(document.uri.fsPath);
            if (document.uri.scheme === kDocumentSelector.scheme && index.getFile(filePath) !== undefined)
                index.setText(filePath, document.getText());
        }
        return index;
    }

    /** @brief 매크로를 켜는 머티리얼의 색인입니다(없거나 머티리얼 · 파이프라인 · C++ 이 바뀌었으면 다시 읽는다). */
    async getMaterialReport(): Promise<MaterialReport> {
        await this._loadAssetIndex();   // 에셋 색인이 준비됐다는 알림이 읽던 보고를 버리게 하지 않는다
        return this._materialReport.get();
    }

    private _loadAssetIndex(): Promise<AssetIndex> {
        const entry = this._store.getEntry(this.folder);
        if (entry === null)
            throw new Error(`${kLayoutTablePath} 가 없습니다`);
        return entry.ready;
    }

    toUri(filePath: string): vscode.Uri {
        return vscode.Uri.file(path.join(this.root, filePath));
    }

    /** @brief 언어 서버의 덮어쓰기 설정 파일(절대 경로)입니다. 이 작업 폴더가 정하지 않았으면 null 입니다. */
    getServerOverridePath(): string | null {
        // 서버 확장의 설정은 창 범위라 폴더를 주지 않는다(주면 VS Code 가 물을 때마다 로그에 경고를 남긴다).
        const setting = vscode.workspace.getConfiguration(kServerSection).get<string>(kServerOverrideSetting, '');
        return setting === '' ? null : path.resolve(this.root, setting.replace('${workspaceFolder}', this.root));
    }
}

export class ShaderAssist implements Feature, vscode.DefinitionProvider, vscode.HoverProvider, vscode.CompletionItemProvider {
    /** @brief 작업 폴더 URI → 저장소입니다. */
    private readonly _mapProject = new Map<string, ShaderProject>();
    private readonly _output: vscode.OutputChannel;
    private readonly _diagnostics = vscode.languages.createDiagnosticCollection('shader-assist');
    private readonly _status = vscode.window.createStatusBarItem('shaderAssist.status', vscode.StatusBarAlignment.Left);
    private _lastReason: string | null = null;
    /** @brief 마지막에 건 서버 설정 쓰기입니다. 다음 쓰기는 이것이 끝난 뒤에 돕니다. */
    private _serverConfigQueue = Promise.resolve();
    private readonly _listDisposable: vscode.Disposable[];
    /** @brief 설정으로 끄는 정의 · 호버 제공자입니다. */
    private _listSymbolProvider: vscode.Disposable[] = [];

    constructor(private readonly _info: FeatureInfo, private readonly _store: AssetIndexStore) {
        this._output = vscode.window.createOutputChannel(_info.displayName);
        this._status.name = _info.displayName;
        this._status.command = `${_info.prefix}.showOutput`;
        this._listDisposable = [
            this._output,
            this._diagnostics,
            this._status,
            vscode.languages.registerCompletionItemProvider(kDocumentSelector, this),
            vscode.workspace.onDidSaveTextDocument((document) => this.handleSave(document)),
            vscode.workspace.onDidChangeWorkspaceFolders(({ removed }) => removed.forEach((folder) => void this.dropFolder(folder))),
            vscode.workspace.onDidChangeConfiguration((event) => {
                if (event.affectsConfiguration(`${_info.prefix}.${kSymbolProvidersSetting}`))
                    this._registerSymbolProviders();
            }),
        ];
        this._registerSymbolProviders();
        // 서버 확장은 덮어쓰기 파일이 없으면 뜨지 못한다. 켜질 때 열려 있는 셰이더의 저장소를 물어, 파일이 없으면 그때 쓰게 한다(`getProject`).
        for (const document of vscode.workspace.textDocuments) {
            if (vscode.languages.match(kDocumentSelector, document) > 0)
                this.getProject(document.uri);
        }
    }

    /** @brief 도는 검사를 끊고 그 작업 폴더를 지울 때까지 기다립니다. */
    async dispose(): Promise<void> {
        const listProject = Array.from(this._mapProject.values());
        this._mapProject.clear();
        this._listSymbolProvider.forEach((disposable) => disposable.dispose());
        await Promise.all(listProject.map((project) => project.dispose()));
        this._listDisposable.forEach((disposable) => disposable.dispose());
    }

    private _registerSymbolProviders(): void {
        this._listSymbolProvider.forEach((disposable) => disposable.dispose());
        this._listSymbolProvider = vscode.workspace.getConfiguration(this._info.prefix).get(kSymbolProvidersSetting, true)
            ? [vscode.languages.registerDefinitionProvider(kDocumentSelector, this), vscode.languages.registerHoverProvider(kDocumentSelector, this)] : [];
    }

    private _warn(text: string): void {
        void vscode.window.showWarningMessage(`${this._info.displayName}: ${text}`);
    }

    /** @brief 까닭이 출력 창에 더 있는 알림입니다. */
    private _warnWithOutput(text: string): void {
        void vscode.window.showWarningMessage(`${this._info.displayName}: ${text}`, '출력 보기').then((choice) => choice !== undefined && this.showOutput());
    }

    showOutput(): void {
        this._output.show(true);
    }

    /** @brief 상태 표시줄의 글입니다(통합 테스트가 읽는다). */
    getStatusText(): string {
        return this._status.text;
    }

    /** @brief 문서가 든 저장소입니다. 이 엔진의 저장소가 아니면 null 입니다. */
    getProject(uri: vscode.Uri): ShaderProject | null {
        const folder = vscode.workspace.getWorkspaceFolder(uri);
        if (folder === undefined || !fs.existsSync(path.join(folder.uri.fsPath, kLayoutTablePath)))
            return null;
        const key = folder.uri.toString();
        let project = this._mapProject.get(key);
        if (project === undefined) {
            project = new ShaderProject(folder, this._store, (checked, state) => this._handleCheck(checked, state));
            this._mapProject.set(key, project);
            // 서버 확장이 있는데 덮어쓰기 파일이 아직 없으면(새 클론 · 새 워크트리) 한 번 쓴다. 그 뒤로는 명령으로 다시 쓴다.
            const overridePath = project.getServerOverridePath();
            if (vscode.extensions.getExtension(kServerExtensionId) !== undefined && overridePath !== null && !fs.existsSync(overridePath))
                void this.updateServerConfig(project);
        }
        return project;
    }

    /** @brief @p folder(URI 글)의 저장소, 주지 않으면 활성 편집기나 열린 작업 폴더의 저장소입니다. 없으면 알리고 null 입니다. */
    private _findOpenProject(folder?: string): ShaderProject | null {
        const activeEditor = vscode.window.activeTextEditor;
        const listUri = folder !== undefined ? [vscode.Uri.parse(folder)]
            : [...(activeEditor === undefined ? [] : [activeEditor.document.uri]), ...(vscode.workspace.workspaceFolders ?? []).map((workspaceFolder) => workspaceFolder.uri)];
        const project = listUri.map((uri) => this.getProject(uri)).find((candidate) => candidate !== null);
        if (project === undefined)
            this._warn(`${kLayoutTablePath} 가 있는 작업 폴더가 열려 있지 않습니다`);
        return project ?? null;
    }

    /**
     * @brief 쿠커의 컴파일 계획에서 언어 서버의 덮어쓰기 설정과 변형 목록을 쓰고, 서버 확장이 있으면 변형 목록을 올리고 서버를 다시 띄웁니다.
     * @details 한 번에 하나만 돕니다. 겹쳐 돌면 서버 확장의 다시 띄우기가 겹쳐 같은 진단이 두 번씩 더 나옵니다. 아직 시작하지 않은 쓰기가 있으면 새로 걸지 않고 그것을 돌려줍니다
     *          (새 저장소에서 명령을 부르면 `getProject` 가 같은 쓰기를 먼저 한 번 건다). 도는 중에 부르면 끝난 뒤 한 번 더 돕니다.
     * @param project 쓸 저장소입니다. 명령 팔레트에서 부르면 없고, 열린 저장소를 씁니다.
     */
    updateServerConfig(project: ShaderProject | null = this._findOpenProject()): Promise<void> {
        if (project === null)
            return Promise.resolve();
        if (project.pendingServerConfig === null) {
            project.pendingServerConfig = this._serverConfigQueue.then(() => {
                project.pendingServerConfig = null;
                return this._writeAndLoadServerConfig(project);
            });
            this._serverConfigQueue = project.pendingServerConfig.catch(() => {});   // 앞 쓰기가 던져도 다음 쓰기는 돈다
        }
        return project.pendingServerConfig;
    }

    /** @brief `updateServerConfig` 의 한 번입니다. */
    private async _writeAndLoadServerConfig(project: ShaderProject): Promise<void> {
        const overridePath = project.getServerOverridePath();
        if (overridePath === null) {
            this._warn(`셰이더 서버 설정을 쓰지 않았습니다 — 이 작업 폴더가 ${kServerSection}.${kServerOverrideSetting} 를 정하지 않았습니다`);
            return;
        }
        try {
            const variantPath = await vscode.window.withProgress({ location: vscode.ProgressLocation.Window, title: '셰이더 서버 설정을 쓰는 중' }, async () => {
                const [plan, index, layout] = await Promise.all([readCompilePlan(project.root), project.getIndex(), ContentLayout.open(project.root)]);
                const config = makeServerConfig(plan, path.join(project.root, index.contentFolder), makeSourceMap(project.root, index.getFiles(), layout));
                const variantCount = config.listVariantFile.reduce((count, { variants }) => count + variants.length, 0);
                this._output.appendLine(`Shader server config: ${config.format}, ${config.listVariantFile.length} shaders, ${variantCount} variants -> ${overridePath}`);
                if (config.listMissing.length > 0)
                    this._output.appendLine(`Not on disk, so without variants: ${config.listMissing.join(', ')}`);
                return writeServerConfig(overridePath, config);
            });
            const server = vscode.extensions.getExtension(kServerExtensionId);
            if (server === undefined) {
                void vscode.window.showInformationMessage(`${this._info.displayName}: 셰이더 서버 설정을 썼지만 확장 ${kServerExtensionId} 가 설치돼 있지 않습니다`);
                return;
            }
            await server.activate();
            await vscode.commands.executeCommand(kServerLoadVariantsCommand, vscode.Uri.file(variantPath));
            await vscode.commands.executeCommand(kServerRestartCommand);
        } catch (error) {
            const { stack, message } = error as Error;
            this._output.appendLine(stack ?? message);
            this._warnWithOutput(`셰이더 서버 설정을 쓰지 못했습니다 — ${message}`);
        }
    }

    async dropFolder(folder: vscode.WorkspaceFolder): Promise<void> {
        const project = this._mapProject.get(folder.uri.toString());
        this._mapProject.delete(folder.uri.toString());
        if (project !== undefined)
            await project.dispose();
        this._publishDiagnostics();
    }

    handleSave(document: vscode.TextDocument): void {
        if (vscode.languages.match(kDocumentSelector, document) === 0)
            return;
        this.getProject(document.uri)?.checker.request(document.uri.fsPath);
    }

    /** @brief 커서 자리의 include 나 이름을 풉니다. 풀 것이 없으면 null 입니다. */
    async resolveAt(document: vscode.TextDocument, position: vscode.Position): Promise<ResolvedName | null> {
        const project = this.getProject(document.uri);
        if (project === null)
            return null;
        const index = await project.getIndex();
        const filePath = index.toRelativePath(document.uri.fsPath);
        const include = index.getFile(filePath)?.listInclude.find(({ line, start, end }) => line === position.line && start <= position.character && position.character <= end);
        if (include !== undefined)
            return { project, index, range: new vscode.Range(include.line, include.start, include.line, include.end), listSymbol: [], includePath: index.resolveInclude(filePath, include.spec), spec: include.spec };
        const name = findNameAt(document.lineAt(position.line).text, position.character);
        const listSymbol = name === null ? [] : index.findSymbols(filePath, name);
        return name === null || listSymbol.length === 0 ? null : { project, index, range: new vscode.Range(position.line, name.start, position.line, name.end), listSymbol, includePath: null, spec: null };
    }

    async provideDefinition(document: vscode.TextDocument, position: vscode.Position): Promise<vscode.DefinitionLink[] | null> {
        const resolved = await this.resolveAt(document, position);
        if (resolved === null)
            return null;
        const { project, range, listSymbol, includePath } = resolved;
        const makeLink = (filePath: string, line: number, start: number, end: number): vscode.DefinitionLink => ({ originSelectionRange: range, targetUri: project.toUri(filePath), targetRange: new vscode.Range(line, start, line, end) });
        if (includePath !== null)
            return [makeLink(includePath, 0, 0, 0)];
        return listSymbol.map((symbol) => makeLink(symbol.path, symbol.line, symbol.character, symbol.character + symbol.name.length));
    }

    async provideHover(document: vscode.TextDocument, position: vscode.Position): Promise<vscode.Hover | null> {
        const [resolved, materialHover] = await Promise.all([this.resolveAt(document, position), this._makeMaterialHover(document, position)]);
        if (resolved === null)
            return materialHover;
        const { project, index, range, listSymbol, includePath, spec } = resolved;
        const appendLink = (markdown: vscode.MarkdownString, filePath: string, line: number): vscode.MarkdownString => appendFileLink(markdown, project, filePath, line);
        if (spec !== null) {
            if (includePath !== null)
                return new vscode.Hover(appendLink(new vscode.MarkdownString(), includePath, 0), range);
            return new vscode.Hover(new vscode.MarkdownString('**include 를 찾지 못했습니다** — 이 파일의 폴더와 다음에서 찾았습니다: ').appendText(index.listIncludeRoot.join(', ')), range);
        }
        const listContent = listSymbol.slice(0, kMaxHoverSymbols).map((symbol) => {
            const markdown = new vscode.MarkdownString().appendCodeblock(symbol.source, 'hlsl');
            if (symbol.comment !== '')
                markdown.appendText(symbol.comment).appendMarkdown('\n\n');
            return appendLink(markdown, symbol.path, symbol.line + 1);
        });
        if (listSymbol.length > kMaxHoverSymbols)
            listContent.push(new vscode.MarkdownString(`${listSymbol.length - kMaxHoverSymbols} 개가 더 있습니다 — 정의로 이동이 모두 보입니다.`));
        return new vscode.Hover([...listContent, ...(materialHover?.contents ?? [])], range);
    }

    /** @brief 커서의 매크로를 켜는 머티리얼 수와 목록을 여는 링크, 머티리얼이 정하지 않으면 정하는 곳입니다. 매크로가 아니면 null 입니다. */
    private async _makeMaterialHover(document: vscode.TextDocument, position: vscode.Position): Promise<vscode.Hover | null> {
        const project = this.getProject(document.uri);
        const name = findNameAt(document.lineAt(position.line).text, position.character);
        if (project === null || name === null || name.qualifier !== '' || name.bMember)
            return null;
        const range = new vscode.Range(position.line, name.start, position.line, name.end);
        const index = await project.getIndex();
        let report: MaterialReport;
        try {
            report = await project.getMaterialReport();
        } catch (error) {   // 선언 호버까지 잃지 않게 한다
            return new vscode.Hover(new vscode.MarkdownString('**머티리얼을 읽지 못했습니다** — ').appendText((error as Error).message), range);
        }
        if (!report.hasMacro(name.name, index))
            return null;
        const showCommand = `${this._info.prefix}.showMaterials`;
        const { summary, listSection } = report.describe(NameType.Macro, name.name, index);
        const markdown = new vscode.MarkdownString().appendText(summary);
        markdown.isTrusted = { enabledCommands: [showCommand] };
        const outside = listSection.find(({ title }) => title === kOutsideTitle);
        if (outside !== undefined) {
            const { listRow } = outside;
            markdown.appendMarkdown(' - ');
            if (listRow[0].path === null)
                markdown.appendText(listRow[0].label);
            else
                appendFileLink(markdown.appendText(`${listRow[0].description}: `), project, listRow[0].path, listRow[0].line);
            if (listRow.length > 1)
                markdown.appendText(` 외 ${listRow.length - 1} 곳`);
        }
        const query = encodeURIComponent(JSON.stringify([{ folder: project.folder.uri.toString(), type: NameType.Macro, name: name.name } satisfies MaterialQuery]));
        markdown.appendMarkdown(` - [목록 보기](command:${showCommand}?${query})`);
        return new vscode.Hover(markdown, range);
    }

    /**
     * @brief 이름을 켜는 머티리얼 목록을 보이고 고른 것을 엽니다.
     * @param target 명령 팔레트에서 부르면 없고, 이름부터 고릅니다.
     */
    async showMaterials(target?: MaterialQuery): Promise<void> {
        const project = this._findOpenProject(target?.folder);
        if (project === null)
            return;
        const [index, report] = await vscode.window.withProgress({ location: vscode.ProgressLocation.Window, title: '머티리얼을 읽는 중' }, () => Promise.all([project.getIndex(), project.getMaterialReport()]));
        for (const problem of report.materialIndex.getProblems())
            this._output.appendLine(`목록에 없는 머티리얼: ${problem}`);

        const makeSeparator = (label: string): { label: string; kind: vscode.QuickPickItemKind.Separator } => ({ label, kind: vscode.QuickPickItemKind.Separator });
        let query = target;
        if (query === undefined) {
            const listName = report.listNames(index).map((row) => ({ label: row.name, description: row.type === NameType.Macro ? row.summary : `${row.type} - ${row.summary}`, row }));
            const picked = await vscode.window.showQuickPick<vscode.QuickPickItem & { row?: MaterialQuery }>([
                makeSeparator('머티리얼이 선언한 이름'), ...listName.filter(({ row }) => row.bMaterial),
                makeSeparator('머티리얼이 정하지 않는 이름'), ...listName.filter(({ row }) => !row.bMaterial),
            ], { title: `매크로와 스위치 - 머티리얼 ${report.materialIndex.getMaterials().length} 개`, placeHolder: '매크로 · 정적 스위치 · 멀티 컴파일 이름을 고릅니다', matchOnDescription: true });
            query = picked?.row;
            if (query === undefined)
                return;
        }

        const { summary, listSection } = report.describe(query.type, query.name, index);
        const listItem: (vscode.QuickPickItem & { filePath?: string | null; line?: number })[] = listSection.flatMap(({ title, listRow }) => [makeSeparator(`${title} (${listRow.length})`), ...listRow.map(({ label, description, detail, path: filePath, line }) => ({ label, description, detail, filePath, line }))]);
        const picked = await vscode.window.showQuickPick(listItem, { title: query.name, placeHolder: summary, matchOnDescription: true, matchOnDetail: true });
        if (!picked?.filePath)
            return;
        const position = new vscode.Position(Math.max(0, picked.line! - 1), 0);
        await vscode.window.showTextDocument(project.toUri(picked.filePath), { selection: new vscode.Range(position, position) });
    }

    async provideCompletionItems(document: vscode.TextDocument): Promise<vscode.CompletionItem[]> {
        const project = this.getProject(document.uri);
        if (project === null)
            return [];
        const index = await project.getIndex();
        const filePath = index.toRelativePath(document.uri.fsPath);
        const headerPath = index.resolveInclude(filePath, kMessageHeaderSpec);
        if (headerPath === null)
            throw new Error(`${kMessageHeaderSpec} 가 include 뿌리에 없다`);
        const headerText = await fs.promises.readFile(path.join(project.root, headerPath), 'utf8');
        return makeMessageSnippets(index.getFile(headerPath)!, headerText).map(({ name, body, description }) => {
            const item = new vscode.CompletionItem(name, vscode.CompletionItemKind.Snippet);
            item.insertText = new vscode.SnippetString(body);
            item.detail = `#include "${kMessageHeaderSpec}"`;
            item.documentation = description;
            return item;
        });
    }

    private _handleCheck(project: ShaderProject, { bRunning, reason, listUnreached, output }: CheckState): void {
        this._status.show();
        this._status.backgroundColor = undefined;
        if (bRunning) {
            this._status.text = '$(sync~spin) 셰이더';
            this._status.tooltip = '저장한 셰이더를 컴파일하는 중';
            return;
        }
        this._output.appendLine(output.trimEnd());
        if (reason !== null) {
            this._status.text = '$(warning) 셰이더: 검사 못 함';
            this._status.tooltip = reason;
            this._status.backgroundColor = new vscode.ThemeColor('statusBarItem.warningBackground');
            if (reason !== this._lastReason)   // 저장마다 같은 알림을 띄우지 않는다. 상태 표시줄에는 늘 남는다
                this._warnWithOutput(`셰이더를 검사하지 못했습니다 — ${reason}`);
            this._lastReason = reason;
            return;
        }
        this._lastReason = null;
        const problemCount = this._publishDiagnostics();
        if (problemCount > 0) {
            this._status.text = `$(error) 셰이더: ${problemCount}`;
            this._status.tooltip = '지금까지 검사한 셰이더의 문제 수';
        } else if (listUnreached.length > 0) {
            this._status.text = '$(warning) 셰이더: 쿠킹 안 함';
            this._status.tooltip = `쿠킹 요청에 들지 않아 컴파일하지 않은 파일:\n${listUnreached.map((filePath) => path.relative(project.root, filePath)).join('\n')}`;
        } else {
            this._status.text = '$(check) 셰이더';
            this._status.tooltip = '저장한 셰이더가 컴파일됩니다';
        }
    }

    /** @brief 모든 저장소의 진단을 문제 창에 올리고 그 수를 돌려줍니다. */
    private _publishDiagnostics(): number {
        const mapFile = new Map<string, vscode.Diagnostic[]>();
        const listAll = Array.from(this._mapProject.values()).flatMap((project) => project.checker.getDiagnostics());
        for (const { path: filePath, line, column, severity, message, listSource, listVariant } of listAll) {
            // 빈 범위는 VS Code 가 그 자리의 낱말에 밑줄을 긋는다
            const position = new vscode.Position(line - 1, column - 1);
            const otherCount = listVariant.length - 1;
            const from = listSource.includes(filePath) ? '' : ` (${path.basename(listSource[0])})`;
            const diagnostic = new vscode.Diagnostic(new vscode.Range(position, position), `${message}\n${listVariant[0]}${from}${otherCount > 0 ? ` 외 ${otherCount}` : ''}`,
                severity === 'error' ? vscode.DiagnosticSeverity.Error : vscode.DiagnosticSeverity.Warning);
            diagnostic.source = 'shader-syntax-check';
            (mapFile.get(filePath) ?? mapFile.set(filePath, []).get(filePath)!).push(diagnostic);
        }
        this._diagnostics.clear();
        this._diagnostics.set(Array.from(mapFile, ([filePath, listDiagnostic]) => [vscode.Uri.file(filePath), listDiagnostic]));
        return listAll.length;
    }
}

/** @brief 저장소 파일로 가는 링크를 붙입니다. @p line 은 1 부터이고 0 이면 파일만 가리킵니다. */
function appendFileLink(markdown: vscode.MarkdownString, project: ShaderProject, filePath: string, line: number): vscode.MarkdownString {
    return markdown.appendMarkdown('[').appendText(line === 0 ? filePath : `${filePath}:${line}`)
        .appendMarkdown(`](${project.toUri(filePath).with({ fragment: line === 0 ? '' : `L${line}` }).toString()})`);
}

export function activate(context: vscode.ExtensionContext, info: FeatureInfo): ShaderAssist {
    return new ShaderAssist(info, getAssetIndexStore(context));
}
